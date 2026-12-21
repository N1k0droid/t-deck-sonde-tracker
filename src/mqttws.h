// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

#pragma once
#include <stddef.h>
#include <stdint.h>

// MQTT 3.1.1 over a websocket (RFC 6455, client side), only what SondeHub's live feed needs
// (wss://ws-reader.v2.sondehub.org/, subprotocol "mqtt", no login, QoS 0). Bytes in, bytes out: the TLS
// connection is the caller's. Portable, tested on the PC.

// HTTP upgrade request. key: 16 random bytes (sent in base64). Returns its length, 0 when out is too small.
size_t ws_handshake(char *out, size_t n, const char *host, const char *path, const uint8_t key[16]);
// End of the answer's headers ("\r\n\r\n"): bytes up to it, 0 while incomplete.
size_t ws_headers_end(const uint8_t *d, size_t len);
// The answer accepts the upgrade: status 101 and the "mqtt" subprotocol.
bool ws_upgrade_ok(const char *headers, size_t len);
// One client frame (binary, or pong when pong is true), masked with mask. Returns its length, 0 when too small.
size_t ws_frame(uint8_t *out, size_t n, const uint8_t *payload, size_t plen, const uint8_t mask[4], bool pong = false);

// MQTT packets (not yet framed). Each returns its length, 0 when out is too small.
size_t mqtt_connect(uint8_t *out, size_t n, const char *clientId, uint16_t keepaliveS);
size_t mqtt_subscribe(uint8_t *out, size_t n, uint16_t packetId, const char *topic);
size_t mqtt_unsubscribe(uint8_t *out, size_t n, uint16_t packetId, const char *topic);
size_t mqtt_pingreq(uint8_t *out, size_t n);
size_t mqtt_disconnect(uint8_t *out, size_t n);

enum { MQTT_CONNACK = 2, MQTT_PUBLISH = 3, MQTT_SUBACK = 9, MQTT_UNSUBACK = 11, MQTT_PINGRESP = 13 };

struct MqttPacket {
    uint8_t type;        // high nibble of the first byte (MQTT_*)
    uint8_t flags;       // low nibble
    const uint8_t *body; // after the fixed header; valid until the next mqws_feed / mqws_next
    size_t len;
};

// Incoming side: websocket frames from the server (never masked), possibly split in several TCP reads or
// fragmented; their payloads are one MQTT byte stream. Both buffers are the caller's (PSRAM).
struct MqttWs {
    uint8_t *in;         // raw bytes not yet taken out of a frame
    size_t inCap, inLen;
    uint8_t *mq;         // MQTT stream
    size_t mqCap, mqLen, mqUsed;
    bool error;          // protocol error or a frame or packet larger than the buffers: reconnect
    bool closed;         // the server sent a close frame
    bool pingPending;    // the server sent a ping: answer with a pong carrying pingData
    uint8_t pingData[125];
    size_t pingLen;
};

void mqws_init(MqttWs *w, uint8_t *in, size_t inCap, uint8_t *mq, size_t mqCap);
// Bytes read from the connection. False when w->error is set.
bool mqws_feed(MqttWs *w, const uint8_t *d, size_t n);
// Next complete MQTT packet, false when none (yet).
bool mqws_next(MqttWs *w, MqttPacket *p);
// PUBLISH: topic (not terminated) and payload.
bool mqtt_publish_parse(const MqttPacket &p, const char **topic, size_t *topicLen, const uint8_t **payload,
                        size_t *payloadLen);
