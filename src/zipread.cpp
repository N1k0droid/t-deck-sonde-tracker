// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "zipread.h"
#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int zip_local(const uint8_t *p, ZipEntry *e)
{
    uint32_t sig = le32(p);
    if (sig == 0x02014B50 || sig == 0x06054B50) return 0; // central directory / its end
    if (sig != 0x04034B50) return -1;
    e->flags = le16(p + 6);
    e->method = le16(p + 8);
    e->crc = le32(p + 14);
    e->csize = le32(p + 18);
    e->usize = le32(p + 22);
    e->nameLen = le16(p + 26);
    e->extraLen = le16(p + 28);
    if (e->flags & 0x0009) return -1; // bit 0 encrypted, bit 3 sizes after the data
    if (e->method != 0 && e->method != 8) return -1;
    if (e->csize == 0xFFFFFFFF || e->usize == 0xFFFFFFFF) return -1; // zip64
    if (e->method == 0 && e->csize != e->usize) return -1;
    return 1;
}

// Decimal number of 1..7 digits at s; its value in *v. Returns the digits read (0: none).
static size_t number(const char *s, size_t n, uint32_t *v)
{
    size_t i = 0;
    *v = 0;
    while (i < n && i < 7 && s[i] >= '0' && s[i] <= '9') *v = *v * 10 + (uint32_t)(s[i++] - '0');
    if (i < n && s[i] >= '0' && s[i] <= '9') return 0; // too long
    return i;
}

bool zip_map_name(const char *name, size_t len)
{
    if (len < 6 || len > ZIP_NAME_MAX || memcmp(name, "maps/", 5)) return false;
    const char *s = name + 5;
    size_t n = len - 5;
    if ((n == 10 && !memcmp(s, "center.txt", 10)) || (n == 15 && !memcmp(s, "ATTRIBUTION.txt", 15))) return true;
    uint32_t z, x, y;
    size_t k = number(s, n, &z);
    if (!k || z > 17 || k >= n || s[k] != '/') return false;
    s += k + 1, n -= k + 1;
    k = number(s, n, &x);
    if (!k || k >= n || s[k] != '/') return false;
    s += k + 1, n -= k + 1;
    k = number(s, n, &y);
    if (!k || n - k != 4 || memcmp(s + k, ".png", 4)) return false;
    uint32_t side = 1u << z; // tile numbers exist only up to 2^z - 1
    return x < side && y < side;
}

uint32_t zip_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

uint64_t zip_space_needed(uint32_t files, uint64_t bytes, uint32_t cluster)
{
    return bytes + (uint64_t)files * cluster;
}
