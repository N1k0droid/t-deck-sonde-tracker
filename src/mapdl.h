// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

// The basic world map (zoom 0-6) downloaded from the project's Maps release and unpacked into /maps.
// The download runs in its own task (TLS); everything on the SD card runs from the main loop, in small steps
// (display, radio and SD card share the SPI bus).
#pragma once
#include <Arduino.h>

#define MAPS_WORLD_URL "https://github.com/N1k0droid/t-deck-sonde-tracker/releases/download/maps-2026-12/maps-world-z6.zip"
#define MAPS_WORLD_BYTES 8457896u  // the zip
#define MAPS_WORLD_FILES 5463u     // files in it
#define MAPS_WORLD_UNZIPPED 8250689u

enum { MAPDL_IDLE, MAPDL_CLEAN, MAPDL_WIFI, MAPDL_GET, MAPDL_UNZIP, MAPDL_STOP };

struct MapDlInfo {
    uint8_t state;
    uint32_t got, total;       // bytes downloaded
    uint32_t files, filesTotal; // files unpacked
    uint32_t elapsedS;
    bool stopping;             // cancelled: removing what was written
};

// Before asking: nullptr when the download can start, otherwise why not (a short message for the user).
const char *mapdl_check(bool sdOk, bool haveWifi);
// After the user's Yes. The caller then lets the Wi-Fi task keep the Wi-Fi on (mapdl_busy()).
void mapdl_start(const char *userAgent);
// The user stopped it: what was written is removed, then mapdl_step() ends with -1.
void mapdl_cancel();
bool mapdl_busy();
// From the main loop only. 1: map installed in /maps, -1: ended without it (mapdl_error()), 0: running.
int mapdl_step();
const char *mapdl_error();
void mapdl_info(MapDlInfo *i);
const char *mapdl_state_name(uint8_t state);
