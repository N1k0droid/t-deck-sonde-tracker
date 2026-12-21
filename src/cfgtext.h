// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stddef.h>
#include <stdint.h>

// Copy of the settings on the SD card (settings.txt). Portable, tested on host.
//
//   # written by v-0.96-beta21
//   freq=404.5
//   ssid=My Net = home         the value is everything after the first '=', spaces included
//
// Keys are 1-15 characters a-z, 0-9 (the NVS keys); blank lines, '#' comments, a UTF-8 BOM and '\r' are skipped.

#define CFG_KEY_MAX 16
#define CFG_VAL_MAX 160

// Next "key=value" line of text[0..len) from *pos (start at 0). False at the end. Lines that cannot be read
// (no '=', a bad or long key, a long value) are skipped.
bool cfgtext_next(const char *text, size_t len, size_t *pos, char key[CFG_KEY_MAX], char val[CFG_VAL_MAX]);

// A value that a line can hold: no line break, shorter than CFG_VAL_MAX.
bool cfgtext_val_ok(const char *val);

// Bytes as lowercase hexadecimal (2n characters + terminator) and back; hex_read returns false on a bad text
// or a length that is not exactly n bytes.
void cfgtext_hex(char *out, const uint8_t *d, size_t n);
bool cfgtext_hex_read(const char *text, uint8_t *d, size_t n);

// Whole numbers within [lo, hi] and doubles: false on text that is not exactly a number.
bool cfgtext_long(const char *text, long lo, long hi, long *out);
bool cfgtext_double(const char *text, double *out);
