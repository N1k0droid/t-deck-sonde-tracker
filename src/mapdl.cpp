// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "mapdl.h"
#include "tls_client.h"
#include "uploader.h"
#include "zipread.h"
#include <FS.h>
#include <HTTPClient.h>
#include <SD.h>
#include <WiFi.h>
#include <esp32s3/rom/miniz.h>
#include <freertos/stream_buffer.h>
#include "ff.h"

#define TMP_DIR "/maps.tmp"
#define DL_DIR "/downloads"
#define ZIP_PATH DL_DIR "/maps-world-z6.zip"
#define PART_PATH ZIP_PATH ".part"
#define RING_BYTES (128 * 1024) // download task -> main loop
#define FILE_MAX (64 * 1024)    // largest file in the archive (the world map: 26 KB)
#define STEP_MS 60              // SD work per loop pass
#define WIFI_WAIT_MS 60000
#define CLEAN_MAX_MS 600000     // removing a half-written map never takes this long

static uint8_t state = MAPDL_IDLE;
static bool stopping = false;    // cancelled or failed: clean, then end with -1
static char err[64] = "";
static char ua[48] = "";
static uint32_t startMs = 0, phaseMs = 0;

// Download task <-> main loop
static StreamBufferHandle_t ring = nullptr;
static StaticStreamBuffer_t ringStruct;
static uint8_t *ringStore = nullptr;
static volatile bool netRunning = false, netDone = false, cancelReq = false;
static volatile uint32_t netGot = 0, netTotal = 0;
static char netErr[48] = "";

// Main loop side
static File out;          // the .part file while downloading
static uint32_t written = 0;
static File zf;           // the zip while unpacking
static uint32_t files = 0;
static uint8_t *inBuf = nullptr, *outBuf = nullptr;
static tinfl_decompressor *dec = nullptr;
static char lastDir[48] = "";

const char *mapdl_state_name(uint8_t s)
{
    static const char *const N[] = {"idle", "clean", "wifi", "get", "unzip", "stop"};
    return s <= MAPDL_STOP ? N[s] : "?";
}

bool mapdl_busy() { return state != MAPDL_IDLE; }
const char *mapdl_error() { return err; }

void mapdl_info(MapDlInfo *i)
{
    i->state = state;
    i->got = netGot;
    i->total = netTotal ? netTotal : MAPS_WORLD_BYTES;
    i->files = files;
    i->filesTotal = MAPS_WORLD_FILES;
    i->elapsedS = state == MAPDL_IDLE ? 0 : (millis() - startMs) / 1000;
    i->stopping = stopping;
}

static bool dirEmpty(const char *path, bool *exists)
{
    File d = SD.open(path);
    *exists = (bool)d;
    if (!d) return true;
    bool empty = false;
    if (d.isDirectory()) {
        File f = d.openNextFile();
        empty = !f;
        if (f) f.close();
    }
    d.close();
    return empty;
}

const char *mapdl_check(bool sdOk, bool haveWifi)
{
    static char why[64];
    if (!sdOk) return "No SD card";
    if (!haveWifi) return "No Wi-Fi saved: Settings > Network";
    bool exists;
    if (!dirEmpty("/maps", &exists)) return "Delete or rename /maps on the SD";
    FATFS *fs;
    DWORD freeCl;
    if (f_getfree("0:", &freeCl, &fs) == FR_OK) {
        uint32_t cluster = (uint32_t)fs->csize * 512;
        uint64_t freeB = (uint64_t)freeCl * cluster;
        uint64_t need = MAPS_WORLD_BYTES + zip_space_needed(MAPS_WORLD_FILES, MAPS_WORLD_UNZIPPED, cluster);
        if (freeB < need) {
            snprintf(why, sizeof(why), "SD too full: %u MB needed", (unsigned)(need >> 20) + 1);
            return why;
        }
    }
    return nullptr;
}

// ---- Download task: TLS, with the redirect to GitHub's file server, into the ring ----

static void netRun()
{
    TlsSession one(true, 30000);
    if (one.busy) {
        snprintf(netErr, sizeof(netErr), "internet busy, try again");
        return;
    }
    TlsClient secure;
    secure.setInsecure(); // public file; checked by size, names and CRC of every file
    HTTPClient http;
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
    http.setTimeout(20000);
    http.setConnectTimeout(15000);
    if (!http.begin(secure, MAPS_WORLD_URL)) {
        snprintf(netErr, sizeof(netErr), "bad address");
        return;
    }
    http.setUserAgent(ua);
    int code = http.GET();
    net_mark(code > 0);
    if (code != 200) {
        snprintf(netErr, sizeof(netErr), "download failed: HTTP %d", code);
        http.end();
        return;
    }
    int len = http.getSize();
    if (len != (int)MAPS_WORLD_BYTES) {
        snprintf(netErr, sizeof(netErr), "unexpected file size %d", len);
        http.end();
        return;
    }
    netTotal = len;
    WiFiClient *s = http.getStreamPtr();
    static uint8_t buf[2048];
    uint32_t last = millis();
    while (netGot < (uint32_t)len && !cancelReq) {
        int a = s->available();
        if (a > 0) {
            int r = s->read(buf, a > (int)sizeof(buf) ? sizeof(buf) : a);
            if (r <= 0) continue;
            size_t off = 0;
            while (off < (size_t)r && !cancelReq) off += xStreamBufferSend(ring, buf + off, r - off, pdMS_TO_TICKS(200));
            netGot += r;
            last = millis();
        } else if (!s->connected()) {
            break;
        } else {
            if (millis() - last > 30000) {
                snprintf(netErr, sizeof(netErr), "no data for 30 s");
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    if (!netErr[0] && !cancelReq && netGot < (uint32_t)len) snprintf(netErr, sizeof(netErr), "connection lost");
    http.end();
}

static void netTask(void *)
{
    netRun();
    netDone = true;
    vTaskDelete(nullptr);
}

// ---- Main loop side ----

static void freeAll()
{
    if (out) out.close();
    if (zf) zf.close();
    if (ring && !netRunning) {
        vStreamBufferDelete(ring);
        ring = nullptr;
    }
    if (!ring && ringStore) {
        free(ringStore);
        ringStore = nullptr;
    }
    free(inBuf);
    free(outBuf);
    free(dec);
    inBuf = outBuf = nullptr;
    dec = nullptr;
}

static void fail(const char *why)
{
    if (!err[0]) snprintf(err, sizeof(err), "%s", why);
    if (out) out.close();
    if (zf) zf.close();
    cancelReq = true;
    stopping = true;
    state = MAPDL_STOP;
    phaseMs = millis();
}

void mapdl_cancel()
{
    if (state == MAPDL_IDLE || stopping) return;
    fail("stopped");
}

void mapdl_start(const char *userAgent)
{
    if (state != MAPDL_IDLE) return;
    snprintf(ua, sizeof(ua), "%s", userAgent);
    err[0] = netErr[0] = 0;
    stopping = cancelReq = netDone = netRunning = false;
    netGot = netTotal = 0;
    written = files = 0;
    lastDir[0] = 0;
    startMs = phaseMs = millis();
    ringStore = (uint8_t *)ps_malloc(RING_BYTES + 1);
    inBuf = (uint8_t *)ps_malloc(FILE_MAX);
    outBuf = (uint8_t *)ps_malloc(FILE_MAX);
    dec = (tinfl_decompressor *)ps_malloc(sizeof(tinfl_decompressor));
    if (ringStore) ring = xStreamBufferCreateStatic(RING_BYTES, 1, ringStore, &ringStruct);
    state = MAPDL_CLEAN; // leftovers of an earlier try first
    if (!ring || !inBuf || !outBuf || !dec) return fail("not enough memory");
    bool exists;
    if (dirEmpty("/maps", &exists) && exists) SD.rmdir("/maps"); // an empty /maps would block the rename
}

// Removes a tree within the time budget; true once it is gone.
static bool rmTree(const char *path, uint32_t t0)
{
    File d = SD.open(path);
    if (!d) return true;
    if (!d.isDirectory()) {
        d.close();
        return SD.remove(path);
    }
    char child[64];
    for (;;) {
        if (millis() - t0 > STEP_MS) {
            d.close();
            return false;
        }
        File f = d.openNextFile();
        if (!f) break;
        snprintf(child, sizeof(child), "%s", f.path());
        bool dir = f.isDirectory();
        f.close();
        if (dir) {
            if (!rmTree(child, t0)) {
                d.close();
                return false;
            }
        } else {
            SD.remove(child);
        }
    }
    d.close();
    return SD.rmdir(path);
}

static bool cleanStep()
{
    if (!rmTree(TMP_DIR, millis())) return false;
    if (SD.exists(PART_PATH)) SD.remove(PART_PATH);
    if (SD.exists(ZIP_PATH)) SD.remove(ZIP_PATH);
    return true;
}

// Creates the folders of path (after TMP_DIR), remembering the last one.
static void makeDirs(const char *path)
{
    const char *slash = strrchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 0;
    if (!n || (strlen(lastDir) == n && !strncmp(lastDir, path, n))) return;
    char p[48];
    for (size_t i = 1; i <= n && i < sizeof(p); i++)
        if (i == n || path[i] == '/') {
            memcpy(p, path, i);
            p[i] = 0;
            if (!SD.exists(p)) SD.mkdir(p);
        }
    if (n < sizeof(lastDir)) {
        memcpy(lastDir, path, n);
        lastDir[n] = 0;
    }
}

// One entry of the zip. 1 done, 0 more to come, -1 failed (fail() called).
static int unzipOne()
{
    uint8_t h[ZIP_LOCAL_LEN];
    if (zf.read(h, sizeof(h)) != sizeof(h)) return fail("archive cut short"), -1;
    ZipEntry e;
    int r = zip_local(h, &e);
    if (r == 0) return 1;
    if (r < 0) return fail("archive not readable"), -1;
    char name[ZIP_NAME_MAX + 1];
    if (e.nameLen > ZIP_NAME_MAX || zf.read((uint8_t *)name, e.nameLen) != e.nameLen) return fail("bad name in the archive"), -1;
    name[e.nameLen] = 0;
    if (!zip_map_name(name, e.nameLen)) return fail("unexpected file in the archive"), -1;
    if (e.extraLen && !zf.seek(zf.position() + e.extraLen)) return fail("archive cut short"), -1;
    if (e.csize > FILE_MAX || e.usize > FILE_MAX) return fail("file too big in the archive"), -1;
    if (zf.read(inBuf, e.csize) != e.csize) return fail("archive cut short"), -1;
    const uint8_t *data = inBuf;
    if (e.method == 8) {
        tinfl_init(dec);
        size_t inSz = e.csize, n = FILE_MAX;
        tinfl_status st = tinfl_decompress(dec, inBuf, &inSz, outBuf, outBuf, &n, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        if (st != TINFL_STATUS_DONE || n != e.usize) return fail("damaged file in the archive"), -1;
        data = outBuf;
    }
    if (zip_crc32(0, data, e.usize) != e.crc) return fail("damaged file in the archive (CRC)"), -1;
    char path[80];
    snprintf(path, sizeof(path), TMP_DIR "/%s", name + 5); // after "maps/"
    makeDirs(path);
    File f = SD.open(path, FILE_WRITE);
    if (!f) return fail("cannot write on the SD"), -1;
    size_t w = f.write(data, e.usize);
    f.close();
    if (w != e.usize) return fail("cannot write on the SD (full?)"), -1;
    files++;
    return 0;
}

static int endWith(int result)
{
    freeAll();
    state = MAPDL_IDLE;
    return result;
}

int mapdl_step()
{
    uint32_t t0 = millis();
    switch (state) {
    case MAPDL_IDLE:
        return 0;
    case MAPDL_STOP: // wait for the download task, then clean up
        if (netRunning && !netDone) return 0;
        netRunning = false;
        state = MAPDL_CLEAN;
        phaseMs = millis();
        return 0;
    case MAPDL_CLEAN:
        if (!cleanStep()) {
            if (millis() - phaseMs > CLEAN_MAX_MS) {
                if (!err[0]) snprintf(err, sizeof(err), "cannot remove " TMP_DIR);
                return endWith(-1);
            }
            return 0;
        }
        if (stopping) return endWith(-1);
        state = MAPDL_WIFI;
        phaseMs = millis();
        return 0;
    case MAPDL_WIFI: {
        UploaderStatus us;
        uploader_status(&us);
        if (us.wifiConnected) {
            if (!SD.exists(DL_DIR)) SD.mkdir(DL_DIR);
            out = SD.open(PART_PATH, FILE_WRITE);
            if (!out) return fail("cannot write on the SD"), 0;
            netRunning = true;
            if (xTaskCreatePinnedToCore(netTask, "mapdl", 12288, nullptr, 1, nullptr, 0) != pdPASS) {
                netRunning = false;
                return fail("cannot start the download"), 0;
            }
            state = MAPDL_GET;
            phaseMs = millis();
        } else if (millis() - phaseMs > WIFI_WAIT_MS) {
            fail("Wi-Fi did not connect");
        }
        return 0;
    }
    case MAPDL_GET: {
        static uint8_t chunk[4096];
        while (millis() - t0 < STEP_MS) {
            size_t n = xStreamBufferReceive(ring, chunk, sizeof(chunk), 0);
            if (!n) break;
            if (out.write(chunk, n) != n) return fail("cannot write on the SD (full?)"), 0;
            written += n;
        }
        if (!netDone || !xStreamBufferIsEmpty(ring)) return 0;
        netRunning = false;
        out.close();
        if (netErr[0]) return fail(netErr), 0;
        if (written != MAPS_WORLD_BYTES) return fail("download incomplete"), 0;
        if (!SD.rename(PART_PATH, ZIP_PATH)) return fail("cannot write on the SD"), 0;
        zf = SD.open(ZIP_PATH);
        if (!zf) return fail("cannot read the download"), 0;
        state = MAPDL_UNZIP;
        phaseMs = millis();
        return 0;
    }
    case MAPDL_UNZIP:
        while (millis() - t0 < STEP_MS) {
            int r = unzipOne();
            if (r < 0) return 0;
            if (r == 0) continue;
            zf.close();
            if (!files) return fail("empty archive"), 0;
            bool exists;
            if (dirEmpty("/maps", &exists) && exists) SD.rmdir("/maps");
            if (SD.exists("/maps")) return fail("Delete or rename /maps on the SD"), 0;
            if (!SD.rename(TMP_DIR, "/maps")) return fail("cannot rename " TMP_DIR), 0;
            SD.remove(ZIP_PATH);
            return endWith(1);
        }
        return 0;
    }
    return 0;
}
