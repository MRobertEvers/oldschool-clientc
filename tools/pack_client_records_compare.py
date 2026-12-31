#!/usr/bin/env python3
"""Hold a built client cache to a Jagex cache at the level of decoded records.

    python3 tools/pack_client_records_compare.py <built cache> <jagex cache> \\
        [--rev osrs243] [--cachepack PATH] [--work DIR] [--list N] [--json FILE] \\
        [--assets]

The rule (docs/PACK_REVCONFIG.md, "A labelled revision matches its cache
exactly"): the client half of a pack revconfig named for a Jagex revision is
that revision's cache and nothing else. This tool is the record-level half of
that gate. It ignores what another layer owns -- container compression, the
order a record's opcodes are written in, the sector a group sits at -- and
fails on anything a client would read differently:

  1. Presence, every index: an index, a group or a file (a config record) the
     built cache has and the Jagex cache lacks, and the reverse.
  2. Config records (index 2), every type: each record of the built cache
     decodes equal to the Jagex cache's record of the same id. "Equal" is
     cachepack's canonical text (`cachepack unpack --compare`, which decodes
     both records and writes each through the one emitter, keys in a fixed
     order). A record whose stored bytes are equal is equal without asking.
     A config group cachepack has no decoder for is compared byte for byte
     on the decompressed file, which is the only canonical form it has.
  3. With --assets, every file of every other index compared on its
     decompressed bytes (compression ignored); a sprite (index 8) is compared
     as what the client draws: each frame's offsets, size and RGBA pixels,
     so its encoding (row/column order, palette order, a redundant alpha
     plane) is the sprite codec's gate, not this one. Reported per index; it
     is part of the exit status only with --assets.

Exit 0 when 1 and 2 hold (and 3, with --assets); 1 otherwise; 2 on a usage or
read error.

Standard library only, plus the cachepack binary (built by
`make -C 3rd/rscache/tools`).
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
from pack_cache_compare import Dat2, container_body, reference_table, split  # noqa: E402

CONFIG_INDEX = 2
MASTER = 255


def split_files(data, file_ids):
    """The files of a group's decompressed payload, {file id: bytes}."""
    if len(file_ids) == 1:
        return {file_ids[0]: data}
    n = len(file_ids)
    chunks = data[-1]
    table = len(data) - 1 - chunks * n * 4
    sizes = [[0] * n for _ in range(chunks)]
    at = table
    for c in range(chunks):
        size = 0
        for f in range(n):
            delta = int.from_bytes(data[at:at + 4], "big", signed=True)
            at += 4
            size += delta
            sizes[c][f] = size
    out = {fid: bytearray() for fid in file_ids}
    at = 0
    for c in range(chunks):
        for f in range(n):
            out[file_ids[f]] += data[at:at + sizes[c][f]]
            at += sizes[c][f]
    return {k: bytes(v) for k, v in out.items()}


SPRITE_INDEX = 8


def sprite_frames(data):
    """A sprite group's file decoded to what a client draws: per frame its
    offsets, size and RGBA pixels (RuneLite's SpriteLoader; a palette colour 0
    reads as 1, as the client loads it). The encoding (row or column order,
    palette order, an alpha plane of all 255) does not survive this."""
    n = len(data)
    count = int.from_bytes(data[n - 2:n], "big")
    at = n - 7 - count * 8
    width = int.from_bytes(data[at:at + 2], "big")
    height = int.from_bytes(data[at + 2:at + 4], "big")
    palette_len = data[at + 4] + 1
    at += 5
    cols = []
    for _ in range(4):
        cols.append([int.from_bytes(data[at + 2 * i:at + 2 * i + 2], "big")
                     for i in range(count)])
        at += 2 * count
    ox, oy, ws, hs = cols
    at = n - 7 - count * 8 - (palette_len - 1) * 3
    palette = [0]
    for i in range(1, palette_len):
        c = int.from_bytes(data[at:at + 3], "big")
        palette.append(c if c else 1)
        at += 3
    at = 0
    frames = []
    for f in range(count):
        w, h = ws[f], hs[f]
        dim = w * h
        flags = data[at]
        at += 1
        idx = bytearray(dim)
        if flags & 1:
            for x in range(w):
                for y in range(h):
                    idx[w * y + x] = data[at]
                    at += 1
        else:
            idx[:] = data[at:at + dim]
            at += dim
        if flags & 2:
            alpha = bytearray(dim)
            if flags & 1:
                for x in range(w):
                    for y in range(h):
                        alpha[w * y + x] = data[at]
                        at += 1
            else:
                alpha[:] = data[at:at + dim]
                at += dim
        else:
            alpha = bytes(255 if i else 0 for i in idx)
        pixels = tuple((palette[i] if a else 0, a) for i, a in zip(idx, alpha))
        frames.append((ox[f], oy[f], w, h, pixels))
    return (width, height, frames)


def same_asset(index, a, b):
    """Are two decompressed files the same asset? Bytes, except a sprite is
    compared as decoded pixels (its encoding is the sprite codec's gate)."""
    if a == b:
        return True
    if index == SPRITE_INDEX:
        try:
            return sprite_frames(a) == sprite_frames(b)
        except (IndexError, ValueError):
            return False
    return False


class Cache:
    def __init__(self, path):
        self.path = path
        self.dat = Dat2(path)
        self.tables = {}
        self.entry_cache = {}
        for index in self.dat.indexes():
            if index == MASTER:
                continue
            stored = self.dat.read(MASTER, index)
            if stored is None:
                continue
            container, _ = split(stored)
            self.tables[index] = reference_table(container)[0]

    def stored(self, index, group):
        """The stored bytes of one group, or None (idx entries read once per index)."""
        if index not in self.entry_cache:
            self.entry_cache[index] = self.dat.entries(index)
        entry = self.entry_cache[index].get(group)
        return None if entry is None else self.dat.read(index, group, entry)

    def files(self, index, group):
        """{file id: decompressed bytes} of one group, or None when absent."""
        stored = self.stored(index, group)
        if stored is None:
            return None
        container, _ = split(stored)
        ids = self.tables[index][group][1]
        return split_files(container_body(container), ids)


def presence(built, jagex):
    """Per index: groups and files on one side only."""
    report = {}
    for index in sorted(set(built.tables) | set(jagex.tables)):
        b = built.tables.get(index)
        j = jagex.tables.get(index)
        row = {"extra_index": b is not None and j is None,
               "missing_index": b is None and j is not None,
               "extra_groups": [], "missing_groups": [],
               "extra_files": [], "missing_files": []}
        if b is not None and j is not None:
            row["extra_groups"] = sorted(set(b) - set(j))
            row["missing_groups"] = sorted(set(j) - set(b))
            for g in sorted(set(b) & set(j)):
                bf, jf = set(b[g][1]), set(j[g][1])
                row["extra_files"] += [(g, f) for f in sorted(bf - jf)]
                row["missing_files"] += [(g, f) for f in sorted(jf - bf)]
        report[index] = row
    return report


def config_group_names(work, rev):
    """{group id: type name} from the 2_configs.pack cachepack unpack wrote
    (its names folder is the revision's, pack/<rev>/)."""
    names = {}
    path = os.path.join(work, "pack", rev, "2_configs.pack")
    if os.path.isfile(path):
        for line in open(path, encoding="utf-8", errors="replace"):
            m = re.match(r"\s*(\d+)\s*=\s*([A-Za-z0-9_]+)", line)
            if m:
                names[int(m.group(1))] = m.group(2)
    return names


BLOCK = re.compile(r"^\[([^\]]+)\]\s*$")


def parse_merge(path):
    """[(name, new lines, old lines)] from an all.<type>.merge file."""
    pairs = []
    if not os.path.isfile(path):
        return pairs
    blocks = []
    cur = None
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if line.startswith("// --------"):
            cur = None
            continue
        if line.startswith("//"):
            continue
        m = BLOCK.match(line)
        if m:
            cur = [m.group(1), []]
            blocks.append(cur)
            continue
        if cur is not None and line.strip():
            cur[1].append(line)
    for i in range(0, len(blocks) - 1, 2):
        pairs.append((blocks[i][0], blocks[i][1], blocks[i + 1][1]))
    return pairs


def decoded_changes(cachepack, built_path, jagex_path, rev, work):
    """{type name: [(record name, built lines, jagex lines)]} from cachepack."""
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, "configs"))
    cmd = [cachepack, "unpack", "--cache", built_path, "--rev", rev, "--src", work,
           "--compare", jagex_path]
    run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    if run.returncode != 0:
        sys.stderr.write(run.stdout)
        raise RuntimeError("cachepack unpack failed (%d)" % run.returncode)
    out = {}
    # The comparison is written beside the export, in the dump's folder.
    unpack_dir = os.path.join(work, content_layout.unpack_dir(rev))
    if os.path.isdir(unpack_dir):
        for name in sorted(os.listdir(unpack_dir)):
            if name.startswith("all.") and name.endswith(".merge"):
                out[name[4:-6]] = parse_merge(os.path.join(unpack_dir, name))
    return out


def line_diff(new, old):
    """The keys that differ: `-old` / `+new` lines, order-insensitive."""
    ns, os_ = set(new), set(old)
    return ["-" + l for l in old if l not in ns] + ["+" + l for l in new if l not in os_]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("built")
    ap.add_argument("jagex")
    ap.add_argument("--rev", default="osrs243")
    ap.add_argument("--cachepack", default=os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "3rd", "rscache", "tools", "cachepack", "cachepack"))
    ap.add_argument("--work", help="scratch directory for cachepack (kept)")
    ap.add_argument("--list", type=int, default=5, help="examples per heading")
    ap.add_argument("--json", help="write the whole report here")
    ap.add_argument("--assets", action="store_true",
                    help="also gate every other index on decompressed bytes")
    args = ap.parse_args()

    try:
        built = Cache(args.built)
        jagex = Cache(args.jagex)
    except (IOError, OSError, ValueError) as e:
        print("pack_client_records_compare: %s" % e, file=sys.stderr)
        return 2

    failures = 0
    report = {"presence": {}, "records": {}, "assets": {}}

    # 1. presence
    pres = presence(built, jagex)
    print("presence (groups and files on one side only):")
    for index, row in pres.items():
        n = (len(row["extra_groups"]) + len(row["missing_groups"]) +
             len(row["extra_files"]) + len(row["missing_files"]) +
             int(row["extra_index"]) + int(row["missing_index"]))
        report["presence"][index] = row
        if not n:
            continue
        failures += n
        print("  index %3d: %s%s%d extra group(s), %d missing group(s), "
              "%d extra file(s), %d missing file(s)" % (
                  index, "EXTRA INDEX " if row["extra_index"] else "",
                  "MISSING INDEX " if row["missing_index"] else "",
                  len(row["extra_groups"]), len(row["missing_groups"]),
                  len(row["extra_files"]), len(row["missing_files"])))
        for key in ("extra_groups", "missing_groups", "extra_files", "missing_files"):
            if row[key]:
                print("      %-14s %s%s" % (key, row[key][:args.list],
                                            " ..." if len(row[key]) > args.list else ""))
    if not failures:
        print("  none: every index, group and file is on both sides")

    # 2. config records
    work = args.work or tempfile.mkdtemp(prefix="pack_client_records_")
    try:
        changes = decoded_changes(args.cachepack, args.built, args.jagex, args.rev, work)
        names = config_group_names(work, args.rev)
    except (RuntimeError, OSError) as e:
        print("pack_client_records_compare: %s" % e, file=sys.stderr)
        return 2
    decoded = {t for t in names.values()
               if os.path.isfile(os.path.join(work, content_layout.unpack_dir(args.rev), "all.%s" % t))}

    print("config records (index 2), decoded and compared by id:")
    total_records = 0
    total_diff = 0
    bt, jt = built.tables.get(CONFIG_INDEX, {}), jagex.tables.get(CONFIG_INDEX, {})
    for group in sorted(set(bt) & set(jt)):
        tname = names.get(group, "group_%d" % group)
        bfiles = built.files(CONFIG_INDEX, group)
        jfiles = jagex.files(CONFIG_INDEX, group)
        common = sorted(set(bfiles) & set(jfiles))
        raw_diff = [f for f in common if bfiles[f] != jfiles[f]]
        total_records += len(common)
        if tname in decoded:
            diffs = changes.get(tname, [])
            n = len(diffs)
            how = "decoded"
        else:
            diffs = [("%s %d" % (tname, f), [], []) for f in raw_diff]
            n = len(raw_diff)
            how = "bytes"
        report["records"][tname] = {
            "group": group, "records": len(common), "stored_differ": len(raw_diff),
            "differ": n, "how": how,
            "examples": [{"name": d[0], "diff": line_diff(d[1], d[2])}
                         for d in diffs[:args.list]]}
        total_diff += n
        flag = "  " if not n else "!!"
        print("  %s %-12s %7d records  %6d stored bytes differ  %6d differ (%s)" % (
            flag, tname, len(common), len(raw_diff), n, how))
        for d in diffs[:args.list]:
            delta = line_diff(d[1], d[2])
            print("        [%s] %s%s" % (d[0], "  ".join(delta[:6]),
                                         " ..." if len(delta) > 6 else ""))
    failures += total_diff
    print("  total: %d records on both sides, %d differ" % (total_records, total_diff))

    # 3. assets
    asset_diff = 0
    if args.assets:
        print("other indexes, decompressed bytes of every file on both sides:")
        for index in sorted(set(built.tables) & set(jagex.tables)):
            if index == CONFIG_INDEX:
                continue
            b, j = built.tables[index], jagex.tables[index]
            groups = []
            for g in sorted(set(b) & set(j)):
                if split(built.stored(index, g))[0] == split(jagex.stored(index, g))[0]:
                    continue  # the same container holds the same files
                try:
                    bf, jf = built.files(index, g), jagex.files(index, g)
                except Exception:  # an encrypted group (map locs) does not decompress
                    sb, sj = built.stored(index, g), jagex.stored(index, g)
                    if split(sb)[0] != split(sj)[0]:
                        groups.append(g)
                    continue
                if any(not same_asset(index, bf[f], jf[f]) for f in set(bf) & set(jf)):
                    groups.append(g)
            report["assets"][index] = groups
            if groups:
                asset_diff += len(groups)
                print("  !! index %3d: %d group(s) differ %s%s" % (
                    index, len(groups), groups[:args.list],
                    " ..." if len(groups) > args.list else ""))
        if not asset_diff:
            print("  none")
        failures += asset_diff

    if not args.work:
        shutil.rmtree(work, ignore_errors=True)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1, default=list)
    print("RESULT: %s" % ("PASS" if not failures else "FAIL (%d)" % failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
