#!/usr/bin/env python3
"""
Write a cache directory's `xteas.json` from an OpenRS2 key export.

    python3 3rd/rscache/tools/xteas_from_openrs2.py cache.osrs1
    python3 3rd/rscache/tools/xteas_from_openrs2.py cache.osrs1 --keys other.json --out x.json

`xtea_config.c` reads a JSON array of {archive, group, name_hash, name,
mapsquare, key[4]} -- the shape OpenRS2 exports -- so the entries themselves
pass through unchanged. What this adds is what OpenRS2's export cannot say:

  * Every entry is checked against the cache it is for. The group a key names
    must exist in table 5, carry the name hash of `l<x>_<z>`, and the mapsquare
    must be `(x << 8) | z`. A key file taken from a different cache build
    renumbers groups silently; this refuses it instead.

  * A loc file OpenRS2 has no key for is written with an all-zero key. Those
    files are stored plain (the launch client decrypts only behind a non-zero
    key, `Js5.getFile`), but the library refuses to load an encrypted-era loc
    file that has *no* entry at all. The zero key is the explicit statement
    "plain", the same thing the server sends for such a square. A keyless loc
    file that is not readable plain is an error, not a zero key.

Only the standard library: the reader below is the minimum of the JS5 store
needed to list table 5 and test that a loc file inflates.
"""

import argparse
import bz2
import json
import os
import struct
import sys
import zlib

SECTOR = 520


class Store:
    def __init__(self, directory):
        self.dir = directory
        with open(os.path.join(directory, "main_file_cache.dat2"), "rb") as f:
            self.dat = f.read()
        self.idx = {}

    def _index(self, table):
        if table not in self.idx:
            with open(os.path.join(self.dir, "main_file_cache.idx%d" % table), "rb") as f:
                self.idx[table] = f.read()
        return self.idx[table]

    def read(self, table, group):
        idx = self._index(table)
        if group * 6 + 6 > len(idx):
            return None
        length = int.from_bytes(idx[group * 6:group * 6 + 3], "big")
        sector = int.from_bytes(idx[group * 6 + 3:group * 6 + 6], "big")
        if length <= 0 or sector <= 0:
            return None
        out = bytearray()
        part = 0
        wide = group > 0xFFFF
        header = 10 if wide else 8
        while len(out) < length:
            off = sector * SECTOR
            if wide:
                hid = struct.unpack(">I", self.dat[off:off + 4])[0]
                hpart = struct.unpack(">H", self.dat[off + 4:off + 6])[0]
                nxt = int.from_bytes(self.dat[off + 6:off + 9], "big")
                htable = self.dat[off + 9]
            else:
                hid, hpart = struct.unpack(">HH", self.dat[off:off + 4])
                nxt = int.from_bytes(self.dat[off + 4:off + 7], "big")
                htable = self.dat[off + 7]
            if hid != group or hpart != part or htable != table:
                raise ValueError("corrupt sector chain: table %d group %d" % (table, group))
            take = min(length - len(out), SECTOR - header)
            out += self.dat[off + header:off + header + take]
            sector = nxt
            part += 1
        return bytes(out)


def xtea_decrypt(data, key):
    key = [k & 0xFFFFFFFF for k in key]
    out = bytearray(data)
    for block in range(len(data) // 8):
        v0, v1 = struct.unpack(">II", data[block * 8:block * 8 + 8])
        delta = 0x9E3779B9
        total = (delta * 32) & 0xFFFFFFFF
        for _ in range(32):
            v1 = (v1 - ((((v0 << 4) & 0xFFFFFFFF ^ (v0 >> 5)) + v0) ^ (total + key[(total >> 11) & 3]))) & 0xFFFFFFFF
            total = (total - delta) & 0xFFFFFFFF
            v0 = (v0 - ((((v1 << 4) & 0xFFFFFFFF ^ (v1 >> 5)) + v1) ^ (total + key[total & 3]))) & 0xFFFFFFFF
        out[block * 8:block * 8 + 8] = struct.pack(">II", v0, v1)
    return bytes(out)


def unpack(container, key=None):
    """Container bytes -> payload. Raises when the bytes do not inflate."""
    compression = container[0]
    clen = struct.unpack(">i", container[1:5])[0]
    if key and any(key):
        container = container[:5] + xtea_decrypt(container[5:], key)
    if compression == 0:
        return container[5:5 + clen]
    ulen = struct.unpack(">i", container[5:9])[0]
    payload = container[9:9 + clen]
    if compression == 1:
        data = bz2.decompress(b"BZh1" + payload)
    elif compression == 2:
        data = zlib.decompress(payload[10:], -15)
    else:
        raise ValueError("compression %d" % compression)
    if len(data) != ulen:
        raise ValueError("length mismatch")
    return data


def group_names(store, table):
    """{name_hash: group} for a table whose reference table carries names."""
    d = unpack(store.read(255, table))
    pos = 0
    proto = d[pos]
    pos += 1
    if proto >= 6:
        pos += 4
    info = d[pos]
    pos += 1

    def count():
        nonlocal pos
        if proto >= 7:
            if d[pos] & 0x80:
                v = struct.unpack(">I", d[pos:pos + 4])[0] & 0x7FFFFFFF
                pos += 4
                return v
        v = struct.unpack(">H", d[pos:pos + 2])[0]
        pos += 2
        return v

    n = count()
    ids = []
    acc = 0
    for _ in range(n):
        acc += count()
        ids.append(acc)
    if not info & 1:
        raise ValueError("table %d carries no names" % table)
    names = {}
    for g in ids:
        names[struct.unpack(">i", d[pos:pos + 4])[0]] = g
        pos += 4
    return names


def name_hash(text):
    h = 0
    for ch in text.lower():
        h = (h * 31 + ord(ch)) & 0xFFFFFFFF
    return h - (1 << 32) if h >= 1 << 31 else h


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cache_dir")
    ap.add_argument("--keys", help="OpenRS2 key export (default <cache_dir>/openrs2_keys.json)")
    ap.add_argument("--out", help="output (default <cache_dir>/xteas.json)")
    args = ap.parse_args()

    keys_path = args.keys or os.path.join(args.cache_dir, "openrs2_keys.json")
    out_path = args.out or os.path.join(args.cache_dir, "xteas.json")

    store = Store(args.cache_dir)
    names = group_names(store, 5)
    with open(keys_path) as f:
        entries = json.load(f)

    by_group = {}
    for e in entries:
        x, z = e["mapsquare"] >> 8, e["mapsquare"] & 0xFF
        want = "l%d_%d" % (x, z)
        if e["archive"] != 5 or e.get("name") not in (None, want):
            sys.exit("key entry %r: not the loc file of square %d,%d" % (e, x, z))
        if names.get(name_hash(want)) != e["group"]:
            sys.exit("key entry %r: group %d is not %s in this cache" % (e, e["group"], want))
        unpack(store.read(5, e["group"]), e["key"])  # raises on a wrong key
        by_group[e["group"]] = e

    zero = 0
    for x in range(256):
        for z in range(256):
            loc = "l%d_%d" % (x, z)
            group = names.get(name_hash(loc))
            if group is None or group in by_group:
                continue
            unpack(store.read(5, group))  # a keyless loc file must be plain
            by_group[group] = {
                "archive": 5,
                "group": group,
                "name_hash": name_hash(loc),
                "name": loc,
                "mapsquare": (x << 8) | z,
                "key": [0, 0, 0, 0],
            }
            zero += 1

    out = [by_group[g] for g in sorted(by_group)]
    with open(out_path, "w") as f:
        json.dump(out, f, indent=2)
        f.write("\n")
    print("%s: %d keys (%d from %s, %d plain squares as zero keys)"
          % (out_path, len(out), len(out) - zero, os.path.basename(keys_path), zero))


if __name__ == "__main__":
    main()
