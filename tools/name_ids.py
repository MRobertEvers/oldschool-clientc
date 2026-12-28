"""The ids the build gives our names: the Python twin of rscache_nameids.c.

A world's id table of a namespace is ONE file, `pack/<world>/<ns>.pack`
(docs/PACK_REVCONFIG.md, "One id table per world and type"): every name the
world packs, `id=name` (the id is fixed: a client cache holds it) or `name`
alone (server-only: the build numbers it SERVER_ONLY_BAND + its rank among the
table's bare lines; an inventory of ours states its id, SERVER_ONLY_INV_BAND up). A world's table restates every name it packs;
no table reads another. With no world named, the tree's own revision's table
(`pack/<rev>/<ns>.pack`, meta.ini's `[cache] rev_name`) is read.

    from name_ids import name_ids
    rows = name_ids(content, "varp")   # [(name, id, pinned, table), ...]
"""
import configparser
import os
import re

# rscache_nameids.h's RSCACHE_SERVER_ONLY_BAND: where server-only ids start.
SERVER_ONLY_BAND = 0x01000000
# RSCACHE_SERVER_ONLY_INV_BAND and _MAX: inventories of ours are sent to the
# client, whose field for one is 15 bits.
SERVER_ONLY_INV_BAND = 0x7000
SERVER_ONLY_INV_MAX = 0x7FFF

_PINNED = re.compile(r"^(\d+)=(\S+)$")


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


# The `table` of a world table's rows (rscache_nameids.h: `world` 1); the
# tree's rows have None.
WORLD = "<world>"

# Types every record of which ships in the client that packs it: a world
# states their ids (rscache_nameids.c, nameids_client_type).
CLIENT_TYPES = ("loc", "npc", "obj")


def _table_lines(path, ns):
    """A table's lines by the loader's rules: each name once, each pinned id
    once, no bare line of a client type."""
    names, ids, out = {}, {}, []
    for ident, name, number in _lines(path):
        if ident is None and ns in CLIENT_TYPES:
            raise ValueError(f"{path}:{number}: `{name}` is not pinned: every {ns} record ships "
                             f"in the world's client, so its table states the id (`id=name`)")
        if name in names:
            raise ValueError(f"{path}:{number}: `{name}` is stated twice (line {names[name]} too): "
                             "a table names each record once")
        if ident is not None and ident in ids:
            raise ValueError(f"{path}:{number}: id {ident} is `{name}` here and on line {ids[ident]}: "
                             "an id is one record's")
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


def listed_worlds(content):
    """Every world of the tree: meta.ini's `[worlds] list`, sorted (a revision
    is a world too). Nothing walks pack/ for worlds."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    return sorted(ini.get("worlds", "list", fallback="").split())


def world_rev(content, world):
    """The revision world `world` stands on: its pack revconfig's `[sources]
    rev`, else itself; None when it has no pack revconfig."""
    path = os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world)
    if not os.path.isfile(path):
        return None
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False, allow_no_value=True)
    ini.read(path)
    return ini.get("sources", "rev", fallback="").strip() or world


def tree_pack(content):
    """`pack/<rev>/` (tree_rev): the tree's pack files (`<index>_<name>.pack`),
    id tables (`<ns>.pack`, stat.pack and
    category.pack)."""
    return os.path.join(content, "pack", tree_rev(content))


# The asset kinds the tree's pack files place, by folder: the pack file of
# pack/<rev>/ whose lines name that folder's groups (docs/PACK_REVCONFIG.md,
# "First seen": each asset is in `<kind>/<rev>/`, the earliest Jagex cache its
# bytes appeared in, and a line's `file("...")` says which folder).
ASSET_PACKS = {
    "animsets": "0_animations", "framemaps": "1_skeletons", "interfaces": "3_interfaces",
    "synth": "4_soundeffects", "maps": "5_maps", "songs": "6_musictracks",
    "models": "7_models", "sprites": "8_sprites", "textures": "9_textures",
    "binary": "10_binary", "jingles": "11_musicjingles", "clientscripts": "12_clientscripts",
    "fonts": "13_fonts", "samples": "14_musicsamples", "patches": "15_musicpatches",
    "defaults": "17_defaults", "worldmap/geography": "18_worldmapgeography",
    "worldmap/areas": "19_worldmap", "worldmap/ground": "20_worldmapground",
    "dbindex": "21_dbtableindex", "animayas": "22_animayas",
}
_FILE_FIELD = re.compile(r'file\("([^"]*)"\)')
_asset_files_cache = {}


def asset_files(content, kind):
    """{group name: file stem under <content>/<kind>/} of the tree's own pack
    file for `kind`: the line's `file("...")`, else its name."""
    key = (os.path.abspath(content), kind)
    if key not in _asset_files_cache:
        out = {}
        path = os.path.join(tree_pack(content), ASSET_PACKS[kind] + ".pack")
        if os.path.isfile(path):
            with open(path, encoding="latin-1") as f:
                for raw in f:
                    s = raw.strip()
                    if not s or s.startswith(("//", "#", ";")) or "=" not in s:
                        continue
                    ident, _, rest = s.partition("=")
                    if not ident.strip().isdigit():
                        continue
                    parts = rest.split()
                    if not parts:
                        continue
                    m = _FILE_FIELD.search(rest)
                    out[parts[0]] = m.group(1) if m else parts[0]
        _asset_files_cache[key] = out
    return _asset_files_cache[key]


def asset_path(content, kind, name):
    """`<content>/<kind>/<stem>` of the tree's group `name` (add the file's
    extension): where the tree's pack line says its bytes are. A name the
    pack does not list is the tree revision's own, `<kind>/<rev>/<name>`."""
    stem = asset_files(content, kind).get(name)
    if stem is None:
        stem = "%s/%s" % (tree_rev(content), name)
    return os.path.join(content, kind, stem)


def tree_asset_dir(content, kind):
    """`<content>/<kind>/<rev>`: the folder of the assets the tree's revision's
    cache brought (first seen there); `<content>/<kind>` for a tree with no such
    folder. An asset an earlier revision already had is in that revision's
    folder (asset_path finds it); a tool that lists every one of the tree's
    groups of a kind reads asset_files."""
    try:
        d = os.path.join(content, kind, tree_rev(content))
    except ValueError:
        return os.path.join(content, kind)
    return d if os.path.isdir(d) else os.path.join(content, kind)


def tree_asset_paths(content, kind, ext):
    """{group name: `<path>.<ext>`} of every group of the tree's pack file for
    `kind` whose file has that extension (`.if`, `.cs2`, `.jl2`)."""
    out = {}
    for name, stem in sorted(asset_files(content, kind).items()):
        path = os.path.join(content, kind, stem + "." + ext)
        if os.path.isfile(path):
            out[name] = path
    return out


def asset_dirs(content, kind):
    """The folders under <content>/<kind>/ the tree's groups are in (each
    revision folder the tree's pack file names), for a tool that walks
    them: `<kind>/osrs1`, `<kind>/osrs243`, ..."""
    seen = []
    for stem in asset_files(content, kind).values():
        top = stem.split("/", 1)[0] if "/" in stem else ""
        d = os.path.join(content, kind, top) if top else os.path.join(content, kind)
        if d not in seen:
            seen.append(d)
    return sorted(seen)


def world_table(content, world, ns):
    """`pack/<world>/<ns>.pack`: world `world`'s id table of `ns`."""
    return os.path.join(content, "pack", world, f"{ns}.pack")


def high_water(content, ns):
    """The highest pinned id of the tree revision's table, -1 when none."""
    high = -1
    for ident, _name, _n in _lines(table_path(content, ns)):
        if ident is not None and ident > high:
            high = ident
    return high


def _number(lines, ns, path):
    """{name: id} of a table's lines: a pin, else the band + bare rank. The
    rules of an inventory of ours: RSCache_NameIdLineIsClient."""
    ids, rank = {}, 0
    for ident, name, number in lines:
        if ns == "inv" and ident is None:
            raise ValueError(f"{path}:{number}: `{name}`: an inventory of ours states its id "
                             f"({SERVER_ONLY_INV_BAND} to {SERVER_ONLY_INV_MAX})")
        if ns == "inv" and ident > SERVER_ONLY_INV_MAX:
            raise ValueError(f"{path}:{number}: `{name}`: inventory id {ident} is past "
                             f"{SERVER_ONLY_INV_MAX}, the last one the wire carries")
        if ident is None:
            ids[name] = SERVER_ONLY_BAND + rank
            rank += 1
        else:
            ids[name] = ident
    return ids


def name_ids(content, ns, repeats=False, world=None):
    """[(name, id, pinned, table)] for namespace `ns`: the tree revision's
    table (`world` None; table None), or the world table at path `world`
    (its rows' table WORLD for the names the tree revision's table does not
    hold: the world's own; None for the names it restates). One row per line
    (`repeats` is kept for the callers: a table states each name once)."""
    path = world if world is not None else table_path(content, ns)
    lines = _table_lines(path, ns) if world is not None or os.path.exists(path) else []
    ids = _number(lines, ns, path)
    tree = set()
    if world is not None:
        tree = {name for _i, name, _n in _lines(table_path(content, ns))}
    return [(name, ids[name], not _ours(ns, ident), WORLD if world is not None and name not in tree else None)
            for ident, name, _n in lines]


def namespaces(content):
    """Every namespace the tree revision has an id table for (pack/<rev>/<ns>.pack
    that is no index's pack file)."""
    pack = tree_pack(content)
    if not os.path.isdir(pack):
        return []
    return sorted(f[:-5] for f in os.listdir(pack)
                  if f.endswith(".pack") and f.count(".") == 1 and not f[0].isdigit())


# ---------------------------------------------------------------- helpers
# Small conveniences over name_ids() for the tools that read or write our
# tables. None of them changes the numbering rule above.

HEADER = (
    "// The world's {ns} ids (docs/PACK_REVCONFIG.md, \"One id table per world and type\").\n"
    "// `id=name`: the id is fixed (a client cache holds it). `name` alone: server-only,\n"
    "// numbered by the build from 0x01000000 in line order, so a new one goes at the end.\n"
)


def _header(ns):
    text = HEADER.format(ns=ns)
    if ns == "inv":
        text += (f"// One of ours states its id too, {SERVER_ONLY_INV_BAND} to {SERVER_ONLY_INV_MAX}: "
                 "the client is sent it.\n")
    return text


def _ours(ns, ident):
    """Whether a table line's id (None: a bare line) is one of ours."""
    return ident is None or (ns == "inv" and ident >= SERVER_ONLY_INV_BAND)


def table_path(content, ns, world=None):
    """`pack/<world>/<ns>.pack`, the id table of world `world` (None: the tree's
    own revision, tree_pack)."""
    if world is None:
        return os.path.join(tree_pack(content), f"{ns}.pack")
    return world_table(content, world, ns)


def id_map(content, ns, world=None):
    """{name: id} the build gives namespace `ns`: the tree revision's names
    when `world` is None, else only the world's own names (those its table
    states and the tree revision's does not), with that world's ids. Raises
    ValueError on a malformed table or a name bound two ways."""
    if world is None:
        return {name: ident for name, ident, _p, _t in name_ids(content, ns)}
    rows = name_ids(content, ns, repeats=True, world=world_table(content, world, ns))
    return {name: ident for name, ident, _p, table in rows if table == WORLD}


def pinned(content, ns, world=None):
    """The names pinned (`id=name`) in one world's table (None: the tree
    revision's): the records that world's client cache holds ("is it
    client-visible")."""
    return {name for ident, name, _n in _lines(table_path(content, ns, world))
            if not _ours(ns, ident)}


def read_table(path):
    """[(id or None, name)] of one id table, in line order ([] when the file
    does not exist)."""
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
        stem = ns or os.path.basename(path)[:-len(".pack")]
        text = _header(stem)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text + "".join(line + "\n" for line in new))
    return [line.split("=", 1)[-1] for line in new]


def write_table(path, entries, ns):
    """Write `path` whole: the standard header, then `entries` in order, each
    `(name, id)` with id None for an unpinned (server-only) name. For
    generators that own the whole table; idempotent (same input, same
    bytes). Raises ValueError on a name listed twice."""
    seen = set()
    lines = [_header(ns)]
    for name, ident in entries:
        if name in seen:
            raise ValueError(f"{path}: `{name}` listed twice")
        seen.add(name)
        lines.append(f"{ident}={name}\n" if ident is not None else f"{name}\n")
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("".join(lines))


def cache_names(content, ns):
    """Every name the tree revision's table pins in namespace `ns`: its cache's
    records (and any pinned record of ours)."""
    return {name for ident, name, _n in _lines(table_path(content, ns)) if not _ours(ns, ident)}


def ensure_named(content, ns, names):
    """Make every name of `names` one the build can number: a name the cache
    layer binds (cache_names) or a table of ours lists already needs nothing;
    any other is appended to the tree revision's `pack/<rev>/<ns>.pack` as a bare
    (server-only) line, an inventory with the next id of ours. There are no membership lists: a record that states a
    server field gets its server half by that alone. Returns the names
    appended, in order. Idempotent."""
    known = cache_names(content, ns) | set(id_map(content, ns))
    new = []
    for name in names:
        if name not in known and name not in new:
            new.append(name)
    if new:
        entries = {n: None for n in new}
        if ns == "inv":
            have = [i for i, _n in read_table(table_path(content, ns)) if i is not None and _ours(ns, i)]
            first = max(have, default=SERVER_ONLY_INV_BAND - 1) + 1
            entries = {n: first + k for k, n in enumerate(new)}
        add_names(table_path(content, ns), entries, ns)
    return new
