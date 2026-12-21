// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stddef.h>
#include <stdint.h>
#include "predict.h"

// Open-Meteo (weather data by Open-Meteo.com, CC BY 4.0): GFS winds on pressure levels up to 10 hPa (about 31 km)
// and the terrain elevation. Read only, free for non-commercial use. Portable, tested on host.

#define OM_HOST "https://api.open-meteo.com"

// URL of the GFS winds at a point, 'hours' hours (1..MODEL_HOURS) from the hour that contains fromUnix.
size_t om_gfs_url(char *out, size_t n, double lat, double lon, uint32_t fromUnix, int hours);
bool om_parse_gfs(const char *body, size_t len, double lat, double lon, ModelWind *out);
size_t om_elevation_url(char *out, size_t n, double lat, double lon);
// Elevation above sea level, m.
bool om_parse_elevation(const char *body, size_t len, float *elevM);
