// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Frequency correction from the bit errors of corrected frames (see afc.h).
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "afc.h"
#include "rs41.h"
#include <string.h>

#define NARROW_BACKOFF 10 // good frames on the wide filter after the narrow one lost the sonde

static int bits(uint8_t b)
{
    int n = 0;
    for (; b; b &= (uint8_t)(b - 1)) n++;
    return n;
}

void afc_reset(Afc *a)
{
    AfcCfg c = a->cfg;
    uint32_t m = a->moves;
    memset((void *)a, 0, sizeof(*a));
    a->cfg = c;
    a->moves = m;
    a->side = 1;
}

void afc_count_flips(const uint8_t *rx, const uint8_t *good, int n, int *f01, int *f10)
{
    int a = 0, b = 0;
    for (int i = 0; i < n; i++) {
        uint8_t x = rx[i] ^ good[i];
        a += bits(x & rx[i]);
        b += bits(x & good[i]);
    }
    *f01 = a;
    *f10 = b;
}

void afc_rs41_flips(const uint8_t *frame, int frameLen, const uint8_t *rx, int n, bool invert, int *f01, int *f10)
{
    static uint8_t good[RS41_EXT_LEN];
    if (frameLen > RS41_EXT_LEN) frameLen = RS41_EXT_LEN;
    rs41_frame_to_raw(frame, frameLen, good);
    if (n > frameLen - RS41_HDR_LEN) n = frameLen - RS41_HDR_LEN;
    if (n < 0) n = 0;
    if (invert)
        for (int i = RS41_HDR_LEN; i < RS41_HDR_LEN + n; i++) good[i] = (uint8_t)~good[i];
    afc_count_flips(rx, good + RS41_HDR_LEN, n, f01, f10);
}

static bool move(Afc *a, float dKhz)
{
    float o = a->offKhz + dKhz;
    if (o > a->cfg.maxKhz) o = a->cfg.maxKhz;
    if (o < -a->cfg.maxKhz) o = -a->cfg.maxKhz;
    if (o == a->offKhz) return false;
    a->offKhz = o;
    a->moves++;
    return true;
}

bool afc_frame(Afc *a, int f01, int f10, int eccSymbols)
{
    a->lastF01 = f01;
    a->lastF10 = f10;
    a->lastErr = eccSymbols;
    if (a->cfg.mode == AFC_OFF) return false;
    bool moved = false, changed = false;
    float step = a->cfg.stepKhz;
    if (a->cfg.mode == AFC_FLIPS) {
        int tot = f01 + f10, d = f01 - f10;
        // a clear majority on one side only: a few errors either way say nothing
        if (tot >= 3 && 3 * (d < 0 ? -d : d) >= tot) moved = move(a, (d > 0 ? step : -step) * a->cfg.sign);
    } else {
        int s = a->side > 0;
        a->errSum[s] += eccSymbols;
        a->nSide[s]++;
        a->side = (int8_t)-a->side;
        changed = true;
        if (a->nSide[0] >= 2 && a->nSide[1] >= 2) {
            float lo = (float)a->errSum[0] / a->nSide[0], hi = (float)a->errSum[1] / a->nSide[1];
            if (hi + 1.0f < lo) moved = move(a, step);
            else if (lo + 1.0f < hi) moved = move(a, -step);
            a->errSum[0] = a->errSum[1] = a->nSide[0] = a->nSide[1] = 0;
        }
    }
    if (moved) a->stable = 0;
    else a->stable++;
    if (a->backoff > 0) a->backoff--;
    else if (!a->narrow && a->stable >= a->cfg.lockFrames) {
        a->narrow = true;
        changed = true;
    }
    return moved || changed;
}

bool afc_idle(Afc *a, uint32_t sinceGoodMs)
{
    if (a->cfg.mode == AFC_OFF) return false;
    if (sinceGoodMs >= a->cfg.lostMs) {
        if (a->offKhz == 0 && !a->narrow && a->side == 1 && !a->stable && !a->backoff) return false;
        afc_reset(a);
        return true;
    }
    if (a->narrow && sinceGoodMs >= a->cfg.narrowLostMs) {
        a->narrow = false;
        a->stable = 0;
        a->backoff = NARROW_BACKOFF;
        return true;
    }
    return false;
}

float afc_tune_khz(const Afc *a)
{
    if (a->cfg.mode == AFC_DITHER) return a->offKhz + a->side * a->cfg.stepKhz;
    return a->cfg.mode == AFC_OFF ? 0.0f : a->offKhz;
}
