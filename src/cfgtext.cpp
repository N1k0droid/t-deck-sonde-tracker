// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "cfgtext.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static bool keyChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

bool cfgtext_next(const char *text, size_t len, size_t *pos, char key[CFG_KEY_MAX], char val[CFG_VAL_MAX])
{
    size_t p = *pos;
    if (p == 0 && len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) p = 3;
    while (p < len) {
        size_t s = p, e = p;
        while (e < len && text[e] != '\n') e++;
        p = e < len ? e + 1 : e;
        size_t end = e;
        if (end > s && text[end - 1] == '\r') end--;
        if (end == s || text[s] == '#') continue;
        size_t k = s;
        while (k < end && keyChar(text[k])) k++;
        if (k == s || k >= end || text[k] != '=' || k - s >= CFG_KEY_MAX) continue;
        size_t vlen = end - k - 1;
        if (vlen >= CFG_VAL_MAX) continue;
        memcpy(key, text + s, k - s);
        key[k - s] = 0;
        memcpy(val, text + k + 1, vlen);
        val[vlen] = 0;
        *pos = p;
        return true;
    }
    *pos = p;
    return false;
}

bool cfgtext_val_ok(const char *val)
{
    size_t n = 0;
    for (const char *c = val; *c; c++, n++)
        if (*c == '\n' || *c == '\r') return false;
    return n < CFG_VAL_MAX;
}

void cfgtext_hex(char *out, const uint8_t *d, size_t n)
{
    static const char *H = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = H[d[i] >> 4];
        out[2 * i + 1] = H[d[i] & 15];
    }
    out[2 * n] = 0;
}

static int hexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool cfgtext_hex_read(const char *text, uint8_t *d, size_t n)
{
    if (strlen(text) != 2 * n) return false;
    for (size_t i = 0; i < n; i++) {
        int a = hexVal(text[2 * i]), b = hexVal(text[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        d[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

bool cfgtext_long(const char *text, long lo, long hi, long *out)
{
    if (!*text) return false;
    char *e;
    errno = 0;
    long v = strtol(text, &e, 10);
    if (*e || errno || v < lo || v > hi) return false;
    *out = v;
    return true;
}

bool cfgtext_double(const char *text, double *out)
{
    if (!*text) return false;
    char *e;
    errno = 0;
    double v = strtod(text, &e);
    if (*e || errno || v != v) return false;
    *out = v;
    return true;
}
