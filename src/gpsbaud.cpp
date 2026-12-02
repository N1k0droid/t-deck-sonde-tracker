// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "gpsbaud.h"
#include "bytes.h"
#include "ubx.h"
#include <stdio.h>
#include <string.h>

const uint32_t GPS_BAUDS[GPS_BAUD_N] = {38400, 9600, 115200, 57600, 19200, 4800, 230400};

uint32_t gps_factory_baud(GpsModel m)
{
    return m == GPS_MODEL_UBLOX ? 38400 : m == GPS_MODEL_L76K ? 9600 : 0;
}

const char *gps_model_name(GpsModel m)
{
    return m == GPS_MODEL_UBLOX ? "u-blox" : m == GPS_MODEL_L76K ? "L76K" : "unknown";
}

static size_t ubx_finish(uint8_t *out, uint8_t cls, uint8_t id, uint16_t payloadLen)
{
    out[0] = 0xB5;
    out[1] = 0x62;
    out[2] = cls;
    out[3] = id;
    put_le16(out + 4, payloadLen);
    size_t len = 8 + payloadLen;
    ubx_checksum(out, len, &out[len - 2], &out[len - 1]);
    return len;
}

size_t ubx_mon_ver_poll(uint8_t *out) { return ubx_finish(out, 0x0A, 0x04, 0); }

size_t ubx_valget_baud(uint8_t *out, uint8_t layer)
{
    uint8_t *p = out + 6;
    p[0] = 0; // version
    p[1] = layer;
    put_le16(p + 2, 0); // position
    put_le32(p + 4, UBX_KEY_UART1_BAUD);
    return ubx_finish(out, 0x06, 0x8B, 8);
}

size_t ubx_valset_uart_ram(uint8_t *out, uint32_t baud)
{
    uint8_t *p = out + 6;
    p[0] = 0;    // version
    p[1] = 0x01; // RAM: lost at power-off
    p[2] = p[3] = 0;
    put_le32(p + 4, UBX_KEY_UART1_BAUD);
    put_le32(p + 8, baud);
    put_le32(p + 12, UBX_KEY_UART1_NMEA_OUT);
    p[16] = 1;
    return ubx_finish(out, 0x06, 0x8A, 17);
}

size_t ubx_cfg_factory(uint8_t *out)
{
    uint8_t *p = out + 6;
    put_le32(p, 0xFFFFFFFFu);     // clear: all saved config (BBR and Flash, no deviceMask)
    put_le32(p + 4, 0);           // save: nothing
    put_le32(p + 8, 0xFFFFFFFFu); // load: rebuild the current config from defaults
    return ubx_finish(out, 0x06, 0x09, 12);
}

bool ubx_valget_baud_parse(const uint8_t *f, size_t len, uint8_t *layer, uint32_t *baud)
{
    if (len < 8 + 12 || f[2] != 0x06 || f[3] != 0x8B) return false;
    size_t pl = get_le16(f + 4);
    if (pl < 12 || pl + 8 > len) return false;
    if (get_le32(f + 10) != UBX_KEY_UART1_BAUD) return false;
    *layer = f[7];
    *baud = get_le32(f + 14);
    return true;
}

size_t nmea_cmd(char *out, size_t n, const char *body)
{
    uint8_t cs = 0;
    for (const char *s = body; *s; s++) cs ^= (uint8_t)*s;
    int k = snprintf(out, n, "$%s*%02X\r\n", body, cs);
    return k > 0 && (size_t)k < n ? (size_t)k : 0;
}

static uint32_t casic_sum(const uint8_t *f, uint16_t plen)
{
    uint32_t s = ((uint32_t)f[5] << 24) + ((uint32_t)f[4] << 16) + plen;
    for (uint16_t i = 0; i + 4 <= plen; i += 4) s += get_le32(f + 6 + i);
    return s;
}

size_t casic_poll(uint8_t *out, uint8_t cls, uint8_t id)
{
    out[0] = 0xBA;
    out[1] = 0xCE;
    put_le16(out + 2, 0);
    out[4] = cls;
    out[5] = id;
    put_le32(out + 6, casic_sum(out, 0));
    return CASIC_POLL_LEN;
}

bool casic_prt_baud(const uint8_t *f, size_t len, uint32_t *baud)
{
    if (len < 6 + 8 + 4 || f[4] != 0x06 || f[5] != 0x00 || f[6] != 0) return false; // UART0 only
    *baud = get_le32(f + 10);
    return true;
}

bool CasicReader::feed(uint8_t c)
{
    if (n == 0) {
        if (c == 0xBA) buf[n++] = c;
        return false;
    }
    if (n == 1) {
        if (c == 0xCE) buf[n++] = c;
        else n = c == 0xBA ? 1 : 0;
        return false;
    }
    buf[n++] = c;
    if (n == 4) {
        size_t plen = get_le16(buf + 2);
        need = 6 + plen + 4;
        if (plen % 4 || need > sizeof(buf)) {
            n = 0;
            return false;
        }
    }
    if (n < 6 || n < need) return false;
    uint16_t plen = get_le16(buf + 2);
    bool ok = get_le32(buf + 6 + plen) == casic_sum(buf, plen);
    flen = ok ? n : 0;
    n = 0;
    return ok;
}

void GpsBaudSearch::begin(uint32_t first, uint32_t now)
{
    n = 0;
    bool known = false;
    for (int i = 0; i < GPS_BAUD_N; i++) known = known || GPS_BAUDS[i] == first;
    if (known) list[n++] = first;
    for (int i = 0; i < GPS_BAUD_N; i++)
        if (GPS_BAUDS[i] != first || !known) list[n++] = GPS_BAUDS[i];
    idx = 0;
    isFound = false;
    heardMs = 0;
    switchMs = now;
    nRounds = 0;
}

bool GpsBaudSearch::heard(uint32_t now)
{
    heardMs = now;
    nRounds = 0;
    if (isFound) return false;
    isFound = true;
    return true;
}

bool GpsBaudSearch::tick(uint32_t now)
{
    if (isFound) {
        if (now - heardMs <= GPS_LOST_MS) return false;
        isFound = false;
    } else if (now - switchMs < GPS_DWELL_MS) {
        return false;
    }
    idx = (idx + 1) % n;
    if (idx == 0) nRounds++;
    switchMs = now;
    return true;
}

void GpsBaudSearch::use(uint32_t baud, uint32_t now)
{
    for (int i = 0; i < n; i++)
        if (list[i] == baud) idx = i;
    isFound = false;
    switchMs = now;
}
