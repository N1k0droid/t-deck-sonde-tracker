// T-Deck SondeTracker - settings: saved in the NVS, copy and backup on the SD card, the question at a new
// version, factory reset, and the rows of the settings page (names, values, what a click does).
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.h"

// ---- Saved settings (NVS namespace rs41poc): read at boot, written after every change ----

void loadSettings()
{
    prefs.begin("rs41poc", true);
    cfg.freq = prefs.getDouble("freq", cfg.freq);
    cfg.bwIdx = prefs.getUChar("bw", cfg.bwIdx);
    cfg.invert = prefs.getBool("inv", cfg.invert);
    cfg.autoInvert = prefs.getBool("ainv", cfg.autoInvert);
    cfg.rawLog = prefs.getBool("raw", cfg.rawLog);
    cfg.vol = prefs.getUChar("vol", 7);
    cfg.fvol = prefs.getUChar("fvol", 7);
    cfg.sound = prefs.getUChar("fsnd", 0);
    cfg.dimLvl = prefs.getUChar("dimlv", 0);
    if (prefs.getBytesLength("polinv") == sizeof(polInv)) prefs.getBytes("polinv", polInv, sizeof(polInv));
    for (uint8_t &v : polInv) v = v ? 1 : 0;
    cfg.shUpload = prefs.getBool("shup", false);
    cfg.shFlightOnly = prefs.getBool("shfl", true);
    cfg.sharePos = prefs.getUChar("pos", POS_OFF) % POS_N;
    cfg.shMobile = prefs.getBool("shmob", true);
    cfg.aprsUp = prefs.getBool("aprsup", false);
    cfg.aprsFi = prefs.getBool("aprsfi", false);
    cfg.aprsFiCmt = prefs.getBool("aprsfic", true);
    cfg.aprsPass = prefs.getInt("aprspc", -1);
    cfg.staMob = prefs.getUChar("stmob", 1) % STA_MOB_N;
    cfg.staFix = prefs.getUChar("stfix", 1) % STA_FIX_N;
    cfg.mobIcon = prefs.getUChar("mobic", 0) % APRS_MOBILE_ICONS;
    cfg.dbgServer = prefs.getBool("dbg", false);
    cfg.webUi = prefs.getBool("webui", false);
    cfg.apps = prefs.getUChar("apps", 0);
    if (cfg.apps > 2) cfg.apps = 0;
    cfg.touch = prefs.getBool("touch", true);
    cfg.net = prefs.getBool("net", false);
    cfg.wifiPs = prefs.getBool("wifips", false);
    cfg.tzMin = prefs.getShort("tzm", 60);
    cfg.dst = prefs.getUChar("dst", TZ_DST_EU);
    if (cfg.tzMin < TZ_MIN_MIN || cfg.tzMin > TZ_MAX_MIN) cfg.tzMin = 60;
    if (cfg.dst >= TZ_DST_COUNT) cfg.dst = TZ_DST_EU;
    cfg.bright = prefs.getUChar("bl", 0);
    cfg.theme = prefs.getUChar("th", 0);
    cfg.fullFrames = prefs.getBool("full", true);
    cfg.stype = prefs.getUChar("stype", ST_AUTO);
    if (cfg.stype >= ST_COUNT) cfg.stype = ST_AUTO;
    cfg.dim = prefs.getUChar("scr", 2);
    if (cfg.dim > 3) cfg.dim = 2;
    if (cfg.theme >= THEME_COUNT) cfg.theme = 0;
    if (cfg.bright > 4) cfg.bright = 0;
    if (prefs.isKey("ssid")) prefs.getString("ssid", cfg.ssid, sizeof(cfg.ssid));
    if (prefs.isKey("wpass")) prefs.getString("wpass", cfg.pass, sizeof(cfg.pass));
    if (prefs.isKey("call")) prefs.getString("call", cfg.call, sizeof(cfg.call));
    if (prefs.isKey("dbgpw")) prefs.getString("dbgpw", cfg.dbgPass, sizeof(cfg.dbgPass));
#if PRED_SERVER
    cfg.psOn = prefs.getBool("psrv", false);
    if (prefs.isKey("psurl")) prefs.getString("psurl", cfg.psUrl, sizeof(cfg.psUrl));
    if (prefs.isKey("pstok")) prefs.getString("pstok", cfg.psTok, sizeof(cfg.psTok));
    if (!cfg.psUrl[0] || !cfg.psTok[0]) cfg.psOn = false;
#endif
    if (!cfg.dbgPass[0]) snprintf(cfg.dbgPass, sizeof(cfg.dbgPass), "%s", DEBUG_PASS_DEFAULT);
    for (char *p = cfg.call; *p; p++) *p = (char)toupper((unsigned char)*p); // one callsign for SondeHub and APRS
    if (!cfg.ssid[0] || !sh_callsign_ok(cfg.call) || !SH_TELEMETRY_APPROVED) cfg.shUpload = false;
    if (cfg.sharePos == POS_SH && !SH_TELEMETRY_APPROVED) cfg.sharePos = POS_OFF;
    if (!aprsReady()) cfg.aprsUp = cfg.aprsFi = false;
    cfg.autoLock = prefs.getUChar("alock", 0);
    cfg.tbSpeed = prefs.getUChar("tbspd", 0);
    cfg.fixWait = prefs.getUChar("fixw", 1) % FIX_WAIT_N;
    cfg.minMove = prefs.getUChar("minmv", 0) % MIN_MOVE_N;
    cfg.launchH = prefs.getUChar("lnch", 1) % LAUNCH_H_N;
    cfg.nearR = prefs.getUChar("nearr", 4) % RADIUS_N;
    cfg.landR = prefs.getUChar("landr", 5) % RADIUS_N;
    cfg.shLog = prefs.getBool("shlog", true);
    cfg.shLive = prefs.getBool("shws", true);
    cfg.predWinds = prefs.getUChar("pwind", NET_WINDS_AUTO) % NET_WINDS_N;
    cfg.netPred = prefs.getBool("netpr", true);
    prefs.end(); // every read above this line: after end() the getters return the defaults
    if (cfg.autoLock > 3) cfg.autoLock = 0;
    if (cfg.tbSpeed > 2) cfg.tbSpeed = 0;
    if (cfg.bwIdx >= Sx1262::BW_COUNT) cfg.bwIdx = BW_DEFAULT;
    if (cfg.sound > 1) cfg.sound = 0;
    if (cfg.vol > 9) cfg.vol = 7;
    if (cfg.fvol > 9) cfg.fvol = 7;
    if (cfg.dimLvl > 3) cfg.dimLvl = 0;
    audio_volume(cfg.vol, cfg.fvol);
    if (cfg.freq < 400.0 || cfg.freq > 406.0) cfg.freq = 404.5;
}

// Writes only the settings changed since the last save (the first save after boot writes them all):
// it runs on every frequency step and settings change, and each NVS write costs time and flash wear.
// Every key written here (and by savePresetChoice and the polarity memory) is also in CFG_KEYS: the copy on the SD.
uint32_t setGen = 0;        // grows at every save: the web page reloads its settings
uint32_t cfgBakDirtyMs = 0; // settings changed: the copy on the SD card is written 5 s later
void saveSettings()
{
    setGen++;
    cfgBakDirtyMs = millis() | 1;
    static Settings saved;
    static bool savedOnce = false;
    prefs.begin("rs41poc", false);
#define SAVE(put, key, field)                                                                                          \
    if (!savedOnce || cfg.field != saved.field) prefs.put(key, cfg.field)
#define SAVE_STR(key, field)                                                                                           \
    if (!savedOnce || strcmp(cfg.field, saved.field)) prefs.putString(key, cfg.field)
    SAVE(putDouble, "freq", freq);
    SAVE(putUChar, "bw", bwIdx);
    SAVE(putBool, "inv", invert);
    SAVE(putBool, "ainv", autoInvert);
    SAVE(putBool, "raw", rawLog);
    SAVE(putUChar, "fsnd", sound);
    SAVE(putUChar, "vol", vol);
    SAVE(putUChar, "fvol", fvol);
    SAVE(putUChar, "dimlv", dimLvl);
    SAVE(putBool, "shup", shUpload);
    SAVE(putBool, "shfl", shFlightOnly);
    SAVE(putUChar, "pos", sharePos);
    SAVE(putBool, "shmob", shMobile);
    SAVE(putBool, "aprsup", aprsUp);
    SAVE(putBool, "aprsfi", aprsFi);
    SAVE(putBool, "aprsfic", aprsFiCmt);
    SAVE(putInt, "aprspc", aprsPass);
    SAVE(putUChar, "stmob", staMob);
    SAVE(putUChar, "stfix", staFix);
    SAVE(putUChar, "mobic", mobIcon);
    SAVE(putBool, "dbg", dbgServer);
    SAVE(putBool, "webui", webUi);
    SAVE(putUChar, "apps", apps);
    SAVE(putBool, "touch", touch);
    SAVE(putBool, "net", net);
    SAVE(putBool, "wifips", wifiPs);
    SAVE(putShort, "tzm", tzMin);
    SAVE(putUChar, "dst", dst);
    SAVE(putUChar, "bl", bright);
    SAVE(putUChar, "th", theme);
    SAVE(putBool, "full", fullFrames);
    SAVE(putUChar, "stype", stype);
    SAVE(putUChar, "scr", dim);
    SAVE(putUChar, "alock", autoLock);
    SAVE(putUChar, "tbspd", tbSpeed);
    SAVE(putUChar, "fixw", fixWait);
    SAVE(putUChar, "minmv", minMove);
    SAVE(putUChar, "lnch", launchH);
    SAVE(putUChar, "nearr", nearR);
    SAVE(putUChar, "landr", landR);
    SAVE(putBool, "shlog", shLog);
    SAVE(putBool, "shws", shLive);
    SAVE(putUChar, "pwind", predWinds);
    SAVE(putBool, "netpr", netPred);
    SAVE_STR("ssid", ssid);
    SAVE_STR("wpass", pass);
    SAVE_STR("call", call);
    SAVE_STR("dbgpw", dbgPass);
#if PRED_SERVER
    SAVE(putBool, "psrv", psOn);
    SAVE_STR("psurl", psUrl);
    SAVE_STR("pstok", psTok);
#endif
#undef SAVE
#undef SAVE_STR
    prefs.end();
    saved = cfg;
    savedOnce = true;
    audio_volume(cfg.vol, cfg.fvol);
}

// A setting changed: the message (if any), saved, and passed to the Wi-Fi and upload task.
void settingDone(const char *msg)
{
    if (msg) setMsg(msg);
    saveSettings();
    pushUploaderCfg();
}

static void toggleSetting(bool &v, const char *on, const char *off)
{
    v = !v;
    settingDone(v ? on : off);
}

// ---- Copy of the settings on the SD card (settings.txt), the question at a new version, "Reset to default" ----
// A full image flashed at 0x0 wipes the NVS (Launcher keeps it): the copy brings the settings back. It holds
// everything, passwords included, in plain text as wifi.txt does.
enum { CK_U8, CK_BOOL, CK_I16, CK_I32, CK_U32, CK_DBL, CK_STR, CK_BYTES };
struct CfgKey {
    const char *ns, *nvs, *file; // NVS namespace and key, key in the file
    uint8_t type, len;           // CK_STR: longest text; CK_BYTES: bytes
};
#define CKP(k, t) {"rs41poc", k, k, t, 0}
static const CfgKey CFG_KEYS[] = {
    CKP("freq", CK_DBL),    CKP("bw", CK_U8),       CKP("inv", CK_BOOL),    CKP("ainv", CK_BOOL),
    CKP("raw", CK_BOOL),    CKP("fsnd", CK_U8),     CKP("vol", CK_U8),      CKP("fvol", CK_U8),
    CKP("dimlv", CK_U8),    CKP("shup", CK_BOOL),   CKP("shfl", CK_BOOL),   CKP("pos", CK_U8),
    CKP("shmob", CK_BOOL),  CKP("aprsup", CK_BOOL), CKP("aprsfi", CK_BOOL), CKP("aprsfic", CK_BOOL),
    CKP("aprspc", CK_I32),  CKP("stmob", CK_U8),    CKP("stfix", CK_U8),    CKP("mobic", CK_U8),
    CKP("dbg", CK_BOOL),    CKP("webui", CK_BOOL),  CKP("apps", CK_U8),     CKP("touch", CK_BOOL),
    CKP("net", CK_BOOL),    CKP("wifips", CK_BOOL), CKP("tzm", CK_I16),     CKP("dst", CK_U8),
    CKP("bl", CK_U8),       CKP("th", CK_U8),       CKP("full", CK_BOOL),   CKP("stype", CK_U8),
    CKP("scr", CK_U8),      CKP("alock", CK_U8),    CKP("tbspd", CK_U8),    CKP("fixw", CK_U8),
    CKP("minmv", CK_U8),    CKP("lnch", CK_U8),     CKP("nearr", CK_U8),    CKP("landr", CK_U8),
    CKP("shlog", CK_BOOL),  CKP("shws", CK_BOOL),   CKP("pwind", CK_U8),    CKP("netpr", CK_BOOL),
    {"rs41poc", "ssid", "ssid", CK_STR, 32},      {"rs41poc", "wpass", "wpass", CK_STR, 63},
    {"rs41poc", "call", "call", CK_STR, 15},      {"rs41poc", "dbgpw", "dbgpw", CK_STR, 23},
    {"rs41poc", "polinv", "polinv", CK_BYTES, ST_COUNT},
#if PRED_SERVER
    CKP("psrv", CK_BOOL),
    {"rs41poc", "psurl", "psurl", CK_STR, 99},    {"rs41poc", "pstok", "pstok", CK_STR, 99},
#endif
    {"rs41pre", "khz", "prekhz", CK_U32, 0},      {"rs41pre", "grp", "pregrp", CK_STR, 15},
    {"rs41pre", "name", "prename", CK_STR, 31}};
#undef CKP

uint32_t cfgBakWrittenMs = 0;
char verPrev[24] = "";       // version of the previous start, "" when none was saved
bool verPending = false;     // the question is open: the copy on the SD is not touched
bool nvsHadSettings = false; // at boot, before anything could save them

static void nvsClear(const char *ns)
{
    prefs.begin(ns, false);
    prefs.clear();
    prefs.end();
}

static void verSave()
{
    prefs.begin("rs41ver", false);
    prefs.putString("fw", FW_NAME);
    prefs.end();
}

// Writes settings.txt from the NVS (through a temporary file: a power cut never leaves half a copy).
static bool cfgBakWrite()
{
    if (!sdOk) return false;
    char tmp[56];
    snprintf(tmp, sizeof(tmp), "%s/settings.tmp", sdDir);
    File f = SD.open(tmp, FILE_WRITE);
    if (!f) return false;
    f.printf("# written by v-%s: all settings, passwords included\n", FW_NAME);
    const char *open = nullptr;
    char v[CFG_VAL_MAX];
    for (const CfgKey &k : CFG_KEYS) {
        if (!open || strcmp(open, k.ns)) {
            if (open) prefs.end();
            prefs.begin(k.ns, true);
            open = k.ns;
        }
        if (!prefs.isKey(k.nvs)) continue;
        v[0] = 0;
        switch (k.type) {
        case CK_U8: snprintf(v, sizeof(v), "%u", (unsigned)prefs.getUChar(k.nvs)); break;
        case CK_BOOL: snprintf(v, sizeof(v), "%d", prefs.getBool(k.nvs) ? 1 : 0); break;
        case CK_I16: snprintf(v, sizeof(v), "%d", (int)prefs.getShort(k.nvs)); break;
        case CK_I32: snprintf(v, sizeof(v), "%ld", (long)prefs.getInt(k.nvs)); break;
        case CK_U32: snprintf(v, sizeof(v), "%lu", (unsigned long)prefs.getUInt(k.nvs)); break;
        case CK_DBL: snprintf(v, sizeof(v), "%.9g", prefs.getDouble(k.nvs)); break;
        case CK_STR: prefs.getString(k.nvs, v, sizeof(v)); break;
        case CK_BYTES: {
            uint8_t b[16];
            if (k.len > sizeof(b) || prefs.getBytesLength(k.nvs) != k.len) continue;
            prefs.getBytes(k.nvs, b, k.len);
            cfgtext_hex(v, b, k.len);
            break;
        }
        }
        if (cfgtext_val_ok(v)) f.printf("%s=%s\n", k.file, v);
    }
    if (open) prefs.end();
    f.close();
    SD.remove(settingsPath);
    return SD.rename(tmp, settingsPath);
}

// Main loop: the copy 5 s after the last change (frequency steps do not write it at every click).
// Saved keys missing from CFG_KEYS (a setting added without its line there would never reach the backup):
// listed in /status. The private build's keys are not counted when a public build finds them.
char cfgUnlisted[48] = "";
void cfgCheckKeys()
{
    static const char *const NS[] = {"rs41poc", "rs41pre"};
    static const char *const OTHER_BUILD[] = {"psrv", "psurl", "pstok"};
    for (const char *ns : NS) {
        for (nvs_iterator_t it = nvs_entry_find("nvs", ns, NVS_TYPE_ANY); it; it = nvs_entry_next(it)) {
            nvs_entry_info_t e;
            nvs_entry_info(it, &e);
            bool known = false;
            for (const CfgKey &k : CFG_KEYS) known |= !strcmp(k.ns, ns) && !strcmp(k.nvs, e.key);
            for (const char *k : OTHER_BUILD) known |= !strcmp(ns, "rs41poc") && !strcmp(k, e.key);
            size_t l = strlen(cfgUnlisted);
            if (!known && l + strlen(e.key) + 2 < sizeof(cfgUnlisted))
                snprintf(cfgUnlisted + l, sizeof(cfgUnlisted) - l, "%s%s", l ? "," : "", e.key);
        }
    }
}

void cfgBakPoll()
{
    if (!cfgBakDirtyMs || verPending || millis() - cfgBakDirtyMs < 5000) return;
    cfgBakDirtyMs = 0;
    if (cfgBakWrite()) cfgBakWrittenMs = millis() | 1;
}

// settings.txt into the NVS, each value checked against its type; loadSettings() checks the limits at the restart.
// Returns the keys written, -1 without a file.
static int cfgRestoreFromSd()
{
    File f = sdOk ? SD.open(settingsPath, FILE_READ) : File();
    if (!f) return -1;
    size_t n = f.size() < 8192 ? f.size() : 8192;
    char *t = (char *)ps_malloc(n + 1);
    if (!t) {
        f.close();
        return -1;
    }
    n = f.read((uint8_t *)t, n);
    f.close();
    t[n] = 0;
    size_t pos = 0;
    char k[CFG_KEY_MAX], v[CFG_VAL_MAX];
    int done = 0;
    const char *open = nullptr;
    while (cfgtext_next(t, n, &pos, k, v)) {
        const CfgKey *c = nullptr;
        for (const CfgKey &x : CFG_KEYS)
            if (!strcmp(x.file, k)) c = &x;
        if (!c) continue; // a key of another version
        if (!open || strcmp(open, c->ns)) {
            if (open) prefs.end();
            prefs.begin(c->ns, false);
            open = c->ns;
        }
        long l = 0;
        double d = 0;
        uint8_t b[16];
        bool ok = false;
        switch (c->type) {
        case CK_U8: ok = cfgtext_long(v, 0, 255, &l) && prefs.putUChar(c->nvs, (uint8_t)l); break;
        case CK_BOOL: ok = cfgtext_long(v, 0, 1, &l) && prefs.putBool(c->nvs, l != 0); break;
        case CK_I16: ok = cfgtext_long(v, -32768, 32767, &l) && prefs.putShort(c->nvs, (int16_t)l); break;
        case CK_I32: ok = cfgtext_long(v, -2147483647L - 1, 2147483647L, &l) && prefs.putInt(c->nvs, (int32_t)l); break;
        case CK_U32: ok = cfgtext_long(v, 0, 2147483647L, &l) && prefs.putUInt(c->nvs, (uint32_t)l); break;
        case CK_DBL: ok = cfgtext_double(v, &d) && prefs.putDouble(c->nvs, d); break;
        case CK_STR:
            ok = strlen(v) <= c->len;
            if (ok) prefs.putString(c->nvs, v);
            break;
        case CK_BYTES: ok = c->len <= sizeof(b) && cfgtext_hex_read(v, b, c->len) && prefs.putBytes(c->nvs, b, c->len); break;
        }
        done += ok;
    }
    if (open) prefs.end();
    free(t);
    return done;
}

// At boot, before loadSettings(): something may save the settings during the start-up.
void versionCheck()
{
    prefs.begin("rs41ver", true);
    if (prefs.isKey("fw")) prefs.getString("fw", verPrev, sizeof(verPrev));
    prefs.end();
    prefs.begin("rs41poc", true);
    nvsHadSettings = prefs.isKey("freq");
    prefs.end();
    if (!strcmp(verPrev, FW_NAME)) return;
    if (!nvsHadSettings && !(sdOk && SD.exists(settingsPath))) return verSave(); // a new T-Deck: nothing to keep
    verPending = true;
}

static void restartWith(const char *msg)
{
    setMsg(msg);
    drawUi();
    logLine(logPath, msg);
    delay(1500);
    ESP.restart();
}

// End of setup: Keep your settings? Yes in focus.
void versionAsk()
{
    char l1[48];
    snprintf(l1, sizeof(l1), "New version v-%s", FW_NAME);
    askOpen(ASK_NEW_VERSION, l1, "Keep your settings?\nNo: factory settings");
    askYes = true;
}

// No to "Keep your settings?": what is lost, No in focus; No here goes back to the first question.
void versionAskNo()
{
    askOpen(ASK_NEW_VERSION_NO, "Factory settings: are you sure?",
            "Lost: Wi-Fi in use, callsign,\npasswords, uploads, all settings.\n"
            "Saved networks, maps, logs stay");
}

void versionAnswer(bool keep)
{
    verPending = false;
    verSave();
    if (keep && nvsHadSettings) {
        cfgBakDirtyMs = millis() | 1;
        return setMsg("settings kept");
    }
    if (keep) { // the flash wiped them: from the copy on the SD card
        if (cfgRestoreFromSd() > 0) return restartWith("settings restored, restarting");
        cfgBakDirtyMs = millis() | 1;
        return setMsg("settings copy unreadable: defaults");
    }
    nvsClear("rs41poc");
    nvsClear("rs41pre");
    if (sdOk && SD.exists(settingsPath)) { // kept aside for second thoughts
        char old[56];
        snprintf(old, sizeof(old), "%s/settings-old.txt", sdDir);
        SD.remove(old);
        SD.rename(settingsPath, old);
    }
    restartWith("factory settings, restarting");
}

// Settings backup on the SD card (<build folder>/backup): the settings and the files the user edits. Reset to
// default leaves it; copied to another T-Deck's SD card it moves the settings there.
static const char *const BACKUP_FILES[] = {"settings.txt", "wifi.txt", "presets.txt", "aprsfi.txt"};

static bool sdCopy(const char *from, const char *to)
{
    File in = SD.open(from, FILE_READ);
    if (!in) return false;
    File out = SD.open(to, FILE_WRITE);
    if (!out) {
        in.close();
        return false;
    }
    uint8_t b[512];
    bool ok = true;
    for (int n; ok && (n = in.read(b, sizeof(b))) > 0;) ok = out.write(b, n) == (size_t)n;
    in.close();
    out.close();
    return ok;
}

static int8_t backupKnown = -1; // the settings page asks at every redraw: the SD card is read once
bool backupHave()
{
    if (backupKnown < 0) {
        char p[64];
        snprintf(p, sizeof(p), "%s/backup/settings.txt", sdDir);
        backupKnown = sdOk && SD.exists(p);
    }
    return backupKnown;
}

void backupNow()
{
    if (!sdOk) return setMsg("no SD card: backup not made");
    if (!cfgBakWrite()) return setMsg("SD card error: backup not made"); // settings.txt up to date first
    char dir[48], from[64], to[64];
    snprintf(dir, sizeof(dir), "%s/backup", sdDir);
    if (!SD.exists(dir)) SD.mkdir(dir);
    int n = 0;
    for (const char *f : BACKUP_FILES) {
        snprintf(from, sizeof(from), "%s/%s", sdDir, f);
        snprintf(to, sizeof(to), "%s/%s", dir, f);
        SD.remove(to);
        if (SD.exists(from) && sdCopy(from, to)) n++;
    }
    backupKnown = -1;
    logLine(logPath, "# settings backup made");
    setMsgf("backup made: %d files in %s", n, "backup");
}

// The backup's files back in place, its settings into the NVS (the current ones cleared first), then a restart.
void restoreNow()
{
    if (!backupHave()) return setMsg("no backup on the SD card");
    char from[64], to[64];
    for (const char *f : BACKUP_FILES) {
        snprintf(from, sizeof(from), "%s/backup/%s", sdDir, f);
        snprintf(to, sizeof(to), "%s/%s", sdDir, f);
        if (!SD.exists(from)) continue;
        SD.remove(to);
        sdCopy(from, to);
    }
    nvsClear("rs41poc");
    nvsClear("rs41pre");
    int n = cfgRestoreFromSd();
    verSave();
    restartWith(n > 0 ? "backup restored, restarting" : "backup unreadable: factory settings, restarting");
}

// Reset to default: all settings and saved data; maps, logs, tracks, SondeHub JSON and the backup stay.
void factoryResetNow()
{
    static const char *const NS[] = {"rs41poc", "rs41pre", "rs41last", "rs41me", "rs41gps", "rs41shp"};
    for (const char *n : NS) nvsClear(n);
    nvsClear("nvs.net80211"); // the network the Wi-Fi library kept on its own before WiFi.persistent(false)
    verSave();                   // no version question after the restart
    if (sdOk) {
        static const char *const F[] = {"settings.txt", "settings-old.txt", "settings.tmp", "wifi.txt",
                                        "presets.txt",  "aprsfi.txt",       "gpsdb.ubx"};
        char path[64];
        for (const char *x : F) {
            snprintf(path, sizeof(path), "%s/%s", sdDir, x);
            SD.remove(path);
        }
    }
    restartWith("factory reset, restarting");
}

const char *const SET_NAME[SET_ROWS] = {"Frame sound",    "Raw frame log",         "Wi-Fi name",
                                               "Wi-Fi password", "Callsign",              "SondeHub upload",
                                               "Only sondes in flight", "Send my position", "Debug server",
                                               "Hunting apps",   "Touch screen",          "Internet via Wi-Fi",
                                               "Time zone",      "Screen brightness",     "Keyboard light",
                                               "Theme",          "Screen timeout",        "Full frames",
                                               "Sonde type",     "Frequency preset",      "About",
                                               "Volume",         "Frame volume",          "Screen dimming",
                                               "Daylight saving", "Scan networks",       "Station",
                                               "radiosondy.info upload", "APRS passcode", "Mobile update",
                                               "Fixed update",    "Mobile icon",           "Saved networks",
                                               "Auto lock",       "Trackball speed",       "aprs.fi upload",
                                               "aprs.fi comment", "GPS fix wait",          "Min distance",
                                               "Web password",    "Launch predictions",    "SondeHub JSON log",
                                               "Web interface",   "Receiver bandwidth"
#if PRED_SERVER
                                               , "Prediction server", "Server URL", "Server token"
#else
                                               , "", "", ""
#endif
                                               , "Wi-Fi power save", "Near radius", "Landed radius", "GPS reset",
                                               "Wi-Fi status", "SondeHub predictions", "Prediction winds",
                                               "Net sonde predict", "Reset to default", "Backup settings",
                                               "Restore backup"
};

// Value of every settings row, through val(item, colour, text): drawn by drawSettings, sent by /api/settings.
void settingsValues(const std::function<void(int, uint16_t, const char *)> &val)
{
    static const char *const APPS[3] = {"off", "Bluetooth", "BT + Wi-Fi"};
    char b[96];
    UploaderStatus st;
    uploader_status(&st);
    val(0, cfg.fvol ? UI_DIM : UI_LABEL, cfg.sound ? "pitch beep" : "soft tick");
    snprintf(b, sizeof(b), cfg.vol ? "%u" : "%u  mute", cfg.vol);
    val(21, cfg.vol ? UI_DIM : UI_LABEL, b);
    snprintf(b, sizeof(b), cfg.fvol ? "%u" : "%u  mute", cfg.fvol);
    val(22, cfg.fvol ? UI_DIM : UI_LABEL, b);
    {
        static const char *const DIML[4] = {"screen off", "light", "medium", "strong"};
        val(23, cfg.dimLvl ? UI_ACCENT : UI_DIM, DIML[cfg.dimLvl]);
    }
    val(1, cfg.rawLog ? UI_ACCENT : UI_DIM, cfg.rawLog ? "on" : "off");
    snprintf(b, sizeof(b), "%.18s", cfg.ssid[0] ? cfg.ssid : "not set");
    val(2, cfg.ssid[0] ? UI_DIM : UI_LABEL, b);
    val(3, cfg.pass[0] ? UI_DIM : UI_LABEL, cfg.pass[0] ? "change" : "set");
    // Only the state, in the colours of every row (on: accent, the rest dim); the details in its window.
    val(51, st.wifiConnected ? UI_ACCENT : UI_DIM,
        !cfg.ssid[0] ? "no network" : !st.wifiOn ? "off" : st.wifiConnected ? "connected" : "connecting");
    val(25, UI_ACCENT, "search");
    if (nWifiSaved) snprintf(b, sizeof(b), "%d saved", nWifiSaved);
    val(32, nWifiSaved ? UI_DIM : UI_LABEL, nWifiSaved ? b : "none");
    val(4, cfg.call[0] ? UI_DIM : UI_LABEL, cfg.call[0] ? cfg.call : "not set");
    if (!SH_TELEMETRY_APPROVED) val(5, UI_LINE, "awaiting approval");
    else val(5, cfg.shUpload ? UI_ACCENT : UI_DIM, cfg.shUpload ? "on" : "off"); // as every row: on accent, off dim
    val(41, cfg.shLog ? UI_ACCENT : UI_DIM, cfg.shLog ? "on" : "off");
    val(6, cfg.shFlightOnly ? UI_ACCENT : UI_DIM, cfg.shFlightOnly ? "on" : "off");
    if (cfg.sharePos == POS_SH && !SH_TELEMETRY_APPROVED) val(7, UI_LINE, "SondeHub (n/a)");
    else val(7, cfg.sharePos ? UI_ACCENT : UI_DIM, POS_NAME[cfg.sharePos]);
    val(26, UI_DIM, cfg.shMobile ? "mobile" : "fixed");
    val(27, cfg.aprsUp ? UI_ACCENT : UI_DIM, cfg.aprsUp ? "on" : "off");
    val(28, cfg.aprsPass >= 0 ? UI_DIM : UI_LABEL, cfg.aprsPass >= 0 ? "change" : "set");
    snprintf(b, sizeof(b), STA_MOB_S[cfg.staMob] < 60 ? "%u s" : "%u min",
             STA_MOB_S[cfg.staMob] < 60 ? STA_MOB_S[cfg.staMob] : STA_MOB_S[cfg.staMob] / 60);
    val(29, cfg.shMobile ? UI_DIM : UI_LABEL, b);
    snprintf(b, sizeof(b), "%u min", STA_FIX_MIN[cfg.staFix]);
    val(30, cfg.shMobile ? UI_LABEL : UI_DIM, b);
    val(31, cfg.shMobile ? UI_DIM : UI_LABEL, APRS_MOBILE_NAME[cfg.mobIcon]);
    val(35, cfg.aprsFi ? UI_ACCENT : UI_DIM, cfg.aprsFi ? "on" : "off");
    val(40, UI_DIM, LAUNCH_H_NAME[cfg.launchH]);
    val(52, cfg.shLive ? UI_ACCENT : UI_DIM, cfg.shLive ? "on" : "off");
    val(53, cfg.predWinds == NET_WINDS_SONDE ? UI_DIM : UI_ACCENT, PRED_WINDS_NAME[cfg.predWinds]);
    val(54, cfg.netPred ? UI_ACCENT : UI_DIM, cfg.netPred ? "on" : "off");
    val(55, UI_DIM, "all settings");
    val(56, UI_DIM, "to SD card");
    val(57, backupHave() ? UI_ACCENT : UI_DIM, backupHave() ? "from SD card" : "none");
    val(48, UI_DIM, RADIUS_NAME[cfg.nearR]);
    val(49, UI_DIM, RADIUS_NAME[cfg.landR]);
    // With the hunting apps on, the modem sleep is forced on (Bluetooth needs it: pushUploaderCfg).
    val(47, cfg.wifiPs || cfg.apps ? UI_ACCENT : UI_DIM, cfg.wifiPs ? "on" : cfg.apps ? "on (apps)" : "off");
    {
        static const char *const MM[MIN_MOVE_N] = {"off", "200 m", "500 m", "1 km"};
        val(37, UI_DIM, FIX_WAIT_NAME[cfg.fixWait]);
        val(38, cfg.minMove ? UI_ACCENT : UI_DIM, MM[cfg.minMove]);
    }
    val(36, cfg.aprsFiCmt ? UI_ACCENT : UI_DIM, cfg.aprsFiCmt ? "on" : "off");
    val(8, cfg.dbgServer ? UI_ACCENT : UI_DIM, !cfg.dbgServer ? "off" : st.wifiConnected ? "on, /debug" : "connecting");
    val(42, cfg.webUi ? UI_ACCENT : UI_DIM, !cfg.webUi ? "off" : st.wifiConnected ? st.ip : "connecting");
    if (gpsSeen) snprintf(b, sizeof(b), "%s %lu", gps_model_name(gpsModel), (unsigned long)gpsBaud);
    val(50, gpsSeen ? UI_DIM : UI_WARN, gpsSeen ? b : gpsAutoReset ? "not found" : "searching");
    val(39, strcmp(cfg.dbgPass, DEBUG_PASS_DEFAULT) ? UI_DIM : UI_WARN,
        strcmp(cfg.dbgPass, DEBUG_PASS_DEFAULT) ? "changed" : "default");
    val(9, cfg.apps ? UI_ACCENT : UI_DIM, APPS[cfg.apps]);
    val(10, input_touch_ok() && cfg.touch ? UI_ACCENT : UI_DIM, !input_touch_ok() ? "not found" : cfg.touch ? "on" : "off");
    {
        char clk[12], z[12];
        localClock(clk, sizeof(clk), false);
        tz_offset_name(cfg.tzMin, z, sizeof(z));
        snprintf(b, sizeof(b), "%s  %s", z, clk);
        val(12, UI_DIM, b);
        val(24, cfg.dst == TZ_DST_EU ? UI_DIM : UI_ACCENT, dstName());
    }
    {
        val(13, UI_DIM, BRIGHT_NAME[cfg.bright]);
        val(14, UI_LABEL, "Alt+B");
        val(15, UI_DIM, th->name);
        static const char *const DIMN[4] = {"always on", "1 min", "5 min", "10 min"};
        val(16, UI_DIM, DIMN[cfg.dim]);
        static const char *const ALN[4] = {"off", "1 min", "2 min", "5 min"};
        val(33, cfg.autoLock ? UI_ACCENT : UI_DIM, ALN[cfg.autoLock]);
        val(34, cfg.tbSpeed ? UI_ACCENT : UI_DIM, TB_NAME[cfg.tbSpeed]);
        val(17, cfg.fullFrames ? UI_ACCENT : UI_DIM, cfg.fullFrames ? "on" : "off");
        snprintf(b, sizeof(b), "%.1f kHz%s", Sx1262::BW_KHZ[cfg.bwIdx], cfg.bwIdx == BW_DEFAULT ? "" : " (default 14.6)");
        val(43, cfg.bwIdx == BW_DEFAULT ? UI_LABEL : UI_WARN, b);
#if PRED_SERVER
        val(44, cfg.psOn ? UI_BAD : UI_DIM, cfg.psOn ? "on" : "off");
        val(45, cfg.psUrl[0] ? UI_DIM : UI_LABEL, cfg.psUrl[0] ? "change" : "set"); // not shown: screenshots
        val(46, cfg.psTok[0] ? UI_DIM : UI_LABEL, cfg.psTok[0] ? "change" : "set");
#endif
        if (cfg.stype == ST_AUTO) snprintf(b, sizeof(b), "auto (%s)", sonde_type_name(rxType));
        else snprintf(b, sizeof(b), "%s", sonde_type_name(cfg.stype));
        val(18, cfg.stype == ST_AUTO ? UI_DIM : UI_ACCENT, b);
        int pi = activePreset();
        if (pi >= 0) snprintf(b, sizeof(b), "%.16s", plist[pi].name[0] ? plist[pi].name : sonde_type_name(plist[pi].type));
        else snprintf(b, sizeof(b), nPlist ? "auto (%d in list)" : "none", nPlist);
        val(19, pi >= 0 ? UI_ACCENT : UI_DIM, b);
        val(20, UI_LABEL, ABOUT_AUTHOR);
    }
    {
        bool fresh = st.netOkS >= 0 && st.netOkS < 300; // a server answered in the last 5 min
        const char *t = !cfg.net               ? "off"
                        : !st.wifiConnected    ? "connecting"
                        : fresh && netTimeOk() ? "online"
                        : st.netFails          ? "no internet"
                        : fresh                ? "no time yet"
                                               : "connected";
        val(11, !cfg.net ? UI_DIM : st.netFails && !fresh ? UI_WARN : UI_ACCENT, t);
    }
}

// ---- Settings page: typed text, Enter, digits and clicks on the rows ----

// Text fields: empty input keeps the old value, a single '-' clears it.
// fromDevice: typed on the T-Deck (a Wi-Fi password is then tried in the "Connecting to" window); the web
// page sets its rows as they are.
void applyText(bool fromDevice)
{
    String in = textInput;
    in.trim();
    bool picked = fromDevice && editKind == 3 && wifiPickSsid[0]; // a new network: an empty password is a try too
    if (in.length() == 0 && !picked) return;
    if (in == "-") in = "";
    if (editKind == 2) {
        if (in.length() > 32) return setMsg("Wi-Fi name too long");
        snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", in.c_str());
    } else if (editKind == 3) {
        if (fromDevice) wifiTrialKeepPrev();
        if (picked) snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", wifiPickSsid);
        wifiPickSsid[0] = 0;
        snprintf(cfg.pass, sizeof(cfg.pass), "%s", in.c_str());
    } else if (editKind == 8) { // '-' goes back to the default
        if (in.length() >= sizeof(cfg.dbgPass)) return setMsg("web password: up to 23 characters");
        snprintf(cfg.dbgPass, sizeof(cfg.dbgPass), "%s", in.length() ? in.c_str() : DEBUG_PASS_DEFAULT);
        saveSettings();
        return setMsg(in.length() ? "web password saved" : "web password: back to the default");
#if PRED_SERVER
    } else if (editKind == 9) {
        if (in.length() >= sizeof(cfg.psUrl)) return setMsg("URL: up to 99 characters");
        snprintf(cfg.psUrl, sizeof(cfg.psUrl), "%s", in.c_str());
        if (!cfg.psUrl[0]) cfg.psOn = false;
    } else if (editKind == 10) {
        if (in.length() >= sizeof(cfg.psTok)) return setMsg("token: up to 99 characters");
        snprintf(cfg.psTok, sizeof(cfg.psTok), "%s", in.c_str());
        if (!cfg.psTok[0]) cfg.psOn = false;
#endif
    } else {
        in.toUpperCase(); // the same callsign serves SondeHub and radiosondy.info (APRS wants capitals)
        if (in.length() && !sh_callsign_ok(in.c_str())) return setMsg("callsign: 3-15 letters, digits, - _");
        snprintf(cfg.call, sizeof(cfg.call), "%s", in.c_str());
    }
    if (!cfg.ssid[0] || !sh_callsign_ok(cfg.call)) cfg.shUpload = false;
    if (!aprsReady()) cfg.aprsUp = cfg.aprsFi = false; // a new callsign needs its own passcode
    settingDone();
    setMsg("saved");
    if (fromDevice && editKind == 3) wifiTrialStart(); // tried now, then the question to save it
}

static void settingsToggle(int item);

// Next value of a setting that takes turns, with its message; saved at once.
static void cycleSetting(uint8_t &v, int n, const char *const *msg)
{
    v = (uint8_t)((v + 1) % n);
    setMsg(msg[v]);
    saveSettings();
}

// The same with the message made of a format and the value name the settings row shows.
static void cycleNamed(uint8_t &v, int n, const char *const *names, const char *fmt)
{
    v = (uint8_t)((v + 1) % n);
    setMsgf(fmt, names[v]);
    saveSettings();
}

// GPS speeds now and after the reset, in the question.
static void askGpsReset()
{
    char b[160];
    size_t k = 0;
    auto add = [&](const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(b + k, sizeof(b) - k, fmt, ap);
        va_end(ap);
        if (w > 0) k = k + w < sizeof(b) ? k + w : sizeof(b) - 1;
    };
    if (!gpsSeen) add("GPS not heard at any speed\n");
    else {
        add("Now: %s at %lu baud\n", gps_model_name(gpsModel), (unsigned long)gpsBaud);
        if (gpsFoundBaud && gpsFoundBaud != gpsBaud) add("Found at: %lu baud\n", (unsigned long)gpsFoundBaud);
        if (gpsSavedBaud > 0) add("Saved for power-on: %ld baud\n", (long)gpsSavedBaud);
        else if (gpsSavedBaud == 0) add("Saved for power-on: none\n");
        else add("Saved for power-on: unknown\n");
    }
    if (gpsSeen && gpsModel == GPS_MODEL_UBLOX) add("After: 38400 baud, nothing saved");
    else if (gpsSeen && gpsModel == GPS_MODEL_L76K) add("After: 9600 baud, slower next fix");
    else add("After: 38400 (u-blox) or 9600 (L76K)");
    askOpen(ASK_GPS_RESET, "Reset GPS to factory settings?", b);
}

void settingsAction(int item)
{
    if (item < 0 || item >= SET_ROWS) return;
    int r = setRowOf(item);
    if (r >= 0) setFocus = r;
#if PRED_SERVER
    if (item == 44) {
        if (cfg.psOn) {
            cfg.psOn = false;
            return settingDone("prediction server off");
        }
        if (needSsid()) return;
        if (!cfg.psUrl[0] || !cfg.psTok[0]) return setMsg("server URL and token first");
        return askOpen(ASK_UPLOAD_PS, "Send data to the prediction server?", "Are you sure? Real flights only");
    }
    if (item == 45) {
        startEdit(9);
        return setMsg("server URL, e.g. https://host:port");
    }
    if (item == 46) {
        startEdit(10);
        return setMsg("server token, Enter saves, - clears");
    }
#endif
    if (item == 43) { // filters below 7 kHz cut the RS41 signal: the list goes 9.7 ... 39 kHz
        cfg.bwIdx = (uint8_t)((cfg.bwIdx + 1) % Sx1262::BW_COUNT);
        if (Sx1262::BW_KHZ[cfg.bwIdx] < 7.0f) cfg.bwIdx = 3;
        radioChanged();
        return setMsgf("bandwidth %.1f kHz%s", Sx1262::BW_KHZ[cfg.bwIdx],
                       cfg.bwIdx == BW_DEFAULT ? " (default)" : " (default 14.6)");
    }
    if (item == 42) {
        if (!cfg.webUi && needSsid()) return;
        toggleSetting(cfg.webUi, "web interface on (user tdeck)", "web interface off");
        return;
    }
    if (item < 10) return settingsToggle(item);
    if (item == 13) {
        cycleNamed(cfg.bright, 5, BRIGHT_NAME, "brightness %s");
        blSet(BL_LEVEL[cfg.bright]);
        return;
    }
    if (item == 16) {
        static const char *const M[4] = {"screen always on", "screen off after 1 min", "screen off after 5 min",
                                         "screen off after 10 min"};
        return cycleSetting(cfg.dim, 4, M);
    }
    if (item == 17) {
        cfg.fullFrames = !cfg.fullFrames;
        cap.setFullFrames(cfg.fullFrames);
        setMsg(cfg.fullFrames ? "full frames on: 320/518 bytes" : "full frames off: 255 + erasures");
        saveSettings();
        return;
    }
    if (item == 21 || item == 22) { // volume 0-9, a sample at the new level
        uint8_t &v = item == 21 ? cfg.vol : cfg.fvol;
        v = (v + 1) % 10;
        saveSettings();
        if (item == 21) audio_beep(1200, 60);
        else if (cfg.sound) audio_frame_beep(1200, 40);
        else audio_tick();
        return;
    }
    if (item == 34) {
        cycleNamed(cfg.tbSpeed, 3, TB_NAME, "trackball: %s");
        input_set_trackball_step(TB_EDGES[cfg.tbSpeed]);
        return;
    }
    if (item == 33) {
        static const char *const M[4] = {"auto lock off (trackball 1.5 s locks)", "auto lock after 1 min without input",
                                         "auto lock after 2 min without input", "auto lock after 5 min without input"};
        return cycleSetting(cfg.autoLock, 4, M);
    }
    if (item == 23) {
        static const char *const M[4] = {"screen timeout: screen off", "screen timeout: dimmed a little",
                                         "screen timeout: dimmed more", "screen timeout: dimmed most"};
        return cycleSetting(cfg.dimLvl, 4, M);
    }
    if (item == 18) return cycleSondeType();
    if (item == 19) {
        openPresetList(false);
        return;
    }
    if (item == 50) return askGpsReset();
    if (item == 55)
        return askOpen(ASK_FACTORY1, "Reset to default: are you sure?",
                       "Deletes all settings, saved networks,\npresets and GPS data. Maps, logs,\ntracks, JSON and the backup stay");
    if (item == 56)
        return backupHave() ? askOpen(ASK_BACKUP, "Replace the backup?",
                                      "Settings, saved networks, presets\nand aprs.fi texts, now")
                            : backupNow();
    if (item == 57)
        return backupHave() ? askOpen(ASK_RESTORE, "Restore the backup?",
                                      "Settings, saved networks, presets\nand aprs.fi texts. Then a restart")
                            : setMsg("no backup: Backup settings first");
    if (item == 20) {
        aboutOpen = true;
        return;
    }
    if (item == 51) {
        wifiStatOpen = true;
        return;
    }
    if (item == 15) {
        cfg.theme = (cfg.theme + 1) % THEME_COUNT;
        th = &THEMES[cfg.theme];
        setMsgf("theme: %s", th->name);
        saveSettings();
        return;
    }
    if (item == 14) // reminder only: the keyboard handles Alt+B itself, the key never reaches this firmware
        return setMsg("keyboard light: hold Alt and press B");
    if (item == 25) return wifiScan();
    if (item == 32) return savedOpenList();
    if (item == 35) {
        if (cfg.aprsFi) {
            cfg.aprsFi = false;
            settingDone("aprs.fi upload off");
            return;
        }
        if (const char *m = aprsMissing()) return setMsg(m);
        if (!posTo(POS_FI)) return setMsg("Send my position: all or aprs.fi first");
        return askOpen(ASK_UPLOAD_APRSFI, "Show your position on aprs.fi?", "Are you sure? Everyone can see it");
    }
    if (item == 36) {
        toggleSetting(cfg.aprsFiCmt, "aprs.fi: comment on (aprsfi.txt)", "aprs.fi: position only, no comment");
        return;
    }
    if (item == 27) {
        if (cfg.aprsUp) {
            cfg.aprsUp = false;
            settingDone("radiosondy.info upload off");
            return;
        }
        if (const char *m = aprsMissing()) return setMsg(m);
        return askOpen(ASK_UPLOAD_APRS, "Send data to radiosondy.info?", "Are you sure? Real flights only");
    }
    if (item == 28) return startEdit(7);
    if (item == 39) {
        startEdit(8);
        return setMsg("web password: Enter saves, - default");
    }
    if (item == 31) {
        cfg.mobIcon = (cfg.mobIcon + 1) % APRS_MOBILE_ICONS;
        setMsgf("radiosondy.info icon: %s", APRS_MOBILE_NAME[cfg.mobIcon]);
        settingDone();
        return;
    }
    if (item == 29) {
        cfg.staMob = (cfg.staMob + 1) % STA_MOB_N;
        if (STA_MOB_S[cfg.staMob] < 60) setMsgf("mobile station: position every %u s", STA_MOB_S[cfg.staMob]);
        else setMsgf("mobile station: position every %u min", STA_MOB_S[cfg.staMob] / 60);
        settingDone();
        return;
    }
    if (item == 40) {
        cycleNamed(cfg.launchH, LAUNCH_H_N, LAUNCH_H_NAME, "next launches: %s");
        launchGen++; // the open tab follows at once
        return;
    }
    if (item == 48) return cycleNamed(cfg.nearR, RADIUS_N, RADIUS_NAME, "Near: sondes within %s");
    if (item == 49) return cycleNamed(cfg.landR, RADIUS_N, RADIUS_NAME, "Landed: sondes within %s");
    if (item == 52) {
        cfg.shLive = !cfg.shLive;
        setMsg(cfg.shLive ? "SondeHub predictions: on (live)" : "SondeHub predictions: off");
        saveSettings();
        return;
    }
    if (item == 53) {
        static const char *const M[NET_WINDS_N] = {"winds: auto (Open-Meteo below)", "winds: sonde only, no Open-Meteo",
                                                   "winds: SondeHub first, else auto"}; // fit the status bar
        cfg.predWinds = (uint8_t)((cfg.predWinds + 1) % NET_WINDS_N);
        setMsg(M[cfg.predWinds]);
        saveSettings();
        return;
    }
    if (item == 54) {
        cfg.netPred = !cfg.netPred;
        if (!cfg.netPred && track.fromNet) pred.ok = false;
        setMsg(cfg.netPred ? "net sondes: own point on" : "net sondes: own point off");
        saveSettings();
        return;
    }
    if (item == 41) {
        cfg.shLog = !cfg.shLog;
        setMsg(cfg.shLog ? "SondeHub JSON kept on the SD" : "SondeHub JSON log off");
        saveSettings();
        return;
    }
    if (item == 37) {
        return cycleNamed(cfg.fixWait, FIX_WAIT_N, FIX_WAIT_NAME, "position after %s of good GPS fix");
    }
    if (item == 38) {
        static const char *const M[MIN_MOVE_N] = {"mobile: position at every update", "mobile: new position after 200 m",
                                                  "mobile: new position after 500 m", "mobile: new position after 1 km"};
        cycleSetting(cfg.minMove, MIN_MOVE_N, M);
        pushUploaderCfg();
        return;
    }
    if (item == 30) {
        cfg.staFix = (cfg.staFix + 1) % STA_FIX_N;
        setMsgf("fixed station: position every %u min", STA_FIX_MIN[cfg.staFix]);
        settingDone();
        return;
    }
    if (item == 47) {
        toggleSetting(cfg.wifiPs, "Wi-Fi power save on (link may drop)",
                      cfg.apps ? "power save stays on (Hunting apps)" : "Wi-Fi power save off: steadier link");
        return;
    }
    if (item == 26) {
        toggleSetting(cfg.shMobile, "station: mobile, shown as a chase car", "station: fixed receiver");
        return;
    }
    if (item == 12) { // list of the zones, on the current one
        tzOpen = true;
        tzFocus = tz_zone_index(cfg.tzMin);
        return;
    }
    if (item == 24) {
        static const char *const M[TZ_DST_COUNT] = {"daylight saving: off", "daylight saving: on (+1 h)",
                                                    "daylight saving: automatic, European dates"};
        return cycleSetting(cfg.dst, TZ_DST_COUNT, M);
    }
    if (item == 11) {
        if (!cfg.net && needSsid()) return;
        toggleSetting(cfg.net, "internet on: time, GPS aid, no upload", "internet off");
        return;
    }
    if (item == 10) {
        if (!input_touch_ok()) return setMsg("no touch controller found");
        cfg.touch = !cfg.touch;
        input_set_touch(cfg.touch);
        setMsg(cfg.touch ? "touch screen on" : "touch screen off");
        saveSettings();
    }
}

// Yes in the SondeHub question.
void uploadOn()
{
    if (!SH_TELEMETRY_APPROVED) return;
    if (!cfg.ssid[0] || !sh_callsign_ok(cfg.call)) return setMsg("set Wi-Fi name and callsign first");
    cfg.shUpload = true;
    settingDone("SondeHub ON: real flights only!");
}

// Yes in the aprs.fi question.
void aprsFiOn()
{
    if (const char *m = aprsMissing()) return setMsg(m);
    cfg.aprsFi = true;
    aprsFiLoad(); // texts edited on the PC since the start
    settingDone("aprs.fi ON: your position is public");
}

// Yes in the radiosondy.info question.
void aprsOn()
{
    if (const char *m = aprsMissing()) return setMsg(m);
    cfg.aprsUp = true;
    settingDone("radiosondy.info ON: real flights only!");
}

// APRS passcode entry: digits only; empty keeps the old one, '-' clears it.
void setAprsPass(const String &typed)
{
    String in = typed;
    in.trim();
    if (!in.length()) return;
    if (in == "-") {
        cfg.aprsPass = -1;
        cfg.aprsUp = cfg.aprsFi = false;
    } else {
        for (unsigned i = 0; i < in.length(); i++)
            if (in[i] < '0' || in[i] > '9') return setMsg("APRS passcode: digits only");
        long v = in.toInt();
        if (in.length() > 5 || v > 32767) return setMsg("APRS passcode: 0-32767");
        cfg.aprsPass = (int32_t)v;
        if (!aprsReady()) cfg.aprsUp = cfg.aprsFi = false;
    }
    settingDone();
    if (cfg.aprsPass >= 0 && cfg.call[0] && cfg.aprsPass != aprs_passcode(cfg.call))
        return setMsg("saved, but wrong for the callsign");
    setMsg("saved");
}

// Items 0-9: frame sound, raw log, Wi-Fi name and password, callsign, SondeHub (3), debug server, apps.
static void settingsToggle(int item)
{
    switch (item) {
    case 0: // tick or pitch beep: a sample at the frame volume
        cfg.sound = !cfg.sound;
        if (cfg.sound) audio_frame_beep(1400, 40);
        else audio_tick();
        break;
    case 1: cfg.rawLog = !cfg.rawLog; break;
    case 2:
    case 3:
    case 4:
        startEdit((uint8_t)item);
        return;
    case 5:
        if (!SH_TELEMETRY_APPROVED) {
            shInfoOpen = true;
            return;
        }
        if (!cfg.shUpload && (!cfg.ssid[0] || !sh_callsign_ok(cfg.call))) {
            return setMsg("set Wi-Fi name and callsign first");
        }
        if (!cfg.shUpload) return askOpen(ASK_UPLOAD_SH, "Send data to SondeHub?", "Are you sure? Real flights only");
        cfg.shUpload = false;
        setMsg("SondeHub upload off");
        break;
    case 6: cfg.shFlightOnly = !cfg.shFlightOnly; break;
    case 7: {
        static const char *const MSG[POS_N] = {"my position: shared nowhere", "my position: SondeHub, radiosondy, aprs.fi",
                                               "my position: SondeHub only", "my position: radiosondy.info only",
                                               "my position: aprs.fi only"};
        cfg.sharePos = (cfg.sharePos + 1) % POS_N;
        if (cfg.sharePos == POS_SH && !SH_TELEMETRY_APPROVED) {
            cfg.sharePos = POS_RS; // not available yet: the info page says why, the choice goes on
            shInfoOpen = true;
        }
        setMsg(MSG[cfg.sharePos]);
        break;
    }
    case 8:
        if (!cfg.dbgServer && needSsid()) return;
        cfg.dbgServer = !cfg.dbgServer;
        setMsg(cfg.dbgServer ? "debug server on: trusted Wi-Fi only" : "debug server off");
        break;
    case 9:
        cfg.apps = (cfg.apps + 1) % 3;
        if (cfg.apps == 2 && !cfg.ssid[0]) cfg.apps = 0; // the Wi-Fi link needs a network
        // The apps can upload to SondeHub on their own: remind to check that in the app.
        setMsg(cfg.apps ? "apps on: SondeHub off in the app" : "hunting apps off");
        break;
    default: return;
    }
    settingDone();
}

// Digit k: row 1-9 or 10 (key 0) of the current tab; nothing in a tab of more than ten rows.
void settingsKey(char k)
{
    if (SET_TAB_N[setTab] > 10) return;
    int r = k == '0' ? 9 : k - '1';
    if (r >= 0 && r < SET_TAB_N[setTab]) settingsAction(SET_TAB_ITEMS[setTab][r]);
}
