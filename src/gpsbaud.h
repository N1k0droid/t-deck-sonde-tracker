// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stddef.h>
#include <stdint.h>

// Onboard GPS of the T-Deck Plus: u-blox M10 (factory 38400 baud) or Quectel L76K (CASIC, factory 9600).
// Another firmware may leave it at another speed: the speed is searched, the model identified, the
// factory speed set for this session only (never saved). Portable, tested on the PC.

enum GpsModel : uint8_t { GPS_MODEL_UNKNOWN, GPS_MODEL_UBLOX, GPS_MODEL_L76K };

#define GPS_BAUD_N 7
extern const uint32_t GPS_BAUDS[GPS_BAUD_N];
uint32_t gps_factory_baud(GpsModel m); // 0 when unknown
const char *gps_model_name(GpsModel m);

// u-blox (UBX). Lengths are the whole message.
#define UBX_MON_VER_POLL_LEN 8
#define UBX_VALGET_BAUD_LEN 16
#define UBX_VALSET_UART_LEN 25
#define UBX_CFG_FACTORY_LEN 20
#define UBX_KEY_UART1_BAUD 0x40520001u
#define UBX_KEY_UART1_NMEA_OUT 0x10740002u
size_t ubx_mon_ver_poll(uint8_t *out);
size_t ubx_valget_baud(uint8_t *out, uint8_t layer);        // layer 0 RAM, 1 BBR, 2 Flash
size_t ubx_valset_uart_ram(uint8_t *out, uint32_t baud);    // speed and NMEA output on, RAM layer only
size_t ubx_cfg_factory(uint8_t *out);                       // CFG-CFG: clear saved config, reload defaults
// CFG-VALGET answer: true when it carries the UART1 speed (layer and value out).
bool ubx_valget_baud_parse(const uint8_t *frame, size_t len, uint8_t *layer, uint32_t *baud);

// Quectel L76K: NMEA commands ($PCAS..) and CASIC binary frames (0xBA 0xCE).
size_t nmea_cmd(char *out, size_t n, const char *body); // "$body*CS\r\n"
#define CASIC_POLL_LEN 10
size_t casic_poll(uint8_t *out, uint8_t cls, uint8_t id);
// CFG-PRT answer (class 0x06 id 0x00): speed of UART0, the NMEA port.
bool casic_prt_baud(const uint8_t *frame, size_t len, uint32_t *baud);

class CasicReader {
public:
    bool feed(uint8_t c); // true when a frame with a valid checksum ends here
    const uint8_t *frame() const { return buf; }
    size_t len() const { return flen; }
    uint8_t cls() const { return buf[4]; }
    uint8_t id() const { return buf[5]; }

private:
    uint8_t buf[80];
    size_t n = 0, need = 0, flen = 0;
};

// Search over the speeds: each is tried for GPS_DWELL_MS; once heard, the speed is kept until the GPS is
// silent for GPS_LOST_MS.
#define GPS_DWELL_MS 1500
#define GPS_LOST_MS 3000
class GpsBaudSearch {
public:
    void begin(uint32_t first, uint32_t now); // first: speed tried first (the last one found)
    uint32_t baud() const { return list[idx]; }
    bool found() const { return isFound; }
    uint16_t rounds() const { return nRounds; } // full rounds without hearing anything
    bool heard(uint32_t now);                   // a valid sentence or frame: true when newly found
    bool tick(uint32_t now);                    // true when the speed changed
    void use(uint32_t baud, uint32_t now);      // the GPS was switched to this speed by us

private:
    uint32_t list[GPS_BAUD_N + 1];
    int n = 0, idx = 0;
    bool isFound = false;
    uint32_t heardMs = 0, switchMs = 0;
    uint16_t nRounds = 0;
};
