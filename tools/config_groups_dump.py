#!/usr/bin/env python3
"""Print the raw config groups (cache index 2) as readable text.

cachepack decodes a config group only when it has a codec for it. Every other
group is carried raw in configs/<rev>/ as `<name>.bin` (the cache's own
container, untouched) plus `<name>.memberpack` (its file ids, from the reference
table), where <name> is the group's name in pack/<rev>/2_configs.pack:
`config_<id>` until someone identifies it. This tool unpacks those and says what
each one is, decoding the records the way the client does where it reads them.

15, 47, 54 and 72 now have cachepack codecs (cachepack/config/cp_late.c), so
in osrs243 they are text, `all.ambientsound`, `all.varclan`,
`all.varclansetting` and `all.worldentity`, and this tool skips them there. Its
decoders for them stay, for a tree still carrying them raw and as a second
reading of the same bytes.

What the groups are (rev-239 deob: src_osrs239_rl1_12_33/deob, unless noted):

  15  ambient sound  The id AMBIENTSOUND_START (server prot 145) carries:
                     client.java's handler loads it with Statics.method4309
                     (group 15) into class410 and hands it to the ambient player
                     class471. Names: gamevals group 19 (same 1..26 ids).
                     rscache decodes it already: dat2_config_soundscape.
  47  varclan        VarType (class517 -> class505, "VarType.decode"); its store
                     class519 is created by VARCLAN_ENABLE (prot 88) and written
                     by VARCLAN (prot 11).
  54  varclansetting The other VarType group, built beside 47 at boot
                     (Statics: `new class579(..., 54, ...)`); the 239 client
                     loads it but nothing reads a value out of it.
  72  worldentity    class387, which implements RuneLite's WorldEntityConfig
                     (sailing boats). rscache decodes it already: src/world/wev.h.
  37, 73             Not read by the client: no literal read of either group in
                     the 239 or the 242 deob. 73 is five ~337-byte records of
                     opcodes and floats, present since 239 next to 72; 37 is
                     seven records, two of them a lone flag (opcode 2).
  2 7 18 20 22 24..31 70 71
                     STUBS. Every record is a single 0x00 (no fields). These are
                     server-side types Jagex keeps out of the client cache; only
                     their ids survive. OSRS rev 1 (configs/osrs1) already had
                     2 7 15 18 20..25 as stubs. Nothing in the client says
                     which type each one is.

Usage:
  python3 tools/config_groups_dump.py                 # every raw group, osrs243
  python3 tools/config_groups_dump.py 37 73           # just these
  python3 tools/config_groups_dump.py --configs OSRS-Content/osrs-content/configs/osrs1
"""

import argparse
import bz2
import gzip
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_CONFIGS = os.path.join(ROOT, "OSRS-Content", "osrs-content", "configs", "osrs243")
DEFAULT_GAMEVALS = os.path.join(ROOT, "OSRS-Content", "osrs-content", "gamevals", "osrs243")


def group_names(configs_dir):
    """id -> name from pack/<rev>/2_configs.pack, beside configs/<rev>/."""
    rev = os.path.basename(os.path.normpath(configs_dir))
    content = os.path.dirname(os.path.dirname(os.path.normpath(configs_dir)))
    path = os.path.join(content, "pack", rev, "2_configs.pack")
    names = {}
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            m = re.match(r"\s*(\d+)\s*=\s*([^\s/]+)", line)
            if m:
                names[int(m.group(1))] = m.group(2)
    return names

KIND = {
    15: "ambient sound",
    47: "varclan",
    54: "varclansetting",
    72: "worldentity",
    37: "unknown (not read by the client)",
    73: "unknown (not read by the client; float-heavy)",
}


# --------------------------------------------------------------------------
# Container and group unpacking
# --------------------------------------------------------------------------

def unpack_container(raw):
    """A js5 container: u8 compression, u32 length, [u32 uncompressed], data."""
    kind = raw[0]
    length = struct.unpack(">I", raw[1:5])[0]
    if kind == 0:
        return raw[5:5 + length]
    size = struct.unpack(">I", raw[5:9])[0]
    body = raw[9:9 + length]
    if kind == 1:
        out = bz2.decompress(b"BZh1" + body)
    elif kind == 2:
        out = gzip.decompress(body)
    else:
        raise ValueError("unknown container compression %d" % kind)
    if len(out) != size:
        raise ValueError("container says %d bytes, got %d" % (size, len(out)))
    return out


def member_ids(stem):
    path = stem + ".memberpack"
    if not os.path.exists(path):
        return [0]
    ids = []
    for line in open(path, encoding="utf-8"):
        m = re.match(r"\s*(\d+)\s*=", line)
        if m:
            ids.append(int(m.group(1)))
    return ids


def split_group(data, ids):
    """A multi-file group: the files' bytes in chunks, then per chunk a delta-coded
    size for every file, then a u8 chunk count."""
    if len(ids) == 1:
        return {ids[0]: data}
    chunks = data[-1]
    table = len(data) - 1 - chunks * len(ids) * 4
    sizes = []
    for _ in range(chunks):
        running = 0
        row = []
        for _ in ids:
            running += struct.unpack(">i", data[table:table + 4])[0]
            table += 4
            row.append(running)
        sizes.append(row)
    files = {i: bytearray() for i in ids}
    offset = 0
    for row in sizes:
        for file_id, size in zip(ids, row):
            files[file_id] += data[offset:offset + size]
            offset += size
    return {i: bytes(b) for i, b in files.items()}


def load_group(directory, stem_name):
    stem = os.path.join(directory, stem_name)
    with open(stem + ".bin", "rb") as f:
        return split_group(unpack_container(f.read()), member_ids(stem))


# --------------------------------------------------------------------------
# Buffer (class617 in the deob)
# --------------------------------------------------------------------------

class Buf:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def g1(self):
        v = self.data[self.pos]
        self.pos += 1
        return v

    def g2(self):
        v = (self.data[self.pos] << 8) | self.data[self.pos + 1]
        self.pos += 2
        return v

    def g2s(self):
        v = self.g2()
        return v - 65536 if v > 32767 else v

    def g4(self):
        v = struct.unpack(">I", self.data[self.pos:self.pos + 4])[0]
        self.pos += 4
        return v

    def bigsmart_null(self):
        """method13234: g2 (32767 = -1) or, high bit set, g4 & 0x7fffffff."""
        if self.data[self.pos] < 128:
            v = self.g2()
            return -1 if v == 32767 else v
        return self.g4() & 0x7FFFFFFF

    def gjstr(self):
        end = self.data.index(0, self.pos)
        s = self.data[self.pos:end].decode("cp1252")
        self.pos = end + 1
        return s

    def left(self):
        return len(self.data) - self.pos


# --------------------------------------------------------------------------
# Decoders
# --------------------------------------------------------------------------

def decode_ambient_sound(b):
    """class410. Times on the wire are client cycles; the client multiplies by 20
    as it reads, so they are printed in ms."""
    out = []
    while True:
        op = b.g1()
        if op == 0:
            return out
        if op == 1:
            n = b.g1()
            out.append("loops = %s" % ", ".join(str(b.g2()) for _ in range(n)))
        elif op == 2:
            lo, hi = b.g2() * 20, b.g2() * 20
            n = b.g1()
            ids = [b.g2() for _ in range(n)]
            # The client keeps at most 8 sets and drops a set of more than 48 ids.
            note = "" if n <= 48 else "  (dropped by the client: over 48 ids)"
            out.append("random = every %d..%d ms, one of [%s]%s"
                       % (lo, hi, ", ".join(map(str, ids)), note))
        elif op == 3:
            out.append("fade_in = curve %d over %d ms" % (b.g1(), b.g2() * 20))
        elif op == 4:
            out.append("fade_out = curve %d over %d ms" % (b.g1(), b.g2() * 20))
        else:
            raise ValueError("ambient sound: unknown opcode %d" % op)


def decode_vartype(b):
    """class517.method11416 (VarType). The encoding keys are class512:
    op 1 -> the value's ScriptVarType id, op 2 -> a g1 read and dropped,
    op 10 -> a string read and dropped, op 3 -> refused by the client."""
    out = []
    while True:
        op = b.g1()
        if op == 0:
            return out
        if op == 1:
            out.append("type = %d" % b.g1())
        elif op == 2:
            out.append("key2 = %d" % b.g1())
        elif op == 10:
            out.append("name = %s" % b.gjstr())
        else:
            raise ValueError("VarType: unknown encoding key %d" % op)


WORLDENTITY_FLAGS = (1, 3, 10, 11, 13, 21, 22)  # read and ignored by class387


def decode_worldentity(b):
    """class387 (WorldEntityConfig); field names follow src/world/wev.h."""
    out = []
    while True:
        op = b.g1()
        if op == 0:
            return out
        if op in WORLDENTITY_FLAGS:
            out.append("op%d (no payload, ignored by the client)" % op)
        elif op == 2:
            out.append("plane = %d" % b.g1())
        elif op == 4:
            out.append("pivot_x = %d" % b.g2s())
        elif op == 5:
            out.append("pivot_z = %d" % b.g2s())
        elif op == 6:
            out.append("bounds_off_x = %d" % b.g2s())
        elif op == 7:
            out.append("bounds_off_z = %d" % b.g2s())
        elif op == 8:
            out.append("bounds_w = %d" % b.g2())
        elif op == 9:
            out.append("bounds_h = %d" % b.g2())
        elif op == 12:
            out.append("name = %s" % b.gjstr())
        elif op == 14:
            out.append("flag14")
        elif 15 <= op <= 19:
            s = b.gjstr()
            out.append("op%d = %s%s" % (op - 14, s, "  (hidden)" if s.lower() == "hidden" else ""))
        elif op == 20:
            out.append("category = %d" % b.g2())
        elif op == 23:
            out.append("click_mode = %d" % b.g1())
        elif op == 24:
            out.append("op24 = %d" % b.g1())
        elif op == 25:
            out.append("anim = %d" % b.g2())
        elif op == 26:
            out.append("minimap_sprite = %d" % b.bigsmart_null())
        elif op == 27:
            out.append("flat_hsl = %d" % b.g2())
        else:
            raise ValueError("worldentity: unknown opcode %d" % op)


DECODERS = {
    15: decode_ambient_sound,
    47: decode_vartype,
    54: decode_vartype,
    72: decode_worldentity,
}


# --------------------------------------------------------------------------
# Output
# --------------------------------------------------------------------------

def gameval_names(gamevals_dir, group):
    """Names from a gamevals group whose records are bare strings, or {}."""
    stem = os.path.join(gamevals_dir, "gameval_%d" % group)
    if not os.path.exists(stem + ".bin"):
        return {}
    try:
        files = load_group(gamevals_dir, "gameval_%d" % group)
    except (OSError, ValueError):
        return {}
    return {i: v.decode("cp1252", "replace") for i, v in files.items() if v and b"\x00" not in v}


def id_ranges(ids):
    ids = sorted(ids)
    runs = []
    start = prev = ids[0]
    for i in ids[1:]:
        if i != prev + 1:
            runs.append((start, prev))
            start = i
        prev = i
    runs.append((start, prev))
    return ", ".join("%d" % a if a == b else "%d..%d" % (a, b) for a, b in runs)


def hexdump(data):
    return " ".join("%02x" % c for c in data)


def dump_group(directory, gamevals_dir, group, name):
    files = load_group(directory, name)
    ids = sorted(files)
    empty = [i for i in ids if files[i] == b"\x00"]
    kind = KIND.get(group)
    if len(empty) == len(ids):
        # An older cache can stub a group a later one fills (15 in OSRS rev 1).
        kind = "stub (server-side type, records stripped)" + \
            ("" if kind is None else "; in later caches: " + kind)
    print("== group %d (%s): %s -- %d records, ids %s"
          % (group, name, kind or "unknown", len(ids), id_ranges(ids)))
    if len(empty) == len(ids):
        print("   every record is empty (a lone 0x00 terminator)")
        return

    names = gameval_names(gamevals_dir, 19) if group == 15 else {}
    decode = DECODERS.get(group)
    for i in ids:
        data = files[i]
        label = "[%d]%s" % (i, " " + names[i] if i in names else "")
        if data == b"\x00":
            print("   %s (empty)" % label)
            continue
        if decode is None:
            print("   %s %d bytes: %s" % (label, len(data), hexdump(data)))
            continue
        b = Buf(data)
        try:
            lines = decode(b)
        except (ValueError, IndexError) as e:
            print("   %s DECODE FAILED at byte %d: %s  (%s)" % (label, b.pos, e, hexdump(data)))
            continue
        tail = "" if b.left() == 0 else "  (%d trailing bytes)" % b.left()
        print("   %s%s" % (label, tail))
        for line in lines:
            print("      " + line)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("groups", nargs="*", type=int, help="group ids (default: every config_<id>.bin)")
    ap.add_argument("--configs", default=DEFAULT_CONFIGS, help="configs/<rev> directory")
    ap.add_argument("--gamevals", default=DEFAULT_GAMEVALS, help="gamevals/<rev> directory (names)")
    args = ap.parse_args()

    names = group_names(args.configs)
    for f in os.listdir(args.configs):  # a raw group the pack file does not list
        m = re.match(r"config_(\d+)\.bin$", f)
        if m:
            names.setdefault(int(m.group(1)), "config_" + m.group(1))
    raw = {g: n for g, n in names.items()
           if os.path.exists(os.path.join(args.configs, n + ".bin"))}
    groups = args.groups or sorted(raw)
    for g in groups:
        if g not in raw:
            print("group %d: no raw group in %s (typed, or absent)" % (g, args.configs))
            continue
        dump_group(args.configs, args.gamevals, g, raw[g])
    return 0


if __name__ == "__main__":
    sys.exit(main())
