// T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
// Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
// SPDX-License-Identifier: GPL-3.0-or-later
// Made by N1k0droid. Like T-Deck SondeTracker? A star on
// https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

// Reading a map archive (zip) in order, entry by entry, without its central directory: local headers,
// names allowed under /maps, CRC-32, space needed on the SD card.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define ZIP_LOCAL_LEN 30 // fixed part of a local file header
#define ZIP_NAME_MAX 64  // longest entry name accepted

struct ZipEntry {
    uint16_t method;  // 0 stored, 8 deflate
    uint16_t flags;
    uint32_t crc;     // CRC-32 of the uncompressed data
    uint32_t csize;   // compressed size
    uint32_t usize;   // uncompressed size
    uint16_t nameLen; // the name follows the fixed header...
    uint16_t extraLen; // ...then this many extra bytes, then the data
};

// The ZIP_LOCAL_LEN bytes at p: 1 an entry (filled in e), 0 the central directory (no more entries),
// -1 anything else or an entry that cannot be read in order (encrypted, sizes after the data, zip64,
// another method).
int zip_local(const uint8_t *p, ZipEntry *e);

// Entry name (len bytes, not terminated) of a map archive: "maps/center.txt", "maps/ATTRIBUTION.txt" or
// "maps/<z>/<x>/<y>.png" with z up to 17. Nothing else, so no file can land outside /maps.
bool zip_map_name(const char *name, size_t len);

// CRC-32 as in zip and gzip; crc is the value so far (0 to start).
uint32_t zip_crc32(uint32_t crc, const uint8_t *p, size_t n);

// Bytes the extracted files may take on a FAT card: every file fills whole clusters, so at most
// bytes + files * cluster.
uint64_t zip_space_needed(uint32_t files, uint64_t bytes, uint32_t cluster);
