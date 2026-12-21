// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "mqttws.h"
#include <stdio.h>
#include <string.h>

static void base64(const uint8_t *d, size_t n, char *out)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t k = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out[k++] = T[v >> 18 & 63];
        out[k++] = T[v >> 12 & 63];
        out[k++] = i + 1 < n ? T[v >> 6 & 63] : '=';
        out[k++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[k] = 0;
}

size_t ws_handshake(char *out, size_t n, const char *host, const char *path, const uint8_t key[16])
{
    char k64[25];
    base64(key, 16, k64);
    int len = snprintf(out, n,
                       "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                       "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: mqtt\r\n"
                       "User-Agent: t-deck-sonde-tracker (read-only)\r\n\r\n",
                       path, host, k64);
    return len > 0 && (size_t)len < n ? (size_t)len : 0;
}

size_t ws_headers_end(const uint8_t *d, size_t len)
{
    for (size_t i = 3; i < len; i++)
        if (d[i - 3] == '\r' && d[i - 2] == '\n' && d[i - 1] == '\r' && d[i] == '\n') return i + 1;
    return 0;
}

bool ws_upgrade_ok(const char *headers, size_t len)
{
    // "HTTP/1.1 101 Switching Protocols": the subprotocol is the one asked, the only one the broker has.
    return len >= 12 && !strncmp(headers, "HTTP/1.1 101", 12);
}

size_t ws_frame(uint8_t *out, size_t n, const uint8_t *payload, size_t plen, const uint8_t mask[4], bool pong)
{
    size_t h = plen < 126 ? 2 : plen < 65536 ? 4 : 10;
    if (n < h + 4 + plen) return 0;
    out[0] = 0x80 | (pong ? 0x0A : 0x02); // FIN, binary or pong
    if (plen < 126) {
        out[1] = 0x80 | (uint8_t)plen;
    } else if (plen < 65536) {
        out[1] = 0x80 | 126;
        out[2] = (uint8_t)(plen >> 8);
        out[3] = (uint8_t)plen;
    } else {
        out[1] = 0x80 | 127;
        for (int i = 0; i < 8; i++) out[2 + i] = (uint8_t)((uint64_t)plen >> (56 - 8 * i));
    }
    memcpy(out + h, mask, 4);
    for (size_t i = 0; i < plen; i++) out[h + 4 + i] = payload[i] ^ mask[i & 3];
    return h + 4 + plen;
}

// Fixed header (type byte + remaining length) in front of a variable part already built at out + 5.
static size_t finish(uint8_t *out, uint8_t first, size_t rem)
{
    uint8_t len[4];
    size_t k = 0;
    size_t r = rem;
    do {
        uint8_t b = r & 0x7F;
        r >>= 7;
        len[k++] = b | (r ? 0x80 : 0);
    } while (r && k < 4);
    memmove(out + 1 + k, out + 5, rem);
    out[0] = first;
    memcpy(out + 1, len, k);
    return 1 + k + rem;
}

static size_t putStr(uint8_t *p, const char *s)
{
    size_t l = strlen(s);
    p[0] = (uint8_t)(l >> 8);
    p[1] = (uint8_t)l;
    memcpy(p + 2, s, l);
    return 2 + l;
}

size_t mqtt_connect(uint8_t *out, size_t n, const char *clientId, uint16_t keepaliveS)
{
    if (n < 5 + 12 + strlen(clientId)) return 0;
    uint8_t *p = out + 5;
    size_t k = putStr(p, "MQTT");
    p[k++] = 4;    // protocol level 3.1.1
    p[k++] = 0x02; // clean session, no login
    p[k++] = (uint8_t)(keepaliveS >> 8);
    p[k++] = (uint8_t)keepaliveS;
    k += putStr(p + k, clientId);
    return finish(out, 0x10, k);
}

static size_t subUnsub(uint8_t *out, size_t n, uint8_t first, uint16_t packetId, const char *topic, bool qos)
{
    if (n < 5 + 5 + strlen(topic)) return 0;
    uint8_t *p = out + 5;
    p[0] = (uint8_t)(packetId >> 8);
    p[1] = (uint8_t)packetId;
    size_t k = 2 + putStr(p + 2, topic);
    if (qos) p[k++] = 0; // QoS 0
    return finish(out, first, k);
}

size_t mqtt_subscribe(uint8_t *out, size_t n, uint16_t packetId, const char *topic)
{
    return subUnsub(out, n, 0x82, packetId, topic, true);
}

size_t mqtt_unsubscribe(uint8_t *out, size_t n, uint16_t packetId, const char *topic)
{
    return subUnsub(out, n, 0xA2, packetId, topic, false);
}

size_t mqtt_pingreq(uint8_t *out, size_t n)
{
    if (n < 2) return 0;
    out[0] = 0xC0;
    out[1] = 0;
    return 2;
}

size_t mqtt_disconnect(uint8_t *out, size_t n)
{
    if (n < 2) return 0;
    out[0] = 0xE0;
    out[1] = 0;
    return 2;
}

void mqws_init(MqttWs *w, uint8_t *in, size_t inCap, uint8_t *mq, size_t mqCap)
{
    memset(w, 0, sizeof(*w));
    w->in = in;
    w->inCap = inCap;
    w->mq = mq;
    w->mqCap = mqCap;
}

static void dropUsed(MqttWs *w)
{
    if (!w->mqUsed) return;
    memmove(w->mq, w->mq + w->mqUsed, w->mqLen - w->mqUsed);
    w->mqLen -= w->mqUsed;
    w->mqUsed = 0;
}

bool mqws_feed(MqttWs *w, const uint8_t *d, size_t n)
{
    if (w->error) return false;
    dropUsed(w);
    if (w->inLen + n > w->inCap) return !(w->error = true);
    memcpy(w->in + w->inLen, d, n);
    w->inLen += n;
    for (;;) {
        if (w->inLen < 2) return true;
        uint8_t op = w->in[0] & 0x0F;
        bool masked = w->in[1] & 0x80;
        uint64_t len = w->in[1] & 0x7F;
        size_t h = 2;
        if (len == 126) {
            if (w->inLen < 4) return true;
            len = (uint64_t)w->in[2] << 8 | w->in[3];
            h = 4;
        } else if (len == 127) {
            if (w->inLen < 10) return true;
            len = 0;
            for (int i = 0; i < 8; i++) len = len << 8 | w->in[2 + i];
            h = 10;
        }
        size_t mh = masked ? 4 : 0;
        if (len > w->inCap || h + mh + len > w->inCap) return !(w->error = true);
        if (w->inLen < h + mh + len) return true; // the rest of the frame is still on its way
        uint8_t *pl = w->in + h + mh;
        if (masked)
            for (size_t i = 0; i < len; i++) pl[i] ^= w->in[h + (i & 3)];
        if (op == 0 || op == 1 || op == 2) { // continuation, text, binary: all part of the MQTT stream
            if (w->mqLen + len > w->mqCap) return !(w->error = true);
            memcpy(w->mq + w->mqLen, pl, len);
            w->mqLen += len;
        } else if (op == 8) {
            w->closed = true;
        } else if (op == 9) {
            w->pingPending = true;
            w->pingLen = len < sizeof(w->pingData) ? len : sizeof(w->pingData);
            memcpy(w->pingData, pl, w->pingLen);
        } else if (op != 10) {
            return !(w->error = true);
        }
        size_t used = h + mh + len;
        memmove(w->in, w->in + used, w->inLen - used);
        w->inLen -= used;
    }
}

bool mqws_next(MqttWs *w, MqttPacket *p)
{
    dropUsed(w);
    if (w->error || w->mqLen < 2) return false;
    size_t rem = 0, i = 1;
    for (int shift = 0;; shift += 7, i++) {
        if (i >= w->mqLen) return false;
        if (i > 4) {
            w->error = true;
            return false;
        }
        rem |= (size_t)(w->mq[i] & 0x7F) << shift;
        if (!(w->mq[i] & 0x80)) break;
    }
    size_t h = i + 1;
    if (h + rem > w->mqCap) {
        w->error = true;
        return false;
    }
    if (w->mqLen < h + rem) return false;
    p->type = w->mq[0] >> 4;
    p->flags = w->mq[0] & 0x0F;
    p->body = w->mq + h;
    p->len = rem;
    w->mqUsed = h + rem;
    return true;
}

bool mqtt_publish_parse(const MqttPacket &p, const char **topic, size_t *topicLen, const uint8_t **payload,
                        size_t *payloadLen)
{
    if (p.type != MQTT_PUBLISH || p.len < 2) return false;
    size_t tl = (size_t)p.body[0] << 8 | p.body[1];
    size_t off = 2 + tl + (((p.flags >> 1) & 3) ? 2 : 0); // packet id only with QoS 1 or 2
    if (off > p.len) return false;
    *topic = (const char *)p.body + 2;
    *topicLen = tl;
    *payload = p.body + off;
    *payloadLen = p.len - off;
    return true;
}
