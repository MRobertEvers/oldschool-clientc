"""The ids the build gives our names: the Python twin of rscache_nameids.c.

A namespace's tables of ours are `pack/<rev>/<ns>.names`, in the tree's own
revision's folder (`<rev>` is meta.ini's `[cache] rev_name`: pack/osrs243/;
nothing at the top of pack/ is read), and each lane's
(`ported/<lane>/pack/<ns>.names`): `id=name` is pinned (a record a client
cache holds), `name` is unpinned (server-only). The high-water mark is
the highest pinned id anywhere in the tree (`configs/all.<ns>.compack`, every
lane's, every pinned line of ours); an unpinned name takes
server_only_base(high water) + n in table order (root, then lanes by name)
then line order; a repeat of an earlier line is that record.
(docs/PACK_REVCONFIG.md, "How unpinned names get ids".)

    from name_ids import name_ids
    rows = name_ids(content, "varp")   # [(name, id, pinned, lane), ...]
"""
import configparser
import os
import re

# rscache_nameids.h's RSCACHE_SERVER_ONLY_BAND: where server-only ids start
# (0 would mean one past the pinned high-water mark).
SERVER_ONLY_BAND = 0x01000000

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


# rscache_nameids.h's RSCACHE_NAMEIDS_WORLD: the `lane` of a world table's rows.
WORLD = "<world>"

# Types every record of which ships in the client that packs it: a world
# states their ids (rscache_nameids.c, nameids_client_type).
CLIENT_TYPES = ("loc", "npc", "obj")


def _world_lines(path, ns):
    """A world table's lines, by its own rules: it exists, each name and id
    once, and no unpinned line of a client type."""
    if not os.path.isfile(path):
        raise ValueError(f"{path}: the name table does not exist")
    names, ids, out = {}, {}, []
    for ident, name, number in _lines(path):
        if ident is None and ns in CLIENT_TYPES:
            raise ValueError(f"{path}:{number}: `{name}` is not pinned: every {ns} record ships "
                             f"in the world's client, so its table states the id (`id=name`)")
        if name in names or (ident is not None and ident in ids):
            raise ValueError(f"{path}:{number}: `{name}` binds a name or id line "
                             f"{names.get(name, ids.get(ident))} already bound")
        names[name] = number
        if ident is not None:
            ids[ident] = number
        out.append((ident, name, number))
    return out


def tree_rev(content):
    """The tree's own revision: meta.ini's `[cache] rev_name` (osrs243). Its
    folder under pack/ holds the tree's pack files and name tables; there is
    no pack/ root. ValueError when meta.ini names none."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    rev = ini.get("cache", "rev_name", fallback="").strip()
    if not rev:
        raise ValueError(f"{os.path.join(content, 'meta.ini')}: no [cache] rev_name, so the "
                         "tree's names folder (pack/<rev_name>/) is not known")
    return rev


def tree_pack(content):
    """`pack/<rev>/` (tree_rev): the tree's pack files (`<index>_<name>.pack`),
    name tables (`<ns>.names`) and server-only name tables (stat.pack,
    category.pack)."""
    return os.path.join(content, "pack", tree_rev(content))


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
    paths += [os.path.join(tree_pack(content), f"{ns}.names")]
    paths += [os.path.join(content, "ported", l, "pack", f"{ns}.names") for l in lanes(content)]
    # Every world's pins too (configs/<world>/<ns>.names in a .revision folder).
    configs = os.path.join(content, "configs")
    if os.path.isdir(configs):
        paths += [os.path.join(configs, w, f"{ns}.names") for w in sorted(os.listdir(configs))
                  if os.path.isfile(os.path.join(configs, w, ".revision"))]
    for path in paths:
        for ident, _name, _n in _lines(path):
            if ident is not None and ident > high:
                high = ident
    return high


def name_ids(content, ns, repeats=False, world=None):
    """[(name, id, pinned, lane)] for namespace `ns`, lane None for the tree's
    own table (pack/<rev>/):
    one row per name, its first table's lane and pinned-ness (rscache_nameids.c
    lists every line; with `repeats` so does this, each line's own pinned-ness).
    A name pinned in any table has that id everywhere; other names take
    server_only_base(high water) + n in order of first appearance. `world`, a
    world's own table (configs/<world>/<ns>.names), is read last, its rows'
    lane WORLD (RSCache_NameIdsLoadWorld): its server-only names number after
    every tree name."""
    base = server_only_base(high_water(content, ns))
    tables = [(None, os.path.join(tree_pack(content), f"{ns}.names"))]
    tables += [(l, os.path.join(content, "ported", l, "pack", f"{ns}.names")) for l in lanes(content)]
    lines = [(lane, ident, name, number, path) for lane, path in tables
             for ident, name, number in _lines(path)]
    if world is not None:
        lines += [(WORLD, ident, name, number, world) for ident, name, number in _world_lines(world, ns)]
        # A world's pins count toward the high-water mark too (rscache_nameids.c).
        pins = [ident for lane, ident, _n, _l, _p in lines if lane == WORLD and ident is not None]
        if pins:
            base = server_only_base(max(high_water(content, ns), max(pins)))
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
    for pack in [tree_pack(content)] + [os.path.join(content, "ported", l, "pack")
                                        for l in lanes(content)]:
        if os.path.isdir(pack):
            out |= {f[:-6] for f in os.listdir(pack) if f.endswith(".names")}
    return sorted(out)


# ---------------------------------------------------------------- helpers
# Small conveniences over name_ids() for the tools that read or write our
# tables. None of them changes the numbering rule above.

HEADER = (
    "// Our {ns} names (docs/PACK_REVCONFIG.md, \"Name tables: one format, one id rule\").\n"
    "// `id=name` is pinned: a record a client cache holds, whose id that cache fixes.\n"
    "// `name` alone is server-only: the build numbers it (rscache_nameids.h), so add a\n"
    "// new one at the end and never write an id for it.\n"
)


def table_path(content, ns, lane=None):
    """`<ns>.names` of the tree (`lane` None: pack/<rev>/, tree_pack) or of
    `ported/<lane>/pack/`."""
    if lane is None:
        return os.path.join(tree_pack(content), f"{ns}.names")
    return os.path.join(content, "ported", lane, "pack", f"{ns}.names")


def id_map(content, ns, lane=None):
    """{name: id} the build gives namespace `ns`: every table's names when
    `lane` is None, else only the names `ported/<lane>/pack/<ns>.names`
    lists (with the ids the whole tree gives them). Raises ValueError on a
    malformed table or a name bound two ways."""
    rows = name_ids(content, ns, repeats=lane is not None)
    return {name: ident for name, ident, _p, row_lane in rows
            if lane is None or row_lane == lane}


def pinned(content, ns, lane=None):
    """The names pinned (`id=name`) in one tree's own table: the tree's
    (pack/<rev>/) when `lane` is None, else `ported/<lane>`'s. These are the records that tree's
    client cache holds ("is it client-visible")."""
    return {name for ident, name, _n in _lines(table_path(content, ns, lane))
            if ident is not None}


def read_table(path):
    """[(id or None, name)] of one `.names` file, in line order ([] when the
    file does not exist)."""
    return [(ident, name) for ident, name, _n in _lines(path)]


def add_names(path, entries, ns=None):
    """Append the `entries` (name -> pinned id or None) that `path` does not
    list yet, creating it with the standard header (`ns` names it, default
    the file's stem). A name already listed keeps its line; one it lists
    with a different pin raises ValueError (a name bound two ways). Returns
    the names appended. Idempotent."""
    have = {}
    for ident, name in read_table(path):
        have.setdefault(name, ident)
    new = []
    for name, ident in entries.items():
        if name in have:
            if ident is not None and have[name] is not None and have[name] != ident:
                raise ValueError(f"{path}: `{name}` is pinned at {have[name]}, not {ident}")
            if ident is not None and have[name] is None:
                raise ValueError(f"{path}: `{name}` is listed unpinned; pinning it at {ident} "
                                 "is a hand edit, not an append")
            continue
        new.append(f"{ident}={name}" if ident is not None else name)
        have[name] = ident
    if not new:
        return []
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    exists = os.path.exists(path)
    text = ""
    if exists:
        with open(path, encoding="utf-8") as f:
            text = f.read()
        if text and not text.endswith("\n"):
            text += "\n"
    else:
        stem = ns or os.path.basename(path)[:-len(".names")]
        text = HEADER.format(ns=stem)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text + "".join(line + "\n" for line in new))
    return [line.split("=", 1)[-1] for line in new]


def write_table(path, entries, ns):
    """Write `path` whole: the standard header, then `entries` in order, each
    `(name, id)` with id None for an unpinned (server-only) name. For
    generators that own the whole table; idempotent (same input, same
    bytes). Raises ValueError on a name listed twice."""
    seen = set()
    lines = [HEADER.format(ns=ns)]
    for name, ident in entries:
        if name in seen:
            raise ValueError(f"{path}: `{name}` listed twice")
        seen.add(name)
        lines.append(f"{ident}={name}\n" if ident is not None else f"{name}\n")
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("".join(lines))


def cache_names(content, ns):
    """Every name the cache layer binds in namespace `ns`: the member index
    `configs/all.<ns>.compack` and every lane's. These are Jagex's (or a
    lane's cache) records; our tables never list them."""
    out = set()
    paths = [os.path.join(content, "configs", f"all.{ns}.compack")]
    paths += [os.path.join(content, "ported", l, "configs", f"all.{ns}.compack") for l in lanes(content)]
    for path in paths:
        for _ident, name, _n in _lines(path):
            out.add(name)
    return out


def ensure_named(content, ns, names):
    """Make every name of `names` one the build can number: a name the cache
    layer binds (cache_names) or a table of ours lists already needs nothing;
    any other is appended to the tree's `pack/<rev>/<ns>.names` as a bare
    (server-only) line. There are no membership lists: a record that states a
    server field gets its server half by that alone. Returns the names
    appended, in order. Idempotent."""
    known = cache_names(content, ns) | set(id_map(content, ns))
    new = []
    for name in names:
        if name not in known and name not in new:
            new.append(name)
    if new:
        add_names(table_path(content, ns), {n: None for n in new}, ns)
    return new
