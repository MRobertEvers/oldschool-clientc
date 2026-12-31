#!/usr/bin/env python3
"""Compare two dat2 caches at three levels of identity.

    python3 tools/pack_cache_compare.py <cache A> <cache B> [--json FILE] [--list N]

  1. The master index: every index's reference-table container (255/i) byte
     for byte, and the 255/255 the two caches would serve (each entry's CRC-32
     over the 255/i container and the table's version), with its CRC.
  2. Every group: the container bytes of every group either cache holds, and
     the version trailer after it, separately.
  3. The files: main_file_cache.dat2 and every main_file_cache.idx*, byte for
     byte.

A cache written group by group in a different order holds the same containers
at different sectors, so level 3 can differ while 1 and 2 hold; the report
says which idx files differ only by sector placement (same group sizes, same
container bytes) and which differ in what they hold.

Exit status: 0 when levels 1 and 2 hold, 1 when either does not, 2 on a usage
or read error. Level 3 is reported, never fatal.

Reads only the two cache directories; standard library only.
"""

import argparse
import hashlib
import json
import os
import struct
import sys
import zlib

SECTOR = 520
REFERENCE_INDEX = 255


class Dat2:
    def __init__(self, path):
        self.path = path
        dat = os.path.join(path, "main_file_cache.dat2")
        if not os.path.isfile(dat):
            raise IOError("%s: no main_file_cache.dat2" % path)
        with open(dat, "rb") as f:
            self.dat = f.read()
        self.idx = {}
        for name in os.listdir(path):
            if not name.startswith("main_file_cache.idx"):
                continue
            tail = name[len("main_file_cache.idx"):]
            if not tail.isdigit():
                continue
            with open(os.path.join(path, name), "rb") as f:
                self.idx[int(tail)] = f.read()

    def indexes(self):
        return sorted(self.idx)

    def entries(self, index):
        """{group id: (size, first sector)} for every non-empty idx entry."""
        raw = self.idx.get(index, b"")
        out = {}
        for group in range(len(raw) // 6):
            e = raw[group * 6:group * 6 + 6]
            size = (e[0] << 16) | (e[1] << 8) | e[2]
            sector = (e[3] << 16) | (e[4] << 8) | e[5]
            if size > 0 and sector > 0:
                out[group] = (size, sector)
        return out

    def read(self, index, group, entry=None):
        """The stored bytes of one group (container plus any trailer)."""
        if entry is None:
            entry = self.entries(index).get(group)
            if entry is None:
                return None
        size, sector = entry
        extended = group > 0xFFFF
        header = 10 if extended else 8
        chunk_size = SECTOR - header
        out = bytearray()
        chunk = 0
        while len(out) < size:
            if sector <= 0 or (sector + 1) * SECTOR > len(self.dat) + SECTOR:
                raise IOError("%s: index %d group %d: sector %d out of range"
                              % (self.path, index, group, sector))
            base = sector * SECTOR
            head = self.dat[base:base + header]
            if extended:
                g, c, nxt, ix = struct.unpack(">IH3sB", head)
            else:
                g, c, nxt, ix = struct.unpack(">HH3sB", head)
            nxt = int.from_bytes(nxt, "big")
            if g != group or c != chunk or ix != index:
                raise IOError("%s: index %d group %d: sector %d belongs to %d/%d chunk %d"
                              % (self.path, index, group, sector, ix, g, c))
            take = min(chunk_size, size - len(out))
            out += self.dat[base + header:base + header + take]
            sector = nxt
            chunk += 1
        return bytes(out)


def container_length(stored):
    """The container's own length inside the stored bytes (trailer excluded)."""
    if len(stored) < 5:
        return len(stored)
    compression = stored[0]
    length = struct.unpack(">I", stored[1:5])[0]
    total = 5 + length + (4 if compression != 0 else 0)
    return min(total, len(stored))


def split(stored):
    n = container_length(stored)
    return stored[:n], stored[n:]


def container_body(container):
    """The decompressed payload of an unencrypted container."""
    compression = container[0]
    length = struct.unpack(">I", container[1:5])[0]
    if compression == 0:
        return container[5:5 + length]
    data = container[9:9 + length]
    if compression == 1:
        import bz2
        return bz2.decompress(b"BZh1" + data)
    return zlib.decompress(data, 16 + zlib.MAX_WBITS)


def reference_table(container):
    """{group id: (version, [child ids])} and (protocol, version, flags)."""
    body = container_body(container)
    at = 0

    def u8():
        nonlocal at
        at += 1
        return body[at - 1]

    def u32():
        nonlocal at
        at += 4
        return struct.unpack(">I", body[at - 4:at])[0]

    protocol = u8()
    version = u32() if protocol >= 6 else 0
    flags = u8()

    def count():
        nonlocal at
        if protocol < 7:
            at += 2
            return struct.unpack(">H", body[at - 2:at])[0]
        if body[at] < 128:
            at += 2
            return struct.unpack(">H", body[at - 2:at])[0]
        at += 4
        return struct.unpack(">I", body[at - 4:at])[0] & 0x7FFFFFFF

    n = count()
    ids = []
    prev = 0
    for _ in range(n):
        prev += count()
        ids.append(prev)
    if flags & 1:
        at += 4 * n
    at += 4 * n  # crcs
    if flags & 8:
        at += 4 * n
    if flags & 2:
        at += 64 * n
    if flags & 4:
        at += 8 * n
    versions = [u32() for _ in range(n)]
    counts = [count() for _ in range(n)]
    out = {}
    for i, g in enumerate(ids):
        children = []
        prev = 0
        for _ in range(counts[i]):
            prev += count()
            children.append(prev)
        out[g] = (versions[i], children)
    return out, (protocol, version, flags)


def reference_version(container):
    """The decoded version of a reference table, or 0 (protocol 5 has none)."""
    compression = container[0]
    length = struct.unpack(">I", container[1:5])[0]
    if compression == 0:
        body = container[5:5 + length]
    else:
        data = container[9:9 + length]
        if compression == 1:
            import bz2
            body = bz2.decompress(b"BZh1" + data)
        else:
            body = zlib.decompress(data, 16 + zlib.MAX_WBITS)
    protocol = body[0]
    if protocol >= 6:
        return struct.unpack(">I", body[1:5])[0]
    return 0


def master_index(cache):
    """[(index, crc, version)] and the 255/255 container's CRC."""
    refs = cache.entries(REFERENCE_INDEX)
    entries = []
    top = max(refs) if refs else -1
    body = bytearray()
    for i in range(top + 1):
        if i in refs:
            container, _ = split(cache.read(REFERENCE_INDEX, i, refs[i]))
            crc = zlib.crc32(container) & 0xFFFFFFFF
            version = reference_version(container)
            entries.append((i, crc, version))
            body += struct.pack(">II", crc, version)
        else:
            body += struct.pack(">II", 0, 0)
    master = bytes([0]) + struct.pack(">I", len(body)) + bytes(body)
    return entries, zlib.crc32(master) & 0xFFFFFFFF


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def compare(a_path, b_path, listed=10):
    a = Dat2(a_path)
    b = Dat2(b_path)
    report = {"a": a_path, "b": b_path}

    # Level 1.
    a_master, a_crc = master_index(a)
    b_master, b_crc = master_index(b)
    a_refs = a.entries(REFERENCE_INDEX)
    b_refs = b.entries(REFERENCE_INDEX)
    ref_diff = []
    refs_stored_equal = a_refs.keys() == b_refs.keys()
    for i in sorted(set(a_refs) | set(b_refs)):
        sa = a.read(REFERENCE_INDEX, i, a_refs[i]) if i in a_refs else None
        sb = b.read(REFERENCE_INDEX, i, b_refs[i]) if i in b_refs else None
        refs_stored_equal = refs_stored_equal and sa == sb
        if (split(sa)[0] if sa is not None else None) != (split(sb)[0] if sb is not None else None):
            ref_diff.append(i)
    report["level1"] = {
        "master_crc_a": "%08x" % a_crc,
        "master_crc_b": "%08x" % b_crc,
        "reference_tables": len(set(a_refs) | set(b_refs)),
        "reference_tables_differing": ref_diff,
        "ok": a_crc == b_crc and not ref_diff and a_master == b_master,
    }

    # Level 2.
    groups = 0
    differing = {}
    trailer_only = {}
    only_a = {}
    only_b = {}
    placement_only = []
    for index in sorted((set(a.indexes()) | set(b.indexes())) - {REFERENCE_INDEX}):
        ea = a.entries(index)
        eb = b.entries(index)
        same_shape = ea.keys() == eb.keys() and all(ea[g][0] == eb[g][0] for g in ea)
        content_equal = True
        for g in sorted(set(ea) | set(eb)):
            groups += 1
            if g not in eb:
                only_a.setdefault(index, []).append(g)
                content_equal = False
                continue
            if g not in ea:
                only_b.setdefault(index, []).append(g)
                content_equal = False
                continue
            sa = a.read(index, g, ea[g])
            sb = b.read(index, g, eb[g])
            if sa == sb:
                continue
            content_equal = False
            ca, ta = split(sa)
            cb, tb = split(sb)
            if ca == cb:
                trailer_only.setdefault(index, []).append(g)
            else:
                differing.setdefault(index, []).append(g)
        if same_shape and content_equal and a.idx.get(index) != b.idx.get(index):
            placement_only.append(index)

    # The reference index too: same tables, stored the same, elsewhere.
    if refs_stored_equal and a.idx.get(REFERENCE_INDEX) != b.idx.get(REFERENCE_INDEX):
        placement_only.append(REFERENCE_INDEX)

    def count(d):
        return sum(len(v) for v in d.values())

    report["level2"] = {
        "groups": groups,
        "containers_differing": {str(k): len(v) for k, v in differing.items()},
        "containers_differing_first": {str(k): v[:listed] for k, v in differing.items()},
        "trailer_only_differing": {str(k): len(v) for k, v in trailer_only.items()},
        "trailer_only_first": {str(k): v[:listed] for k, v in trailer_only.items()},
        "only_in_a": {str(k): v[:listed] for k, v in only_a.items()},
        "only_in_a_count": count(only_a),
        "only_in_b": {str(k): v[:listed] for k, v in only_b.items()},
        "only_in_b_count": count(only_b),
        "ok": not differing and not trailer_only and not only_a and not only_b,
    }

    # Level 3.
    files = sorted(set(os.listdir(a_path)) & set(os.listdir(b_path)))
    files = [f for f in files if f.startswith("main_file_cache.")]
    file_diff = [f for f in files
                 if sha(os.path.join(a_path, f)) != sha(os.path.join(b_path, f))]
    report["level3"] = {
        "files": len(files),
        "files_differing": file_diff,
        "idx_differing_only_by_placement": ["main_file_cache.idx%d" % i for i in placement_only],
        "ok": not file_diff and set(os.listdir(a_path)) == set(os.listdir(b_path)),
    }
    return report


def print_report(r):
    l1, l2, l3 = r["level1"], r["level2"], r["level3"]
    print("A: %s" % r["a"])
    print("B: %s" % r["b"])
    print("level 1 (master index, reference tables): %s" % ("IDENTICAL" if l1["ok"] else "DIFFERENT"))
    print("  255/255 crc  A %s  B %s" % (l1["master_crc_a"], l1["master_crc_b"]))
    print("  reference tables %d, differing %d %s" % (
        l1["reference_tables"], len(l1["reference_tables_differing"]),
        l1["reference_tables_differing"] or ""))
    print("level 2 (every group's container): %s" % ("IDENTICAL" if l2["ok"] else "DIFFERENT"))
    print("  groups compared %d" % l2["groups"])
    print("  containers differing %d %s" % (sum(l2["containers_differing"].values()),
                                            l2["containers_differing"] or ""))
    for k, v in l2["containers_differing_first"].items():
        print("    index %s: %s" % (k, v))
    print("  trailer only differing %d %s" % (sum(l2["trailer_only_differing"].values()),
                                              l2["trailer_only_differing"] or ""))
    print("  only in A %d %s" % (l2["only_in_a_count"], l2["only_in_a"] or ""))
    print("  only in B %d %s" % (l2["only_in_b_count"], l2["only_in_b"] or ""))
    print("level 3 (dat2/idx files): %s" % ("IDENTICAL" if l3["ok"] else "DIFFERENT"))
    print("  files %d, differing %d %s" % (l3["files"], len(l3["files_differing"]),
                                          l3["files_differing"] or ""))
    if l3["idx_differing_only_by_placement"]:
        print("  idx files that differ only in sector placement: %s"
              % " ".join(l3["idx_differing_only_by_placement"]))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--json", help="also write the report here")
    ap.add_argument("--list", type=int, default=10, help="group ids listed per index")
    args = ap.parse_args(argv)
    try:
        report = compare(args.a, args.b, args.list)
    except IOError as e:
        print("pack_cache_compare: %s" % e, file=sys.stderr)
        return 2
    print_report(report)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1)
    return 0 if report["level1"]["ok"] and report["level2"]["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
