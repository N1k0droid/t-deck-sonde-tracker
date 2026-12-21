// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stdint.h>

// Frequency correction for the RS41 without a frequency error reading (the SX1262 has none in FSK).
// After Reed-Solomon the right bits are known: with the receiver off centre the demodulator errs more
// one way (0 read as 1) than the other, which gives the side; or, in dither mode, the receiver tries
// half a step above and below on alternate frames and moves where fewer bytes needed correcting.
// Wide filter while searching, narrow once the sonde is held and centred. Portable, host-tested.

#define AFC_OFF 0
#define AFC_FLIPS 1
#define AFC_DITHER 2

struct AfcCfg {
    uint8_t mode = AFC_OFF;
    int8_t sign = 1;           // flips: which way 0->1 errors push (set from the bench)
    float stepKhz = 0.5f;
    float maxKhz = 8.0f;       // never further than this from the set frequency
    uint8_t lockFrames = 3;    // good frames with no move before the narrow filter
    uint32_t narrowLostMs = 2500; // narrow filter and no frame this long: back to the wide one
    uint32_t lostMs = 4000;    // no frame this long: back to the set frequency
};

struct Afc {
    AfcCfg cfg;
    float offKhz;    // correction of the set frequency
    bool narrow;     // lock filter in use
    int stable;      // good frames in a row without a move
    int backoff;     // good frames to wait before the narrow filter again
    int8_t side;     // dither: +1 / -1 for the next frame
    int errSum[2];   // dither: corrections summed per side (0: below, 1: above)
    int nSide[2];
    int lastF01, lastF10, lastErr;
    uint32_t moves = 0;
};

void afc_reset(Afc *a);
// Bits read 1 where 0 was sent (f01) and the opposite (f10), as the demodulator gave them.
void afc_count_flips(const uint8_t *rx, const uint8_t *good, int n, int *f01, int *f10);
// The same for an RS41 frame: frame = corrected descrambled frame of frameLen bytes, rx = the n bytes the
// radio gave after the sync word, with the polarity it was set to.
void afc_rs41_flips(const uint8_t *frame, int frameLen, const uint8_t *rx, int n, bool invert, int *f01, int *f10);
// A good frame: its flips and corrected symbols (dither). True if the tuning or the filter changed.
bool afc_frame(Afc *a, int f01, int f10, int eccSymbols);
// Time since the last good frame. True if the tuning or the filter changed.
bool afc_idle(Afc *a, uint32_t sinceGoodMs);
// Offset to tune now: the correction, plus the dither side.
float afc_tune_khz(const Afc *a);
