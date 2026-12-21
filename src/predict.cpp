// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "predict.h"
#include "geo.h"
#include <math.h>
#include <string.h>

static const double DEG = GEO_DEG;

void pred_reset(WindProfile *w)
{
    memset(w, 0, sizeof(*w));
}

static int binOf(double altM)
{
    int b = (int)floor(altM / PRED_BIN_M);
    return b < 0 ? 0 : b >= PRED_BINS ? PRED_BINS - 1 : b;
}

void pred_add(WindProfile *w, double altM, float vH, float dirDeg)
{
    int b = binOf(altM);
    float vN = vH * (float)cos(dirDeg * DEG), vE = vH * (float)sin(dirDeg * DEG);
    if (w->have[b]) {
        // Light smoothing inside a bin; the latest pass (descent) dominates.
        w->vN[b] = 0.7f * w->vN[b] + 0.3f * vN;
        w->vE[b] = 0.7f * w->vE[b] + 0.3f * vE;
    } else {
        w->vN[b] = vN;
        w->vE[b] = vE;
        w->have[b] = true;
    }
}

double pred_air_density(double altM)
{
    if (altM < 0) altM = 0;
    if (altM < 11000.0) return 1.225 * pow(1.0 - 2.25577e-5 * altM, 4.25588);
    return 0.36391 * exp(-(altM - 11000.0) / 6341.62);
}

// Wind for a bin: measured value, else the nearest measured bin, else the current velocity.
static bool windAt(const WindProfile *w, int b, float curVN, float curVE, float *vN, float *vE)
{
    if (w->have[b]) {
        *vN = w->vN[b];
        *vE = w->vE[b];
        return true;
    }
    for (int d = 1; d < PRED_BINS; d++) {
        int lo = b - d, hi = b + d;
        if (hi < PRED_BINS && w->have[hi]) {
            *vN = w->vN[hi];
            *vE = w->vE[hi];
            return false;
        }
        if (lo >= 0 && w->have[lo]) {
            *vN = w->vN[lo];
            *vE = w->vE[lo];
            return false;
        }
    }
    *vN = curVN;
    *vE = curVE;
    return false;
}

Prediction pred_landing(const WindProfile *w, double lat, double lon, double altM, float descentRate, float curVN,
                        float curVE, double groundAltM, const WindProfile *model)
{
    Prediction p = {};
    p.lat = lat;
    p.lon = lon;
    if (descentRate < 0.5f || altM <= groundAltM) return p;
    double rhoNow = pred_air_density(altM);
    double h = altM, dN = 0, dE = 0, t = 0, covered = 0;
    while (h > groundAltM) {
        double next = (ceil(h / PRED_BIN_M) - 1.0) * PRED_BIN_M;
        if (next < groundAltM) next = groundAltM;
        double mid = 0.5 * (h + next);
        double v = descentRate * sqrt(rhoNow / pred_air_density(mid));
        double dt = (h - next) / v;
        float vN, vE;
        int b = binOf(mid);
        if (model && b < binOf(altM) && model->have[b]) {
            vN = model->vN[b];
            vE = model->vE[b];
            p.model = true;
        } else if (windAt(w, b, curVN, curVE, &vN, &vE)) {
            covered += h - next;
        }
        dN += vN * dt;
        dE += vE * dt;
        t += dt;
        h = next;
    }
    p.ok = true;
    p.timeS = (float)t;
    p.driftM = (float)sqrt(dN * dN + dE * dE);
    p.coveragePct = (int)(100.0 * covered / (altM - groundAltM) + 0.5);
    geo_move_m(lat, lon, dE, dN, &p.lat, &p.lon);
    return p;
}

bool pred_prefer_own(int coveragePct, double heightAboveGroundM)
{
    return coveragePct >= PRED_OWN_COVERAGE_PCT || heightAboveGroundM < PRED_OWN_BELOW_M;
}

// Wind of one hour at altM: linear between the two levels around it, the nearest level outside them.
static bool hourWind(const ModelWind *m, int k, double altM, float *vN, float *vE)
{
    int lo = -1, hi = -1;
    for (int i = 0; i < MODEL_LEVELS; i++) {
        float h = m->h[k][i];
        if (h != h) continue; // NAN: level missing
        if (h <= altM && (lo < 0 || h > m->h[k][lo])) lo = i;
        if (h >= altM && (hi < 0 || h < m->h[k][hi])) hi = i;
    }
    if (lo < 0 && hi < 0) return false;
    if (lo < 0 || hi < 0 || lo == hi) {
        int i = lo < 0 ? hi : lo;
        *vN = m->vN[k][i];
        *vE = m->vE[k][i];
        return true;
    }
    double f = (altM - m->h[k][lo]) / (m->h[k][hi] - m->h[k][lo]);
    *vN = (float)(m->vN[k][lo] + f * (m->vN[k][hi] - m->vN[k][lo]));
    *vE = (float)(m->vE[k][lo] + f * (m->vE[k][hi] - m->vE[k][lo]));
    return true;
}

bool model_wind(const ModelWind *m, uint32_t t, double altM, float *vN, float *vE)
{
    if (!m || !m->ok || m->nHours < 1) return false;
    int k = 0;
    while (k + 1 < m->nHours && m->time[k + 1] <= t) k++;
    if (k + 1 >= m->nHours || t <= m->time[k]) return hourWind(m, k, altM, vN, vE);
    float aN, aE, bN, bE;
    if (!hourWind(m, k, altM, &aN, &aE)) return hourWind(m, k + 1, altM, vN, vE);
    if (!hourWind(m, k + 1, altM, &bN, &bE)) {
        *vN = aN;
        *vE = aE;
        return true;
    }
    float f = (float)(t - m->time[k]) / (float)(m->time[k + 1] - m->time[k]);
    *vN = aN + f * (bN - aN);
    *vE = aE + f * (bE - aE);
    return true;
}

bool model_fill(const ModelWind *m, uint32_t t, WindProfile *out)
{
    pred_reset(out);
    for (int b = 0; b < PRED_BINS; b++)
        if (model_wind(m, t, (b + 0.5) * PRED_BIN_M, &out->vN[b], &out->vE[b])) out->have[b] = true;
    return out->have[0];
}

bool pred_flight(const ModelWind *m, double lat, double lon, double altM, uint32_t t0, float ascent, float burstM,
                 float descentSL, PredFlight *out)
{
    if (!m || !m->ok || ascent < 0.5f || descentSL < 0.5f || burstM <= altM) return false;
    const double DT = 10.0; // s
    double la = lat, lo = lon, h = altM, t = t0;
    bool up = true;
    for (int i = 0; i < 6 * 3600 / (int)DT; i++) {
        float vN, vE;
        if (!model_wind(m, (uint32_t)t, h, &vN, &vE)) return false;
        double dt = DT, dh;
        if (up) {
            dh = ascent * dt;
            if (h + dh >= burstM) dt = (burstM - h) / ascent, dh = burstM - h;
        } else {
            double v = descentSL * sqrt(pred_air_density(0) / pred_air_density(h));
            dh = -v * dt;
            if (h + dh <= altM) dt = (h - altM) / v, dh = altM - h;
        }
        geo_move_m(la, lo, vE * dt, vN * dt, &la, &lo);
        h += dh;
        t += dt;
        if (up && h >= burstM) {
            up = false;
            out->burstLat = la;
            out->burstLon = lo;
            out->burstTime = (uint32_t)t;
        } else if (!up && h <= altM) {
            out->landLat = la;
            out->landLon = lo;
            out->landTime = (uint32_t)t;
            return true;
        }
    }
    return false;
}
