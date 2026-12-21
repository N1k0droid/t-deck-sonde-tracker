// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#include "openmeteo.h"
#include "json_lite.h"
#include "strout.h"
#include "timeutil.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// Pressure levels, hPa: dense low down (the descent), sparse high up (launches only).
static const uint16_t LEVELS[MODEL_LEVELS] = {1000, 975, 950, 925, 900, 850, 800, 750, 700, 650, 600, 550, 500,
                                              450,  400, 350, 300, 250, 200, 150, 100, 70,  50,  30,  20,  10};

static void hourText(uint32_t t, char *out, size_t n)
{
    int y, m, d;
    tu_civil_from_days((int32_t)(t / 86400), &y, &m, &d);
    snprintf(out, n, "%04d-%02d-%02dT%02u:00", y, m, d, (unsigned)(t % 86400 / 3600));
}

size_t om_gfs_url(char *out, size_t n, double lat, double lon, uint32_t fromUnix, int hours)
{
    if (hours < 1) hours = 1;
    if (hours > MODEL_HOURS) hours = MODEL_HOURS;
    uint32_t t0 = fromUnix - fromUnix % 3600;
    char a[20], b[20];
    hourText(t0, a, sizeof(a));
    hourText(t0 + (uint32_t)(hours - 1) * 3600, b, sizeof(b));
    StrOut o(out, n);
    o.add(OM_HOST "/v1/gfs?latitude=%.2f&longitude=%.2f&hourly=", lat, lon);
    for (int i = 0; i < MODEL_LEVELS; i++)
        o.add("%swind_speed_%uhPa,wind_direction_%uhPa,geopotential_height_%uhPa", i ? "," : "", LEVELS[i], LEVELS[i],
              LEVELS[i]);
    o.add("&wind_speed_unit=ms&timeformat=unixtime&start_hour=%s&end_hour=%s", a, b);
    return o.full ? 0 : o.k;
}

// Numbers of hourly.<key> into v (NAN for null), at most n.
static int series(JSpan hourly, const char *key, float *v, int n)
{
    JSpan arr, el;
    JIter it;
    if (!json_get(hourly, key, arr) || !json_begin(it, arr)) return 0;
    int k = 0;
    while (k < n && json_next(it, nullptr, el)) v[k++] = (float)json_num(el, NAN);
    return k;
}

bool om_parse_gfs(const char *body, size_t len, double lat, double lon, ModelWind *out)
{
    memset(out, 0, sizeof(*out));
    JSpan root = json_span(body, len), hourly, arr, el;
    JIter it;
    if (!json_get(root, "hourly", hourly) || !json_get(hourly, "time", arr) || !json_begin(it, arr)) return false;
    int nh = 0;
    while (nh < MODEL_HOURS && json_next(it, nullptr, el)) out->time[nh++] = (uint32_t)json_num(el, 0);
    if (!nh) return false;
    bool any = false;
    for (int i = 0; i < MODEL_LEVELS; i++) {
        char key[32];
        float ws[MODEL_HOURS], wd[MODEL_HOURS], gh[MODEL_HOURS];
        snprintf(key, sizeof(key), "wind_speed_%uhPa", LEVELS[i]);
        int a = series(hourly, key, ws, nh);
        snprintf(key, sizeof(key), "wind_direction_%uhPa", LEVELS[i]);
        int b = series(hourly, key, wd, nh);
        snprintf(key, sizeof(key), "geopotential_height_%uhPa", LEVELS[i]);
        int c = series(hourly, key, gh, nh);
        for (int k = 0; k < nh; k++) {
            bool ok = k < a && k < b && k < c && ws[k] == ws[k] && wd[k] == wd[k] && gh[k] == gh[k];
            out->h[k][i] = ok ? gh[k] : NAN;
            if (!ok) continue;
            // wind_direction is where the wind comes from
            double r = wd[k] * 3.14159265358979 / 180.0;
            out->vN[k][i] = (float)(-ws[k] * cos(r));
            out->vE[k][i] = (float)(-ws[k] * sin(r));
            any = true;
        }
    }
    out->nHours = nh;
    out->lat = (float)lat;
    out->lon = (float)lon;
    out->ok = any;
    return any;
}

size_t om_elevation_url(char *out, size_t n, double lat, double lon)
{
    int k = snprintf(out, n, OM_HOST "/v1/elevation?latitude=%.4f&longitude=%.4f", lat, lon);
    return k > 0 && (size_t)k < n ? (size_t)k : 0;
}

bool om_parse_elevation(const char *body, size_t len, float *elevM)
{
    JSpan root = json_span(body, len), arr, el;
    JIter it;
    if (!json_get(root, "elevation", arr) || !json_begin(it, arr) || !json_next(it, nullptr, el)) return false;
    double v = json_num(el, NAN);
    if (v != v || v < -500 || v > 9000) return false;
    *elevM = (float)v;
    return true;
}
