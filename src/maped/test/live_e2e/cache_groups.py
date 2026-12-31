#!/usr/bin/env python3
"""The groups two dat2 caches differ in, by the stored container's bytes.

    cache_groups.py diff <cache dir A> <cache dir B>
        one `<index> <group>` line per group that differs, is only in A or is
        only in B; exit 0 when none, 1 when some
    cache_groups.py blocks <all.<type> A> <all.<type> B>
        one `[name] key: A-value -> B-value` line per key of a record whose
        decoded lines differ (`cachepack unpack --types <type>` of each cache);
        exit 0 when none, 1 when some

The live end to ends (run.sh, run_revision.sh) hold a session's client to
Jagex's cache (a labelled revision) or to the generation before an edit (a
world): every group of every index, not a sample.
"""
import hashlib
import os
import sys

SECTOR = 520


def groups(cache):
    """{(index, group): sha1 of its stored container} of every group."""
    out = {}
    with open(os.path.join(cache, "main_file_cache.dat2"), "rb") as dat:
        for name in sorted(os.listdir(cache)):
            if not name.startswith("main_file_cache.idx"):
                continue
            index = int(name[len("main_file_cache.idx"):])
            with open(os.path.join(cache, name), "rb") as f:
                idx = f.read()
            for group in range(len(idx) // 6):
                e = idx[group * 6:group * 6 + 6]
                size = (e[0] << 16) | (e[1] << 8) | e[2]
                sector = (e[3] << 16) | (e[4] << 8) | e[5]
                if size == 0 and sector == 0:
                    continue
                ext = group > 0xFFFF
                head = 10 if ext else 8
                data = bytearray()
                while len(data) < size:
                    dat.seek(sector * SECTOR)
                    block = dat.read(SECTOR)
                    nxt = int.from_bytes(block[6:9] if ext else block[4:7], "big")
                    take = min(size - len(data), SECTOR - head)
                    data += block[head:head + take]
                    sector = nxt
                out[(index, group)] = hashlib.sha1(data).hexdigest()
    return out


def blocks(path):
    """{[name]: {key: [values]}} of a `cachepack unpack` text file."""
    out = {}
    cur = None
    with open(path, encoding="latin1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("["):
                cur = out.setdefault(line, {})
                continue
            if cur is None or not line or line.startswith("//") or "=" not in line:
                continue
            key, value = line.split("=", 1)
            if key == "param":
                key = "param:" + value.split(",", 1)[0]
            cur.setdefault(key, []).append(value)
    return out


def main(argv):
    if len(argv) == 3 and argv[0] == "diff":
        a, b = groups(argv[1]), groups(argv[2])
        differ = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
        for index, group in differ:
            print("%d %d" % (index, group))
        return 1 if differ else 0
    if len(argv) == 3 and argv[0] == "blocks":
        a, b = blocks(argv[1]), blocks(argv[2])
        n = 0
        for name in sorted(set(a) | set(b)):
            ra, rb = a.get(name, {}), b.get(name, {})
            for key in sorted(set(ra) | set(rb)):
                if ra.get(key) != rb.get(key):
                    print("%s %s: %s -> %s" % (name, key, "; ".join(ra.get(key, ["(none)"])),
                                               "; ".join(rb.get(key, ["(none)"]))))
                    n += 1
        return 1 if n else 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
