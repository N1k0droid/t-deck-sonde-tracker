// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Main program: display, keyboard, pages, settings, GPS, SD logs, internet.
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "app.h"
#define KB_ADDR 0x55

// ---- Themes (RGB565), chosen in the settings ----
// "Desert" is Navy with red and blue swapped, except warnings and alarms (orange, red: they must not turn
// blue); "Sun" is black on white for direct sunlight.
#define RB_SWAP(c) ((((c) & 0x1F) << 11) | ((c) & 0x07E0) | (((c) >> 11) & 0x1F))
const Theme THEMES[] = {
    {"Desert", RB_SWAP(0x0863), RB_SWAP(0x1106), RB_SWAP(0x322B), RB_SWAP(0x7C74), 0xFFFF, RB_SWAP(0xCE9C),
     RB_SWAP(0x3E5F), RB_SWAP(0x3E8D), 0xFCE8, 0xFACB, RB_SWAP(0xFEC9), RB_SWAP(0xE35C),
     RB_SWAP(0xFFE0), 0x2C7F},
    // Olive: the Desert family without blue touches, amber accents.
    {"Olive", 0x2902, 0x41E4, 0x6B08, 0xACAD, 0xFFFF, 0xE696, 0xFD80, 0x3E8D, 0xFCE8, 0xFACB, 0xFEC9, 0xE35C, 0xFF2F, 0x2C7F},
    {"Navy", 0x0863, 0x1106, 0x322B, 0x7C74, 0xFFFF, 0xCE9C, 0x3E5F, 0x3E8D, 0xFCE8, 0xFACB, 0xFEC9, 0xE35C, 0xFFE0, 0x2C7F},
    {"Sun", 0xFFFF, 0xE73C, 0x9CD3, 0x4208, 0x0000, 0x2104, 0x0019, 0x03E0, 0xCAC0, 0xB800, 0x7A60, 0x8010, 0x0013, 0x041F},
};
const Theme *th = &THEMES[0];
// Files of this firmware on the SD card: one folder per build, public or private (user's request, 24/11/2026); /maps and
// /downloads stay at the root, shared with other firmware. sdLayout() fills the paths at boot.
#define SD_DIR_PUBLIC "/t-deck-sonde-tracker"
char sdDir[32] = SD_DIR_PUBLIC;
char logPath[48] = SD_DIR_PUBLIC "/log.txt", trackDir[48] = SD_DIR_PUBLIC "/sonde",
     settingsPath[48] = SD_DIR_PUBLIC "/settings.txt";
static char rawPath[48] = SD_DIR_PUBLIC "/raw.txt", shLogDir[48] = SD_DIR_PUBLIC "/sondehub",
            fieldPath[56] = SD_DIR_PUBLIC "/field_debug.txt", aprsfiPath[48] = SD_DIR_PUBLIC "/aprsfi.txt",
            gpsdbPath[48] = SD_DIR_PUBLIC "/gpsdb.ubx", presetPath[48] = SD_DIR_PUBLIC "/presets.txt",
            wifiPath[48] = SD_DIR_PUBLIC "/wifi.txt";
#define UI_MSG_MS 6000
#define SCAN_START_KHZ 400000
#define SCAN_STEP_KHZ 10
#define SCAN_DWELL_MS 3500  // per candidate: three frames worth of time
#define SCAN_MIN_ABOVE_DB 8 // over the sweep median
#define SCAN_CHUNK 40       // channels measured per loop pass: keys, GPS and screen stay alive
#define SCAN_SKIP_MS (10UL * 60 * 1000) // a channel tried without a decode is left alone this long
#define SCAN_SKIP_TOL_KHZ 10
#define AUTO_INVERT_MS 4000
#define AUTO_ROTATE_MS 2500 // per decoder and polarity while AUTO rotates: frames come every second (bench: 1-2 s to the first one)
#define GPS_FIX_MAX_AGE_MS 5000
#define LOST_SIGNAL_MS 30000
#define LASTPOS_SAVE_MS 15000
#define HEADING_MIN_KMH 4.0f // below this the GPS course is noise: arrow goes north-up

TFT_eSPI tft;
// Every screen is drawn whole into this PSRAM canvas and sent in one go: nothing of the
// previous screen can survive, and nothing flickers.
TFT_eSprite gfx(&tft);

// "850 m" below 1 km, else km with 'dec' decimals.
void fmtDist(char *b, size_t n, double m, int dec)
{
    if (m < 1000.0) snprintf(b, n, "%.0f m", m);
    else snprintf(b, n, "%.*f km", dec, m / 1000.0);
}

// Cuts a text so it fits maxW pixels in that font: from the end (names), or from the start (text being typed,
// whose end must stay in view).
void fitText(char *s, uint8_t font, int maxW, bool keepEnd)
{
    size_t n = strlen(s);
    while (n > 1 && gfx.textWidth(s, font) > maxW) {
        if (keepEnd) memmove(s, s + 1, n--);
        else s[--n] = 0;
    }
}

// Sends the canvas to the display. Display, radio and SD card share the SPI bus, and the panel was seen
// ignoring (whole or half) frames sent right after a radio or SD transfer: a NOP command first takes
// that hit. Every push goes through here (screens, splash, boot steps, scan progress).
uint32_t lastPushSum = 0; // fingerprint of the canvas drawUi sent last (0: unknown, send)

void pushCanvas()
{
    tft.writecommand(TFT_NOP);
    gfx.pushSprite(0, 0);
    lastPushSum = 0; // drawUi sets it after its own push
}

// Fingerprint of the whole canvas (FNV-1a over 32-bit words): about 2 ms, against 36 ms to send it.
uint32_t canvasSum()
{
    const uint32_t *p = (const uint32_t *)gfx.getPointer();
    if (!p) return 0;
    uint32_t h = 2166136261u;
    for (int i = 0, n = gfx.width() * gfx.height() / 2; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h ? h : 1;
}

// Peripherals (touch, keyboard, radio, GPS) switched off and on: the only cure for a stuck GT911 touch
// controller after a warm restart (seen in v0.55). Used at boot and by the debug page /i2c?power=1.
void powerCyclePeripherals()
{
    digitalWrite(BOARD_POWERON, LOW);
    delay(300);
    digitalWrite(BOARD_POWERON, HIGH);
    delay(300); // touch controller and keyboard start again
    input_note_power_cycle();
}

// ---- Breadcrumbs and watchdog ----
// Before each step the main loop writes what it is doing into RTC memory, which survives a reset.
// If the loop ever stops for 15 s the task watchdog restarts the T-Deck, and the next start logs the
// last breadcrumb: the step that hung (e.g. the map tile being decoded).
#define CRUMB_MAGIC 0x5EC0DE41u
#define LOOP_WDT_S 15
RTC_NOINIT_ATTR static uint32_t crumbMagic;
RTC_NOINIT_ATTR static char crumbText[64];
static char lastRunNote[96] = ""; // what the previous run was doing when it was stopped, "" = clean start

// Loop profiler: the time between two breadcrumbs is charged to the first one; the slowest steps are kept.
struct SlowStep {
    char name[28];
    uint32_t ms, atMs;
};
static SlowStep slowSteps[5];
static uint32_t prevCrumbUs = 0;

// Field debug build (-DFIELD_DEBUG=1, command line only): the whole /status every 30 s in /field_debug.txt,
// and every loop step over 1 s with the last key or tap before it.
#ifndef FIELD_DEBUG
#define FIELD_DEBUG 0
#endif
static char fieldAction[48] = "none";  // last key or tap
static uint32_t fieldActionMs = 0;
static char fieldStall[128] = "";      // written by the loop, not inside crumb()

// Called many times per loop pass: the fast path is one string copy. crumbText still holds the previous
// step when the time is charged to it.
void crumb(const char *what)
{
    uint32_t now = micros();
    uint32_t ms = (now - prevCrumbUs) / 1000;
    if (prevCrumbUs && ms >= 25 && crumbMagic == CRUMB_MAGIC) {
        const size_t nn = sizeof(slowSteps[0].name) - 1;
        int k = -1, low = 0; // the same step if already listed, else the fastest slot
        for (int i = 0; i < 5; i++) {
            if (!strncmp(slowSteps[i].name, crumbText, nn)) k = i;
            if (slowSteps[i].ms < slowSteps[low].ms) low = i;
        }
        bool take = k >= 0 ? ms >= slowSteps[k].ms || millis() - slowSteps[k].atMs > 30000 : ms > slowSteps[low].ms;
        if (k < 0) k = low;
        if (FIELD_DEBUG && ms >= 1000 && !fieldStall[0])
            snprintf(fieldStall, sizeof(fieldStall), "# stall %lu ms in \"%.40s\", last action %s %lu ms before",
                     (unsigned long)ms, crumbText, fieldAction, (unsigned long)(millis() - ms - fieldActionMs));
        if (take) {
            strncpy(slowSteps[k].name, crumbText, nn);
            slowSteps[k].name[nn] = 0;
            slowSteps[k].ms = ms;
            slowSteps[k].atMs = millis();
        }
    }
    prevCrumbUs = now;
    strncpy(crumbText, what, sizeof(crumbText) - 1);
    crumbText[sizeof(crumbText) - 1] = 0;
    crumbMagic = CRUMB_MAGIC;
}

static void crumbTile(const char *path)
{
    char b[64];
    snprintf(b, sizeof(b), "map tile %s", path);
    crumb(b);
}

// ---- Display backlight ----
// The backlight driver has 16 steps and is set with pulses on its enable pin (as in the LilyGO examples),
// not with PWM: each short low pulse lowers the level by one, going below 1 wraps to 16.
#define BL_STEPS 16
const uint8_t BL_LEVEL[5] = {16, 12, 8, 4, 2}; // settings choices: 100, 75, 50, 25, 12 %
uint8_t blLevel = 0;                           // 0 = off

void blSet(uint8_t level)
{
    if (level > BL_STEPS) level = BL_STEPS;
    if (level == 0) {
        digitalWrite(BOARD_BL_PIN, LOW);
        delay(3); // long low: the driver switches off
        blLevel = 0;
        return;
    }
    if (blLevel == 0) {
        digitalWrite(BOARD_BL_PIN, HIGH); // switches on at full brightness
        delayMicroseconds(30);
        blLevel = BL_STEPS;
    }
    int pulses = (blLevel - level + BL_STEPS) % BL_STEPS;
    for (int i = 0; i < pulses; i++) {
        digitalWrite(BOARD_BL_PIN, LOW);
        digitalWrite(BOARD_BL_PIN, HIGH);
    }
    blLevel = level;
}
static Sx1262 radio(SPI, RADIO_CS_PIN, RADIO_RST_PIN, RADIO_BUSY_PIN, RADIO_DIO1_PIN);
Capture cap(radio);
// NVS namespaces ("rs41poc", "rs41last", "rs41me", "rs41pre") keep their first-version names: renaming
// them would lose every saved setting.
Preferences prefs;

Settings cfg;

// Polarity that last decoded each type (1 inverted). Real sondes keep theirs: with automatic polarity
// every type starts with it, so a change of frequency, type or preset hears the first frame at once.
uint8_t polInv[ST_COUNT] = {0};
static uint8_t polFlips = 0; // automatic switches since the type was set
static uint32_t tuneMs = 0, firstOkMs = 0; // last change of the radio; first frame after it (ms, 0 = none yet)

Stats stats;

Rs41Result last;
Rs41Calib calib;

SondeTrack track;

// Onboard GPS: u-blox M10Q (38400) or L76K (9600) depending on the batch; another firmware may have
// left it at another speed (gpsbaud.h).
NmeaParser nmea;
uint32_t gpsBaud = 38400;
static GpsBaudSearch gpsSearch;
GpsModel gpsModel = GPS_MODEL_UNKNOWN;
uint32_t gpsFoundBaud = 0; // speed it had when found in this start, before we switched it
int32_t gpsSavedBaud = -1; // u-blox speed saved in BBR/Flash: 0 none, -1 unknown
bool gpsAutoReset = false; // sent once per start, when the GPS is not heard at any speed
bool gpsSeen = false;
static uint32_t gpsFixMs = 0;
static uint32_t gpsUtc = 0, gpsUtcMs = 0; // last UTC from the GPS and when it arrived
// SondeHub (internet, read only): last answers and the sonde we follow.
NetResult *netr = nullptr; // SondeHub answers, in PSRAM (allocated in setup)
static uint32_t netSeen = 0;
char followSerial[12] = ""; // picked in the Nearby list; "" = the sonde being received
float shDiffM = -1;         // radio vs SondeHub position of the same sonde, metres
int nearFocus = 0;
double nearRefLat = 0, nearRefLon = 0; // Nearby list: reference point and order by distance
int nearOrder[NET_MAX_LANDED + NET_MAX_LAUNCH];
int nearCount = 0;
uint8_t predSrc = PSRC_NONE;
bool navSrv = false; // n key: the prediction server's point, whatever the automatic choice
static bool psActive();
#if PRED_SERVER
PredSrvResult psRes; // latest answer of the prediction server
bool psHave = false;
#endif
static double predGround(); // ground level for the prediction: terrain at the landing point, own altitude, sea level
struct ShPrediction;
int qrMode = 0; // map QR overlay: 0 off, 1 sonde position, 2 predicted landing
int shTab = 0;           // SondeHub page tab: 0 near, 1 landed, 2 launches, 3 search
int landedIdx = 2;        // landed period: 3h, 12h, 24h, 7d
const uint32_t LANDED_PERIOD_S[4] = {3 * 3600, 12 * 3600, 24 * 3600, 7 * 86400};
const char *const LANDED_PERIOD_NAME[4] = {"3h", "12h", "24h", "7d"};
int shDetail = 0;         // details view: 0 none, 1 serial summary, 2 launch
char detailSerial[12] = "";
uint32_t detailLaunchT = 0; // launch shown in the details, by its time (the list is rebuilt now and then)
uint32_t launchGen = 0; // grows each time the Launches tab is opened (netsvc rebuilds the schedule)
static bool followStale = false, sondesFast = false; // last request, for /status
bool mapOk = false;
float *trkLat, *trkLon; // sonde track for the map, TRK_MAX points in PSRAM (psramArrays)
int nTrk = 0;
uint16_t trkGen = 0; // changes when the track is cleared or thinned: the web map then reloads it whole
uint32_t trkMs = 0;
uint8_t screen = SCR_HOME;
// Pages left behind, newest last: Back returns to them, Home clears them.
#define NAV_DEPTH 4
static uint8_t navStack[NAV_DEPTH];
static int navDepth = 0;
int homeFocus = 0;    // selected button on the Home page (trackball)
int setTab = 0;       // settings tab: Radio, Network, Display, System
int setFocus = 0;     // selected row in the settings tab
int setTop = 0;       // first settings row shown
char navText[64] = ""; // text of the bottom bar, set by each page
uint16_t navColor = UI_LABEL;
const uint16_t STA_MOB_S[STA_MOB_N] = {30, 60, 120, 300, 600, 900};
const uint8_t STA_FIX_MIN[STA_FIX_N] = {10, 30, 60};
const char *const POS_NAME[POS_N] = {"off", "all", "SondeHub", "radiosondy", "aprs.fi"};
// SondeHub gets nothing until it approves this software: "all" means radiosondy.info and aprs.fi meanwhile.
bool posTo(uint8_t service)
{
    if (service == POS_SH && !SH_TELEMETRY_APPROVED) return false;
    return cfg.sharePos == POS_ALL || cfg.sharePos == service;
}
static const uint16_t FIX_WAIT_S[FIX_WAIT_N] = {30, 60, 120, 300};
static const uint32_t LAUNCH_H_S[LAUNCH_H_N] = {12 * 3600, 24 * 3600, 3 * 86400, 5 * 86400, 7 * 86400};
const char *const LAUNCH_H_NAME[LAUNCH_H_N] = {"12 h", "24 h", "3 days", "5 days", "7 days"};
const char *const PRED_WINDS_NAME[NET_WINDS_N] = {"auto", "sonde only", "SondeHub"};
const uint16_t RADIUS_KM[RADIUS_N] = {25, 50, 100, 200, 300, 400, 500};
const char *const RADIUS_NAME[RADIUS_N] = {"25 km", "50 km", "100 km", "200 km", "300 km", "400 km", "500 km"};
const char *const FIX_WAIT_NAME[FIX_WAIT_N] = {"30 s", "1 min", "2 min", "5 min"};
const char *const BRIGHT_NAME[5] = {"100%", "75%", "50%", "25%", "12%"};
const char *const TB_NAME[3] = {"fast", "medium", "slow"};
static const uint16_t MIN_MOVE_M[MIN_MOVE_N] = {0, 200, 500, 1000};
uint8_t editKind = 0; // text entry: 0 frequency, 1 target, 2 Wi-Fi name, 3 Wi-Fi password, 4 callsign, 5 serial,
                             // 6 name of a new preset, 7 APRS passcode, 8 web password, 9 server URL, 10 server token
const char *const EDIT_LABEL[EDIT_KINDS] = {"FREQ",          "LAT LON",      "WIFI NAME",  "WIFI PASS",
                                                   "CALLSIGN",      "SERIAL",       "PRESET NAME", "APRS PASSCODE",
                                                   "WEB PASSWORD",  "SERVER URL",   "SERVER TOKEN"};
static int flightRun = 0;
static bool flightSeen = false; // this sonde has really been flying
float apPeak = -140;
uint32_t apPeakMs = 0;
static int ascentFrames = 0;
static int descentFrames = 0;
static bool burstAnnounced = false;
static bool lostAnnounced = false;
static uint32_t lastPosSaveMs = 0;
static WindProfile wind;
Prediction pred = {};
static float vvEma = 0;
bool navPred = false; // arrow and distance point to the predicted landing
uint8_t scanPhase = SCAN_SWEEP;
int8_t scanRssi[SCAN_BINS];  // current sweep
static int8_t scanLast[SCAN_BINS];  // previous sweep: bursts missed by one sweep show in the other
int8_t scanHold[SCAN_BINS];  // highest seen since the scan started (drawn dim)
uint32_t scanCandKhz[SCAN_MAX_CAND];
uint8_t scanCandType[SCAN_MAX_CAND]; // a preset's sonde type, ST_AUTO from the sweep
int8_t scanCandRssi[SCAN_MAX_CAND];
int scanNCand = 0;
int scanIdx = 0;
int scanPos = 0;      // next bin, or next preset, to measure
int scanRound = 0;    // sweeps done
int scanNoise = -110; // dBm, median of the last measurement
uint32_t scanStartMs = 0;
static ScanSkip scanSkip;
bool scanning = false;
static uint32_t scanDeadline = 0;
static double scanPrevFreq = 0;
static bool scanPrevInvert = false; // polarity before the scan: each candidate starts from it, a failed scan restores it
static uint8_t scanPrevRx = 0;
uint32_t lastOkMs = 0;   // last RS-corrected frame
char uiMsg[48] = "";
uint32_t uiMsgMs = 0;
bool haveLast = false;
float lastRssi = 0;
bool sdOk = false;
bool radioOk = false;
bool kbOk = false;
bool textEditing = false;
uint32_t sdHz = 0; // SD card clock chosen at boot (sdStart)
String textInput;
// Starts a text entry on the bottom line; editKind says what it is for (EDIT_LABEL).
bool wifiPassOpen = false; // password of the network picked in the scan, in a box over the list
void startEdit(uint8_t kind)
{
    textEditing = true;
    editKind = kind;
    textInput = "";
}
// Passwords, passcodes and tokens being typed: shown on the screen (the user's choice, 25/11/2026), never
// written to the log.
static bool editSecret() { return textEditing && (editKind == 3 || editKind == 7 || editKind == 8 || editKind == 10); }
uint32_t lastUi = 0;
static uint32_t lastInvertToggle = 0;
float rssiIdle = 0;
CaptureResult capRes;

// No Wi-Fi name yet: says so and returns true (the setting is not changed).
bool needSsid()
{
    if (cfg.ssid[0]) return false;
    setMsg("set the Wi-Fi name first (Network)");
    return true;
}

// What radiosondy.info and aprs.fi still miss, or nullptr when ready.
const char *aprsMissing()
{
    if (!cfg.ssid[0]) return "set the Wi-Fi name first (Network)";
    if (!aprs_call_ok(cfg.call)) return "callsign for APRS: capitals, e.g. IT9ABC-9";
    if (cfg.aprsPass != aprs_passcode(cfg.call)) return "APRS passcode missing or wrong";
    return nullptr;
}

// radiosondy.info: Wi-Fi, an APRS callsign and its passcode.
bool aprsReady()
{
    return cfg.ssid[0] && aprs_call_ok(cfg.call) && cfg.aprsPass == aprs_passcode(cfg.call);
}

// ---- aprs.fi: the station position with a comment for the situation, texts in /aprsfi.txt on the SD card ----
static char *aprsFiFile = nullptr; // file contents (PSRAM), nullptr: the built-in texts
static char aprsFiText[APRS_COMMENT_MAX] = "Looking for radiosondes";

// A Wi-Fi network or password typed on the T-Deck is tried at once; joined, it may be saved (0 = no trial).
uint32_t wifiTrialMs = 0;
char wifiPickSsid[33] = ""; // network picked or typed on the T-Deck, applied with its password
static bool wifiTrialDown = false; // the previous link has gone (or there was none)

void pushUploaderCfg()
{
    UploaderCfg u = {};
    u.enabled = SH_TELEMETRY_APPROVED && cfg.shUpload;
    // Wi-Fi on without any upload (also while the world map downloads)
    u.wifiDebug = cfg.dbgServer || cfg.webUi || cfg.apps == 2 || cfg.net || mapdl_busy() || wifiTrialMs;
    u.shPos = posTo(POS_SH);
    u.rsPos = posTo(POS_RS);
    u.fiPos = posTo(POS_FI);
    u.mobile = cfg.shMobile;
    u.aprs = cfg.aprsUp;
    u.aprsFi = cfg.aprsFi;
    // Bluetooth next to Wi-Fi needs the Wi-Fi modem sleep: without it the Wi-Fi library stops the chip ("Should
    // enable WiFi modem sleep when both WiFi and Bluetooth are enabled", reboot loop seen 30/11/2026).
    u.wifiSleep = cfg.wifiPs || cfg.apps >= 1 || ble_running();
#if PRED_SERVER
    u.predSrv = cfg.psOn;
    predsrv_configure(cfg.psOn, cfg.psUrl, cfg.psTok, cfg.call, FW_VERSION);
#endif
    snprintf(u.aprsFiText, sizeof(u.aprsFiText), "%s", cfg.aprsFiCmt ? aprsFiText : "");
    u.aprsPass = cfg.aprsPass;
    u.mobileSym = APRS_MOBILE_SYM[cfg.mobIcon];
    u.mobileMs = STA_MOB_S[cfg.staMob] * 1000UL;
    u.fixedMs = STA_FIX_MIN[cfg.staFix] * 60000UL;
    u.minMoveM = MIN_MOVE_M[cfg.minMove];
    snprintf(u.ssid, sizeof(u.ssid), "%s", cfg.ssid);
    u.fastJoin = wifiTrialMs != 0;
    snprintf(u.pass, sizeof(u.pass), "%s", cfg.pass);
    snprintf(u.callsign, sizeof(u.callsign), "%s", cfg.call);
    snprintf(u.swVersion, sizeof(u.swVersion), "%s", FW_VERSION);
    uploader_configure(u);
}

// SondeHub JSON of a frame, one line, appended to /sondehub/<serial>.json: whole flights for SondeHub's review.
// Called from the main loop only (handleCapture): a second task on the SD card crashed the T-Deck on 21/11.
uint32_t shLogLines = 0;
static void shLogWrite(const ShFrame &f)
{
    if (!sdOk) return;
    static bool dirOk = false;
    if (!dirOk) dirOk = SD.exists(shLogDir) || SD.mkdir(shLogDir);
    static char line[900];
    size_t n = sh_frame_json(line, sizeof(line), f, cfg.call, FW_VERSION, false);
    if (!n) return;
    char path[72];
    snprintf(path, sizeof(path), "%s/%s.json", shLogDir, f.serial);
    File fl = SD.open(path, FILE_APPEND);
    if (!fl) return;
    fl.write((const uint8_t *)line, n);
    fl.write('\n');
    fl.close();
    shLogLines++;
}

// Last received position survives a reboot (dead battery, crash) so the landing site is not lost.
void saveLastPos()
{
    prefs.begin("rs41last", false);
    prefs.putDouble("lat", track.lat);
    prefs.putDouble("lon", track.lon);
    prefs.putDouble("alt", track.alt);
    prefs.putString("id", track.id);
    prefs.putUInt("t", track.unixT); // how old it is after a restart (followId)
    prefs.putBool("man", track.manual); // a typed or picked target is restored as a target
    prefs.end();
}

static void loadLastPos()
{
    prefs.begin("rs41last", true);
    // A bench simulator (blocked serial) is never brought back: it is not a sonde to look for.
    if (prefs.isKey("lat") && (prefs.getBool("man", false) || !sh_serial_blocked(prefs.getString("id", "").c_str()))) {
        track.lat = prefs.getDouble("lat", 0);
        track.lon = prefs.getDouble("lon", 0);
        track.alt = prefs.getDouble("alt", 0);
        String id = prefs.getString("id", "");
        snprintf(track.id, sizeof(track.id), "%s", id.c_str());
        track.have = true;
        track.unixT = prefs.getUInt("t", 0);
        track.manual = prefs.getBool("man", false);
        track.restored = !track.manual;
        track.ms = millis();
    }
    prefs.end();
}

// ---- Sonde type: fixed in the settings, from a preset of this frequency, or taking turns (AUTO) ----
Preset *plist; // PRESET_MAX presets in PSRAM (psramArrays)
int nPlist = 0;
static int curPreset = -1; // preset chosen from the list (kept across restarts); -1: none, automatic
uint8_t rxType = ST_RS41; // what the radio listens for now

static uint32_t freqKhz() { return (uint32_t)lround(cfg.freq * 1000.0); }

// The chosen preset while the radio is on its frequency, -1 otherwise.
int activePreset()
{
    return curPreset >= 0 && curPreset < nPlist && plist[curPreset].khz == freqKhz() ? curPreset : -1;
}

static uint8_t presetTypeHere()
{
    int i = activePreset();
    return i >= 0 ? plist[i].type : (uint8_t)ST_AUTO;
}

// AUTO with no preset type in use: the decoders take turns until a frame is decoded.
bool typeRotates() { return cfg.stype == ST_AUTO && presetTypeHere() == ST_AUTO; }

static uint8_t wantedType()
{
    if (cfg.stype != ST_AUTO) return cfg.stype;
    uint8_t p = presetTypeHere();
    return p != ST_AUTO ? p : rxType;
}

static void decodersReset();

// Frequency correction and narrow filter for the RS41 (afc.h): bench settings, off and not saved.
Afc afc;
uint8_t afcBwSearch = 6, afcBwLock = 4; // indexes of Sx1262::BW_KHZ: 19.5 and 11.7 kHz

static bool afcActive() { return afc.cfg.mode != AFC_OFF && rxType == ST_RS41 && !scanning; }
static uint8_t rxBwIdx() { return afcActive() ? (afc.narrow ? afcBwLock : afcBwSearch) : cfg.bwIdx; }
static double rxFreq() { return cfg.freq + (afcActive() ? afc_tune_khz(&afc) / 1000.0 : 0.0); }
// Between frames, after the correction or the filter changed.
static void afcRetune() { cap.retune(rxFreq(), Sx1262::BW_CODE[rxBwIdx()]); }

// keepPol: the polarity was just switched on purpose (automatic switch, scan); otherwise, with automatic
// polarity, the type starts with the one that last decoded it.
void applyRadio(bool keepPol)
{
    if (!radioOk) return;
    static uint32_t tunedKhz = 0;
    if (freqKhz() != tunedKhz) { // another frequency, maybe another sonde: no serial or fix carried over
        tunedKhz = freqKhz();
        decodersReset();
        afc_reset(&afc);
    }
    rxType = wantedType();
    if (!keepPol) {
        tuneMs = millis();
        firstOkMs = 0;
        afc_reset(&afc);
    }
    if (!keepPol && cfg.autoInvert) {
        cfg.invert = polInv[rxType];
        polFlips = 0;
    }
    cap.setFullFrames(cfg.fullFrames);
    cap.configure(rxType, rxFreq(), Sx1262::BW_CODE[rxBwIdx()], cfg.invert);
    lastInvertToggle = millis(); // after any change the automatic switch waits a full dwell
}

void resetStats()
{
    stats = Stats();
    haveLast = false;
    if (!track.manual && !track.restored) track.have = false; // typed or saved targets survive retuning
    pred.ok = false;
}

// A radio setting changed: apply it, keep it, and count the frames from zero.
// Saved 2 s after the last change: every q/w step or trackball click used to write the flash.
static uint32_t saveDueMs = 0;
static void saveSoon() { saveDueMs = millis() | 1; }
static void savePoll()
{
    if (saveDueMs && millis() - saveDueMs > 2000) {
        saveDueMs = 0;
        saveSettings();
    }
}

void radioChanged()
{
    applyRadio();
    saveSoon();
    resetStats();
}

char *logRing = nullptr;
int logRingNext = 0, logRingCount = 0;

void logRemember(const char *line)
{
    if (!logRing) logRing = (char *)ps_calloc(LOG_RING_LINES, LOG_RING_LEN);
    if (!logRing) return;
    snprintf(logRing + logRingNext * LOG_RING_LEN, LOG_RING_LEN, "%s", line);
    logRingNext = (logRingNext + 1) % LOG_RING_LINES;
    if (logRingCount < LOG_RING_LINES) logRingCount++;
}

void logLine(const char *path, const char *line)
{
    Serial.println(line);
    logRemember(line);
    if (!sdOk) return;
    File f = SD.open(path, FILE_APPEND);
    if (!f) return;
    f.println(line);
    f.close();
}

// ---- Screen timeout: after a while without input the display switches off, or is dimmed, to save the
// battery. Radio, GPS, logs, apps and sounds keep working; switched off, the redraws stop too.
static const uint16_t SCREEN_OFF_S[4] = {0, 60, 300, 600};
static uint32_t lastActivityMs = 0;
bool dimmed = false; // screen off or dimmed: the first key or touch only wakes it

// ---- Screen lock (v0.84, trackball from v0.86): the trackball held 1.5 s locks and unlocks keyboard, trackball
// and touch (radio, alarms, uploads
// keep working). Never saved: unlocked at every start. Optional automatic lock after a time without input.
static const uint16_t AUTOLOCK_S[4] = {0, 60, 120, 300};
const uint8_t TB_EDGES[3] = {2, 4, 6}; // trackball speed: fast, medium, slow
bool screenLocked = false;
static uint32_t lastInputMs = 0; // last key, trackball or touch (messages and alarms do not count)

// Something happened that the user should see: screen on again. True when it was off.
static bool wakeScreen()
{
    lastActivityMs = millis();
    if (!dimmed) return false;
    dimmed = false;
    blSet(BL_LEVEL[cfg.bright]);
    drawUi(); // the canvas was not sent while off: show the current state at once
    return true;
}

static void dimPoll()
{
    if (!cfg.dim || dimmed || millis() - lastActivityMs < SCREEN_OFF_S[cfg.dim] * 1000UL) return;
    dimmed = true;
    uint8_t l = BL_LEVEL[cfg.bright] >> cfg.dimLvl; // each dimming step halves the chosen brightness
    blSet(!cfg.dimLvl ? 0 : l ? l : 1);
}

void setMsg(const char *m)
{
    snprintf(uiMsg, sizeof(uiMsg), "%s", m);
    uiMsgMs = millis();
    wakeScreen(); // messages (alarms included) wake the screen, already showing this message
}

void setMsgf(const char *fmt, ...)
{
    char m[sizeof(uiMsg)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
    setMsg(m);
}

bool msgActive()
{
    return uiMsg[0] && millis() - uiMsgMs < UI_MSG_MS;
}

static void trackAppend(const char *id, const TrackRow &row)
{
    if (!sdOk || !track_id_ok(id)) return;
    char path[72];
    snprintf(path, sizeof(path), "%s/%s.csv", trackDir, id);
    static char known[16] = ""; // its file exists, with the header
    bool isNew = strcmp(known, id) && !SD.exists(path);
    if (isNew && !SD.exists(trackDir)) SD.mkdir(trackDir);
    File f = SD.open(path, FILE_APPEND);
    if (!f) return;
    if (isNew) f.println(TRACK_CSV_HEADER);
    snprintf(known, sizeof(known), "%s", id);
    char line[256];
    track_csv_row(line, sizeof(line), row);
    f.println(line);
    f.close();
}

static void putFile(void *ctx, const char *s)
{
    ((File *)ctx)->print(s);
}

// Rebuilds /sonde/<ID>.kml from the CSV of the sonde currently received. Blocks while it runs.
// Serial of the sonde being hunted (heard by radio or followed on SondeHub), "" for none or a typed target.
// The last capture is not used: a failed one has no serial, and the name would flicker on a weak signal.
const char *huntId() { return track.have && !track.manual ? track.id : ""; }

void exportKml()
{
    if (!sdOk) return setMsg("KML: no SD card");
    const char *id = huntId();
    if (!track_id_ok(id)) return setMsg("KML: no sonde received yet");
    char csv[72], kml[72];
    snprintf(csv, sizeof(csv), "%s/%s.csv", trackDir, id);
    snprintf(kml, sizeof(kml), "%s/%s.kml", trackDir, id);
    File in = SD.open(csv, FILE_READ);
    if (!in) return setMsg("KML: no track file");
    SD.remove(kml);
    File out = SD.open(kml, FILE_WRITE);
    if (!out) {
        in.close();
        return setMsg("KML: cannot write file");
    }
    track_kml_begin(putFile, &out, id);
    // Read in blocks and keep the watchdog fed: a 1 MB track read byte by byte took over 15 s and the
    // loop watchdog restarted the T-Deck (25/11/2026, KML from the web page).
    static char line[256];
    static uint8_t blk[1024];
    TrackPoint pt, lastPt;
    unsigned n = 0;
    int len = 0, got;
    while ((got = in.read(blk, sizeof(blk))) > 0) {
        esp_task_wdt_reset();
        for (int i = 0; i < got; i++) {
            char c = (char)blk[i];
            if (c != '\n') {
                if (len < (int)sizeof(line) - 1) line[len++] = c;
                continue;
            }
            line[len] = 0;
            len = 0;
            if (track_csv_parse(line, &pt)) {
                track_kml_point(putFile, &out, pt);
                lastPt = pt;
                n++;
            }
        }
    }
    track_kml_end(putFile, &out, id, n ? &lastPt : nullptr, n);
    out.close();
    in.close();
    setMsgf("KML: %u points saved", n);
}

// ---- Decoding of a capture ----

// The received bytes follow the sync word; what is missing (255-byte packets) is rebuilt by erasure decoding.
static uint8_t capFrame[RS41_EXT_LEN]; // last RS41 frame, corrected when decoding worked

static bool decodeCapture(const CaptureResult &c, Rs41Result *res)
{
    memset(capFrame, 0, sizeof(capFrame));
    rs41_raw_to_frame(c.p1, c.n1, c.invert, capFrame);
    return rs41_decode(capFrame, RS41_HDR_LEN + c.n1, res, true);
}

// The other types fill the RS41 record, so tracking, logs and apps work the same way for every sonde.
static void recordStart(Rs41Result *res, uint8_t type, bool ok, int corrected, int failed)
{
    memset(res, 0, sizeof(*res));
    res->sondeType = type;
    res->calIdx = 0xFF;
    res->eccOk = res->frameCrcOk = ok;
    res->ecc1 = ok ? corrected : -1;
    res->ecc2 = ok ? failed : -1;
}

static void recordFix(Rs41Result *res, const char *model, const char *id, bool valid, double lat, double lon,
                      double alt, float vH, float dir, float vV, uint32_t unixTime)
{
    snprintf(res->model, sizeof(res->model), "%s", model);
    snprintf(res->id, sizeof(res->id), "%s", id);
    res->gpsValid = res->gpsCrcOk = valid;
    res->lat = lat;
    res->lon = lon;
    res->alt = alt;
    res->vH = vH;
    res->vDir = dir;
    res->vV = vV;
    res->unixTime = unixTime;
    res->timeCrcOk = unixTime != 0;
}

// DFM frames are spread over several packets: the state collects them.
static DfmState dfmState;

static bool decodeDfm(const CaptureResult &c, Rs41Result *res)
{
    DfmFrame f;
    bool ok = dfm_decode_stream(&dfmState, c.p1, c.n1, c.invert, &f) > 0;
    recordStart(res, ST_DFM, ok, f.corrected, f.failed);
    res->frameLen = 280;
    recordFix(res, f.model, f.id[0] ? f.id : "DFM", f.newPos, f.lat, f.lon, f.alt, f.vH, f.dir, f.vV, f.unixTime);
    res->frameNb = f.frameNb;
    res->battV = f.battV;
    res->numSV = f.sats;
    return ok;
}

static M10State m10State; // last good M10/M20 frame: confirms frames with many doubtful bits

static bool decodeM10(const CaptureResult &c, Rs41Result *res)
{
    M10Frame f;
    bool ok = m10_decode(c.p1, c.n1, c.invert, &f, &m10State);
    recordStart(res, ST_M10, ok, f.fixed, 0);
    if (!ok) return false;
    res->frameLen = f.len;
    recordFix(res, f.model, f.id, f.gpsValid, f.lat, f.lon, f.alt, f.vH, f.dir, f.vV, f.unixTime);
    res->frameNb = f.counter;
    res->battV = f.battV;
    res->numSV = f.sats;
    return true;
}

// iMet-54: no speeds in the frame (they come from the previous position), time of day only.
static Imet54State imetState;

// Decoders that keep data across frames (serial, last fix) start empty on a new frequency.
static void decodersReset()
{
    dfm_reset(&dfmState);
    imet54_reset(&imetState);
    m10State = M10State();
}

static int32_t imetSecOfDay = -1; // GPS time of day of the last iMet-54 frame (frameNb keeps only 16 bits)

static bool decodeImet54(const CaptureResult &c, Rs41Result *res)
{
    Imet54Frame f;
    bool ok = imet54_decode(&imetState, c.p1, c.n1, c.invert, &f);
    imetSecOfDay = ok ? f.secOfDay : -1;
    recordStart(res, ST_IMET54, ok, f.corrected, 0);
    if (!ok) return false;
    res->frameLen = f.bytes;
    recordFix(res, f.model, f.id, f.gpsValid, f.lat, f.lon, f.alt, f.vH, f.dir, f.vV, 0); // time of day only
    res->frameNb = (uint16_t)f.secOfDay;
    return true;
}

// ---- Onboard GPS ----

static void updateOwnHeading();

static void gpsUbxFrame(const uint8_t *f, size_t n);
static UbxReader ubxIn; // UBX frames mixed with the NMEA output (navigation database dump)
static CasicReader casicIn;

// After the GPS is heard: which model (ID), then the u-blox speed saved in BBR and in Flash.
enum : uint8_t { GPS_ST_SEARCH, GPS_ST_ID, GPS_ST_BBR, GPS_ST_FLASH, GPS_ST_READY };
#define GPS_ASK_MS 1000
#define GPS_ASK_TRIES 3
static uint8_t gpsStep = GPS_ST_SEARCH, gpsTries = 0;
static uint32_t gpsAskMs = 0;
static int32_t gpsBbrBaud = -1, gpsFlashBaud = -1; // 0 none saved, -1 no answer
static bool gpsForceTried = false;

static void gpsSetBaud(uint32_t b)
{
    Serial1.flush();
    gpsBaud = b;
    Serial1.updateBaudRate(b);
}

static void gpsLog(const char *fmt, ...)
{
    char b[112] = "# gps ";
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b + 6, sizeof(b) - 6, fmt, ap);
    va_end(ap);
    logLine(logPath, b);
}

static bool gpsUblox() { return gpsModel == GPS_MODEL_UBLOX && gpsStep == GPS_ST_READY && gpsSearch.found(); }

static void gpsSendProbes()
{
    uint8_t m[UBX_MON_VER_POLL_LEN + CASIC_POLL_LEN];
    size_t n = ubx_mon_ver_poll(m);
    n += casic_poll(m + n, 0x06, 0x00);
    Serial1.write(m, n);
}

static void gpsSaveFirstBaud(uint32_t b)
{
    prefs.begin("rs41gps", false);
    if (prefs.getUInt("bd", 0) != b) prefs.putUInt("bd", b);
    prefs.end();
}

// Back to the factory speed of the model, in the GPS RAM only: lost at power-off, other firmware unaffected.
static void gpsForceFactory(uint32_t now)
{
    uint32_t fb = gps_factory_baud(gpsModel);
    if (!fb || gpsBaud == fb || gpsForceTried) return;
    gpsForceTried = true;
    if (gpsModel == GPS_MODEL_UBLOX) {
        uint8_t m[UBX_VALSET_UART_LEN];
        Serial1.write(m, ubx_valset_uart_ram(m, fb));
    } else {
        char c[24];
        Serial1.write((const uint8_t *)c, nmea_cmd(c, sizeof(c), "PCAS01,1"));
    }
    gpsLog("set to %lu baud until power-off", (unsigned long)fb);
    gpsSetBaud(fb);
    gpsSearch.use(fb, now);
}

static void gpsReady(uint32_t now)
{
    gpsStep = GPS_ST_READY;
    gpsSavedBaud = gpsBbrBaud > 0                         ? gpsBbrBaud
                   : gpsFlashBaud > 0                     ? gpsFlashBaud
                   : gpsBbrBaud == 0 && gpsFlashBaud == 0 ? 0
                                                          : -1;
    if (gpsModel == GPS_MODEL_UBLOX)
        gpsLog("u-blox at %lu baud, saved: BBR %ld Flash %ld", (unsigned long)gpsFoundBaud, (long)gpsBbrBaud,
               (long)gpsFlashBaud);
    gpsSaveFirstBaud(gpsSavedBaud > 0 ? (uint32_t)gpsSavedBaud : gpsFoundBaud);
    gpsForceFactory(now);
}

static void gpsNextStep(uint8_t step)
{
    gpsStep = step;
    gpsTries = 0;
    gpsAskMs = 0;
}

static void gpsUbxAnswer(const uint8_t *f, size_t n, uint32_t now)
{
    if (gpsStep == GPS_ST_ID) {
        gpsModel = GPS_MODEL_UBLOX;
        if (f[2] == 0x0A && f[3] == 0x04 && n >= 8 + 40) gpsLog("u-blox sw %.30s hw %.10s", f + 6, f + 36);
        return gpsNextStep(GPS_ST_BBR);
    }
    if (gpsStep != GPS_ST_BBR && gpsStep != GPS_ST_FLASH) return;
    bool nak = f[2] == 0x05 && f[3] == 0x00 && n >= 10 && f[6] == 0x06 && f[7] == 0x8B;
    bool ans = f[2] == 0x06 && f[3] == 0x8B;
    if (!nak && !ans) return;
    uint8_t layer;
    uint32_t b = 0;
    if (ans && !ubx_valget_baud_parse(f, n, &layer, &b)) b = 0;
    if (gpsStep == GPS_ST_BBR) {
        gpsBbrBaud = (int32_t)b;
        return gpsNextStep(GPS_ST_FLASH);
    }
    gpsFlashBaud = (int32_t)b;
    gpsReady(now);
}

static void gpsCasicAnswer(const uint8_t *f, size_t n, uint32_t now)
{
    uint32_t b;
    if (casic_prt_baud(f, n, &b)) gpsLog("L76K port at %lu baud", (unsigned long)b);
    if (gpsStep != GPS_ST_ID) return;
    gpsModel = GPS_MODEL_L76K;
    gpsLog("L76K at %lu baud", (unsigned long)gpsFoundBaud);
    gpsReady(now);
}

// A question with no answer: ask again, then go on without it.
static void gpsAskPoll(uint32_t now)
{
    if (gpsStep == GPS_ST_SEARCH || gpsStep == GPS_ST_READY || !gpsSearch.found()) return;
    if (gpsAskMs && now - gpsAskMs < GPS_ASK_MS) return;
    if (gpsTries < GPS_ASK_TRIES) {
        gpsTries++;
        gpsAskMs = now ? now : 1;
        if (gpsStep == GPS_ST_ID) return gpsSendProbes();
        uint8_t m[UBX_VALGET_BAUD_LEN];
        Serial1.write(m, ubx_valget_baud(m, gpsStep == GPS_ST_BBR ? 1 : 2));
        return;
    }
    if (gpsStep == GPS_ST_BBR) return gpsNextStep(GPS_ST_FLASH);
    if (gpsStep == GPS_ST_ID) {
        gpsModel = gpsBaud == 38400 ? GPS_MODEL_UBLOX : gpsBaud == 9600 ? GPS_MODEL_L76K : GPS_MODEL_UNKNOWN;
        gpsLog("no answer at %lu baud, model guessed: %s", (unsigned long)gpsBaud, gps_model_name(gpsModel));
    }
    gpsReady(now);
}

static void gpsHeard(uint32_t now)
{
    if (!gpsSearch.heard(now)) return;
    if (gpsModel == GPS_MODEL_UNKNOWN && gpsStep == GPS_ST_SEARCH) {
        gpsFoundBaud = gpsBaud;
        gpsLog("heard at %lu baud", (unsigned long)gpsBaud);
        return gpsNextStep(GPS_ST_ID);
    }
    if (gpsStep == GPS_ST_READY) gpsForceFactory(now);
}

static void gpsSendReset()
{
    uint8_t m[UBX_CFG_FACTORY_LEN];
    Serial1.write(m, ubx_cfg_factory(m));
    char c[24];
    Serial1.write((const uint8_t *)c, nmea_cmd(c, sizeof(c), "PCAS10,3"));
}

// Factory settings: saved speed and configuration erased. Not heard: sent blind at every speed.
static void gpsFactoryReset(const char *why)
{
    if (gpsSearch.found()) gpsSendReset();
    else
        for (int i = 0; i < GPS_BAUD_N; i++) {
            gpsSetBaud(GPS_BAUDS[i]);
            gpsSendReset();
        }
    gpsLog("factory reset (%s)", why);
    uint32_t first = gpsModel == GPS_MODEL_L76K ? 9600 : 38400;
    gpsSaveFirstBaud(first);
    gpsModel = GPS_MODEL_UNKNOWN;
    gpsFoundBaud = 0;
    gpsSavedBaud = gpsBbrBaud = gpsFlashBaud = -1;
    gpsForceTried = false;
    gpsNextStep(GPS_ST_SEARCH);
    gpsSearch.begin(first, millis());
    gpsSetBaud(gpsSearch.baud());
    gpsSeen = false;
}

static void pollGps()
{
    uint32_t now = millis();
    bool gotSentence = false;
    while (Serial1.available()) {
        uint8_t c = (uint8_t)Serial1.read();
        if (ubxIn.feed(c)) {
            gpsHeard(now);
            gpsUbxAnswer(ubxIn.frame(), ubxIn.len(), now);
            gpsUbxFrame(ubxIn.frame(), ubxIn.len());
        }
        if (casicIn.feed(c)) {
            gpsHeard(now);
            gpsCasicAnswer(casicIn.frame(), casicIn.len(), now);
        }
        if (nmea.feed((char)c)) {
            gpsHeard(now);
            if (nmea.fix.valid) gpsFixMs = now;
            if (nmea.fix.utc && nmea.fix.utc != gpsUtc) {
                gpsUtc = nmea.fix.utc;
                gpsUtcMs = now;
            }
            gotSentence = true;
        }
    }
    if (gotSentence) updateOwnHeading();
    gpsAskPoll(now);
    if (gpsSearch.tick(now)) {
        if (gpsStep != GPS_ST_READY) {
            gpsModel = GPS_MODEL_UNKNOWN;
            gpsNextStep(GPS_ST_SEARCH);
        }
        gpsSetBaud(gpsSearch.baud());
        gpsSendProbes();
    }
    if (!gpsSearch.found() && gpsSearch.rounds() >= 2 && !gpsAutoReset) {
        gpsAutoReset = true;
        gpsLog("not heard at any speed");
        gpsFactoryReset("automatic");
    }
    gpsSeen = gpsSearch.found();
}

static uint32_t fixGoodSince = 0; // start of the current good GPS fix, 0 = none

bool myFixOk()
{
    return gpsSeen && nmea.fix.valid && millis() - gpsFixMs < GPS_FIX_MAX_AGE_MS;
}

static bool fixStable() { return fixGoodSince && millis() - fixGoodSince >= FIX_WAIT_S[cfg.fixWait] * 1000UL; }

// ---- Internet time and help for the first GPS fix ----
// A cold GPS needs minutes to find itself. Telling the u-blox the time and a rough position cuts the
// search. Time comes from the internet (NTP through the phone hotspot) or, with no internet at all, from
// the sonde itself (its GPS time). The position is the sonde's (tens of km away at most) or the last
// own fix saved in flash. Sent once per start, only to u-blox receivers (38400 baud).
#define MYPOS_SAVE_MS 600000UL
#define AID_POS_SONDE_ACC_M 100000UL
#define AID_POS_SAVED_ACC_M 300000UL
static bool ntpStarted = false;
bool myPosSaved = false;
double myLat = 0, myLon = 0;
static float myAltEll = 0;
static uint32_t myPosSaveMs = 0;
uint32_t firstFixMs = 0;
bool aidSent = false;
static uint32_t aidMs = 0;
char aidText[48] = "";

bool netTimeOk()
{
    return time(nullptr) > 1700000000;
}

static void netPoll()
{
    if (cfg.net && !ntpStarted && WiFi.status() == WL_CONNECTED) {
        configTime(0, 0, "pool.ntp.org", "time.google.com");
        ntpStarted = true;
    }
}

static void loadMyPos()
{
    prefs.begin("rs41me", true);
    if (prefs.isKey("lat")) {
        myLat = prefs.getDouble("lat", 0);
        myLon = prefs.getDouble("lon", 0);
        myAltEll = prefs.getFloat("alt", 0);
        myPosSaved = true;
    }
    prefs.end();
}

static void saveMyPos()
{
    const GpsFix &g = nmea.fix;
    myLat = g.lat;
    myLon = g.lon;
    myAltEll = g.altM + g.geoidSepM;
    myPosSaved = true;
    prefs.begin("rs41me", false);
    prefs.putDouble("lat", myLat);
    prefs.putDouble("lon", myLon);
    prefs.putFloat("alt", myAltEll);
    prefs.end();
}

// ---- GPS navigation database kept on the SD card (UBX-MGA-DBD) ----
// With a fix, every 20 minutes the receiver is asked to dump its database (ephemeris, almanac...) and
// the answer is saved to /gpsdb.ubx. At power-on the file is sent back before anything else: with
// recent data the receiver needs seconds instead of minutes, without internet.
#define GPSDB_MAX (32 * 1024)
#define GPSDB_EVERY_MS (20UL * 60 * 1000)
#define GPSDB_FIRST_MS (2UL * 60 * 1000) // first dump this long after the first fix
static uint8_t *gpsdbBuf = nullptr;
static size_t gpsdbLen = 0;
static int gpsdbEntries = 0;
static bool gpsdbCollecting = false;
static uint32_t gpsdbAskMs = 0, gpsdbLastMs = 0, gpsdbSavedMs = 0;
static size_t gpsdbSavedBytes = 0, gpsdbRestoredBytes = 0;
static bool gpsdbRestoreDone = false;

static void gpsUbxFrame(const uint8_t *f, size_t n)
{
    if (!gpsdbCollecting || f[2] != 0x13 || f[3] != 0x80 || n <= 8) return; // MGA-DBD entries only
    if (!gpsdbBuf) gpsdbBuf = (uint8_t *)ps_malloc(GPSDB_MAX);
    if (!gpsdbBuf || gpsdbLen + n > GPSDB_MAX) return;
    memcpy(gpsdbBuf + gpsdbLen, f, n);
    gpsdbLen += n;
    gpsdbEntries++;
    gpsdbLastMs = millis();
}

static void gpsdbPoll()
{
    uint32_t now = millis();
    if (!sdOk || !gpsUblox()) return;
    // Restore once, as soon as the receiver talks: the file is read into PSRAM, then sent a little at
    // each loop (38400 baud is about 4 KB/s: sending it in one go held the loop for ~2 s).
    static size_t restoreLen = 0, restorePos = 0;
    if (!gpsdbRestoreDone && gpsSeen) {
        gpsdbRestoreDone = true;
        File f = SD.open(gpsdbPath, FILE_READ);
        if (f) {
            if (!gpsdbBuf) gpsdbBuf = (uint8_t *)ps_malloc(GPSDB_MAX);
            if (gpsdbBuf) restoreLen = f.read(gpsdbBuf, GPSDB_MAX);
            f.close();
        }
    }
    if (restorePos < restoreLen) {
        int room = Serial1.availableForWrite();
        size_t n = restoreLen - restorePos;
        if (room > 0 && (size_t)room < n) n = room;
        if (room > 0) {
            Serial1.write(gpsdbBuf + restorePos, n);
            restorePos += n;
            gpsdbRestoredBytes = restorePos;
        }
        if (restorePos >= restoreLen) {
            char b[64];
            snprintf(b, sizeof(b), "# gps database restored: %u bytes", (unsigned)gpsdbRestoredBytes);
            logLine(logPath, b);
        }
        return; // no database dump while restoring
    }
    // A dump in progress ends when no entry came for 1.5 s.
    if (gpsdbCollecting) {
        uint32_t last = gpsdbLastMs > gpsdbAskMs ? gpsdbLastMs : gpsdbAskMs;
        if (now - last < 1500) return;
        gpsdbCollecting = false;
        if (gpsdbEntries > 0) {
            File f = SD.open(gpsdbPath, FILE_WRITE);
            if (f) {
                f.write(gpsdbBuf, gpsdbLen);
                f.close();
                gpsdbSavedMs = now;
                gpsdbSavedBytes = gpsdbLen;
                char b[64];
                snprintf(b, sizeof(b), "# gps database saved: %d entries, %u bytes", gpsdbEntries, (unsigned)gpsdbLen);
                logLine(logPath, b);
            }
        }
        return;
    }
    if (!myFixOk() || !firstFixMs) return;
    bool due = gpsdbSavedMs ? now - gpsdbSavedMs > GPSDB_EVERY_MS : now - firstFixMs > GPSDB_FIRST_MS;
    if (!due || (gpsdbAskMs && now - gpsdbAskMs < 60000)) return;
    uint8_t m[UBX_MGA_DBD_POLL_LEN];
    ubx_mga_dbd_poll(m);
    gpsdbLen = 0;
    gpsdbEntries = 0;
    gpsdbCollecting = true;
    gpsdbAskMs = now;
    Serial1.write(m, sizeof(m));
}

static void gpsAidPoll()
{
    gpsdbPoll();
    uint32_t now = millis();
    if (myFixOk()) {
        if (!firstFixMs) {
            firstFixMs = now;
            char b[96];
            snprintf(b, sizeof(b), "# gps first fix after %lu s, aid: %s", (unsigned long)(now / 1000),
                     aidSent ? aidText : "none");
            logLine(logPath, b);
            saveMyPos();
            myPosSaveMs = now;
        } else if (now - myPosSaveMs > MYPOS_SAVE_MS) {
            saveMyPos();
            myPosSaveMs = now;
        }
    }
    if (aidSent || firstFixMs || !gpsUblox() || now < 3000) return;
    uint32_t t = 0;
    uint16_t tacc = 0;
    const char *tsrc = "";
    if (netTimeOk()) {
        t = (uint32_t)time(nullptr);
        tacc = 1;
        tsrc = "internet";
    } else if (haveLast && last.timeCrcOk && now - lastOkMs < 3000) {
        t = last.unixTime + (now - lastOkMs) / 1000;
        tacc = 2;
        tsrc = "sonde";
    }
    if (!t) return;
    uint8_t m[40];
    size_t n = ubx_mga_ini_time_utc(m, t, tacc);
    Serial1.write(m, n);
    const char *psrc = "none";
    if (track.have && !track.manual && !track.restored && now - track.ms < 60000) {
        n = ubx_mga_ini_pos_llh(m, track.lat, track.lon, 0, AID_POS_SONDE_ACC_M);
        Serial1.write(m, n);
        psrc = "sonde";
    } else if (myPosSaved) {
        n = ubx_mga_ini_pos_llh(m, myLat, myLon, myAltEll, AID_POS_SAVED_ACC_M);
        Serial1.write(m, n);
        psrc = "last fix";
    } else if (track.have) {
        // No own fix ever saved: the last sonde position (saved or typed) is usually not far away.
        n = ubx_mga_ini_pos_llh(m, track.lat, track.lon, 0, AID_POS_SAVED_ACC_M);
        Serial1.write(m, n);
        psrc = "last sonde";
    }
    aidSent = true;
    aidMs = now;
    snprintf(aidText, sizeof(aidText), "time %s, pos %s", tsrc, psrc);
    char b[80];
    snprintf(b, sizeof(b), "# gps aid at %lu s: %s", (unsigned long)(now / 1000), aidText);
    logLine(logPath, b);
}

// ---- Clock: UTC from the internet or the GPS, shown in local time ----

static uint32_t nowUnix()
{
    if (netTimeOk()) return (uint32_t)time(nullptr);
    if (gpsUtc) return gpsUtc + (millis() - gpsUtcMs) / 1000;
    return 0;
}

int localOffsetS(uint32_t t)
{
    return tz_offset_s(t, cfg.tzMin, cfg.dst);
}

// "21:36" in local time, "--:--" when the time is unknown. withSec adds the seconds.
void localClock(char *b, size_t n, bool withSec)
{
    uint32_t t = nowUnix();
    if (!t) {
        snprintf(b, n, withSec ? "--:--:--" : "--:--");
        return;
    }
    uint32_t s = (t + localOffsetS(t)) % 86400;
    if (withSec) snprintf(b, n, "%02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(b, n, "%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
}

// DST row: "off", "on", "auto: summer" (the season shown once the time is known).
const char *dstName()
{
    if (cfg.dst == TZ_DST_OFF) return "off";
    if (cfg.dst == TZ_DST_ON) return "on";
    uint32_t t = nowUnix();
    return !t ? "auto (EU)" : tz_eu_summer(t) ? "auto: summer" : "auto: winter";
}

// ---- Own direction of travel ----
// The T-Deck has no compass: the only direction it knows is the way we are moving. Above 4 km/h the
// GPS course is good; walking slowly it is noise, so the direction is taken from the GPS track instead:
// every HEADING_STEP_M of movement gives a new bearing. It stays valid for a while after stopping.
#define HEADING_STEP_M 10.0
#define HEADING_KEEP_MS 15000
static bool hdAnchor = false;
static double hdLat = 0, hdLon = 0;
float ownHeading = 0;
static uint32_t ownHeadingMs = 0;

static void updateOwnHeading()
{
    if (!myFixOk()) {
        hdAnchor = false;
        return;
    }
    const GpsFix &g = nmea.fix;
    uint32_t now = millis();
    if (g.speedKmh >= HEADING_MIN_KMH) {
        ownHeading = g.courseDeg;
        ownHeadingMs = now;
        hdLat = g.lat;
        hdLon = g.lon;
        hdAnchor = true;
        return;
    }
    if (!hdAnchor) {
        hdLat = g.lat;
        hdLon = g.lon;
        hdAnchor = true;
        return;
    }
    if (geo_distance_m(hdLat, hdLon, g.lat, g.lon) >= HEADING_STEP_M) {
        ownHeading = (float)geo_bearing_deg(hdLat, hdLon, g.lat, g.lon);
        ownHeadingMs = now;
        hdLat = g.lat;
        hdLon = g.lon;
    }
}

bool ownHeadingOk()
{
    return myFixOk() && ownHeadingMs && millis() - ownHeadingMs < HEADING_KEEP_MS;
}

// ---- Presets ----

// Tunes to mhz (kept within 400-406 MHz) and saves it; msg: also says so on the bottom line.
void setFreq(double mhz, bool msg)
{
    cfg.freq = mhz < 400.0 ? 400.0 : mhz > 406.0 ? 406.0 : mhz;
    radioChanged();
    if (msg) setMsgf("freq %.3f MHz", cfg.freq); // visible on every screen, also where the status bar is not shown
}

#define PRESET_FILE_MAX 16384
static char *presetText = nullptr; // file contents (PSRAM)

// The chosen preset survives restarts: frequency, group and name in NVS.
static void savePresetChoice()
{
    prefs.begin("rs41pre", false);
    if (curPreset >= 0 && curPreset < nPlist) {
        prefs.putUInt("khz", plist[curPreset].khz);
        prefs.putString("grp", plist[curPreset].group);
        prefs.putString("name", plist[curPreset].name);
    } else {
        prefs.clear();
    }
    prefs.end();
    cfgBakDirtyMs = millis() | 1;
}

// At boot: the preset in use when the T-Deck was switched off. If its frequency was edited in the
// file meanwhile, the new one is used.
static void restorePresetChoice()
{
    curPreset = -1;
    uint32_t khz = 0;
    char grp[16] = "", name[32] = "";
    prefs.begin("rs41pre", true);
    if (prefs.isKey("khz")) {
        khz = prefs.getUInt("khz", 0);
        prefs.getString("grp", grp, sizeof(grp));
        prefs.getString("name", name, sizeof(name));
    }
    prefs.end();
    if (!khz || khz != freqKhz()) return; // none, or the frequency was changed by hand later
    curPreset = presets_find_named(plist, nPlist, grp, name, khz);
    if (curPreset >= 0 && plist[curPreset].khz != khz) {
        cfg.freq = plist[curPreset].khz / 1000.0;
        saveSettings();
        savePresetChoice();
    }
}

// The preset text in memory written to /presets.txt (nothing without a card).
static void writePresetFile()
{
    if (!sdOk) return;
    File f = SD.open(presetPath, FILE_WRITE);
    if (f) {
        f.print(presetText);
        f.close();
    }
}

// Reads /presets.txt; creates it from the template (instructions + European sites) when missing.
static void loadPresets()
{
    if (!presetText) presetText = (char *)ps_malloc(PRESET_FILE_MAX);
    if (!presetText) return;
    presetText[0] = 0;
    if (sdOk && SD.exists(presetPath)) {
        File f = SD.open(presetPath, FILE_READ);
        if (f) {
            int n = f.read((uint8_t *)presetText, PRESET_FILE_MAX - 1);
            presetText[n > 0 ? n : 0] = 0;
            f.close();
        }
    } else {
        presets_template(presetText, PRESET_FILE_MAX, nullptr, 0); // the template with the European sites
        writePresetFile();
    }
    nPlist = presets_parse(presetText, plist, PRESET_MAX);
    restorePresetChoice();
}

// Writes the file and reads the list again; the chosen preset is found again by group and name.
static void savePresetText()
{
    writePresetFile();
    Preset was = {};
    bool had = curPreset >= 0 && curPreset < nPlist;
    if (had) was = plist[curPreset];
    nPlist = presets_parse(presetText, plist, PRESET_MAX);
    curPreset = had ? presets_find_named(plist, nPlist, was.group, was.name, was.khz) : -1;
    if (curPreset >= 0 && plist[curPreset].khz != was.khz) curPreset = -1;
}

void usePreset(int i)
{
    if (i < 0 || i >= nPlist) return;
    curPreset = i;
    savePresetChoice();
    cfg.stype = ST_AUTO; // the preset gives the type (AUTO in the preset: the decoders take turns)
    setFreq(plist[i].khz / 1000.0);
    setMsgf("preset %.3f %s %.24s", cfg.freq, sonde_type_name(plist[i].type), plist[i].name);
}

// "auto" in the list: no preset, the receiver finds the type again.
void presetsAuto()
{
    curPreset = -1;
    savePresetChoice();
    cfg.stype = ST_AUTO;
    applyRadio();
    saveSettings();
    setMsg("no preset: sonde type auto");
}

void addDefaultPresets()
{
    if (!presetText) return;
    int n = presets_merge_defaults(presetText, PRESET_FILE_MAX);
    if (n) savePresetText();
    if (n) setMsgf("%d European presets added", n);
    else setMsg("European presets already there");
}

// Key p: the next preset of the same group (country).
void nextPreset()
{
    if (nPlist == 0) return setMsg("no presets: key a adds this freq");
    usePreset(presets_next_in_group(plist, nPlist, curPreset));
}

// Key a: a new preset of the current frequency and type, under [Saved]. The name is asked first (an empty
// one cancels), then made unique, then confirmed. A preset already in use is never changed: a new one is added.
static char askPresetName[sizeof(((Preset *)0)->name)] = "";
static int askPresetIndex = -1; // preset to delete

static void savePresetAsk()
{
    if (!presetText) return setMsg("no presets");
    startEdit(6);
}

// Enter in the name entry.
void savePresetNamed(const String &typed)
{
    String in = typed;
    for (unsigned i = 0; i < in.length(); i++)
        if ((uint8_t)in[i] < 0x20) in.setCharAt(i, ' '); // a line break would add a line to presets.txt
    in.trim();
    while (in.startsWith("[")) in.remove(0, 1); // "[Name]" starts a group
    in.trim();
    if (!in.length() || !presets_unique_name(plist, nPlist, in.c_str(), askPresetName, sizeof(askPresetName)))
        return setMsg("preset not saved");
    char l1[48], l2[48];
    snprintf(l1, sizeof(l1), "Save preset \"%.24s\"?", askPresetName);
    snprintf(l2, sizeof(l2), "%.3f MHz", cfg.freq);
    askOpen(ASK_SAVE_PRESET, l1, l2);
}

static void savePresetNow()
{
    Preset q = {};
    q.khz = freqKhz();
    q.type = cfg.stype != ST_AUTO ? cfg.stype : (haveLast && millis() - lastOkMs < 60000 ? rxType : (uint8_t)ST_AUTO);
    snprintf(q.name, sizeof(q.name), "%s", askPresetName);
    if (presets_append(presetText, PRESET_FILE_MAX, q) < 0) return setMsg("preset list full");
    savePresetText();
    curPreset = presets_find_named(plist, nPlist, PRESET_SAVED_GROUP, q.name, q.khz);
    savePresetChoice();
    applyRadio();
    setMsgf("preset \"%.24s\" saved", q.name);
}

// $ in the preset list (Alt+D never reaches the firmware: the keyboard sends it as a plain d).
void deletePresetAsk(int i)
{
    if (i < 0 || i >= nPlist) return;
    askPresetIndex = i;
    char l1[48], l2[48];
    snprintf(l1, sizeof(l1), "Delete preset \"%.24s\"?", plist[i].name[0] ? plist[i].name : "(no name)");
    snprintf(l2, sizeof(l2), "%lu.%03lu MHz  %.15s", (unsigned long)(plist[i].khz / 1000),
             (unsigned long)(plist[i].khz % 1000), plist[i].group);
    askOpen(ASK_DELETE_PRESET, l1, l2);
}

static void deletePresetNow()
{
    int i = askPresetIndex;
    if (i < 0 || i >= nPlist || !presets_remove(presetText, i)) return setMsg("preset not found");
    bool wasInUse = curPreset == i;
    savePresetText(); // finds the preset in use again by its name; the deleted one is gone
    if (wasInUse) curPreset = -1;
    savePresetChoice();
    presetFilter();
    applyRadio();
    setMsg("preset deleted");
}

// ---- Saved Wi-Fi networks: /wifi.txt on the SD card (name,password per line, also written by hand). The
// list opens over the settings page; choosing one replaces the Wi-Fi name and password (kept in NVS). ----
static char *wifiText = nullptr; // file contents (PSRAM)
static bool wifiTextFull = false; // the file is larger than the buffer: read only, never written back
SavedNet *wifiSaved; // WIFI_SAVED_MAX networks in PSRAM (psramArrays)
int nWifiSaved = 0;
bool savedOpen = false;
int savedFocus = 0; // row 0 "save this network", then the saved networks
static int askWifiIndex = -1; // network to delete

// Reads /wifi.txt; creates it with the instructions when missing.
void wifiSavedLoad()
{
    if (!wifiText) wifiText = (char *)ps_malloc(WIFI_FILE_MAX);
    if (!wifiText) return;
    wifiText[0] = 0;
    wifiTextFull = false;
    if (sdOk && SD.exists(wifiPath)) {
        File f = SD.open(wifiPath, FILE_READ);
        if (f) {
            wifiTextFull = f.size() >= WIFI_FILE_MAX;
            int n = f.read((uint8_t *)wifiText, WIFI_FILE_MAX - 1);
            wifiText[n > 0 ? n : 0] = 0;
            f.close();
        }
    } else {
        snprintf(wifiText, WIFI_FILE_MAX, "%s", WIFI_FILE_TEMPLATE);
        if (sdOk) {
            File f = SD.open(wifiPath, FILE_WRITE);
            if (f) {
                f.print(wifiText);
                f.close();
            }
        }
    }
    nWifiSaved = wifilist_parse(wifiText, wifiSaved, WIFI_SAVED_MAX);
}

static bool wifiSavedWrite()
{
    if (!sdOk) return false;
    File f = SD.open(wifiPath, FILE_WRITE);
    if (!f) return false;
    size_t n = strlen(wifiText);
    bool ok = f.write((const uint8_t *)wifiText, n) == n;
    f.close();
    nWifiSaved = wifilist_parse(wifiText, wifiSaved, WIFI_SAVED_MAX);
    return ok;
}

void savedOpenList()
{
    wifiSavedLoad();
    if (!wifiText) return setMsg("no memory for the network list");
    savedOpen = true;
    int cur = wifilist_find(wifiSaved, nWifiSaved, cfg.ssid);
    savedFocus = cur >= 0 ? cur + 1 : 0;
}

// Row 0: asks to save the network now set (name and password).
static void savedSaveAsk()
{
    if (needSsid()) return;
    if (!sdOk) return setMsg("no SD card: wifi.txt needs one");
    if (wifiTextFull) return setMsg("wifi.txt too big, edit it on a PC");
    if (!wifilist_ok(cfg.ssid, cfg.pass)) return setMsg("name or password not savable");
    char l1[48], l2[48];
    bool there = wifilist_find(wifiSaved, nWifiSaved, cfg.ssid) >= 0;
    snprintf(l1, sizeof(l1), there ? "Update \"%.22s\"?" : "Save network \"%.22s\"?", cfg.ssid);
    snprintf(l2, sizeof(l2), cfg.pass[0] ? "with its password, in wifi.txt" : "open network, in wifi.txt");
    askOpen(ASK_SAVE_WIFI, l1, l2);
}

static void savedSaveNow()
{
    int r = wifilist_put(wifiText, WIFI_FILE_MAX, cfg.ssid, cfg.pass);
    if (r < 0) return setMsgf("list full (%d networks)", WIFI_SAVED_MAX);
    if (!wifiSavedWrite()) return setMsg("SD card: wifi.txt not written");
    int i = wifilist_find(wifiSaved, nWifiSaved, cfg.ssid);
    if (i >= 0) savedFocus = i + 1;
    setMsgf(r ? "network \"%.24s\" saved" : "network \"%.24s\" updated", cfg.ssid);
}

#define WIFI_TRIAL_MS 15000     // up to three attempts (quick ones meanwhile: fastJoin)
#define WIFI_TRIAL_DROP_MS 3000 // the previous link may still show as connected for this long
static char wifiPrevSsid[33] = "", wifiPrevPass[64] = ""; // the network before the trial, back on failure
static uint32_t wifiTrialTries, wifiTrialFails; // the Wi-Fi task's counters already in the log

// Before the new network is applied: what to go back to.
void wifiTrialKeepPrev()
{
    snprintf(wifiPrevSsid, sizeof(wifiPrevSsid), "%s", cfg.ssid);
    snprintf(wifiPrevPass, sizeof(wifiPrevPass), "%s", cfg.pass);
}

// cfg has the new network (settingDone done): the "Connecting to" window, nothing else until it ends.
void wifiTrialStart()
{
    if (!cfg.ssid[0]) return;
    wifiTrialMs = millis() | 1;
    // The same network and password as before: no drop to wait for.
    wifiTrialDown = !strcmp(wifiPrevSsid, cfg.ssid) && !strcmp(wifiPrevPass, cfg.pass);
    UploaderStatus us;
    uploader_status(&us);
    wifiTrialTries = us.joinTries;
    wifiTrialFails = us.joinFails;
    logLine(logPath, "# wifi trial: started");
    pushUploaderCfg(); // Wi-Fi on, quick attempts
    drawUi();
}

// Failed or cancelled: the network before the trial again.
static void wifiTrialBack(const char *why)
{
    wifiTrialMs = 0;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", wifiPrevSsid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%s", wifiPrevPass);
    settingDone(); // also ends the quick attempts
    setMsgf(cfg.ssid[0] ? "%s: back to old Wi-Fi" : "%s: Wi-Fi not set", why);
    drawUi();
}

static void wifiTrialCancel()
{
    logLine(logPath, "# wifi trial: cancelled");
    wifiTrialBack("cancelled");
}

// Main loop: joined the new network -> question to save it (unless saved as it is); not in 15 s -> back.
static void wifiTrialPoll()
{
    static uint32_t lastMs = 0;
    if (!wifiTrialMs || millis() - lastMs < 500) return;
    lastMs = millis();
    UploaderStatus us;
    uploader_status(&us);
    uint32_t age = millis() - wifiTrialMs;
    char b[80];
    // Each attempt in the log, to see where the time goes.
    if (us.joinTries != wifiTrialTries) {
        wifiTrialTries = us.joinTries;
        snprintf(b, sizeof(b), "# wifi trial: attempt at %.1f s", age / 1000.0);
        logLine(logPath, b);
    }
    if (us.joinFails != wifiTrialFails) {
        wifiTrialFails = us.joinFails;
        snprintf(b, sizeof(b), "# wifi trial: failed at %.1f s, reason %d", age / 1000.0, us.wifiReason);
        logLine(logPath, b);
    }
    if (!wifiTrialDown) {
        if (us.wifiConnected && age < WIFI_TRIAL_DROP_MS) return drawUi();
        wifiTrialDown = true;
    }
    if (us.wifiConnected && !strcmp(us.ssid, cfg.ssid)) { // joined, and to this network, not the previous one
        wifiTrialMs = 0;
        int k = wifilist_find(wifiSaved, nWifiSaved, cfg.ssid);
        bool saved = k >= 0 && !strcmp(wifiSaved[k].pass, cfg.pass);
        bool can = sdOk && !wifiTextFull && wifilist_ok(cfg.ssid, cfg.pass);
        snprintf(b, sizeof(b), "# wifi trial: joined after %.1f s, %s", age / 1000.0,
                 saved ? "already saved" : can ? "asking to save" : "cannot be saved");
        logLine(logPath, b);
        if (saved) setMsgf("Wi-Fi connected: %.20s", cfg.ssid);
        else savedSaveAsk(); // "Save network" or "Update", No already chosen; if it cannot, it says why
        pushUploaderCfg();   // quick attempts off
        drawUi();
        return;
    }
    if (age < WIFI_TRIAL_MS) return drawUi(); // the seconds in the window
    int r = us.wifiReason; // 802.11 / ESP-IDF reason of the last failed attempt
    const char *why = r == 2 || r == 15 || r == 202 || r == 204 ? "wrong password"
                      : r == 201                                ? "network not found"
                                                                : "no answer";
    snprintf(b, sizeof(b), "# wifi trial: not joined in %lu s, reason %d", (unsigned long)(age / 1000), r);
    logLine(logPath, b);
    wifiTrialBack(why);
}

// The window over the page while a network is tried.
void drawWifiTrial()
{
    const int h = 104;
    gfx.fillRoundRect(ASK_X - 2, ASK_Y - 2, ASK_W + 4, h + 4, 7, UI_LINE);
    gfx.fillRoundRect(ASK_X, ASK_Y, ASK_W, h, 6, UI_PANEL);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    char t[48];
    snprintf(t, sizeof(t), "Connecting to %s", cfg.ssid);
    fitText(t, 2, ASK_W - 16);
    gfx.setTextColor(UI_TEXT, UI_PANEL);
    gfx.drawString(t, ASK_X + ASK_W / 2, ASK_Y + 10, 2);
    uint32_t age = millis() - wifiTrialMs;
    if (age > WIFI_TRIAL_MS) age = WIFI_TRIAL_MS;
    gfx.drawRect(ASK_X + 20, ASK_Y + 38, ASK_W - 40, 12, UI_LINE);
    gfx.fillRect(ASK_X + 22, ASK_Y + 40, (int)((ASK_W - 44) * age / WIFI_TRIAL_MS), 8, UI_ACCENT);
    snprintf(t, sizeof(t), "%lu s", (unsigned long)(age / 1000));
    gfx.setTextColor(UI_LABEL, UI_PANEL);
    gfx.drawString(t, ASK_X + ASK_W / 2, ASK_Y + 56, 2);
    gfx.drawString("Back or tap: cancel", ASK_X + ASK_W / 2, ASK_Y + 78, 2);
    gfx.setTextDatum(TL_DATUM);
}

// Enter on a saved network: it becomes the Wi-Fi in use.
void savedPick(int row)
{
    if (row == 0) return savedSaveAsk();
    int i = row - 1;
    if (i < 0 || i >= nWifiSaved) return;
    savedOpen = false;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", wifiSaved[i].ssid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%s", wifiSaved[i].pass);
    settingDone();
    setMsgf("Wi-Fi: %.24s", cfg.ssid);
}

// $ on a saved network.
void savedDeleteAsk(int row)
{
    int i = row - 1;
    if (i < 0 || i >= nWifiSaved) return;
    if (!sdOk || wifiTextFull) return setMsg("wifi.txt read-only: edit it on a PC");
    askWifiIndex = i;
    char l1[48];
    snprintf(l1, sizeof(l1), "Delete \"%.24s\"?", wifiSaved[i].ssid);
    askOpen(ASK_DELETE_WIFI, l1, "from the list (Wi-Fi in use unchanged)");
}

static void savedDeleteNow()
{
    if (!wifilist_remove(wifiText, askWifiIndex)) return setMsg("network not found");
    if (!wifiSavedWrite()) return setMsg("SD card: wifi.txt not written");
    if (savedFocus > nWifiSaved) savedFocus = nWifiSaved;
    setMsg("network deleted from the list");
}

static void scanKeep(bool yes);
static void goPage(uint8_t s);

// A saved network picked from the scan: asked first (connect / leave / change its password).
char wifiAskSsid[33] = "";

static void savedConnectNow(bool modify)
{
    if (modify) { // a new password first; tried with the network, then the question to update the saved one
        snprintf(wifiPickSsid, sizeof(wifiPickSsid), "%s", wifiAskSsid);
        startEdit(3);
        wifiPassOpen = true;
        return;
    }
    int k = wifilist_find(wifiSaved, nWifiSaved, wifiAskSsid);
    wifiTrialKeepPrev();
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", wifiAskSsid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%s", k >= 0 ? wifiSaved[k].pass : "");
    settingDone();
    wifiTrialStart(); // "Wi-Fi connected" when it joins, else back to the network before
}

// The third answer, from its key.
static void askAltAnswer()
{
    uint8_t k = askKind;
    askKind = ASK_NONE;
    askAltKey = 0;
    if (k == ASK_SAVED_WIFI) savedConnectNow(true);
}

void askAnswer(bool yes)
{
    uint8_t k = askKind;
    askKind = ASK_NONE;
    askAltKey = 0;
    if (k == ASK_SCAN_FOUND) return scanKeep(yes);
    if (k == ASK_NEW_VERSION) return yes ? versionAnswer(true) : versionAskNo();
    if (k == ASK_NEW_VERSION_NO) return yes ? versionAnswer(false) : versionAsk();
    if (!yes)
        return setMsg(k == ASK_SAVE_PRESET    ? "preset not saved"
                      : k == ASK_SAVE_WIFI    ? "not saved (+ save this network)"
                      : k == ASK_UPLOAD_SH    ? "SondeHub upload stays off"
                      : k == ASK_UPLOAD_APRS  ? "radiosondy.info upload stays off"
                      : k == ASK_UPLOAD_APRSFI ? "aprs.fi upload stays off"
                      : k == ASK_UPLOAD_PS    ? "prediction server stays off"
                      : k == ASK_GPS_RESET    ? "GPS unchanged"
                      : k == ASK_MAPDL        ? "world map not downloaded"
                      : k == ASK_MAPDL_STOP   ? "map download goes on"
                      : k == ASK_SAVED_WIFI   ? "Wi-Fi unchanged"
                      : k == ASK_FACTORY1 || k == ASK_FACTORY2 ? "nothing deleted"
                      : k == ASK_BACKUP       ? "backup unchanged"
                      : k == ASK_RESTORE      ? "settings unchanged"
                                              : "nothing changed");
    if (k == ASK_SAVE_PRESET) savePresetNow();
    else if (k == ASK_DELETE_PRESET) deletePresetNow();
    else if (k == ASK_UPLOAD_SH) uploadOn();
    else if (k == ASK_UPLOAD_APRS) aprsOn();
    else if (k == ASK_UPLOAD_APRSFI) aprsFiOn();
#if PRED_SERVER
    else if (k == ASK_UPLOAD_PS) {
        if (!cfg.ssid[0] || !cfg.psUrl[0] || !cfg.psTok[0]) return setMsg("Wi-Fi, server URL and token first");
        cfg.psOn = true;
        settingDone("pred. server ON: real flights only!");
    }
#endif
    else if (k == ASK_SAVE_WIFI) savedSaveNow();
    else if (k == ASK_DELETE_WIFI) savedDeleteNow();
    else if (k == ASK_GPS_RESET) {
        gpsFactoryReset("settings");
        setMsg("GPS reset: searching it again");
    }
    else if (k == ASK_MAPDL) mapDlBegin();
    else if (k == ASK_MAPDL_STOP) mapdl_cancel();
    else if (k == ASK_SAVED_WIFI) savedConnectNow(false);
    else if (k == ASK_FACTORY1) askOpen(ASK_FACTORY2, "Are you really sure?", "This cannot be undone");
    else if (k == ASK_FACTORY2) factoryResetNow();
    else if (k == ASK_BACKUP) backupNow();
    else if (k == ASK_RESTORE) restoreNow();
}

void cycleSondeType()
{
    cfg.stype = (cfg.stype + 1) % ST_COUNT;
    radioChanged();
    if (cfg.stype == ST_AUTO) setMsg("sonde type: auto (takes turns)");
    else setMsgf("sonde type: %s only", sonde_type_name(cfg.stype));
}

// ---- Scan: RSSI sweep, then try to decode on the strongest channels ----

#define SCAN_GX 10
#define SCAN_GY 26
#define SCAN_GH 100

static double scanBinMhz(int bin)
{
    return (SCAN_START_KHZ + bin * SCAN_STEP_KHZ) / 1000.0;
}

static int scanBinOf(uint32_t khz) { return (int)((khz - SCAN_START_KHZ) / SCAN_STEP_KHZ); }

static int scanLevel(int v) // bar height, -125..-50 dBm
{
    int h = (v + 125) * SCAN_GH / 75;
    return h < 1 ? 1 : h > SCAN_GH ? SCAN_GH : h;
}

// Spectrum: the highest level seen (dim) under the current sweep, the noise threshold, candidates in red,
// channels left alone in grey.
void drawScan()
{
    char b[64];
    uint32_t s = (millis() - scanStartMs) / 1000;
    snprintf(b, sizeof(b), "SCAN  round %d  %lu:%02lu  noise %d dBm", scanRound, (unsigned long)(s / 60),
             (unsigned long)(s % 60), scanNoise);
    huntText(2, 2, 320, 2, UI_ACCENT, b);
    gfx.drawFastHLine(SCAN_GX, SCAN_GY + SCAN_GH, 301, UI_LABEL);
    huntText(SCAN_GX, SCAN_GY + SCAN_GH + 2, 0, 2, UI_LABEL, "400");
    huntText(SCAN_GX + 140, SCAN_GY + SCAN_GH + 2, 0, 2, UI_LABEL, "403");
    huntText(SCAN_GX + 278, SCAN_GY + SCAN_GH + 2, 0, 2, UI_LABEL, "406");
    int shown = scanPhase == SCAN_SWEEP ? scanPos : SCAN_BINS;
    for (int i = 1; i < SCAN_BINS; i += 2) { // two channels per pixel column
        int x = SCAN_GX + i / 2;
        int hold = scanHold[i] > scanHold[i - 1] ? scanHold[i] : scanHold[i - 1];
        int hh = scanLevel(hold);
        gfx.drawFastVLine(x, SCAN_GY + SCAN_GH - hh, hh, UI_LINE);
        if (i < shown) {
            int v = scanRssi[i] > scanRssi[i - 1] ? scanRssi[i] : scanRssi[i - 1];
            int h = scanLevel(v);
            gfx.drawFastVLine(x, SCAN_GY + SCAN_GH - h, h, UI_GOOD);
        }
    }
    int ty = SCAN_GY + SCAN_GH - scanLevel(scan_threshold(scanNoise, SCAN_MIN_ABOVE_DB));
    for (int x = SCAN_GX; x < SCAN_GX + 300; x += 6) gfx.drawFastHLine(x, ty, 3, UI_WARN);
    uint32_t now = millis();
    for (int i = 0; i < scanSkip.n; i++)
        if ((int32_t)(scanSkip.untilMs[i] - now) > 0)
            gfx.drawFastVLine(SCAN_GX + scanBinOf(scanSkip.khz[i]) / 2, SCAN_GY - 6, 6, UI_LABEL);
    for (int i = 0; i < scanNCand; i++) gfx.drawFastVLine(SCAN_GX + scanBinOf(scanCandKhz[i]) / 2, SCAN_GY - 6, 6, UI_BAD);
    for (int i = 0; i < SCAN_MAX_CAND; i++) {
        if (scanPhase >= SCAN_TRY && i < scanNCand)
            snprintf(b, sizeof(b), "%c %.3f MHz  %d dBm  %s", i == scanIdx ? '>' : ' ', scanCandKhz[i] / 1000.0,
                     scanCandRssi[i], scanCandType[i] == ST_AUTO ? "" : sonde_type_name(scanCandType[i]));
        else
            b[0] = 0;
        huntText(2, 148 + 17 * i, 320, 2, i == scanIdx ? UI_MSG : UI_TEXT, b);
    }
    if (scanPhase == SCAN_PRESETS) snprintf(b, sizeof(b), "presets %d/%d  x stops", scanPos, nPlist);
    else if (scanPhase == SCAN_SWEEP) snprintf(b, sizeof(b), "sweeping %d%%  skipped %d  x stops", scanPos * 100 / SCAN_BINS,
                                             scan_skip_count(&scanSkip, now));
    else snprintf(b, sizeof(b), "listening %d/%d %s %s  x stops", scanIdx + 1, scanNCand, sonde_type_name(rxType),
                  cfg.invert ? "INV" : "NOR");
    if (msgActive()) huntText(2, 220, 320, 2, UI_MSG, uiMsg); // a message (burst, app...) wins for its seconds
    else huntText(2, 220, 320, 2, UI_ACCENT, b);
}

void scanFinish(bool found)
{
    scanning = false;
    if (found) {
        saveSettings();
    } else {
        cfg.freq = scanPrevFreq;
        cfg.invert = scanPrevInvert;
        rxType = scanPrevRx;
        applyRadio();
        resetStats();
    }
}

static int scanStep = 0; // combination of polarity (and decoder, in AUTO) tried on the current candidate
// A preset candidate brings its type: only the two polarities. A swept one tries every decoder in AUTO.
static bool scanRotates() { return cfg.stype == ST_AUTO && scanCandType[scanIdx] == ST_AUTO; }
static int scanSteps() { return scanRotates() ? 2 * (ST_COUNT - 1) : 2; }

// Listens on candidate i. Each candidate gets both polarities: with the wrong one a strong sonde is
// never decoded, and the automatic switch (every 4 s) is too slow for a 3.5 s window.
static void scanTry(int i)
{
    scanIdx = i;
    scanStep = 0;
    scanPhase = SCAN_TRY;
    cfg.freq = scanCandKhz[i] / 1000.0;
    rxType = cfg.stype != ST_AUTO ? cfg.stype : scanCandType[i] != ST_AUTO ? scanCandType[i] : (uint8_t)ST_RS41;
    if (!cfg.autoInvert) cfg.invert = scanPrevInvert; // the previous candidate left it switched
    applyRadio(); // also keeps the automatic switch out of the way for a full dwell
    resetStats();
    scanDeadline = millis() + SCAN_DWELL_MS;
}

static void scanOtherPolarity()
{
    scanStep++;
    cfg.invert = !cfg.invert;
    if (scanRotates() && scanStep % 2 == 0) rxType = sonde_type_next(rxType);
    applyRadio(true);
    scanDeadline = millis() + SCAN_DWELL_MS;
}

static int8_t scanMeasure(double mhz)
{
    int v = (int)lroundf(cap.measureRssi(mhz, 4));
    return (int8_t)(v < -128 ? -128 : v > 0 ? 0 : v);
}

// The scan runs from the main loop (scanService) until a sonde is kept or x / Back stops it.
void scanStart()
{
    if (!radioOk) return setMsg("scan: radio error");
    scanPrevFreq = cfg.freq;
    scanPrevInvert = cfg.invert;
    scanPrevRx = rxType;
    memset(scanRssi, -128, sizeof(scanRssi));
    memset(scanLast, -128, sizeof(scanLast));
    memset(scanHold, -128, sizeof(scanHold));
    scan_skip_reset(&scanSkip);
    scanNCand = scanIdx = scanPos = scanRound = 0;
    scanNoise = -110;
    scanStartMs = millis();
    scanPhase = nPlist ? SCAN_PRESETS : SCAN_SWEEP;
    // The first readings after the radio leaves receive mode are too high (seen on the T-Deck as a
    // -94 dBm "peak" at 400.02 MHz with nothing on air): settle first.
    for (int w = 0; w < 5; w++) cap.measureRssi(scanBinMhz(0), 4);
    scanning = true;
}

// Measuring (presets or sweep): the radio is not receiving, the loop leaves the capture alone.
static bool scanMeasuring() { return scanning && (scanPhase == SCAN_PRESETS || scanPhase == SCAN_SWEEP); }

// Candidates from the measured levels, strongest first, without the channels left alone.
static void scanAddCand(uint32_t khz, uint8_t type, int8_t rssi)
{
    if (scan_skip_has(&scanSkip, khz, millis(), SCAN_SKIP_TOL_KHZ)) return;
    for (int i = 0; i < scanNCand; i++)
        if (scanCandKhz[i] == khz) return;
    int pos = scanNCand;
    while (pos > 0 && scanCandRssi[pos - 1] < rssi) pos--;
    if (pos >= SCAN_MAX_CAND) return;
    int last = scanNCand < SCAN_MAX_CAND ? scanNCand : SCAN_MAX_CAND - 1;
    for (int m = last; m > pos; m--) {
        scanCandKhz[m] = scanCandKhz[m - 1];
        scanCandType[m] = scanCandType[m - 1];
        scanCandRssi[m] = scanCandRssi[m - 1];
    }
    scanCandKhz[pos] = khz;
    scanCandType[pos] = type;
    scanCandRssi[pos] = rssi;
    if (scanNCand < SCAN_MAX_CAND) scanNCand++;
}

static void scanNextSweep()
{
    scanPhase = SCAN_SWEEP;
    scanPos = 0;
    scanNCand = scanIdx = 0;
}

// After a candidate: left alone for a while, then the next one or a new sweep.
static void scanNextCandidate()
{
    scan_skip_add(&scanSkip, scanCandKhz[scanIdx], millis(), SCAN_SKIP_MS);
    if (scanIdx + 1 < scanNCand) scanTry(scanIdx + 1);
    else scanNextSweep();
}

static void scanService()
{
    if (!scanning || askKind) return;
    if (scanPhase == SCAN_PRESETS) { // each distinct preset frequency once, then the noisy ones are candidates
        static int8_t lv[PRESET_MAX];
        static int nLv = 0;
        if (scanPos == 0) nLv = 0;
        for (int k = 0; k < SCAN_CHUNK && scanPos < nPlist; k++, scanPos++) {
            bool dup = false;
            for (int j = 0; j < scanPos && !dup; j++) dup = plist[j].khz == plist[scanPos].khz;
            if (dup) continue;
            int8_t v = scanMeasure(plist[scanPos].khz / 1000.0);
            lv[nLv++] = v;
            int b = scanBinOf(plist[scanPos].khz);
            if (b >= 0 && b < SCAN_BINS && v > scanHold[b]) scanHold[b] = v;
        }
        if (scanPos < nPlist) return;
        scanNoise = nLv ? scan_median(lv, nLv) : scanNoise;
        scanNCand = 0;
        for (int i = 0; i < nPlist; i++) {
            int b = scanBinOf(plist[i].khz);
            int8_t v = b >= 0 && b < SCAN_BINS ? scanHold[b] : -128;
            if (v >= scan_threshold(scanNoise, SCAN_MIN_ABOVE_DB)) scanAddCand(plist[i].khz, plist[i].type, v);
        }
        if (scanNCand) scanTry(0);
        else scanNextSweep();
        return;
    }
    if (scanPhase == SCAN_SWEEP) {
        for (int k = 0; k < SCAN_CHUNK && scanPos < SCAN_BINS; k++, scanPos++) {
            int8_t v = scanBinMhz(scanPos) < 400.145 ? -128 : scanMeasure(scanBinMhz(scanPos)); // no sonde at the edge
            scanRssi[scanPos] = v;
            if (v > scanHold[scanPos]) scanHold[scanPos] = v;
        }
        if (scanPos < SCAN_BINS) return;
        scanRound++;
        scanNoise = scan_median(scanRssi, SCAN_BINS);
        static int8_t both[SCAN_BINS];
        for (int i = 0; i < SCAN_BINS; i++) both[i] = scanRssi[i] > scanLast[i] ? scanRssi[i] : scanLast[i];
        memcpy(scanLast, scanRssi, sizeof(scanLast));
        int idx[SCAN_MAX_CAND * 3];
        int n = scan_pick_thr(both, SCAN_BINS, scan_threshold(scanNoise, SCAN_MIN_ABOVE_DB), 3, idx, SCAN_MAX_CAND * 3);
        scanNCand = 0;
        for (int i = 0; i < n; i++) scanAddCand(SCAN_START_KHZ + idx[i] * SCAN_STEP_KHZ, ST_AUTO, both[idx[i]]);
        if (scanNCand) scanTry(0);
        else scanPos = 0; // nothing new above the noise: sweep again
        return;
    }
    if (scanPhase == SCAN_TRY && (int32_t)(millis() - scanDeadline) > 0) {
        if (scanStep + 1 < scanSteps()) scanOtherPolarity();
        else scanNextCandidate();
    }
}

// A frame decoded while listening on a candidate: beep, and ask whether to keep it.
static void scanFound(const Rs41Result &r)
{
    scanPhase = SCAN_ASK;
    if (cfg.vol) audio_pattern(1600, 120, 3, 120);
    char l1[48], l2[48];
    snprintf(l1, sizeof(l1), "%s %s on %.3f", r.model[0] ? r.model : sonde_type_name(rxType), r.id[0] ? r.id : "",
             cfg.freq);
    snprintf(l2, sizeof(l2), "Keep it and go to Hunt?");
    askOpen(ASK_SCAN_FOUND, l1, l2);
    askYes = true; // keeping it is the usual answer; No goes on scanning
}

// Yes: the scan ends on this sonde. No: it is left alone and the scan goes on.
static void scanKeep(bool yes)
{
    if (!scanning) return;
    if (yes) {
        scanFinish(true);
        goPage(SCR_HUNT);
        return setMsg("scan: sonde kept");
    }
    scanNextCandidate();
    setMsg("scan goes on");
}

// ---- Keyboard ----

// Keyboard read counters (debug).
static uint32_t kbReads = 0, kbNoByte = 0, kbZero = 0, kbKeys = 0, kbLastReadMs = 0, kbMaxGapMs = 0;

static char readKey()
{
    uint32_t now = millis();
    if (kbLastReadMs && now - kbLastReadMs > kbMaxGapMs) kbMaxGapMs = now - kbLastReadMs;
    kbLastReadMs = now;
    kbReads++;
    uint8_t got = Wire.requestFrom(KB_ADDR, 1);
    if (got == 0 || Wire.available() <= 0) {
        kbNoByte++;
        return 0;
    }
    char k = (char)Wire.read();
    if (k == 0) kbZero++;
    else kbKeys++;
    return k;
}

void changeFreq(double delta) { setFreq(cfg.freq + delta, true); }

// "lat lon" in decimal degrees, separated by space or comma.
// A target that is not a received sonde: typed coordinates, or a point taken from SondeHub.
void manualTrack(double lat, double lon)
{
    track = SondeTrack();
    track.have = true;
    track.manual = true;
    track.lat = lat;
    track.lon = lon;
    track.ms = millis();
}

void setTarget(const String &text)
{
    String in = text;
    in.replace(',', ' ');
    double lat = 0, lon = 0;
    if (sscanf(in.c_str(), "%lf %lf", &lat, &lon) != 2 || lat < -90 || lat > 90 || lon < -180 || lon > 180 ||
        (lat == 0 && lon == 0)) {
        return setMsg("target: lat lon, e.g. 38.01 12.53");
    }
    manualTrack(lat, lon);
    track.alt = myFixOk() ? nmea.fix.altM + nmea.fix.geoidSepM : 0;
    saveLastPos();
    setMsg("manual target set");
}

// ---- Page navigation ----

static void enterPage(uint8_t s)
{
    screen = s;
    qrMode = 0;
    aboutOpen = shInfoOpen = wifiStatOpen = presetOpen = presetFromKey = tzOpen = wifiOpen = savedOpen = false;
    if (s == SCR_MAP) mapChangeMs = millis(); // entering the map: show it once its tiles are in
    apPeak = -140;
}

// Opens a page and remembers where we came from (Back returns there).
static void goPage(uint8_t s)
{
    if (s == screen) return;
    if (navDepth == NAV_DEPTH) { // drop the oldest
        memmove(navStack, navStack + 1, NAV_DEPTH - 1);
        navDepth--;
    }
    navStack[navDepth++] = screen;
    enterPage(s);
}

static void goBack()
{
    if (tzOpen || wifiOpen || savedOpen) {
        tzOpen = wifiOpen = savedOpen = false;
        return;
    }
    if (presetOpen) { // the list closes; opened with key j, the page it came from comes back too
        presetOpen = false;
        if (!presetFromKey) return;
        presetFromKey = false;
    } else if (aboutOpen || shInfoOpen || wifiStatOpen) {
        aboutOpen = shInfoOpen = wifiStatOpen = false;
        return;
    }
    if (nearBack()) return;
    if (screen == SCR_MAP && qrMode) {
        qrMode = 0;
        return;
    }
    enterPage(navDepth ? navStack[--navDepth] : (uint8_t)SCR_HOME);
}

// Preset list over the settings page; with key j it opens from any page, ready for a search.
void openPresetList(bool fromKey)
{
    if (!presetText) return setMsg("no presets");
    bool from = fromKey && screen != SCR_SETTINGS;
    if (from) goPage(SCR_SETTINGS);
    presetFromKey = from;
    presetOpen = true;
    presetQuery[0] = 0;
    presetFocus = curPreset >= 0 && curPreset < nPlist ? curPreset + 1 : 0; // row = index + 1 without a search
    presetFilter();
}

static void presetPick(int row)
{
    if (row < 0 || row >= nPresetRows) return;
    int i = presetRows[row];
    goBack(); // closes the list (and returns to the page of key j)
    if (i == -1) presetsAuto();
    else if (i == -2) addDefaultPresets();
    else usePreset(i);
}

static void goHome()
{
    navDepth = 0;
    enterPage(SCR_HOME);
}

// Home buttons, in grid order (4 columns, 2 rows); the last one starts a scan instead of opening a page.
#define HOME_SCAN 0xFF
static const uint8_t HOME_PAGE[8] = {SCR_HUNT,   SCR_MAP,  SCR_APPROACH, SCR_GPS,
                                     SCR_NEARBY, SCR_DIAG, SCR_SETTINGS, HOME_SCAN};

static void homeOpen(int i)
{
    homeFocus = i;
    if (HOME_PAGE[i] == HOME_SCAN) return scanStart();
    goPage(HOME_PAGE[i]);
}

void setLocked(bool on)
{
    screenLocked = on;
    logRemember(on ? "# screen locked" : "# screen unlocked");
    setMsg(on ? "locked: hold trackball 1.5 s" : "unlocked");
    audio_beep(on ? 900 : 1400, 50);
}

// Reads /aprsfi.txt; writes it with the built-in texts when missing (the user can then edit it).
void aprsFiLoad()
{
    if (!sdOk) return;
    if (!SD.exists(aprsfiPath)) {
        File w = SD.open(aprsfiPath, FILE_WRITE);
        if (w) {
            w.print(APRS_COMMENT_TEMPLATE);
            w.close();
        }
    }
    File f = SD.open(aprsfiPath, FILE_READ);
    if (!f) return;
    if (!aprsFiFile) aprsFiFile = (char *)ps_malloc(APRS_COMMENT_FILE_MAX + 1);
    if (aprsFiFile) aprsFiFile[f.read((uint8_t *)aprsFiFile, APRS_COMMENT_FILE_MAX)] = 0;
    f.close();
}

// Every few seconds: the comment for what the T-Deck is doing now. A sonde position decoded by radio in the
// last 2 min (never a bench simulator): "chase" for a mobile station, "receive" for a fixed one, with the launch
// site from the frequency preset in use; anything else (a remembered or SondeHub position) is "idle". The
// track, not the last capture: a capture that fails to decode has no serial and would flip the comment.
static void aprsFiPoll()
{
    static uint32_t lastMs = 0;
    if (!cfg.aprsFi || millis() - lastMs < 5000) return;
    lastMs = millis();
    bool rf = track.have && !track.manual && !track.restored && !track.fromNet && track.id[0] &&
              millis() - track.ms < 120000 && !sh_serial_blocked(track.id);
    int pi = activePreset();
    const char *site = pi >= 0 ? plist[pi].name : "";
    char t[APRS_COMMENT_MAX];
    aprs_comment(aprsFiFile, rf ? (cfg.shMobile ? APRS_CHASE : APRS_RECEIVE) : APRS_IDLE, rf ? track.id : "", site, t,
                 sizeof(t));
    if (!strcmp(t, aprsFiText)) return;
    snprintf(aprsFiText, sizeof(aprsFiText), "%s", t);
    pushUploaderCfg();
}

static void lockPoll()
{
    if (!cfg.autoLock || screenLocked || millis() - lastInputMs < AUTOLOCK_S[cfg.autoLock] * 1000UL) return;
    screenLocked = true; // quietly: no message, so a dark screen stays dark
    logRemember("# screen locked (auto)");
}

// Key actions shared with the web page.
// Polarity: 0 automatic, 1 normal, 2 inverted.
void polSet(int m)
{
    if (m < 0 || m > 2) return;
    cfg.autoInvert = m == 0;
    if (m) cfg.invert = m == 2; // automatic keeps the last polarity as its start
    applyRadio();
    saveSettings();
    setMsg(m == 0 ? "polarity: automatic" : m == 2 ? "polarity: inverted" : "polarity: normal");
}

// Where distance and arrow point: 0 the sonde, 1 the landing point (automatic choice), 2 the server's point.
void navSet(int m)
{
    if (m == 2 && !psPredOk()) m = 0;
    navPred = m >= 1;
    navSrv = m == 2;
    if (m == 1) setMsg("nav: predicted landing point");
#if PRED_SERVER
    else if (m == 2) setMsgf("nav: %s landing point", predsrv_tag());
#endif
    else setMsg("nav: sonde position");
}

void soundToggle()
{
    static uint8_t keepVol = 7, keepFvol = 7;
    char m[40];
    if (cfg.vol || cfg.fvol) {
        keepVol = cfg.vol;
        keepFvol = cfg.fvol;
        cfg.vol = cfg.fvol = 0;
        snprintf(m, sizeof(m), "sound off (s: back on)");
    } else {
        cfg.vol = keepVol;
        cfg.fvol = keepFvol;
        if (!cfg.vol && !cfg.fvol) cfg.vol = cfg.fvol = 7;
        snprintf(m, sizeof(m), "sound on: volume %u, frames %u", cfg.vol, cfg.fvol);
    }
    saveSettings();
    setMsg(m);
    audio_beep(1200, 60);
}

static void handleKey(char k)
{
    if (FIELD_DEBUG) {
        bool hide = editSecret() && k >= 0x20 && k < 0x7F;
        snprintf(fieldAction, sizeof(fieldAction), k >= 0x20 && k < 0x7F ? "key '%c' screen %u" : "key 0x%02x screen %u",
                 hide ? '*' : (unsigned char)k, (unsigned)screen);
        fieldActionMs = millis();
    }
    if (screenLocked) return setMsg("locked: hold the trackball 1.5 s");
    if (wifiTrialMs) { // a network being tried: only cancelling
        if (k == 0x08 || k == 0x1B) wifiTrialCancel();
        return;
    }
    if (askKind) { // y / n answer at once; Enter takes the button in focus (No unless moved); Back is No
        if (k == 'y' || k == 'Y') askAnswer(true);
        else if (k == 'n' || k == 'N' || ((k == 0x08 || k == 0x1B) && askKind != ASK_NEW_VERSION)) askAnswer(false);
        else if (askAltKey && (k == askAltKey || k == toupper(askAltKey))) askAltAnswer();
        else if (k == '\r' || k == '\n') askAnswer(askYes);
        return;
    }
    if (mapdl_busy()) { // only stopping it: Enter or Back
        if (k == '\r' || k == '\n' || k == 0x08 || k == 0x1B) mapDlStopAsk();
        else setMsg("map download: tap to stop");
        return;
    }
    if (aboutOpen || shInfoOpen || wifiStatOpen) {
        aboutOpen = shInfoOpen = wifiStatOpen = false;
        return;
    }
    if (tzOpen) {
        if (k == '\r' || k == '\n') tzPick(tzFocus);
        else if (k == 0x08 || k == 0x1B) tzOpen = false;
        return;
    }
    if (wifiOpen) {
        if (k == '\r' || k == '\n') wifiPick(wifiFocus);
        else if (k == 0x08 || k == 0x1B) wifiOpen = false;
        return;
    }
    if (savedOpen) {
        if (k == '\r' || k == '\n') savedPick(savedFocus);
        else if (k == 0x08 || k == 0x1B) savedOpen = false;
        else if (k == '$' || k == 0x04) savedDeleteAsk(savedFocus); // $ (or Ctrl-D): delete
        return;
    }
    if (presetOpen) {
        size_t ql = strlen(presetQuery);
        if (k == '\r' || k == '\n') {
            presetPick(presetFocus);
        } else if (k == 0x08) { // delete a letter, or close when the search is empty
            if (!ql) return goBack();
            presetQuery[ql - 1] = 0;
            presetFilter();
        } else if (k == 0x1B) {
            goBack();
        } else if (k == '$' || k == 0x04) { // $ (or Ctrl-D): delete the row in focus; $ is never a search character
            deletePresetAsk(presetRows[presetFocus]);
        } else if (k >= 0x20 && k < 0x7F && ql + 1 < sizeof(presetQuery) && (ql || k != ' ')) {
            presetQuery[ql] = k;
            presetQuery[ql + 1] = 0;
            presetFocus = 1; // the first match (row 0 is auto)
            presetFilter();
        }
        return;
    }
    if (textEditing && wifiPassOpen) {
        bool enter = k == '\r' || k == '\n';
        if (enter) {
            applyText();
            textEditing = false;
        } else if (k == 0x1B || (k == 0x08 && !textInput.length())) {
            textEditing = false;
            wifiOpen = true; // back to the networks found
        } else if (k == 0x08) {
            textInput.remove(textInput.length() - 1);
        } else if (k >= 0x20 && k < 0x7F && textInput.length() < 63) {
            textInput += k;
        }
        if (!textEditing) wifiPassOpen = false;
        if (!wifiPassOpen) wifiPickSsid[0] = 0; // closed without a password: nothing changed
        return;
    }
    if (textEditing) {
        if (k == '\r' || k == '\n') {
            bool passNext = false;
            if (editKind == 2 && textInput.length() && textInput != "-") {
                // A Wi-Fi name: its password next, both applied and tried together.
                String in = textInput;
                in.trim();
                if (in.length() > 32) setMsg("Wi-Fi name too long");
                else if (in.length()) {
                    snprintf(wifiPickSsid, sizeof(wifiPickSsid), "%s", in.c_str());
                    passNext = true;
                }
            } else if (editKind == 1) {
                setTarget(textInput);
            } else if (editKind == 6) {
                textEditing = false; // before the question opens over the page
                savePresetNamed(textInput);
            } else if (editKind == 7) {
                setAprsPass(textInput);
            } else if (editKind == 5) {
                String in = textInput;
                in.trim();
                in.toUpperCase();
                if (in.length()) {
                    snprintf(detailSerial, sizeof(detailSerial), "%.11s", in.c_str());
                    shDetail = 1; // the summary is asked by netAppPoll
                }
            } else if (editKind >= 2) {
                applyText();
            } else {
                double f = textInput.toDouble();
                if (f >= 400.0 && f <= 406.0) {
                    setFreq(f, true);
                } else if (textInput.length()) {
                    setMsg("freq: 400.000 - 406.000 MHz");
                }
            }
            textEditing = false;
            if (passNext) {
                startEdit(3);
                wifiPassOpen = true;
            }
        } else if (k == 0x08) {
            if (textInput.length()) textInput.remove(textInput.length() - 1);
            else {
                textEditing = false; // backspace on an empty field leaves the text entry
                setMsg("input cancelled");
            }
        } else if (k == 0x1B || (k == 'q' && editKind < 2)) { // Esc leaves every field, q only the numeric ones
            textEditing = false;
            setMsg("input cancelled");
        } else if (editKind >= 2) {
            if (k >= 0x20 && k < 0x7F && textInput.length() < 63) textInput += k;
        } else if ((k >= '0' && k <= '9') || k == '.') {
            if (textInput.length() < (editKind == 1 ? 24u : 8u)) textInput += k;
        } else if (editKind == 1 && (k == ' ' || k == ',' || k == '-')) {
            if (textInput.length() < 24) textInput += k;
        }
        return;
    }
    if (scanning) {
        if (k == 'x' || k == 0x1B || k == 0x08) {
            scanFinish(false);
            setMsg("scan stopped");
        }
        return;
    }
    if (screen == SCR_SETTINGS && k >= '0' && k <= '9') return settingsKey(k);
    if (screen == SCR_HOME && k >= '1' && k <= '8') return homeOpen(k - '1');
    if (screen == SCR_NEARBY && nearKey(k)) return;
    if (k == 'h') return goHome();
    if (k == 0x08 || k == 0x1B) return goBack();
    if (screen == SCR_SETTINGS && k == '\r') return settingsAction(SET_TAB_ITEMS[setTab][setFocus]);
    if (screen == SCR_SETTINGS && k == ' ') return setTabGo(setTab + 1);
    // Each key means one thing on every screen: i/o/c act only on the map and are ignored elsewhere.
    switch (k) {
    case 'i':
    case 'o':
    case 'c':
        if (screen != SCR_MAP) return setMsg("i/o zoom, c centre: map screen only");
        if (!mapOk) return setMsg("map not available");
        mapChangeMs = millis();
        if (k == 'c') return mapview_cycle_center();
        return mapview_zoom(k == 'i' ? 1 : -1);
    case 'g':
        if (screen != SCR_MAP) return setMsg("g: QR code, on the map screen");
        return qrNext();
    case 'x': scanStart(); break;
    case 'p': nextPreset(); break;
    case 'a': savePresetAsk(); break;
    case 'j': openPresetList(true); break;
    case 'm': goPage(SCR_MAP); break;
    case 'y': cycleSondeType(); break;
    case 'u': // polarity: automatic -> normal -> inverted -> automatic
        polSet(cfg.autoInvert ? 1 : !cfg.invert ? 2 : 0);
        break;
    case 'w': case '+': changeFreq(0.001); break;  // q/w: -/+1 kHz, d/e: -/+10 kHz
    case 'q': case '-': changeFreq(-0.001); break;
    case 'e': changeFreq(0.010); break;
    case 'd': changeFreq(-0.010); break;
    case 'f':
        startEdit(0);
        break;
    case 'n': // sonde -> landing point (automatic) -> prediction server's point (when there is one) -> sonde
        navSet(!navPred ? 1 : !navSrv && psPredOk() ? 2 : 0);
        break;
    case 't':
        startEdit(1);
        break;
    case 's': // all sounds off, or back to the volumes they had
        soundToggle();
        break;
    case 'r':
        resetStats();
        setMsg("counters and sonde position reset");
        break;
    case 'k':
        setMsg("KML: exporting...");
        drawUi();
        exportKml();
        break;
    case 'v': // quick switch between the three hunting pages
        goPage(screen == SCR_HUNT ? SCR_MAP : screen == SCR_MAP ? SCR_APPROACH : SCR_HUNT);
        break;
    case 'l':
        cfg.rawLog = !cfg.rawLog;
        saveSettings();
        setMsg(cfg.rawLog ? "raw frame log on" : "raw frame log off");
        break;
    default: break;
    }
}

// Trackball and touch. The keyboard keeps every function; these add pointing where it helps.
// Trackball and touch in a list over the settings (networks found, saved networks, time zones, presets): up and
// down move, select picks, a tap picks its row (and focuses it), a tap on the bottom bar goes back.
// False: not handled here (left/right are each list's own).
static bool listInput(const InputEvent &e, int &focus, int n, int rows, void (*pick)(int))
{
    if (e.type == IN_UP) {
        if (focus > 0) focus--;
    } else if (e.type == IN_DOWN) {
        if (focus < n - 1) focus++;
    } else if (e.type == IN_SELECT) {
        if (n > 0) pick(focus);
    } else if (e.type == IN_TAP || e.type == IN_LONG) {
        if (e.y >= NAV_HIT_Y) {
            goBack();
        } else {
            int row = popRowAt(e.y, listTop(focus, rows));
            if (row >= 0 && row < n) {
                focus = row;
                pick(row);
            }
        }
    } else {
        return false;
    }
    return true;
}

static void handleInput(const InputEvent &e)
{
    if (FIELD_DEBUG) {
        snprintf(fieldAction, sizeof(fieldAction), "input %d at %d,%d screen %u", (int)e.type, e.x, e.y,
                 (unsigned)screen);
        fieldActionMs = millis();
    }
    if (e.type == IN_HOLD) return setLocked(!screenLocked); // trackball held 1.5 s: lock / unlock
    if (screenLocked) return setMsg("locked: hold the trackball 1.5 s");
    if (wifiTrialMs) { // a network being tried: only cancelling
        if (e.type == IN_TAP || e.type == IN_LONG) wifiTrialCancel();
        return;
    }
    if (askKind) {
        if (e.type == IN_LEFT || e.type == IN_RIGHT || e.type == IN_UP || e.type == IN_DOWN) askYes = !askYes;
        else if (e.type == IN_SELECT) askAnswer(askYes);
        else if (e.type == IN_TAP || e.type == IN_LONG) { // a tap outside the buttons is No
            bool inRow = e.y >= ASK_BTN_Y - 4 && e.y < ASK_BTN_Y + ASK_BTN_H + 4;
            bool onYes = inRow && e.x >= ASK_YES_X && e.x < ASK_YES_X + ASK_BTN_W;
            bool onNo = inRow && e.x >= ASK_NO_X && e.x < ASK_NO_X + ASK_BTN_W;
            if (askKind == ASK_NEW_VERSION && !onYes && !onNo) return; // factory settings only on purpose
            askAnswer(onYes);
        }
        return;
    }
    if (mapdl_busy()) {
        if (e.type == IN_SELECT || e.type == IN_TAP || e.type == IN_LONG) mapDlStopAsk();
        return;
    }
    if (aboutOpen || shInfoOpen || wifiStatOpen) {
        aboutOpen = shInfoOpen = wifiStatOpen = false;
        return;
    }
    if (wifiOpen) {
        listInput(e, wifiFocus, wifiN, WIFI_ROWS, [](int i) { wifiPick(i); });
        return;
    }
    if (savedOpen) {
        listInput(e, savedFocus, nWifiSaved + 1, SAVED_ROWS, savedPick); // row 0: save this network
        return;
    }
    if (tzOpen) {
        if (e.type == IN_LEFT || e.type == IN_RIGHT) { // a page at a time
            tzFocus += e.type == IN_RIGHT ? TZ_ROWS : -TZ_ROWS;
            if (tzFocus < 0) tzFocus = 0;
            if (tzFocus >= TZ_ZONE_COUNT) tzFocus = TZ_ZONE_COUNT - 1;
        } else {
            listInput(e, tzFocus, TZ_ZONE_COUNT, TZ_ROWS, tzPick);
        }
        return;
    }
    if (presetOpen) {
        if ((e.type == IN_LEFT || e.type == IN_RIGHT) && !presetQuery[0] && nPlist) {
            int i = presetRows[presetFocus]; // without a search, row = preset index + 1
            presetFocus = 1 + presets_group_jump(plist, nPlist, i >= 0 ? i : 0, e.type == IN_RIGHT ? 1 : -1);
        } else {
            listInput(e, presetFocus, nPresetRows, PRESET_ROWS, presetPick);
        }
        return;
    }
    if (textEditing) { // typing: a touch on the screen leaves the text entry
        if (e.type == IN_TAP || e.type == IN_LONG) {
            textEditing = false;
            if (wifiPassOpen) wifiOpen = true; // the password box goes back to the networks found
            else setMsg("input cancelled");
            wifiPassOpen = false;
            wifiPickSsid[0] = 0;
        }
        return;
    }
    if (scanning) {
        if (e.type == IN_SELECT || e.type == IN_TAP) {
            scanFinish(false);
            setMsg("scan stopped");
        }
        return;
    }
    if (e.type == IN_TAP || e.type == IN_LONG) {
        if (e.y >= NAV_HIT_Y && screen != SCR_HOME) {
            if (e.x < NAV_HIT_W) return goBack();
            if (e.x >= 320 - NAV_HIT_W) return goHome();
        }
        if (e.y < 20 && e.x < 76 && screen != SCR_MAP) { // frequency in the status bar: type a new one
            startEdit(0);
            return;
        }
        if (screen == SCR_HOME) {
            for (int i = 0; i < HOME_BTNS; i++) {
                int x, y;
                homeRect(i, &x, &y);
                if (e.x >= x && e.x < x + HOME_W && e.y >= y && e.y < y + HOME_H) return homeOpen(i);
            }
        } else if (screen == SCR_NEARBY) {
            return nearInput(e);
        } else if (screen == SCR_SETTINGS) {
            if (tabHit(e.y)) return setTabGo(e.x / 80);
            int top = SET_Y0 - 1, r = setTop + (e.y - top) / SET_ROW_H;
            if (e.y >= top && e.y < top + SET_VISIBLE * SET_ROW_H && r < SET_TAB_N[setTab])
                settingsAction(SET_TAB_ITEMS[setTab][r]);
        } else if (screen == SCR_MAP && qrMode) {
            return qrNext();
        } else if (screen == SCR_MAP && !mapOk && mapview_no_tiles() && mapDlButtonHit(e)) {
            return mapDlAsk();
        } else if (screen == SCR_MAP && e.x < QR_BTN_X + MAP_BTN + 6 && e.y < QR_BTN_Y + MAP_BTN + 6) {
            return qrNext();
        } else if (screen == SCR_MAP && mapOk && e.x >= MAP_BTN_X - 6) {
            for (int i = 0; i < 2; i++) {
                int y = MAP_BTN_Y + i * (MAP_BTN + 6);
                if (e.y >= y - 4 && e.y < y + MAP_BTN + 4) {
                    mapChangeMs = millis();
                    return mapview_zoom(i == 0 ? 1 : -1);
                }
            }
        }
        return;
    }
    int dx = e.type == IN_LEFT ? -1 : e.type == IN_RIGHT ? 1 : 0;
    int dy = e.type == IN_UP ? -1 : e.type == IN_DOWN ? 1 : 0;
    switch (screen) {
    case SCR_HOME:
        if (e.type == IN_SELECT) return homeOpen(homeFocus);
        homeFocus = ((homeFocus / HOME_COLS + dy + 2) % 2) * HOME_COLS + (homeFocus % HOME_COLS + dx + HOME_COLS) % HOME_COLS;
        return;
    case SCR_NEARBY:
        return nearInput(e);
    case SCR_SETTINGS:
        if (e.type == IN_SELECT) return settingsAction(SET_TAB_ITEMS[setTab][setFocus]);
        if (dx) return setTabGo(setTab + dx);
        setFocus += dy;
        if (setFocus < 0) setFocus = 0;
        if (setFocus >= SET_TAB_N[setTab]) setFocus = SET_TAB_N[setTab] - 1;
        return;
    case SCR_MAP:
        if (qrMode) {
            if (e.type == IN_SELECT || dx) qrNext();
            return;
        }
        if (!mapOk) {
            if (e.type == IN_SELECT && mapview_no_tiles()) mapDlAsk(); // the download button
            return;
        }
        if (e.type == IN_SELECT) {
            mapChangeMs = millis();
            return mapview_cycle_center();
        }
        return mapview_pan(dx * 40, dy * 40);
    case SCR_HUNT:
    case SCR_APPROACH:
    case SCR_DIAG:
        if (dy) changeFreq(-dy * 0.001); // ball up = frequency up
        return;
    default:
        return;
    }
}

// ---- Frame handling ----

// Weather model winds in bins (setting "Prediction winds"), when the profile is recent and near the sonde; rebuilt
// for the current time when a profile arrives and every 5 minutes.
#define MODEL_MAX_AGE_MS (3UL * 3600 * 1000)
#define MODEL_MAX_DIST_M 100000.0
static const WindProfile *modelProfile()
{
    static WindProfile *bins = nullptr; // PSRAM
    static uint32_t builtMs = 0, builtFor = 0;
    if (cfg.predWinds == NET_WINDS_SONDE || !netr || !netr->modelMs || !netr->model.ok) return nullptr;
    if (millis() - netr->modelMs > MODEL_MAX_AGE_MS ||
        geo_distance_m(netr->model.lat, netr->model.lon, track.lat, track.lon) > MODEL_MAX_DIST_M)
        return nullptr;
    if (!bins) bins = (WindProfile *)ps_malloc(sizeof(WindProfile));
    if (!bins) return nullptr;
    if (builtFor != netr->modelMs || millis() - builtMs > 300000UL) {
        if (!model_fill(&netr->model, nowUnix(), bins)) return nullptr;
        builtFor = netr->modelMs;
        builtMs = millis();
    }
    return bins;
}

// Records the wind at this altitude and, while descending, predicts the landing point. k: weight of the new
// vertical speed (radio: a frame a second; internet: a position a minute).
static void updatePrediction(float k = 0.2f)
{
    pred_add(&wind, track.alt, track.vH, track.vDir);
    vvEma = (1.0f - k) * vvEma + k * track.vV;
    if (vvEma > -1.5f) {
        pred.ok = false; // climbing, floating or already on the ground: the last position is the answer
        return;
    }
    double ground = predGround();
    float dir = track.vDir * DEG_TO_RAD;
    pred = pred_landing(&wind, track.lat, track.lon, track.alt, -vvEma, track.vH * cosf(dir), track.vH * sinf(dir),
                        ground, modelProfile());
}

// Burst = a real ascent followed by three frames falling faster than 3 m/s.
static void checkBurst()
{
    // In flight: ten frames in a row moving vertically faster than 3 m/s, or clearly up in the air.
    // A sonde lying on the ground never qualifies, GPS noise included.
    flightRun = fabsf(track.vV) > 3.0f ? flightRun + 1 : 0;
    if (flightRun >= 10 || track.alt > 3000.0) flightSeen = true;

    if (track.vV > 2.0f) {
        ascentFrames++;
        descentFrames = 0;
    } else if (track.vV < -3.0f) {
        descentFrames++;
    } else {
        descentFrames = 0;
    }
    if (!burstAnnounced && ascentFrames >= 5 && descentFrames >= 3) {
        burstAnnounced = true;
        setMsgf("BURST at about %.0f m", track.alt);
        if (cfg.vol) audio_pattern(2200, 100, 3, 120);
    }
}

// Another sonde (heard by radio or taken from SondeHub): nothing of the previous one may stay, not its winds,
// its prediction, its burst or its "really flying" mark (that one lets uploads through).
static void sondeChanged(float vV)
{
    ascentFrames = descentFrames = 0;
    burstAnnounced = false;
    flightRun = 0;
    flightSeen = false;
    nTrk = 0, trkGen++;
    pred_reset(&wind);
    pred.ok = false;
    vvEma = vV;
}

static void handleCapture(const CaptureResult &c)
{
    stats.sync++;
    Rs41Result res;
    bool isRs41 = c.type == ST_RS41;
    float afcUsed = afcActive() ? afc_tune_khz(&afc) : 0.0f, bwUsed = Sx1262::BW_KHZ[rxBwIdx()];
    bool ok = isRs41                ? decodeCapture(c, &res)
              : c.type == ST_DFM       ? decodeDfm(c, &res)
              : c.type == ST_IMET54    ? decodeImet54(c, &res)
                                       : decodeM10(c, &res);
    int f01 = -1, f10 = -1; // bits read 1 instead of 0 and the opposite, RS41 frames corrected
    if (ok && isRs41) afc_rs41_flips(capFrame, res.frameLen, c.p1, c.n1, c.invert, &f01, &f10);
    if (ok) {
        stats.eccOk++;
        lastOkMs = millis();
        if (!firstOkMs) firstOkMs = lastOkMs - tuneMs ? lastOkMs - tuneMs : 1; // bench: time to the first frame
        if (c.type < ST_COUNT && polInv[c.type] != (uint8_t)c.invert) { // remembered across restarts
            polInv[c.type] = c.invert;
            prefs.begin("rs41poc", false);
            prefs.putBytes("polinv", polInv, sizeof(polInv));
            cfgBakDirtyMs = millis() | 1;
            prefs.end();
        }
        if (isRs41) rs41_calib_update(&calib, &res);
        if (res.gpsValid && res.gpsCrcOk) {
            track.have = true;
            track.lat = res.lat;
            track.lon = res.lon;
            track.alt = res.alt;
            track.vH = (float)res.vH;
            track.vDir = (float)res.vDir;
            track.vV = (float)res.vV;
            track.sats = res.numSV;
            track.ms = millis();
            if (track.manual || strcmp(track.id, res.id) != 0) sondeChanged(track.vV);
            snprintf(track.id, sizeof(track.id), "%s", res.id);
            track.manual = track.restored = track.fromNet = false;
            track.unixT = res.unixTime;
            lostAnnounced = false;
            checkBurst();
            updatePrediction();
            trackPointAdd(track.lat, track.lon);
            if (millis() - lastPosSaveMs > LASTPOS_SAVE_MS) {
                lastPosSaveMs = millis();
                saveLastPos();
            }
        }
        // Every decoded frame is heard on every page at the frame volume: a soft tick, or a beep whose pitch
        // follows the signal (on the approach page always the tick: the meter there already gives the pitch).
        if (cfg.sound && screen != SCR_APPROACH) audio_frame_beep(audio_rssi_pitch(c.rssiSync), 40);
        else audio_tick();
        if (scanning && scanPhase == SCAN_TRY) scanFound(res);
    }
    if (res.gpsValid && res.gpsCrcOk) stats.gpsOk++;
    last = res;
    haveLast = true;
    lastRssi = c.rssiSync;

    float degC = -999;
    uint32_t txKhz = 0;
    int kt = -2, bt = -2, cd = -2; // -2 = not received yet, -1 = not set
    if (isRs41) {
        rs41_temperature(&calib, &res, &degC);
        rs41_calib_freq_khz(&calib, &txKhz);
        rs41_calib_kill_timer(&calib, &kt);
        rs41_calib_burst_timer(&calib, &bt);
        rs41_calib_countdown(&calib, &cd);
    }

    bool me = myFixOk();
    const GpsFix &g = nmea.fix;
    double dist = -1, brg = -1;
    if (me && res.gpsValid) {
        geo_dist_brg(g.lat, g.lon, res.lat, res.lon, &dist, &brg);
    }

    if (ok && res.frameCrcOk) {
        TrackRow row = {};
        row.utc = res.unixTime;
        row.frame = res.frameNb;
        row.hasPos = res.gpsValid && res.gpsCrcOk;
        row.lat = res.lat;
        row.lon = res.lon;
        row.alt = res.alt;
        row.vH = (float)res.vH;
        row.vDir = (float)res.vDir;
        row.vV = (float)res.vV;
        row.sats = res.numSV;
        row.rssi = c.rssiSync;
        row.battV = res.battV;
        row.hasTemp = degC > -900;
        row.tempC = degC;
        row.hasMe = me;
        row.myLat = g.lat;
        row.myLon = g.lon;
        row.myAlt = g.altM + g.geoidSepM;
        row.dist = dist;
        row.brg = brg;
        row.hasPred = pred.ok && row.hasPos;
        row.predLat = pred.lat;
        row.predLon = pred.lon;
        row.hasO3 = res.o3Valid;
        row.o3Mpa = res.o3Mpa;
        trackAppend(res.id, row);

        // SondeHub format for the uploads and the JSON log: every type, never the bench simulators (checked
        // again in uploader_push). The log keeps whole flights; the uploads only sondes in flight if so set.
        bool upNow = (cfg.shUpload || cfg.aprsUp) && (!cfg.shFlightOnly || flightSeen);
        bool blocked = sh_serial_blocked(res.id);
        if ((upNow || cfg.shLog || psActive()) && row.hasPos && (!blocked || PRED_SERVER_ALLOW_HTTP)) {
            ShFrame f = {};
            f.type = c.type;
            snprintf(f.serial, sizeof(f.serial), "%s", res.id);
            snprintf(f.model, sizeof(f.model), "%s", res.model);
            uint32_t rxNow = nowUnix();
            if (isRs41) { // raw GPS time, as SondeHub wants it, and the frame counter
                f.timeUnix = row.utc ? row.utc + GPS_UTC_LEAP_S : 0;
                f.timeMs = (uint16_t)(res.gpsTowMs % 1000);
                f.timeGps = true;
                f.frame = res.frameNb;
            } else if (c.type == ST_IMET54) { // time of day only: the date from our clock
                f.timeUnix = sh_day_time(rxNow, imetSecOfDay);
                f.timeGps = true;
                f.frame = f.timeUnix;
            } else { // DFM, M10/M20: UTC; no unique frame counter, so the time (SondeHub rule)
                f.timeUnix = f.frame = row.utc;
            }
            f.rxUnix = rxNow ? rxNow : row.utc;
            f.lat = res.lat;
            f.lon = res.lon;
            f.alt = res.alt;
            f.velH = (float)res.vH;
            f.velV = (float)res.vV;
            f.heading = (float)res.vDir;
            f.sats = res.numSV;
            f.batt = res.battV;
            f.hasTemp = row.hasTemp;
            f.temp = degC;
            rs41_calib_type(&calib, f.subtype);
            f.burstTimer = bt >= 0 ? bt : -1;
            f.txKhz = txKhz;
            f.freqMhz = (float)cfg.freq;
            f.rssi = c.rssiSync;
            f.hasUploaderPos = posTo(POS_SH) && me && fixStable();
            f.upLat = g.lat;
            f.upLon = g.lon;
            f.upAlt = g.altM + g.geoidSepM;
#if PRED_SERVER
            if (f.timeUnix && cfg.psOn) predsrv_push(f); // simulators: only a test build to its mock takes them
#endif
            if (blocked) f.timeUnix = 0; // nowhere else
            if (f.timeUnix && upNow && cfg.shUpload) uploader_push(f);
            if (f.timeUnix && upNow && cfg.aprsUp) uploader_aprs_push(f);
            if (f.timeUnix && cfg.shLog) { // own position only when shared everywhere ("all")
                f.hasUploaderPos = cfg.sharePos == POS_ALL && me && fixStable();
                shLogWrite(f);
            }
        }
    }

    char b[512];
    snprintf(b, sizeof(b),
             "%lu,%s,%.3f,%.1f,%s,rssi=%.1f,ecc=%d/%d,era=%d,len=%d,id=%s,fn=%u,crcF=%d,crcG=%d,gps=%d,"
             "lat=%.6f,lon=%.6f,alt=%.1f,vH=%.1f,vV=%.1f,sats=%u,"
             "derr=%04x,batt=%.1f,T=%.1f,cal=%d,txkhz=%lu,kt=%d,bt=%d,cd=%d,utc=%lu,sacc=%u,pdop=%u,"
             "myfix=%d,mylat=%.6f,mylon=%.6f,myalt=%.0f,mysats=%u,mykmh=%.1f,mycrs=%.0f,dist=%.0f,brg=%.0f",
             (unsigned long)c.tSync, !isRs41 ? res.model : c.n1 > CAP_P1_LEN ? "F FULL" : "A 255+ERA", cfg.freq, Sx1262::BW_KHZ[cfg.bwIdx],
             c.invert ? "INV" : "NOR", c.rssiSync, res.ecc1, res.ecc2, res.nEra, res.frameLen,
             res.id[0] ? res.id : "-", res.frameNb, res.frameCrcOk, res.gpsCrcOk, res.gpsValid, res.lat, res.lon,
             res.alt, res.vH, res.vV, res.numSV, c.devErrors, res.battV, degC, calib.nHave, (unsigned long)txKhz, kt, bt, cd,
             (unsigned long)res.unixTime, res.sAcc, res.pDOP,
             me, me ? g.lat : 0.0, me ? g.lon : 0.0, me ? g.altM + g.geoidSepM : 0.0f, g.sats, me ? g.speedKmh : 0.0f,
             me ? g.courseDeg : 0.0f, dist, brg);
    if (res.xdata) {
        size_t k = strlen(b);
        snprintf(b + k, sizeof(b) - k, ",xd=%s,o3=%.3f", res.xdataStr, res.o3Valid ? res.o3Mpa : -1.0f);
    }
    if (isRs41) { // receiver as it was for this frame, and the error sides (frequency correction, bench)
        size_t k = strlen(b);
        snprintf(b + k, sizeof(b) - k, ",afc=%.1f,rbw=%.1f,f01=%d,f10=%d,sync=%u,pre=%u", afcUsed, bwUsed, f01, f10,
                 cap.rs41SyncBytes() * 8u, (unsigned)cap.rs41Preamble());
    }
    logLine(logPath, b);

    if (cfg.rawLog) {
        // Same layout as earlier versions (mode field 0 = A) so old analysis scripts still work.
        static char r[32 + 2 * CAP_MAX_LEN];
        int k = snprintf(r, sizeof(r), "%lu,0,%d,P1,", (unsigned long)c.tSync, c.invert ? 1 : 0);
        cfgtext_hex(r + k, c.p1, c.n1 < CAP_MAX_LEN ? c.n1 : CAP_MAX_LEN);
        logLine(rawPath, r);
    }
    if (f01 >= 0) {
        int ecc = (res.ecc1 > 0 ? res.ecc1 : 0) + (res.ecc2 > 0 ? res.ecc2 : 0);
        if (afcActive()) {
            if (afc_frame(&afc, f01, f10, ecc)) afcRetune();
        } else {
            afc.lastF01 = f01, afc.lastF10 = f10, afc.lastErr = ecc;
        }
    }
}

static uint32_t lastKeys = 0;

// Keys from the debug console (USB or Wi-Fi) are queued and handled here, exactly like the keyboard.
static char injQ[64];
static uint8_t injHead = 0, injTail = 0;

static void injectKey(char k)
{
    uint8_t n = (injHead + 1) % sizeof(injQ);
    if (n == injTail) return; // full: drop
    injQ[injHead] = k;
    injHead = n;
}

// Every key goes to the log ring (not to the SD): /log shows what arrived, on which screen.
static void keyIn(char k, const char *src)
{
    char b[80];
    if (editSecret() && k >= 0x20 && k < 0x7F) // a character of a password or token: not even its code
        snprintf(b, sizeof(b), "# key t=%lu %s '*' screen=%u edit=%d", (unsigned long)millis(), src, (unsigned)screen,
                 textEditing);
    else
        snprintf(b, sizeof(b), "# key t=%lu %s 0x%02x '%c' screen=%u edit=%d", (unsigned long)millis(), src, (uint8_t)k,
                 k >= 0x20 && k < 0x7F ? k : '?', (unsigned)screen, textEditing);
    logRemember(b);
    lastInputMs = millis();
    // On a dimmed screen the first key of the keyboard only wakes it (no command typed in the dark).
    if (wakeScreen() && !strcmp(src, "kb")) return;
    handleKey(k);
}

static bool pollKeys()
{
    bool any = false;
    if (kbOk) {
        for (char k = readKey(); k; k = readKey()) {
            keyIn(k, "kb");
            any = true;
        }
    }
    while (injTail != injHead) {
        keyIn(injQ[injTail], "dbg");
        injTail = (injTail + 1) % sizeof(injQ);
        any = true;
    }
    // Trackball and touch (real or injected by the debug server).
    InputEvent e;
    while (input_poll(e)) {
        static const char *const N[] = {"none", "up", "down", "left", "right", "select", "tap", "long", "hold"};
        char b[80];
        snprintf(b, sizeof(b), "# input t=%lu %s x=%d y=%d screen=%u", (unsigned long)millis(), N[e.type], e.x, e.y,
                 (unsigned)screen);
        logRemember(b);
        any = true;
        lastInputMs = millis();
        if (wakeScreen() && e.type != IN_HOLD) continue; // the first touch or move only wakes the screen
        handleInput(e);
    }
    return any;
}

// ---- USB debug console: a PC can read the state, take screenshots and press keys ----
// Protocol in tools/tdeck_console.py. Commands are handled only between frames.

static char conBuf[128];
static int conLen = 0;

static const char *const WS_STATE_NAME[] = {"off", "wait", "connecting", "open", "subscribed"}; // NET_WS_*

void statusText(Print &o)
{
    const GpsFix &g = nmea.fix;
    UploaderStatus st;
    uploader_status(&st);
    char m[64];
    mapview_stats(m, sizeof(m));
    o.printf("STATUS fw=%s screen=%u scanning=%d editing=%d freq=%.3f radio=%d sd=%d sd_dir=%s kb=%d locked=%d autolock_s=%u\n",
             FW_NAME, (unsigned)screen, scanning, textEditing, cfg.freq, radioOk, sdOk, sdDir, kbOk, screenLocked,
             AUTOLOCK_S[cfg.autoLock]);
    {
        MapDlInfo md;
        mapdl_info(&md);
        o.printf("STATUS mapdl state=%s got=%lu total=%lu files=%lu/%lu s=%lu last=%s\n", mapdl_state_name(md.state),
                 (unsigned long)md.got, (unsigned long)md.total, (unsigned long)md.files, (unsigned long)md.filesTotal,
                 (unsigned long)md.elapsedS, mapDlLast[0] ? mapDlLast : "-");
    }
    {
        UploaderStatus ws;
        uploader_status(&ws);
        o.printf("STATUS wifitrial on=%d age_s=%lu down=%d joined_this=%d\n", wifiTrialMs != 0,
                 wifiTrialMs ? (unsigned long)((millis() - wifiTrialMs) / 1000) : 0UL, wifiTrialDown,
                 ws.wifiConnected && !strcmp(ws.ssid, cfg.ssid));
    }
    o.printf("STATUS slow");
    for (const SlowStep &ss : slowSteps)
        if (ss.ms) o.printf(" %s=%lums@%lus", ss.name, (unsigned long)ss.ms, (unsigned long)((millis() - ss.atMs) / 1000));
    o.printf("\n");
    char pol[ST_COUNT + 1]; // polarity remembered per type, in SondeType order (AUTO RS41 DFM M10 iMet54)
    for (int t = 0; t < ST_COUNT; t++) pol[t] = polInv[t] ? '1' : '0';
    pol[ST_COUNT] = 0;
    o.printf("STATUS type set=%s rx=%s rotates=%d presets=%d inv=%d ainv=%d polinv=%s bw=%.1f\n", sonde_type_name(cfg.stype),
             sonde_type_name(rxType), typeRotates(), nPlist, cfg.invert, cfg.autoInvert, pol, Sx1262::BW_KHZ[cfg.bwIdx]);
    o.printf("STATUS lock sync=%u pre=%u afc=%u sign=%d off_khz=%.1f tune_khz=%.1f narrow=%d rbw=%.1f bwsearch=%.1f "
             "bwlock=%.1f moves=%lu f01=%d f10=%d ecc=%d\n",
             cap.rs41SyncBytes() * 8u, (unsigned)cap.rs41Preamble(), (unsigned)afc.cfg.mode, afc.cfg.sign, afc.offKhz,
             afcActive() ? afc_tune_khz(&afc) : 0.0f, afc.narrow, Sx1262::BW_KHZ[rxBwIdx()], Sx1262::BW_KHZ[afcBwSearch],
             Sx1262::BW_KHZ[afcBwLock], (unsigned long)afc.moves, afc.lastF01, afc.lastF10, afc.lastErr);
    o.printf("STATUS full on=%d full320=%lu full518=%lu cut=%lu short=%lu last_len=%d\n", cap.fullFrames(),
             (unsigned long)cap.nFull320, (unsigned long)cap.nFull518, (unsigned long)cap.nCut,
             (unsigned long)cap.nShort, capRes.n1);
    o.printf("STATUS frames sync=%lu ok=%lu last_rssi=%.1f idle_rssi=%.1f last_ok_age=%lus id=%s fn=%u first_ms=%lu\n",
                  (unsigned long)stats.sync, (unsigned long)stats.eccOk, lastRssi, rssiIdle,
                  (unsigned long)((millis() - lastOkMs) / 1000), haveLast ? last.id : "-", haveLast ? last.frameNb : 0,
                  (unsigned long)firstOkMs);
    o.printf("STATUS sonde have=%d manual=%d restored=%d lat=%.5f lon=%.5f alt=%.0f vV=%.1f vH=%.1f sats=%u "
                  "age=%lus flight=%d cal=%d\n",
                  track.have, track.manual, track.restored, track.lat, track.lon, track.alt, track.vV, track.vH,
                  track.sats, (unsigned long)((millis() - track.ms) / 1000), flightSeen, calib.nHave);
    o.printf("STATUS gps seen=%d fix=%d baud=%lu model=%s found=%lu saved=%ld bbr=%ld flash=%ld step=%u rounds=%u "
                  "autoreset=%d sats=%u lat=%.5f lon=%.5f kmh=%.1f good=%lu bad=%lu\n", gpsSeen,
                  myFixOk(), (unsigned long)gpsBaud, gps_model_name(gpsModel), (unsigned long)gpsFoundBaud,
                  (long)gpsSavedBaud, (long)gpsBbrBaud, (long)gpsFlashBaud, gpsStep, gpsSearch.rounds(), gpsAutoReset, g.sats, g.lat, g.lon, g.speedKmh, (unsigned long)nmea.good,
                  (unsigned long)nmea.bad);
    o.printf("STATUS map ok=%d error=%s zoom=%d tile_zoom_max=%d centre=%s %s\n", mapOk, mapview_error(),
                  mapview_zoom_level(), mapview_tile_zoom_max(), mapview_center_name(), m);
    {
        double bl, bn;
        int be;
        bool bsh = false, bok = bestPred(&bl, &bn, &be, &bsh);
        o.printf("STATUS pred ok=%d lat=%.5f lon=%.5f time=%.0fs wind=%d%% nav_pred=%d source=%s winds=%s model=%d "
                 "model_age=%lds n_wind=%lu n_elev=%lu dem=%.0f ground=%.0f net_pred=%d from_net=%d\n",
                 pred.ok, pred.lat, pred.lon, pred.timeS, pred.coveragePct, navPred,
                 !bok ? "-" : predSrc == PSRC_SRV ? "srv" : bsh ? "sh" : predSrc == PSRC_MODEL ? "model" : "own",
                 PRED_WINDS_NAME[cfg.predWinds], pred.model,
                 netr->modelMs ? (long)((millis() - netr->modelMs) / 1000) : -1L,
                 (unsigned long)netr->perKind[NET_Q_WIND], (unsigned long)netr->perKind[NET_Q_ELEV],
                 netr->haveDem ? netr->demM : -1.0f, predGround(), cfg.netPred, track.fromNet);
    }
#if PRED_SERVER
    {
        char ps[320];
        predsrv_status(ps, sizeof(ps));
        o.printf("STATUS %s nav_srv=%d\n", ps, navSrv);
    }
#endif
    char fiWord[APRS_COMMENT_MAX]; // shReplyWord has one buffer: the aprs.fi text gets its own
    snprintf(fiWord, sizeof(fiWord), "%s", cfg.aprsFiCmt && aprsFiText[0] ? aprsFiText : "-");
    for (char *p = fiWord; *p; p++)
        if (*p == ' ') *p = '_';
    o.printf("STATUS wifi on=%d connected=%d ip=%s net_ok_s=%d net_fails=%lu net_resets=%lu drops=%lu reason=%d rssi_lost=%d joins=%lu debug=%d upload=%d target=%s sent=%lu failed=%lu http=%d "
             "station=%d mobile=%d every_s=%lu station_sent=%lu station_http=%d aprs=%d aprs_conn=%d aprs_ok=%d "
             "aprs_sent=%lu aprs_beacons=%lu icon=/%c sh_reply_code=%d sh_reply=%s aprsfi=%d aprsfi_conn=%d "
             "aprsfi_ok=%d aprsfi_beacons=%lu aprsfi_text=%s\n",
             st.wifiOn, st.wifiConnected, st.ip, st.netOkS, (unsigned long)st.netFails, (unsigned long)st.netResets, (unsigned long)st.wifiDrops, st.wifiReason, st.wifiRssi, (unsigned long)st.wifiJoins, cfg.dbgServer, cfg.shUpload, uploader_target(), (unsigned long)st.sent,
             (unsigned long)st.failed, st.lastHttp, cfg.sharePos, cfg.shMobile,
             cfg.shMobile ? (unsigned long)STA_MOB_S[cfg.staMob] : STA_FIX_MIN[cfg.staFix] * 60UL,
             (unsigned long)st.stationSent, st.stationHttp, cfg.aprsUp, st.aprsConnected, st.aprsVerified,
             (unsigned long)st.aprsSent, (unsigned long)st.aprsBeacons,
             cfg.shMobile ? APRS_MOBILE_SYM[cfg.mobIcon] : APRS_SYM_FIXED, st.shReplyCode, shReplyWord(st.shReply),
             cfg.aprsFi, st.fiConnected, st.fiVerified, (unsigned long)st.fiBeacons,
             fiWord);
    o.printf("STATUS kb reads=%lu nobyte=%lu zero=%lu keys=%lu last_read_age=%lums max_gap=%lums\n",
             (unsigned long)kbReads, (unsigned long)kbNoByte, (unsigned long)kbZero, (unsigned long)kbKeys,
             (unsigned long)(millis() - kbLastReadMs), (unsigned long)kbMaxGapMs);
    uint32_t tl, ta, tc;
    mapview_timing(&tl, &ta, &tc);
    uint32_t tto;
    const char *bad = mapview_last_bad(&tto);
    o.printf("STATUS sd hz=%lu tiles_loaded=%lu tile_ms_last=%lu tile_ms_avg=%lu tiles_timed_out=%lu last_bad=%s\n",
             (unsigned long)sdHz, (unsigned long)tc, (unsigned long)tl, (unsigned long)ta, (unsigned long)tto,
             bad[0] ? bad : "-");
    BleStatus bs;
    ble_status(&bs);
    o.printf("STATUS apps mode=%u ble=%d name=%s connected=%d subscribed=%d mtu=%u lines=%lu bytes_in=%lu "
             "rdz_client=%d rdz_lines=%lu\n",
             (unsigned)cfg.apps, bs.running, bs.name, bs.connected, bs.subscribed, (unsigned)bs.mtu,
             (unsigned long)bs.linesSent, (unsigned long)bs.bytesIn, rdz_link_client(), (unsigned long)rdz_link_lines());
    o.printf("STATUS gpsdb restored=%u saved=%u entries=%d saved_age_s=%lu collecting=%d\n",
             (unsigned)gpsdbRestoredBytes, (unsigned)gpsdbSavedBytes, gpsdbEntries,
             gpsdbSavedMs ? (unsigned long)((millis() - gpsdbSavedMs) / 1000) : 0UL, gpsdbCollecting);
    o.printf("STATUS gnss fixtype=%u pdop=%.1f utc=%lu inview=%u/%u/%u/%u/%u gsv_groups=%lu first_fix_s=%lu "
             "aid=%s aid_s=%lu net=%d net_time=%d saved_pos=%d good_fix_s=%lu stable=%d\n",
             g.fixType, g.pdop, (unsigned long)g.utc, nmea.nSv[0], nmea.nSv[1], nmea.nSv[2], nmea.nSv[3], nmea.nSv[4],
             (unsigned long)nmea.gsvGroups, (unsigned long)(firstFixMs / 1000), aidSent ? aidText : "-",
             (unsigned long)(aidMs / 1000), cfg.net, netTimeOk(), myPosSaved,
             fixGoodSince ? (unsigned long)((millis() - fixGoodSince) / 1000) : 0UL, fixStable());
    o.printf("STATUS sondehub follow=%s sondes=%d sondes_age=%lus pred=%d pred_land=%.5f,%.5f http=%d req=%lu fail=%lu "
             "track_net=%d radio_sh_m=%.0f fast=%d stale=%d n_sondes=%lu n_landed=%lu n_summary=%lu n_sites=%lu "
             "n_tawhiri=%lu tawhiri_denied=%d live=%d ws=%s ws_msgs=%lu ws_age=%lds ws_fails=%lu launch_h=%lu launches=%d json_log=%d json_lines=%lu near_km=%u landed_km=%u\n",
             followId(), netr->nSondes, netr->sondesMs ? (unsigned long)((millis() - netr->sondesMs) / 1000) : 0UL, shPredOk(),
             netr->pred.landLat, netr->pred.landLon, netr->lastHttp, (unsigned long)netr->requests, (unsigned long)netr->failures,
             track.fromNet, shDiffM, sondesFast, followStale, (unsigned long)netr->perKind[NET_Q_SONDES],
             (unsigned long)netr->perKind[NET_Q_LANDED],
             (unsigned long)netr->perKind[NET_Q_SUMMARY], (unsigned long)netr->perKind[NET_Q_SITES],
             (unsigned long)netr->perKind[NET_Q_TAWHIRI], netr->tawhiriDenied, cfg.shLive, WS_STATE_NAME[netr->wsState],
             (unsigned long)netr->wsMsgs, netr->wsMsgs ? (long)((millis() - netr->predMs) / 1000) : -1L,
             (unsigned long)netr->wsFails,
             (unsigned long)(LAUNCH_H_S[cfg.launchH] / 3600), netr->nLaunch,
             cfg.shLog, (unsigned long)shLogLines, RADIUS_KM[cfg.nearR], RADIUS_KM[cfg.landR]);
    InputStats is;
    input_stats(&is);
    o.printf("STATUS input touch_addr=0x%02x probes=%lu probe_ms=%lu touch=%d steps=%lu/%lu/%lu/%lu clicks=%lu taps=%lu longs=%lu last=%d,%d "
             "raw=%d,%d nav_depth=%d touch_power_cycle=%d tb_step=%u\n",
             is.touchAddr, (unsigned long)is.touchProbes, (unsigned long)is.probeMs, cfg.touch, (unsigned long)is.steps[0], (unsigned long)is.steps[1],
             (unsigned long)is.steps[2], (unsigned long)is.steps[3], (unsigned long)is.clicks, (unsigned long)is.taps,
             (unsigned long)is.longs, is.lastX, is.lastY, is.lastRawX, is.lastRawY, navDepth, is.powerCycled, is.tbStep);
    o.printf("STATUS lcd pushes=%lu held=%lu same=%lu sum_us=%lu last_us=%lu max_us=%lu last_age=%lums\n",
             (unsigned long)pushCount, (unsigned long)pushHeld, (unsigned long)pushSame, (unsigned long)sumUs,
             (unsigned long)pushLastUs, (unsigned long)pushMaxUs,
             (unsigned long)(millis() - pushLastMs));
    o.printf("STATUS lastrun %s\n", lastRunNote[0] ? lastRunNote : "clean");
    o.printf("STATUS cfgbak file=%d written_s=%ld ver_prev=%s asked=%d nvs_had=%d backup=%d unlisted=%s\n",
             sdOk && SD.exists(settingsPath), cfgBakWrittenMs ? (long)((millis() - cfgBakWrittenMs) / 1000) : -1L,
             verPrev[0] ? verPrev : "-", verPending, nvsHadSettings, backupHave(), cfgUnlisted[0] ? cfgUnlisted : "-");
    o.printf("STATUS mem heap=%u heap_min=%u heap_block=%u psram=%u stack_free=%u/%u/%u uptime=%lus message=%s\n",
             (unsigned)ESP.getFreeHeap(), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram(),
             (unsigned)uxTaskGetStackHighWaterMark(nullptr), (unsigned)uploader_stack_free(), (unsigned)netsvc_stack_free(), (unsigned long)(millis() / 1000), msgActive() ? uiMsg : "");
    o.println("STATUS END");
}

static void conStatus()
{
    statusText(Serial);
}

// Screenshot from the canvas, which is exactly what the display shows (big-endian RGB565).
static void conShot()
{
    static uint8_t line[320 * 2];
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.setTxTimeoutMs(500); // the host is reading: wait for it instead of dropping data
#endif
    Serial.printf("SHOT %d %d BE565\n", gfx.width(), gfx.height());
    for (int y = 0; y < gfx.height(); y++) {
        esp_task_wdt_reset(); // a slow USB host takes up to 500 ms a row
        for (int x = 0; x < gfx.width(); x++) {
            uint16_t v = gfx.readPixel(x, y);
            line[2 * x] = v >> 8;
            line[2 * x + 1] = v & 0xFF;
        }
        Serial.write(line, gfx.width() * 2);
    }
    Serial.print("\nSHOT END\n");
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.setTxTimeoutMs(0);
#endif
}

// An injected key or touch (debug console, web): handled at once, then one redraw.
void inputNow()
{
    pollKeys();
    drawUi();
    lastUi = millis();
}

// Same path as the keyboard: queued, handled by pollKeys, then one redraw.
void conKey(char k)
{
    injectKey(k);
    inputNow();
}

// "enter", "bksp", "esc", "space", "tab", or a byte value: "0x1b", "27".
int keyByName(const char *n)
{
    if (!strcmp(n, "enter")) return '\r';
    if (!strcmp(n, "bksp")) return 0x08;
    if (!strcmp(n, "esc")) return 0x1B;
    if (!strcmp(n, "space")) return ' ';
    if (!strcmp(n, "tab")) return '\t';
    char *end;
    long v = strtol(n, &end, 0);
    if (*n && !*end && v > 0 && v < 256) return (int)v;
    return -1;
}

static void conCommand(char *cmd)
{
    while (*cmd == ' ') cmd++;
    if (!strcmp(cmd, "status")) {
        conStatus();
    } else if (!strcmp(cmd, "shot")) {
        conShot();
    } else if (!strncmp(cmd, "key ", 4)) {
        for (char *c = cmd + 4; *c; c++) conKey(*c);
        Serial.println("OK");
    } else if (!strncmp(cmd, "code ", 5) && keyByName(cmd + 5) > 0) {
        conKey((char)keyByName(cmd + 5));
        Serial.println("OK");
    } else if (keyByName(cmd) > 0 && !isdigit((unsigned char)cmd[0])) {
        conKey((char)keyByName(cmd));
        Serial.println("OK");
    } else {
        Serial.println("commands: status, shot, key <chars>, enter, bksp, esc, space, tab, code <byte>");
    }
}

static void pollConsole()
{
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r' || c == '\n') {
            if (conLen) {
                conBuf[conLen] = 0;
                conLen = 0;
                conCommand(conBuf);
            }
        } else if (conLen < (int)sizeof(conBuf) - 1) {
            conBuf[conLen++] = c;
        }
    }
}

// ---- SondeHub, read only: sondes nearby, the followed sonde without radio, its predicted landing ----

#define RF_FRESH_MS 10000 // radio frames younger than this always win over internet data

// Serial we follow: picked in the Nearby list, else the sonde being received (or the last one).
// Sonde whose SondeHub data is asked for: the one picked in Nearby, else the one the radio heard since the start.
// A sonde restored after a restart is followed only if its last position is recent (a restart mid-hunt);
// one picked up yesterday stays on the map and the compass without asking SondeHub anything.
#define FOLLOW_RESTORED_S (3UL * 3600)
static const char *followIdAny();

// The sonde SondeHub is asked about: never a bench simulator (no requests for fake serials).
const char *followId()
{
    const char *id = followIdAny();
    return sh_serial_blocked(id) ? "" : id;
}

static const char *followIdAny()
{
    if (followSerial[0]) return followSerial;
    if (track.have && !track.manual && track.id[0]) {
        if (!track.restored) return track.id;
        uint32_t now = nowUnix();
        return now && track.unixT && now - track.unixT < FOLLOW_RESTORED_S ? track.id : "";
    }
    return haveLast ? last.id : "";
}

// SondeHub prediction kept in flash (namespace rs41shp): the last one received survives a restart and the
// loss of internet. The live answer wins when it is for the same sonde.
static ShPrediction savedShPred = {};

static void saveShPred(const ShPrediction &p)
{
    savedShPred = p;
    prefs.begin("rs41shp", false);
    prefs.putBytes("p", &p, sizeof(p));
    prefs.end();
}

static void loadShPred()
{
    prefs.begin("rs41shp", true);
    if (prefs.getBytesLength("p") == sizeof(ShPrediction)) prefs.getBytes("p", &savedShPred, sizeof(savedShPred));
    prefs.end();
}

// The prediction to use for the followed sonde: live from SondeHub, else the saved one; null if none.
const ShPrediction *shPred()
{
    const char *id = followId();
    if (!id[0]) return nullptr;
    if (netr && netr->pred.ok && !strcmp(netr->pred.vehicle, id)) return &netr->pred;
    if (savedShPred.ok && !strcmp(savedShPred.vehicle, id)) return &savedShPred;
    return nullptr;
}

static uint32_t nowUnix();

bool shPredOk()
{
    const ShPrediction *p = shPred();
    if (!p) return false;
    // SondeHub keeps the last prediction of old flights: ignore it
    // once its landing time is more than 6 hours ago. Without any clock it cannot be checked: not used.
    uint32_t now = nowUnix();
    return now && (long)p->landTime > (long)now - 6L * 3600;
}

// Landing point to navigate to: the T-Deck's own prediction first, else SondeHub's.
// Ground level, ellipsoidal like the sonde's altitude: the terrain at the landing point (Open-Meteo, asked with the
// model's winds, plus the geoid separation of the own fix), else the own altitude, else sea level.
static double predGround()
{
    double sep = myFixOk() ? nmea.fix.geoidSepM : 0.0;
    if (cfg.predWinds != NET_WINDS_SONDE && netr && netr->haveDem && pred.ok && pred.model &&
        geo_distance_m(netr->demLat, netr->demLon, pred.lat, pred.lon) < 3000.0)
        return netr->demM + sep;
    return myFixOk() ? nmea.fix.altM + nmea.fix.geoidSepM : 0.0;
}

// Own prediction when it can be trusted (pred_prefer_own), else SondeHub's, else the own one anyway.
// Landing point to steer to. Above 2500 m from the ground a fresh point of the prediction server (when
// built in) wins, as it knows the low winds; below, the T-Deck's own (pred_prefer_own), then the server's,
// then SondeHub's. The n key can pin the server's point. Setting "Prediction winds": with the weather model below
// the sonde the own point always wins (20/12/2026, 16 flights: 0.55 km median error against 3.2 km without it);
// "SondeHub" puts SondeHub's point before the own one.

static uint32_t loopSeq = 0; // loop passes: bestPred keeps its answer within one pass
static bool bestPredCalc(double *lat, double *lon, int *etaS, bool *fromSh);

bool bestPred(double *lat, double *lon, int *etaS, bool *fromSh)
{
    static struct {
        uint32_t seq, trackMs, net, srv;
        bool predOk, nav, navS, manual;
        bool ok, sh;
        double lat, lon;
        int eta;
        uint8_t src;
    } c = {};
    uint32_t srv = 0;
#if PRED_SERVER
    srv = psRes.seq;
#endif
    bool same = c.seq == loopSeq && c.trackMs == track.ms && c.net == netSeen && c.srv == srv && c.predOk == pred.ok &&
                c.nav == navPred && c.navS == navSrv && c.manual == track.manual;
    if (!same) {
        c.ok = bestPredCalc(&c.lat, &c.lon, &c.eta, &c.sh);
        c.src = predSrc;
        c.seq = loopSeq, c.trackMs = track.ms, c.net = netSeen, c.srv = srv, c.predOk = pred.ok;
        c.nav = navPred, c.navS = navSrv, c.manual = track.manual;
    }
    predSrc = c.src;
    *lat = c.lat, *lon = c.lon, *etaS = c.eta, *fromSh = c.sh;
    return c.ok;
}

static bool bestPredCalc(double *lat, double *lon, int *etaS, bool *fromSh)
{
    const ShPrediction *sp = shPred();
    bool shOk = shPredOk() && !sp->landed;
    bool srvOk = psPredOk();
    // from internet positions: only when neither SondeHub nor the prediction server has a point
    bool own = pred.ok && !track.manual && !(track.fromNet && (!cfg.netPred || shOk || srvOk));
    *fromSh = false;
    predSrc = PSRC_NONE;
    if (srvOk && (navSrv || track.alt - predGround() >= PRED_OWN_BELOW_M)) {
        predSrc = PSRC_SRV;
        return srvPoint(lat, lon, etaS);
    }
    bool shFirst = shOk && cfg.predWinds == NET_WINDS_SH;
    if (own && !shFirst && (pred.model || !shOk || pred_prefer_own(pred.coveragePct, track.alt - predGround()))) {
        *lat = pred.lat;
        *lon = pred.lon;
        *etaS = (int)pred.timeS;
        predSrc = pred.model ? PSRC_MODEL : PSRC_OWN;
        return true;
    }
    if (srvOk && !shFirst) {
        predSrc = PSRC_SRV;
        return srvPoint(lat, lon, etaS);
    }
    if (shOk) {
        *lat = sp->landLat;
        *lon = sp->landLon;
        long eta = (long)sp->landTime - (long)nowUnix();
        *etaS = eta > 0 ? (int)eta : 0;
        *fromSh = true;
        predSrc = PSRC_SH;
        return true;
    }
    return false;
}

// ---- Prediction server link (built only with PRED_SERVER) ----
#if PRED_SERVER
static bool psActive() { return cfg.psOn; }

// Sonde followed, for the server: bench simulators too, but only in the test build pointed at the PC mock.
static const char *psFollowId()
{
    return PRED_SERVER_ALLOW_HTTP && !strncmp(cfg.psUrl, "http://", 7) ? followIdAny() : followId();
}

// The server's point is used for the sonde followed, while fresh (2 min).
bool psPredOk()
{
    if (!cfg.psOn || !psHave || !psRes.pred.ok || !psRes.predMs || track.manual) return false;
    if (millis() - psRes.predMs > 120000UL) return false;
    const char *id = psFollowId();
    return id && id[0] && !strcmp(id, psRes.pred.serial);
}

bool srvPoint(double *lat, double *lon, int *etaS)
{
    *lat = psRes.pred.lat;
    *lon = psRes.pred.lon;
    long eta = psRes.pred.landUnix ? (long)psRes.pred.landUnix - (long)nowUnix() : 0;
    *etaS = eta > 0 ? (int)eta : 0;
    return true;
}

// Once a second: device position and followed sonde to the link, its answer back, and a reminder when the
// server hunts another sonde.
static void predServerPoll()
{
    static uint32_t lastMs = 0, huntMsgMs = 0;
    if (millis() - lastMs < 1000) return;
    lastMs = millis();
    if (!cfg.psOn) {
        psHave = false;
        navSrv = false;
        return;
    }
    PredSrvDevice d = {};
    const GpsFix &g = nmea.fix;
    d.fix = myFixOk();
    if (d.fix) {
        d.lat = g.lat;
        d.lon = g.lon;
        d.alt = g.altM;
        d.velH = g.speedKmh / 3.6f;
        d.dir = g.courseDeg;
    }
    const char *id = psFollowId();
    snprintf(d.follow, sizeof(d.follow), "%s", id ? id : "");
    predsrv_device(d);
    psHave = predsrv_result(&psRes);
    if (navSrv && !psPredOk()) navSrv = false;
    if (psHave && psRes.hunt && d.follow[0] && strcmp(psRes.huntSerial, d.follow) &&
        (!huntMsgMs || millis() - huntMsgMs > 60000UL)) {
        huntMsgMs = millis();
        setMsgf("%s hunts %s, not %s", predsrv_tag(), psRes.huntSerial, d.follow);
    }
}
#else
static bool psActive() { return false; }
bool psPredOk() { return false; }
bool srvPoint(double *, double *, int *) { return false; }
static void predServerPoll() {}
#endif

// Short label of the chosen landing point: LAND (own), SH LAND, or the server's tag.
const char *predLabel()
{
#if PRED_SERVER
    static char b[16];
    if (predSrc == PSRC_SRV) {
        snprintf(b, sizeof(b), "%s LAND", predsrv_tag());
        return b;
    }
#endif
    return predSrc == PSRC_SH ? "SH LAND" : "LAND";
}

static const ShSonde *netFind(const char *serial)
{
    for (int i = 0; i < netr->nSondes; i++)
        if (!strcmp(netr->sondes[i].serial, serial)) return &netr->sondes[i];
    return nullptr;
}

// Internet position of the followed sonde becomes the target while the radio does not hear it.
void applyNet()
{
    const char *id = followId();
    const ShSonde *s = id[0] ? netFind(id) : nullptr;
    if (!s) return;
    bool rfFresh = haveLast && millis() - lastOkMs < RF_FRESH_MS && !strcmp(last.id, s->serial);
    if (rfFresh) {
        // Same sonde heard by radio and seen online: how far apart are the two positions?
        shDiffM = (float)geo_distance_m(track.lat, track.lon, s->lat, s->lon);
        return;
    }
    if (track.manual && !followSerial[0]) return; // a typed target stays until something is picked
    bool newer = !track.have || track.restored || strcmp(track.id, s->serial) || s->time > track.unixT;
    if (!newer || !s->time) return;
    long age = netTimeOk() ? (long)time(nullptr) - (long)s->time : 0;
    if (age < 0) age = 0;
    if (strcmp(track.id, s->serial)) sondeChanged(s->velV); // another sonde: forget the old one
    track.have = true;
    track.lat = s->lat;
    track.lon = s->lon;
    track.alt = s->alt;
    track.vH = s->velH;
    track.vV = s->velV;
    track.vDir = s->heading;
    track.sats = 0;
    track.ms = millis() - (uint32_t)(age > 86400 ? 86400 : age) * 1000u;
    snprintf(track.id, sizeof(track.id), "%.15s", s->serial);
    track.manual = track.restored = false;
    track.fromNet = true;
    track.unixT = s->time;
    if (cfg.netPred && age < 300) updatePrediction(0.5f); // used only when SondeHub has no point (bestPredCalc)
    else pred.ok = false;
    trackPointAdd(track.lat, track.lon);
}

// What the web page's SondeHub tab asks, alive for 90 s after its last request: the queries follow the page
// as they follow the T-Deck's own SondeHub page (same limits: fast list only while a Near list is open,
// launches only while a Launches tab is open).
#define WEB_SH_KEEP_MS 90000UL
uint32_t webNearMs, webLandedMs, webLaunchMs, webSumMs;
int webLandedIdx = 2;
char webSummary[12] = "";
static bool webWants(uint32_t ms) { return ms && millis() - ms < WEB_SH_KEEP_MS; }

// SondeHub lists are asked around a position: GPS, the saved one, else the sonde. None: nothing is asked.
bool netHaveCentre() { return myFixOk() || myPosSaved || track.have; }

static void netAppPoll()
{
    static uint32_t lastReq = 0;
    if (millis() - lastReq < 1000) return;
    lastReq = millis();
    NetRequest r = {};
    r.enabled = cfg.net;
    if (myFixOk()) {
        r.haveCentre = true;
        r.lat = nmea.fix.lat;
        r.lon = nmea.fix.lon;
    } else if (myPosSaved) {
        r.haveCentre = true;
        r.lat = myLat;
        r.lon = myLon;
    } else if (track.have) {
        r.haveCentre = true;
        r.lat = track.lat;
        r.lon = track.lon;
    }
    snprintf(r.follow, sizeof(r.follow), "%s", followId());
    bool onPage = screen == SCR_NEARBY;
    r.landedLast = onPage && shTab == 1 ? LANDED_PERIOD_S[landedIdx]
                   : webWants(webLandedMs) ? LANDED_PERIOD_S[webLandedIdx] : 0;
    if (shDetail == 1) snprintf(r.summary, sizeof(r.summary), "%s", detailSerial);
    else if (webWants(webSumMs)) snprintf(r.summary, sizeof(r.summary), "%s", webSummary);
    static bool webLaunchWas = false;
    bool webLaunch = webWants(webLaunchMs);
    if (webLaunch && !webLaunchWas) launchGen++; // the web tab opened: as the T-Deck's tab
    webLaunchWas = webLaunch;
    r.launches = (onPage && shTab == 2) || webLaunch;
    r.launchGen = launchGen;
    r.launchHorizonS = LAUNCH_H_S[cfg.launchH];
    r.shLive = cfg.shLive;
    r.predWinds = cfg.predWinds;
    r.havePredPt = pred.ok && pred.model && !track.manual;
    r.predLat = pred.lat;
    r.predLon = pred.lon;
    r.nearRadiusM = RADIUS_KM[cfg.nearR] * 1000L;
    r.landedRadiusM = RADIUS_KM[cfg.landR] * 1000L;
    // The followed sonde standing still on SondeHub (landed, or nobody hears it): no fast list, no predictions.
    static ShFollowWatch fw = {};
    const ShSonde *fs = r.follow[0] ? netFind(r.follow) : nullptr;
    // Last known position of the followed sonde (SondeHub list, or the radio): the Near request reaches it.
    if (fs) {
        r.haveFollowPos = true;
        r.followLat = fs->lat;
        r.followLon = fs->lon;
    } else if (r.follow[0] && track.have && !track.manual && !strcmp(track.id, r.follow)) {
        r.haveFollowPos = true;
        r.followLat = track.lat;
        r.followLon = track.lon;
    }
    // Heard by the radio in the last minute: never stale, listed on SondeHub or not (model winds, live predictions).
    bool radioHears = r.follow[0] && track.have && !track.fromNet && !track.manual && !strcmp(track.id, r.follow) &&
                      millis() - track.ms < 60000;
    bool shStale = r.follow[0] && sh_follow_stale(&fw, r.follow, fs, netr->sondesMs != 0, millis(), nowUnix());
    r.followStale = followStale = shStale && !radioHears;
    // Near list on screen, or following a sonde the radio does not hear now (its position comes from SondeHub).
    r.sondesFast = (onPage && shTab == 0) || webWants(webNearMs) ||
                   (r.follow[0] && !r.followStale && (!haveLast || millis() - lastOkMs > 60000));
    sondesFast = r.sondesFast;
    netsvc_request(r);
    if (netsvc_result(netr, netSeen)) {
        netSeen = netr->version;
        // A new prediction (other sonde or other landing time) is kept in flash.
        const ShPrediction &p = netr->pred;
        if (p.ok && (strcmp(p.vehicle, savedShPred.vehicle) || p.landTime != savedShPred.landTime ||
                     p.landLat != savedShPred.landLat))
            saveShPred(p);
        applyNet();
    }
}

// ---- Hunting apps: MySondy over Bluetooth, rdz JSON over Wi-Fi ----

#define APP_LIVE_MS 3000 // a frame younger than this counts as "receiving now"

static bool appReceiving()
{
    return haveLast && millis() - lastOkMs < APP_LIVE_MS;
}

static bool appHavePos()
{
    return appReceiving() && track.have && !track.manual && !track.restored && millis() - track.ms < APP_LIVE_MS;
}

// Type name for the hunting apps: they know M10 and M20 apart.
static const char *appTypeName()
{
    if (rxType != ST_M10) return sonde_type_name(rxType);
    return haveLast && last.sondeType == ST_M10 ? last.model : "M20";
}

static void mysondyFill(MySondyData &d)
{
    d = MySondyData();
    d.type = appTypeName();
    d.freqMhz = cfg.freq;
    d.decoding = appReceiving();
    d.ser = d.decoding ? last.id : "";
    d.havePos = appHavePos();
    d.lat = track.lat;
    d.lon = track.lon;
    d.altM = track.alt;
    d.hvelMs = track.vH;
    d.vvelMs = track.vV;
    d.dirDeg = track.vDir;
    d.rssiDbm = d.decoding ? lastRssi : rssiIdle;
    d.batPct = deckBattPct();
    d.batMv = (int)(deckBattV * 1000.0f);
    int kt;
    if (d.decoding && rs41_calib_kill_timer(&calib, &kt)) {
        d.killKnown = true;
        d.killSec = kt;
    }
}

void rdzFill(RdzSonde &s, RdzGps &g)
{
    s = RdzSonde();
    s.valid = appReceiving();
    s.havePos = appHavePos();
    s.lat = track.lat;
    s.lon = track.lon;
    s.altM = track.alt;
    s.vsMs = track.vV;
    s.hsMs = track.vH;
    s.dirDeg = track.vDir;
    s.type = appTypeName();
    s.ser = s.valid ? last.id : "";
    s.frame = s.valid ? last.frameNb : 0;
    s.time = s.valid ? last.unixTime : 0;
    s.sats = track.sats;
    s.freqMhz = cfg.freq;
    s.rssiDbm = s.valid ? lastRssi : rssiIdle;
    s.battV = s.valid ? last.battV : 0;
    int kt;
    s.burstKT = s.valid && rs41_calib_kill_timer(&calib, &kt) ? kt : -1;
    s.countKT = s.valid && rs41_calib_countdown(&calib, &kt) ? kt : -1;
    g = RdzGps();
    if (myFixOk()) {
        const GpsFix &f = nmea.fix;
        g.valid = true;
        g.lat = f.lat;
        g.lon = f.lon;
        g.altM = (int)f.altM;
        g.sats = f.sats;
        g.dirDeg = (int)f.courseDeg;
        g.hdop = (int)f.hdop;
        g.speedKmh = f.speedKmh;
    }
}

static MySondyParser appParser;
static uint32_t appLastLineMs = 0;
static bool appQueryPending = false;
static bool appWasLinked = false;

// Commands from an app: frequency and bandwidth are applied like keys on the T-Deck; anything that
// would make sense only on a TTGO board (pins, display, buzzer, reboot, sleep) is ignored.
static void appCommand(const MySondyCmd &c)
{
    if (c.hasFreq) {
        if (c.freqMhz >= 400.0 && c.freqMhz <= 406.0) {
            setFreq(c.freqMhz, true);
        } else {
            setMsg("app: frequency out of 400-406 MHz");
        }
    }
    uint8_t want = !c.hasType ? ST_AUTO : c.type == 1 ? ST_RS41 : c.type == 5 ? ST_DFM : c.type == 2 || c.type == 3 ? ST_M10 : 0xFF;
    if (want == 0xFF) setMsg("app: sonde type not supported");
    else if (want != ST_AUTO && cfg.stype != want) { // MySondy: 1 RS41, 2 M20, 3 M10, 5 DFM
        cfg.stype = want;
        applyRadio();
        saveSettings();
    }
    // A bandwidth from the app is only logged: its values are for the SX1278 of the TTGO boards, and taken
    // as they are they once left this receiver at 19.5 kHz (weak RS41 lost). Settings, Radio tab, instead.
    if (c.query) appQueryPending = true;
    char b[80];
    snprintf(b, sizeof(b), "# app cmd f=%d:%.3f type=%d:%d bw=%d:%d q=%d", c.hasFreq, c.freqMhz, c.hasType, c.type,
             c.hasBw, c.bwIndex, c.query);
    logRemember(b);
}

static void appsPoll()
{
    bool bleWanted = cfg.apps >= 1;
    // Bluetooth only once the Wi-Fi (if started) has its modem sleep on: see wifiSleep in the uploader settings.
    bool wifiReady = !(WiFi.getMode() & WIFI_MODE_STA) || WiFi.getSleep() != WIFI_PS_NONE;
    if (bleWanted && !ble_running() && wifiReady) ble_start();
    if (!bleWanted && ble_running()) {
        ble_stop();
        pushUploaderCfg(); // the Wi-Fi may leave its modem sleep again
    }
    rdz_link_poll(cfg.apps == 2 && WiFi.status() == WL_CONNECTED);
    if (!cfg.apps) return;

    for (int c = ble_read(); c >= 0; c = ble_read())
        if (appParser.feed((char)c)) appCommand(appParser.cmd());
    ble_poll();

    BleStatus bs;
    ble_status(&bs);
    bool linked = bs.subscribed || rdz_link_client();
    if (linked && !appWasLinked) setMsg("app linked: SondeHub off in the app");
    appWasLinked = linked;

    if (millis() - appLastLineMs < 1000) return;
    appLastLineMs = millis();
    char b[300];
    if (appQueryPending) {
        appQueryPending = false;
        mysondy_settings(b, sizeof(b), appTypeName(), cfg.freq, mysondy_bw_index((uint32_t)(Sx1262::BW_KHZ[cfg.bwIdx] * 1000)),
                         cfg.call);
    } else {
        MySondyData d;
        mysondyFill(d);
        mysondy_line(b, sizeof(b), d);
    }
    ble_send_line(b);
    if (rdz_link_client()) {
        RdzSonde s;
        RdzGps g;
        rdzFill(s, g);
        static char j[1024];
        int n = rdz_tcp_line(j, sizeof(j), s, g);
        if (n > 0) rdz_link_send(j, n);
    }
}

static uint32_t splashMs = 0;

// The folder of this build and the paths in it (public and private builds have their own, created when missing).
static void sdLayout()
{
#if PRED_SERVER
    snprintf(sdDir, sizeof(sdDir), "%s", predsrv_sd_dir());
#endif
    struct {
        char *p;
        size_t n;
        const char *name;
    } paths[] = {{logPath, sizeof(logPath), "log.txt"},
                 {rawPath, sizeof(rawPath), "raw.txt"},
                 {trackDir, sizeof(trackDir), "sonde"},
                 {shLogDir, sizeof(shLogDir), "sondehub"},
                 {fieldPath, sizeof(fieldPath), "field_debug.txt"},
                 {aprsfiPath, sizeof(aprsfiPath), "aprsfi.txt"},
                 {gpsdbPath, sizeof(gpsdbPath), "gpsdb.ubx"},
                 {presetPath, sizeof(presetPath), "presets.txt"},
                 {wifiPath, sizeof(wifiPath), "wifi.txt"},
                 {settingsPath, sizeof(settingsPath), "settings.txt"}};
    for (auto &x : paths) snprintf(x.p, x.n, "%s/%s", sdDir, x.name);
    if (sdOk && !SD.exists(sdDir)) SD.mkdir(sdDir);
}

static void drawSplash()
{
    // fillSprite: on a sprite fillScreen uses the 240 px portrait width.
    gfx.fillSprite(UI_BG);
    // Balloon, string and sonde; the build with the prediction server has its own title and colours.
#if PRED_SERVER
    const char *title = predsrv_boot_title();
    uint16_t balloon = predsrv_boot_balloon(), sonde = predsrv_boot_sonde();
#else
    const char *title = "T-DECK SONDETRACKER";
    uint16_t balloon = UI_DIM, sonde = UI_ACCENT;
#endif
    gfx.fillCircle(160, 70, 34, balloon);
    gfx.fillCircle(149, 58, 9, TFT_WHITE);
    gfx.fillTriangle(154, 102, 166, 102, 160, 110, balloon);
    gfx.drawLine(160, 110, 160, 140, UI_LABEL);
    gfx.fillRoundRect(152, 140, 16, 12, 2, sonde);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_TEXT, UI_BG);
    gfx.drawString(title, 160, 166, 4);
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString("Radiosonde tracker   v" FW_NAME, 160, 198, 2);
    gfx.setTextDatum(TL_DATUM);
    pushCanvas();
    splashMs = millis();
}

// ---- SD card speed ----
// Try faster clocks first and keep the
// first one that reads a known file twice with the same content; 800 kHz stays the last resort.

uint32_t sdChecksum(const char *path, size_t *len)
{
    File f = SD.open(path, FILE_READ);
    if (!f) return 0;
    static uint8_t b[512];
    uint32_t sum = 0x811C9DC5;
    *len = 0;
    int n;
    while ((n = f.read(b, sizeof(b))) > 0) {
        for (int i = 0; i < n; i++) sum = (sum ^ b[i]) * 16777619u;
        *len += n;
        if (!(*len & 0xFFFF)) esp_task_wdt_reset(); // a large file (firmware, log) takes longer than the watchdog
    }
    f.close();
    return sum;
}

static bool sdReadTest()
{
    if (SD.cardType() == CARD_NONE) return false;
    const char *path = SD.exists("/maps/0/0/0.png") ? "/maps/0/0/0.png" : SD.exists("/maps/center.txt") ? "/maps/center.txt" : nullptr;
    if (!path) {
        File root = SD.open("/");
        bool ok = root && root.isDirectory();
        if (root) root.close();
        return ok;
    }
    size_t l1 = 0, l2 = 0;
    uint32_t a = sdChecksum(path, &l1), b = sdChecksum(path, &l2);
    return l1 > 0 && l1 == l2 && a == b;
}

static bool sdStart()
{
    // 20 MHz hangs some tile reads: 10 MHz is the ceiling.
    static const uint32_t HZ[] = {10000000U, 4000000U, 800000U};
    for (uint32_t hz : HZ) {
        if (SD.begin(BOARD_SDCARD_CS, SPI, hz)) {
            if (hz == 800000U || sdReadTest()) {
                sdHz = hz;
                Serial.printf("# sd: %lu Hz\n", (unsigned long)hz);
                return true;
            }
        }
        SD.end();
    }
    return false;
}

// Shows the start-up step on the splash and on USB: if start-up ever hangs, the screen says where.
static void bootStep(const char *what)
{
    gfx.fillRect(0, 222, 320, 18, UI_BG);
    gfx.setTextDatum(TC_DATUM);
    gfx.setTextPadding(0);
    gfx.setTextColor(UI_LABEL, UI_BG);
    gfx.drawString(what, 160, 224, 2);
    gfx.setTextDatum(TL_DATUM);
    // Start-up steps run right after heavy SD and radio work: a frame was seen with its right part
    // missing (after the Launcher). Sending it twice costs 36 ms per step, only at power-on.
    pushCanvas();
    pushCanvas();
    Serial.printf("# boot: %s\n", what);
}

// HTTPS buffers (mbedTLS, about 40 KB a session) in PSRAM instead of the small internal RAM: with them inside,
// a session every 30 s left 2 KB free and the Wi-Fi stopped receiving (25/11/2026, 162 rejoins in a night).
static void *tlsCalloc(size_t n, size_t size)
{
    void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static void tlsFree(void *p) { heap_caps_free(p); }

// Large tables in PSRAM, not in the small internal RAM the Wi-Fi and HTTPS need (about 18 KB moved).
static void psramArrays()
{
    trkLat = (float *)ps_calloc(TRK_MAX, sizeof(float));
    trkLon = (float *)ps_calloc(TRK_MAX, sizeof(float));
    plist = (Preset *)ps_calloc(PRESET_MAX, sizeof(Preset));
    wifiSaved = (SavedNet *)ps_calloc(WIFI_SAVED_MAX, sizeof(SavedNet));
}

void setup()
{
    mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree); // before any HTTPS
    psramArrays();
    pinMode(BOARD_POWERON, OUTPUT);
    digitalWrite(BOARD_POWERON, HIGH);
    // After a warm restart (the Launcher, /reboot, a crash) the GT911 touch controller can stay stuck, and
    // only a power cycle brings it back (seen in v0.55): then the peripherals are switched off and on here,
    // before any of them is started. A power-on start never needs it.
    pinMode(BOARD_TOUCH_INT, INPUT);
    Wire.begin(BOARD_I2C_SDA, BOARD_I2C_SCL);
    Wire.setTimeOut(20); // ms: a device that does not answer must not stall the loop
    if (esp_reset_reason() != ESP_RST_POWERON && !input_touch_answers()) powerCyclePeripherals();
    pinMode(BOARD_SDCARD_CS, OUTPUT);
    pinMode(RADIO_CS_PIN, OUTPUT);
    pinMode(BOARD_TFT_CS, OUTPUT);
    digitalWrite(BOARD_SDCARD_CS, HIGH);
    digitalWrite(RADIO_CS_PIN, HIGH);
    digitalWrite(BOARD_TFT_CS, HIGH);
    pinMode(BOARD_SPI_MISO, INPUT_PULLUP);

    Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.setTxTimeoutMs(0);
#endif
    delay(200);

    SPI.begin(BOARD_SPI_SCK, BOARD_SPI_MISO, BOARD_SPI_MOSI);
    tft.begin();
    tft.setRotation(1);
    tft.fillScreen(UI_BG);
    gfx.setColorDepth(16);
    if (!gfx.createSprite(320, 240)) {
        tft.setTextColor(TFT_WHITE, TFT_RED);
        tft.drawString("Not enough memory for the screen canvas (PSRAM?)", 4, 110, 2);
        while (true) delay(1000);
    }
    pinMode(BOARD_BL_PIN, OUTPUT);
    // A launcher may have left the backlight at another level: switch off (resets the driver), then on.
    blSet(0);
    blSet(BL_STEPS);
    drawSplash();

    bootStep("SD card...");
    sdOk = sdStart();
    sdLayout();
    versionCheck();

    Serial1.setRxBufferSize(4096); // GPS keeps talking while a frame capture blocks the loop
    prefs.begin("rs41gps", true);
    gpsSearch.begin(prefs.getUInt("bd", 38400), millis());
    prefs.end();
    gpsBaud = gpsSearch.baud();
    Serial1.begin(gpsBaud, SERIAL_8N1, BOARD_GPS_RX_PIN, BOARD_GPS_TX_PIN);

    bootStep("keyboard...");
    Wire.beginTransmission(KB_ADDR); // Wire started at the top of setup
    kbOk = Wire.endTransmission() == 0;
    bootStep("trackball and touch...");
    input_begin();

    bootStep("settings...");
    rs_init();
    loadSettings();
    cfgCheckKeys();
    loadPresets();
    wifiSavedLoad();
    aprsFiLoad();
    th = &THEMES[cfg.theme];
    blSet(BL_LEVEL[cfg.bright]);
    loadMyPos();
    input_set_touch(cfg.touch);
    input_set_trackball_step(TB_EDGES[cfg.tbSpeed]);
    loadLastPos();
    bootStep("sound and Wi-Fi task...");
    audio_begin();
    uploader_begin();
#if PRED_SERVER
    predsrv_begin();
#endif
    netr = (NetResult *)ps_calloc(1, sizeof(NetResult));
    loadShPred();
    netsvc_begin();
    pushUploaderCfg();
    bootStep("map...");
    mapOk = mapview_begin(&tft, sdOk);
    bootStep("radio...");
    radioOk = radio.begin(1.8f);
    char b[160];
    static const char *const RST[] = {"unknown", "power-on", "ext", "software", "panic", "int-wdt", "task-wdt", "wdt",
                                      "deep-sleep", "brownout", "sdio"};
    esp_reset_reason_t rr = esp_reset_reason();
    const char *why = (unsigned)rr < sizeof(RST) / sizeof(RST[0]) ? RST[rr] : "?";
    snprintf(b, sizeof(b), "# boot v%s radio=%d status=%02x derr=%04x sd=%d sdhz=%lu kb=%d reset=%s", FW_NAME,
             radioOk, radio.status(), radio.deviceErrors(), sdOk, (unsigned long)sdHz, kbOk, why);
    logLine(logPath, b);
    // Stopped by a watchdog or a crash: say what it was doing (breadcrumb kept in RTC memory).
    if (crumbMagic == CRUMB_MAGIC &&
        (rr == ESP_RST_TASK_WDT || rr == ESP_RST_INT_WDT || rr == ESP_RST_WDT || rr == ESP_RST_PANIC)) {
        crumbText[sizeof(crumbText) - 1] = 0;
        snprintf(lastRunNote, sizeof(lastRunNote), "%s during: %s", why, crumbText);
        snprintf(b, sizeof(b), "# previous run stopped (%s)", lastRunNote);
        logLine(logPath, b);
    }
    crumb("start");
    mapview_crumb = crumbTile;
    applyRadio();
    bootStep("ready");
    while (millis() - splashMs < 1500) delay(10);
    if (lastRunNote[0]) setMsg("restarted after a hang: see log");
    cfgBakDirtyMs = millis() | 1; // the copy on the SD refreshed once (not while the version question is open)
    if (verPending) versionAsk();
    drawUi();
    // From here a main loop stuck for LOOP_WDT_S seconds restarts the T-Deck.
    esp_task_wdt_init(LOOP_WDT_S, true);
    esp_task_wdt_add(nullptr);
}

static void mapDlLoop()
{
    crumb("map download");
    int r = mapdl_step();
    crumb("web");
    pollDebugServer();
    uint32_t now = millis();
    if (now - lastKeys > 40) {
        lastKeys = now;
        if (pollKeys()) {
            drawUi();
            lastUi = now;
        }
    }
    if (r) return mapDlEnd(r);
    battPoll();
    dimPoll();
    if (now - lastUi > 300) {
        drawUi();
        lastUi = now;
    }
}

void loop()
{
    loopSeq++;
    esp_task_wdt_reset();
    if (mapdl_busy()) return mapDlLoop(); // radio paused: the SD card and the SPI bus are the download's
    crumb("gps");
    pollGps();
    audio_poll();
    crumb("radio");
    if (radioOk && !scanMeasuring() && cap.poll(capRes)) {
        crumb("frame");
        handleCapture(capRes);
        // Tile decoding blocks; right after a frame there is about a second before the next one must be read.
        if (screen == SCR_MAP && mapOk && !scanning && mapview_service()) mapview_service();
        crumb("keys");
        pollKeys(); // frames back to back leave no idle slot for the UI timer
        crumb("draw after frame");
        drawUi();
        lastUi = millis();
        lastInvertToggle = millis();
        return;
    }
    if (cap.busy()) return;
    crumb("console");
    pollConsole();
    crumb("web");
    pollDebugServer();
    crumb("apps");
    appsPoll();
    crumb("net");
    netPoll();
    wifiTrialPoll();
    wifiScanPoll();
    crumb("gps aid");
    gpsAidPoll();
    crumb("net app");
    netAppPoll();
    predServerPoll();
    cfgBakPoll();
    static uint32_t usMs = 0;
    if (millis() - usMs >= 250) { // SondeHub's answer and Wi-Fi events in the log (status copied 4 times a second)
        usMs = millis();
        static uint32_t seenSeq = 0;
        UploaderStatus us;
        uploader_status(&us);
        if (us.shReplySeq != seenSeq) {
            seenSeq = us.shReplySeq;
            char b[200];
            snprintf(b, sizeof(b), "# sondehub %d: %s", us.shReplyCode, us.shReply[0] ? us.shReply : "ok");
            logLine(logPath, b);
        }
        static uint32_t seenDrops = 0, seenResets = 0;
        static bool wasUp = false;
        if (us.wifiDrops != seenDrops) { // Wi-Fi lost: why, and how strong the network was
            seenDrops = us.wifiDrops;
            char b[96];
            snprintf(b, sizeof(b), "# wifi lost (%lu): reason %d, rssi %d dBm", (unsigned long)us.wifiDrops,
                     us.wifiReason, us.wifiRssi);
            logLine(logPath, b);
        }
        if (us.netResets != seenResets) {
            seenResets = us.netResets;
            logLine(logPath, "# wifi: connected but no server answered for 3 min, joining again");
        }
        if (us.wifiConnected != wasUp) {
            wasUp = us.wifiConnected;
            if (wasUp) {
                char b[96];
                snprintf(b, sizeof(b), "# wifi up %s after %lu attempts", us.ip, (unsigned long)us.wifiJoins);
                logLine(logPath, b);
            }
        }
    }
    static uint32_t lastStationMs = 0;
    if (millis() - lastStationMs > 2000) {
        lastStationMs = millis();
        const GpsFix &g = nmea.fix;
        // A good fix (3D, 5+ satellites, HDOP up to 3) must last FIX_WAIT_S before the position is shared:
        // the first fixes after a cold start can be hundreds of metres off. Any break starts the wait again.
        bool good = myFixOk() && g.fixType != 2 && g.sats >= 5 && (g.hdop <= 0 || g.hdop <= 3.0f);
        if (!good) fixGoodSince = 0;
        else if (!fixGoodSince) fixGoodSince = millis() | 1;
        uploader_position(fixStable(), g.lat, g.lon, g.altM + g.geoidSepM, g.speedKmh, g.courseDeg);
    }

#if FIELD_DEBUG
    if (fieldStall[0]) {
        logLine(logPath, fieldStall);
        logLine(fieldPath, fieldStall);
        fieldStall[0] = 0;
    }
    static uint32_t lastFieldMs = 0;
    if (sdOk && millis() - lastFieldMs > 30000) {
        lastFieldMs = millis();
        crumb("field debug");
        File f = SD.open(fieldPath, FILE_APPEND);
        if (f) {
            char clk[12];
            localClock(clk, sizeof(clk), true);
            f.printf("=== %s uptime %lus\n", clk, (unsigned long)(millis() / 1000));
            statusText(f);
            f.close();
        }
    }
#endif

    uint32_t now = millis();
    if (now - lastKeys > 40) {
        lastKeys = now;
        crumb("keys");
        if (pollKeys()) {
            crumb("draw after key");
            drawUi();
            lastUi = now;
        }
    }
    // No sonde on air: load map tiles whenever needed.
    if (screen == SCR_MAP && mapOk && !scanning && now - cap.lastSyncMs() > 1500 && mapview_service()) {
        crumb("draw after tile");
        drawUi();
        lastUi = now;
    }
    crumb("periodic");
    battPoll();
    savePoll();
    dimPoll();
    lockPoll();
    aprsFiPoll();
    scanService();
    if (track.have && !track.manual && !track.restored && !track.fromNet && !lostAnnounced &&
        now - track.ms > LOST_SIGNAL_MS) { // only a sonde heard by radio can be lost
        lostAnnounced = true;
        setMsg("signal lost: last position kept");
        if (cfg.vol) audio_pattern(500, 110, 2, 150);
        saveLastPos();
    }
    if (now - lastUi > (screen == SCR_APPROACH && !scanning ? 120u : 300u)) {
        crumb("redraw");
        drawUi();
        lastUi = now;
        crumb("after redraw");
        // Radio work after the redraw, not right before it (shared SPI bus, see drawUi).
        if (radioOk) rssiIdle = cap.rssiNow();
        if (radioOk && afcActive() && afc_idle(&afc, now - lastOkMs)) afcRetune();
        bool rot = typeRotates();
        uint32_t dwell = rot ? AUTO_ROTATE_MS : AUTO_INVERT_MS;
        if ((cfg.autoInvert || rot) && !scanning && radioOk && now - cap.lastSyncMs() > dwell &&
            now - lastInvertToggle > dwell) {
            if (cfg.autoInvert) {
                cfg.invert = !cfg.invert;
                polFlips++;
            }
            // next decoder once both polarities were tried (or at once with a fixed polarity); it starts
            // with the polarity that last decoded it
            if (rot && (!cfg.autoInvert || polFlips >= 2)) {
                rxType = sonde_type_next(rxType);
                if (cfg.autoInvert) cfg.invert = polInv[rxType];
                polFlips = 0;
            }
            applyRadio(true); // restarts lastInvertToggle
        }
    }
}
