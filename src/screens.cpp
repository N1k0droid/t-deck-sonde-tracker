// T-Deck SondeTracker - the pages on the screen: status bar, bottom bar, Yes / No questions, Hunt, Info,
// approach, settings page with its lists, About, map, QR code, map download, Home, GPS; drawUi() draws the page.
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.h"


// ---- Display ----

static void uiLine(int row, uint16_t color, const String &text)
{
    const int h = 16; // 13 rows end above the bottom bar
    gfx.setTextColor(color, UI_BG);
    gfx.setTextPadding(320);
    gfx.drawString(text, 2, 2 + row * h, 2);
}

// Battery, temperature and config data collected from the calibration subframes.
// RS41 temperature ("12.3C" or "--") and kill timer ("12m", with seconds while counting down, "off", "?").
static void rs41TempKill(char t[12], char kill[16], bool seconds)
{
    float degC;
    int kt, cd;
    snprintf(t, 12, "--");
    snprintf(kill, 16, "?");
    if (rs41_temperature(&calib, &last, &degC)) snprintf(t, 12, "%.1fC", degC);
    if (rs41_calib_countdown(&calib, &cd) && cd >= 0) {
        if (seconds) snprintf(kill, 16, "%dm%02ds", cd / 60, cd % 60);
        else snprintf(kill, 16, "%dm", cd / 60);
    } else if (rs41_calib_kill_timer(&calib, &kt)) {
        if (kt < 0) snprintf(kill, 16, "off");
        else snprintf(kill, 16, "%dm", kt / 60);
    }
}

static bool sondeStatusText(char *b, size_t n)
{
    b[0] = 0;
    if (!haveLast || !last.frameCrcOk) return false;
    char t[12], tx[12] = "--", kill[16];
    uint32_t khz;
    rs41TempKill(t, kill, true);
    if (rs41_calib_freq_khz(&calib, &khz)) snprintf(tx, sizeof(tx), "%.3f", khz / 1000.0);
    snprintf(b, n, "%.1fV %s cal %d/%d TX %s kill %s", last.battV, t, calib.nHave, RS41_CAL_FRAMES, tx, kill);
    return true;
}

// ---- Hunt screen ----

#define ARROW_CX 258
#define ARROW_CY 70
#define ARROW_R 44

void huntText(int x, int y, int w, uint8_t font, uint16_t color, const char *text)
{
    gfx.setTextColor(color, UI_BG);
    gfx.setTextPadding(w);
    gfx.drawString(text, x, y, font);
}

// One line centred on the screen; the rest of the row is cleared.
static void centerText(int y, uint8_t font, uint16_t color, const char *text)
{
    gfx.setTextColor(color, UI_BG);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(320);
    gfx.drawString(text, 160, y, font);
    gfx.setTextDatum(TL_DATUM);
}

// ---- Cards and status bar ----

// Lists that scroll to keep the selected row visible: first row shown, and the selected row's background.
int listTop(int focus, int rows) { return focus >= rows ? focus - rows + 1 : 0; }
void rowHighlight(int y, int h) { gfx.fillRect(6, y - 1, 308, h, UI_LINE); }
#define POP_Y0 28    // lists over the settings page (presets, time zones): first row
#define POP_ROW_H 20 // and row height
// Row of a popup list under a tap at y, -1 above the list.
int popRowAt(int y, int top) { return y >= POP_Y0 - 1 ? top + (y - POP_Y0 + 1) / POP_ROW_H : -1; }

// Tab bars (settings, SondeHub page): four tabs 80 px wide under the status bar.
#define TAB_Y 22
#define TAB_H 18
bool tabHit(int y) { return y >= TAB_Y && y < TAB_Y + TAB_H; }
void drawTab(int t, const char *label, bool on)
{
    gfx.fillRoundRect(t * 80 + 2, TAB_Y, 76, TAB_H, 4, on ? UI_LINE : UI_PANEL);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(on ? UI_TEXT : UI_LABEL, on ? UI_LINE : UI_PANEL);
    gfx.drawString(label, t * 80 + 40, TAB_Y + 2, 2);
    gfx.setTextDatum(TL_DATUM);
}

void cardFrame(int x, int y, int w, int h)
{
    gfx.fillRoundRect(x, y, w, h, 5, UI_PANEL);
}

// Panel of a list opened over the settings page: the tab bar under it is cleared first, else its edges
// show at the sides and in the rounded corners.
static void popFrame()
{
    gfx.fillRect(0, 21, 320, 193, UI_BG);
    cardFrame(4, 21, 312, 193);
}

void cardText(int x, int y, int w, uint8_t font, uint16_t color, const char *text)
{
    gfx.setTextColor(color, UI_PANEL);
    gfx.setTextPadding(w);
    gfx.drawString(text, x, y, font);
}

// ---- A Yes / No question over any page. No is chosen until the user moves to Yes: Enter or a tap
// outside the buttons answer No, y / n answer at once. ----
uint8_t askKind = ASK_NONE;
bool askYes = false; // the button in focus
char askLine1[48] = "", askLine2[160] = ""; // line 2 may hold several lines ('\n')
uint8_t askExtra = 0;                           // lines of line 2 after the first
char askAltKey = 0; // a third answer, by a key only (e.g. 'm'); 0 = none
#define ASK_H (104 + ASK_LINE_H * askExtra)

void askOpen(uint8_t kind, const char *line1, const char *line2)
{
    askKind = kind;
    askYes = false;
    snprintf(askLine1, sizeof(askLine1), "%s", line1);
    snprintf(askLine2, sizeof(askLine2), "%s", line2);
    askExtra = 0;
    for (const char *s = askLine2; *s; s++) askExtra += *s == '\n';
    askAltKey = 0;
}

// The same with a third answer on a key, told in line 2; Yes in focus when yesFirst.
static void askOpenKey(uint8_t kind, const char *line1, const char *line2, char key, bool yesFirst)
{
    askOpen(kind, line1, line2);
    askAltKey = key;
    askYes = yesFirst;
}

static void drawAsk()
{
    gfx.fillRoundRect(ASK_X - 2, ASK_Y - 2, ASK_W + 4, ASK_H + 4, 7, UI_LINE);
    gfx.fillRoundRect(ASK_X, ASK_Y, ASK_W, ASK_H, 6, UI_PANEL);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_TEXT, UI_PANEL);
    gfx.drawString(askLine1, ASK_X + ASK_W / 2, ASK_Y + 10, 2);
    gfx.setTextColor(UI_LABEL, UI_PANEL);
    {
        char l[sizeof(askLine2)];
        snprintf(l, sizeof(l), "%s", askLine2);
        int y = ASK_Y + 32;
        for (char *s = strtok(l, "\n"); s; s = strtok(nullptr, "\n"), y += ASK_LINE_H)
            gfx.drawString(s, ASK_X + ASK_W / 2, y, 2);
    }
    for (int b = 0; b < 2; b++) {
        bool yes = b == 0, on = yes == askYes;
        int x = yes ? ASK_YES_X : ASK_NO_X;
        gfx.fillRoundRect(x, ASK_BTN_Y, ASK_BTN_W, ASK_BTN_H, 5, on ? UI_ACCENT : UI_BG);
        gfx.setTextColor(on ? UI_BG : UI_TEXT, on ? UI_ACCENT : UI_BG);
        gfx.drawString(yes ? "Yes (y)" : "No (n)", x + ASK_BTN_W / 2, ASK_BTN_Y + 7, 2);
    }
    gfx.setTextDatum(TL_DATUM);
}

// Right-aligned at xr.
static void cardTextR(int xr, int y, int w, uint8_t font, uint16_t color, const char *text)
{
    gfx.setTextDatum(TR_DATUM);
    cardText(xr, y, w, font, color, text);
    gfx.setTextDatum(TL_DATUM);
}

// T-Deck battery, 0..100 %. The ADC pin sees half the cell voltage.
float deckBattV = 0; // smoothed cell voltage, also reported to the apps

// Battery: sampled once a second from the loop (the same smoothing on every page and with the screen off).
void battPoll()
{
    static uint32_t lastMs = 0;
    if (lastMs && millis() - lastMs < 1000) return;
    lastMs = millis();
    float now = analogReadMilliVolts(BOARD_BAT_ADC) * 2 / 1000.0f;
    float &v = deckBattV;
    v = v == 0 ? now : 0.9f * v + 0.1f * now;
}

int deckBattPct()
{
    if (deckBattV == 0) battPoll();
    int p = (int)((deckBattV - 3.3f) / 0.9f * 100.0f);
    return p < 0 ? 0 : p > 100 ? 100 : p;
}

// Status bar places (x, pixels): every tag keeps its own place, empty when off, so nothing moves.
#define SB_SER_X 78  // sonde serial
#define SB_SER_W 86
#define SB_WEB_X 168 // WEB / DBG / padlock
#define SB_UP_X 198  // RS (radiosondy.info) / SH (SondeHub)
#define SB_FI_X 218  // FI (aprs.fi)
#define SB_GPS_X 238
#define SB_BT_X 266
#define SB_SCROLL_PX_S 15    // long serial: scroll speed
#define SB_SCROLL_HOLD 2000  // ms still at the start
#define SB_SCROLL_GAP 24     // pixels between the end and the next start

// A tag centred in its place of w pixels.
static void barTag(int x, int w, uint16_t color, const char *text)
{
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(color, UI_PANEL);
    gfx.drawString(text, x + w / 2, 2, 2);
    gfx.setTextDatum(TL_DATUM);
}

// A text in a box of w pixels at (x, y): when it does not fit (or always, with force) it scrolls slowly, clipped to
// the box. Still for SB_SCROLL_HOLD ms from sinceMs, then it moves and starts again after a gap. The position comes
// from the time, so the regular redraws move it. Colours: the caller's setTextColor().
void drawScrolling(const char *t, int x, int y, int w, uint8_t font, uint32_t sinceMs, bool force)
{
    int tw = gfx.textWidth(t, font);
    int off = 0;
    bool scroll = force || tw > w;
    if (scroll) {
        uint32_t cycle = SB_SCROLL_HOLD + (uint32_t)(tw + SB_SCROLL_GAP) * 1000 / SB_SCROLL_PX_S;
        uint32_t ph = (millis() - sinceMs) % cycle;
        off = ph < SB_SCROLL_HOLD ? 0 : (int)((ph - SB_SCROLL_HOLD) * SB_SCROLL_PX_S / 1000);
    }
    gfx.setTextDatum(TL_DATUM);
    gfx.setTextPadding(0);
    gfx.setViewport(x, y, w, gfx.fontHeight(font));
    gfx.drawString(t, -off, 0, font);
    if (scroll && off > 0) gfx.drawString(t, tw + SB_SCROLL_GAP - off, 0, font);
    gfx.resetViewport();
}

// The serial in its place; one longer than 8 characters (or wider than the place) scrolls, never over the tags.
static void drawSerial(const char *t)
{
    static char shown[96] = ""; // as long as the callers' text: a shorter copy never matches and never scrolls
    static uint32_t startMs = 0;
    if (strcmp(shown, t)) {
        snprintf(shown, sizeof(shown), "%s", t);
        startMs = millis();
    }
    gfx.setTextColor(UI_TEXT, UI_PANEL);
    drawScrolling(t, SB_SER_X, 2, SB_SER_W, 2, startMs, strlen(t) > 8);
}

void drawStatusBar()
{
    char b[96];
    gfx.fillRect(0, 0, 320, 20, UI_PANEL);
    if (textEditing && !wifiPassOpen && !searchInBox()) {
        // The label, then the end of what is typed: a long URL, token or password keeps its cursor in view.
        snprintf(b, sizeof(b), "%s> ", EDIT_LABEL[editKind]);
        int lw = gfx.textWidth(b, 2);
        char t[72];
        snprintf(t, sizeof(t), "%s_", textInput.c_str());
        fitText(t, 2, 312 - lw, true);
        snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s", t);
        cardText(4, 2, 316, 2, UI_MSG, b);
        return;
    }
    // Frame light: green while frames arrive, then the warning colour, then red when they stop.
    uint32_t age = millis() - lastOkMs;
    uint16_t dot = !haveLast ? UI_LINE : age < 1500 ? UI_GOOD : age < 10000 ? UI_WARN : UI_BAD;
    gfx.fillCircle(9, 10, 4, dot);
    snprintf(b, sizeof(b), "%.3f", cfg.freq);
    cardText(18, 2, 50, 2, UI_ACCENT, b);
    if (!radioOk) cardText(SB_SER_X, 2, SB_SER_W, 2, UI_BAD, "RADIO ERR");
    else {
        snprintf(b, sizeof(b), "%s", track.manual ? "TARGET" : huntId()[0] ? huntId() : "no sonde");
        drawSerial(b);
    }
    if (screenLocked) { // padlock in place of WEB / DBG
        int lx = SB_WEB_X + 7;
        gfx.drawRoundRect(lx + 2, 2, 10, 12, 4, UI_WARN); // shackle
        gfx.drawRoundRect(lx + 3, 3, 8, 10, 3, UI_WARN);
        gfx.fillRoundRect(lx, 8, 14, 10, 2, UI_WARN); // body
        gfx.fillRect(lx + 6, 11, 2, 4, UI_PANEL);     // keyhole
    } else if (cfg.dbgServer || cfg.webUi) {
        barTag(SB_WEB_X, 26, UI_ACCENT, cfg.dbgServer ? "DBG" : "WEB");
    }
    // Uploads, each in its own place so nothing moves: radiosondy.info and SondeHub share one (SondeHub is
    // suspended; both on: stacked in the small font), aprs.fi has its own.
    if (cfg.aprsUp && cfg.shUpload) {
        gfx.setTextPadding(0);
        gfx.setTextDatum(TC_DATUM);
        gfx.setTextColor(UI_BAD, UI_PANEL);
        gfx.drawString("RS", SB_UP_X + 9, 1, 1);
        gfx.drawString("SH", SB_UP_X + 9, 11, 1);
        gfx.setTextDatum(TL_DATUM);
    } else if (cfg.aprsUp || cfg.shUpload) {
        barTag(SB_UP_X, 18, UI_BAD, cfg.aprsUp ? "RS" : "SH");
    }
    if (cfg.aprsFi) barTag(SB_FI_X, 18, UI_BAD, "FI");
    if (gpsSeen) snprintf(b, sizeof(b), "G%u", nmea.fix.sats);
    else snprintf(b, sizeof(b), "G--");
    cardText(SB_GPS_X, 2, 26, 2, myFixOk() ? UI_GOOD : gpsSeen ? UI_WARN : UI_LABEL, b);
    if (cfg.apps) {
        // BT: grey while waiting, blue once an app is linked (Bluetooth or the Wi-Fi rdz link).
        BleStatus bs;
        ble_status(&bs);
        bool linked = bs.subscribed || rdz_link_client();
        barTag(SB_BT_X, 18, linked ? UI_BT : UI_LABEL, "BT");
    }
    int pct = deckBattPct();
    int w = pct * 18 / 100;
    gfx.drawRect(286, 5, 22, 10, UI_DIM);
    gfx.fillRect(308, 8, 2, 4, UI_DIM);
    gfx.fillRect(288, 7, w, 6, pct > 30 ? UI_GOOD : pct > 15 ? UI_WARN : UI_BAD);
    gfx.fillRect(288 + w, 7, 18 - w, 6, UI_PANEL);
}

// ---- Bottom bar: Back on the left, Home on the right, the page's text in between ----
#define NAV_Y 216 // the pages end by row 215: buttons and text (217-234) sit in the middle of the space below
#define NAV_BTN_W 36

// Text for the bottom bar; a pending message wins over it when the bar is drawn.
void bottomLine(const char *text, uint16_t color)
{
    snprintf(navText, sizeof(navText), "%s", text);
    navColor = color;
}

static void drawNavBar()
{
    gfx.fillRect(0, NAV_Y, 320, 240 - NAV_Y, UI_BG);
    if (screen != SCR_HOME) {
        // Back: a left-pointing arrow.
        gfx.fillRoundRect(2, NAV_Y + 1, NAV_BTN_W, 18, 4, UI_PANEL);
        gfx.fillTriangle(12, NAV_Y + 10, 20, NAV_Y + 4, 20, NAV_Y + 16, UI_ACCENT);
        gfx.fillRect(20, NAV_Y + 8, 9, 4, UI_ACCENT);
        // Home: a small house.
        int hx = 320 - 2 - NAV_BTN_W;
        gfx.fillRoundRect(hx, NAV_Y + 1, NAV_BTN_W, 18, 4, UI_PANEL);
        int cx = hx + NAV_BTN_W / 2;
        gfx.fillTriangle(cx - 8, NAV_Y + 10, cx, NAV_Y + 3, cx + 8, NAV_Y + 10, UI_ACCENT);
        gfx.fillRect(cx - 5, NAV_Y + 10, 10, 7, UI_ACCENT);
        gfx.fillRect(cx - 1, NAV_Y + 13, 3, 4, UI_PANEL);
    }
    bool m = msgActive();
    int x = screen == SCR_HOME ? 6 : NAV_BTN_W + 8;
    int w = screen == SCR_HOME ? 308 : 320 - 2 * (NAV_BTN_W + 8);
    if (!sdOk) {
        // No card (or a broken one): NO SD blinking at the right, just before the place of Home, on every page. Its
        // place stays reserved while it is off, so the page text does not move.
        int xr = 320 - 2 - NAV_BTN_W - 4;
        if ((millis() / 600) % 2 == 0) {
            gfx.setTextDatum(TR_DATUM);
            gfx.setTextPadding(0);
            gfx.setTextColor(UI_BAD, UI_BG);
            gfx.drawString("NO SD", xr, NAV_Y + 2, 2);
            gfx.setTextDatum(TL_DATUM);
        }
        w = xr - gfx.textWidth("NO SD", 2) - 6 - x;
    }
    gfx.setTextColor(m ? UI_MSG : navColor, UI_BG);
    gfx.setTextPadding(w);
    gfx.setViewport(x, NAV_Y, w, 240 - NAV_Y); // long texts are cut, they do not run over the buttons
    gfx.drawString(m ? uiMsg : navText, 0, 2, 2);
    gfx.resetViewport();
    gfx.setTextPadding(0);
}

// Compass ring with the pointing arrow.
// angleDeg, northDeg: clockwise from screen top (northDeg is minus the direction of travel, or 0 in N UP).
static void drawArrow(bool have, double angleDeg, bool headingUp, double northDeg)
{
    auto px = [&](float ang, float r) { return (int)lroundf(ARROW_CX + sinf(ang) * r); };
    auto py = [&](float ang, float r) { return (int)lroundf(ARROW_CY - cosf(ang) * r); };
    gfx.fillCircle(ARROW_CX, ARROW_CY, ARROW_R, UI_PANEL);
    gfx.drawCircle(ARROW_CX, ARROW_CY, ARROW_R, UI_LINE);
    gfx.drawCircle(ARROW_CX, ARROW_CY, ARROW_R - 1, UI_LINE);
    float north = (float)geo_norm360(northDeg) * DEG_TO_RAD;
    for (int d = 0; d < 360; d += 30) {
        float a = north + d * DEG_TO_RAD;
        float inner = d % 90 == 0 ? ARROW_R - 9 : ARROW_R - 6;
        gfx.drawLine(px(a, ARROW_R - 3), py(a, ARROW_R - 3), px(a, inner), py(a, inner), UI_LABEL);
    }
    // Cardinal points just inside the ticks; N stands out.
    static const char *const CARD[4] = {"N", "E", "S", "W"};
    gfx.setTextDatum(MC_DATUM);
    gfx.setTextPadding(0);
    for (int k = 0; k < 4; k++) {
        float a = north + k * (PI / 2);
        gfx.setTextColor(k == 0 ? UI_BAD : UI_LABEL, UI_PANEL);
        gfx.drawString(CARD[k], px(a, ARROW_R - 15), py(a, ARROW_R - 15), k == 0 ? 2 : 1);
    }
    gfx.setTextDatum(TL_DATUM);
    if (headingUp) { // marker of the direction of travel, at the top
        gfx.fillTriangle(ARROW_CX, ARROW_CY - ARROW_R + 4, ARROW_CX - 5, ARROW_CY - ARROW_R - 5, ARROW_CX + 5,
                         ARROW_CY - ARROW_R - 5, UI_ACCENT);
    }
    if (have) {
        int step = ((int)lround(geo_norm360(angleDeg) / 3.0) * 3) % 360; // 3-degree steps: no jitter
        float a = (float)step * DEG_TO_RAD;
        float rt = ARROW_R - 12, rw = ARROW_R * 0.55f, rn = ARROW_R * 0.2f;
        uint16_t col = headingUp ? UI_GOOD : UI_POS;
        int tx = px(a, rt), ty = py(a, rt);
        int nx = px(a + PI, rn), ny = py(a + PI, rn);
        gfx.fillTriangle(tx, ty, px(a + 2.6f, rw), py(a + 2.6f, rw), nx, ny, col);
        gfx.fillTriangle(tx, ty, px(a - 2.6f, rw), py(a - 2.6f, rw), nx, ny, col);
    }
    gfx.fillCircle(ARROW_CX, ARROW_CY, 3, UI_BG);
}

bool trackStale()
{
    return !track.manual && !track.restored && millis() - track.ms > 10000;
}

static void ageText(char *b, size_t n)
{
    if (track.manual) snprintf(b, n, "manual target");
    else if (track.restored) snprintf(b, n, "saved position");
    else snprintf(b, n, "age %lu s", (unsigned long)((millis() - track.ms) / 1000));
}

// What the receiver is listening for, while no frame has been decoded.
const char *waitText()
{
    static char b[40];
    if (typeRotates()) snprintf(b, sizeof(b), "listening: %s (auto)", sonde_type_name(rxType));
    else snprintf(b, sizeof(b), "waiting for %s frames", sonde_type_name(rxType));
    return b;
}

// Battery, temperature, kill timer, ozone and calibration of the last frame (Hunt page and web).
void sondeInfoLine(char *b, size_t n)
{
    if (haveLast && last.frameCrcOk && last.sondeType != ST_RS41) {
        if (last.battV > 0) snprintf(b, n, "%s  %.1fV", last.model, last.battV);
        else snprintf(b, n, "%s", last.model);
    } else if (haveLast && last.frameCrcOk) {
        char t[12], kill[16];
        rs41TempKill(t, kill, false);
        int k = last.o3Valid ? snprintf(b, n, "%.1fV %s kill %s O3 %.1f", last.battV, t, kill, last.o3Mpa)
                             : snprintf(b, n, "%.1fV  %s  kill %s", last.battV, t, kill);
        if (calib.nHave < RS41_CAL_FRAMES && k > 0 && (size_t)k < n) snprintf(b + k, n - k, "  cal %d", calib.nHave);
    } else {
        b[0] = 0;
    }
}

// Altitude (on the ellipsoid) below which the sonde drops under the radio horizon, -1 when not worth saying.
// 4/3 earth radio horizon, observer 2 m above ground, flat terrain at own altitude.
double signalLostM(double sdist)
{
    if (sdist < 0) return -1;
    double reach = sdist / 1000.0 / 4.12 - 1.41;
    double hLost = reach > 0 ? reach * reach : 0;
    return hLost > 20 ? nmea.fix.altM + nmea.fix.geoidSepM + hLost : -1;
}

static void drawHunt()
{
    char b[96];
    bool me = myFixOk();
    const GpsFix &g = nmea.fix;

    cardFrame(4, 24, 192, 94);
    cardFrame(4, 122, 116, 44);
    cardFrame(124, 122, 96, 44);
    cardFrame(224, 122, 92, 44);
    cardFrame(4, 170, 172, 42);
    cardFrame(180, 170, 64, 42);
    cardFrame(248, 170, 68, 42);
    cardText(10, 126, 0, 1, UI_LABEL, "ALTITUDE");
    cardText(130, 126, 0, 1, UI_LABEL, "V-SPEED");
    cardText(230, 126, 0, 1, UI_LABEL, "H-SPEED");
    cardText(186, 174, 0, 1, UI_LABEL, "SIGNAL");
    cardText(254, 174, 0, 1, UI_LABEL, "ME");
    cardText(102, 146, 0, 2, UI_LABEL, "m");
    cardText(196, 152, 0, 1, UI_LABEL, "m/s");
    cardText(294, 152, 0, 1, UI_LABEL, "m/s");
    drawStatusBar();

    // Distance card.
    double dist = -1, sdist = -1, brg = 0, elev = 0;
    bool toPred = false;
    if (track.have && me) {
        geo_dist_brg(g.lat, g.lon, track.lat, track.lon, &dist, &brg);
        sdist = dist;
        // Sonde altitude is ellipsoidal, NMEA altitude is MSL: compare on the ellipsoid.
        elev = geo_elevation_deg(dist, track.alt - (g.altM + g.geoidSepM));
        double pl, pn;
        int eta;
        bool fromSh;
        toPred = navPred && bestPred(&pl, &pn, &eta, &fromSh);
        if (toPred) {
            geo_dist_brg(g.lat, g.lon, pl, pn, &dist, &brg);
        }
    }
    cardText(10, 28, 110, 1, toPred ? (predSrc == PSRC_SRV ? UI_WARN : UI_PRED) : UI_LABEL,
             toPred ? (predSrc == PSRC_SRV ? "TO SERVER LANDING" : "TO LANDING POINT")
                    : track.manual ? "TO TARGET" : "DISTANCE");
    gfx.setTextPadding(0);
    if (dist >= 0) {
        const char *unit = "km";
        if (dist < 1000.0) {
            snprintf(b, sizeof(b), "%.0f", dist);
            unit = "m";
        } else if (dist < 100000.0) {
            snprintf(b, sizeof(b), "%.2f", dist / 1000.0);
        } else {
            snprintf(b, sizeof(b), "%.0f", dist / 1000.0);
        }
        gfx.setTextColor(UI_TEXT, UI_PANEL);
        int w = gfx.drawString(b, 10, 40, 6);
        gfx.fillRect(10 + w, 40, 184 - w, 48, UI_PANEL);
        gfx.setTextColor(UI_DIM, UI_PANEL);
        gfx.drawString(unit, 14 + w, 60, 4);
        snprintf(b, sizeof(b), "%03.0f %s", brg, geo_cardinal(brg));
        cardText(10, 90, 100, 4, UI_TEXT, b);
        if (toPred) b[0] = 0;
        else snprintf(b, sizeof(b), "elev %+.0f", elev);
#if PRED_SERVER
        if (toPred && predSrc == PSRC_SRV && psRes.pred.conf >= 0) { // confidence and expected error
            if (psRes.pred.m50Km >= 0) snprintf(b, sizeof(b), "%d%% %.1fkm", psRes.pred.conf, psRes.pred.m50Km);
            else snprintf(b, sizeof(b), "%d%%", psRes.pred.conf);
        }
#endif
        cardTextR(190, 96, 78, 2, UI_LABEL, b);
        bool headingUp = ownHeadingOk();
        drawArrow(true, headingUp ? brg - ownHeading : brg, headingUp, headingUp ? -ownHeading : 0);
    } else {
        gfx.setTextColor(UI_LINE, UI_PANEL);
        int w = gfx.drawString("---", 10, 40, 6);
        gfx.fillRect(10 + w, 40, 184 - w, 48, UI_PANEL);
        gfx.fillRect(10, 90, 184, 26, UI_PANEL);
        cardText(10, 96, 180, 2, UI_WARN,
                 track.have ? "no own GPS fix" : haveLast ? "sonde has no GPS fix" : waitText());
        drawArrow(false, 0, ownHeadingOk(), ownHeadingOk() ? -ownHeading : 0);
    }

    // Compass mode, always spelled out: the arrow means two different things.
    if (dist >= 0) {
        bool ahead = ownHeadingOk();
        gfx.setTextDatum(TR_DATUM);
        gfx.setTextPadding(0);
        gfx.setTextColor(ahead ? UI_GOOD : UI_POS, UI_BG);
        gfx.drawString(ahead ? "AHEAD" : "N UP", 318, 25, 1);
        gfx.setTextDatum(TL_DATUM);
    }

    // Altitude and speeds.
    bool live = track.have && !track.manual;
    if (live) {
        snprintf(b, sizeof(b), "%.0f", track.alt);
        cardText(10, 138, 90, 4, UI_TEXT, b);
        snprintf(b, sizeof(b), "%+.1f", track.vV);
        cardText(130, 138, 64, 4, track.vV > 0.5f ? UI_GOOD : track.vV < -0.5f ? UI_WARN : UI_TEXT, b);
        snprintf(b, sizeof(b), track.vH < 100.0f ? "%.1f" : "%.0f", track.vH);
        cardText(230, 138, 62, 4, UI_TEXT, b);
        snprintf(b, sizeof(b), "%s %03.0f", geo_cardinal(track.vDir), track.vDir);
        cardTextR(310, 126, 36, 1, UI_LABEL, b);
    } else {
        cardText(10, 138, 90, 4, UI_LINE, "--");
        cardText(130, 138, 64, 4, UI_LINE, "--");
        cardText(230, 138, 62, 4, UI_LINE, "--");
        cardTextR(310, 126, 36, 1, UI_LABEL, "");
    }

    // Sonde position card.
    cardText(10, 174, 70, 1, track.fromNet ? UI_ACCENT : UI_LABEL,
             track.manual ? "TARGET" : track.fromNet ? "SONDE (NET)" : haveLast ? last.model : "SONDE");
    if (track.manual) snprintf(b, sizeof(b), "typed in");
    else if (track.restored) snprintf(b, sizeof(b), "saved");
    else if (track.have && track.fromNet) snprintf(b, sizeof(b), "net  age %lu s", (unsigned long)((millis() - track.ms) / 1000));
    else if (track.have) snprintf(b, sizeof(b), "%u sat  age %lu s", track.sats, (unsigned long)((millis() - track.ms) / 1000));
    else b[0] = 0;
    cardTextR(170, 174, 90, 1, trackStale() && track.have ? UI_BAD : UI_LABEL, b); // 80..170: the label stays
    if (track.have) {
        snprintf(b, sizeof(b), "%.5f %.5f", track.lat, track.lon);
        cardText(10, 184, 160, 2, UI_POS, b);
    } else {
        cardText(10, 184, 160, 2, UI_LINE, "no position");
    }
    sondeInfoLine(b, sizeof(b));
    fitText(b, 1, 162); // stays in its card, before the SIGNAL one
    cardText(10, 202, 160, 1, UI_LABEL, b);

    // Signal card: the level, then five bars from the last frame level (drawn after it: its padding would cut
    // the fifth bar).
    if (haveLast) snprintf(b, sizeof(b), "%.0f", lastRssi);
    else snprintf(b, sizeof(b), "--");
    cardTextR(240, 186, 28, 2, UI_TEXT, b);
    int lvl = haveLast ? (int)((lastRssi + 118.0f) / 14.0f) + 1 : 0;
    if (lvl > 5) lvl = 5;
    for (int i = 0; i < 5; i++) {
        int h = 4 + 3 * i;
        gfx.fillRect(186 + 6 * i, 200 - h, 4, h, i < lvl ? UI_GOOD : UI_LINE);
    }
    if (stats.sync) snprintf(b, sizeof(b), "ok %lu%%", (unsigned long)(100 * stats.eccOk / stats.sync));
    else b[0] = 0;
    cardText(186, 203, 54, 1, UI_LABEL, b);

    // Own GPS card.
    if (me) {
        snprintf(b, sizeof(b), "%u sat", g.sats);
        cardText(254, 186, 58, 2, UI_TEXT, b);
        snprintf(b, sizeof(b), "%.0f km/h", g.speedKmh);
        cardText(254, 203, 58, 1, UI_LABEL, b);
    } else {
        cardText(254, 186, 58, 2, UI_WARN, gpsSeen ? "no fix" : "no GPS");
        if (gpsSeen) snprintf(b, sizeof(b), "%u sat", g.sats);
        else b[0] = 0;
        cardText(254, 203, 58, 1, UI_LABEL, b);
    }

    // Bottom line: message, landing prediction (alternating with the radio horizon), or key hints.
    uint16_t col = UI_LABEL;
    if (sdist >= 0 && !ownHeadingOk()) {
        snprintf(b, sizeof(b), "N UP: screen top = north, or walk");
        col = UI_POS;
    } else {
        snprintf(b, sizeof(b), "f freq  x scan  t target");
    }
    double pl, pn;
    int eta;
    bool fromSh;
    if (bestPred(&pl, &pn, &eta, &fromSh)) {
        double lostM = signalLostM(sdist);
        if (lostM > 0 && (millis() / 4000) % 2) {
            snprintf(b, sizeof(b), "signal lost below ~%.0f m", lostM);
        } else {
            snprintf(b, sizeof(b), "%s %.4f %.4f in %dm%02ds", predLabel(), pl, pn, eta / 60, eta % 60);
        }
        col = predSrc == PSRC_SRV ? UI_WARN : fromSh ? UI_ACCENT : UI_PRED;
    }
    bottomLine(b, col);
}

// The Info page as lines (row, colour, text): drawn on the screen, sent to the web page.
void diagLines(const std::function<void(int, uint16_t, const String &)> &line, bool forWeb)
{
    char b[96];
    snprintf(b, sizeof(b), "SondeTracker v%s  SX1262%s  SD%s", FW_NAME, radioOk ? "" : " ERR", sdOk ? "" : " no");
    line(0, UI_ACCENT, b);
    if (textEditing) {
        snprintf(b, sizeof(b), "%s> %s_  (Enter ok)", EDIT_LABEL[editKind], textInput.c_str());
        line(1, UI_MSG, b);
    } else {
        snprintf(b, sizeof(b), "F %.3f MHz  BW %.1fk  %s%s", cfg.freq, Sx1262::BW_KHZ[cfg.bwIdx], sonde_type_name(rxType),
                 cfg.stype == ST_AUTO ? " (auto)" : "");
        line(1, UI_TEXT, b);
    }
    snprintf(b, sizeof(b), "POL %s%s  RSSI idle %.1f  pkt %.1f dBm", cfg.invert ? "INV" : "NOR",
             cfg.autoInvert ? "(auto)" : "", rssiIdle, lastRssi);
    line(2, UI_TEXT, b);
    float pct = stats.sync ? 100.0f * stats.gpsOk / stats.sync : 0;
    snprintf(b, sizeof(b), "SYNC %lu  ECC %lu  GPS %lu (%.0f%%)", (unsigned long)stats.sync,
             (unsigned long)stats.eccOk, (unsigned long)stats.gpsOk, pct);
    line(3, UI_GOOD, b);
    if (haveLast) {
        char type[10] = "";
        rs41_calib_type(&calib, type);
        snprintf(b, sizeof(b), "ID %s %s  FN %u", last.id[0] ? last.id : "--------", type, last.frameNb);
        line(4, UI_TEXT, b);
        if (last.gpsValid) {
            snprintf(b, sizeof(b), "%.5f %.5f  %.0f m", last.lat, last.lon, last.alt);
            line(5, UI_MSG, b);
            snprintf(b, sizeof(b), "vH %.1f m/s  dir %.0f  vV %.1f m/s  sats %u", last.vH, last.vDir, last.vV,
                     last.numSV);
            line(6, UI_TEXT, b);
        } else {
            snprintf(b, sizeof(b), "no GPS fix (sats %u)", last.numSV);
            line(5, UI_LABEL, b);
            line(6, UI_LABEL, "");
        }
        snprintf(b, sizeof(b), "ecc %d/%d era %d crcF %d crcG %d", last.ecc1, last.ecc2, last.nEra,
                 last.frameCrcOk, last.gpsCrcOk);
        line(7, UI_DIM, b);
    } else {
        for (int r = 4; r <= 7; r++) line(r, UI_LABEL, r == 4 ? "waiting for frames..." : "");
    }
    if (cap.fullFrames())
        snprintf(b, sizeof(b), "full %lu/%lu cut %lu short %lu  %.0f dBm", (unsigned long)cap.nFull320,
                 (unsigned long)cap.nFull518, (unsigned long)cap.nCut, (unsigned long)cap.nShort, capRes.rssiAvg);
    else snprintf(b, sizeof(b), "255 B + erasures  pkt avg %.1f dBm", capRes.rssiAvg);
    line(8, UI_WARN, b);
    sondeStatusText(b, sizeof(b));
    line(9, UI_ACCENT, b);
    if (cfg.net) {
        // Internet: what SondeHub answered, and how far its position is from the one heard by radio.
        char d[24] = "";
        if (shDiffM >= 0) snprintf(d, sizeof(d), "  radio-SH %.0f m", shDiffM);
        snprintf(b, sizeof(b), "SH %d sondes  http %d  pred %s%s", netr->nSondes, netr->lastHttp,
                 shPredOk() ? "yes" : "no", d);
        line(10, UI_ACCENT, b);
    } else {
        line(10, UI_LABEL, "u pol  y type  f freq  p/a/j preset  x scan");
    }
    if (haveLast && last.o3Valid) {
        snprintf(b, sizeof(b), "O3 %.2f mPa (est.)  I %.3fuA  Tp %.1fC  #%u", last.o3Mpa, last.o3IcellUa,
                 last.o3TpumpC, last.o3Instr);
        line(11, UI_GOOD, b);
    } else if (haveLast && last.xdata) {
        snprintf(b, sizeof(b), "XDATA %.40s", last.xdataStr);
        line(11, UI_GOOD, b);
    } else if (!forWeb) { // T-Deck keys: nothing for the browser
        line(11, UI_LABEL, "q/w -+1kHz  d/e -+10kHz  r reset  l log  k KML");
    }
    snprintf(b, sizeof(b), "kb %s  touch %s  rawlog %s  gps %s %s %lu", kbOk ? "ok" : "--",
             !input_touch_ok() ? "--" : cfg.touch ? "on" : "off", cfg.rawLog ? "on" : "off",
             gpsSeen ? (myFixOk() ? "fix" : "nofix") : "--", gpsModel == GPS_MODEL_L76K ? "L76K" : gpsModel ? "ubx" : "?",
             (unsigned long)gpsBaud);
    line(12, UI_LABEL, b);
}

static void drawDiag()
{
    diagLines(uiLine);
    bottomLine("Info: trackball, q/w = freq", UI_LABEL);
}

// ---- Approach screen: live signal strength for the last metres ----

#define AP_BAR_X 10
#define AP_BAR_Y 148
#define AP_BAR_W 300
#define AP_BAR_H 18

static int apBarPos(float dbm)
{
    int w = (int)((dbm + 120.0f) * AP_BAR_W / 100.0f); // -120..-20 dBm
    return w < 0 ? 0 : w > AP_BAR_W ? AP_BAR_W : w;
}

static void drawApproach()
{
    char b[96];
    uint32_t now = millis();
    if (rssiIdle > apPeak || now - apPeakMs > 4000) {
        apPeak = rssiIdle;
        apPeakMs = now;
    }
    cardFrame(4, 24, 312, 104);
    cardFrame(4, 132, 312, 40);
    cardFrame(4, 176, 312, 36);
    cardText(10, 28, 0, 1, UI_LABEL, "SIGNAL NOW");
    cardText(206, 34, 0, 1, UI_LABEL, "PEAK (4 s)");
    cardText(206, 80, 0, 1, UI_LABEL, "LAST FRAME");
    cardText(10, 136, 0, 1, UI_LABEL, "STRENGTH");
    cardText(10, 180, 0, 1, UI_LABEL, "GPS DISTANCE");
    gfx.drawRect(AP_BAR_X - 1, AP_BAR_Y - 1, AP_BAR_W + 2, AP_BAR_H + 2, UI_LINE);
    drawStatusBar();

    snprintf(b, sizeof(b), "%.0f", rssiIdle);
    gfx.setTextColor(UI_TEXT, UI_PANEL);
    gfx.setTextPadding(0);
    int w = gfx.drawString(b, 12, 50, 6);
    gfx.fillRect(12 + w, 50, 184 - w, 48, UI_PANEL);
    gfx.setTextColor(UI_DIM, UI_PANEL);
    gfx.drawString("dBm", 16 + w, 70, 4);
    snprintf(b, sizeof(b), "%.0f", apPeak);
    cardText(206, 46, 100, 4, UI_POS, b);
    if (haveLast) snprintf(b, sizeof(b), "%.0f", lastRssi);
    else snprintf(b, sizeof(b), "--");
    cardText(206, 92, 100, 4, UI_TEXT, b);

    int wv = apBarPos(rssiIdle), wp = apBarPos(apPeak);
    if (wp > AP_BAR_W - 2) wp = AP_BAR_W - 2;
    gfx.fillRect(AP_BAR_X, AP_BAR_Y, wv, AP_BAR_H, UI_GOOD);
    gfx.fillRect(AP_BAR_X + wv, AP_BAR_Y, AP_BAR_W - wv, AP_BAR_H, UI_BG);
    gfx.fillRect(AP_BAR_X + wp, AP_BAR_Y, 2, AP_BAR_H, UI_BAD);

    if (track.have && myFixOk()) {
        const GpsFix &g = nmea.fix;
        double dist, brg;
        geo_dist_brg(g.lat, g.lon, track.lat, track.lon, &dist, &brg);
        char ag[24];
        ageText(ag, sizeof(ag));
        snprintf(b, sizeof(b), "%.0f m   %03.0f %s   %s", dist, brg, geo_cardinal(brg), ag);
        cardText(10, 191, 300, 2, UI_POS, b);
    } else {
        cardText(10, 191, 300, 2, UI_LINE, "not available");
    }
    bottomLine("strongest signal = sonde   s sound", UI_LABEL);
    if (cfg.vol) audio_meter(rssiIdle);
}

// ---- Settings screen ----

static void drawUiBody();

const char *const SET_TAB_NAME[SET_TABS] = {"Radio", "Network", "Display", "System"};
const uint8_t SET_TAB_N[SET_TABS] = {5, 29 + 3 * PRED_SERVER, 8, 13};
const uint8_t SET_TAB_ITEMS[SET_TABS][SET_TAB_MAX] = {
    {18, 19, 43, 17, 1},       // sonde type, preset, bandwidth, full frames, raw log
    {51, 25, 32, 2, 3, 11, 47, 40, 52, 53, 54, 48, 49, 9, 4, 28, 5, 41, 27, 35, 36,
#if PRED_SERVER
     44, 45, 46, // prediction server, its URL and token
#endif
     6, 7, 26, 31, 29, 30, 37, 38}, // Wi-Fi, internet, launches, SondeHub predictions, prediction winds,
                                    // net sondes, radii, apps,
                                    // callsign, passcode,
                                    // uploads, station
    {13, 16, 23, 15, 14, 10, 33, 34}, // brightness, timeout, dimming, theme, keyboard light, touch, auto lock, trackball
    {21, 22, 0, 12, 24, 42, 8, 39, 50, 56, 57, 55, 20}}; // volume, frame volume, frame sound, time zone, DST, web,
                                                          // debug, password, GPS reset, backup, restore, reset, about

// Row of an item in the current tab, -1 when it is in another tab.
int setRowOf(int item)
{
    for (int r = 0; r < SET_TAB_N[setTab]; r++)
        if (SET_TAB_ITEMS[setTab][r] == item) return r;
    return -1;
}

void setTabGo(int t)
{
    setTab = (t + SET_TABS) % SET_TABS;
    setFocus = setTop = 0;
}

// Draws a QR code of text with its 4-module white border at (x, y), as large as fits in maxSide pixels.
// Returns the side drawn, 0 when the text is too long.
static int drawQrCode(const char *text, int x, int y, int maxSide)
{
    static uint8_t data[400]; // enough for version 8
    // The library does not report text that does not fit (it silently made a broken version 3 code):
    // pick the version from the byte-mode capacity at error correction level L.
    static const uint8_t CAP_L[9] = {0, 17, 32, 53, 78, 106, 134, 154, 192};
    size_t len = strlen(text);
    int v;
    for (v = 1; v <= 8 && CAP_L[v] < len; v++) {
    }
    if (v > 8) return 0;
    QRCode qr;
    qrcode_initText(&qr, data, v, ECC_LOW, text);
    int scale = maxSide / (qr.size + 8);
    if (scale < 1) return 0;
    int side = (qr.size + 8) * scale;
    gfx.fillRect(x, y, side, side, TFT_WHITE);
    int x0 = x + 4 * scale, y0 = y + 4 * scale;
    for (int r = 0; r < qr.size; r++)
        for (int c = 0; c < qr.size; c++)
            if (qrcode_getModule(&qr, c, r)) gfx.fillRect(x0 + c * scale, y0 + r * scale, scale, scale, TFT_BLACK);
    return side;
}

// ---- About (last settings row): a full page over the settings ----
#define ABOUT_NAME "T-Deck SondeTracker"
#define ABOUT_REPO "github.com/N1k0droid/t-deck-sonde-tracker"
#define ABOUT_REPO_URL "https://github.com/N1k0droid/t-deck-sonde-tracker"
bool aboutOpen = false;
bool wifiStatOpen = false; // Wi-Fi status window over the settings
bool shInfoOpen = false; // SondeHub not approved yet: how to help, QR to the document
bool presetOpen = false; // preset list over the settings page
bool tzOpen = false;     // time zone list over the settings page
int tzFocus = 0;         // row of the time zone list (index in TZ_ZONES)
bool presetFromKey = false; // opened with key j from another page: closing goes back there
int presetFocus = 0;        // row of the visible list
char presetQuery[17] = "";  // search text
int16_t presetRows[PRESET_MAX + 2]; // visible rows: -1 auto, preset index, -2 add the European sites
int nPresetRows = 0;

void presetFilter()
{
    nPresetRows = 0;
    presetRows[nPresetRows++] = -1;
    for (int i = 0; i < nPlist; i++)
        if (presets_match(plist[i], presetQuery)) presetRows[nPresetRows++] = (int16_t)i;
    if (!presetQuery[0]) presetRows[nPresetRows++] = -2;
    if (presetFocus >= nPresetRows) presetFocus = nPresetRows - 1;
}

// Networks around, over the settings page: asked with "Scan networks", the list fills when the scan ends.
bool wifiOpen = false;
int wifiFocus = 0;
int wifiN = -1; // -1 scanning, -2 failed
WifiNet wifiNets[WIFI_SCAN_MAX];

#define WIFI_RESCAN_MS 10000 // list open: a new scan this long after the last one ended

bool wifiScanning = false;
static uint32_t wifiScanEndMs = 0;

void wifiScan()
{
    wifiOpen = true;
    wifiFocus = 0;
    wifiN = -1;
    wifiScanning = true;
    uploader_scan_start();
}

// The list shown takes the scan's result when it ends; during a new scan the previous list stays, and the focus
// stays on the same network (the order follows the signal). True when the list changed.
static bool wifiScanTake()
{
    static WifiNet got[WIFI_SCAN_MAX];
    int n = uploader_scan_result(got, WIFI_SCAN_MAX);
    if (n == -1 || !wifiScanning) return false;
    wifiScanning = false;
    wifiScanEndMs = millis();
    char focused[33] = "";
    if (wifiFocus >= 0 && wifiFocus < wifiN) snprintf(focused, sizeof(focused), "%s", wifiNets[wifiFocus].ssid);
    if (n < 0 && wifiN > 0) return false; // a refresh failed: the networks found stay
    if (n > 0) memcpy(wifiNets, got, sizeof(WifiNet) * n);
    wifiN = n;
    for (int i = 0; focused[0] && i < n; i++)
        if (!strcmp(wifiNets[i].ssid, focused)) wifiFocus = i;
    return true;
}

// Main loop: the list open and nothing asked over it -> scanned again every few seconds.
void wifiScanPoll()
{
    if (!wifiOpen || askKind || textEditing || wifiTrialMs) return;
    if (wifiScanTake()) return drawUi();
    if (!wifiScanning && millis() - wifiScanEndMs > WIFI_RESCAN_MS) {
        wifiScanning = true;
        uploader_scan_start();
    }
}

// The chosen network replaces the typed name; a protected one asks its password at once (Enter alone keeps it).
// A network from the scan becomes the Wi-Fi name; on the T-Deck the password field opens next (the web page
// asks it in its own field).
bool wifiPick(int i, bool askPass, const char *pass)
{
    wifiScanTake(); // the scan may have ended since the last redraw
    if (i < 0 || i >= wifiN) return false;
    wifiOpen = false;
    const WifiNet &w = wifiNets[i];
    if (askPass && w.secure && wifilist_find(wifiSaved, nWifiSaved, w.ssid) >= 0) {
        // Already saved: no password to type, unless the user wants to change it.
        snprintf(wifiAskSsid, sizeof(wifiAskSsid), "%s", w.ssid);
        char l1[48];
        snprintf(l1, sizeof(l1), "Saved network \"%.18s\"", w.ssid);
        askOpenKey(ASK_SAVED_WIFI, l1, "Connect with its saved password?\nPress \"m\" to type a new password", 'm', true);
        return true;
    }
    if (askPass && w.secure) { // not saved: nothing changes until its password is typed
        snprintf(wifiPickSsid, sizeof(wifiPickSsid), "%s", w.ssid);
        startEdit(3);
        wifiPassOpen = true;
        return true;
    }
    if (askPass) wifiTrialKeepPrev(); // an open network: tried at once
    bool same = !strcmp(cfg.ssid, w.ssid);
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", w.ssid);
    if (!w.secure) {
        cfg.pass[0] = 0;
    } else if (pass) { // the web page sends name and password together
        snprintf(cfg.pass, sizeof(cfg.pass), "%s", pass);
    } else if (!same) { // another network: its saved password, never the one of the previous network
        int k = wifilist_find(wifiSaved, nWifiSaved, w.ssid);
        snprintf(cfg.pass, sizeof(cfg.pass), "%s", k >= 0 ? wifiSaved[k].pass : "");
    }
    settingDone();
    if (!w.secure) {
        setMsgf("Wi-Fi: %.24s (open)", w.ssid);
        if (askPass) wifiTrialStart();
    }
    else setMsgf(pass ? "Wi-Fi: %.24s" : "Wi-Fi: %.24s, now the password", w.ssid);
    return true;
}

void tzPick(int i)
{
    if (i < 0 || i >= TZ_ZONE_COUNT) return; // a tap below the list keeps it open
    tzOpen = false;
    cfg.tzMin = TZ_ZONES[i].min;
    saveSettings();
    char z[12];
    tz_offset_name(cfg.tzMin, z, sizeof(z));
    setMsgf("time zone: %s", z);
}

static void drawShInfo()
{
    gfx.fillRect(0, 21, 320, 199, UI_BG);
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_ACCENT, UI_BG);
    gfx.drawString("SondeHub", 14, 28, 4);
    static const char *const L[] = {"SondeHub has yet to", "authorize this app.", "", "Help by sending your",
                                    "data: the frames are", "kept in sondehub/ on", "the SD card.", "",
                                    "How to send them:", "scan the QR code."};
    for (int i = 0; i < 10; i++) {
        gfx.setTextColor(i < 2 ? UI_TEXT : i >= 8 ? UI_POS : UI_LABEL, UI_BG);
        gfx.drawString(L[i], 14, 58 + 15 * i, 2);
    }
    drawQrCode(SH_DOC_URL, 186, 46, 126);
}

static void drawAbout()
{
    gfx.fillRect(0, 21, 320, 199, UI_BG);
    // Header: name and version, centred.
    gfx.setTextPadding(0);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextColor(UI_ACCENT, UI_BG);
    gfx.drawString(ABOUT_NAME, 160, 26, 4);
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString("Radiosonde tracker  -  v" FW_NAME, 160, 52, 2);
    gfx.setTextDatum(TL_DATUM);
    gfx.drawFastHLine(16, 72, 288, UI_LINE);
    // Body: author on the left, QR of the project on the right.
    int q = drawQrCode(ABOUT_REPO_URL, 204, 78, 111); // 111 px, ends above the footer line
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString("Developed by", 18, 82, 2);
    gfx.setTextColor(UI_TEXT, UI_BG);
    gfx.drawString(ABOUT_AUTHOR, 18, 100, 4);
    gfx.setTextColor(UI_DIM, UI_BG);
    gfx.drawString("for the radio", 18, 132, 2);
    gfx.drawString("amateur community", 18, 149, 2);
    if (q) {
        gfx.setTextColor(UI_LABEL, UI_BG);
        gfx.drawString("project page: scan the QR", 18, 174, 1);
    }
    // Footer: project address, map and weather credits.
    gfx.drawFastHLine(16, 190, 288, UI_LINE);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextColor(UI_POS, UI_BG);
    gfx.drawString(ABOUT_REPO, 160, 192, 1);
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString("Map data (c) OpenStreetMap contributors", 160, 201, 1);
    gfx.drawString("Weather data by Open-Meteo.com", 160, 210, 1);
    gfx.setTextDatum(TL_DATUM);
}

// Wi-Fi signal in words and colour: the settings row and the Wi-Fi status window.
static const char *wifiSignalWord(int rssi)
{
    return rssi >= -60 ? "good" : rssi >= -70 ? "fair" : rssi >= -80 ? "weak" : "very weak";
}
static uint16_t wifiSignalColor(int rssi)
{
    return rssi >= -60 ? UI_GOOD : rssi >= -70 ? UI_ACCENT : rssi >= -80 ? UI_WARN : UI_BAD;
}

// Wi-Fi status window: network, signal, the whole IP set-up and this T-Deck's MAC address, kept up to date.
static void drawWifiStat()
{
    UploaderStatus st;
    uploader_status(&st);
    popFrame();
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_ACCENT, UI_PANEL);
    gfx.drawString("Wi-Fi status", 14, 25, 2);
    char b[48];
    int y = 44;
    auto row = [&](const char *label, uint16_t col, const char *v) {
        char t[48];
        snprintf(t, sizeof(t), "%s", v && v[0] ? v : "-");
        fitText(t, 2, 212); // a long network name or two DNS servers stay in the window
        cardText(14, y, 80, 2, UI_LABEL, label);
        cardText(96, y, 214, 2, col, t);
        y += 17;
    };
    row("Network", UI_TEXT, cfg.ssid[0] ? cfg.ssid : "not set");
    bool up = st.wifiConnected;
    row("State", !st.wifiOn ? UI_DIM : up ? UI_GOOD : UI_WARN,
        !cfg.ssid[0] ? "no network" : !st.wifiOn ? "off (no feature needs it)" : up ? "connected" : "connecting");
    if (up) snprintf(b, sizeof(b), "%d dBm  %s", st.rssiNow, wifiSignalWord(st.rssiNow));
    row("Signal", up ? wifiSignalColor(st.rssiNow) : UI_DIM, up ? b : "");
    row("IP", UI_TEXT, up ? st.ip : "");
    row("Mask", UI_TEXT, up ? st.mask : "");
    row("Gateway", UI_TEXT, up ? st.gateway : "");
    if (up && strcmp(st.dns2, "0.0.0.0") && st.dns2[0]) snprintf(b, sizeof(b), "%s  %s", st.dns1, st.dns2);
    else snprintf(b, sizeof(b), "%s", up ? st.dns1 : "");
    row("DNS", UI_TEXT, b);
    if (up) snprintf(b, sizeof(b), "%s  ch %d", st.bssid, st.channel);
    row("Router", UI_DIM, up ? b : "");
    row("MAC", UI_TEXT, st.mac);
}

static void drawSettings()
{
    char b[96];
    UploaderStatus st;
    uploader_status(&st);
    const int nRows = SET_TAB_N[setTab];
    if (setFocus >= nRows) setFocus = nRows - 1;
    if (setFocus < setTop) setTop = setFocus;
    if (setFocus >= setTop + SET_VISIBLE) setTop = setFocus - SET_VISIBLE + 1;
    drawStatusBar();
    for (int t = 0; t < SET_TABS; t++) drawTab(t, SET_TAB_NAME[t], t == setTab);
    cardFrame(4, 42, 312, 148);
    cardFrame(4, 193, 312, 20);
    // A scrolling tab keeps a strip on the right for the scroll marks. The selection bar is drawn first and
    // covers the whole text cell (16 px); text is drawn without background so no row paints over another.
    const bool scrolls = nRows > SET_VISIBLE;
    const int right = scrolls ? 300 : 308;
    gfx.fillRoundRect(6, SET_Y0 + SET_ROW_H * (setFocus - setTop) - 1, right - 2, SET_ROW_H + 1, 3, UI_LINE);
    auto val = [&](int i, uint16_t col, const char *t) {
        int r = setRowOf(i);
        int row = r - setTop;
        if (r < 0 || row < 0 || row >= SET_VISIBLE) return;
        int y = SET_Y0 + SET_ROW_H * row;
        if (r == setFocus && col == UI_LINE) col = UI_LABEL; // grey values ("n/a") on the grey bar
        gfx.setTextPadding(0);
        if (nRows <= 10) { // digit of the row
            char n[4];
            snprintf(n, sizeof(n), "%d", (r + 1) % 10);
            gfx.setTextColor(UI_ACCENT);
            gfx.drawString(n, 12, y, 2);
        }
        gfx.setTextColor(UI_TEXT);
        gfx.drawString(SET_NAME[i], nRows <= 10 ? 30 : 12, y, 2);
        gfx.setTextDatum(TR_DATUM);
        gfx.setTextColor(col);
        gfx.drawString(t, right, y, 2);
        gfx.setTextDatum(TL_DATUM);
    };
    settingsValues(val);
    // Scroll marks in the right strip, at the first and the last visible row.
    if (setTop > 0) gfx.fillTriangle(309, SET_Y0 + 2, 305, SET_Y0 + 9, 313, SET_Y0 + 9, UI_LABEL);
    if (setTop + SET_VISIBLE < nRows) {
        int yb = SET_Y0 + SET_ROW_H * SET_VISIBLE - 4;
        gfx.fillTriangle(309, yb, 305, yb - 7, 313, yb - 7, UI_LABEL);
    }

    // One status line: Wi-Fi, then the app link.
    BleStatus bs;
    ble_status(&bs);
    const char *wifi = !st.wifiOn ? "Wi-Fi off" : !st.wifiConnected ? "Wi-Fi connecting" : st.ip;
    if (!cfg.apps) snprintf(b, sizeof(b), "%s", wifi);
    else snprintf(b, sizeof(b), "%s   %s %s%s", wifi, bs.name, bs.subscribed ? "app: linked" : "app: waiting",
                  rdz_link_client() ? " +Wi-Fi app" : "");
    fitText(b, 1, 300);
    cardText(10, 199, 300, 1, UI_LABEL, b);
    if (aboutOpen) {
        drawAbout();
        return bottomLine("About   -   any key or tap: close", UI_LABEL);
    }
    if (wifiStatOpen) {
        drawWifiStat();
        return bottomLine("Wi-Fi   -   any key or tap: close", UI_LABEL);
    }
    if (shInfoOpen) {
        drawShInfo();
        return bottomLine("SondeHub  -  any key or tap: close", UI_LABEL);
    }
    if (wifiPassOpen) {
        popFrame();
        gfx.setTextPadding(0);
        gfx.setTextColor(UI_LABEL, UI_PANEL);
        gfx.drawString("Password of", 14, 48, 2);
        char t[40];
        snprintf(t, sizeof(t), "%.32s", wifiPickSsid[0] ? wifiPickSsid : cfg.ssid);
        fitText(t, 4, 290);
        gfx.setTextColor(UI_TEXT, UI_PANEL);
        gfx.drawString(t, 14, 68, 4);
        gfx.drawRoundRect(10, 110, 300, 30, 4, UI_ACCENT);
        String shown = textInput + "_";
        while (shown.length() > 1 && gfx.textWidth(shown.c_str(), 2) > 286) shown.remove(0, 1); // the end stays in view
        gfx.setTextColor(UI_MSG, UI_PANEL);
        gfx.drawString(shown.c_str(), 18, 117, 2);
        gfx.setTextColor(UI_LABEL, UI_PANEL);
        gfx.drawString(cfg.pass[0] ? "Enter alone keeps the saved password" : "type it, then Enter", 14, 156, 2);
        return bottomLine("Enter: save   Esc: back to the list", UI_LABEL);
    }
    if (wifiOpen) {
        wifiScanTake();
        int n = wifiN;
        popFrame();
        if (n <= 0) {
            gfx.setTextPadding(0);
            gfx.setTextColor(UI_LABEL, UI_PANEL);
            gfx.drawString(n == -1 ? "scanning..." : n == 0 ? "no networks found" : "scan failed", 10, 48, 2);
        }
        if (wifiFocus >= n) wifiFocus = n > 0 ? n - 1 : 0;
        int top = listTop(wifiFocus, WIFI_ROWS);
        for (int r = 0; r < WIFI_ROWS && top + r < n; r++) {
            int i = top + r, y = POP_Y0 + r * POP_ROW_H;
            bool sel = i == wifiFocus, cur = !strcmp(wifiNets[i].ssid, cfg.ssid);
            uint16_t bg = sel ? UI_LINE : UI_PANEL;
            if (sel) rowHighlight(y, POP_ROW_H - 1);
            char name[34], sig[16];
            snprintf(name, sizeof(name), "%s", wifiNets[i].ssid);
            for (size_t k = strlen(name); k && gfx.textWidth(name, 2) > 200; k--) name[k - 1] = 0;
            gfx.setTextPadding(0);
            gfx.setTextColor(cur ? UI_GOOD : UI_TEXT, bg);
            gfx.drawString(name, 10, y, 2);
            snprintf(sig, sizeof(sig), "%d dBm %s", wifiNets[i].rssi, wifiNets[i].secure ? "lock" : "open");
            gfx.setTextDatum(TR_DATUM);
            gfx.setTextColor(UI_LABEL, bg);
            gfx.drawString(sig, 308, y, 2);
            gfx.setTextDatum(TL_DATUM);
        }
        return bottomLine(n > 0 ? "Enter: use this network   Back: close" : "Back: close", UI_LABEL);
    }
    if (savedOpen) {
        popFrame();
        int nr = nWifiSaved + 1;
        if (savedFocus >= nr) savedFocus = nr - 1;
        int top = listTop(savedFocus, SAVED_ROWS);
        for (int r = 0; r < SAVED_ROWS && top + r < nr; r++) {
            int row = top + r, y = POP_Y0 + r * POP_ROW_H;
            bool sel = row == savedFocus;
            uint16_t bg = sel ? UI_LINE : UI_PANEL;
            if (sel) rowHighlight(y, POP_ROW_H - 1);
            gfx.setTextPadding(0);
            if (row == 0) {
                char t[48];
                snprintf(t, sizeof(t), cfg.ssid[0] ? "+ save this network (%s)" : "+ save this network", cfg.ssid);
                for (size_t k = strlen(t); k && gfx.textWidth(t, 2) > 298; k--) t[k - 1] = 0;
                gfx.setTextColor(UI_ACCENT, bg);
                gfx.drawString(t, 10, y, 2);
                continue;
            }
            const SavedNet &w = wifiSaved[row - 1];
            bool cur = !strcmp(w.ssid, cfg.ssid);
            char name[34];
            snprintf(name, sizeof(name), "%s", w.ssid);
            for (size_t k = strlen(name); k && gfx.textWidth(name, 2) > 220; k--) name[k - 1] = 0;
            gfx.setTextColor(cur ? UI_GOOD : UI_TEXT, bg);
            gfx.drawString(name, 10, y, 2);
            gfx.setTextDatum(TR_DATUM);
            gfx.setTextColor(UI_LABEL, bg);
            gfx.drawString(cur ? "in use" : w.pass[0] ? "lock" : "open", 308, y, 2);
            gfx.setTextDatum(TL_DATUM);
        }
        if (!nWifiSaved) {
            gfx.setTextColor(UI_LABEL, UI_PANEL);
            gfx.drawString(sdOk ? "no saved networks yet" : "no SD card", 10, POP_Y0 + POP_ROW_H, 2);
        }
        return bottomLine(savedFocus ? "Enter: use   $: delete   Back: close" : "Enter: save   Back: close",
                          UI_LABEL);
    }
    if (tzOpen) {
        popFrame();
        int top = listTop(tzFocus, TZ_ROWS);
        for (int r = 0; r < TZ_ROWS && top + r < TZ_ZONE_COUNT; r++) {
            int i = top + r, y = POP_Y0 + r * POP_ROW_H;
            bool sel = i == tzFocus, cur = TZ_ZONES[i].min == cfg.tzMin;
            uint16_t bg = sel ? UI_LINE : UI_PANEL;
            if (sel) rowHighlight(y, POP_ROW_H - 1);
            char z[12];
            tz_offset_name(TZ_ZONES[i].min, z, sizeof(z));
            gfx.setTextPadding(0);
            gfx.setTextColor(cur ? UI_GOOD : UI_TEXT, bg);
            gfx.drawString(z, 10, y, 2);
            gfx.setTextColor(cur ? UI_GOOD : UI_LABEL, bg);
            gfx.drawString(TZ_ZONES[i].places, 96, y, 2);
        }
        return bottomLine("winter time; DST in the next row", UI_LABEL);
    }
    if (presetOpen) {
        popFrame();
        int top = listTop(presetFocus, PRESET_ROWS);
        int act = activePreset();
        for (int r = 0; r < PRESET_ROWS && top + r < nPresetRows; r++) {
            int row = top + r, i = presetRows[row], y = POP_Y0 + r * POP_ROW_H;
            bool sel = row == presetFocus;
            uint16_t bg = sel ? UI_LINE : UI_PANEL;
            if (sel) rowHighlight(y, POP_ROW_H - 1);
            gfx.setTextPadding(0);
            if (i < 0) { // auto, or the action at the end
                gfx.setTextColor(i == -1 && act < 0 ? UI_GOOD : UI_ACCENT, bg);
                gfx.drawString(i == -1 ? "auto  (no preset: the type is found)" : "+ add the European launch sites", 10, y, 2);
                continue;
            }
            const Preset &p = plist[i];
            char f[12], name[32];
            snprintf(f, sizeof(f), "%lu.%03lu", (unsigned long)(p.khz / 1000), (unsigned long)(p.khz % 1000));
            gfx.setTextColor(i == act ? UI_GOOD : UI_TEXT, bg);
            gfx.drawString(f, 10, y, 2);
            gfx.setTextColor(UI_LABEL, bg);
            gfx.drawString(p.type == ST_AUTO ? "" : sonde_type_short(p.type), 64, y, 2);
            int gw = p.group[0] ? gfx.textWidth(p.group, 1) + 8 : 0;
            snprintf(name, sizeof(name), "%s", p.name);
            for (size_t n = strlen(name); n && gfx.textWidth(name, 2) > 308 - gw - 122; n--) name[n - 1] = 0;
            gfx.setTextColor(i == act ? UI_GOOD : UI_TEXT, bg);
            gfx.drawString(name, 122, y, 2);
            if (gw) {
                gfx.setTextDatum(TR_DATUM);
                gfx.setTextColor(UI_LABEL, bg);
                gfx.drawString(p.group, 308, y + 4, 1);
                gfx.setTextDatum(TL_DATUM);
            }
        }
        if (nPresetRows == 1) {
            gfx.setTextColor(UI_LABEL, UI_PANEL);
            gfx.drawString("nothing found", 10, 48, 2);
        }
        char t[48];
        if (presetQuery[0]) snprintf(t, sizeof(t), "search: %s_   %d found", presetQuery, nPresetRows - 1);
        else snprintf(t, sizeof(t), "type: search  < > country  $: delete");
        return bottomLine(t, presetQuery[0] ? UI_ACCENT : UI_LABEL);
    }
    bottomLine(SET_TAB_N[setTab] <= 10 ? "0-9/click change   space: tab" : "click change   space: tab", UI_LABEL);
}

// ---- Map screen ----

void trackPointAdd(double lat, double lon)
{
    if (nTrk && millis() - trkMs < TRK_INTERVAL_MS) return;
    trkMs = millis();
    if (nTrk == TRK_MAX) { // full: keep every other point
        for (int i = 0; i < TRK_MAX / 2; i++) {
            trkLat[i] = trkLat[2 * i];
            trkLon[i] = trkLon[2 * i];
        }
        nTrk = TRK_MAX / 2, trkGen++;
    }
    trkLat[nTrk] = (float)lat;
    trkLon[nTrk] = (float)lon;
    nTrk++;
}

// ---- QR code of a position: the phone camera opens Google Maps with navigation to it ----

static bool qrPoint(int mode, double *lat, double *lon)
{
    if (mode == 1 && track.have) {
        *lat = track.lat;
        *lon = track.lon;
        return true;
    }
    int eta;
    bool sh;
    return mode == 2 && bestPred(lat, lon, &eta, &sh);
}

// Opens the QR (sonde first), or switches to the other point when both exist.
void qrNext()
{
    double la, lo;
    bool sonde = qrPoint(1, &la, &lo), land = qrPoint(2, &la, &lo);
    if (!sonde && !land) return setMsg("no sonde or landing point yet");
    if (qrMode == 0) qrMode = sonde ? 1 : 2;
    else if (qrMode == 1 && land) qrMode = 2;
    else if (qrMode == 2 && sonde) qrMode = 1;
}

static void drawQr()
{
    double lat, lon;
    if (!qrPoint(qrMode, &lat, &lon)) {
        qrMode = 0;
        return;
    }
    char url[120];
    snprintf(url, sizeof(url), "https://www.google.com/maps/dir/?api=1&destination=%.6f,%.6f", lat, lon);
    gfx.fillSprite(UI_BG);
    int side = drawQrCode(url, 4, 4, 212); // stays above the bottom bar
    if (!side) {
        qrMode = 0;
        return setMsg("QR: text too long");
    }
    // Caption on the right.
    int cx = side + 12;
    char b[24];
    cardText(cx, 10, 320 - cx, 2, UI_ACCENT, qrMode == 1 ? "SONDE" : "LANDING");
    snprintf(b, sizeof(b), "%.5f", lat);
    cardText(cx, 32, 320 - cx, 2, UI_POS, b);
    snprintf(b, sizeof(b), "%.5f", lon);
    cardText(cx, 50, 320 - cx, 2, UI_POS, b);
    cardText(cx, 80, 320 - cx, 1, UI_LABEL, "scan with the");
    cardText(cx, 92, 320 - cx, 1, UI_LABEL, "phone camera:");
    cardText(cx, 104, 320 - cx, 1, UI_LABEL, "Google Maps");
    cardText(cx, 116, 320 - cx, 1, UI_LABEL, "navigation");
    double l2, o2;
    if (qrPoint(qrMode == 1 ? 2 : 1, &l2, &o2)) {
        cardText(cx, 150, 320 - cx, 1, UI_TEXT, "tap / click:");
        cardText(cx, 162, 320 - cx, 1, UI_TEXT, qrMode == 1 ? "landing point" : "sonde position");
    }
    cardText(cx, 196, 320 - cx, 1, UI_LABEL, "Back: map");
}

// ---- World map download (mapdl): button on the map page when /maps has no tiles, then a progress page ----
#define MAPDL_BTN_X 60
#define MAPDL_BTN_Y 130
#define MAPDL_BTN_W 200
#define MAPDL_BTN_H 32
char mapDlLast[48] = ""; // why the last download ended without a map, "" = none

bool mapDlButtonHit(const InputEvent &e)
{
    return e.x >= MAPDL_BTN_X && e.x < MAPDL_BTN_X + MAPDL_BTN_W && e.y >= MAPDL_BTN_Y - 6 &&
           e.y < MAPDL_BTN_Y + MAPDL_BTN_H + 6;
}

// The button only asks: the download starts from the Yes of the question.
void mapDlAsk()
{
    const char *why = mapdl_check(sdOk, cfg.ssid[0] != 0);
    if (why) return setMsg(why);
    askOpen(ASK_MAPDL, "Download the world map?",
            "Basic map, the whole world (zoom 0-6)\n8.5 MB from GitHub, needs Wi-Fi\nRadio paused during the download");
}

void mapDlBegin()
{
    char ua[40];
    snprintf(ua, sizeof(ua), "T-Deck-SondeTracker/%s", FW_NAME);
    mapDlLast[0] = 0;
    logLine(logPath, "# map download: start");
    mapdl_start(ua);
    pushUploaderCfg(); // Wi-Fi on for the download
}

void mapDlStopAsk()
{
    askOpen(ASK_MAPDL_STOP, "Stop the map download?", "The files written so far are deleted");
}

static void drawMapDlButton()
{
    gfx.fillRoundRect(MAPDL_BTN_X, MAPDL_BTN_Y, MAPDL_BTN_W, MAPDL_BTN_H, 5, UI_ACCENT);
    gfx.setTextDatum(MC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_BG, UI_ACCENT);
    gfx.drawString("Download world map", 160, MAPDL_BTN_Y + MAPDL_BTN_H / 2, 2);
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString("Basic map of the whole world:", 160, MAPDL_BTN_Y + 48, 2);
    gfx.drawString("coasts, borders, lakes (8.5 MB)", 160, MAPDL_BTN_Y + 64, 2);
    gfx.setTextDatum(TL_DATUM);
}

static void drawMapDl()
{
    MapDlInfo i;
    mapdl_info(&i);
    char b[64];
    huntText(2, 2, 320, 2, UI_ACCENT, "WORLD MAP DOWNLOAD");
    uint32_t done = 0, total = 1;
    if (i.stopping) {
        snprintf(b, sizeof(b), i.state == MAPDL_STOP ? "Stopping..." : "Removing the files written...");
    } else if (i.state == MAPDL_CLEAN) {
        snprintf(b, sizeof(b), "Preparing the SD card...");
    } else if (i.state == MAPDL_WIFI) {
        snprintf(b, sizeof(b), "Connecting to Wi-Fi...");
    } else if (i.state == MAPDL_GET) {
        snprintf(b, sizeof(b), "Downloading %.1f / %.1f MB", i.got / 1048576.0, i.total / 1048576.0);
        done = i.got, total = i.total;
    } else {
        snprintf(b, sizeof(b), "Unpacking %lu / %lu files", (unsigned long)i.files, (unsigned long)i.filesTotal);
        done = i.files, total = i.filesTotal;
    }
    centerText(44, 2, UI_TEXT, b);
    gfx.drawRect(10, 66, 300, 16, UI_LINE);
    if (total && done) gfx.fillRect(12, 68, (int)(296.0f * (done > total ? total : done) / total), 12, UI_ACCENT);
    snprintf(b, sizeof(b), "%lu s", (unsigned long)i.elapsedS);
    centerText(88, 2, UI_LABEL, b);
    centerText(120, 2, UI_WARN, "Radio paused: no sonde reception");
    centerText(150, 2, UI_DIM, "Basic map, the whole world (zoom 0-6)");
    centerText(180, 2, UI_LABEL, i.stopping ? "" : "Tap or click the trackball to stop");
}

// The main loop while the map downloads: SD steps, keys and the debug server only (radio paused).
void mapDlEnd(int r)
{
    if (r > 0) {
        mapOk = mapview_begin(&tft, sdOk);
        logLine(logPath, mapOk ? "# map download: world map installed" : "# map download: installed, map not readable");
        setMsg(mapOk ? "world map installed" : "map installed, not readable");
    } else {
        snprintf(mapDlLast, sizeof(mapDlLast), "%s", mapdl_error());
        char b[96];
        snprintf(b, sizeof(b), "# map download: ended, %s", mapDlLast);
        logLine(logPath, b);
        setMsg(strcmp(mapDlLast, "stopped") ? "map download failed" : "map download stopped");
    }
    pushUploaderCfg(); // Wi-Fi back as the settings want it
    applyRadio(true);
    drawUi();
    lastUi = millis();
}

static void drawMap()
{
    char b[96];
    if (qrMode) {
        drawQr();
        if (qrMode) return bottomLine("QR: navigation on the phone", UI_LABEL);
    }
    bool me = myFixOk();
    const GpsFix &g = nmea.fix;
    if (!mapOk) {
        huntText(2, 2, 320, 2, UI_ACCENT, "MAP");
        snprintf(b, sizeof(b), "not available: %s", mapview_error());
        centerText(40, 2, UI_WARN, b);
        centerText(70, 2, UI_DIM, "Put PNG tiles on the SD card as");
        centerText(88, 2, UI_DIM, "/maps/<zoom>/<x>/<y>.png and restart.");
        if (mapDlLast[0]) {
            snprintf(b, sizeof(b), "last try: %s", mapDlLast);
            centerText(106, 2, UI_WARN, b);
        } else {
            centerText(106, 2, UI_DIM, "See the README, Offline map.");
        }
        if (mapview_no_tiles()) drawMapDlButton();
        bottomLine("map not available", UI_LABEL);
        return;
    }
    MapScene s = {};
    s.haveMe = me;
    s.meLat = g.lat;
    s.meLon = g.lon;
    s.meMoving = ownHeadingOk();
    s.meCourse = ownHeading;
    s.haveTarget = track.have;
    s.tLat = track.lat;
    s.tLon = track.lon;
    s.targetManual = track.manual;
    s.targetStale = track.restored || trackStale();
    s.havePred = pred.ok && !track.manual;
    s.pLat = pred.lat;
    s.pLon = pred.lon;
    s.haveSrvPred = psPredOk();
    if (s.haveSrvPred) srvPoint(&s.srvLat, &s.srvLon, &s.srvEta);
    const ShPrediction *sp = shPred();
    s.haveShPred = shPredOk() && sp->n > 0;
    if (s.haveShPred) {
        s.shpLat = sp->landLat;
        s.shpLon = sp->landLon;
        s.shLat = sp->lat;
        s.shLon = sp->lon;
        s.nShPred = sp->n;
    }
    s.trkLat = trkLat;
    s.trkLon = trkLon;
    s.nTrk = nTrk;
    crumb("map compose");
    mapview_draw(s, &gfx);

    if (track.have && me) {
        double pl, pn;
        int eta;
        bool fromSh;
        bool toPred = navPred && bestPred(&pl, &pn, &eta, &fromSh);
        double tl = toPred ? pl : track.lat, tn = toPred ? pn : track.lon;
        double dist, brg;
        geo_dist_brg(g.lat, g.lon, tl, tn, &dist, &brg);
        char d[16];
        fmtDist(d, sizeof(d), dist, 2);
        snprintf(b, sizeof(b), "%s%s%s %03.0f %s  alt %.0f  vV %+.1f", toPred ? predLabel() : "", toPred ? " " : "", d,
                 brg, geo_cardinal(brg), track.alt, track.vV);
    } else if (track.have) {
        snprintf(b, sizeof(b), "no own GPS fix   alt %.0f  vV %+.1f", track.alt, track.vV);
    } else {
        snprintf(b, sizeof(b), "%s", me ? "no sonde position" : "no sonde position, no own GPS fix");
    }
    gfx.fillRect(0, 200, 320, 20, UI_PANEL);
    cardText(6, 203, 308, 2, trackStale() && track.have ? UI_WARN : UI_TEXT, b);
    // QR button, top left: three finder squares like a tiny QR code.
    gfx.fillRoundRect(QR_BTN_X, QR_BTN_Y, MAP_BTN, MAP_BTN, 5, UI_PANEL);
    gfx.drawRoundRect(QR_BTN_X, QR_BTN_Y, MAP_BTN, MAP_BTN, 5, UI_LINE);
    for (int k = 0; k < 3; k++) {
        int fx = QR_BTN_X + 6 + (k == 1 ? 11 : 0), fy = QR_BTN_Y + 6 + (k == 2 ? 11 : 0);
        gfx.drawRect(fx, fy, 8, 8, UI_TEXT);
        gfx.fillRect(fx + 3, fy + 3, 2, 2, UI_TEXT);
    }
    gfx.fillRect(QR_BTN_X + 18, QR_BTN_Y + 18, 3, 3, UI_TEXT);
    gfx.fillRect(QR_BTN_X + 22, QR_BTN_Y + 21, 2, 3, UI_TEXT);
    // Touch zoom buttons on the right edge of the map.
    for (int i = 0; i < 2; i++) {
        int y = MAP_BTN_Y + i * (MAP_BTN + 6);
        gfx.fillRoundRect(MAP_BTN_X, y, MAP_BTN, MAP_BTN, 5, UI_PANEL);
        gfx.drawRoundRect(MAP_BTN_X, y, MAP_BTN, MAP_BTN, 5, UI_LINE);
        gfx.fillRect(MAP_BTN_X + 8, y + MAP_BTN / 2 - 1, MAP_BTN - 16, 3, UI_TEXT);
        if (i == 0) gfx.fillRect(MAP_BTN_X + MAP_BTN / 2 - 1, y + 8, 3, MAP_BTN - 16, UI_TEXT);
    }
    int z = mapview_zoom_level(), zt = mapview_tile_zoom_max();
    char zx[8] = "";
    if (z > zt) snprintf(zx, sizeof(zx), " x%d", 1 << (z - zt)); // digital enlargement
    // Alternate the key hints with the tile counters, so a loading problem can be told apart.
    if ((millis() / 4000) % 2) mapview_stats(b, sizeof(b));
    else snprintf(b, sizeof(b), "z%d%s %s%s  i/o zoom  c centre", z, zx, mapview_center_name(), mapview_panned() ? "+" : "");
    bottomLine(b, UI_LABEL);
}

// ---- Home page: eight large buttons, each with a line icon and a live status line ----

#define HOME_X0 4
#define HOME_Y0 26
#define HOME_GAP 4

void homeRect(int i, int *x, int *y)
{
    *x = HOME_X0 + (i % HOME_COLS) * (HOME_W + HOME_GAP);
    *y = HOME_Y0 + (i / HOME_COLS) * (HOME_H + HOME_GAP);
}

static void drawIcon(int i, int cx, int cy, uint16_t c)
{
    switch (i) {
    case 0: // hunt: compass with arrow
        gfx.drawCircle(cx, cy, 15, c);
        gfx.drawCircle(cx, cy, 14, c);
        gfx.fillTriangle(cx, cy - 11, cx - 6, cy + 8, cx, cy + 3, c);
        gfx.fillTriangle(cx, cy - 11, cx + 6, cy + 8, cx, cy + 3, UI_DIM);
        break;
    case 1: // map: folded sheet with a pin
        gfx.drawLine(cx - 16, cy - 10, cx - 6, cy - 14, c);
        gfx.drawLine(cx - 6, cy - 14, cx + 5, cy - 10, c);
        gfx.drawLine(cx + 5, cy - 10, cx + 16, cy - 14, c);
        gfx.drawLine(cx - 16, cy + 12, cx - 6, cy + 8, c);
        gfx.drawLine(cx - 6, cy + 8, cx + 5, cy + 12, c);
        gfx.drawLine(cx + 5, cy + 12, cx + 16, cy + 8, c);
        gfx.drawLine(cx - 16, cy - 10, cx - 16, cy + 12, c);
        gfx.drawLine(cx - 6, cy - 14, cx - 6, cy + 8, c);
        gfx.drawLine(cx + 5, cy - 10, cx + 5, cy + 12, c);
        gfx.drawLine(cx + 16, cy - 14, cx + 16, cy + 8, c);
        gfx.fillCircle(cx + 10, cy - 3, 4, UI_POS);
        break;
    case 2: // signal: rising bars
        for (int b = 0; b < 5; b++) {
            int h = 6 + 5 * b;
            gfx.fillRect(cx - 16 + 7 * b, cy + 13 - h, 5, h, b < 4 ? c : UI_LINE);
        }
        break;
    case 3: // GPS: satellite with panels and waves
        gfx.fillRect(cx - 4, cy - 4, 8, 8, c);
        gfx.drawRect(cx - 16, cy - 3, 10, 6, c);
        gfx.drawRect(cx + 6, cy - 3, 10, 6, c);
        gfx.drawLine(cx - 6, cy, cx - 4, cy, c);
        gfx.drawLine(cx + 4, cy, cx + 6, cy, c);
        gfx.drawCircle(cx, cy + 16, 7, UI_DIM);
        gfx.fillRect(cx - 8, cy + 16, 17, 9, UI_PANEL);
        break;
    case 4: // nearby: radar arcs around a dot
        gfx.fillCircle(cx, cy + 10, 3, c);
        for (int r = 9; r <= 25; r += 8) {
            gfx.drawCircle(cx, cy + 10, r, c);
            gfx.fillRect(cx - r - 1, cy + 11, 2 * r + 3, r + 1, UI_PANEL); // keep the upper half only
        }
        gfx.fillCircle(cx + 9, cy - 6, 3, UI_POS);
        break;
    case 7: // scan: peaks over a baseline
        gfx.drawFastHLine(cx - 16, cy + 12, 33, c);
        for (int k = 0; k < 9; k++) {
            int h = (k == 3) ? 22 : (k == 6) ? 14 : 3 + (k * 7) % 5;
            gfx.drawFastVLine(cx - 14 + 3 * k + (k > 4), cy + 12 - h, h, k == 3 ? UI_POS : c);
        }
        break;
    case 5: // tools: a trace on a screen
        gfx.drawRoundRect(cx - 16, cy - 12, 32, 24, 3, c);
        gfx.drawLine(cx - 12, cy + 4, cx - 6, cy + 4, c);
        gfx.drawLine(cx - 6, cy + 4, cx - 2, cy - 7, c);
        gfx.drawLine(cx - 2, cy - 7, cx + 3, cy + 7, c);
        gfx.drawLine(cx + 3, cy + 7, cx + 6, cy + 1, c);
        gfx.drawLine(cx + 6, cy + 1, cx + 12, cy + 1, c);
        break;
    default: // settings: gear
        for (int t = 0; t < 8; t++) {
            float a = t * PI / 4;
            int x = cx + (int)lroundf(cosf(a) * 13), y = cy + (int)lroundf(sinf(a) * 13);
            gfx.fillCircle(x, y, 3, c);
        }
        gfx.fillCircle(cx, cy, 11, c);
        gfx.fillCircle(cx, cy, 5, UI_PANEL);
        break;
    }
}

static void drawHome()
{
    static const char *const LABEL[HOME_BTNS] = {"Hunt", "Map", "Signal", "GPS", "Nearby", "Info", "Settings", "Scan"};
    char st[HOME_BTNS][24];
    // Status lines: what each page would show first.
    if (track.have && myFixOk()) {
        fmtDist(st[0], sizeof(st[0]), geo_distance_m(nmea.fix.lat, nmea.fix.lon, track.lat, track.lon), 1);
    } else {
        snprintf(st[0], sizeof(st[0]), "%s", huntId()[0] ? huntId() : track.manual ? "TARGET" : "no sonde");
    }
    if (mapOk) snprintf(st[1], sizeof(st[1]), "z%d %s", mapview_zoom_level(), mapview_center_name());
    else snprintf(st[1], sizeof(st[1]), "no tiles");
    snprintf(st[2], sizeof(st[2]), "%.0f dBm", haveLast && millis() - lastOkMs < 3000 ? lastRssi : rssiIdle);
    if (myFixOk()) snprintf(st[3], sizeof(st[3]), "fix %u sat", nmea.fix.sats);
    else snprintf(st[3], sizeof(st[3]), "%s", gpsSeen ? "no fix" : "no GPS");
    if (!cfg.net) snprintf(st[4], sizeof(st[4]), "internet off");
    else if (netr->sondesMs) snprintf(st[4], sizeof(st[4]), "%d sondes", netr->nSondes);
    else snprintf(st[4], sizeof(st[4]), "waiting");
    snprintf(st[5], sizeof(st[5]), "%.3f", cfg.freq);
    snprintf(st[6], sizeof(st[6]), "%s", cfg.apps ? "apps on" : cfg.net ? "internet" : cfg.dbgServer ? "debug" : "");
    snprintf(st[7], sizeof(st[7]), "400-406 MHz");

    drawStatusBar();
    for (int i = 0; i < HOME_BTNS; i++) {
        int x, y;
        homeRect(i, &x, &y);
        bool sel = i == homeFocus;
        gfx.fillRoundRect(x, y, HOME_W, HOME_H, 7, UI_PANEL);
        if (sel) {
            gfx.drawRoundRect(x, y, HOME_W, HOME_H, 7, UI_ACCENT);
            gfx.drawRoundRect(x + 1, y + 1, HOME_W - 2, HOME_H - 2, 6, UI_ACCENT);
        }
        drawIcon(i, x + HOME_W / 2, y + 28, sel ? UI_ACCENT : UI_TEXT);
        gfx.setTextDatum(TC_DATUM);
        gfx.setTextPadding(0);
        gfx.setTextColor(UI_TEXT, UI_PANEL);
        gfx.drawString(LABEL[i], x + HOME_W / 2, y + 52, 2);
        gfx.setTextColor(UI_LABEL, UI_PANEL);
        fitText(st[i], 1, HOME_W - 6); // long DFM/M10 serials stay in their button
        gfx.drawString(st[i], x + HOME_W / 2, y + 72, 1);
        gfx.setTextColor(UI_LINE, UI_PANEL);
        char n[2] = {(char)('1' + i), 0};
        gfx.setTextDatum(TL_DATUM);
        gfx.drawString(n, x + 6, y + 5, 1);
    }
    char clk[12], hb[40];
    localClock(clk, sizeof(clk), false);
    snprintf(hb, sizeof(hb), "%s   tap, trackball or 1-8", clk);
    bottomLine(hb, UI_LABEL);
}

// ---- GPS page: fix state, satellites in view (signal bars), position, aid ----

static void drawGps()
{
    char b[80];
    const GpsFix &g = nmea.fix;
    bool fix = myFixOk();
    drawStatusBar();
    cardFrame(4, 24, 312, 40);
    cardFrame(4, 68, 312, 78);
    cardFrame(4, 150, 312, 62);

    // State: fix type and time to first fix, or how long we have been searching.
    // Line 1: the state in large type. Line 2: details (only meaningful values).
    uint32_t sec = millis() / 1000;
    if (fix) snprintf(b, sizeof(b), "%s FIX", g.fixType == 2 ? "2D" : "3D");
    else if (gpsSeen) snprintf(b, sizeof(b), "NO FIX  %lu:%02lu", (unsigned long)(sec / 60), (unsigned long)(sec % 60));
    else snprintf(b, sizeof(b), "NO GPS DATA");
    cardText(12, 28, 296, 4, fix ? UI_GOOD : gpsSeen ? UI_WARN : UI_BAD, b);
    int k = 0;
    if (fix) k = snprintf(b, sizeof(b), "%u used  HDOP %.1f  PDOP %.1f", g.sats, g.hdop, g.pdop);
    else b[0] = 0;
    if (firstFixMs) snprintf(b + k, sizeof(b) - k, "%sfirst fix after %lu s", k ? "   " : "", (unsigned long)(firstFixMs / 1000));
    else if (!fix && gpsSeen) snprintf(b, sizeof(b), "searching since power-on");
    cardText(12, 54, 296, 1, UI_LABEL, b);

    // Satellites in view: one bar per satellite, height = signal (C/N0), grouped by constellation.
    static const char SYS[GNSS_COUNT] = {'G', 'R', 'E', 'C', 'J'};
    static const char *const SYSNAME[GNSS_COUNT] = {"GPS", "GLO", "GAL", "BDS", "QZS"};
    int nBars = 0, inView = 0, tracked = 0;
    const int x0 = 10, base = 128, maxH = 50, bw = 8;
    for (int s = 0; s < GNSS_COUNT; s++) {
        for (int i = 0; i < nmea.nSv[s]; i++) {
            const SatInView &v = nmea.sv[s][i];
            inView++;
            if (!v.snr) continue;
            tracked++;
            if (nBars >= 30) continue;
            int h = v.snr * maxH / 50;
            if (h > maxH) h = maxH;
            uint16_t col = v.snr >= 35 ? UI_GOOD : v.snr >= 25 ? UI_POS : UI_WARN;
            int x = x0 + nBars * (bw + 2);
            gfx.fillRect(x, base - h, bw, h, col);
            char c[2] = {SYS[s], 0};
            gfx.setTextPadding(0);
            gfx.setTextColor(UI_LABEL, UI_PANEL);
            gfx.drawString(c, x + 1, base + 3, 1);
            nBars++;
        }
    }
    gfx.drawFastHLine(x0, base, 300, UI_LINE);
    k = snprintf(b, sizeof(b), "IN VIEW %d  TRACKED %d ", inView, tracked);
    for (int s = 0; s < GNSS_COUNT; s++)
        if (nmea.nSv[s]) k += snprintf(b + k, sizeof(b) - k, " %s %u", SYSNAME[s], nmea.nSv[s]);
    cardText(10, 70, 300, 1, UI_LABEL, b);
    if (!inView) cardText(12, 96, 290, 2, UI_LINE, gpsSeen ? "no satellites seen yet: sky in view?" : "no data");

    // Position, time and aid.
    if (fix) {
        snprintf(b, sizeof(b), "%.6f  %.6f", g.lat, g.lon);
        cardText(12, 154, 296, 2, UI_POS, b);
        snprintf(b, sizeof(b), "%.0f m asl  %.1f km/h  %03.0f %s", g.altM, g.speedKmh, g.courseDeg, geo_cardinal(g.courseDeg));
        cardText(12, 172, 296, 2, UI_TEXT, b);
    } else {
        if (myPosSaved) snprintf(b, sizeof(b), "last fix %.4f %.4f", myLat, myLon);
        else snprintf(b, sizeof(b), "no position yet");
        cardText(12, 154, 296, 2, UI_LINE, b);
        cardText(12, 172, 296, 2, UI_LINE, "");
    }
    {
        char clk[12];
        localClock(clk, sizeof(clk), true);
        snprintf(b, sizeof(b), "%s %s", clk, !cfg.tzMin && cfg.dst == TZ_DST_OFF ? "UTC" : "local");
    }
    cardText(12, 194, 90, 1, UI_LABEL, b);
    if (aidSent) snprintf(b, sizeof(b), "aid: %s", aidText);
    else if (gpsModel == GPS_MODEL_L76K) snprintf(b, sizeof(b), "aid: not for this GPS model");
    else if (firstFixMs) snprintf(b, sizeof(b), "aid: not needed");
    else snprintf(b, sizeof(b), "aid: needs time (net or sonde)");
    cardText(100, 194, 210, 1, aidSent ? UI_GOOD : UI_LABEL, b);
    bottomLine(cfg.net ? (netTimeOk() ? "internet: online" : "internet: no time yet") : "open sky helps the fix", UI_LABEL);
}

// Display push timing and skipped pushes, shown in the status.
uint32_t pushCount = 0, pushLastUs = 0, pushMaxUs = 0, pushLastMs = 0, pushHeld = 0, pushSame = 0, sumUs = 0;
// A page identical to the one on the panel is not sent again, but at least this often it is: the panel was
// seen ignoring a frame (see pushCanvas), and a lost frame must not stay on the screen.
#define PUSH_REFRESH_MS 2000
uint32_t mapChangeMs = 0; // last zoom or centre change on the map
#define MAP_HOLD_MS 2500         // keep the old map on the panel this long while new tiles load

// The whole screen is rebuilt every time (static parts and compass included).
void drawUi()
{
    if (dimmed && !blLevel) { // screen off: nothing to show, save the time and the power
        // ...but the sounds go on: the approach meter is normally fed while drawing its page.
        if (screen == SCR_APPROACH && !scanning && cfg.vol) audio_meter(rssiIdle);
        return;
    }
    {
        char c[24];
        snprintf(c, sizeof(c), "draw page %u%s", (unsigned)screen, qrMode ? " qr" : "");
        crumb(c);
    }
    gfx.fillSprite(UI_BG);
    navText[0] = 0;
    navColor = UI_LABEL;
    drawUiBody();
    if (!scanning && !mapdl_busy()) drawNavBar();
    if (askKind) drawAsk();
    if (wifiTrialMs) drawWifiTrial();
    // Map just zoomed or recentred: show it only once complete, not while tiles fill in.
    if (screen == SCR_MAP && !qrMode && !scanning && mapOk && mapview_pending() > 0 && millis() - mapChangeMs < MAP_HOLD_MS) {
        pushHeld++;
        return;
    }
    uint32_t t = micros();
    uint32_t sum = canvasSum();
    sumUs = micros() - t;
    if (sum && sum == lastPushSum && millis() - pushLastMs < PUSH_REFRESH_MS) {
        pushSame++;
        return;
    }
    t = micros();
    // Display, radio and SD card share the SPI bus. The panel was seen ignoring a frame sent right after
    // a radio or SD transfer: a NOP command first takes that hit.
    pushCanvas();
    lastPushSum = sum;
    pushLastUs = micros() - t;
    if (pushLastUs > pushMaxUs) pushMaxUs = pushLastUs;
    pushCount++;
    pushLastMs = millis();
}

static void drawUiBody()
{
    if (mapdl_busy()) drawMapDl();
    else if (scanning) drawScan();
    else if (screen == SCR_MAP) drawMap();
    else if (screen == SCR_HUNT) drawHunt();
    else if (screen == SCR_APPROACH) drawApproach();
    else if (screen == SCR_SETTINGS) drawSettings();
    else if (screen == SCR_HOME) drawHome();
    else if (screen == SCR_GPS) drawGps();
    else if (screen == SCR_NEARBY) drawNearby();
    else drawDiag();
}
