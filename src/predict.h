// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stdint.h>

// Landing prediction from the wind profile measured by the sonde itself, with the weather model's winds where
// they are not measured. Portable, tested on host.

#define PRED_BIN_M 250
#define PRED_BINS 160 // up to 40 km

struct WindProfile {
    float vN[PRED_BINS];
    float vE[PRED_BINS];
    bool have[PRED_BINS];
};

struct Prediction {
    bool ok;
    double lat, lon;
    float timeS;       // time to ground
    float driftM;      // horizontal distance still to travel
    int coveragePct;   // share of the remaining descent covered by measured wind
    bool model;        // the weather model's winds were used below the sonde
};

// Winds of a weather model (Open-Meteo GFS) at one point: pressure levels, a few hours.
#define MODEL_LEVELS 26
#define MODEL_HOURS 6
struct ModelWind {
    bool ok;
    float lat, lon;
    int nHours;
    uint32_t time[MODEL_HOURS];                     // Unix UTC, rising
    float h[MODEL_HOURS][MODEL_LEVELS];             // geopotential height, m; NAN where missing
    float vN[MODEL_HOURS][MODEL_LEVELS], vE[MODEL_HOURS][MODEL_LEVELS]; // velocity the wind moves with, m/s
};
// Wind at time t and altitude, interpolated in height and time (clamped at the ends). False without data.
bool model_wind(const ModelWind *m, uint32_t t, double altM, float *vN, float *vE);
// Every bin of out filled with the model's wind at its centre, at time t. False without data.
bool model_fill(const ModelWind *m, uint32_t t, WindProfile *out);

void pred_reset(WindProfile *w);
// Horizontal velocity of the sonde = wind at that altitude. dirDeg is the direction of travel.
void pred_add(WindProfile *w, double altM, float vH, float dirDeg);
// ISA air density, kg/m3.
double pred_air_density(double altM);
// descentRate: positive m/s, measured now at altM. Under a parachute it scales with 1/sqrt(density).
// curVN/curVE: current horizontal velocity, used where no wind was measured.
// Own prediction or SondeHub's? Own when the measured wind covers at least half of the descent left, or below
// 2500 m above the ground: higher up, with the low winds unknown (ascent not heard), SondeHub's was far better
// (21/11/2026: 6.4 km against 1.3 km off at 6.3 km), lower down the own one won and is fresher.
#define PRED_OWN_COVERAGE_PCT 50
#define PRED_OWN_BELOW_M 2500.0
bool pred_prefer_own(int coveragePct, double heightAboveGroundM);

// model (may be null): the weather model's winds in bins (model_fill). With it, every bin below the sonde's one
// takes the model's wind, measured or not: the winds measured in the ascent, hours before and tens of km away,
// were further off than the model (20/12/2026, 13 flights: 0.63 km against 0.34 km median error).
Prediction pred_landing(const WindProfile *w, double lat, double lon, double altM, float descentRate, float curVN,
                        float curVE, double groundAltM, const WindProfile *model = nullptr);

// Whole flight of a launch with the model's winds: constant ascent to the burst, then a descent whose sea-level
// rate scales with 1/sqrt(density) (as Tawhiri's descent_rate). False without model winds.
struct PredFlight {
    double burstLat, burstLon, landLat, landLon;
    uint32_t burstTime, landTime;
};
bool pred_flight(const ModelWind *m, double lat, double lon, double altM, uint32_t t0, float ascent, float burstM,
                 float descentSL, PredFlight *out);
