#!/usr/bin/env python3
# T-Deck SondeTracker - radiosonde tracker for the LilyGO T-Deck Plus
# Copyright (C) 2026 N1k0droid (IT9KVB) - https://github.com/N1k0droid
# SPDX-License-Identifier: GPL-3.0-or-later
# Made by N1k0droid. Like T-Deck SondeTracker? A star on
# https://github.com/N1k0droid/t-deck-sonde-tracker and a follow help the project grow.

"""Copies part of a PMTiles v3 vector tile archive (for example the OpenFreeMap planet,
https://openfreemap.org) into a small MBTiles file that TileServer GL can read.

    python tools/mappack/pmtiles_extract.py planet.pmtiles world.mbtiles --maxzoom 9
    python tools/mappack/pmtiles_extract.py planet.pmtiles sicily.mbtiles --minzoom 0 --maxzoom 14 \\
        --bbox 36.5 12.3 38.4 15.7

Only the standard library is used. The archive is read in place (a local or network path),
only the directories and tiles that are needed. Tiles are copied as they are (no recompression).
"""
import argparse
import gzip
import json
import math
import os
import sqlite3
import struct
import sys
import time

HEADER_LEN = 127


def tz_base(z):
    """Tile id of the first tile at zoom z (all tiles of the lower zoom levels come first)."""
    return ((1 << (2 * z)) - 1) // 3


def zxy_to_id(z, x, y):
    """Hilbert curve index, as in the PMTiles v3 specification."""
    n = 1 << z
    d = 0
    s = n >> 1
    while s > 0:
        rx = 1 if x & s else 0
        ry = 1 if y & s else 0
        d += s * s * ((3 * rx) ^ ry)
        if ry == 0:
            if rx == 1:
                x = n - 1 - x
                y = n - 1 - y
            x, y = y, x
        s >>= 1
    return tz_base(z) + d


def id_to_zxy(tile_id):
    z = 0
    while tz_base(z + 1) <= tile_id:
        z += 1
    t = tile_id - tz_base(z)
    n = 1 << z
    x = y = 0
    s = 1
    while s < n:
        rx = 1 & (t >> 1)
        ry = 1 & (t ^ rx)
        if ry == 0:
            if rx == 1:
                x = s - 1 - x
                y = s - 1 - y
            x, y = y, x
        x += s * rx
        y += s * ry
        t >>= 2
        s <<= 1
    return z, x, y


def read_varint(b, pos):
    shift = 0
    val = 0
    while True:
        c = b[pos]
        pos += 1
        val |= (c & 0x7F) << shift
        if not c & 0x80:
            return val, pos
        shift += 7


class PMTiles:
    def __init__(self, path):
        self.f = open(path, "rb")
        h = self.f.read(HEADER_LEN)
        if h[:7] != b"PMTiles" or h[7] != 3:
            sys.exit(f"{path}: not a PMTiles v3 archive")
        (self.root_off, self.root_len, self.meta_off, self.meta_len, self.leaf_off, self.leaf_len,
         self.data_off, self.data_len) = struct.unpack_from("<8Q", h, 8)
        self.internal_comp, self.tile_comp, self.tile_type = h[97], h[98], h[99]
        self.minzoom, self.maxzoom = h[100], h[101]
        self.bounds = [v / 1e7 for v in struct.unpack_from("<4i", h, 102)]  # min lon, min lat, max lon, max lat
        if self.internal_comp not in (1, 2):
            sys.exit("only uncompressed or gzip PMTiles directories are supported")
        if self.tile_type != 1:
            sys.exit("only vector (MVT) tiles are supported")
        self.dirs = {}
        self.root = self._dir(self.root_off, self.root_len)

    def _read(self, off, length):
        self.f.seek(off)
        b = self.f.read(length)
        if len(b) != length:
            raise IOError("short read: the archive is incomplete")
        return b

    def _unpack(self, b):
        return gzip.decompress(b) if self.internal_comp == 2 else b

    def _dir(self, off, length):
        key = (off, length)
        d = self.dirs.get(key)
        if d is not None:
            return d
        b = self._unpack(self._read(off, length))
        n, p = read_varint(b, 0)
        ids, runs, lens, offs = [0] * n, [0] * n, [0] * n, [0] * n
        last = 0
        for i in range(n):
            v, p = read_varint(b, p)
            last += v
            ids[i] = last
        for i in range(n):
            runs[i], p = read_varint(b, p)
        for i in range(n):
            lens[i], p = read_varint(b, p)
        for i in range(n):
            v, p = read_varint(b, p)
            offs[i] = offs[i - 1] + lens[i - 1] if v == 0 and i > 0 else v - 1
        d = (ids, runs, lens, offs)
        if len(self.dirs) > 256:
            self.dirs.clear()
        self.dirs[key] = d
        return d

    def metadata(self):
        if not self.meta_len:
            return {}
        return json.loads(self._unpack(self._read(self.meta_off, self.meta_len)))

    def locate(self, tile_id):
        """(offset, length) of the tile data in the archive, or None if the tile is absent."""
        d = self.root
        for _ in range(4):
            ids, runs, lens, offs = d
            lo, hi = 0, len(ids) - 1
            i = -1
            while lo <= hi:  # last entry with id <= tile_id
                mid = (lo + hi) // 2
                if ids[mid] <= tile_id:
                    i = mid
                    lo = mid + 1
                else:
                    hi = mid - 1
            if i < 0:
                return None
            if runs[i] == 0:  # leaf directory
                d = self._dir(self.leaf_off + offs[i], lens[i])
                continue
            if tile_id - ids[i] < runs[i]:
                return self.data_off + offs[i], lens[i]
            return None
        return None


def tile_range(z, bbox):
    """x and y ranges of the tiles at zoom z covering bbox = (south, west, north, east), or the world."""
    n = 1 << z
    if bbox is None:
        return range(n), range(n)

    def xy(lat, lon):
        lat = max(min(lat, 85.0511), -85.0511)
        x = int((lon + 180) / 360 * n)
        y = int((1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * n)
        return min(max(x, 0), n - 1), min(max(y, 0), n - 1)

    s, w, nn, e = bbox
    x0, y0 = xy(nn, w)
    x1, y1 = xy(s, e)
    return range(x0, x1 + 1), range(y0, y1 + 1)


def extract(src, dst, minzoom, maxzoom, bbox=None, progress_every=20000):
    pm = PMTiles(src)
    maxzoom = min(maxzoom, pm.maxzoom)
    if os.path.exists(dst):
        os.remove(dst)
    db = sqlite3.connect(dst)
    db.executescript(
        "PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF;"
        "CREATE TABLE metadata (name TEXT, value TEXT);"
        "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB);")
    meta = pm.metadata()
    w, s, e, n = pm.bounds
    if bbox:
        s, w, n, e = max(s, bbox[0]), max(w, bbox[1]), min(n, bbox[2]), min(e, bbox[3])
    fmt_meta = {
        # TileServer GL applies its OpenMapTiles styles only when the name says so
        "name": "OpenMapTiles extract of " + meta.get("name", "a PMTiles archive"),
        "format": "pbf",
        "type": "baselayer",
        "minzoom": str(minzoom),
        "maxzoom": str(maxzoom),
        "bounds": f"{w},{s},{e},{n}",
        "center": f"{(w + e) / 2},{(s + n) / 2},{minzoom}",
        "attribution": meta.get("attribution", ""),
        "description": meta.get("description", ""),
        "version": str(meta.get("version", "")),
        "json": json.dumps({k: meta[k] for k in ("vector_layers", "tilestats") if k in meta}),
    }
    db.executemany("INSERT INTO metadata VALUES (?, ?)", fmt_meta.items())

    # Work in tile id order: the archive is clustered that way, so reads go forward through the file.
    wanted = []
    for z in range(minzoom, maxzoom + 1):
        xs, ys = tile_range(z, bbox)
        if bbox is None:
            wanted.append((tz_base(z), tz_base(z + 1)))
        else:
            wanted.append(sorted(zxy_to_id(z, x, y) for x in xs for y in ys))
    t0 = time.time()
    count = size = missing = 0
    cache = {}  # same data offset = same content (sea, empty land): read once
    batch = []

    def ids():
        for item in wanted:
            if isinstance(item, tuple):
                yield from range(*item)
            else:
                yield from item

    for tile_id in ids():
        loc = pm.locate(tile_id)
        if loc is None:
            missing += 1
            continue
        data = cache.get(loc)
        if data is None:
            data = pm._read(*loc)
            if len(cache) > 4096:
                cache.clear()
            cache[loc] = data
        z, x, y = id_to_zxy(tile_id)
        batch.append((z, x, (1 << z) - 1 - y, sqlite3.Binary(data)))  # MBTiles rows count from the south
        count += 1
        size += len(data)
        if len(batch) >= 5000:
            db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)", batch)
            batch.clear()
        if progress_every and count % progress_every == 0:
            print(f"  {count} tiles, {size / 1e6:.0f} MB, z{z}, {time.time() - t0:.0f} s", flush=True)
    if batch:
        db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)", batch)
    db.execute("CREATE UNIQUE INDEX tile_index ON tiles (zoom_level, tile_column, tile_row)")
    db.commit()
    db.close()
    print(f"extracted {count} tiles ({size / 1e6:.0f} MB) z{minzoom}-{maxzoom}, {missing} absent, "
          f"{time.time() - t0:.0f} s -> {dst}")
    return count


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src", help="PMTiles v3 archive (vector tiles)")
    ap.add_argument("dst", help="MBTiles file to write (overwritten)")
    ap.add_argument("--minzoom", type=int, default=0)
    ap.add_argument("--maxzoom", type=int, default=9)
    ap.add_argument("--bbox", type=float, nargs=4, metavar=("SOUTH", "WEST", "NORTH", "EAST"),
                    help="only this area (degrees); default the whole archive")
    ap.add_argument("--info", action="store_true", help="only print the archive header and metadata")
    a = ap.parse_args()
    if a.info:
        pm = PMTiles(a.src)
        print(f"zoom {pm.minzoom}-{pm.maxzoom}, bounds {pm.bounds}, tile compression {pm.tile_comp}, "
              f"directories {pm.internal_comp}")
        m = pm.metadata()
        print(json.dumps({k: v for k, v in m.items() if k not in ("vector_layers", "tilestats")}, indent=1))
        print("vector layers: " + ", ".join(l.get("id", "?") for l in m.get("vector_layers", [])))
        return
    extract(a.src, os.path.abspath(a.dst), a.minzoom, a.maxzoom, a.bbox)


if __name__ == "__main__":
    main()
