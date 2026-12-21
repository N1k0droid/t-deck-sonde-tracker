// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "netsvc.h"
#include "https_call.h"
#include "mqttws.h"
#include "openmeteo.h"
#include "geo.h"
#include "tls_client.h"
#include <esp_system.h>
#include <WiFi.h>
#include "uploader.h"
#include <esp32s3/rom/miniz.h>
#include <time.h>

#define SH_HOST SH_API_REAL // reads always from the real SondeHub (SH_API_BASE may point to a test server)
// SondeHub asks not to poll its API regularly: nearby sondes every 5 min, every 60 s only when needed
// (see NetRequest.sondesFast). The prediction of the sonde followed comes from the live feed (below), which
// SondeHub recommends instead of polling: /predictions is closed to third-party software since 18/12/2026.
#define SONDES_EVERY_MS (5UL * 60 * 1000)
#define SONDES_FAST_MS 60000 // SondeHub asks not to poll the API: once a minute at most
#define SONDES_LAST_S 10800 // 3 hours: landed sondes stay listed for a while
#define BODY_MAX (512 * 1024)
#define LANDED_EVERY_MS 120000
#define SUMMARY_EVERY_MS 120000
#define SITES_EVERY_MS (24UL * 3600 * 1000)
#define SITES_RETRY_MS (10UL * 60 * 1000) // no site list yet (failed request): try again sooner
#define SITES_RADIUS_KM 400
#define LAUNCH_REOPEN_MS (30UL * 60 * 1000) // the Launches tab opened again within this: kept as it is
#define TAWHIRI_FAILED_MAX 32
// Open-Meteo (free for non-commercial use, about 8 weighted calls per profile): one request every 10 s at most,
// 5 min after an error. The followed sonde's profile is asked again after 45 min or 40 km; the terrain elevation
// when the landing point moves 2 km.
#define OM_GAP_MS 10000
#define OM_RETRY_MS (5UL * 60 * 1000)
#define MODEL_EVERY_MS (45UL * 60 * 1000)
#define MODEL_MOVE_M 40000.0
#define DEM_MOVE_M 2000.0
#define LAUNCH_MODEL_HOURS 4 // ascent and descent of a launch, about 2.5 hours

static SemaphoreHandle_t lock;
static NetRequest req = {};
static NetResult *resp = nullptr; // in PSRAM

// HTTP body collected in PSRAM (writeToStream also undoes chunked transfer encoding).
class MemStream : public Stream {
public:
    uint8_t *buf = nullptr;
    size_t len = 0, cap = 0;
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *d, size_t n) override
    {
        if (len + n > cap) {
            size_t nc = cap ? cap * 2 : 16384;
            while (nc < len + n) nc *= 2;
            if (nc > BODY_MAX) return 0;
            uint8_t *nb = (uint8_t *)ps_realloc(buf, nc + 1);
            if (!nb) return 0;
            buf = nb;
            cap = nc;
        }
        memcpy(buf + len, d, n);
        len += n;
        buf[len] = 0;
        return n;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    void clear()
    {
        free(buf);
        buf = nullptr;
        len = cap = 0;
    }
};

// GET into body; gzip answers are inflated. Returns the HTTP status (negative on connection errors).
static int httpGet(const String &url, MemStream &body)
{
    body.clear();
    String enc;
    HttpsReq r;
    r.url = url.c_str();
    r.ua = "t-deck-sonde-tracker (read-only)";
    r.keep = "Content-Encoding";
    r.kept = &enc;
    r.timeoutMs = 15000;
    r.connectMs = 10000;
    r.body = &body;
    int code = https_call(r); // public read-only data: no certificate check
    bool gz = enc.indexOf("gzip") >= 0;
    if (code == 200 && gz) {
        size_t off, dl;
        uint32_t isz;
        if (!sh_gzip_payload(body.buf, body.len, &off, &dl, &isz) || isz > BODY_MAX) return -102;
        uint8_t *out = (uint8_t *)ps_malloc(isz + 1);
        if (!out) return -103;
        // The decompressor state (about 11 KB) in PSRAM, not on this task's stack: the stack went from 24 to 16 KB.
        tinfl_decompressor *dec = (tinfl_decompressor *)ps_malloc(sizeof(tinfl_decompressor));
        if (!dec) {
            free(out);
            return -103;
        }
        tinfl_init(dec);
        size_t inSz = dl, n = isz;
        tinfl_status st = tinfl_decompress(dec, body.buf + off, &inSz, out, out, &n, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        free(dec);
        if (st != TINFL_STATUS_DONE || n != isz) {
            free(out);
            return -104;
        }
        out[n] = 0;
        free(body.buf);
        body.buf = out;
        body.len = body.cap = n;
    }
    return code;
}

// A refusal remembered until 'until' (millis(), 0 = none).
static bool denied(uint32_t until) { return until && (int32_t)(millis() - until) < 0; }

// Every answer is published the same way: under the lock, count the request, let the caller store its
// part of the result, then (when the shared result changed) bump the version that the main loop watches.
static void publishBegin(int code, int kind)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    resp->requests++;
    resp->perKind[kind]++;
    resp->lastHttp = code;
    if (code != 200) resp->failures++;
}

static void publishEnd(bool changed = true)
{
    if (changed) resp->version++;
    xSemaphoreGive(lock);
}

// Sondes heard within radiusM of (lat, lon) in the last lastS seconds; -1 when the request failed.
static int fetchSondes(MemStream &body, double lat, double lon, long radiusM, unsigned long lastS, ShSonde *out, int max,
                       int *code)
{
    char url[160];
    // The query point is rounded to 0.1 degree (about 10 km): enough for a search of hundreds of km.
    snprintf(url, sizeof(url), SH_HOST "/sondes?lat=%.1f&lon=%.1f&distance=%ld&last=%lu", lat, lon, radiusM, lastS);
    *code = httpGet(url, body);
    int n = *code == 200 ? sh_parse_sondes((const char *)body.buf, body.len, out, max) : -1;
    body.clear();
    return n;
}

// ---- Live feed: SondeHub's MQTT over websocket, topic prediction/SERIAL (one message a minute, 5-15 KB) ----
// Open only while a sonde is followed and the setting is on; one topic at a time. Its TLS session stays open, so
// it does not take TlsSession (that would stop every other HTTPS request): mbedTLS allocates in PSRAM
// (tlsCalloc, main.cpp), so a second session no longer costs the internal RAM the Wi-Fi needs.
#define WS_HOST "ws-reader.v2.sondehub.org"
#define WS_BUF (32 * 1024)          // frames and MQTT stream, each; a message is 5-15 KB
#define WS_PING_MS 30000            // keepalive 60 s
#define WS_SILENT_MS 90000          // nothing at all from the server (not even PINGRESP): connection lost
#define WS_RETRY_MIN_MS 5000
#define WS_RETRY_MAX_MS (5UL * 60 * 1000)
#define WS_CONNECT_MS 10000

static TlsClient *wsCli = nullptr;
static MqttWs ws;
static uint8_t *wsIn, *wsMq, *wsIo; // PSRAM
static char wsSerial[12] = "";     // serial subscribed (or being subscribed)
static char wsId[32] = "";
static uint32_t wsLastRx, wsLastPing, wsRetryAt, wsRetryMs = WS_RETRY_MIN_MS;
static uint16_t wsPid = 0;
static uint8_t wsState = NET_WS_OFF;

static void wsPublishState(uint8_t st)
{
    wsState = st;
    xSemaphoreTake(lock, portMAX_DELAY);
    resp->wsState = st;
    resp->version++;
    xSemaphoreGive(lock);
}

static bool wsSend(const uint8_t *pkt, size_t n, bool pong = false)
{
    uint32_t m = esp_random();
    uint8_t mask[4] = {(uint8_t)m, (uint8_t)(m >> 8), (uint8_t)(m >> 16), (uint8_t)(m >> 24)};
    size_t fl = ws_frame(wsIo, 1024, pkt, n, mask, pong);
    return fl && wsCli && wsCli->write(wsIo, fl) == fl;
}

static bool wsSubscribe(const char *serial, bool sub)
{
    char topic[32];
    snprintf(topic, sizeof(topic), "prediction/%s", serial);
    uint8_t pk[64];
    size_t n = sub ? mqtt_subscribe(pk, sizeof(pk), ++wsPid, topic) : mqtt_unsubscribe(pk, sizeof(pk), ++wsPid, topic);
    return n && wsSend(pk, n);
}

// Closes the connection; failed: count it and wait longer before the next try.
static void wsClose(bool failed)
{
    if (wsCli) {
        if (wsCli->connected()) {
            uint8_t pk[2];
            wsSend(pk, mqtt_disconnect(pk, sizeof(pk)));
        }
        wsCli->stop();
        delete wsCli;
        wsCli = nullptr;
    }
    wsSerial[0] = 0;
    if (failed) {
        wsRetryAt = millis() + wsRetryMs;
        wsRetryMs = wsRetryMs * 2 > WS_RETRY_MAX_MS ? WS_RETRY_MAX_MS : wsRetryMs * 2;
        xSemaphoreTake(lock, portMAX_DELAY);
        resp->wsFails++;
        xSemaphoreGive(lock);
    }
    wsPublishState(failed ? NET_WS_WAIT : NET_WS_OFF);
}

// TLS, websocket upgrade, then CONNECT and SUBSCRIBE without waiting (MQTT allows it); the answers are read by
// wsService. Blocks for a few seconds at most.
static bool wsOpen(const char *serial)
{
    if (!wsIn) wsIn = (uint8_t *)ps_malloc(WS_BUF);
    if (!wsMq) wsMq = (uint8_t *)ps_malloc(WS_BUF);
    if (!wsIo) wsIo = (uint8_t *)ps_malloc(4096);
    if (!wsIn || !wsMq || !wsIo) return false;
    if (!wsId[0]) snprintf(wsId, sizeof(wsId), "t-deck-sonde-tracker-%06lx", (unsigned long)(esp_random() & 0xFFFFFF));
    wsPublishState(NET_WS_CONNECTING);
    wsCli = new TlsClient;
    if (!wsCli) return false;
    wsCli->setInsecure(); // public data, read only
    if (!wsCli->connect(WS_HOST, 443, WS_CONNECT_MS)) return false;
    uint8_t key[16];
    for (int i = 0; i < 16; i += 4) {
        uint32_t r = esp_random();
        memcpy(key + i, &r, 4);
    }
    size_t hl = ws_handshake((char *)wsIo, 4096, WS_HOST, "/", key);
    if (!hl || wsCli->write(wsIo, hl) != hl) return false;
    size_t got = 0, he = 0;
    uint32_t t0 = millis();
    while (!he && millis() - t0 < WS_CONNECT_MS) {
        int a = wsCli->available();
        if (a <= 0) {
            if (!wsCli->connected()) return false;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        int c = wsCli->read();
        if (c < 0) continue;
        wsIo[got++] = (uint8_t)c; // byte by byte: what follows the headers belongs to the websocket
        if (got >= 4095) return false;
        he = ws_headers_end(wsIo, got);
    }
    if (!he || !ws_upgrade_ok((const char *)wsIo, he)) return false;
    mqws_init(&ws, wsIn, WS_BUF, wsMq, WS_BUF);
    uint8_t pk[64];
    if (!wsSend(pk, mqtt_connect(pk, sizeof(pk), wsId, 60))) return false;
    if (!wsSubscribe(serial, true)) return false;
    snprintf(wsSerial, sizeof(wsSerial), "%s", serial);
    wsLastRx = wsLastPing = millis();
    wsPublishState(NET_WS_OPEN);
    return true;
}

static void wsService(const NetRequest &r, bool netUp)
{
    bool wanted = netUp && r.enabled && r.shLive && r.follow[0] && !r.followStale;
    if (!wanted) {
        if (wsCli) wsClose(false);
        wsRetryMs = WS_RETRY_MIN_MS, wsRetryAt = 0;
        if (wsState != NET_WS_OFF) wsPublishState(NET_WS_OFF);
        return;
    }
    if (!wsCli) {
        if (wsRetryAt && (int32_t)(millis() - wsRetryAt) < 0) return;
        if (!wsOpen(r.follow)) wsClose(true);
        return;
    }
    if (strcmp(wsSerial, r.follow)) { // another sonde: the old topic dropped, the new one asked
        if (!wsSubscribe(wsSerial, false) || !wsSubscribe(r.follow, true)) return wsClose(true);
        snprintf(wsSerial, sizeof(wsSerial), "%s", r.follow);
    }
    uint8_t *rd = wsIo + 1024; // 3 KB of wsIo for reading
    for (int a; wsCli && (a = wsCli->available()) > 0;) {
        int n = wsCli->read(rd, a < 3072 ? a : 3072);
        if (n <= 0) break;
        wsLastRx = millis();
        if (!mqws_feed(&ws, rd, n)) break;
        if (ws.pingPending) {
            ws.pingPending = false;
            wsSend(ws.pingData, ws.pingLen, true);
        }
        MqttPacket p;
        while (mqws_next(&ws, &p)) {
            if (p.type == MQTT_CONNACK && (p.len < 2 || p.body[1] != 0)) return wsClose(true); // refused
            if (p.type == MQTT_SUBACK) {
                if (p.len >= 3 && p.body[2] == 0x80) return wsClose(true);
                wsRetryMs = WS_RETRY_MIN_MS; // working: the next failure is tried again soon
                wsPublishState(NET_WS_SUBSCRIBED);
            }
            const char *t;
            size_t tl, pl;
            const uint8_t *pay;
            if (p.type != MQTT_PUBLISH || !mqtt_publish_parse(p, &t, &tl, &pay, &pl)) continue;
            static ShPrediction pr; // about 450 bytes: not on the stack
            if (!sh_parse_ws_prediction((const char *)pay, pl, wsSerial, &pr)) continue;
            xSemaphoreTake(lock, portMAX_DELAY);
            resp->pred = pr;
            resp->predMs = millis();
            resp->wsMsgs++;
            resp->version++;
            xSemaphoreGive(lock);
        }
    }
    uint32_t now = millis();
    if (ws.error || ws.closed || !wsCli->connected() || now - wsLastRx > WS_SILENT_MS) return wsClose(true);
    if (now - wsLastPing > WS_PING_MS) {
        wsLastPing = now;
        uint8_t pk[2];
        if (!wsSend(pk, mqtt_pingreq(pk, sizeof(pk)))) wsClose(true);
    }
}

// Open-Meteo pacing (see OM_GAP_MS).
static uint32_t omNextMs = 0;
#define OM_URL_LEN 2048 // the GFS query lists 78 variables
static char *omUrl = nullptr;      // PSRAM
static ModelWind *omWind = nullptr; // PSRAM, about 2 KB: the profile just read
static bool omReady()
{
    if (!omUrl) omUrl = (char *)ps_malloc(OM_URL_LEN);
    if (!omWind) omWind = (ModelWind *)ps_malloc(sizeof(ModelWind));
    return omUrl && omWind && (int32_t)(millis() - omNextMs) >= 0;
}
static void omDone(int code) { omNextMs = millis() + (code == 200 ? OM_GAP_MS : OM_RETRY_MS); }

// Weather model winds and terrain elevation for the followed sonde (setting "Prediction winds").
static void modelService(const NetRequest &r, MemStream &body)
{
    if (r.predWinds == NET_WINDS_SONDE || !omReady()) return;
    static uint32_t modelMs = 0;
    static bool have = false;
    static double mLat, mLon;
    uint32_t now = millis();
    if (r.follow[0] && r.haveFollowPos && !r.followStale &&
        (!have || now - modelMs > MODEL_EVERY_MS || geo_distance_m(mLat, mLon, r.followLat, r.followLon) > MODEL_MOVE_M)) {
        uint32_t t = (uint32_t)time(nullptr);
        if (!om_gfs_url(omUrl, OM_URL_LEN, r.followLat, r.followLon, t - 3600, 4)) return;
        int code = httpGet(omUrl, body);
        bool ok = code == 200 && om_parse_gfs((const char *)body.buf, body.len, r.followLat, r.followLon, omWind);
        body.clear();
        omDone(ok ? 200 : code == 200 ? -1 : code);
        if (ok) have = true, modelMs = millis(), mLat = r.followLat, mLon = r.followLon;
        publishBegin(code, NET_Q_WIND);
        if (ok) {
            resp->model = *omWind;
            resp->modelMs = modelMs;
        }
        publishEnd(ok);
        return;
    }
    static double dLat, dLon;
    static bool dHave = false;
    if (r.havePredPt && (!dHave || geo_distance_m(dLat, dLon, r.predLat, r.predLon) > DEM_MOVE_M)) {
        char url[128];
        if (!om_elevation_url(url, sizeof(url), r.predLat, r.predLon)) return;
        int code = httpGet(url, body);
        float e;
        bool ok = code == 200 && om_parse_elevation((const char *)body.buf, body.len, &e);
        body.clear();
        omDone(ok ? 200 : code == 200 ? -1 : code);
        if (ok) dHave = true, dLat = r.predLat, dLon = r.predLon;
        publishBegin(code, NET_Q_ELEV);
        if (ok) {
            resp->haveDem = true;
            resp->demM = e;
            resp->demLat = dLat;
            resp->demLon = dLon;
        }
        publishEnd(ok);
    }
}

static void task(void *)
{
    MemStream body;
    uint32_t lastSondes = 0;
    uint32_t tawhiriDeniedUntil = 0; // after an HTTP 403 (see NetResult.tawhiriDenied)
    char lastFollow[12] = "";
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        NetRequest r;
        xSemaphoreTake(lock, portMAX_DELAY);
        r = req;
        xSemaphoreGive(lock);
        bool netUp = WiFi.status() == WL_CONNECTED && time(nullptr) >= 1700000000;
        // Another sonde followed (or none): the old prediction is dropped at once.
        if (strcmp(r.follow, lastFollow)) {
            snprintf(lastFollow, sizeof(lastFollow), "%s", r.follow);
            xSemaphoreTake(lock, portMAX_DELAY);
            resp->pred.ok = false;
            resp->version++;
            xSemaphoreGive(lock);
        }
        wsService(r, netUp);
        if (!r.enabled || !netUp) continue;
        modelService(r, body);
        uint32_t now = millis();

        static long nearRadius = 0; // a new radius setting is asked at once
        if (r.haveCentre && (!lastSondes || r.nearRadiusM != nearRadius ||
                             now - lastSondes > (r.sondesFast ? SONDES_FAST_MS : SONDES_EVERY_MS))) {
            lastSondes = now;
            nearRadius = r.nearRadiusM;
            static ShSonde tmp[NET_MAX_SONDES];
            // The radius set for the Near list, widened (from the rounded point SondeHub uses) to reach the
            // followed sonde; the list then keeps only the sondes within the radius of the point the distances on
            // screen are measured from, and the followed one.
            double qLat = round(r.lat * 10) / 10, qLon = round(r.lon * 10) / 10;
            long qM = sh_near_query_m(qLat, qLon, r.nearRadiusM, r.follow[0] && r.haveFollowPos, r.followLat, r.followLon);
            int code, n = fetchSondes(body, r.lat, r.lon, qM, SONDES_LAST_S, tmp, NET_MAX_SONDES, &code);
            if (n > 0) n = sh_near_filter(tmp, n, r.lat, r.lon, r.nearRadiusM, r.follow);
            publishBegin(code, NET_Q_SONDES);
            if (n >= 0) {
                memcpy(resp->sondes, tmp, sizeof(ShSonde) * n);
                resp->nSondes = n;
                resp->sondesMs = millis();
            }
            publishEnd();
        }

        // Landed / seen sondes over a longer period (asked only while that list is on screen).
        static uint32_t lastLanded = 0, landedPeriod = 0;
        static long landedRadius = 0;
        if (r.landedLast && r.haveCentre &&
            (r.landedLast != landedPeriod || r.landedRadiusM != landedRadius || !lastLanded ||
             now - lastLanded > LANDED_EVERY_MS)) {
            lastLanded = now;
            landedPeriod = r.landedLast;
            landedRadius = r.landedRadiusM;
            static ShSonde tmp[NET_MAX_LANDED];
            int code, n = fetchSondes(body, r.lat, r.lon, r.landedRadiusM, r.landedLast, tmp, NET_MAX_LANDED, &code);
            // SondeHub measures from its rounded point: flights a few km beyond the radius are dropped here.
            if (n > 0) n = sh_near_filter(tmp, n, r.lat, r.lon, r.landedRadiusM, nullptr);
            publishBegin(code, NET_Q_LANDED);
            if (n >= 0) {
                memcpy(resp->landed, tmp, sizeof(ShSonde) * n);
                resp->nLanded = n;
                resp->landedLast = r.landedLast;
                resp->landedMs = millis();
            }
            publishEnd();
        }

        // Summary of one serial (search, details).
        static uint32_t lastSummary = 0;
        static char summaryOf[12] = "";
        if (r.summary[0] && (strcmp(r.summary, summaryOf) || now - lastSummary > SUMMARY_EVERY_MS)) {
            lastSummary = now;
            snprintf(summaryOf, sizeof(summaryOf), "%s", r.summary);
            String url = String(SH_HOST "/sondes/summary?serial=") + r.summary;
            int code = httpGet(url, body);
            static ShSummary s;
            bool ok = code == 200 && sh_parse_summary((const char *)body.buf, body.len, r.summary, &s);
            if (!ok) memset(&s, 0, sizeof(s));
            body.clear();
            publishBegin(code, NET_Q_SUMMARY);
            resp->summary = s;
            snprintf(resp->summaryFor, sizeof(resp->summaryFor), "%s", r.summary);
            resp->summaryMs = millis();
            publishEnd();
        }

        // Next launches, only while the Launches tab is open: sites once a day, the schedule when the tab is
        // opened (again after LAUNCH_REOPEN_MS, or with another horizon), then one Tawhiri prediction per pass.
        // A launch Tawhiri refused (beyond the weather model) is never asked again.
        static uint32_t sitesMs = 0, launchesBuiltMs = 0, builtGen = 0, builtHorizon = 0;
        static ShSite sites[NET_MAX_SITES];
        static int nSites = 0;
        static NetLaunch launch[NET_MAX_LAUNCH];
        static int nLaunch = 0;
        static struct {
            float lat, lon;
            uint32_t time;
        } failed[TAWHIRI_FAILED_MAX];
        static int nFailed = 0, nextFailed = 0;
        if (r.launches && r.haveCentre) {
            static bool sitesOk = false;
            if (!sitesMs || now - sitesMs > (sitesOk ? SITES_EVERY_MS : SITES_RETRY_MS)) {
                sitesMs = now;
                int code = httpGet(SH_HOST "/sites", body);
                sitesOk = code == 200;
                if (code == 200) nSites = sh_parse_sites((const char *)body.buf, body.len, r.lat, r.lon, SITES_RADIUS_KM,
                                                         sites, NET_MAX_SITES);
                body.clear();
                launchesBuiltMs = 0; // rebuild the schedule
                publishBegin(code, NET_Q_SITES);
                publishEnd(false); // the sites reach the result with the schedule below
            }
            uint32_t t = (uint32_t)time(nullptr);
            bool reopened = r.launchGen != builtGen;
            if (reopened && launchesBuiltMs && now - launchesBuiltMs < LAUNCH_REOPEN_MS &&
                r.launchHorizonS == builtHorizon)
                builtGen = r.launchGen, reopened = false; // just seen: keep what there is
            static bool builtSondeOnly = false; // "sonde only" drops the landings computed with Open-Meteo
            bool sondeOnly = r.predWinds == NET_WINDS_SONDE;
            if (!launchesBuiltMs || reopened || r.launchHorizonS != builtHorizon || sondeOnly != builtSondeOnly) {
                launchesBuiltMs = now | 1;
                builtGen = r.launchGen;
                builtHorizon = r.launchHorizonS;
                builtSondeOnly = sondeOnly;
                static ShLaunch L[NET_MAX_LAUNCH];
                nLaunch = sh_next_launches(sites, nSites, t, t + r.launchHorizonS, L, NET_MAX_LAUNCH);
                for (int i = 0; i < nLaunch; i++) {
                    memset(&launch[i], 0, sizeof(NetLaunch));
                    launch[i].site = L[i].site;
                    launch[i].time = L[i].time;
                }
                xSemaphoreTake(lock, portMAX_DELAY);
                memcpy(resp->sites, sites, sizeof(sites));
                resp->nSites = nSites;
                memcpy(resp->launch, launch, sizeof(launch));
                resp->nLaunch = nLaunch;
                resp->version++;
                xSemaphoreGive(lock);
            }
            static uint32_t tawhiriRetryMs = 0; // after a network error: wait, then ask the same launch again
            for (int i = 0; i < nLaunch && (int32_t)(millis() - tawhiriRetryMs) >= 0 && !denied(tawhiriDeniedUntil); i++) {
                if (launch[i].tried) continue;
                launch[i].tried = true;
                const ShSite &s = sites[launch[i].site];
                bool refused = false;
                for (int k = 0; k < nFailed && !refused; k++)
                    refused = failed[k].time == launch[i].time && failed[k].lat == (float)s.lat && failed[k].lon == (float)s.lon;
                if (refused) continue;
                time_t lt = launch[i].time;
                struct tm u;
                gmtime_r(&lt, &u);
                char url[320];
                snprintf(url, sizeof(url),
                         SH_HOST "/tawhiri?launch_latitude=%.4f&launch_longitude=%.4f&launch_datetime=%04d-%02d-%02dT%02d:%02d:00Z"
                                 "&ascent_rate=%.1f&burst_altitude=%.0f&descent_rate=%.1f&launch_altitude=%.0f&profile=standard_profile",
                         s.lat, s.lon < 0 ? s.lon + 360 : s.lon, u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour,
                         u.tm_min, s.ascent, s.burst, s.descent, s.alt);
                int code = httpGet(url, body);
                ShFlightPred p;
                bool ok = code == 200 && sh_parse_tawhiri((const char *)body.buf, body.len, &p);
                if (ok) launch[i].pred = p, launch[i].model = false;
                if (code <= 0) { // no answer (network): not a refusal, asked again in a minute
                    launch[i].tried = false;
                    tawhiriRetryMs = millis() + 60000;
                }
                if (code == 403) { // SondeHub refuses Tawhiri to third-party software: no launch asked for hours
                    launch[i].tried = false;
                    tawhiriDeniedUntil = (millis() + NET_DENIED_WAIT_MS) | 1;
                } else if (code == 200) {
                    tawhiriDeniedUntil = 0;
                }
                if (!ok && code > 0 && code != 403) { // an answer, but no prediction: remembered, not asked again
                    failed[nextFailed].lat = (float)s.lat;
                    failed[nextFailed].lon = (float)s.lon;
                    failed[nextFailed].time = launch[i].time;
                    nextFailed = (nextFailed + 1) % TAWHIRI_FAILED_MAX;
                    if (nFailed < TAWHIRI_FAILED_MAX) nFailed++;
                }
                body.clear();
                publishBegin(code, NET_Q_TAWHIRI); // beyond the weather model range Tawhiri answers with an error
                resp->tawhiriDenied = code == 403 || (code != 200 && resp->tawhiriDenied);
                resp->launch[i] = launch[i];
                resp->launchMs = millis();
                publishEnd();
                break; // one per pass: the other requests keep their pace
            }
            // Tawhiri refused (403) or had no prediction: the flight computed here with Open-Meteo's winds.
            for (int i = 0; i < nLaunch && r.predWinds != NET_WINDS_SONDE && omReady(); i++) {
                NetLaunch &l = launch[i];
                if (l.pred.ok || l.modelTried || !(l.tried || denied(tawhiriDeniedUntil))) continue;
                l.modelTried = true;
                const ShSite &s = sites[l.site];
                if (!om_gfs_url(omUrl, OM_URL_LEN, s.lat, s.lon, l.time, LAUNCH_MODEL_HOURS)) break;
                int code = httpGet(omUrl, body);
                PredFlight f;
                bool ok = code == 200 && om_parse_gfs((const char *)body.buf, body.len, s.lat, s.lon, omWind) &&
                          pred_flight(omWind, s.lat, s.lon, s.alt, l.time, s.ascent, s.burst, s.descent, &f);
                body.clear();
                omDone(ok ? 200 : code == 200 ? -1 : code);
                if (code <= 0 || code >= 500) l.modelTried = false; // network or server: again after OM_RETRY_MS
                if (ok) {
                    l.pred.ok = true;
                    l.pred.landLat = f.landLat;
                    l.pred.landLon = f.landLon;
                    l.pred.burstLat = f.burstLat;
                    l.pred.burstLon = f.burstLon;
                    l.pred.landTime = f.landTime;
                    l.model = true;
                }
                publishBegin(code, NET_Q_WIND);
                resp->launch[i] = l;
                resp->launchMs = millis();
                publishEnd();
                break;
            }
        }
    }
}

static TaskHandle_t taskHandle = nullptr;
uint32_t netsvc_stack_free() { return taskHandle ? uxTaskGetStackHighWaterMark(taskHandle) : 0; }

void netsvc_begin()
{
    lock = xSemaphoreCreateMutex();
    resp = (NetResult *)ps_calloc(1, sizeof(NetResult));
    if (!lock || !resp) return; // no internet services; netsvc_request/result do nothing
    // Core 0 with Wi-Fi; inflating a gzip answer needs about 11 KB of stack (ROM tinfl).
    xTaskCreatePinnedToCore(task, "netsvc", 16384, nullptr, 1, &taskHandle, 0);
}

void netsvc_request(const NetRequest &r)
{
    if (!lock || !resp) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    req = r;
    xSemaphoreGive(lock);
}

bool netsvc_result(NetResult *out, uint32_t seen)
{
    if (!lock || !resp) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool changed = resp->version != seen;
    if (changed) *out = *resp;
    xSemaphoreGive(lock);
    return changed;
}
