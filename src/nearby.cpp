// T-Deck SondeTracker - the SondeHub page: Near, Landed 24h, Launches and Search tabs, details, following a
// sonde seen only on SondeHub.
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.h"

// ---- SondeHub page: four tabs (Near, Landed, Launches, Search) and a details view ----
// Everything here is read from SondeHub over the internet; nothing is written there.

static bool nearRefOk = false; // false: no own position and no sonde, distances are not shown

// Reference point of the SondeHub lists: my GPS, else my saved position, else the sonde. False: none.
bool refPoint(double *lat, double *lon)
{
    bool me = myFixOk();
    *lat = me ? nmea.fix.lat : myPosSaved ? myLat : track.lat;
    *lon = me ? nmea.fix.lon : myPosSaved ? myLon : track.lon;
    return me || myPosSaved || track.have;
}

static void nearRef() { nearRefOk = refPoint(&nearRefLat, &nearRefLon); }

// A flight counts as over when its last frame is older than 20 minutes, or it is low and not moving
// up or down any more.
bool shLanded(const ShSonde &s, long now)
{
    if (now && s.time && now - (long)s.time > 1200) return true;
    return s.alt < 3000 && s.velV > -2.0f && s.velV < 2.0f;
}

// Rows of the current tab, in nearOrder[] (indices into the tab's array), nearest first.
static void nearSort()
{
    nearRef();
    long now = netTimeOk() ? (long)time(nullptr) : 0;
    nearCount = 0;
    if (shTab == 0) {
        for (int i = 0; i < netr->nSondes; i++) nearOrder[nearCount++] = i;
    } else if (shTab == 1) {
        for (int i = 0; i < netr->nLanded; i++)
            if (shLanded(netr->landed[i], now)) nearOrder[nearCount++] = i;
    } else if (shTab == 2) {
        for (int i = 0; i < netr->nLaunch; i++) nearOrder[nearCount++] = i; // already in time order
        return;
    } else {
        return;
    }
    // Each distance once (this runs at every redraw of the page), then an insertion sort on them.
    const ShSonde *arr = shTab == 0 ? netr->sondes : netr->landed;
    static float dist[NET_MAX_LANDED + NET_MAX_LAUNCH];
    for (int k = 0; k < nearCount; k++)
        dist[k] = (float)geo_distance_m(nearRefLat, nearRefLon, arr[nearOrder[k]].lat, arr[nearOrder[k]].lon);
    for (int i = 1; i < nearCount; i++)
        for (int j = i; j > 0 && dist[j] < dist[j - 1]; j--) {
            int t = nearOrder[j];
            nearOrder[j] = nearOrder[j - 1];
            nearOrder[j - 1] = t;
            float u = dist[j];
            dist[j] = dist[j - 1];
            dist[j - 1] = u;
        }
}

static void tuneTo(float mhz, char *m, size_t n, const char *what)
{
    if (mhz >= 400.0f && mhz <= 406.0f && fabs(mhz - cfg.freq) > 0.0005) {
        setFreq(mhz);
        snprintf(m, n, "%s, tuned %.3f", what, mhz);
    } else {
        snprintf(m, n, "%s", what);
    }
}

// A fixed point (predicted landing) becomes the hunting target, like a typed one.
static void targetPoint(double lat, double lon, const char *serial)
{
    manualTrack(lat, lon);
    snprintf(track.id, sizeof(track.id), "%.15s", serial ? serial : "");
    followSerial[0] = 0;
    nTrk = 0, trkGen++;
    saveLastPos();
}

// Follow a sonde of the Near list: SondeHub positions when the radio does not hear it, tuned to its frequency.
void followSonde(const ShSonde &s)
{
    snprintf(followSerial, sizeof(followSerial), "%s", s.serial);
    track.manual = false;
    uint8_t t = sonde_type_from_sondehub(s.type);
    bool typeChanged = cfg.stype == ST_AUTO && t != ST_AUTO && t != rxType;
    if (typeChanged) rxType = t;
    char m[48], w[32];
    snprintf(w, sizeof(w), "following %s", s.serial);
    auto f0 = cfg.freq;
    tuneTo(s.freqMhz, m, sizeof(m), w);
    if (typeChanged && cfg.freq == f0) applyRadio(); // no retune: the radio must still switch decoder
    applyNet();
    setMsg(m);
}

void unfollowSonde()
{
    if (!followSerial[0]) return setMsg("no sonde picked to follow");
    setMsgf("not following %s any more", followSerial);
    followSerial[0] = 0;
}

// Predicted landing of a summary (or its last position) as the target.
void targetSummary(const ShSummary &s)
{
    if (s.havePredLand) targetPoint(s.landLat, s.landLon, s.serial);
    else targetPoint(s.lastLat, s.lastLon, s.serial);
    char m[48], w[40];
    snprintf(w, sizeof(w), "target: %s %s", s.serial, s.havePredLand ? "landing" : "last pos");
    tuneTo(s.freqMhz, m, sizeof(m), w);
    setMsg(m);
}

// Launch with that time in the current list, -1 when it is no longer there.
int launchIndex(uint32_t t)
{
    for (int i = 0; i < netr->nLaunch; i++)
        if (netr->launch[i].time == t) return i;
    return -1;
}

void targetLaunch(int i)
{
    if (i < 0 || i >= netr->nLaunch) return setMsg("launch no longer in the list");
    const NetLaunch &l = netr->launch[i];
    if (!l.pred.ok) return setMsg("no prediction for this launch");
    char m[48];
    targetPoint(l.pred.landLat, l.pred.landLon, "LAUNCH");
    tuneTo(netr->sites[l.site].freqMhz, m, sizeof(m), "target: predicted landing");
    setMsg(m);
}

// Click on a row: Near follows the sonde live (again: stops following); Landed and Launches open the details.
static void nearPick(int i)
{
    if (i < 0 || i >= nearCount) return;
    nearFocus = i;
    if (shTab == 0) {
        const ShSonde &s = netr->sondes[nearOrder[i]];
        if (!strcmp(followSerial, s.serial)) unfollowSonde(); // the followed one again: stop following
        else followSonde(s);
    } else if (shTab == 1) {
        snprintf(detailSerial, sizeof(detailSerial), "%s", netr->landed[nearOrder[i]].serial);
        shDetail = 1;
    } else if (shTab == 2) {
        detailLaunchT = netr->launch[nearOrder[i]].time;
        shDetail = 2;
    }
}

// Search tab: the box to click or tap for typing a serial.
#define SEARCH_BOX_X 12
#define SEARCH_BOX_Y 80
#define SEARCH_BOX_W 296
#define SEARCH_BOX_H 26

// The serial being typed in the Search tab is shown in its box, not in the status bar.
bool searchInBox() { return textEditing && editKind == 5 && screen == SCR_NEARBY && shTab == 3 && !shDetail; }

static void nearStartSearch()
{
    startEdit(5);
}

static void nearSetTab(int t)
{
    if (t == shTab && t == 1) landedIdx = (landedIdx + 1) % 4; // Landed again: next period
    shTab = t;
    nearFocus = 0;
    shDetail = 0;
    if (t == 2) launchGen++;
}

// Click inside the details: make the predicted landing (or the last position) the target.
static void nearDetailAction()
{
    if (shDetail == 1) {
        const ShSummary &s = netr->summary;
        if (!s.ok || strcmp(netr->summaryFor, detailSerial)) return setMsg("no data for this serial yet");
        targetSummary(s);
    } else if (shDetail == 2) {
        targetLaunch(launchIndex(detailLaunchT));
    }
}

// Keys on the SondeHub page; true when used.
bool nearKey(char k)
{
    if (k >= '1' && k <= '4') {
        nearSetTab(k - '1');
        return true;
    }
    if (k == '\r') {
        if (shDetail) nearDetailAction();
        else if (shTab == 3) nearStartSearch();
        else nearPick(nearFocus);
        return true;
    }
    return false;
}

void nearInput(const InputEvent &e)
{
    if (e.type == IN_TAP || e.type == IN_LONG) {
        if (tabHit(e.y)) return nearSetTab(e.x / 80);
        if (shDetail) return nearDetailAction();
        if (shTab == 3) {
            if (e.y >= SEARCH_BOX_Y - 6 && e.y < SEARCH_BOX_Y + SEARCH_BOX_H + 6) nearStartSearch();
            return;
        }
        int top = listTop(nearFocus, NEAR_ROWS);
        if (e.y >= NEAR_Y0 - 1 && e.y < NEAR_Y0 - 1 + NEAR_ROWS * NEAR_ROW_H)
            nearPick(top + (e.y - NEAR_Y0 + 1) / NEAR_ROW_H);
        return;
    }
    if (e.type == IN_LEFT || e.type == IN_RIGHT) {
        if (shDetail) return;
        return nearSetTab((shTab + (e.type == IN_RIGHT ? 1 : 3)) % 4);
    }
    if (e.type == IN_SELECT) {
        if (shDetail) return nearDetailAction();
        if (shTab == 3) return nearStartSearch();
        return nearPick(nearFocus);
    }
    if (shDetail) return;
    nearFocus += e.type == IN_DOWN ? 1 : -1;
    if (nearFocus >= nearCount) nearFocus = nearCount - 1;
    if (nearFocus < 0) nearFocus = 0;
}

// Back on the SondeHub page closes the details first.
bool nearBack()
{
    if (screen != SCR_NEARBY || !shDetail) return false;
    shDetail = 0;
    return true;
}

// "Wed 18 14:00" in local time.
static void localDayTime(uint32_t t, char *b, size_t n)
{
    static const char *const D[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    uint32_t l = t + localOffsetS(t), s = l % 86400;
    int y, m, d;
    tu_civil_from_days((int32_t)(l / 86400), &y, &m, &d);
    snprintf(b, n, "%s %02d %02lu:%02lu", D[tu_weekday(l)], d, (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
}

static void ageShort(long age, char *b, size_t n)
{
    if (age < 0) snprintf(b, n, "?");
    else if (age < 120) snprintf(b, n, "%lds", age);
    else if (age < 7200) snprintf(b, n, "%ldm", age / 60);
    else if (age < 3 * 86400) snprintf(b, n, "%ldh", age / 3600);
    else snprintf(b, n, "%ldd", age / 86400);
}

static void distDir(double lat, double lon, char *b, size_t n)
{
    if (!nearRefOk) {
        snprintf(b, n, "-");
        return;
    }
    double d = geo_distance_m(nearRefLat, nearRefLon, lat, lon) / 1000.0;
    snprintf(b, n, d < 10 ? "%.1fkm %s" : "%.0fkm %s", d, geo_cardinal(geo_bearing_deg(nearRefLat, nearRefLon, lat, lon)));
}

static void drawNearDetail()
{
    char b[80], dd[24], t1[24];
    int y = 46;
    auto line = [&](uint16_t c, const char *s) {
        char t[80];
        snprintf(t, sizeof(t), "%s", s);
        fitText(t, 2, 296); // long site names stay in the card
        cardText(12, y, 296, 2, c, t);
        y += 18;
    };
    // The hint first: the early returns below (waiting, not found) keep it.
    bottomLine(shDetail == 1 ? "click/Enter: target + tune" : "click/Enter: landing as target", UI_LABEL);
    if (shDetail == 1) {
        const ShSummary &s = netr->summary;
        bool have = !strcmp(netr->summaryFor, detailSerial);
        snprintf(b, sizeof(b), "%s  %s", detailSerial, have && s.type[0] ? s.type : "");
        line(UI_ACCENT, b);
        if (!have) return line(UI_LINE, "asking SondeHub...");
        if (!s.ok) return line(UI_WARN, "not found on SondeHub");
        if (s.haveLaunch) {
            localDayTime(s.launchTime, t1, sizeof(t1));
            snprintf(b, sizeof(b), "launch %s  site %s", t1, s.site[0] ? s.site : "?");
            line(UI_TEXT, b);
        }
        if (s.haveBurst) {
            snprintf(b, sizeof(b), "highest %.0f m", s.burstAlt);
            line(UI_TEXT, b);
        }
        if (s.haveLast) {
            long now = netTimeOk() ? (long)time(nullptr) : 0;
            char ag[8];
            ageShort(now && s.lastTime ? now - (long)s.lastTime : -1, ag, sizeof(ag));
            distDir(s.lastLat, s.lastLon, dd, sizeof(dd));
            snprintf(b, sizeof(b), "last %.0f m %+.1f m/s, %s ago", s.lastAlt, s.lastVelV, ag);
            line(UI_TEXT, b);
            snprintf(b, sizeof(b), "  %.5f %.5f  %s", s.lastLat, s.lastLon, dd);
            line(UI_POS, b);
        }
        if (s.havePredLand) {
            distDir(s.landLat, s.landLon, dd, sizeof(dd));
            snprintf(b, sizeof(b), "landing %.5f %.5f  %s", s.landLat, s.landLon, dd);
            line(UI_PRED, b);
        }
        snprintf(b, sizeof(b), "%s   %.3f MHz", s.recovered ? "RECOVERED (reported)" : "not reported recovered", s.freqMhz);
        line(s.recovered ? UI_WARN : UI_LABEL, b);
    } else {
        int li = launchIndex(detailLaunchT);
        if (li < 0) return; // gone from the list meanwhile
        const NetLaunch &l = netr->launch[li];
        const ShSite &st = netr->sites[l.site];
        line(UI_ACCENT, st.name);
        localDayTime(l.time, t1, sizeof(t1));
        snprintf(b, sizeof(b), "launch %s   %.0f km from you", t1, st.distKm);
        line(UI_TEXT, b);
        snprintf(b, sizeof(b), "burst %.0f m  up %.1f  down %.1f m/s", st.burst, st.ascent, st.descent);
        line(UI_LABEL, b);
        if (st.freqMhz > 0) {
            snprintf(b, sizeof(b), "frequency %.3f MHz", st.freqMhz);
            line(UI_TEXT, b);
        }
        bool modelNext = cfg.predWinds != NET_WINDS_SONDE && !l.modelTried && (l.tried || netr->tawhiriDenied);
        if (!l.pred.ok && modelNext) return line(UI_LINE, "prediction: waiting (wind model)...");
        if (!l.pred.ok && netr->tawhiriDenied) return line(UI_WARN, "predictions not available (SondeHub)");
        if (!l.tried && !l.pred.ok) return line(UI_LINE, "prediction: waiting...");
        if (!l.pred.ok) return line(UI_WARN, "no prediction (beyond the weather data?)");
        line(UI_LABEL, l.model ? "landing (wind model)" : "landing (SondeHub)");
        distDir(l.pred.landLat, l.pred.landLon, dd, sizeof(dd));
        snprintf(b, sizeof(b), "  %.4f %.4f  %s", l.pred.landLat, l.pred.landLon, dd);
        line(UI_PRED, b);
        localDayTime(l.pred.landTime, t1, sizeof(t1));
        snprintf(b, sizeof(b), "at about %s", t1);
        line(UI_TEXT, b);
    }
}

void drawNearby()
{
    static const char *const TAB[4] = {"Near", "Landed", "Launches", "Search"};
    char b[80];
    drawStatusBar();
    nearSort();
    if (nearFocus >= nearCount) nearFocus = nearCount ? nearCount - 1 : 0;
    // Tabs.
    for (int t = 0; t < 4; t++) {
        if (t == 1) snprintf(b, sizeof(b), "Landed %s", LANDED_PERIOD_NAME[landedIdx]);
        else snprintf(b, sizeof(b), "%s", TAB[t]);
        drawTab(t, b, t == shTab);
    }
    cardFrame(4, 42, 312, 172);
    if (!cfg.net) {
        cardText(12, 60, 296, 2, UI_LINE, "Internet is off: settings, tab Network.");
        cardText(12, 80, 296, 2, UI_LINE, "Use the phone hotspot as Wi-Fi (same tab).");
        return bottomLine("SondeHub is only read, never written", UI_LABEL);
    }
    if (shDetail) return drawNearDetail();
    long now = netTimeOk() ? (long)time(nullptr) : 0;
    if (shTab == 3) {
        // The field opens only when asked: opening the tab never traps the keys in typing.
        cardText(12, 54, 296, 2, UI_TEXT, "Search a sonde by its serial number.");
        bool typing = searchInBox();
        gfx.fillRoundRect(SEARCH_BOX_X, SEARCH_BOX_Y, SEARCH_BOX_W, SEARCH_BOX_H, 4, UI_BG);
        gfx.drawRoundRect(SEARCH_BOX_X, SEARCH_BOX_Y, SEARCH_BOX_W, SEARCH_BOX_H, 4, typing ? UI_ACCENT : UI_LINE);
        if (typing) gfx.drawRoundRect(SEARCH_BOX_X + 1, SEARCH_BOX_Y + 1, SEARCH_BOX_W - 2, SEARCH_BOX_H - 2, 3, UI_ACCENT);
        gfx.setViewport(SEARCH_BOX_X + 8, SEARCH_BOX_Y + 5, SEARCH_BOX_W - 16, 16);
        gfx.setTextDatum(TL_DATUM);
        gfx.setTextPadding(0);
        if (typing) {
            char t[40];
            snprintf(t, sizeof(t), "%s%s", textInput.c_str(), (millis() / 500) % 2 ? "_" : " ");
            gfx.setTextColor(UI_TEXT, UI_BG);
            gfx.drawString(t, 0, 0, 2);
        } else {
            gfx.setTextColor(UI_LINE, UI_BG);
            gfx.drawString("serial, e.g. X1422184", 0, 0, 2);
        }
        gfx.resetViewport();
        if (typing) {
            cardText(12, 118, 296, 2, UI_LABEL, "Enter: search   Esc: cancel");
            return bottomLine("type the serial number", UI_LABEL);
        }
        cardText(12, 118, 296, 2, UI_LABEL, "Click or tap the box to type the serial,");
        cardText(12, 136, 296, 2, UI_LABEL, "then Enter.");
        return bottomLine("click: type a serial", UI_LABEL);
    }
    uint32_t got = shTab == 0 ? netr->sondesMs : shTab == 1 ? (netr->landedLast == LANDED_PERIOD_S[landedIdx] ? netr->landedMs : 0)
                                                          : (netr->nSites || netr->nLaunch ? 1 : 0);
    if (!got)
        cardText(12, 60, 296, 2, UI_LINE,
                 !netTimeOk() ? "waiting for internet..." : netHaveCentre() ? "asking SondeHub..." : "waiting for a position (GPS or a sonde)");
    else if (!nearCount) {
        char e[48];
        if (shTab == 2) snprintf(e, sizeof(e), "no launch sites within 400 km");
        else if (shTab == 0) snprintf(e, sizeof(e), "no sondes within %u km in the last 3 h", RADIUS_KM[cfg.nearR]);
        else snprintf(e, sizeof(e), "none within %u km in this period", RADIUS_KM[cfg.landR]);
        cardText(12, 60, 296, 2, UI_LINE, e);
    }
    int top = listTop(nearFocus, NEAR_ROWS);
    const char *fid = followId();
    static uint32_t launchListMs = 0; // long site names scroll from the moment the tab is opened
    static uint8_t lastTab = 0xFF;
    if (shTab != lastTab) {
        lastTab = shTab;
        launchListMs = millis();
    }
    for (int r = 0; r < NEAR_ROWS && top + r < nearCount; r++) {
        int i = top + r, y = NEAR_Y0 + r * NEAR_ROW_H;
        bool sel = i == nearFocus;
        uint16_t bg = sel ? UI_LINE : UI_PANEL, col = UI_TEXT;
        if (sel) rowHighlight(y, NEAR_ROW_H);
        char dd[24], ag[8];
        // Columns at fixed places: the font is proportional, padding with spaces does not line them up.
        auto col2 = [&](const char *t, int x, int w, bool right) {
            char c[32];
            snprintf(c, sizeof(c), "%s", t);
            fitText(c, 2, w);
            gfx.setTextDatum(right ? TR_DATUM : TL_DATUM);
            gfx.drawString(c, right ? x + w : x, y, 2);
            gfx.setTextDatum(TL_DATUM);
        };
        gfx.setTextPadding(0);
        if (shTab == 2) {
            const NetLaunch &l = netr->launch[nearOrder[i]];
            char when[24];
            localDayTime(l.time, when, sizeof(when));
            if (l.pred.ok) distDir(l.pred.landLat, l.pred.landLon, dd, sizeof(dd));
            else snprintf(dd, sizeof(dd), netr->tawhiriDenied ? "n/a" : l.tried ? "no pred." : "...");
            gfx.setTextColor(l.pred.ok ? UI_TEXT : UI_LABEL, bg);
            col2(when, 10, 88, false);
            // Site name without the country ("Trapani / Birgi (Italy)"): all the sites are near. A name still too
            // long scrolls in its column.
            char nm[sizeof(netr->sites[0].name)];
            snprintf(nm, sizeof(nm), "%s", netr->sites[l.site].name);
            char *par = strstr(nm, " (");
            if (par && nm[strlen(nm) - 1] == ')') *par = 0;
            drawScrolling(nm, 102, y, 110, 2, launchListMs);
            col2(dd, 216, 92, true);
        } else {
            const ShSonde &s = (shTab == 0 ? netr->sondes : netr->landed)[nearOrder[i]];
            distDir(s.lat, s.lon, dd, sizeof(dd));
            ageShort(now && s.time ? now - (long)s.time : -1, ag, sizeof(ag));
            col = !strcmp(s.serial, fid) ? UI_GOOD : shTab == 0 && s.velV < -1.5f ? UI_WARN : UI_TEXT;
            gfx.setTextColor(col, bg);
            char a[16], v[12];
            snprintf(a, sizeof(a), "%.0fm", s.alt);
            snprintf(v, sizeof(v), "%+.1f", s.velV);
            col2(s.serial, 10, 74, false);
            col2(dd, 86, 76, false);
            col2(a, 164, 54, true);
            col2(v, 222, 40, true);
            col2(ag, 266, 42, true);
        }
    }
    if (shTab == 0) snprintf(b, sizeof(b), "click: follow / stop   (last 3 h)");
    else if (shTab == 1) snprintf(b, sizeof(b), "click: details   2 again: period");
    else snprintf(b, sizeof(b), "next %s, sites within 400 km", LAUNCH_H_NAME[cfg.launchH]);
    bottomLine(b, UI_LABEL);
}
