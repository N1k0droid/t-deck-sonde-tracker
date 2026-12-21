// T-Deck SondeTracker - Wi-Fi debug server and web interface (pages, JSON API), split from main.cpp.
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.h"
#include "webui_gz.h" // the web page, gzip-compressed at build time by tools/web_gz.py

// ---- Wi-Fi debug server: same functions as the USB console, over HTTP ----
// GET /status  /shot.bmp  /log  /key?k=<chars>  /key?name=enter|bksp|esc

// The stock handleClient() parses a request as soon as its first byte is there and then waits 1 s for each
// missing header line: a client that sent half a request stopped the loop, radio included, for 10 s
// (21/12/2026). Here the request is parsed once its bytes stop arriving (30 ms, never blocking), and a GET
// (no body) is read with a short timeout. POSTs (uploads) keep the stock timeout.
class TdeckWebServer : public WebServer {
  public:
    using WebServer::WebServer;
    void handleClient()
    {
        if (_currentStatus == HC_NONE) {
            WiFiClient client = _server.available();
            if (!client) return;
            _currentClient = client;
            _currentStatus = HC_WAIT_READ;
            _statusChange = millis();
            rxSeen = 0;
        }
        bool keep = false;
        if (_currentStatus == HC_WAIT_READ && _currentClient.connected()) {
            int n = _currentClient.available();
            bool waited = millis() - _statusChange > HTTP_MAX_DATA_WAIT;
            if (n <= 0) {
                keep = !waited;
            } else if (!waited && (n != rxSeen || millis() - rxSeenMs < 30)) {
                if (n != rxSeen) rxSeen = n, rxSeenMs = millis();
                keep = true;
            } else {
                Stream &st = _currentClient; // Stream::setTimeout takes ms (WiFiClient's takes seconds)
                st.setTimeout(_currentClient.peek() == 'G' ? 150 : 1000);
                if (_parseRequest(_currentClient)) {
                    _currentClient.setTimeout(HTTP_MAX_SEND_WAIT / 1000);
                    _contentLength = CONTENT_LENGTH_NOT_SET;
                    _handleRequest();
                }
            }
        }
        if (!keep) {
            _currentClient = WiFiClient();
            _currentStatus = HC_NONE;
            _currentUpload.reset();
        }
    }

  private:
    int rxSeen = 0;
    uint32_t rxSeenMs = 0;
};
static TdeckWebServer web(80);
static bool webRunning = false;

static void webStatus()
{
    StreamString t;
    statusText(t);
    web.send(200, "text/plain", t);
}

// The ring copied once into a buffer in PSRAM and sent with its length (no String growing line by line).
static void webLog()
{
    static char *t = nullptr;
    if (!t) t = (char *)ps_malloc(LOG_RING_LINES * LOG_RING_LEN + 1);
    if (!t || !logRing) return web.send(200, "text/plain", "");
    size_t n = 0;
    for (int i = 0; i < logRingCount; i++) {
        const char *line = logRing + ((logRingNext - logRingCount + i + LOG_RING_LINES) % LOG_RING_LINES) * LOG_RING_LEN;
        size_t l = strnlen(line, LOG_RING_LEN - 1);
        memcpy(t + n, line, l);
        n += l;
        t[n++] = '\n';
    }
    t[n] = 0;
    web.send_P(200, "text/plain", t, n);
}

// 16-bit BMP (RGB565 bitfields), rows bottom-up, straight from the canvas.
// (The T-Deck panel cannot be read back: its data-out line is not wired, reads return white.)
// Answers longer than a few KB go out in 2 KB pieces with the watchdog fed between them: on a slow Wi-Fi a
// single write may wait up to 10 s per stalled retry, and a whole page or screenshot used to pass the 15 s
// loop watchdog (restart "task-wdt during: web", 24/11/2026). A client that went away ends the answer.
// WebServer::sendContent does not look at how much the socket took: on a busy Wi-Fi a write gave up after
// its retries and the rest of the piece was lost, so /shot.bmp sometimes arrived cut (2 times in 11,
// 25/11/2026). Here every byte is written or the connection is closed (the browser sees an error, not a
// short file).
static bool webWriteAll(const uint8_t *data, size_t len)
{
    WiFiClient c = web.client();
    uint32_t t0 = millis();
    while (len) {
        esp_task_wdt_reset();
        if (!c.connected()) return false;
        size_t k = c.write(data, len);
        data += k;
        len -= k;
        if (!k && millis() - t0 > 12000) {
            logRemember("# web: write stalled, answer dropped");
            c.stop();
            return false;
        }
    }
    esp_task_wdt_reset();
    return true;
}

// One piece of an answer with a known length, or one chunk (chunked = true, CONTENT_LENGTH_UNKNOWN; the
// last empty chunk still goes with web.sendContent("")).
static bool webPiece(const char *data, size_t len, bool chunked = false)
{
    if (!len) return true;
    if (chunked) {
        char h[12];
        int n = snprintf(h, sizeof(h), "%x\r\n", (unsigned)len);
        if (!webWriteAll((const uint8_t *)h, n)) return false;
    }
    if (!webWriteAll((const uint8_t *)data, len)) return false;
    return !chunked || webWriteAll((const uint8_t *)"\r\n", 2);
}

static void webSendBig(const char *type, const char *data, size_t len)
{
    web.setContentLength(len);
    web.send(200, type, "");
    for (size_t off = 0; off < len; off += 2048)
        if (!webPiece(data + off, min((size_t)2048, len - off))) return;
}

static void webShot()
{
    const int w = gfx.width(), h = gfx.height();
    const uint32_t rowBytes = w * 2, dataOfs = 14 + 40 + 12, fileSize = dataOfs + rowBytes * h;
    uint8_t hdr[66] = {0};
    auto le16 = [&](int o, uint16_t v) { hdr[o] = v & 0xFF; hdr[o + 1] = v >> 8; };
    auto le32 = [&](int o, uint32_t v) { for (int i = 0; i < 4; i++) hdr[o + i] = (v >> (8 * i)) & 0xFF; };
    hdr[0] = 'B';
    hdr[1] = 'M';
    le32(2, fileSize);
    le32(10, dataOfs);
    le32(14, 40);
    le32(18, w);
    le32(22, h);
    le16(26, 1);
    le16(28, 16);
    le32(30, 3); // BI_BITFIELDS
    le32(34, rowBytes * h);
    le32(54, 0xF800);
    le32(58, 0x07E0);
    le32(62, 0x001F);
    web.setContentLength(fileSize);
    web.send(200, "image/bmp", "");
    if (!webPiece((const char *)hdr, sizeof(hdr))) return;
    static uint8_t line[320 * 2];
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint16_t v = gfx.readPixel(x, y);
            line[2 * x] = v & 0xFF;
            line[2 * x + 1] = v >> 8;
        }
        if (!webPiece((const char *)line, rowBytes)) return;
    }
}


// Trackball and touch from the PC: /key?name=up|down|left|right|select, /touch?x=&y=[&long=1]
static bool webInputName(const String &n)
{
    static const char *const N[5] = {"up", "down", "left", "right", "select"};
    static const InputType T[5] = {IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_SELECT};
    for (int i = 0; i < 5; i++) {
        if (n == N[i]) {
            input_inject({T[i], 0, 0});
            inputNow();
            return true;
        }
    }
    return false;
}

static void webTouch()
{
    if (!web.hasArg("x") || !web.hasArg("y")) return web.send(400, "text/plain", "use /touch?x=..&y=..[&long=1]\n");
    InputEvent e = {web.hasArg("long") ? IN_LONG : IN_TAP, (int16_t)web.arg("x").toInt(), (int16_t)web.arg("y").toInt()};
    input_inject(e);
    inputNow();
    web.send(200, "text/plain", "OK\n");
}

static void webKey()
{
    if (web.hasArg("name") && webInputName(web.arg("name"))) return web.send(200, "text/plain", "OK\n");
    if (web.hasArg("name") || web.hasArg("code")) {
        int c = keyByName((web.hasArg("name") ? web.arg("name") : web.arg("code")).c_str());
        if (c <= 0) return web.send(400, "text/plain", "name: enter, bksp, esc, space, tab; code: 1-255 or 0x01-0xff\n");
        conKey((char)c);
    } else if (web.hasArg("k")) {
        String k = web.arg("k");
        for (unsigned i = 0; i < k.length(); i++) conKey(k[i]);
    } else {
        return web.send(400, "text/plain", "use /key?k=<chars> or /key?name=enter\n");
    }
    web.send(200, "text/plain", "OK\n");
}

// Who may open a path: the Web interface setting (/ and /api), the Debug server setting, or either (SD files);
// always with the password. Requests that change something (GATE_ACT) also need the X-TDeck header: the
// T-Deck's pages and tools/tdeck_link.py send it, while a browser lets another site add it only after asking
// the T-Deck (CORS preflight, never answered), so links and forms of other pages cannot act with the stored
// password.
enum { GATE_WEB = 1, GATE_DEBUG = 2, GATE_FILES = 3, GATE_ACT = 4 };
static const char GATE_PASS[] = "password needed";

static const char *gateDenied(uint8_t need)
{
    if (!((need & GATE_WEB) && cfg.webUi) && !((need & GATE_DEBUG) && cfg.dbgServer))
        return (need & GATE_FILES) == GATE_DEBUG ? "debug server off" : "web interface off (settings, System tab)";
    if (web.header("Sec-Fetch-Site") == "cross-site") return "requests from other sites refused";
    if (!web.authenticate(DEBUG_USER, cfg.dbgPass)) return GATE_PASS;
    if ((need & GATE_ACT) && !web.hasHeader("X-TDeck")) return "actions only from the T-Deck page";
    return nullptr;
}

// SD files for the debug page: only absolute paths, no "..", never the map tiles (thousands of files).
static bool sdPathOk(const String &p)
{
    String l = p; // the card ignores case: /MAPS is /maps
    l.toLowerCase();
    return p.length() && p[0] == '/' && p.indexOf("..") < 0 && p.indexOf("//") < 0 && !l.startsWith("/maps") &&
           p.length() < 96;
}

// A name typed in the browser for a file on the card: no folders, no hidden files.
static bool sdNameOk(const String &n)
{
    if (!n.length() || n.length() > 64 || n[0] == '.') return false;
    for (char c : n) // no folders, no characters the card or a download header cannot take
        if ((uint8_t)c < 0x20 || strchr("/\\\":*<>?|", c)) return false;
    return true;
}

// /files?dir=/sonde -> one line per entry: name, tab, size in bytes ("-" for a folder).
static void webFiles()
{
    String dir = web.hasArg("dir") ? web.arg("dir") : "/";
    if (!sdOk) return web.send(503, "text/plain", "no SD card\n");
    if (dir != "/" && !sdPathOk(dir)) return web.send(400, "text/plain", "bad folder\n");
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) return web.send(404, "text/plain", "not a folder\n");
    // Sent in chunks of about 1 KB as the folder is read: no growing String for a big folder.
    web.setContentLength(CONTENT_LENGTH_UNKNOWN);
    web.send(200, "text/plain", "");
    static char buf[1024];
    size_t k = 0;
    int n = 0;
    File f = d.openNextFile();
    for (; f && n < 300; f = d.openNextFile(), n++) {
        const char *nm = strrchr(f.name(), '/');
        char line[100];
        int w = f.isDirectory() ? snprintf(line, sizeof(line), "%s\t-\n", nm ? nm + 1 : f.name())
                                : snprintf(line, sizeof(line), "%s\t%lu\n", nm ? nm + 1 : f.name(), (unsigned long)f.size());
        f.close();
        if (w <= 0 || w >= (int)sizeof(line)) continue; // a name too long for the page: skipped
        if (k + w > sizeof(buf)) {
            if (!webPiece(buf, k, true)) break;
            k = 0;
        }
        memcpy(buf + k, line, w);
        k += w;
    }
    if (f) { // more than 300 entries: the page says so
        f.close();
        const char *more = "\tmore\n";
        if (k + strlen(more) > sizeof(buf)) {
            webPiece(buf, k, true);
            k = 0;
        }
        memcpy(buf + k, more, strlen(more));
        k += strlen(more);
    }
    d.close();
    if (k) webPiece(buf, k, true);
    web.sendContent(""); // end of the chunks
}

// /upload?dir=/folder (POST, multipart): files from the browser onto the SD card, for example a firmware
// to install from the Launcher. Written as <name>.part through a 16 KB buffer and renamed at the end, so a
// broken upload never leaves a half file. Runs in the main loop like /dl: no frames are received meanwhile.
static File upFile;
static String upPath, upErr;
static uint8_t *upBuf = nullptr;
static size_t upN = 0;
#define UP_BUF 16384

static bool upFlush()
{
    bool ok = !upN || upFile.write(upBuf, upN) == upN;
    upN = 0;
    if (!ok) upErr = "SD card full or write error";
    return ok;
}

static void webUploadData()
{
    HTTPUpload &u = web.upload();
    esp_task_wdt_reset();
    if (u.status == UPLOAD_FILE_START) {
        if (upFile) { // a previous upload that broke without an end: drop its half file
            upFile.close();
            SD.remove(upPath + ".part");
        }
        upErr = "";
        upPath = "";
        upN = 0;
        if (const char *e = gateDenied(GATE_FILES | GATE_ACT)) return (void)(upErr = e);
        if (!sdOk) return (void)(upErr = "no SD card");
        String dir = web.hasArg("dir") ? web.arg("dir") : "/";
        String name = u.filename;
        int cut = max(name.lastIndexOf('/'), name.lastIndexOf('\\'));
        if (cut >= 0) name = name.substring(cut + 1);
        if (!sdNameOk(name)) return (void)(upErr = "bad file name");
        String path = (dir == "/" ? String("") : dir) + "/" + name;
        if ((dir != "/" && !sdPathOk(dir)) || !sdPathOk(path)) return (void)(upErr = "this folder cannot be written");
        if (!upBuf) upBuf = (uint8_t *)ps_malloc(UP_BUF);
        if (!upBuf) return (void)(upErr = "no memory");
        SD.remove(path + ".part");
        upFile = SD.open(path + ".part", FILE_WRITE);
        if (!upFile) return (void)(upErr = "cannot create the file (does the folder exist?)");
        upPath = path;
        crumb("web upload");
    } else if (u.status == UPLOAD_FILE_WRITE) {
        if (!upFile || upErr.length()) return;
        const uint8_t *b = u.buf;
        size_t n = u.currentSize;
        while (n) {
            size_t k = min(n, (size_t)UP_BUF - upN);
            memcpy(upBuf + upN, b, k);
            upN += k;
            b += k;
            n -= k;
            if (upN == UP_BUF && !upFlush()) break;
        }
    } else if (u.status == UPLOAD_FILE_END) {
        if (!upFile) return;
        bool ok = !upErr.length() && upFlush();
        upFile.close();
        if (ok) {
            if (SD.exists(upPath)) SD.remove(upPath);
            ok = SD.rename(upPath + ".part", upPath);
            if (!ok) upErr = "rename failed";
        }
        if (!ok) SD.remove(upPath + ".part");
        else logLine(logPath, ("# web upload " + upPath + " " + String((unsigned long)u.totalSize)).c_str());
    } else if (u.status == UPLOAD_FILE_ABORTED) {
        if (upFile) {
            upFile.close();
            SD.remove(upPath + ".part");
        }
        upErr = "upload interrupted";
    }
}

static void webUploadDone()
{
    if (upFile) { // the upload broke before its end
        upFile.close();
        SD.remove(upPath + ".part");
        if (!upErr.length()) upErr = "upload interrupted";
    }
    if (!upErr.length() && !upPath.length()) upErr = "no file received";
    if (upErr.length()) {
        web.send(upErr == GATE_PASS ? 401 : 400, "text/plain", upErr + "\n");
    } else {
        const char *base = strrchr(upPath.c_str(), '/') + 1;
        setMsgf("file saved: %.30s", base);
        web.send(200, "text/plain", "OK\n");
    }
    upPath = "";
    upErr = "";
}

// /rename?f=/folder/old&to=new (POST): a file or folder renamed inside its own folder.
static void webRename()
{
    String f = web.arg("f"), to = web.arg("to");
    to.trim();
    if (!sdOk) return web.send(503, "text/plain", "no SD card\n");
    if (!sdPathOk(f) || f == "/") return web.send(400, "text/plain", "this file cannot be renamed\n");
    if (!sdNameOk(to)) return web.send(400, "text/plain", "bad name\n");
    String dst = f.substring(0, f.lastIndexOf('/') + 1) + to;
    if (!sdPathOk(dst)) return web.send(400, "text/plain", "bad name\n");
    if (!SD.exists(f)) return web.send(404, "text/plain", "not found\n");
    if (SD.exists(dst)) return web.send(409, "text/plain", "a file with that name already exists\n");
    if (!SD.rename(f, dst)) return web.send(500, "text/plain", "rename failed\n");
    logLine(logPath, ("# web rename " + f + " -> " + dst).c_str());
    web.send(200, "text/plain", "OK\n");
}

// /delete?f=/folder/name (POST): a file, or an empty folder. The page asks first.
static void webDelete()
{
    String f = web.arg("f");
    if (!sdOk) return web.send(503, "text/plain", "no SD card\n");
    if (!sdPathOk(f) || f == "/") return web.send(400, "text/plain", "this file cannot be deleted\n");
    File h = SD.open(f);
    if (!h) return web.send(404, "text/plain", "not found\n");
    bool dir = h.isDirectory();
    h.close();
    if (!(dir ? SD.rmdir(f) : SD.remove(f)))
        return web.send(409, "text/plain", dir ? "the folder is not empty\n" : "delete failed\n");
    logLine(logPath, ("# web delete " + f).c_str());
    web.send(200, "text/plain", "OK\n");
}

// /dl?f=/path -> the file as a download. Sent in 4 KB blocks from the main loop: no frames are
// received meanwhile (the page says so).
static void webDownload()
{
    String p = web.hasArg("f") ? web.arg("f") : "";
    if (!sdOk) return web.send(503, "text/plain", "no SD card\n");
    if (!sdPathOk(p)) return web.send(400, "text/plain", "bad path\n");
    File f = SD.open(p, FILE_READ);
    if (!f || f.isDirectory()) return web.send(404, "text/plain", "not found\n");
    crumb("web download");
    const char *base = strrchr(p.c_str(), '/') + 1;
    web.sendHeader("Content-Disposition", String("attachment; filename=\"") + base + "\"");
    web.setContentLength(f.size());
    web.send(200, "application/octet-stream", "");
    static uint8_t buf[4096];
    WiFiClient cl = web.client();
    // write() takes what the send buffer has room for: keep going with the rest (a full buffer used to end
    // big downloads after a few KB), give up only after 10 s without progress.
    bool ok = true;
    while (ok && cl.connected()) {
        int n = f.read(buf, sizeof(buf));
        if (n <= 0) break;
        uint32_t last = millis();
        for (int off = 0; off < n && ok;) {
            size_t w = cl.write(buf + off, n - off);
            if (w) {
                off += (int)w;
                last = millis();
            } else if (!cl.connected() || millis() - last > 10000) {
                ok = false;
            } else {
                delay(2);
            }
            esp_task_wdt_reset();
        }
    }
    f.close();
}

// File check from the PC: /sdhash?path=/maps/12/2214/1588.png -> size and FNV-1a hash (same as sdChecksum),
// to compare a tile on the card with the copy on the PC.

static void webSdHash()
{
    if (!web.hasArg("path")) return web.send(400, "text/plain", "use /sdhash?path=/maps/z/x/y.png\n");
    String path = web.arg("path");
    if (!sdOk) return web.send(503, "text/plain", "no SD card\n");
    if (!path.startsWith("/") || path.indexOf("..") >= 0) return web.send(400, "text/plain", "bad path\n");
    if (!SD.exists(path)) return web.send(404, "text/plain", "not found\n");
    uint32_t t0 = millis();
    size_t len = 0;
    uint32_t h = sdChecksum(path.c_str(), &len);
    char b[160]; // a long path and the SD clock must fit
    snprintf(b, sizeof(b), "%s size=%u fnv=%08lx ms=%lu sdhz=%lu\n", path.c_str(), (unsigned)len, (unsigned long)h,
             (unsigned long)(millis() - t0), (unsigned long)sdHz);
    web.send(200, "text/plain", b);
}

// rdz_ttgo_sonde compatible /live.json for apps on the same Wi-Fi (served also without the debug server).

static void webLiveJson()
{
    if (cfg.apps < 2) return web.send(403, "text/plain", "hunting apps over Wi-Fi are off\n"); // it has my position
    RdzSonde s;
    RdzGps g;
    rdzFill(s, g);
    static char b[1024];
    int n = rdz_live_json(b, sizeof(b), s, g);
    web.send(200, "text/json", n > 0 ? b : "{}");
}

// Debug page: live screen plus the whole T-Deck keyboard (the text box sends any characters), /status and the log.
// Files and restart are in the web interface at /.
static const char WEB_ROOT[] = R"HTML(<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>
<title>T-Deck SondeTracker debug</title><style>
:root{--bg:#180c08;--panel:#312010;--line:#5a4431;--label:#a48d7b;--text:#fff;--dim:#e6d2cd;--accent:#ffca39}
body{font:14px system-ui,sans-serif;background:var(--bg);color:var(--text);margin:8px}h3{margin:4px 0 8px;font-weight:normal}
button{min-width:34px;height:32px;margin:2px;background:var(--line);color:var(--text);border:0;border-radius:6px;font-size:14px;cursor:pointer}
nav button{min-width:96px;background:var(--panel);color:var(--label)}nav button.on{background:var(--line);color:var(--text)}button.w{min-width:64px}
img{width:640px;max-width:100%;image-rendering:pixelated;border:2px solid var(--panel);border-radius:6px;cursor:crosshair;display:block}
.row{display:flex;flex-wrap:wrap;gap:12px;align-items:flex-start}.box{background:var(--panel);border-radius:9px;padding:6px 10px}
.box td{padding:1px 8px 1px 0}.box h4{margin:6px 0 4px;color:var(--label);font-weight:normal;text-transform:uppercase;font-size:12px;letter-spacing:.08em}.h{color:var(--dim);font-size:13px}
pre{background:var(--panel);border-radius:9px;padding:8px;white-space:pre-wrap;font:12px monospace;max-height:70vh;overflow:auto}
section{display:none}section.on{display:block}input.t{height:28px;width:220px;background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px}
label input{vertical-align:middle}a{color:var(--accent)}td{padding:2px 14px 2px 0}</style>
<h3>T-Deck SondeTracker v)HTML" FW_NAME R"HTML( <span class=h>debug</span> <a class=h href='/'>web interface</a></h3>
<nav><button id=bs onclick="go('s')">Screen</button><button id=bt onclick="go('t')">Status</button><button id=bl onclick="go('l')">Log</button></nav>
<section id=s><div class=row><div><img id=im>
<p class=h>One click = one touch (shift+click = long press). The image updates about a second later: wait for it before the next click.</p>
<p><input class=t id=tx placeholder='text, Enter sends'> <label><input type=checkbox id=au> auto refresh</label> <span id=ld class=h></span></p></div>
<div class=box><h4>Trackball and keys</h4><div id=nv></div><h4>Function keys</h4><table id=fk></table></div></div></section>
<section id=t><button class=w onclick="txt('t','/status')">refresh</button><pre id=tp></pre></section>
<section id=l><button class=w onclick="txt('l','/log')">refresh</button><pre id=lp></pre></section>
<script>
const $=i=>document.getElementById(i),im=$('im');let cur='',busy=0,again=0;
fetch('/api/theme').then(r=>r.json()).then(t=>{for(const k in t)document.documentElement.style.setProperty('--'+k,t[k])}).catch(()=>{});
function go(s){cur=s;for(const x of 'stl'){$(x).className=x==s?'on':'';$('b'+x).className=x==s?'on':''}
if(s=='s')shot();if(s=='t')txt('t','/status');if(s=='l')txt('l','/log')}
function shot(){if(busy){again=1;return}busy=1;$('ld').textContent='updating...';im.src='/shot.bmp?'+Date.now()}
im.onload=im.onerror=()=>{busy=0;$('ld').textContent='';if(again){again=0;shot()}else if(cur=='s'&&$('au').checked)setTimeout(shot,1500)};
$('au').onchange=()=>{if($('au').checked)shot()};
function txt(s,u){fetch(u).then(r=>r.text()).then(t=>$(s+'p').textContent=t)}
const AC={method:'POST',headers:{'X-TDeck':'1'}};
function send(q){fetch('/key?'+q,AC).then(shot)}
function btn(l,q,w){const b=document.createElement('button');b.textContent=l;if(w)b.className='w';b.onclick=()=>send(q);return b}
function line(a,w){const d=document.createElement('div');a.forEach(([l,q])=>d.append(btn(l,q,w)));$('nv').append(d)}
line([['back','name=bksp'],['↑','name=up'],['home','k=h']],1);line([['←','name=left'],['click','name=select'],['→','name=right']],1);
line([['enter','name=enter'],['↓','name=down'],['esc','name=esc']],1);line([...'12345678'].map(c=>[c,'k='+c]));
const F=[['v','hunting pages'],['m','map'],['x','scan start / stop'],['f','type a frequency'],['j','presets list'],['p','next preset'],
['a','save as preset'],['y','sonde type'],['t','manual target'],['n','compass: sonde / landing'],['i','map zoom in'],['o','map zoom out'],
['c','map centre'],['g','map QR code'],['k','KML export'],['s','sound on / off'],['u','polarity'],['r','reset statistics']];
for(let i=0;i<F.length;i+=2){const tr=$('fk').insertRow();for(const [c,d] of F.slice(i,i+2)){tr.insertCell().append(btn(c,'k='+c));tr.insertCell().textContent=d}}
im.onclick=e=>{const r=im.getBoundingClientRect(),x=Math.round((e.clientX-r.left)*320/r.width),y=Math.round((e.clientY-r.top)*240/r.height);fetch('/touch?x='+x+'&y='+y+(e.shiftKey?'&long=1':''),AC).then(shot)};
$('tx').onkeydown=e=>{if(e.key=='Enter'&&$('tx').value){send('k='+encodeURIComponent($('tx').value));$('tx').value=''}};
go('s');
</script>)HTML";

// Web interface at /: Hunt, Map (Leaflet + OpenStreetMap in the browser), Radio, SondeHub, Signal, GPS, Info,
// Settings, Files. The page is src/webui.html: tools/web_gz.py compresses it into WEB_UI_GZ at every build.


// The page compressed (about 17 KB instead of 49), and not sent again while the browser has this version.
static void webUiPage()
{
    if (web.header("If-None-Match") == WEB_UI_GZ_ETAG) return web.send(304, "text/html", "");
    web.sendHeader("ETag", WEB_UI_GZ_ETAG);
    web.sendHeader("Cache-Control", "no-cache");
    web.sendHeader("Content-Encoding", "gzip");
    webSendBig("text/html", (const char *)WEB_UI_GZ, sizeof(WEB_UI_GZ));
}

static void webRoot()
{
    webSendBig("text/html", WEB_ROOT, sizeof(WEB_ROOT) - 1);
}

// SondeHub's answer as one word for the status line ("-" when none).
const char *shReplyWord(const char *msg)
{
    static char w[160];
    snprintf(w, sizeof(w), "%s", msg[0] ? msg : "-");
    for (char *p = w; *p; p++)
        if (*p == ' ') *p = '_';
    return w;
}

// Last batch sent to SondeHub and its answer: samples for SondeHub's developers, and what they said.
static void webUploadLast()
{
    String b, r;
    int code = 0;
    if (!uploader_last_upload(b, r, code)) return web.send(200, "text/plain", "nothing sent to SondeHub yet\n");
    web.send(200, "text/plain", "target " + String(uploader_target()) + ", HTTP " + String(code) + "\nanswer:\n" + r +
                                    "\nlast batch:\n" + b + "\n");
}

// Touch diagnosis: every address that answers, or that takes long to say no, then the touch probed again.
// ?power=1 first switches the peripherals off and on (touch, keyboard, radio, GPS: a restart is advised after).
static void webI2c()
{
    String out;
    if (web.hasArg("power")) {
        powerCyclePeripherals();
        out += "peripherals switched off and on\n";
    }
    char b[64];
    for (uint8_t a = 0x08; a < 0x78; a++) {
        uint32_t t0 = micros();
        Wire.beginTransmission(a);
        uint8_t e = Wire.endTransmission();
        uint32_t us = micros() - t0;
        if (e == 0 || us > 3000) {
            snprintf(b, sizeof(b), "0x%02x %s %lu us\n", a, e == 0 ? "answers" : "slow no", (unsigned long)us);
            out += b;
        }
    }
    uint32_t t0 = millis();
    bool ok = input_probe_now();
    InputStats is;
    input_stats(&is);
    snprintf(b, sizeof(b), "touch probe: %s addr=0x%02x %lu ms\n", ok ? "found" : "not found", is.touchAddr,
             (unsigned long)(millis() - t0));
    out += b;
    web.send(200, "text/plain", out);
}

// Polarity setting as /status and /api/state write it.
static const char *polName() { return cfg.autoInvert ? "auto" : cfg.invert ? "inverted" : "normal"; }

// Restart asked from a page: the answer first, a line in the log, then the restart.
static void webRestart(const char *answer, const char *logText)
{
    web.send(200, "text/plain", answer);
    if (logText) logLine(logPath, logText);
    delay(300);
    ESP.restart();
}

// Bench: a restart, to check what is remembered (files on the SD are closed after every write).
static void webReboot() { webRestart("OK rebooting\n", nullptr); }

// Debug pages answer only while the debug server setting is on; with only the Wi-Fi app link on,
// the HTTP server serves /live.json and nothing else.
// /set?freq=403.000&stype=dfm&full=1&pol=auto|normal|inverted&vol=0..9&fvol=0..9 : exact settings for bench scripts.
// RS41 trials, not saved: sync=64|48|32 pre=off|8|16|24 afc=0|1|2 afcsign=1|-1 bwsearch=kHz bwlock=kHz.
static void webSet()
{
    String err;
    if ((cfg.shUpload || cfg.aprsUp || cfg.aprsFi) && strcmp(uploader_target(), "mock")) { // bench: never real uploads
        cfg.shUpload = cfg.aprsUp = cfg.aprsFi = false;
        settingDone();
    }
#if PRED_SERVER
    if (cfg.psOn && !(PRED_SERVER_ALLOW_HTTP && !strncmp(cfg.psUrl, "http://", 7))) { // only a test build to its mock
        cfg.psOn = false;
        settingDone();
    }
#endif
    if (web.hasArg("freq")) {
        double f = web.arg("freq").toDouble();
        if (f >= 400.0 && f <= 406.0) cfg.freq = f;
        else err += "freq out of 400-406; ";
    }
    if (web.hasArg("stype")) {
        int t = sonde_type_parse(web.arg("stype").c_str());
        if (t >= 0) cfg.stype = (uint8_t)t;
        else err += "unknown stype; ";
    }
    if (web.hasArg("full")) cfg.fullFrames = web.arg("full").toInt() != 0;
    if (web.hasArg("pol")) {
        String p = web.arg("pol");
        if (p == "auto") cfg.autoInvert = true;
        else if (p == "normal" || p == "inverted") {
            cfg.autoInvert = false;
            cfg.invert = p == "inverted";
        } else err += "pol: auto, normal, inverted; ";
    }
    if (web.hasArg("vol")) cfg.vol = (uint8_t)constrain(web.arg("vol").toInt(), 0, 9);
    if (web.hasArg("fvol")) cfg.fvol = (uint8_t)constrain(web.arg("fvol").toInt(), 0, 9);
    // receiver bandwidth in kHz, the nearest of the list from 7 kHz up (the bench always sets the same)
    auto bwArg = [&](const char *name, uint8_t *idx) {
        if (!web.hasArg(name)) return;
        float k = web.arg(name).toFloat();
        int best = -1;
        for (int i = 0; i < Sx1262::BW_COUNT; i++)
            if (Sx1262::BW_KHZ[i] >= 7.0f && (best < 0 || fabsf(Sx1262::BW_KHZ[i] - k) < fabsf(Sx1262::BW_KHZ[best] - k)))
                best = i;
        if (k > 0 && best >= 0) *idx = (uint8_t)best;
        else err += String(name) + ": kHz; ";
    };
    bwArg("bw", &cfg.bwIdx);
    // RS41 sensitivity trials (not saved): sync bits, preamble detector, frequency correction and its filters
    bwArg("bwsearch", &afcBwSearch);
    bwArg("bwlock", &afcBwLock);
    uint8_t syncB = cap.rs41SyncBytes(), pre = cap.rs41Preamble();
    if (web.hasArg("sync")) {
        int n = web.arg("sync").toInt();
        if (n == 64 || n == 48 || n == 32) syncB = (uint8_t)(n / 8);
        else err += "sync: 64, 48, 32; ";
    }
    if (web.hasArg("pre")) {
        String p = web.arg("pre");
        if (p == "off") pre = 0x00;
        else if (p == "8") pre = 0x04;
        else if (p == "16") pre = 0x05;
        else if (p == "24") pre = 0x06;
        else err += "pre: off, 8, 16, 24; ";
    }
    cap.setRs41Lock(syncB, pre);
    if (web.hasArg("afc")) {
        int m = web.arg("afc").toInt();
        if (m >= AFC_OFF && m <= AFC_DITHER) afc.cfg.mode = (uint8_t)m;
        else err += "afc: 0 off, 1 flips, 2 dither; ";
    }
    if (web.hasArg("afcsign")) afc.cfg.sign = web.arg("afcsign").toInt() < 0 ? -1 : 1;
    afc_reset(&afc);
    radioChanged();
    cap.nFull320 = cap.nFull518 = cap.nCut = cap.nShort = 0;
    char b[320];
    snprintf(b, sizeof(b), "%sfreq=%.3f stype=%s rx=%s full=%d pol=%s bw=%.1f vol=%d fvol=%d upload=%d aprs=%d "
             "sync=%u pre=%u afc=%u afcsign=%d bwsearch=%.1f bwlock=%.1f\n", err.c_str(),
             cfg.freq, sonde_type_name(cfg.stype), sonde_type_name(rxType), cfg.fullFrames,
             polName(), Sx1262::BW_KHZ[cfg.bwIdx], cfg.vol, cfg.fvol,
             cfg.shUpload, cfg.aprsUp, cap.rs41SyncBytes() * 8u, (unsigned)cap.rs41Preamble(), (unsigned)afc.cfg.mode,
             afc.cfg.sign, Sx1262::BW_KHZ[afcBwSearch], Sx1262::BW_KHZ[afcBwLock]);
    web.send(err.length() ? 400 : 200, "text/plain", b);
}

static void gate(uint8_t need, void (*handler)())
{
    const char *e = gateDenied(need);
    if (!e) return handler();
    if (e == GATE_PASS)
        return web.requestAuthentication(BASIC_AUTH, "T-Deck SondeTracker", "password needed (settings, System tab)\n");
    web.send(403, "text/plain", String(e) + "\n");
}

// ---- Web interface: JSON API for the page at / (same actions as the keys and the settings rows) ----
static char *apiBuf = nullptr;
#define API_BUF 24576

static StrOut apiOut()
{
    if (!apiBuf) apiBuf = (char *)ps_malloc(API_BUF);
    return StrOut(apiBuf, apiBuf ? API_BUF : 0);
}

// ,"kd":metres,"kb":degrees from point 1 to point 2.
static void addDistBrg(StrOut &o, const char *kd, const char *kb, double lat1, double lon1, double lat2, double lon2)
{
    double d, b;
    geo_dist_brg(lat1, lon1, lat2, lon2, &d, &b);
    o.add(",\"%s\":%.0f,\"%s\":%.0f", kd, d, kb, b);
}

static void apiSend(StrOut &o)
{
    if (o.full) return web.send(500, "text/plain", "answer too long\n");
    webSendBig("application/json", apiBuf, o.k);
}

static void apiState()
{
    StrOut o = apiOut();
    const GpsFix &g = nmea.fix;
    bool me = myFixOk();
    o.add("{\"v\":\"" FW_NAME "\",\"sddir\":\"%s\",\"freq\":%.3f,\"rx\":", sdDir, cfg.freq);
    o.str(sonde_type_name(rxType));
    o.add(",\"stype\":%d,\"pol\":\"%s\",\"scan\":%d,\"batt\":%d,\"time\":", cfg.stype,
          polName(), scanning, deckBattPct());
    char clk[12];
    localClock(clk, sizeof(clk), false);
    o.str(clk);
    o.add(",\"sonde\":{\"have\":%d", track.have);
    if (track.have) {
        o.add(",\"id\":");
        o.str(track.manual ? "TARGET" : track.id);
        o.add(",\"model\":");
        o.str(haveLast ? last.model : "");
        o.add(",\"lat\":%.6f,\"lon\":%.6f,\"alt\":%.0f,\"vv\":%.1f,\"vh\":%.1f,\"dir\":%.0f,\"age\":%lu,\"src\":\"%s\"",
              track.lat, track.lon, track.alt, track.vV, track.vH, track.vDir,
              (unsigned long)((millis() - track.ms) / 1000),
              track.manual ? "manual" : track.fromNet ? "net" : track.restored ? "memory" : "radio");
    }
    o.add(",\"rssi\":%.1f,\"frame_age\":%ld,\"batt\":%.1f}", lastRssi,
          lastOkMs ? (long)((millis() - lastOkMs) / 1000) : -1L, haveLast ? last.battV : 0.0f);
    double sdist = -1;
    if (me && track.have) {
        sdist = geo_distance_m(g.lat, g.lon, track.lat, track.lon);
        o.add(",\"dist\":%.0f,\"brg\":%.0f,\"elev\":%.1f", sdist, geo_bearing_deg(g.lat, g.lon, track.lat, track.lon),
              geo_elevation_deg(sdist, track.alt - (g.altM + g.geoidSepM)));
    }
    { // where the T-Deck points (key n), as on the Hunt page
        double tl = track.lat, tn = track.lon, pl0, pn0;
        int e0;
        bool sh0, toPred = navPred && bestPred(&pl0, &pn0, &e0, &sh0);
        if (toPred) {
            tl = pl0;
            tn = pn0;
        }
        o.add(",\"nav\":\"%s\",\"to\":\"%s\",\"srvok\":%d", navSrv ? "srv" : navPred ? "land" : "sonde",
              toPred ? (predSrc == PSRC_SRV ? "srv" : "land") : track.manual ? "target" : "sonde", psPredOk());
        if (me && (track.have || toPred))
            addDistBrg(o, "tdist", "tbrg", g.lat, g.lon, tl, tn);
    }
    {
        char ib[64];
        sondeInfoLine(ib, sizeof(ib));
        o.add(",\"hdg\":%.0f,\"ssats\":%u,\"okpct\":%ld,\"stale\":%d,\"lost\":%.0f,\"info\":",
              ownHeadingOk() ? ownHeading : -1.0, track.sats, stats.sync ? (long)(100 * stats.eccOk / stats.sync) : -1L,
              track.have && trackStale(), signalLostM(sdist));
        o.str(ib);
        o.add(",\"wait\":");
        o.str(track.have ? "" : waitText());
    }
    o.add(",\"setgen\":%lu", (unsigned long)setGen);
    o.add(",\"idle\":%.1f,\"bw\":%.1f,\"locked\":%d,\"mute\":%d,\"tag\":", rssiIdle, Sx1262::BW_KHZ[cfg.bwIdx],
          screenLocked, !cfg.vol && !cfg.fvol);
#if PRED_SERVER
    o.str(predsrv_tag());
#else
    o.str("");
#endif
    double pl, pn;
    int eta;
    bool sh;
    if (bestPred(&pl, &pn, &eta, &sh)) {
        o.add(",\"pred\":{\"lat\":%.6f,\"lon\":%.6f,\"eta\":%d,\"sh\":%d,\"tag\":", pl, pn, eta, sh);
        o.str(predSrc == PSRC_SH ? "SH" : predSrc == PSRC_SRV ? predLabel() : "");
#if PRED_SERVER
        if (predSrc == PSRC_SRV) o.add(",\"conf\":%d,\"m50\":%.1f", psRes.pred.conf, psRes.pred.m50Km);
#endif
        o.add("}");
    }
#if PRED_SERVER
    if (cfg.psOn && psHave && psRes.hunt) {
        o.add(",\"hunt\":");
        o.str(psRes.huntSerial);
    }
#endif
    o.add(",\"gps\":{\"fix\":%d,\"sats\":%u,\"lat\":%.6f,\"lon\":%.6f,\"kmh\":%.1f}", me, g.sats, me ? g.lat : 0.0,
          me ? g.lon : 0.0, me ? g.speedKmh : 0.0f);
    o.add(",\"up\":{\"rs\":%d,\"fi\":%d,\"log\":%d,\"lines\":%lu},\"debug\":%d,\"theme\":%d,\"sd\":%d", cfg.aprsUp,
          cfg.aprsFi, cfg.shLog, (unsigned long)shLogLines, cfg.dbgServer, cfg.theme, sdOk);
    o.add(",\"msg\":");
    o.str(uiMsg[0] && millis() - uiMsgMs < 6000 ? uiMsg : "");
    o.add(",\"ask\":{\"open\":%d,\"l1\":", askKind != ASK_NONE);
    o.str(askLine1);
    o.add(",\"l2\":");
    o.str(askLine2);
    o.add(",\"yes\":%d}}", askYes);
    apiSend(o);
}

// The T-Deck theme as CSS colours, so the page looks like the screen.
static void apiTheme()
{
    static const char *const K[] = {"bg", "panel", "line", "label", "text", "dim", "accent",
                                    "good", "warn", "bad", "pos", "pred", "msg"};
    const uint16_t c[] = {th->bg,     th->panel, th->line, th->label, th->text, th->dim, th->accent,
                          th->good,   th->warn,  th->bad,  th->pos,   th->pred, th->msg};
    StrOut o = apiOut();
    o.add("{");
    for (int i = 0; i < 13; i++)
        o.add("%s\"%s\":\"#%02x%02x%02x\"", i ? "," : "", K[i], ((c[i] >> 11) & 31) * 255 / 31,
              ((c[i] >> 5) & 63) * 255 / 63, (c[i] & 31) * 255 / 31);
    o.add("}");
    apiSend(o);
}

// The sonde on SondeHub (serial as it would be uploaded) and on radiosondy.info (APRS object name), for the
// map popup. The track keeps no type: it comes from the shape of the serial; a manual target has no links.
static void trackLinks(StrOut &o)
{
    if (!track.have || track.manual || !track.id[0]) return;
    static const uint8_t T[] = {ST_RS41, ST_DFM, ST_M10, ST_IMET54};
    for (uint8_t t : T) {
        if (!sh_serial_ok(t, track.id)) continue;
        o.add(",\"links\":{\"sh\":");
        o.str(track.id);
        char nm[10];
        if (aprs_object_name(t, track.id, nm)) {
            for (int i = 8; i >= 0 && nm[i] == ' '; i--) nm[i] = 0; // padded to 9 for APRS
            o.add(",\"rs\":");
            o.str(nm);
        }
        o.add("}");
        return;
    }
}

// /api/track?gen=G&n=N: the page already has N points of track generation G, so only the newer ones are
// sent; after a reset or a thinning (another gen) the whole track, at most TRK_MAX points (about 14 KB).
static void apiTrack()
{
    StrOut o = apiOut();
    int from = web.arg("gen").toInt() == trkGen ? web.arg("n").toInt() : 0;
    if (from < 0 || from > nTrk) from = 0;
    o.add("{\"gen\":%u,\"from\":%d,\"p\":[", trkGen, from);
    for (int i = from; i < nTrk; i++) o.add("%s[%.5f,%.5f]", i > from ? "," : "", trkLat[i], trkLon[i]);
    o.add("]");
    if (track.have) o.add(",\"sonde\":[%.6f,%.6f]", track.lat, track.lon);
    trackLinks(o);
    if (myFixOk()) o.add(",\"me\":[%.6f,%.6f]", nmea.fix.lat, nmea.fix.lon);
    if (pred.ok && !track.manual) o.add(",\"pred\":[%.6f,%.6f]", pred.lat, pred.lon);
    const ShPrediction *sp = shPred();
    if (shPredOk() && !sp->landed) {
        uint32_t g = sp->landTime ^ (uint32_t)sp->n; // the page has this path already: not sent again
        o.add(",\"shpred\":[%.6f,%.6f],\"shgen\":%lu", sp->landLat, sp->landLon, (unsigned long)g);
        if ((uint32_t)strtoul(web.arg("shg").c_str(), nullptr, 10) != g) {
            o.add(",\"shpath\":[");
            for (int i = 0; i < sp->n; i++) o.add("%s[%.5f,%.5f]", i ? "," : "", sp->lat[i], sp->lon[i]);
            o.add("]");
        }
    }
#if PRED_SERVER
    if (psPredOk()) {
        o.add(",\"srvpred\":[%.6f,%.6f],\"srvtag\":", psRes.pred.lat, psRes.pred.lon);
        o.str(predsrv_tag());
    }
#endif
    o.add("}");
    apiSend(o);
}

static void apiPresets()
{
    StrOut o = apiOut();
    o.add("{\"cur\":%d,\"p\":[", activePreset());
    for (int i = 0; i < nPlist; i++) {
        o.add("%s{\"f\":%.3f,\"t\":", i ? "," : "", plist[i].khz / 1000.0);
        o.str(sonde_type_name(plist[i].type));
        o.add(",\"n\":");
        o.str(plist[i].name);
        o.add(",\"g\":");
        o.str(plist[i].group);
        o.add("}");
    }
    o.add("]}");
    apiSend(o);
}

// /api/do?a=freq&v=404.5 | step&v=-10 (kHz) | preset&i=N (-1 auto) | type&v=N | scan | stop | ask&yes=1
// | pol&v=auto|normal|inverted | mute | reset | kml | nav&v=sonde|land|srv | target&v=lat lon | psave&n=name
// | pdel&i=N | peu | pnext | lock&v=0|1 | follow&s=SERIAL | unfollow | shtarget&s=SERIAL | shtarget&t=TIME | wdel&i=N
// | reboot. The answer is the T-Deck's message, or OK.
static void apiDo()
{
    String a = web.arg("a"), v = web.arg("v");
    uint32_t msg0 = uiMsgMs;
    if (a == "pol") {
        int m = v == "auto" ? 0 : v == "normal" ? 1 : v == "inverted" ? 2 : -1;
        if (m < 0) return web.send(400, "text/plain", "auto, normal or inverted\n");
        polSet(m);
    } else if (a == "mute") {
        soundToggle();
    } else if (a == "reset") {
        resetStats();
    } else if (a == "kml") {
        if (!track_id_ok(huntId())) return web.send(400, "text/plain", "no sonde received yet\n");
        char p[80];
        snprintf(p, sizeof(p), "%s/%s.kml", trackDir, huntId());
        if (sdOk) SD.remove(p); // an old file must not pass for a new one
        exportKml();
        if (!SD.exists(p)) return web.send(500, "text/plain", String(uiMsg) + "\n");
        return web.send(200, "text/plain", String("KML ") + p + "\n");
    } else if (a == "nav") {
        int m = v == "sonde" ? 0 : v == "land" ? 1 : v == "srv" ? 2 : -1;
        if (m < 0) return web.send(400, "text/plain", "sonde, land or srv\n");
        if (m == 2 && !psPredOk()) return web.send(400, "text/plain", "no server point now\n");
        navSet(m);
    } else if (a == "target") {
        setTarget(v);
    } else if (a == "psave") {
        savePresetNamed(web.arg("n")); // asks Yes/No: the page shows the question
    } else if (a == "pdel") {
        int i = web.arg("i").toInt();
        if (i < 0 || i >= nPlist) return web.send(400, "text/plain", "no such preset\n");
        deletePresetAsk(i);
    } else if (a == "peu") {
        addDefaultPresets();
    } else if (a == "pnext") {
        nextPreset();
    } else if (a == "lock") {
        setLocked(v == "1");
    } else if (a == "follow") {
        String q = web.arg("s");
        int i = 0;
        while (i < netr->nSondes && q != netr->sondes[i].serial) i++;
        if (i == netr->nSondes) return web.send(400, "text/plain", "sonde not in the SondeHub list now\n");
        followSonde(netr->sondes[i]);
    } else if (a == "wdel") {
        int i = web.arg("i").toInt();
        if (i < 0 || i >= nWifiSaved) return web.send(400, "text/plain", "no such network\n");
        savedDeleteAsk(i + 1); // asks Yes/No: the page shows the question
    } else if (a == "unfollow") {
        unfollowSonde();
    } else if (a == "shtarget") {
        if (web.hasArg("t")) {
            int i = launchIndex((uint32_t)strtoul(web.arg("t").c_str(), nullptr, 10));
            if (i < 0) return web.send(400, "text/plain", "launch no longer in the list\n");
            targetLaunch(i);
        } else {
            const ShSummary &x = netr->summary;
            if (!x.ok || web.arg("s") != netr->summaryFor) return web.send(400, "text/plain", "no data for this serial yet\n");
            targetSummary(x);
        }
    } else if (a == "reboot") {
        webRestart("restarting\n", "# restart from the web page");
    } else if (a == "freq") {
        double f = web.arg("v").toDouble();
        if (f < 400.0 || f > 406.0) return web.send(400, "text/plain", "400-406 MHz\n");
        setFreq(f, true);
    } else if (a == "step") {
        changeFreq(web.arg("v").toInt() / 1000.0);
    } else if (a == "preset") {
        int i = web.arg("i").toInt();
        if (i == -1) presetsAuto();
        else if (i >= 0 && i < nPlist) usePreset(i);
        else return web.send(400, "text/plain", "no such preset\n");
    } else if (a == "type") {
        int t = web.arg("v").toInt();
        if (t < 0 || t >= ST_COUNT) return web.send(400, "text/plain", "no such type\n");
        cfg.stype = (uint8_t)t;
        radioChanged();
        setMsgf("sonde type: %s", t == ST_AUTO ? "auto" : sonde_type_name(t));
    } else if (a == "scan") {
        if (!scanning) scanStart();
    } else if (a == "stop") {
        if (scanning) {
            scanFinish(false);
            setMsg("scan stopped");
        }
    } else if (a == "ask") {
        if (askKind != ASK_NONE) askAnswer(web.arg("yes") == "1");
    } else {
        return web.send(400, "text/plain", "unknown action\n");
    }
    drawUi();
    web.send(200, "text/plain", uiMsgMs != msg0 && uiMsg[0] ? String(uiMsg) + "\n" : String("OK\n"));
}

// SondeHub data for the web page, without touching the T-Deck's own SondeHub page:
// /api/sh?l=near | landed&p=0..3 | launches | summary&s=SERIAL. Each call keeps that query alive (90 s).
static void shRow(StrOut &o, const ShSonde &x, double rl, double rn, bool ref, long now)
{
    o.add("{\"s\":");
    o.str(x.serial);
    o.add(",\"t\":");
    o.str(x.type);
    o.add(",\"lat\":%.5f,\"lon\":%.5f,\"alt\":%.0f,\"vv\":%.1f,\"vh\":%.1f,\"f\":%.3f,\"age\":%ld",
          x.lat, x.lon, x.alt, x.velV, x.velH, x.freqMhz, now && x.time ? now - (long)x.time : -1L);
    if (ref) addDistBrg(o, "d", "b", rl, rn, x.lat, x.lon);
    o.add("}");
}

static void apiSh()
{
    String l = web.arg("l");
    StrOut o = apiOut();
    double rl, rn;
    bool ref = refPoint(&rl, &rn);
    long now = netTimeOk() ? (long)time(nullptr) : 0;
    o.add("{\"net\":%d,\"time\":%d,\"pos\":%d,\"follow\":", cfg.net, netTimeOk(), netHaveCentre());
    o.str(followId());
    if (l == "near" || l == "landed") {
        bool landed = l == "landed";
        if (landed) {
            int p = web.arg("p").toInt();
            if (p >= 0 && p < 4) webLandedIdx = p;
            webLandedMs = millis();
        } else {
            webNearMs = millis();
        }
        const ShSonde *arr = landed ? netr->landed : netr->sondes;
        int n = landed ? netr->nLanded : netr->nSondes;
        uint32_t ms = landed ? netr->landedMs : netr->sondesMs;
        bool ready = ms && (!landed || netr->landedLast == LANDED_PERIOD_S[webLandedIdx]);
        o.add(",\"ready\":%d,\"age\":%ld,\"p\":%d,\"rows\":[", ready, ms ? (long)((millis() - ms) / 1000) : -1L,
              webLandedIdx);
        static int16_t ord[NET_MAX_LANDED];
        static float dist[NET_MAX_LANDED];
        int k = 0;
        for (int i = 0; ready && i < n; i++) {
            if (landed && !shLanded(arr[i], now)) continue;
            float d = ref ? (float)geo_distance_m(rl, rn, arr[i].lat, arr[i].lon) : 0;
            int j = k++;
            for (; j > 0 && dist[j - 1] > d; j--) { // nearest first
                ord[j] = ord[j - 1];
                dist[j] = dist[j - 1];
            }
            ord[j] = (int16_t)i;
            dist[j] = d;
        }
        for (int j = 0; j < k; j++) {
            if (j) o.add(",");
            shRow(o, arr[ord[j]], rl, rn, ref, now);
        }
        o.add("]");
    } else if (l == "launches") {
        webLaunchMs = millis();
        o.add(",\"ready\":%d,\"denied\":%d,\"model\":%d,\"rows\":[", netr->nSites > 0, netr->tawhiriDenied,
              cfg.predWinds != NET_WINDS_SONDE);
        for (int i = 0; i < netr->nLaunch; i++) {
            const NetLaunch &x = netr->launch[i];
            const ShSite &st = netr->sites[x.site];
            o.add("%s{\"i\":%d,\"site\":", i ? "," : "", i);
            o.str(st.name[0] ? st.name : st.id);
            o.add(",\"time\":%lu,\"km\":%.0f,\"f\":%.3f,\"burst\":%.0f,\"asc\":%.1f,\"desc\":%.1f",
                  (unsigned long)x.time, st.distKm, st.freqMhz, st.burst, st.ascent, st.descent);
            if (x.pred.ok)
                o.add(",\"land\":[%.5f,%.5f,%lu]", x.pred.landLat, x.pred.landLon, (unsigned long)x.pred.landTime);
            o.add(",\"tried\":%d,\"model\":%d}", x.tried, x.model);
        }
        o.add("]");
    } else if (l == "summary") {
        String q = web.arg("s");
        q.trim();
        q.toUpperCase();
        bool okSer = q.length() && q.length() <= 11;
        for (char c : q) okSer = okSer && (isalnum((unsigned char)c) || c == '-');
        if (!okSer) return web.send(400, "text/plain", "serial, e.g. X1234567\n");
        if (strcmp(webSummary, q.c_str())) snprintf(webSummary, sizeof(webSummary), "%s", q.c_str());
        webSumMs = millis();
        const ShSummary &x = netr->summary;
        bool ready = !strcmp(netr->summaryFor, webSummary);
        o.add(",\"ready\":%d,\"found\":%d", ready, ready && x.ok);
        if (ready && x.ok) {
            o.add(",\"s\":");
            o.str(x.serial);
            o.add(",\"t\":");
            o.str(x.type);
            o.add(",\"site\":");
            o.str(x.site);
            o.add(",\"f\":%.3f,\"rec\":%d", x.freqMhz, x.recovered);
            if (x.haveLaunch) o.add(",\"launch\":[%.5f,%.5f,%lu]", x.launchLat, x.launchLon, (unsigned long)x.launchTime);
            if (x.haveBurst) o.add(",\"burst\":%.0f", x.burstAlt);
            if (x.haveLast)
                o.add(",\"last\":[%.5f,%.5f,%.0f,%.1f,%lu]", x.lastLat, x.lastLon, x.lastAlt, x.lastVelV,
                      (unsigned long)x.lastTime);
            if (x.havePredLand) o.add(",\"land\":[%.5f,%.5f]", x.landLat, x.landLon);
            if (ref && x.haveLast)
                addDistBrg(o, "d", "b", rl, rn, x.lastLat, x.lastLon);
        }
    } else {
        return web.send(400, "text/plain", "near, landed, launches or summary\n");
    }
    o.add("}");
    apiSend(o);
}

// Signal page of the web: the idle level (sampled after each screen redraw), the last frame and the distance.
static void apiLive()
{
    StrOut o = apiOut();
    o.add("{\"idle\":%.1f,\"last\":%.1f,\"fage\":%ld", rssiIdle, haveLast ? lastRssi : 0.0f,
          lastOkMs ? (long)((millis() - lastOkMs) / 1000) : -1L);
    if (myFixOk() && track.have)
        addDistBrg(o, "dist", "brg", nmea.fix.lat, nmea.fix.lon, track.lat, track.lon);
    o.add(",\"gage\":%ld}", track.have ? (long)((millis() - track.ms) / 1000) : -1L);
    apiSend(o);
}

// GPS page of the web: fix, precision, satellites of every constellation, position, time, aid.
static void apiGps()
{
    StrOut o = apiOut();
    const GpsFix &g = nmea.fix;
    bool fix = myFixOk();
    char clk[12];
    localClock(clk, sizeof(clk), true);
    o.add("{\"seen\":%d,\"fix\":%d,\"type\":%u,\"used\":%u,\"hdop\":%.1f,\"pdop\":%.1f,\"first\":%lu,\"up\":%lu",
          gpsSeen, fix, g.fixType, g.sats, g.hdop, g.pdop, (unsigned long)(firstFixMs / 1000),
          (unsigned long)(millis() / 1000));
    if (fix) o.add(",\"lat\":%.6f,\"lon\":%.6f,\"alt\":%.0f,\"kmh\":%.1f,\"crs\":%.0f", g.lat, g.lon, g.altM, g.speedKmh, g.courseDeg);
    if (myPosSaved) o.add(",\"saved\":[%.4f,%.4f]", myLat, myLon);
    o.add(",\"clock\":");
    o.str(clk);
    o.add(",\"utc\":%d,\"aid\":", !cfg.tzMin && cfg.dst == TZ_DST_OFF);
    o.str(aidSent ? aidText : gpsModel == GPS_MODEL_L76K ? "not for this GPS model" : firstFixMs ? "not needed" : "waiting for time");
    o.add(",\"sv\":[");
    static const char SYS[GNSS_COUNT] = {'G', 'R', 'E', 'C', 'J'};
    bool first = true;
    for (int k = 0; k < GNSS_COUNT; k++)
        for (int i = 0; i < nmea.nSv[k]; i++) {
            const SatInView &v = nmea.sv[k][i];
            o.add("%s[\"%c\",%u,%d,%u,%u]", first ? "" : ",", SYS[k], v.prn, v.elev, v.az, v.snr);
            first = false;
        }
    o.add("]}");
    apiSend(o);
}

// Info page of the web: the same lines as on the T-Deck, with their colour.
static void apiInfo()
{
    StrOut o = apiOut();
    o.add("{\"l\":[");
    int n = 0;
    diagLines([&](int row, uint16_t col, const String &t) {
        const char *k = col == UI_GOOD ? "good" : col == UI_MSG ? "msg" : col == UI_ACCENT ? "on" : col == UI_WARN ? "warn"
                        : col == UI_LABEL ? "label" : col == UI_TEXT ? "text" : "dim";
        o.add("%s[%d,\"%s\",", n++ ? "," : "", row, k);
        o.str(t.c_str());
        o.add("]");
    }, true);
    o.add("]}");
    apiSend(o);
}

// Scan progress for the web page: both sweeps as hex bytes (dBm + 160), candidates, phase.
static void apiScan()
{
    StrOut o = apiOut();
    o.add("{\"on\":%d,\"phase\":%d,\"pos\":%d,\"bins\":%d,\"round\":%d,\"noise\":%d,\"np\":%d,\"s\":%lu",
          scanning, scanPhase, scanPos, SCAN_BINS, scanRound, scanNoise, nPlist,
          scanning ? (unsigned long)((millis() - scanStartMs) / 1000) : 0UL);
    for (int k = 0; k < 2; k++) {
        const int8_t *a = k ? scanHold : scanRssi;
        o.add(k ? "\",\"h\":\"" : ",\"r\":\"");
        for (int i = 0; i < SCAN_BINS; i++) o.add("%02x", (unsigned)constrain(a[i] + 160, 0, 255));
    }
    o.add("\",\"c\":[");
    for (int i = 0; i < scanNCand; i++)
        o.add("%s[%lu,%d,%d,%d]", i ? "," : "", (unsigned long)scanCandKhz[i], scanCandRssi[i], scanCandType[i],
              i == scanIdx && scanPhase >= SCAN_TRY);
    o.add("]}");
    apiSend(o);
}

// Rows the page handles itself: text fields, and lists that on the T-Deck open over the settings.
static const char *settingKind(int item)
{
    switch (item) {
    case 2: case 3: case 4: case 28: case 39: return "text";
#if PRED_SERVER
    case 45: case 46: return "text";
#endif
    case 12: case 25: case 32: return "list";
    case 19: return "radio";
    case 20: case 14: case 51: return "info";
    default: return "action";
    }
}

// Colour of a settings value as the class of the web page (.k-...): the same names as the CSS there.
static const char *colorClass(uint16_t c)
{
    const struct { // not static: the theme can change
        uint16_t col;
        const char *cls;
    } M[] = {{UI_ACCENT, "on"}, {UI_WARN, "warn"}, {UI_BAD, "bad"}, {UI_GOOD, "good"}, {UI_POS, "pos"},
             {UI_MSG, "msg"},   {UI_LINE, "na"},   {UI_LABEL, "label"}, {UI_TEXT, "text"}};
    for (const auto &m : M)
        if (c == m.col) return m.cls;
    return "dim";
}

static void apiSettings()
{
    StrOut o = apiOut();
    static const char *vals[SET_ROWS];
    static char store[SET_ROWS][40];
    static uint16_t cols[SET_ROWS];
    for (int i = 0; i < SET_ROWS; i++) vals[i] = nullptr;
    settingsValues([](int i, uint16_t col, const char *t) {
        if (i < 0 || i >= SET_ROWS) return;
        snprintf(store[i], sizeof(store[i]), "%s", t);
        vals[i] = store[i];
        cols[i] = col;
    });
    o.add("{\"tabs\":[");
    for (int t = 0; t < SET_TABS; t++) {
        o.add("%s{\"name\":", t ? "," : "");
        o.str(SET_TAB_NAME[t]);
        o.add(",\"rows\":[");
        for (int r = 0; r < SET_TAB_N[t]; r++) {
            int it = SET_TAB_ITEMS[t][r];
            o.add("%s{\"i\":%d,\"name\":", r ? "," : "", it);
            o.str(SET_NAME[it]);
            o.add(",\"val\":");
            o.str(vals[it] ? vals[it] : "");
            o.add(",\"c\":\"%s\",\"k\":\"%s\"}", colorClass(cols[it]), settingKind(it));
        }
        o.add("]}");
    }
    o.add("]}");
    apiSend(o);
}

// /api/setting?item=N[&text=...]: the same as pressing the row on the T-Deck, or typing the field.
// A row of this build: in one of the tabs (rows 44-46 exist only with the prediction server).
static bool setRowExists(int item)
{
    for (int t = 0; t < SET_TABS; t++)
        for (int r = 0; r < SET_TAB_N[t]; r++)
            if (SET_TAB_ITEMS[t][r] == item) return true;
    return false;
}

static void apiSetting()
{
    int item = web.arg("item").toInt();
    if (!setRowExists(item)) return web.send(400, "text/plain", "no such row\n");
    uint32_t msg0 = uiMsgMs; // the T-Deck's message about this row goes back to the page
    const char *k = settingKind(item);
    if (!strcmp(k, "text")) {
        if (!web.hasArg("text")) return web.send(400, "text/plain", "text needed\n");
        String t = web.arg("text");
        if (item == 28) {
            setAprsPass(t);
        } else {
            editKind = item == 39 ? 8 : item == 45 ? 9 : item == 46 ? 10 : (uint8_t)item;
            textInput = t;
            applyText(false);
            textEditing = false;
        }
    } else if (!strcmp(k, "action")) {
        bool info = shInfoOpen;
        settingsAction(item);
        if (shInfoOpen && !info) { // the SondeHub explanation: shown by the page, not on the T-Deck
            shInfoOpen = false;
            drawUi();
            return web.send(200, "text/plain", "SHINFO\n");
        }
    } else {
        return web.send(400, "text/plain", "handled by the page\n");
    }
    drawUi();
    web.send(200, "text/plain", uiMsgMs != msg0 && uiMsg[0] ? String(uiMsg) + "\n" : String("OK\n"));
}

// /api/list?l=tz | wifi[&scan=1] | saved, and &pick=N to choose a row.
static void apiList()
{
    String l = web.arg("l");
    bool pick = web.hasArg("pick");
    int n = web.arg("pick").toInt();
    StrOut o = apiOut();
    if (l == "tz") {
        if (pick) {
            tzPick(n);
            return web.send(200, "text/plain", "OK\n");
        }
        o.add("{\"cur\":%d,\"rows\":[", tz_zone_index(cfg.tzMin));
        for (int i = 0; i < TZ_ZONE_COUNT; i++) {
            char z[12];
            tz_offset_name(TZ_ZONES[i].min, z, sizeof(z));
            char b[80];
            snprintf(b, sizeof(b), "%s  %s", z, TZ_ZONES[i].places);
            o.add("%s", i ? "," : "");
            o.str(b);
        }
        o.add("]}");
    } else if (l == "wifi") {
        if (web.hasArg("scan")) {
            wifiScanning = true; // wifiPick takes its result
            uploader_scan_start();
            return web.send(200, "text/plain", "OK\n");
        }
        if (pick) {
            String pw = web.arg("pass");
            if (pw.length() > 63) return web.send(400, "text/plain", "password: up to 63 characters\n");
            for (char c : pw)
                if ((uint8_t)c < 0x20) return web.send(400, "text/plain", "password: no control characters\n");
            if (!wifiPick(n, false, web.hasArg("pass") ? pw.c_str() : nullptr))
                return web.send(400, "text/plain", "no such network\n");
            return web.send(200, "text/plain", "OK\n");
        }
        int c = uploader_scan_result(wifiNets, WIFI_SCAN_MAX);
        o.add("{\"state\":%d,\"rows\":[", c < 0 ? c : 0);
        for (int i = 0; i < c; i++) {
            o.add("%s{\"n\":", i ? "," : "");
            o.str(wifiNets[i].ssid);
            o.add(",\"rssi\":%d,\"lock\":%d}", wifiNets[i].rssi, wifiNets[i].secure);
        }
        o.add("]}");
    } else if (l == "saved") {
        if (pick) {
            savedPick(n); // 0: keep the network in use (asks first), else that saved network
            return web.send(200, "text/plain", "OK\n");
        }
        wifiSavedLoad();
        o.add("{\"ssid\":");
        o.str(cfg.ssid);
        o.add(",\"rows\":[");
        for (int i = 0; i < nWifiSaved; i++) {
            o.add("%s", i ? "," : "");
            o.str(wifiSaved[i].ssid);
        }
        o.add("]}");
    } else {
        return web.send(400, "text/plain", "l: tz, wifi, saved\n");
    }
    apiSend(o);
}

static void webUiPage();

// Starts the server once Wi-Fi is up, stops it when the settings are turned off.
void pollDebugServer()
{
    bool want = (cfg.dbgServer || cfg.webUi || cfg.apps == 2) && WiFi.status() == WL_CONNECTED;
    static bool routes = false;
    static bool announced = false;
    if (want && !webRunning) {
        if (!routes) { // register once: begin/stop may repeat when the setting is toggled
            web.on("/", [] {
                if (!cfg.webUi && cfg.dbgServer) { // only the debug pages are on
                    web.sendHeader("Location", "/debug");
                    return web.send(302, "text/plain", "");
                }
                gate(GATE_WEB, webUiPage);
            });
            web.on("/debug", [] { gate(GATE_DEBUG, webRoot); });
            web.on("/api/state", [] { gate(GATE_WEB, apiState); });
            web.on("/api/track", [] { gate(GATE_WEB, apiTrack); });
            web.on("/api/theme", [] { gate(GATE_FILES, apiTheme); }); // also the debug page
            web.on("/api/presets", [] { gate(GATE_WEB, apiPresets); });
            web.on("/api/scan", [] { gate(GATE_WEB, apiScan); });
            web.on("/api/sh", [] { gate(GATE_WEB, apiSh); });
            web.on("/api/live", [] { gate(GATE_WEB, apiLive); });
            web.on("/api/gps", [] { gate(GATE_WEB, apiGps); });
            web.on("/api/info", [] { gate(GATE_WEB, apiInfo); });
            web.on("/api/settings", [] { gate(GATE_WEB, apiSettings); });
            web.on("/api/do", HTTP_POST, [] { gate(GATE_WEB | GATE_ACT, apiDo); });
            web.on("/api/setting", HTTP_POST, [] { gate(GATE_WEB | GATE_ACT, apiSetting); });
            web.on("/api/list", [] { // reading a list is free, choosing a row or scanning acts
                gate(GATE_WEB | (web.hasArg("pick") || web.hasArg("scan") ? GATE_ACT : 0), apiList);
            });
            web.on("/status", [] { gate(GATE_DEBUG, webStatus); });
            web.on("/log", [] { gate(GATE_DEBUG, webLog); });
            web.on("/shot.bmp", [] { gate(GATE_DEBUG, webShot); });
            web.on("/upload_last", [] { gate(GATE_DEBUG, webUploadLast); });
            web.on("/sdhash", [] { gate(GATE_DEBUG, webSdHash); });
            web.on("/key", [] { gate(GATE_DEBUG | GATE_ACT, webKey); });
            web.on("/set", [] { gate(GATE_DEBUG | GATE_ACT, webSet); });
            web.on("/touch", [] { gate(GATE_DEBUG | GATE_ACT, webTouch); });
            web.on("/reboot", [] { gate(GATE_DEBUG | GATE_ACT, webReboot); });
            web.on("/i2c", [] { gate(GATE_DEBUG | GATE_ACT, webI2c); });
            web.on("/files", [] { gate(GATE_FILES, webFiles); });
            web.on("/dl", [] { gate(GATE_FILES, webDownload); });
            web.on("/upload", HTTP_POST, [] { gate(GATE_FILES, webUploadDone); }, webUploadData);
            web.on("/rename", HTTP_POST, [] { gate(GATE_FILES | GATE_ACT, webRename); });
            web.on("/delete", HTTP_POST, [] { gate(GATE_FILES | GATE_ACT, webDelete); });
            web.on("/live.json", webLiveJson);
            routes = true;
        }
        web.begin();
        static const char *hdr[] = {"X-TDeck", "Sec-Fetch-Site", "If-None-Match"}; // after begin(), which resets it
        web.collectHeaders(hdr, 3);
        webRunning = true;
        announced = false;
    }
    if (webRunning && (cfg.dbgServer || cfg.webUi) && !announced) {
        announced = true;
        String ip = WiFi.localIP().toString();
        logLine(logPath, (String("# web server on http://") + ip + "/").c_str());
        // Not over a fresh message (e.g. why a Wi-Fi just tried was left): the address is in the log anyway.
        if (millis() - uiMsgMs > 8000)
            setMsg((String(cfg.webUi ? "web: http://" : "debug: http://") + ip + (cfg.webUi ? "/" : "/debug")).c_str());
    }
    if (!cfg.dbgServer && !cfg.webUi) announced = false;
    if (!want && webRunning) {
        web.stop();
        webRunning = false;
    }
    if (webRunning) web.handleClient();
}
