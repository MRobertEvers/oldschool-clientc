"""The ids the build gives our names: the Python twin of rscache_nameids.c.

A namespace's tables of ours are `pack/<ns>.names` in the content root and in
each lane (`ported/<lane>/pack/<ns>.names`): `id=name` is pinned (a record a
client cache holds), `name` is unpinned (server-only). The high-water mark is
the highest pinned id anywhere in the tree (`configs/all.<ns>.compack`, every
lane's, every pinned line of ours); an unpinned name takes
server_only_base(high water) + n in table order (root, then lanes by name)
then line order; a repeat of an earlier line is that record.
(docs/PACK_REVCONFIG.md, "How unpinned names get ids".)

    from name_ids import name_ids
    rows = name_ids(content, "varp")   # [(name, id, pinned, lane), ...]
"""
import os
import re

# rscache_nameids.h's RSCACHE_SERVER_ONLY_BAND: 0 means one past the pinned
# high-water mark (until cachepack's name tables are sparse), else the band.
SERVER_ONLY_BAND = 0

_PINNED = re.compile(r"^(\d+)=(\S+)$")


def server_only_base(high_water):
    return SERVER_ONLY_BAND if SERVER_ONLY_BAND else high_water + 1


def _lines(path):
    if not os.path.exists(path):
        return
    with open(path, encoding="utf-8", errors="replace") as f:
        for number, raw in enumerate(f, 1):
            s = raw.strip()
            if not s or s.startswith(("//", "#", ";")):
                continue
            s = s.split()[0]
            m = _PINNED.match(s)
            if m:
                yield int(m.group(1)), m.group(2), number
            elif "=" in s:
                raise ValueError(f"{path}:{number}: a name table line is `id=name` or `name`")
            else:
                yield None, s, number


def lanes(content):
    ported = os.path.join(content, "ported")
    if not os.path.isdir(ported):
        return []
    return sorted(d for d in os.listdir(ported)
                  if not d.startswith(".") and os.path.isdir(os.path.join(ported, d)))


def high_water(content, ns):
    high = -1
    paths = [os.path.join(content, "configs", f"all.{ns}.compack")]
    paths += [os.path.join(content, "ported", l, "configs", f"all.{ns}.compack") for l in lanes(content)]
    paths += [os.path.join(content, "pack", f"{ns}.names")]
    paths += [os.path.join(content, "ported", l, "pack", f"{ns}.names") for l in lanes(content)]
    for path in paths:
        for ident, _name, _n in _lines(path):
            if ident is not None and ident > high:
                high = ident
    return high


def name_ids(content, ns, repeats=False):
    """[(name, id, pinned, lane)] for namespace `ns`, lane None for the root:
    one row per name, its first table's lane and pinned-ness (rscache_nameids.c
    lists every line; with `repeats` so does this, each line's own pinned-ness).
    A name pinned in any table has that id everywhere; other names take
    server_only_base(high water) + n in order of first appearance."""
    base = server_only_base(high_water(content, ns))
    tables = [(None, os.path.join(content, "pack", f"{ns}.names"))]
    tables += [(l, os.path.join(content, "ported", l, "pack", f"{ns}.names")) for l in lanes(content)]
    lines = [(lane, ident, name, number, path) for lane, path in tables
             for ident, name, number in _lines(path)]
    pins, order = {}, []
    for lane, ident, name, number, path in lines:
        if name not in pins:
            pins[name] = None
            order.append(name)
        if ident is not None:
            if pins[name] is not None and pins[name] != ident:
                raise ValueError(f"{path}:{number}: `{name}` is pinned at {pins[name]} and at {ident}")
            pins[name] = ident
    ids, n = {}, 0
    for name in order:
        if pins[name] is not None:
            ids[name] = pins[name]
        else:
            ids[name] = base + n
            n += 1
    rows, seen = [], set()
    for lane, ident, name, _number, _path in lines:
        if name in seen and not repeats:
            continue
        seen.add(name)
        rows.append((name, ids[name], ident is not None, lane))
    return rows


def namespaces(content):
    """Every namespace any tree of `content` has a `.names` table for."""
    out = set()
    for root in [content] + [os.path.join(content, "ported", l) for l in lanes(content)]:
        pack = os.path.join(root, "pack")
        if os.path.isdir(pack):
            out |= {f[:-6] for f in os.listdir(pack) if f.endswith(".names")}
    return sorted(out)
