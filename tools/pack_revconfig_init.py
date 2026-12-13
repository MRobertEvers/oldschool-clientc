#!/usr/bin/env python3
"""Write a content tree's first pack revconfig, describing its files as they are.

    python3 tools/pack_revconfig_init.py --content <tree> [--base <cache dir>]
        [--name osrs243] [--scripts <dir>] [--world-client <root>]... [--force]

Writes `<tree>/pack/<name>/pack_revconfig_<name>.ini` and the pack files and
name tables it names (docs/PACK_REVCONFIG.md, phase 3), and beside them
`server_revconfig_<name>.ini`, the game server's rules for the revision with
today's values (phase 7: the pack revconfig it serves, the wire, `[logout]`
from revconfig/<name>/client_revconfig_<name>.ini, the login CRC check off).
Nothing outside that directory is written; the tree's own files are only read.

There is no pack/ root. The tree's own revision (meta.ini `[cache] rev_name`,
osrs243) keeps its SOURCE files in its own folder, pack/<rev>/, and they are
edited there, by hand or by the tools that write them, never regenerated:
`<index>_<name>.pack` for every index the cache has (index 2's,
`2_configs.pack`, is the list of config groups), `<ns>.names` (our names,
tools/name_ids.py) and `<ns>.pack` (stat, category: server-only name
tables). Everything else in pack/<rev>/ is this generator's, and so is every
file of a world over the revision (pack/torirs/). The revision's own layout
lists its asset pack files as they are; a world's restates them.

What it states, and where each fact comes from:

  [dat2_pack:client]  One pack file per `pack/<rev>/<index>_<name>.pack`,
                      `id = name` per group: the source file itself for the
                      revision's own layout, a generated copy (with the
                      world's `file()` fields) for a world. Index 2's groups
                      name their tables after `@`, in the generated
                      `2_configs.client.pack`; index 24 (gamevals) has no
                      source pack file and gets one here.
  [dat2_pack:server]  Index 2: every config type with every table, the
                      server-only ones included. Index SERVER_INDEX (32), the
                      server-only index `<n>_server.pack`: group `stamp` (the
                      build's stamp), group `client_ids` (per config type, the
                      ids the client cache also holds), group `fields` (per
                      config type, the register its records were written
                      with), group `names` (the revision whose name tables
                      the records use, for a `names = revision` world),
                      group `inputs` (every file
                      the build read, for the server's freshness check) and
                      one name-table
                      group per server-only namespace, `<ns> @ <ns>.pack`
                      for every `pack/<rev>/<ns>.pack` that is not an index's
                      pack file (stat, category: the names no config type
                      carries).
                      When the tree has compiled scripts (sscompile's
                      `scripts.pack` in `--scripts`, default
                      <tree>/server/scripts/build): group `scripts` (their
                      count, compiler version and debug names) here, index
                      SCRIPTS_INDEX (33) = that `scripts.pack` (one group per
                      script, the compiler's ids), and `[sources] scripts`
                      naming the directory. With none, all three are left out
                      and the server cache has no scripts: compile, then run
                      this again.
                      When the tree has `.spawn` files under SCRIPTS_DIR
                      (server/scripts/<rev>): index SPAWNS_INDEX (34) =
                      `34_mapspawns.pack` (groups `spawns` and
                      `spawn_squares`, written by the server's packer from
                      those files), and
                      `[sources] spawns` naming the directory.
  name tables         `configs/<rev>/all.<type>.compack` is listed unchanged
                      (pinned: the cache's ids). Our names
                      (`pack/<rev>/<type>.names`, and a world's own table)
                      are read through tools/name_ids.py, with the ids the
                      build gives them (rscache_nameids.h), and written to
                      two tables per type: `tables/<type>.client.names` (a
                      name the tree's table pins: a client cache holds it) and
                      `tables/<tag><type>.server.names` (every other), each
                      line `id=name`.
  routing             A record is the client's when the cache's member index
                      holds it or a table of ours pins it; every other name
                      of ours is server-only (0x01000000 + n).
  [sources]           The content root, the base cache, its profile name
                      (meta.ini rev_name), the record-block
                      directories in rank order. What a world adds is its
                      own folders (docs/PACK_REVCONFIG.md, "No root: one
                      folder per world"). rscache carries them; cachepack and
                      the server's packer read them.
  name hashes         A group whose pack line carries `hashname("...")` or
                      `hashcode(N)` has a reference-table name hash that is
                      not the hash of its name; the field goes on the group's
                      line in the revision's .pack, the grammar a tree's pack
                      line has (3rd/rscache/src/rscache_packline.h). There
                      is no `[name_hashes]` section: the loader refuses it.

  pure client         For a revconfig named for a Jagex revision (`osrs243`;
                      `--pure` for any other name), the client half is that
                      revision's cache and nothing else (docs/PACK_REVCONFIG.md,
                      "A labelled revision matches its cache exactly"): every
                      client table and pack file is held to the base cache's
                      inventory, and index 24 is the cache's own gameval groups
                      the tree states (gamevals/<rev>/<name>.bin; each stated
                      name must be the tree's name for that id, its kind
                      stripped). A record id the base does not hold stays in
                      the server's tables, pinned where it was. The packers
                      take a type's client records from exactly what its client
                      tables name, each from the config file beside its table.

  world               `--world-client <root>` (configs/torirs, marked
                      .revision): a world over the revision's cache. Its own
                      records are named by `<root>/<type>.names` beside the
                      files that state them, after the revision's table on the
                      line; a record it states in place of the cache's is
                      except()ed from the revision's table. Its own files are
                      `<kind>/<world>/<name>`, and the group of that name gets
                      `file("<world>/<name>")`. `--server-configs <root>`: a
                      world root whose records this layout's SERVER needs.

Anything the format cannot express stops the run with the file and line.
"""

import argparse
import configparser
import os
import re
import sys

# cachepack's CP_Type.gameval_archive and CP_Asset.gameval_archive for the
# dat2 OldSchool revisions: which gameval group names which namespace.
# Archive 10 (dbtable) and 14 (interfaces) are nested, so cachepack carries
# them as raw bytes like the archives no namespace claims.
GAMEVAL_TYPES = {
    0: "obj", 1: "npc", 2: "inv", 3: "varp", 4: "varbit", 6: "loc", 7: "seq",
    8: "spotanim", 9: "dbrow", 15: "varc",
}
GAMEVAL_ASSETS = {12: "8_sprites"}

PACK_FILE = re.compile(r"^(\d+)_([A-Za-z0-9_]+)\.pack$")
# `pack/<rev>/<ns>.pack`: a server-only namespace's `id=name` table (stat, category).
NAME_PACK = re.compile(r"^([A-Za-z][A-Za-z0-9_]*)\.pack$")
# Index 2's generated pack file: the config groups with their tables. The
# source list, `2_configs.pack`, is the revision's (as the unpack writes it).
CONFIGS_CLIENT_PACK = "2_configs.client.pack"

# The server cache's server-only index. Not a number Jagex's client uses
# (osrs243 stops at 24), and at most 36: rscache's dat2 reader holds tables
# 0..36.
SERVER_INDEX = 32
# Its fixed groups; the server's packer (src/torirspack) supplies their bytes
# and finds them by name (the index stores name hashes). `names` is the
# revision whose name tables the records use (empty: the tree's), `inputs`
# every file the build read (src/torirspack/torirspack_format.h).
SERVER_GROUPS = ["stamp", "client_ids", "fields", "names", "inputs"]
# Added after them when the tree has compiled scripts.
SCRIPTS_GROUP = "scripts"
# The server cache's scripts index: the pack file sscompile writes beside its
# blobs (src/serverscript/ssc_build.h). Server only, like SERVER_INDEX.
SCRIPTS_INDEX = 33
SCRIPTS_PACK = "scripts.pack"
# The server cache's map spawns (src/torirsserver/torirs_mapspawns.h): built by
# the server's packer from the `.spawn` files under the revision's scripts
# folder (SCRIPTS_DIR, relative to the content root; then a world's own
# folders), what the server's text loader reads. Server only.
SPAWNS_INDEX = 34
# The official scripts, spawns and server sections of a revision: its folder
# under server/scripts/ (docs/PACK_REVCONFIG.md, "Nothing inherits"), as its
# records are configs/<rev>/.
SCRIPTS_DIR = "server/scripts/%s"
SPAWNS_GROUPS = ["spawns", "spawn_squares"]
# A revision's `[sources] ids` file, in pack/<rev>/, and the
# server-only group it fills (src/torirspack/torirspack_format.h).
ENGINE_IDS_GROUP = "engine_ids"
# Indexes whose pack file in pack/<rev>/ is this generator's, never a source.
GENERATED_INDEXES = {24, SERVER_INDEX, SCRIPTS_INDEX, SPAWNS_INDEX}
FILE_FIELD = re.compile(r'\s*file\("[^"]*"\)')
HASH_ATTR = re.compile(r'^(hashcode\((-?\d+)\)|hashname\("((?:[^"\\]|\\.)*)"\))(\s*//.*)?$')


class Gap(Exception):
    """Something today's tree does that the pack revconfig cannot say."""


IDS_SECTION = ("[ids]\n"
               "; The content types whose ids this pack writes four bytes wide\n"
               "; (docs/PACK_REVCONFIG.md, \"Wide ids on the client\"): `none`, or a set\n"
               "; in RSCACHE_WIDE_* order. Always stated.\n"
               "wide = none\n")


def strip_comment(line):
    s = line.strip()
    if s.startswith("//") or s.startswith("#"):
        return ""
    return s


def name_ok(name):
    return bool(name) and not any(c.isspace() or c in "=@;" for c in name) \
        and not name.startswith("#") and not name.startswith("//")


def read_lines(path):
    with open(path, "r", encoding="latin-1") as f:
        return f.read().split("\n")


def read_id_table(path, what):
    """[(id, name, line)] of an `id=name` file: a pack, compack or ledger."""
    out = []
    for n, raw in enumerate(read_lines(path), 1):
        s = strip_comment(raw)
        if not s:
            continue
        if "=" not in s:
            raise Gap("%s:%d: %s line without an id: %r" % (path, n, what, s))
        key, value = s.split("=", 1)
        key = key.strip()
        if not key.isdigit():
            raise Gap("%s:%d: %s line whose key is not an id: %r" % (path, n, what, s))
        out.append((int(key), value.strip(), n))
    return out


def read_names(path):
    """The names of a membership file (`<type>.client`)."""
    out = set()
    if not os.path.isfile(path):
        return out
    for raw in read_lines(path):
        s = strip_comment(raw)
        if s:
            out.add(s.split()[0])
    return out


def split_pack_value(path, n, value, with_file=False):
    """`name [hashcode(N)|hashname("...")] [file("...")]` -> (name, hash
    attribute or None), and with `with_file` the `file("...")` path or None
    (where the group's bytes are: `<asset>/<rev>/...`, the first-seen layout,
    docs/PACK_REVCONFIG.md)."""
    file_ = None
    # A trailing `// comment` follows every field.
    value = re.sub(r'\s+//.*$', '', value)
    m = re.search(r'\s*file\("([^"]*)"\)\s*$', value)
    if m:
        file_ = m.group(1)
        value = value[:m.start()]
    parts = value.split(None, 1)
    name = parts[0] if parts else ""
    attr = parts[1].strip() if len(parts) > 1 else None
    if attr is not None and attr.startswith("//"):
        attr = None  # a trailing comment
    if not name_ok(name):
        raise Gap("%s:%d: group name %r cannot be a pack revconfig name "
                  "(no spaces, `=`, `@` or `;`)" % (path, n, name))
    if attr is not None and not HASH_ATTR.match(attr):
        raise Gap("%s:%d: %r after the name is not a hashcode()/hashname() the "
                  "generator knows" % (path, n, attr))
    if with_file:
        return name, attr, file_
    return name, attr


def has_spawns(content, spawns_dir):
    """Is there a `.spawn` file under `spawns_dir` (the revision's
    SCRIPTS_DIR)? (Its files only: the grammar is the server's,
    src/torirsserver/torirs_spawn_text.h.)"""
    # Links followed: a content tree may be a copy whose folders are directory
    # links, with every .spawn behind one -- unfollowed, its pack revconfig
    # lost its map spawns index.
    for _, _, names in os.walk(os.path.join(content, spawns_dir), followlinks=True):
        if any(n.endswith(".spawn") for n in names):
            return True
    return False


def rel(path, start):
    return os.path.relpath(path, start).replace(os.sep, "/")


LABELLED = re.compile(r"^osrs\d+$")


def is_labelled(name):
    """A pack revconfig named for a Jagex revision (`osrs243`), not a world."""
    return bool(LABELLED.match(name))


def base_inventory(base, content):
    """{index: {group id: set(file ids)}} of the base cache's reference tables.

    The pure client's yardstick. `base` is resolved as given, then against the
    content root (meta.ini's [source] dir is often relative)."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from pack_cache_compare import Dat2, reference_table, split
    cands = [base] if os.path.isabs(base) else [base, os.path.join(content, base)]
    for cand in cands:
        if os.path.isfile(os.path.join(cand, "main_file_cache.dat2")):
            break
    else:
        raise Gap("--pure: the base cache %s has no main_file_cache.dat2 (pass --base)" % base)
    dat = Dat2(cand)
    out = {}
    for index in dat.indexes():
        if index == 255:
            continue
        stored = dat.read(255, index)
        if stored is None:
            continue
        table, (_, _, flags) = reference_table(split(stored)[0])
        out[index] = {g: set(children) for g, (_, children) in table.items()}
        out.setdefault("named", set())
        if flags & 1:
            out["named"].add(index)
    return out


def name_tables(content, roots):
    """{type: [(path, rows)]} of the `<type>.names` tables in each root: a
    world's own name tables, beside the files that state its records. `rows`
    is [(id, name, pinned)], read with the tree's tables by the one reader
    (tools/name_ids.py, rscache_nameids.h's RSCache_NameIdsLoadWorld): a pin
    is a record the world's client ships; an unpinned name is the world's own
    server-only record, its id from the band after every tree name."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    out = {}
    for root in roots:
        top = os.path.join(content, root)
        for f in sorted(os.listdir(top)) if os.path.isdir(top) else []:
            if not f.endswith(".names"):
                continue
            ty = f[:-len(".names")]
            path = os.path.join(top, f)
            try:
                rows = [(i, nm, pinned) for nm, i, pinned, table
                        in name_ids.name_ids(content, ty, repeats=True, world=path)
                        if table == name_ids.WORLD]
            except ValueError as e:
                raise Gap(str(e))
            for _i, name, _p in rows:
                if not name_ok(name):
                    raise Gap("%s: %r is not a name" % (path, name))
            out.setdefault(ty, []).append((path, rows))
    return out


def table_names(rows, pinned=None):
    """The names of a name_tables() entry's rows: all, or only the pinned
    (`pinned` True) or only the server-only (`pinned` False)."""
    return {nm for _i, nm, p in rows if pinned is None or p == pinned}


# The revision's list of client keys its server sections still state.
CLIENT_KEYS = "server_client_keys.txt"

# The kind folder each asset index's files sit in, under the content root.
# The map index, and a map square's group name (m<x>_<z>).
MAPS_INDEX = 5
MAP_SQUARE = re.compile(r"^m(\d+)_(\d+)$")
WORLD_KIND_DIRS = {0: "animsets", 1: "framemaps", 3: "interfaces", 4: "synth", 5: "maps",
                   6: "songs", 7: "models", 8: "sprites", 9: "textures", 10: "binary",
                   12: "scripts", 14: "samples", 15: "patches",
                   # A world's own index of a cache table it adds rows to
                   # (tools/gen_dbindex.py writes dbindex/<world>/).
                   21: "dbindex"}
# worldmap/geography/<world>/: placed by world_asset_files on its own (the
# folder nests one level deeper than WORLD_KIND_DIRS's).
WORLDMAP_GEOGRAPHY_INDEX = 18


def world_asset_files(content, world, out=None):
    """{index: {group name: world}} of a world's own asset files:
    `<kind>/<world>/<name>` (a folder, or a file with its kind's extension),
    added to `out` (a later world's file of the same group is the one used).
    A `<world>/` folder under any other top-level folder is an error: nothing
    a world states is left out silently."""
    out = {} if out is None else out
    kinds = {d: i for i, d in WORLD_KIND_DIRS.items()}
    for top in sorted(os.listdir(content)):
        folder = os.path.join(content, top, world)
        if top in ("configs", "pack", "server") or not os.path.isdir(folder):
            continue
        if top not in kinds:
            raise Gap("%s/%s/: a world asset folder of a kind the generator does not "
                      "place (WORLD_KIND_DIRS)" % (top, world))
        for entry in sorted(os.listdir(folder)):
            if entry.startswith("."):
                continue
            out.setdefault(kinds[top], {})[
                entry if os.path.isdir(os.path.join(folder, entry)) else entry.split(".", 1)[0]] = world
    # The world map's geography a world regenerated from its edited squares
    # (tools/worldmap_regen.py): worldmap/geography/<world>/, one folder deeper
    # than the kinds above, each file one group of index 18 by its name.
    folder = os.path.join(content, "worldmap", "geography", world)
    if os.path.isdir(folder):
        for entry in sorted(os.listdir(folder)):
            if entry.startswith("."):
                continue
            out.setdefault(WORLDMAP_GEOGRAPHY_INDEX, {})[
                entry if os.path.isdir(os.path.join(folder, entry)) else entry.split(".", 1)[0]] = world
    return out


def world_pack_lines(content, world, pack_file):
    """[(id, name, file, line)] of a world's own lines for one index's pack
    file, `configs/<world>/<pack file>`: groups the cache does not have, or one
    of its groups stated again with the world's file (docs/PACK_REVCONFIG.md,
    "The extras world: torirs_extras"). Each line names its file,
    `file("<world>/<file>")`: the group's own name, or another group's file
    when two groups are the same bytes."""
    path = os.path.join(content, "configs", world, pack_file)
    out = []
    if not os.path.isfile(path):
        return out
    for gid, value, n in read_id_table(path, "pack"):
        name, _, rest = value.partition(" ")
        m = re.match(r'^file\("%s/([^"/]+)"\)$' % re.escape(world), rest.strip())
        if not name_ok(name) or not m:
            raise Gap('%s:%d: a world pack line is `<id> = <name> file("%s/<file>")`'
                      % (path, n, world))
        out.append((gid, name, m.group(1), n))
    return out


def server_revconfig_text(out_name, wire, client_revconfig):
    """`server_revconfig_<name>.ini`: the server's rules for this revision,
    with today's values (src/torirsserver/torirs_server_revconfig.h). The wire
    is what the package's `--rev` says; the [logout] clocks are the ones the
    server reads today from the client's revconfig, `client_revconfig`
    (ToriRSServer_LogoutClocksLoad); the login CRC check is off."""
    logout = []
    if client_revconfig and os.path.isfile(client_revconfig):
        section = None
        for raw in read_lines(client_revconfig):
            line = raw.split(";", 1)[0].strip()
            if line.startswith("[") and line.endswith("]"):
                section = line[1:-1].strip()
            elif section == "logout" and "=" in line:
                key, value = (s.strip() for s in line.split("=", 1))
                if key not in ("no_connection_ticks", "no_response_ticks"):
                    raise Gap("%s: [logout] %s is not a key the server reads"
                              % (client_revconfig, key))
                logout.append("%s = %s" % (key, value))
    where = rel(client_revconfig, REPO) if client_revconfig else "nothing"
    return ("; The %s server revconfig: the rules the game server runs this revision\n"
            "; with (docs/PACK_REVCONFIG.md, \"The three revconfigs\";\n"
            "; src/torirsserver/torirs_server_revconfig.h). Generated by\n"
            "; tools/pack_revconfig_init.py with today's values; the server reads it\n"
            "; when TORIRSSERVER_SERVER_REVCONFIG names it.\n\n"
            "[server]\n"
            "; The pack revconfig this world serves, relative to this file. The server\n"
            "; refuses a server cache whose stamp was built from another.\n"
            "pack_revconfig = pack_revconfig_%s.ini\n"
            "; The bytes the world writes and the login block it reads (--rev).\n"
            "wire = %s\n\n"
            "[logout]\n"
            "; Game ticks, from %s.%s\n"
            "%s\n"
            "[login]\n"
            "; 1: a login whose reference-table CRCs are not the served client cache's\n"
            "; is answered \"game updated\". Off: a client running from a local cache has\n"
            "; no JS5 to update from, and a mismatch would lock it out.\n"
            "check_crcs = 0\n"
            % (out_name, out_name, wire, where,
               "" if logout else " It states none:\n; the server runs LostCity's.",
               "".join(l + "\n" for l in logout)))


REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def world_records(content, roots):
    """{type: set(record name)} of the `[name]` blocks a world's own client roots
    state (`configs/torirs/<anything>.<type>`), read from the files as they are."""
    out = {}
    for root in roots:
        top = os.path.join(content, root)
        if not os.path.isdir(top):
            raise Gap("--world-client %s: no such folder under the content tree" % root)
        if not os.path.isfile(os.path.join(top, ".revision")):
            raise Gap("--world-client %s: no .revision marker, so every other layout's walk "
                      "reads it too" % root)
        for dirpath, _, names in os.walk(top):
            for f in sorted(names):
                ty = os.path.splitext(f)[1][1:]
                if not ty or f.startswith(".") or ty in ("compack", "md", "order", "names",
                                                         "pack", "tsv", "txt"):
                    continue
                # cachepack reads a world's records only from files directly in
                # its folder (cp_pack.c, the world records): one in a subfolder
                # would pack as a server overlay, not as the world's record.
                if dirpath != top:
                    raise Gap("%s: a world's records sit directly in %s/, not in a "
                              "subfolder" % (rel(os.path.join(dirpath, f), content),
                                             root))
                for raw in read_lines(os.path.join(dirpath, f)):
                    m = re.match(r"^\[([^\]]+)\]\s*$", raw)
                    if m:
                        out.setdefault(ty, set()).add(m.group(1))
    return out


def generate(content, out_name, base, force=False, scripts=None,
             wire=None, client_revconfig=None, pure=False,
             inventory=None, check=False, world_roots=None, server_roots=None, wide="none"):
    """The tree's own revconfig, from the tree as it is. A revision filed into
    the shared folders (pack/<rev>/meta.ini) is generate_revision's.

    `pure`: hold the client half to the base cache (module doc, "pure
    client"); `inventory` stands in for reading the base (tests)."""
    content = os.path.abspath(content)
    out_dir = os.path.join(content, "pack", out_name)
    revconfig = os.path.join(out_dir, "pack_revconfig_%s.ini" % out_name)
    if os.path.exists(revconfig) and not force and not check:
        raise SystemExit("pack_revconfig_init: %s exists (--force to rewrite)" % revconfig)

    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    revision = ini.get("cache", "revision", fallback=None)
    epoch = ini.get("cache", "epoch", fallback="2")
    if revision is None:
        raise Gap("%s: no [cache] revision" % os.path.join(content, "meta.ini"))
    if epoch != "2":
        raise Gap("meta.ini: epoch %s: the pack revconfig is dat2 only" % epoch)
    if base is None:
        base = ini.get("source", "dir", fallback=None)
    rev_name = ini.get("cache", "rev_name", fallback=None)
    if not rev_name:
        raise Gap("%s: no [cache] rev_name: the tree's source folder is pack/<rev_name>/"
                  % os.path.join(content, "meta.ini"))
    # The revision's own folder: its source pack files and name tables (the
    # module doc). The revision's own layout is written beside them.
    pack_dir = os.path.join(content, "pack", rev_name)
    own = os.path.normpath(out_dir) == os.path.normpath(pack_dir)

    if pure and inventory is None:
        if base is None:
            raise Gap("--pure needs the base cache (--base, or meta.ini [source] dir)")
        inventory = base_inventory(base, content)
    # A world over a revision's cache (`--world-client <root>`): its own
    # records, named by `<root>/<type>.names` beside their bodies, and its own
    # files, `<kind>/<world>/<name>`, for groups the revision's cache has.
    world_roots = list(world_roots or [])
    server_roots = list(server_roots or [])
    if world_roots and not pure:
        raise Gap("--world-client: a world stands on a revision's cache (--pure)")
    # Several roots (torirs_extras: configs/torirs, then configs/torirs_extras):
    # the records and files of each, the last's over the earlier's. The server
    # and every reader take ONE table per namespace from a world
    # (RSCache_NameIdsLoadWorld), so the world's tables are its own folder's,
    # the last root's, and each states every name of the earlier roots' too:
    # kept in step by hand, and held to it here.
    world_names = [os.path.basename(os.path.normpath(r)) for r in world_roots]
    world = world_records(content, world_roots) if world_roots else {}
    world_tables = name_tables(content, world_roots[-1:])
    for root in world_roots[:-1]:
        for ty, entries in sorted(name_tables(content, [root]).items()):
            stated = {nm: (i, p) for _, rows_ in world_tables.get(ty, []) for i, nm, p in rows_}
            for path, rows_ in entries:
                for i, nm, p in rows_:
                    if nm not in stated or (p and stated[nm] != (i, p)) or stated[nm][1] != p:
                        raise Gap("%s: %s is not stated the same in %s/%s.names, the world's "
                                  "own table, which restates every earlier root's names"
                                  % (rel(path, content), nm, world_roots[-1], ty))
    server_world_tables = name_tables(content, server_roots)
    for ty, blocks in sorted(world.items()):
        # The world's client records: its pins. A server-only name of the
        # world's may be stated under its server folder instead.
        named = set().union(*[table_names(r, True) for _, r in world_tables.get(ty, [])]) \
            if ty in world_tables else set()
        listed = set().union(*[table_names(r) for _, r in world_tables.get(ty, [])]) \
            if ty in world_tables else set()
        if blocks - listed:
            raise Gap("--world-client: %s record(s) no %s.names of the world names: %s"
                      % (ty, ty, " ".join(sorted(blocks - listed)[:8])))
        if named - blocks:
            raise Gap("--world-client: %s.names names record(s) no file of the world states: %s"
                      % (ty, " ".join(sorted(named - blocks)[:8])))
    world_files = {}
    for w in world_names:
        world_asset_files(content, w, world_files)
    world_used = set()
    # The revision a world stands on: its cache's own statements (gamevals,
    # the exact-packing statements) are filed under that revision's name.
    rev_dir = rev_name if world_roots and rev_name else out_name
    candidates = []     # what the base cache lacks (kept for the run's own count)
    files = {}          # relative path under out_dir -> text
    client_packs = {}   # index -> pack basename
    server_packs = {}
    stats = {"groups": 0, "types": 0, "tables": 0, "split_ledgers": 0,
             "hashes": 0, "client_alloc": 0, "server_alloc": 0, "restated": 0,
             "name_tables": 0, "scripts": None, "spawns": None}

    # ---- every index the revision has a source pack file for ------------
    src_rel = rel(pack_dir, content)
    index_packs = {}
    for f in sorted(os.listdir(pack_dir)) if os.path.isdir(pack_dir) else []:
        m = PACK_FILE.match(f)
        if m and int(m.group(1)) not in GENERATED_INDEXES:
            index = int(m.group(1))
            if index in index_packs:
                raise Gap("%s/%s and %s/%s both list index %d"
                          % (src_rel, index_packs[index], src_rel, f, index))
            index_packs[index] = f
    if 2 not in index_packs:
        raise Gap("%s/: no 2_*.pack: the config groups are not named" % src_rel)

    header = ("; Generated by tools/pack_revconfig_init.py from " + src_rel + "/%s.\n"
              "; Today's groups as they are; regenerate rather than edit.\n\n")

    for index, f in sorted(index_packs.items()):
        path = os.path.join(pack_dir, f)
        lines = []
        if index == 2:
            server_lines = []
            for gid, value, n in read_id_table(path, "pack"):
                name, attr = split_pack_value(path, n, value)
                if attr:
                    raise Gap("%s:%d: a config group with a name hash" % (path, n))
                stats["groups"] += 1
                compack = os.path.join(content, "configs", rev_name, "all.%s.compack" % name)
                if pure and gid not in inventory.get(2, {}):
                    candidates.append("group 2 %d %s" % (gid, name))
                    if not os.path.isfile(compack):
                        continue
                if not os.path.isfile(compack):
                    # A group no decoder claims: carried as raw bytes.
                    lines.append("%d = %s" % (gid, name))
                    continue
                client_tables, server_tables = type_tables(content, out_dir, name, files, stats)
                if pure:
                    client_tables, server_tables = pure_tables(
                        content, out_dir, name, client_tables, server_tables,
                        inventory.get(2, {}).get(gid, set()), files, candidates)
                if name in world_tables and not client_tables:
                    raise Gap("%s: the world names %s records, and the revision has no %s "
                              "group to place them in" % (world_tables[name][0][0], name, name))
                if name in world_tables and client_tables:
                    # The world's own tables follow the revision's, and the
                    # revision's line gives up (except) each record the world
                    # states whole in place of the cache's.
                    first = client_tables[0]
                    text = files.get(first)
                    rows = read_id_table(os.path.normpath(os.path.join(out_dir, first)),
                                         "table") if text is None else [
                        (int(k), v.strip(), n) for n, (k, _, v) in enumerate(
                            (l.partition("=") for l in text.split("\n")
                             if l.strip() and not l.lstrip().startswith(";")), 1)]
                    base_names = {nm.split("//")[0].strip() for _, nm, _ in rows}
                    mine = set()
                    world_client = []
                    for path, rows_ in world_tables[name]:
                        mine |= table_names(rows_, True)
                        if not table_names(rows_, False):
                            # Pins only: the world's table is the client's table.
                            world_client.append(rel(path, out_dir))
                            continue
                        # A table with the world's server-only names: its pins
                        # and its server-only names, each stated with its id
                        # (the band's, after every tree name).
                        tag = os.path.basename(os.path.dirname(path))
                        pins = [(i, nm) for i, nm, p in rows_ if p]
                        theirs = [(i, nm) for i, nm, p in rows_ if not p]
                        if pins:
                            t = "tables/%s.%s.client.names" % (tag, name)
                            files[t] = ("; The pins of %s: the world's client records.\n"
                                        % rel(path, content)
                                        + "".join("%d=%s\n" % (i, nm) for i, nm in pins))
                            world_client.append(t)
                        t = "tables/%s.%s.server.names" % (tag, name)
                        files[t] = ("; The world's own server-only names in %s, with the ids "
                                    "the build gives them (tools/name_ids.py).\n"
                                    % rel(path, content)
                                    + "".join("%d=%s\n" % (i, nm) for i, nm in theirs))
                        server_tables = server_tables + [t]
                    client_tables = ([first + "".join(' except("%s")' % n
                                                      for n in sorted(mine & base_names))]
                                     + client_tables[1:] + world_client)
                for path, rows_ in server_world_tables.get(name, []):
                    names_ = table_names(rows_)
                    # The revision keeps its own record of a name the world
                    # replaces: the world's table gives it up here.
                    first = (client_tables or server_tables)[0].split()[0]
                    text = files.get(first)
                    rows = read_id_table(os.path.normpath(os.path.join(out_dir, first)),
                                         "table") if text is None else [
                        (int(k), v.strip(), n) for n, (k, _, v) in enumerate(
                            (l.partition("=") for l in text.split("\n")
                             if l.strip() and not l.lstrip().startswith(";")), 1)]
                    theirs = {nm.split("//")[0].strip() for _, nm, _ in rows} & names_
                    server_tables = server_tables + [rel(path, out_dir) + "".join(
                        ' except("%s")' % n for n in sorted(theirs))]
                    if not client_tables:
                        # The base has no such group: the type is the server's.
                        server_lines.append("%d = %s @ %s" % (
                            gid, name, " ".join(server_tables)))
                        stats["types"] += 1
                        continue
                stats["types"] += 1
                lines.append("%d = %s @ %s" % (gid, name, " ".join(client_tables)))
                server_lines.append("%d = %s @ %s" % (
                    gid, name, " ".join(client_tables + server_tables)))
            base_name = os.path.splitext(f)[0]
            files[CONFIGS_CLIENT_PACK] = header % f + "\n".join(lines) + "\n"
            files[base_name + ".server.pack"] = (header % f + "; The server's cache: every "
                                                 "type, every table.\n\n"
                                                 + "\n".join(server_lines) + "\n")
            client_packs[index] = CONFIGS_CLIENT_PACK
            server_packs[index] = base_name + ".server.pack"
            continue
        if pure and index not in inventory:
            if own:
                raise Gap("%s/%s: index %d is not in the base cache, and a pure layout's "
                          "source pack files are the cache's" % (src_rel, f, index))
            for gid, value, n in read_id_table(path, "pack"):
                candidates.append("group %d %d %s" % (index, gid, split_pack_value(
                    path, n, value)[0]))
            continue
        for gid, value, n in read_id_table(path, "pack"):
            name, attr, file_ = split_pack_value(path, n, value, with_file=True)
            if pure and gid not in inventory[index]:
                if own:
                    raise Gap("%s/%s:%d: group %d is not in the base cache, and a pure "
                              "layout's source pack files are the cache's"
                              % (src_rel, f, n, gid))
                candidates.append("group %d %d %s" % (index, gid, name))
                continue
            stats["groups"] += 1
            # The fields after the name, as a tree's pack line has them
            # (3rd/rscache/src/rscache_packline.h): the name hash the tree's
            # line states, then, for a redirect, where its files are. The
            # name stays the tree's: scripts and the name hash know it by that.
            fields = ""
            if attr:
                fields += " " + HASH_ATTR.match(attr).group(1)
                stats["hashes"] += 1
            if name in world_files.get(index, {}):
                # The world's own file for a group the cache has.
                fields += ' file("%s/%s")' % (world_files[index][name], name)
                world_used.add((index, name))
            elif file_:
                # Where the revision's line says the bytes are: the folder of
                # the cache they were first seen in (`osrs1/`, `osrs243/`).
                fields += ' file("%s")' % file_
            lines.append("%d = %s%s" % (gid, name, fields))
        # A world's own groups (configs/<world>/<this file>): one the cache
        # lacks is added; one the cache has is the line above, which already
        # names the world's file.
        for w in world_names:
            for gid, name, file_, n in world_pack_lines(content, w, f):
                have = [l for l in lines if int(l.split("=", 1)[0]) == gid]
                if have:
                    if have[0].split("=", 1)[1].split()[0] != name or file_ != name or \
                            'file("%s/%s")' % (w, name) not in have[0]:
                        raise Gap("configs/%s/%s:%d: group %d is the cache's %s, and the "
                                  "world's line must be that group with its own file"
                                  % (w, f, n, gid, have[0].split("=", 1)[1].split()[0]))
                    continue
                if world_files.get(index, {}).get(file_) != w:
                    raise Gap("configs/%s/%s:%d: %s has no file %s/%s/%s"
                              % (w, f, n, name, WORLD_KIND_DIRS.get(index, "?"), w, file_))
                lines.append('%d = %s file("%s/%s")' % (gid, name, w, file_))
                world_used.add((index, file_))
                stats["groups"] += 1
        lines = [l for _, l in sorted(((int(l.split("=", 1)[0]), l) for l in lines),
                                      key=lambda t: t[0])]
        if index == MAPS_INDEX and world_files.get(index):
            # A map square the cache lacks, made in the world: its group is
            # numbered as the cache numbers every map group, (x << 8) | z,
            # which the editor writes too (torirs_maped.c maped_world_map_line).
            used_ids = {int(l.split("=", 1)[0]) for l in lines}
            added = []
            for name in sorted(world_files[index]):
                if (index, name) in world_used:
                    continue
                m = MAP_SQUARE.match(name)
                if not m:
                    continue
                gid = (int(m.group(1)) << 8) | int(m.group(2))
                w = world_files[index][name]
                if gid in used_ids:
                    raise Gap("maps/%s/%s: group %d is the cache's already" % (w, name, gid))
                added.append((gid, '%d = %s file("%s/%s")' % (gid, name, w, name)))
                used_ids.add(gid)
                world_used.add((index, name))
                stats["groups"] += 1
            if added:
                keyed = [(int(l.split("=", 1)[0]), l) for l in lines] + added
                lines = [l for _, l in sorted(keyed, key=lambda t: t[0])]
        client_packs[index] = f
        if own:
            # The revision's own layout lists its source file as it is: it
            # is the cache's groups (checked above), and a world file is a
            # world's.
            continue
        files[f] = header % f + "\n".join(lines) + "\n"

    # ---- index 24: the gamevals ------------------------------------------
    # A revision's unpack has a gameval index only if its cache had one.
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    gv = gameval_groups(content)
    # A raw group's bytes are the tree revision's statement, filed under it
    # (gamevals/<rev>/<name>.bin; docs/PACK_REVCONFIG.md, "First seen"); a
    # namespace's group is written from its names and has no file.
    gv_raw = raw_gameval_ids(gv)
    gv_file = {g: "%s/%s" % (name_ids.tree_rev(content), n) for g, n in gv if g in gv_raw}
    if pure:
        candidates += ["group 24 %d %s" % (g, n) for g, n in gv
                       if g not in inventory.get(24, {})]
        gv = [(g, n) for g, n in gv if g in inventory.get(24, {})]
        # The cache's own gameval groups, stated in the pool by
        # tools/pack_revision_statements.py (gamevals/<rev>/<name>.bin): Jagex's names
        # are the cache's statement, not the tree's to derive.
        for g, n in gv:
            if not os.path.isfile(os.path.join(content, "gamevals", rev_dir, n + ".bin")):
                raise Gap("gamevals/%s/%s.bin: a pure layout packs the cache's gameval "
                          "group %d from it; run tools/pack_revision_statements.py --apply"
                          % (rev_dir, n, g))
        gameval_names_check(content, rev_dir, gv)
        gv_file = {g: "%s/%s" % (rev_dir, n) for g, n in gv}
    if gv:
        files["24_gamevals.pack"] = (
            "; Generated by tools/pack_revconfig_init.py: the gameval index has no\n"
            "; pack file in the tree. A line with a file(\"<rev>/<name>\") is that\n"
            "; group's stored bytes, gamevals/<rev>/<name>.bin, raw; one without is\n"
            "; written from its namespace's names.\n\n"
            + "\n".join(("%d = %s file(\"%s\")" % (g, n, gv_file[g])) if g in gv_file
                        else "%d = %s" % (g, n) for g, n in gv) + "\n")
        client_packs[24] = "24_gamevals.pack"
        stats["groups"] += len(gv)

    # ---- the server-only index ----------------------------------------------
    if SERVER_INDEX in client_packs:
        raise Gap("%s/: the client already uses index %d, the server-only index"
                  % (src_rel, SERVER_INDEX))
    # A scripts directory named on the command line is the layout's whether or
    # not it is compiled yet: a committed revconfig must not depend on the
    # state of a build directory. Unnamed, the default is used when it exists.
    # (Until 2026-12-11 the named case tested the file too, so a fresh
    # checkout's --check called the committed layout stale, and
    # `make torirsserver-scripts`, which runs that check first, could not
    # build the scripts whose absence it was reporting.)
    scripts_named = scripts is not None
    if scripts is None:
        scripts = os.path.join(content, "server", "scripts", "build")
    scripts = os.path.abspath(scripts)
    have_scripts = scripts_named or os.path.isfile(os.path.join(scripts, SCRIPTS_PACK))
    if have_scripts and SCRIPTS_INDEX in client_packs:
        raise Gap("%s/: the client already uses index %d, the scripts index"
                  % (src_rel, SCRIPTS_INDEX))
    fixed = SERVER_GROUPS + ([SCRIPTS_GROUP] if have_scripts else [])
    server_lines = ["%d = %s" % (g, n) for g, n in enumerate(fixed)]
    # The server-only name tables: the revision's pack/<rev>/<ns>.pack.
    names_dir = pack_dir
    names = sorted(m.group(1) for m in map(NAME_PACK.match, os.listdir(names_dir)) if m) \
        if os.path.isdir(names_dir) else []
    for ns in names:
        if ns in fixed or ns == SCRIPTS_GROUP or ns in SPAWNS_GROUPS or ns == ENGINE_IDS_GROUP:
            raise Gap("%s/%s.pack: a name table named like a fixed server group"
                      % (rel(names_dir, content), ns))
        # A world's own names of a server-only table (the extras world's
        # `24=summoning`, configs/torirs_extras/stat.pack) follow the revision's.
        own_tables = [rel(os.path.join(content, "configs", w, ns + ".pack"), out_dir)
                      for w in world_names
                      if os.path.isfile(os.path.join(content, "configs", w, ns + ".pack"))]
        server_lines.append("%d = %s @ %s" % (len(server_lines), ns, " ".join(
            [rel(os.path.join(names_dir, ns + ".pack"), out_dir)] + own_tables)))
        stats["name_tables"] += 1
    server_pack = "%d_server.pack" % SERVER_INDEX
    files[server_pack] = (
        "; Generated by tools/pack_revconfig_init.py: the server cache's server-only\n"
        "; index. `stamp`, `client_ids`, `fields` (and `scripts`, when the tree has\n"
        "; compiled scripts) are written by the server's packer; each\n"
        "; `<ns> @ <file>` is a server-only name table, one file per name.\n\n"
        + "\n".join(server_lines) + "\n")
    server_packs[SERVER_INDEX] = server_pack
    if have_scripts:
        server_packs[SCRIPTS_INDEX] = rel(os.path.join(scripts, SCRIPTS_PACK), out_dir)
        stats["scripts"] = rel(scripts, out_dir)
    scripts_dir = SCRIPTS_DIR % rev_dir
    if has_spawns(content, scripts_dir):
        if SPAWNS_INDEX in client_packs:
            raise Gap("%s/: the client already uses index %d, the map spawns index"
                      % (src_rel, SPAWNS_INDEX))
        spawns_pack = "%d_mapspawns.pack" % SPAWNS_INDEX
        files[spawns_pack] = (
            "; Generated by tools/pack_revconfig_init.py: the server cache's map spawns.\n"
            "; Both groups are written by the server's packer from [sources] spawns\n"
            "; (src/torirsserver/torirs_mapspawns.h).\n\n"
            + "\n".join("%d = %s" % (g, n) for g, n in enumerate(SPAWNS_GROUPS)) + "\n")
        server_packs[SPAWNS_INDEX] = spawns_pack
        stats["spawns"] = scripts_dir

    unused = sorted((i, n) for i, ns in world_files.items() for n in ns
                    if (i, n) not in world_used)
    if unused:
        raise Gap("%s: no group of the cache, and no line of the world's own pack files, is "
                  "named so: %s" % (out_name, " ".join(
                      "%s/%s/%s" % (WORLD_KIND_DIRS[i], world_files[i][n], n)
                      for i, n in unused[:8])))

    # ---- the revconfig ----------------------------------------------------
    # `--server-configs`: a marked root (a world's own records) this layout's
    # server reads too, named rather than walked: the shared server scripts
    # use those records, so the server has them whole; a pure client does not.
    server_roots = list(server_roots or [])
    for root in server_roots:
        if not os.path.isfile(os.path.join(content, root, ".revision")):
            raise Gap("--server-configs %s: no .revision marker (an unmarked folder under "
                      "configs/ is walked already)" % root)
    # A world's own server folder (server/scripts/<world>/, marked .revision
    # so the tree's walks do not enter it): the server sections of its
    # records and its spawn rows, named after the tree's.
    world_server = []
    for w in world_names:
        cand = "server/scripts/%s" % w
        if os.path.isfile(os.path.join(content, cand, ".revision")):
            world_server.append(cand)
    roots = (["configs/%s" % rev_dir] + world_roots + server_roots + [scripts_dir] + world_server)
    out = []
    out.append("; The %s pack revconfig: what each cache this tree builds contains,\n"
               "; index by index (docs/PACK_REVCONFIG.md). Generated by\n"
               "; tools/pack_revconfig_init.py from the tree's files as they are.\n" % out_name)
    out.append("[pack]\nrevision = %s\nepoch = dat2\n" % revision)
    out.append(IDS_SECTION.replace("wide = none\n", "wide = %s\n" % wide))
    out.append("[sources]\n"
               "; The content tree and the record-block directories (first = the cache's\n"
               "; export; a later root states the SERVER section of a record, or, for a\n"
               "; world, its own records beside its own name tables). `rev` is the profile\n"
               "; the cache is read and written under. The base cache is the build's argument\n"
               "; (torirspack build --base DIR), not a path in this file. The client\n"
               "; half is what the group lines' tables name, nothing else.\n"
               "content = %s\n%s"
               "configs = %s\n%s"
               "%s%s%s"
               % (rel(content, out_dir),
                  ("rev = %s\n" % rev_name) if rev_name else "",
                  " ".join(roots),
                  ("; A world over the %s cache: that revision's statements (its sprite\n"
                   "; encodings, long script vars) are read from its own folder.\n"
                   "statements = ../%s\n" % (rev_dir, rev_dir)) if world_roots else "",
                  ("; The client keys server sections still state, the owner's open\n"
                   "; decision: the build refuses any other and any entry that is stale\n"
                   "; (docs/PACK_REVCONFIG.md, \"Server records: one record, two sections\").\n"
                   "client_keys = ../%s/%s\n" % (rev_dir, CLIENT_KEYS))
                  if pure and os.path.isfile(os.path.join(content, "pack", rev_dir, CLIENT_KEYS))
                  else "",
                  ("; sscompile's output: the scripts index's blobs and pack file.\n"
                   "scripts = %s\n" % stats["scripts"]) if have_scripts else "",
                  ("; The .spawn files under the content root the map spawns index is built\n"
                   "; from: the tree's, then each world folder's.\n"
                   "spawns = %s\n" % " ".join([stats["spawns"]] + world_server))
                  if stats["spawns"] else ""))
    out.append("[dat2_pack:client]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, client_packs[i]) for i in sorted(client_packs)))
    out.append("[dat2_pack:server]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, server_packs[i]) for i in sorted(server_packs)))
    files[os.path.basename(revconfig)] = "\n".join(out)
    # Beside it, the server's rules for the revision (phase 7). Not reached
    # from the pack revconfig, so not in the layout hash.
    if client_revconfig is None:
        client_revconfig = os.path.join(REPO, "revconfig", out_name,
                                        "client_revconfig_%s.ini" % out_name)
    files["server_revconfig_%s.ini" % out_name] = server_revconfig_text(
        out_name, wire or out_name, client_revconfig)

    stats["unchanged"] = 0
    stats["differ"] = []
    if check:
        # What a regeneration would write, against what is there: nothing is
        # written. A file of the folder no generator writes is not looked at.
        for name, text in sorted(files.items()):
            path = os.path.join(out_dir, name)
            have = None
            if os.path.isfile(path):
                with open(path, "rb") as fh:
                    have = fh.read()
            if have == text.encode("latin-1"):
                stats["unchanged"] += 1
            else:
                stats["differ"].append(name)
        stats["files"] = len(files)
        return revconfig, stats
    os.makedirs(os.path.join(out_dir, "tables"), exist_ok=True)
    for name, text in sorted(files.items()):
        path = os.path.join(out_dir, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        data = text.encode("latin-1")
        # A file whose bytes are already these is left alone, mtime and all:
        # every builder that judges a tree by its files' times
        # (tools/server_scripts_stale.py, the input manifests' mtime fast
        # path) would otherwise see a regeneration of the same revconfig, as
        # every package build with --server-cache makes, as an edit.
        if os.path.isfile(path):
            with open(path, "rb") as fh:
                if fh.read() == data:
                    stats["unchanged"] += 1
                    continue
        with open(path, "wb") as fh:
            fh.write(data)
    stats["files"] = len(files)
    return revconfig, stats


def type_tables(content, out_dir, ty, files, stats):
    """(client tables, server-only tables) of one config type, relative to
    out_dir. Writes the split ledgers into `files`."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    try:
        pack_dir = name_ids.tree_pack(content)
    except ValueError as e:
        raise Gap(str(e))
    try:
        base_compack = os.path.join(name_ids.tree_configs(content), "all.%s.compack" % ty)
    except ValueError as e:
        raise Gap(str(e))
    client = [rel(base_compack, out_dir)]
    # Our names (`pack/<rev>/<ty>.names`): ids from the
    # one rule every reader uses (tools/name_ids.py, rscache_nameids.h), so
    # the tables below state them pinned and the server's packer gives them
    # nothing of its own. A name the tree's table pins is the client's (a
    # client cache holds it); every other one is server-only.
    try:
        rows = name_ids.name_ids(content, ty, repeats=True)
    except ValueError as e:
        raise Gap(str(e))
    client_names = {nm for nm, _i, pinned, table in rows if pinned and table is None}
    ledgers = [("", os.path.join(pack_dir, "%s.names" % ty))] if any(r[3] is None for r in rows) else []
    client_lines = []
    server = []
    seen = {}
    for tag, path in ledgers:
        entries = []
        restated = 0
        for nm, i, _pinned, table in rows:
            if table is not None:
                continue
            if not name_ok(nm):
                raise Gap("%s: %r is not a pack revconfig name" % (path, nm))
            if nm in seen:
                restated += 1
                continue
            seen[nm] = (i, path)
            entries.append((i, nm))
        stats["restated"] = stats.get("restated", 0) + restated
        mine = [(i, nm) for i, nm in entries if nm in client_names]
        theirs = [(i, nm) for i, nm in entries if nm not in client_names]
        stats["client_alloc"] += len(mine)
        stats["server_alloc"] += len(theirs)
        if theirs:
            name = "tables/%s%s.server.names" % (tag, ty)
            files[name] = ("; The server-only names of %s, with the ids the build gives them "
                           "(tools/name_ids.py).\n" % rel(path, content) +
                           "".join("%d=%s\n" % (i, nm) for i, nm in theirs))
            server.append(name)
        if mine:
            stats["split_ledgers"] += 1
            client_lines.append("; from %s\n" % rel(path, content) +
                                "".join("%d=%s\n" % (i, nm) for i, nm in mine))
    if client_lines:
        name = "tables/%s.client.names" % ty
        files[name] = ("; The lines of %s's tables of ours the tree pins: ours, on the "
                       "client.\n" % ty + "".join(client_lines))
        client.append(name)
    stats["tables"] += len(client) + len(server)
    return client, server


def pure_tables(content, out_dir, ty, client, server, base_ids, files, candidates):
    """(client tables, server tables) of one type under the pure rule.

    The client keeps `configs/osrs243/all.<ty>.compack`'s lines whose id the base cache
    holds (the file itself when that is every line, else `tables/<ty>.cache.compack`).
    Its other lines (`tables/<ty>.tree.compack`) and every other client table (the
    ledgers' client lines) move to the server, pinned as they were, and each
    of their records is a candidate (a record the base cache lacks)."""
    first = os.path.normpath(os.path.join(out_dir, client[0]))
    entries = read_id_table(first, "compack")
    keep = [(i, nm) for i, nm, _ in entries if i in base_ids]
    drop = [(i, nm) for i, nm, _ in entries if i not in base_ids]
    out_client = []
    if keep:
        if drop:
            name = "tables/%s.cache.compack" % ty
            files[name] = ("; configs/osrs243/all.%s.compack's lines the base cache holds a record "
                           "for: the client's.\n" % ty +
                           "".join("%d=%s\n" % e for e in keep))
            out_client.append(name)
        else:
            out_client.append(client[0])
    moved = []
    if drop:
        name = "tables/%s.tree.compack" % ty
        files[name] = ("; configs/osrs243/all.%s.compack's lines the base cache has no record for: "
                       "the server's.\n" % ty +
                       "".join("%d=%s\n" % e for e in drop))
        moved.append(name)
        candidates += ["record %s %d %s" % (ty, i, nm) for i, nm in drop]
    for table in client[1:]:
        moved.append(table)
        path = os.path.normpath(os.path.join(out_dir, table))
        text = files.get(table)
        rows = read_id_table(path, "table") if text is None else [
            (int(k), v.strip(), n) for n, (k, _, v) in enumerate(
                (l.partition("=") for l in text.split("\n")
                 if l.strip() and not l.lstrip().startswith(";")), 1)]
        candidates += ["record %s %d %s" % (ty, i, nm) for i, nm, _ in rows]
    # The caller lists the server's as client + server, as the server pack always has.
    return out_client, moved + server


# The gameval groups whose names the tree also holds, as the name table of
# the config type its ids are (the kind a var's tree name carries is stripped).
# Sprites (12) and the nested dbtable (10) and interface (14) groups are not
# checked: the cache's names there are a spelling the tree does not keep
# (`icon_...,60`), or a structure, not a name per id.
GAMEVAL_CHECKED = {3: ("varp", "varp_"), 4: ("varbit", "varbit_"), 15: ("varc", "varc_"),
                   7: ("seq", ""), 8: ("spotanim", ""), 9: ("dbrow", "")}


def gameval_names_check(content, out_name, gv):
    """Every name a stated gameval group gives an id is the tree's name for
    that id, its kind stripped; else a Gap naming both spellings. Needs no base
    cache: the stated groups are files of the tree."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from pack_cache_compare import container_body, split
    from pack_client_records_compare import split_files
    wrong = []
    for g, n in gv:
        if g not in GAMEVAL_CHECKED:
            continue
        ty, kind = GAMEVAL_CHECKED[g]
        stem = os.path.join(content, "gamevals", out_name, n)
        with open(stem + ".bin", "rb") as f:
            stored = f.read()
        ids = [i for i, _, _ in read_id_table(stem + ".memberpack", "memberpack")] \
            if os.path.isfile(stem + ".memberpack") else [0]
        stated = split_files(container_body(split(stored)[0]), ids)
        table = os.path.join(content, "configs", out_name, "all.%s.compack" % ty)
        tree = {i: nm.split(" //")[0].split("\t//")[0].strip()
                for i, nm, _ in read_id_table(table, "compack")} \
            if os.path.isfile(table) else {}
        for i in sorted(stated):
            name = stated[i].decode("latin-1")
            mine = tree.get(i)
            bare = mine[len(kind):] if mine is not None and kind and mine.startswith(kind) \
                else mine
            if bare != name:
                wrong.append("%s %d: the cache names it `%s`, the tree `%s`"
                             % (ty, i, name, mine))
    if wrong:
        raise Gap("%d gameval name(s) the tree spells differently from the cache it "
                  "states (gamevals/%s/), first: %s" % (len(wrong), out_name,
                                                         "; ".join(wrong[:5])))


def raw_gameval_ids(gv):
    """The ids of gameval_groups' raw groups: those no namespace writes."""
    return {g for g, _ in gv if g not in GAMEVAL_TYPES and g not in GAMEVAL_ASSETS}


def gameval_groups(content):
    """[(group id, name)] of index 24. The raw groups (those no namespace
    writes) are indexed by the tree revision's gamevals/<rev>/gamevals.filepack:
    nothing of Jagex's sits at the top of gamevals/ (docs/PACK_REVCONFIG.md,
    "First seen")."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    out = {}
    for g, ns in GAMEVAL_TYPES.items():
        out[g] = "gameval_%s" % ns
    for g, ns in GAMEVAL_ASSETS.items():
        out[g] = "gameval_%s" % ns
    filepack = os.path.join(content, "gamevals", name_ids.tree_rev(content), "gamevals.filepack")
    if os.path.isfile(filepack):
        for gid, value, n in read_id_table(filepack, "filepack"):
            name = value.split()[0]
            if gid in out:
                raise Gap("%s:%d: gameval group %d is both raw and written from a "
                          "namespace" % (filepack, n, gid))
            if not name_ok(name):
                raise Gap("%s:%d: %r is not a pack revconfig name" % (filepack, n, name))
            out[gid] = name
    return sorted(out.items())


def dat2_name_hash(text):
    """RSCache_ArchiveNameHashDat2: Java's String.hashCode over the bytes."""
    h = 0
    for c in text.encode("latin-1"):
        # `char` is signed in hash_djb2: a byte past 0x7F adds negatively.
        h = (h * 31 + (c - 256 if c > 127 else c)) & 0xFFFFFFFF
    return h - (1 << 32) if h & 0x80000000 else h



# ---- the revision mode -------------------------------------------------------
#
# A Jagex revision other than the tree's own (docs/PACK_REVCONFIG.md, "A second
# revision: OS1"). `tools/content_assets.py` has filed its cache into the shared
# asset folders and written, under pack/<rev>/, one pack file per asset index
# (`id=name file("<path>")`), meta.ini and the map keys, and its config records
# under configs/<rev>/ (with the group list, groups.pack). Nothing else is read
# unless pack/<rev>/world.ini names it: nothing inherits.
#
# world.ini (hand-written) names the server half:
#   [sources] registers = <dir holding fields/>, relative to the content root
#             ids       = <engine ids file>, relative to pack/<rev>/
#             configs   = <dirs holding the server section of configs/<rev>'s
#                          records: server keys only>, space-separated
#             scripts   = <sscompile output dir>, relative to the content root
#   [names]   <ns> = <name table file>, relative to the content root
#   [spawns]  one .spawn file per line, relative to the content root
# and pack/<rev>/scripts.sources lists every script source the world compiles.

WORLD_INI = "world.ini"
MAP_KEYS = "5_maps.xteas.json"
SCRIPT_SOURCES = "scripts.sources"


def read_world(path):
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=True,
                                    allow_no_value=True, delimiters=("=",))
    ini.optionxform = str
    if os.path.isfile(path):
        ini.read(path)
    return ini


def generate_revision(tree, out_name, force=False, wire=None, client_revconfig=None, check=False):
    tree = os.path.abspath(tree)
    out_dir = os.path.join(tree, "pack", out_name)
    revconfig = os.path.join(out_dir, "pack_revconfig_%s.ini" % out_name)
    if os.path.exists(revconfig) and not force and not check:
        raise SystemExit("pack_revconfig_init: %s exists (--force to rewrite)" % revconfig)
    meta = os.path.join(out_dir, "meta.ini")
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(meta)
    revision = ini.get("cache", "revision", fallback=None)
    if revision is None or ini.get("cache", "epoch", fallback="2") != "2":
        raise Gap("%s: not a dat2 revision's meta.ini" % meta)
    rev_name = ini.get("cache", "rev_name", fallback=out_name)
    cfg = os.path.join(tree, "configs", out_name)
    groups = os.path.join(cfg, "groups.pack")
    if not os.path.isfile(groups):
        raise Gap("%s: no config group list (tools/content_assets.py writes it)" % groups)
    world = read_world(os.path.join(out_dir, WORLD_INI))
    src = world["sources"] if world.has_section("sources") else {}

    files = {}
    stats = {"groups": 0, "types": 0, "tables": 0, "split_ledgers": 0, "hashes": 0,
             "client_alloc": 0, "server_alloc": 0, "restated": 0, "name_tables": 0,
             "scripts": None, "spawns": None}
    header = ("; Generated by tools/pack_revconfig_init.py from %s.\n"
              "; Regenerate rather than edit.\n\n")

    client_packs = {}
    server_packs = {}
    for f in sorted(os.listdir(out_dir)):
        m = PACK_FILE.match(f)
        if m and int(m.group(1)) != 2 and int(m.group(1)) < SERVER_INDEX:
            # The cache's name hashes are on the pack file's lines
            # (`hashname("...")` / `hashcode(N)`, rscache_packline.h).
            client_packs[int(m.group(1))] = f

    # Config groups: the revision's own member indexes, whole; the server
    # section of those records (world.ini [sources] configs) is the server's only.
    lines, server_lines = [], []
    for gid, value, n in read_id_table(groups, "pack"):
        name, attr = split_pack_value(groups, n, value)
        stats["groups"] += 1
        compack = os.path.join(cfg, "all.%s.compack" % name)
        if not os.path.isfile(compack) and not os.path.isfile(
                os.path.join(cfg, "%s.bin" % name)):
            stats["absent"] = stats.get("absent", []) + [name]
            continue
        if not os.path.isfile(compack):
            # A group no decoder claims: the client's bytes only.
            lines.append("%d = %s" % (gid, name))
            continue
        stats["types"] += 1
        stats["tables"] += 1
        table = rel(compack, out_dir)
        lines.append("%d = %s @ %s" % (gid, name, table))
        server_lines.append("%d = %s @ %s" % (gid, name, table))
    rel_groups = rel(groups, tree)
    files["2_configs.pack"] = header % rel_groups + "\n".join(lines) + "\n"
    files["2_configs.server.pack"] = (header % rel_groups + "; The server's cache: every "
                                      "type, every table.\n\n" + "\n".join(server_lines) + "\n")
    client_packs[2] = "2_configs.pack"
    server_packs[2] = "2_configs.server.pack"

    # The server-only index: the fixed groups, then what world.ini names.
    scripts = src.get("scripts")
    sources = os.path.join(out_dir, SCRIPT_SOURCES)
    # Named, not found: the build compiles them after this runs.
    have_scripts = scripts is not None
    engine_ids = src.get("ids")
    fixed = SERVER_GROUPS + ([SCRIPTS_GROUP] if have_scripts else []) + \
        ([ENGINE_IDS_GROUP] if engine_ids else [])
    srv = ["%d = %s" % (g, n) for g, n in enumerate(fixed)]
    names = world["names"] if world.has_section("names") else {}
    for ns in names:
        path = os.path.join(tree, names[ns])
        if not os.path.isfile(path):
            raise Gap("%s [names] %s: no %s" % (WORLD_INI, ns, path))
        srv.append("%d = %s @ %s" % (len(srv), ns, rel(path, out_dir)))
        stats["name_tables"] += 1
    server_pack = "%d_server.pack" % SERVER_INDEX
    files[server_pack] = (
        "; Generated by tools/pack_revconfig_init.py: the server cache's server-only\n"
        "; index: the packer's fixed groups, then the name tables world.ini names.\n\n"
        + "\n".join(srv) + "\n")
    server_packs[SERVER_INDEX] = server_pack
    if have_scripts:
        server_packs[SCRIPTS_INDEX] = rel(os.path.join(tree, scripts, SCRIPTS_PACK), out_dir)
        stats["scripts"] = scripts
    spawns = list(world["spawns"]) if world.has_section("spawns") else []
    if spawns:
        files["%d_mapspawns.pack" % SPAWNS_INDEX] = (
            "; Generated by tools/pack_revconfig_init.py: the server cache's map spawns,\n"
            "; built by the server's packer from the files world.ini [spawns] names.\n\n"
            + "\n".join("%d = %s" % (g, n) for g, n in enumerate(SPAWNS_GROUPS)) + "\n")
        server_packs[SPAWNS_INDEX] = "%d_mapspawns.pack" % SPAWNS_INDEX
        stats["spawns"] = " ".join(spawns)

    roots = [rel(cfg, tree)] + (src.get("configs") or "").split()
    out = []
    out.append("; The %s pack revconfig: what each cache this revision builds contains,\n"
               "; index by index (docs/PACK_REVCONFIG.md, \"A second revision: OS1\").\n"
               "; Generated by tools/pack_revconfig_init.py from pack/%s/ (the unpack's\n"
               "; pack files and world.ini) and configs/%s/.\n" % (out_name, out_name, out_name))
    out.append("[pack]\nrevision = %s\nepoch = dat2\n" % revision)
    out.append(IDS_SECTION)
    text = ("[sources]\n"
            "; The content root (the shared asset folders: each pack file line says\n"
            "; which file is that id, `file(\"...\")`), the record-block directories\n"
            "; (first = the revision's own records; the rest, the server section of\n"
            "; those records), and the profile. The base cache is `torirspack build\n"
            "; --base` (the cache this unpacks).\n"
            "content = %s\n"
            "rev = %s\n"
            "configs = %s\n"
            "; The revision's names (pack files, member indexes, records, meta.ini) are\n"
            "; in pack/%s/ and configs/%s/, not the tree's pack/ and configs/.\n"
            "names = revision\n"
            % (rel(tree, out_dir), rev_name, " ".join(roots), rev_name, rev_name))
    if have_scripts:
        text += ("; sscompile's output (every source pack/%s/%s lists).\n"
                 "scripts = %s\n" % (out_name, SCRIPT_SOURCES, rel(os.path.join(tree, scripts), out_dir)))
    if spawns:
        text += "spawns = %s\n" % " ".join(spawns)
    if src.get("registers"):
        text += ("; The engine's field registers (fields/<type>.ini), named: the revision's\n"
                 "; records state no server key, so each takes its register default.\n"
                 "registers = %s\nserver_keys = optional\n" % rel(os.path.join(tree, src["registers"]), out_dir))
    if os.path.isfile(os.path.join(out_dir, MAP_KEYS)):
        text += "; The cache's map keys (the unpack's statement beside 5_maps.pack).\nkeys = %s\n" % MAP_KEYS
    if engine_ids:
        text += "; What the engine's built-in names mean in this world.\nids = %s\n" % engine_ids
    out.append(text)
    out.append("[dat2_pack:client]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, client_packs[i]) for i in sorted(client_packs)))
    out.append("[dat2_pack:server]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, server_packs[i]) for i in sorted(server_packs)))
    files[os.path.basename(revconfig)] = "\n".join(out)
    # Beside it, the server's rules for the revision, as for the tree's own.
    if client_revconfig is None:
        client_revconfig = os.path.join(REPO, "revconfig", out_name,
                                        "client_revconfig_%s.ini" % out_name)
    files["server_revconfig_%s.ini" % out_name] = server_revconfig_text(
        out_name, wire or out_name, client_revconfig)

    stats["unchanged"] = 0
    stats["differ"] = []
    if check:
        # What a regeneration would write, against what is committed.
        for name, body in sorted(files.items()):
            path = os.path.join(out_dir, name)
            have = None
            if os.path.isfile(path):
                with open(path, "rb") as fh:
                    have = fh.read()
            if have == body.encode("latin-1"):
                stats["unchanged"] += 1
            else:
                stats["differ"].append(name)
        stats["files"] = len(files)
        return revconfig, stats
    for name, body in sorted(files.items()):
        path = os.path.join(out_dir, name)
        data = body.encode("latin-1")
        if os.path.isfile(path):
            with open(path, "rb") as fh:
                if fh.read() == data:
                    stats["unchanged"] += 1
                    continue
        with open(path, "wb") as fh:
            fh.write(data)
    stats["files"] = len(files)
    return revconfig, stats


# ---- --unchanged-stamp: skip a regeneration whose inputs did not move ------
#
# The editor regenerates a world's pack folder before every Submit, and most
# Submits (a script body, a spawn row) change nothing it reads: 1-2 s of
# python for nothing. With --unchanged-stamp FILE the run records every file it
# opened, every folder it listed and every path it asked about, as the tree
# stood when it began; the next run with the same arguments exits at once when
# each is as recorded. The racy rule (docs/PACK_REVCONFIG.md): sizes and
# full-resolution mtimes compared for inequality, and a file whose mtime is not
# 2 s older than the recording is never trusted by them: the run regenerates.
STAMP_HEADER = "pack-revconfig-stamp 1"
RACY_NS = 2000000000


class _Reads:
    def __init__(self):
        self.files = set()
        self.dirs = set()
        self.asked = set()


def _dir_names(path):
    try:
        return "\0".join(sorted(os.listdir(path)))
    except OSError:
        return None


def _track_reads(reads):
    """Wrap open, os.listdir, os.scandir and os.path.isfile/isdir/exists."""
    import builtins
    real_open, real_listdir, real_scandir = builtins.open, os.listdir, os.scandir
    real_isfile, real_isdir, real_exists = os.path.isfile, os.path.isdir, os.path.exists

    def open_(file, mode="r", *a, **k):
        if isinstance(file, (str, bytes, os.PathLike)) and not any(c in mode for c in "wax+"):
            reads.files.add(os.path.abspath(os.fsdecode(file)))
        return real_open(file, mode, *a, **k)

    def listdir_(path="."):
        reads.dirs.add(os.path.abspath(os.fsdecode(path)))
        return real_listdir(path)

    def scandir_(path="."):
        reads.dirs.add(os.path.abspath(os.fsdecode(path)))
        return real_scandir(path)

    def asked(real):
        def f(path):
            if isinstance(path, (str, bytes, os.PathLike)):
                reads.asked.add(os.path.abspath(os.fsdecode(path)))
            return real(path)
        return f

    builtins.open, os.listdir, os.scandir = open_, listdir_, scandir_
    os.path.isfile, os.path.isdir, os.path.exists = (asked(real_isfile), asked(real_isdir),
                                                      asked(real_exists))


def _kind(path):
    return 2 if os.path.isdir(path) else 1 if os.path.isfile(path) else 0


def _stamp_text(argv, reads, began):
    lines = ["%s %d %s" % (STAMP_HEADER, began, "\x1f".join(argv))]
    for path in sorted(reads.files):
        try:
            st = os.stat(path)
            lines.append("F %d %d %s" % (st.st_size, st.st_mtime_ns, path))
        except OSError:
            lines.append("F -1 -1 %s" % path)
    for path in sorted(reads.dirs):
        names = _dir_names(path)
        lines.append("D %s %s" % ("-" if names is None else "%016x" % (hash_text(names)), path))
    for path in sorted(reads.asked):
        lines.append("E %d %s" % (_kind(path), path))
    return "\n".join(lines) + "\n"


def hash_text(text):
    h = 1469598103934665603
    for b in text.encode("utf-8", "surrogateescape"):
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def _stamp_unchanged(path, argv):
    """True when every input `path` recorded is as it was, and none was racy."""
    try:
        with open(path, encoding="utf-8", errors="surrogateescape") as fh:
            lines = fh.read().split("\n")
    except OSError:
        return False
    head = lines[0].split(" ", 3) if lines else []
    if len(head) < 4 or " ".join(head[:2]) != STAMP_HEADER or head[3] != "\x1f".join(argv):
        return False
    began = int(head[2])
    for line in lines[1:]:
        if not line:
            continue
        kind, rest = line[0], line[2:]
        if kind == "F":
            size, mtime, p = rest.split(" ", 2)
            try:
                st = os.stat(p)
            except OSError:
                if size != "-1":
                    return False
                continue
            if (str(st.st_size) != size or str(st.st_mtime_ns) != mtime
                    or int(mtime) + RACY_NS >= began):
                return False
        elif kind == "D":
            h, p = rest.split(" ", 1)
            names = _dir_names(p)
            if ("-" if names is None else "%016x" % hash_text(names)) != h:
                return False
        elif kind == "E":
            k, p = rest.split(" ", 1)
            if str(_kind(p)) != k:
                return False
        else:
            return False
    return True


def main(argv):
    """With --unchanged-stamp FILE: skip when nothing read moved (above)."""
    if "--unchanged-stamp" in argv:
        at = argv.index("--unchanged-stamp")
        if at + 1 >= len(argv):
            print("pack_revconfig_init: --unchanged-stamp needs a file", file=sys.stderr)
            return 2
        stamp = argv[at + 1]
        rest = argv[:at] + argv[at + 2:]
        if _stamp_unchanged(stamp, rest):
            print("pack_revconfig_init: nothing it reads moved since %s: left as it is" % stamp)
            return 0
        import time
        began = time.time_ns()
        reads = _Reads()
        _track_reads(reads)
        rc = generate_main(rest)
        if rc == 0:
            text = _stamp_text(rest, reads, began)
            os.makedirs(os.path.dirname(os.path.abspath(stamp)), exist_ok=True)
            with open(stamp + ".tmp", "w", encoding="utf-8", errors="surrogateescape") as fh:
                fh.write(text)
            os.replace(stamp + ".tmp", stamp)
        else:
            try:
                os.remove(stamp)
            except OSError:
                pass
        return rc
    return generate_main(argv)


def generate_main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True, help="the content tree")
    ap.add_argument("--name", help="revconfig name (default: meta.ini rev_name)")
    ap.add_argument("--base", help="the base cache directory (default: meta.ini "
                                   "[source] dir)")
    ap.add_argument("--force", action="store_true", help="rewrite an existing revconfig")
    ap.add_argument("--pure", dest="pure", action="store_true", default=None,
                    help="hold the client half to the base cache (the default for a name "
                         "like osrs243; required for a world)")
    ap.add_argument("--scripts", help="sscompile's output directory (default: "
                                      "<tree>/server/scripts/build); its scripts.pack, when "
                                      "there is one, becomes the server's scripts index")
    ap.add_argument("--wire", help="the server revconfig's [server] wire (default: the "
                                   "name, as the package's --rev)")
    ap.add_argument("--client-revconfig", help="the client revconfig whose [logout] the "
                                               "server revconfig carries (default: "
                                               "revconfig/<name>/client_revconfig_<name>.ini)")
    ap.add_argument("--world-client", action="append", default=[],
                    help="with --pure: a root under the content tree (marked .revision) "
                         "whose records are this world's own client records, over the "
                         "base cache's (repeatable; configs/torirs)")
    ap.add_argument("--server-configs", action="append", default=[],
                    help="a marked root (a world's own records, configs/torirs) this "
                         "layout's SERVER reads too; its client does not (repeatable)")
    ap.add_argument("--wide", default="none", help="the pack's [ids] wide: none, all, or "
                                                  "types in RSCACHE_WIDE_* order (loc npc ...)")
    ap.add_argument("--check", action="store_true",
                    help="write nothing: exit 1 naming every file of the folder that differs "
                         "from what this run would write (the committed layout is stale)")
    args = ap.parse_args(argv)
    name = args.name
    if not name:
        ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
        ini.read(os.path.join(args.content, "meta.ini"))
        name = ini.get("cache", "rev_name", fallback=None)
        if not name:
            print("pack_revconfig_init: meta.ini has no [cache] rev_name; give --name",
                  file=sys.stderr)
            return 2
    try:
        if os.path.isfile(os.path.join(args.content, "pack", name, "meta.ini")):
            # A revision content_assets.py filed into the pool.
            path, stats = generate_revision(args.content, name, args.force, wire=args.wire,
                                            check=args.check)
        else:
            pure = is_labelled(name) if args.pure is None else args.pure
            path, stats = generate(args.content, name, args.base, args.force, args.scripts,
                                   wire=args.wire, pure=pure,
                                   client_revconfig=args.client_revconfig, check=args.check,
                                   world_roots=args.world_client,
                                   server_roots=args.server_configs, wide=args.wide)
    except Gap as gap:
        print("pack_revconfig_init: design gap: %s" % gap, file=sys.stderr)
        return 1
    if args.check:
        if stats["differ"]:
            print("pack_revconfig_init: %s is stale: %d of its %d generated file(s) differ "
                  "from what the generator writes: %s. Regenerate it (make -C src "
                  "pack-revconfig-%s) and commit."
                  % (os.path.dirname(path), len(stats["differ"]), stats["files"],
                     " ".join(stats["differ"][:8]) + (" ..." if len(stats["differ"]) > 8 else ""),
                     name), file=sys.stderr)
            return 1
        print("%s: all %d generated file(s) as the generator writes them"
              % (os.path.dirname(path), stats["files"]))
        return 0
    print("wrote %s (%d of its %d files already held these bytes and were left alone)"
          % (path, stats["unchanged"], stats["files"]))
    print("  server revconfig: %s" % os.path.join(os.path.dirname(path),
                                                  "server_revconfig_%s.ini" % name))
    print("  %(files)d files: %(groups)d groups, %(types)d config types over %(tables)d "
          "tables (%(split_ledgers)d ledgers split by side: %(client_alloc)d client lines, "
          "%(server_alloc)d server lines; %(restated)d restated ledger lines dropped), "
          "%(hashes)d name hashes, %(name_tables)d server-only name tables" % stats)
    if stats["scripts"]:
        print("  scripts: index %d from %s/%s" % (SCRIPTS_INDEX, stats["scripts"], SCRIPTS_PACK))
    else:
        print("  scripts: none compiled (no %s in the scripts directory): the server "
              "output packs no scripts" % SCRIPTS_PACK)
    if stats.get("absent"):
        print("  config groups the profile lists and the cache does not have, left out: %s"
              % " ".join(stats["absent"]))
    if stats["spawns"]:
        print("  spawns: index %d from %s" % (SPAWNS_INDEX, stats["spawns"]))
    else:
        print("  spawns: no .spawn under the revision's %s: the server output packs no map "
              "spawns" % (SCRIPTS_DIR % "<rev>"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
