// T-Deck SondeTracker - what the parts of the main program share (main.cpp and the files split from it).
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Only what more than one file uses is here; everything else stays static in its file.
#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <Wire.h>
#include <Preferences.h>
#include <nvs.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <functional>
#include <StreamString.h>
#include "board_pins.h"
#include "sx1262.h"
#include "capture.h"
#include "afc.h"
#include "dfm.h"
#include "m10m20.h"
#include "imet54.h"
#include "presets.h"
#include "wifilist.h"
#include "sondetype.h"
#include "rs41.h"
#include "rs_ecc.h"
#include "nmea.h"
#include "geo.h"
#include "tracklog.h"
#include "scan.h"
#include "audio.h"
#include "tzone.h"
#include "timeutil.h"
#include "predict.h"
#include "sondehub.h"
#include "aprs.h"
#include "uploader.h"
// Optional link to a landing prediction server (separate build with -DPRED_SERVER=1 and its module).
#ifndef PRED_SERVER
#define PRED_SERVER 0
#endif
#ifndef PRED_SERVER_ALLOW_HTTP
#define PRED_SERVER_ALLOW_HTTP 0
#endif
#if PRED_SERVER
#include "predserver.h"
#endif
#include "mapview.h"
#include "mapdl.h"
#include "mysondy.h"
#include "rdzjson.h"
#include "ble_link.h"
#include "rdz_link.h"
#include "input.h"
#include "ubx.h"
#include "gpsbaud.h"
#include "netsvc.h"
#include "strout.h"
#include "cfgtext.h"
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <qrcode.h>
#include <time.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include "version.h"

#if PRED_SERVER_ALLOW_HTTP
#define FW_NAME FW_NAME_B "-test" // bench build pointed at the PC mock
#else
#define FW_NAME FW_NAME_B
#endif

// ---- Types and constants ----
#define BW_DEFAULT 5 // receiver bandwidth 14.6 kHz
struct Theme {
    const char *name;
    uint16_t bg, panel, line, label, text, dim, accent, good, warn, bad, pos, pred, msg, bt;
};
#define UI_LINE (th->line)     // outlines, inactive marks, selection
#define UI_LABEL (th->label)   // small captions
#define UI_TEXT (th->text)
#define UI_ACCENT (th->accent)
#define UI_GOOD (th->good)     // green
#define UI_WARN (th->warn)     // orange
#define UI_BAD (th->bad)       // red
#define UI_POS (th->pos)       // coordinates
#define UI_MSG (th->msg)       // messages
// Debug web page password (user "tdeck"): not real security, it only keeps the page closed to anyone on the
// same network. Changed in the settings (System tab).
#define DEBUG_USER "tdeck" // fixed
#define DEBUG_PASS_DEFAULT "radiosonde"
#define SCAN_BINS 601
#define SCAN_MAX_CAND 4
struct Settings {
    double freq = 404.500;  // Trapani launch site
    uint8_t bwIdx = BW_DEFAULT;
    bool invert = false;
    bool autoInvert = true;
    bool rawLog = true;
    uint8_t sound = 0; // frame sound: 0 soft tick, 1 beep whose pitch follows the signal
    uint8_t vol = 7;   // volume of beeps, alarms and the signal meter: 0 mute - 9 loudest
    uint8_t fvol = 7;  // volume of the sound of each decoded frame: 0 mute - 9 loudest
    // SondeHub upload is opt-in: a sonde on the ground must never be uploaded.
    bool shUpload = false;
    bool shFlightOnly = true; // extra guard: only sondes seen climbing or falling
    uint8_t sharePos = 0;     // own position on the maps: POS_OFF, POS_ALL or one service
    bool shMobile = true;     // station shown as a chase car or as a fixed receiver
    bool aprsUp = false;      // radiosondy.info upload (APRS-IS)
    bool aprsFi = false;      // station position on aprs.fi (main APRS-IS network)
    bool aprsFiCmt = true;    // with the comment of the situation (/aprsfi.txt)
    int32_t aprsPass = -1;    // APRS-IS passcode typed by the user, -1 not set
    uint8_t staMob = 1;       // station position, mobile: STA_MOB_S
    uint8_t staFix = 1;       // fixed: STA_FIX_MIN
    uint8_t fixWait = 1;      // station position only after a good GPS fix lasting FIX_WAIT_S seconds
    uint8_t minMove = 0;      // mobile: no position until moved MIN_MOVE_M metres (0 = off)
    uint8_t launchH = 1;      // next launches looked for within LAUNCH_H_S (24 h by default)
    uint8_t nearR = 4;        // Near list radius: RADIUS_KM (300 km by default)
    uint8_t landR = 5;        // Landed list radius: RADIUS_KM (400 km by default)
    bool shLog = true;        // SondeHub JSON of every frame on the SD card (/sondehub), for SondeHub's review
    bool shLive = true;       // SondeHub's prediction of the followed sonde from its live feed (MQTT websocket)
    uint8_t predWinds = NET_WINDS_AUTO; // winds of the own prediction (NET_WINDS_*): Open-Meteo below the sonde
    bool netPred = true;      // own prediction also from SondeHub's positions, used only when SondeHub has none
    uint8_t mobIcon = 0;      // APRS icon of the mobile station: APRS_MOBILE_SYM (person by default)
    bool dbgServer = false;   // HTTP debug pages at /debug (remote screen, keys, logs)
    bool webUi = false;       // web interface at / (dashboard, map, radio, settings)
    uint8_t apps = 0;         // hunting apps: 0 off, 1 Bluetooth (MySondy), 2 Bluetooth + Wi-Fi (rdz JSON)
    bool touch = true;        // touch screen input
    bool net = false;         // internet through the Wi-Fi (phone hotspot): time, GPS aid; never uploads
    bool wifiPs = false;      // Wi-Fi power save (modem sleep): off by default, it lost the link at home
    int16_t tzMin = 60;       // local time: UTC offset in minutes (Italy: +60)
    uint8_t dst = TZ_DST_EU;  // daylight saving time: off, on (+1 h), automatic with the European rule
    uint8_t bright = 0;       // display brightness choice, index in BL_LEVEL (0 = full)
    uint8_t theme = 0;        // index in THEMES: 0 Desert, 1 Olive, 2 Navy, 3 Sun
    uint8_t stype = ST_AUTO;  // sonde type: AUTO (decoders take turns) or fixed
    bool fullFrames = true;   // receive whole 320/518-byte frames (off: 255 bytes + erasures)
    uint8_t dim = 2;          // screen timeout: SCREEN_OFF_S[dim] seconds without input (0 = always on)
    uint8_t dimLvl = 0;       // at the timeout: 0 the screen goes off, 1-3 it is dimmed (3 darkest)
    uint8_t autoLock = 0;     // AUTOLOCK_S[autoLock] seconds without input lock keys and touch (0 = off)
    uint8_t tbSpeed = 0;      // trackball: 0 fast, 1 medium, 2 slow (TB_EDGES[tbSpeed] edges per step)
    char ssid[33] = "";
    char pass[64] = "";
    char call[16] = "";
    char dbgPass[24] = DEBUG_PASS_DEFAULT; // debug web page (HTTP Basic, user "tdeck")
#if PRED_SERVER
    bool psOn = false;   // frames to the prediction server (asks first)
    char psUrl[100] = "";
    char psTok[100] = ""; // never shown, logged or in /status
#endif
};
struct Stats {
    uint32_t sync = 0;
    uint32_t eccOk = 0;
    uint32_t gpsOk = 0;
};
// Last valid sonde position, kept when frames stop (landing site).
struct SondeTrack {
    bool have = false;
    double lat = 0, lon = 0, alt = 0;
    float vH = 0, vDir = 0, vV = 0;
    uint8_t sats = 0;
    uint32_t ms = 0;
    char id[16] = "";
    bool manual = false;   // typed in by the user, not received
    bool restored = false; // loaded from flash after a reboot
    bool fromNet = false;  // taken from SondeHub (internet) while the radio does not hear the sonde
    uint32_t unixT = 0;    // sonde GPS time of this position, 0 = unknown
};
// Where the chosen landing point comes from (bestPred), for the labels.
enum { PSRC_NONE, PSRC_OWN, PSRC_SH, PSRC_SRV, PSRC_MODEL }; // MODEL: own, with the weather model below the sonde
// Continuous scan (v0.89): the preset frequencies first, then sweeps of the band, listening on the strongest
// channels in between, until a sonde is found (the user keeps it or not) or the scan is stopped.
enum { SCAN_PRESETS, SCAN_SWEEP, SCAN_TRY, SCAN_ASK };
// Last log lines in PSRAM, served by the debug server.
#define LOG_RING_LINES 60
#define LOG_RING_LEN 420
enum { ASK_NONE, ASK_SAVE_PRESET, ASK_DELETE_PRESET, ASK_UPLOAD_SH, ASK_UPLOAD_APRS, ASK_SAVE_WIFI, ASK_DELETE_WIFI,
       ASK_UPLOAD_APRSFI, ASK_SCAN_FOUND, ASK_UPLOAD_PS, ASK_GPS_RESET, ASK_MAPDL, ASK_MAPDL_STOP, ASK_SAVED_WIFI,
       ASK_NEW_VERSION, ASK_NEW_VERSION_NO, ASK_FACTORY1, ASK_FACTORY2, ASK_BACKUP, ASK_RESTORE };
// Settings are four tabs of rows: in a tab of up to ten rows digits 1-9 and 0 reach them directly (a longer
// tab has no digits, half the rows would lack one); the trackball and the touch screen reach every row.
// Items keep their numbers (0-57) across the tabs.
// Rows 44-46 exist only in the build with the prediction server; 47-49 are in both.
#define SET_ROWS 58
#if PRED_SERVER
#define SET_TAB_MAX 32
#else
#define SET_TAB_MAX 29
#endif
#define SET_TABS 4

#define THEME_COUNT 4 // entries of THEMES (main.cpp): another count there does not compile
#define UI_DIM (th->dim)
// SondeHub telemetry upload: suspended until SondeHub approves the software (they asked for whole flights of
// every sonde type first). Meanwhile every frame is kept as SondeHub JSON on the SD card (/sondehub).
#define SH_TELEMETRY_APPROVED 0
// How often the station position is sent (SondeHub and radiosondy.info).
#define STA_MOB_N 6
#define STA_FIX_N 3
// "Send my position": nowhere, everywhere, or one service only.
enum { POS_OFF, POS_ALL, POS_SH, POS_RS, POS_FI, POS_N };
#define FIX_WAIT_N 4
#define LAUNCH_H_N 5
// Radius of the Near and Landed lists (SondeHub /sondes?distance=): fixed steps, chosen in the settings.
#define RADIUS_N 7
#define MIN_MOVE_N 4
#define ABOUT_AUTHOR "IT9KVB"

#define UI_BG (th->bg)         // page background
#define UI_PANEL (th->panel)   // cards and status bar
#define UI_PRED (th->pred)     // predicted landing
#define UI_BT (th->bt)         // blue: a hunting app is linked
#define SH_DOC_URL "https://github.com/N1k0droid/t-deck-sonde-tracker/blob/main/docs/SONDEHUB.md"
#define TRK_MAX 600
#define TRK_INTERVAL_MS 5000
enum Screen : uint8_t {
    SCR_HUNT, SCR_MAP, SCR_APPROACH, SCR_DIAG, SCR_SETTINGS, SCR_HOME, SCR_GPS, SCR_NEARBY, SCR_COUNT
};
#define EDIT_KINDS 11
#define ASK_X 20
#define ASK_Y 64
#define ASK_W 280
#define ASK_LINE_H 16
#define ASK_BTN_Y (ASK_Y + 62 + ASK_LINE_H * askExtra)
#define ASK_BTN_W 100
#define ASK_BTN_H 30
#define ASK_YES_X (ASK_X + 28)
#define ASK_NO_X (ASK_X + ASK_W - 28 - ASK_BTN_W)
#define NAV_HIT_Y 206 // touch areas reach a bit above the bar: easier to hit with a finger
#define NAV_HIT_W 52
#define SAVED_ROWS 9
#define SET_VISIBLE 9
#define SET_Y0 46
#define SET_ROW_H 16
#define TZ_ROWS 9
#define PRESET_ROWS 9
#define WIFI_ROWS 9
#define MAP_BTN 30
#define MAP_BTN_X (320 - MAP_BTN - 6)
#define MAP_BTN_Y 8
#define QR_BTN_X 6
#define QR_BTN_Y 8
#define HOME_COLS 4
#define HOME_BTNS 8
#define HOME_W 75
#define HOME_H 92

#define NEAR_Y0 46
#define NEAR_ROW_H 18
#define NEAR_ROWS 9

// ---- Variables defined in main.cpp ----
extern const Theme *th;
extern char sdDir[32];
extern char logPath[48], trackDir[48], settingsPath[48];
extern TFT_eSprite gfx;
extern Capture cap;
extern Settings cfg;
extern Stats stats;
extern Rs41Result last;
extern SondeTrack track;
extern NmeaParser nmea;
extern GpsModel gpsModel;
extern bool gpsSeen;
extern NetResult *netr;
extern uint8_t predSrc;
extern bool navSrv;
#if PRED_SERVER
extern PredSrvResult psRes;
#endif
#if PRED_SERVER
extern bool psHave;
#endif
extern const uint32_t LANDED_PERIOD_S[4];
extern float *trkLat, *trkLon;
extern int nTrk;
extern uint16_t trkGen;
extern uint8_t editKind;
extern Prediction pred;
extern bool navPred;
extern uint8_t scanPhase;
extern int8_t scanRssi[SCAN_BINS];
extern int8_t scanHold[SCAN_BINS];
extern uint32_t scanCandKhz[SCAN_MAX_CAND];
extern uint8_t scanCandType[SCAN_MAX_CAND];
extern int8_t scanCandRssi[SCAN_MAX_CAND];
extern int scanNCand;
extern int scanIdx;
extern int scanPos;
extern int scanRound;
extern int scanNoise;
extern uint32_t scanStartMs;
extern bool scanning;
extern uint32_t lastOkMs;
extern char uiMsg[48];
extern uint32_t uiMsgMs;
extern bool haveLast;
extern float lastRssi;
extern bool sdOk;
extern bool textEditing;
extern uint32_t sdHz;
extern String textInput;
extern float rssiIdle;
extern uint32_t shLogLines;
extern Preset *plist;
extern int nPlist;
extern uint8_t rxType;
extern Afc afc;
extern uint8_t afcBwSearch, afcBwLock;
extern char *logRing;
extern int logRingNext, logRingCount;
extern bool screenLocked;
extern bool myPosSaved;
extern double myLat, myLon;
extern uint32_t firstFixMs;
extern bool aidSent;
extern char aidText[48];
extern float ownHeading;
extern SavedNet *wifiSaved;
extern int nWifiSaved;
extern uint32_t webNearMs, webLandedMs, webLaunchMs, webSumMs;
extern int webLandedIdx;
extern char webSummary[12];
extern const Theme THEMES[THEME_COUNT];
extern const uint8_t BL_LEVEL[5];
extern Preferences prefs;
extern uint8_t polInv[ST_COUNT];
extern uint32_t gpsBaud;
extern uint32_t gpsFoundBaud;
extern int32_t gpsSavedBaud;
extern bool gpsAutoReset;
extern uint32_t launchGen;
extern int setTab;
extern int setFocus;
extern const uint16_t STA_MOB_S[STA_MOB_N];
extern const uint8_t STA_FIX_MIN[STA_FIX_N];
extern const char *const POS_NAME[POS_N];
extern const char *const LAUNCH_H_NAME[LAUNCH_H_N];
extern const char *const PRED_WINDS_NAME[NET_WINDS_N];
extern const char *const RADIUS_NAME[RADIUS_N];
extern const char *const FIX_WAIT_NAME[FIX_WAIT_N];
extern const char *const BRIGHT_NAME[5];
extern const char *const TB_NAME[3];
extern char wifiPickSsid[33];
extern const uint8_t TB_EDGES[3];
extern TFT_eSPI tft;
extern uint32_t lastPushSum;
extern uint8_t blLevel;
extern Rs41Calib calib;
extern float shDiffM;
extern int qrMode;
extern bool mapOk;
extern uint32_t trkMs;
extern uint8_t screen;
extern int homeFocus;
extern int setTop;
extern char navText[64];
extern uint16_t navColor;
extern const char *const EDIT_LABEL[EDIT_KINDS];
extern float apPeak;
extern uint32_t apPeakMs;
extern bool radioOk;
extern bool kbOk;
extern bool wifiPassOpen;
extern uint32_t lastUi;
extern CaptureResult capRes;
extern uint32_t wifiTrialMs;
extern bool dimmed;
extern bool savedOpen;
extern int savedFocus;
extern char wifiAskSsid[33];
extern char followSerial[12];
extern int nearFocus;
extern double nearRefLat, nearRefLon;
extern int nearOrder[NET_MAX_LANDED + NET_MAX_LAUNCH];
extern int nearCount;
extern int shTab;
extern int landedIdx;
extern const char *const LANDED_PERIOD_NAME[4];
extern int shDetail;
extern char detailSerial[12];
extern uint32_t detailLaunchT;
extern const uint16_t RADIUS_KM[RADIUS_N];

// ---- Functions of main.cpp ----
void powerCyclePeripherals();
void crumb(const char *what);
bool bestPred(double *lat, double *lon, int *etaS, bool *fromSh);
bool psPredOk();
const char *predLabel();
bool shPredOk();
const ShPrediction *shPred();
const char *followId();
void setMsg(const char *m);
int activePreset();
void resetStats();
void radioChanged();
void logRemember(const char *line);
void logLine(const char *path, const char *line);
void setMsgf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *huntId();
void exportKml();
bool myFixOk();
bool netTimeOk();
void localClock(char *b, size_t n, bool withSec);
bool ownHeadingOk();
void setFreq(double mhz, bool msg = false);
void usePreset(int i);
void presetsAuto();
void addDefaultPresets();
void nextPreset();
void savePresetNamed(const String &typed);
void deletePresetAsk(int i);
void wifiSavedLoad();
void savedPick(int row);
void savedDeleteAsk(int row);
void askAnswer(bool yes);
void scanFinish(bool found);
void scanStart();
void changeFreq(double delta);
void setTarget(const String &text);
void setLocked(bool on);
void polSet(int m);
void navSet(int m);
void soundToggle();
void statusText(Print &o);
void inputNow();
void conKey(char k);
int keyByName(const char *n);
bool netHaveCentre();
void rdzFill(RdzSonde &s, RdzGps &g);
uint32_t sdChecksum(const char *path, size_t *len);
void blSet(uint8_t level);
bool posTo(uint8_t service);
void startEdit(uint8_t kind);
bool aprsReady();
bool needSsid();
const char *aprsMissing();
void pushUploaderCfg();
const char *dstName();
void savedOpenList();
void wifiTrialKeepPrev();
void wifiTrialStart();
void aprsFiLoad();
void cycleSondeType();
void openPresetList(bool fromKey);
void fmtDist(char *b, size_t n, double m, int dec);
void fitText(char *s, uint8_t font, int maxW, bool keepEnd = false);
void pushCanvas();
uint32_t canvasSum();
bool srvPoint(double *, double *, int *);
bool typeRotates();
void applyRadio(bool keepPol = false);
bool msgActive();
void drawWifiTrial();
void drawScan();
void saveLastPos();
int localOffsetS(uint32_t t);
void manualTrack(double lat, double lon);
void applyNet();

// ---- Functions of nearby.cpp ----
bool refPoint(double *lat, double *lon);
bool shLanded(const ShSonde &s, long now);
void followSonde(const ShSonde &s);
void unfollowSonde();
void targetSummary(const ShSummary &s);
int launchIndex(uint32_t t);
void targetLaunch(int i);
void drawNearby();
bool searchInBox();
bool nearKey(char k);
bool nearBack();
void nearInput(const InputEvent &e);

// ---- Variables defined in screens.cpp ----
extern uint8_t askKind;
extern bool askYes;
extern char askLine1[48], askLine2[160];
extern const char *const SET_TAB_NAME[SET_TABS];
extern const uint8_t SET_TAB_N[SET_TABS];
extern const uint8_t SET_TAB_ITEMS[SET_TABS][SET_TAB_MAX];
extern bool shInfoOpen;
extern WifiNet wifiNets[WIFI_SCAN_MAX];
extern bool wifiScanning;
extern bool aboutOpen;
extern bool wifiStatOpen;
extern bool tzOpen;
extern int tzFocus;
extern uint8_t askExtra;
extern char askAltKey;
extern float deckBattV;
extern bool presetOpen;
extern bool presetFromKey;
extern int presetFocus;
extern char presetQuery[17];
extern int16_t presetRows[PRESET_MAX + 2];
extern int nPresetRows;
extern bool wifiOpen;
extern int wifiFocus;
extern int wifiN;
extern char mapDlLast[48];
extern uint32_t pushCount, pushLastUs, pushMaxUs, pushLastMs, pushHeld, pushSame, sumUs;
extern uint32_t mapChangeMs;

// ---- Functions of screens.cpp ----
void drawUi();
int deckBattPct();
bool trackStale();
const char *waitText();
void sondeInfoLine(char *b, size_t n);
double signalLostM(double sdist);
void diagLines(const std::function<void(int, uint16_t, const String &)> &line, bool forWeb = false);
bool wifiPick(int i, bool askPass = true, const char *pass = nullptr);
void tzPick(int i);
void askOpen(uint8_t kind, const char *line1, const char *line2);
int setRowOf(int item);
void wifiScan();
void huntText(int x, int y, int w, uint8_t font, uint16_t color, const char *text);
int listTop(int focus, int rows);
void rowHighlight(int y, int h);
int popRowAt(int y, int top);
bool tabHit(int y);
void drawTab(int t, const char *label, bool on);
void cardFrame(int x, int y, int w, int h);
void cardText(int x, int y, int w, uint8_t font, uint16_t color, const char *text);
void battPoll();
void drawScrolling(const char *t, int x, int y, int w, uint8_t font, uint32_t sinceMs, bool force = false);
void drawStatusBar();
void bottomLine(const char *text, uint16_t color);
void presetFilter();
void mapDlBegin();
void setTabGo(int t);
void wifiScanPoll();
void trackPointAdd(double lat, double lon);
void qrNext();
bool mapDlButtonHit(const InputEvent &e);
void mapDlAsk();
void mapDlStopAsk();
void mapDlEnd(int r);
void homeRect(int i, int *x, int *y);

// ---- Variables defined in settings.cpp ----
extern uint32_t setGen;
extern const char *const SET_NAME[SET_ROWS];
extern uint32_t cfgBakDirtyMs;
extern uint32_t cfgBakWrittenMs;
extern char verPrev[24];
extern bool verPending;
extern bool nvsHadSettings;
extern char cfgUnlisted[48];

// ---- Functions of settings.cpp ----
void settingDone(const char *msg = nullptr);
void settingsValues(const std::function<void(int, uint16_t, const char *)> &val);
void applyText(bool fromDevice = true);
void settingsAction(int item);
void setAprsPass(const String &typed);
void loadSettings();
void saveSettings();
void uploadOn();
void aprsOn();
void aprsFiOn();
void cfgCheckKeys();
void cfgBakPoll();
void versionCheck();
void versionAsk();
void versionAskNo();
void versionAnswer(bool keep);
bool backupHave();
void backupNow();
void restoreNow();
void factoryResetNow();
void settingsKey(char k);

// ---- Functions of web.cpp ----
const char *shReplyWord(const char *msg);
void pollDebugServer();
