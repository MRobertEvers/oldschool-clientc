#!/usr/bin/env python3
"""Write a NEW world's or revision's pack folder: once, when it is made.

    python3 tools/pack_revconfig_init.py --content <tree> [--base <cache dir>]
        [--name osrs243] [--scripts <dir>] [--pure] [--wire <rev>]
        [--client-revconfig <ini>] [--wide <types>]

Writes `<tree>/pack/<name>/pack_revconfig_<name>.ini`, the pack files it
names and, beside them, `server_revconfig_<name>.ini`, the game server's
rules for the world with today's values (the pack revconfig it serves, the
wire, `[logout]` from revconfig/<name>/client_revconfig_<name>.ini, the login
CRC check off). Nothing outside that folder is written; the tree's own files
are only read.

The contract (docs/PACK_REVCONFIG.md): every file of pack/<world>/ is
HAND-KEPT SOURCE. This tool runs only for a folder that has no
pack_revconfig_<name>.ini yet, and refuses one that has (there is no --force,
no --check and no regenerate): after it has run, the files are the world's
own, edited by hand or by the tool or editor that makes a file the world
packs, which writes the world's line itself. Nothing derives a world's lines
from asset folders or from another world: a world's pack file may name any
world's asset file, and the folder a file is in means nothing.
tools/revconfig_new.py `new` runs it once; `new-from` copies a world's folder
and runs no generator. tools/check_world_files.py checks a folder's validity.

There is no pack/ root. The tree's own revision (meta.ini `[cache] rev_name`,
osrs243) keeps its source files in its own folder, pack/<rev>/:
`<index>_<name>.pack` for every index the cache has (index 2's,
`2_configs.pack`, is the list of config groups), the statements
(`<n>_<kind>.groups`, the sprite encodings, ...), the id tables
`<type>.pack` and the server-only name tables `<ns>.pack` (stat, category).

What it writes, and where each fact comes from:

  [dat2_pack:client]  One pack file per `pack/<rev>/<index>_<name>.pack`,
                      `id = name` per group: for the revision's own folder the
                      source file itself (left as it is); for a new world over
                      the revision, the revision's lines as they are, with
                      their name hashes and `file()` fields, in the world's
                      own file. Index 2's groups name their tables after `@`
                      in `2_configs.client.pack`, a raw group (no decoder) its
                      bytes, `file("<rev>/<name>")` (configs/<rev>/<name>.bin);
                      index 24 (gamevals) has no source pack file and gets one.
  [dat2_pack:server]  Index 2: every config type with its table. Index
                      SERVER_INDEX (32), the server-only index
                      `<n>_server.pack`: group `stamp` (the build's stamp),
                      `client_ids` (per config type, the ids the client cache
                      also holds), `fields` (per config type, the register
                      its records were written with), `names` (the revision
                      whose name tables the records use, for a `names =
                      revision` world), `inputs` (every file the build read,
                      for the server's freshness check) and one name-table
                      group per server-only namespace, `<ns> @ <ns>.pack`
                      for every `<ns>.pack` of the world's folder that is not
                      a config type's id table (stat, category).
                      The scripts: `[sources] scripts` is sscompile's output
                      folder (`--scripts`; default scripts_place()), whose
                      `scripts.pack` is index SCRIPTS_INDEX (33), with group
                      `scripts` in index 32. When the layout's folder holds a
                      spawn.packsources naming a `.spawn` file: index
                      SPAWNS_INDEX (34) = `34_mapspawns.pack` (groups `spawns`
                      and `spawn_squares`, written by the server's packer
                      from the files that list names; nothing is walked).
  [sources]           The content root, the profile name (meta.ini rev_name)
                      and the scripts folder. The base cache is the build's
                      argument, not a path in the file.
  [statements]        Every statement of the revision's cache the build
                      reads, one file per line (statements_section()).
  name hashes         A group whose pack line carries `hashname("...")` or
                      `hashcode(N)` has a reference-table name hash that is
                      not the hash of its name; the field stays on the line
                      (3rd/rscache/src/rscache_packline.h).

  pure client         For a revconfig named for a Jagex revision (`osrs243`;
                      `--pure` for any other name, as a new world is made),
                      the client half is that revision's cache and nothing
                      else (docs/PACK_REVCONFIG.md, "A labelled revision
                      matches its cache exactly"): every client table and
                      pack file is held to the base cache's inventory, and
                      index 24 is the cache's own gameval groups the tree
                      states (gamevals/<rev>/<name>.bin; each stated name must
                      be the tree's name for that id, its kind stripped).

A revision filed into the shared folders (pack/<rev>/meta.ini, osrs1) is
generate_revision's, by the same rules.

Anything the format cannot express stops the run with the file and line.
"""

import argparse
import configparser
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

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
# A world's script-var tables (`varn.pack`, `vars.pack`): ids the compiler and
# the server's text boot take from the world's folder; no cache group holds them.
SCRIPT_VAR_TABLES = ("varn", "vars")
# Index 2's client pack file: the config groups with their tables. The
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
# the server's packer from the `.spawn` files the world's spawn.packsources
# names, what the server's text loader reads. Server only.
SPAWNS_INDEX = 34
SPAWNS_GROUPS = ["spawns", "spawn_squares"]
# A revision's `[sources] ids` file, in pack/<rev>/, and the
# server-only group it fills (src/torirspack/torirspack_format.h).
ENGINE_IDS_GROUP = "engine_ids"
# Indexes whose pack file in pack/<rev>/ is this generator's, never a source.
GENERATED_INDEXES = {24, SERVER_INDEX, SCRIPTS_INDEX, SPAWNS_INDEX}
HASH_ATTR = re.compile(r'^(hashcode\((-?\d+)\)|hashname\("((?:[^"\\]|\\.)*)"\))(\s*//.*)?$')
# A revision's table statements, pack/<rev>/<n>_<kind>.groups.
GROUPS_FILE = re.compile(r"^(\d+)_([A-Za-z0-9_]+)\.groups$")
# The revision's other statements, in the order [statements] lists them.
STATEMENT_FILES = ("5_maps.xteas.json", "8_sprites.encoding", "12_clientscripts.long.vars",
                   "client.crcs")


def pack_header(world):
    """The first lines of every pack file this tool writes for `world`."""
    return ("; The %s world's own pack file: hand-kept, never derived from another\n"
            "; world's. Each line is one group; a line may name any world's file.\n"
            "; Written once by tools/pack_revconfig_init.py when the world was made.\n\n"
            % world)


def revconfig_header(world):
    """The first lines of a world's pack revconfig."""
    return ("; The %s pack revconfig: what each cache this world builds contains,\n"
            "; index by index (docs/PACK_REVCONFIG.md). Hand-kept: written once by\n"
            "; tools/pack_revconfig_init.py when the world was made.\n" % world)


def scripts_place(content, world):
    """A NEW world's `[sources] scripts`, sscompile's output folder, from the
    content root: server/scripts/build_<world>, or server/scripts/build for the
    tree's own revision (meta.ini [cache] rev_name). The one spelling of it:
    tools/revconfig_new.py and every other maker of a new world call this. An
    existing world's place is its revconfig's `[sources] scripts` line (read
    it; never spell it). PK12 replaces this body with
    content_layout.build_scripts(world) when it moves the layout."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    if world == ini.get("cache", "rev_name", fallback=None):
        return "server/scripts/build"
    return "server/scripts/build_%s" % world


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


def read_table_pins(path):
    """[(id, name, line)] of a world's id table's `id=name` lines (its bare,
    server-only lines have no id; rscache_nameids.h)."""
    out = []
    for n, raw in enumerate(read_lines(path), 1):
        s = strip_comment(raw)
        if not s or s.startswith(";"):
            continue
        s = s.split()[0]
        key, eq, value = s.partition("=")
        if eq and key.isdigit():
            out.append((int(key), value, n))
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


SPAWN_LIST = "spawn.packsources"


def listed_spawns(out_dir):
    """The `.spawn` files the layout's spawn.packsources names (hand-kept
    beside the pack files; tools/revconfig_lists.py checks it). None
    when the folder holds no list."""
    path = os.path.join(out_dir, SPAWN_LIST)
    if not os.path.isfile(path):
        return None
    import revconfig_lists  # noqa: E402  (the one reader of a pack's sources; here, so
    # tools/revconfig_new.py's plans need only this file for scripts_place)
    try:
        return revconfig_lists.read_packsources(path, (".spawn",))
    except ValueError as e:
        raise Gap(str(e))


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



def server_revconfig_text(out_name, wire, client_revconfig):
    """`server_revconfig_<name>.ini`: the server's rules for this world,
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
    return ("; The %s server revconfig: the rules the game server runs this world\n"
            "; with (docs/PACK_REVCONFIG.md, \"The three revconfigs\";\n"
            "; src/torirsserver/torirs_server_revconfig.h). Hand-kept: written once by\n"
            "; tools/pack_revconfig_init.py when the world was made; the server reads it\n"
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


def statements_section(content, out_dir, rev, rev_dir, raw_configs, configs_dir, gv_files):
    """`[statements]`: every statement of the `rev` cache the world's build
    reads, one file per line, named as the build asks for it; each value is
    the file's path from the revconfig's folder (`out_dir`), so in the
    revision's own folder a bare file name. In order:
      (a) every `<n>_<kind>.groups` of pack/<rev>/ (`rev_dir`), by n;
      (b) STATEMENT_FILES, each when pack/<rev>/ has it;
      (c) for each raw config group of the client index-2 pack
          (`raw_configs`, by id) its `<name>.memberpack` in `configs_dir`,
          when there is one;
      (d) for each index-24 line with a file("<rev>/<n>") (`gv_files`, those
          paths by id) gamevals/<rev>/<n>.memberpack, when there is one."""
    lines = []
    if os.path.isdir(rev_dir):
        for _, f in sorted((int(m.group(1)), f) for f in os.listdir(rev_dir)
                           for m in [GROUPS_FILE.match(f)] if m):
            lines.append((f, os.path.join(rev_dir, f)))
    for f in STATEMENT_FILES:
        if os.path.isfile(os.path.join(rev_dir, f)):
            lines.append((f, os.path.join(rev_dir, f)))
    for name in raw_configs:
        path = os.path.join(configs_dir, name + ".memberpack")
        if os.path.isfile(path):
            lines.append((name + ".memberpack", path))
    for f in gv_files:
        path = os.path.join(content, "gamevals", *f.split("/")) + ".memberpack"
        if os.path.isfile(path):
            lines.append((f.split("/")[-1] + ".memberpack", path))
    seen = set()
    for key, _ in lines:
        if key in seen:
            raise Gap("[statements]: two statements are named %s" % key)
        seen.add(key)
    return ("[statements]\n"
            "; Every statement of the %s cache this world's build reads, one file per\n"
            "; line, named as the build asks for it: each table's .groups, the map keys,\n"
            "; the sprite encodings, the long script vars, the client config index and\n"
            "; each raw group's .memberpack. No other statement is read.\n" % rev
            + "".join("%s = %s\n" % (key, rel(path, out_dir)) for key, path in lines))


def pack_file_fields(path):
    """[(group id, file)] of a pack file's lines that carry a `file("...")`."""
    out = []
    for gid, value, n in read_id_table(path, "pack"):
        _, _, file_ = split_pack_value(path, n, value, with_file=True)
        if file_:
            out.append((gid, file_))
    return out


def refuse_existing(revconfig):
    """A folder that has its pack revconfig is a made world's: hand-kept."""
    if os.path.exists(revconfig):
        raise SystemExit("pack_revconfig_init: %s exists: a world's pack files are hand-kept, "
                         "written once when the world is made (tools/revconfig_new.py); "
                         "nothing regenerates them" % revconfig)


def write_new(out_dir, files):
    """Write `files` ({name: text}) into `out_dir`, none of which may exist:
    every file a made world has is its own."""
    there = sorted(name for name in files if os.path.exists(os.path.join(out_dir, name)))
    if there:
        raise Gap("%s: %s exist(s) already; this tool writes a new world's files once and "
                  "never over a hand-kept one" % (out_dir, " ".join(there)))
    for name, text in sorted(files.items()):
        path = os.path.join(out_dir, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "xb") as fh:
            fh.write(text.encode("latin-1"))


REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def generate(content, out_name, base, scripts=None, wire=None, client_revconfig=None,
             pure=False, inventory=None, wide="none"):
    """A NEW world's (or the tree's own revision's) pack folder, written once:
    refused when pack/<out_name>/pack_revconfig_<out_name>.ini exists. A
    revision filed into the shared folders (pack/<rev>/meta.ini) is
    generate_revision's.

    `pure`: hold the client half to the base cache (module doc, "pure
    client"); `inventory` stands in for reading the base (tests)."""
    content = os.path.abspath(content)
    out_dir = os.path.join(content, "pack", out_name)
    revconfig = os.path.join(out_dir, "pack_revconfig_%s.ini" % out_name)
    refuse_existing(revconfig)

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
    # The revision's own folder: its source pack files, statements and name
    # tables (the module doc). A new world states the revision's lines in
    # files of its own; the revision's own layout lists its sources as they are.
    pack_dir = os.path.join(content, "pack", rev_name)
    own = os.path.normpath(out_dir) == os.path.normpath(pack_dir)

    if pure and inventory is None:
        if base is None:
            raise Gap("--pure needs the base cache (--base, or meta.ini [source] dir)")
        inventory = base_inventory(base, content)
    candidates = []     # what the base cache lacks (kept for the run's own count)
    cache_held = {}     # config type -> the record ids the base cache's group holds
    files = {}          # name in out_dir -> text
    client_packs = {}   # index -> pack basename
    server_packs = {}
    raw_configs = []    # the raw config groups' names, by id ([statements] (c))
    stats = {"groups": 0, "types": 0, "hashes": 0, "name_tables": 0,
             "scripts": None, "spawns": None}
    header = pack_header(out_name)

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

    for index, f in sorted(index_packs.items()):
        path = os.path.join(pack_dir, f)
        lines = []
        if index == 2:
            server_lines = []
            config_names = set()
            for gid, value, n in read_id_table(path, "pack"):
                name, attr = split_pack_value(path, n, value)
                if attr:
                    raise Gap("%s:%d: a config group with a name hash" % (path, n))
                stats["groups"] += 1
                if pure:
                    cache_held[name] = inventory.get(2, {}).get(gid, set())
                # The type's id table: this layout's own (pack/<name>/<type>.pack).
                table = os.path.join(out_dir, "%s.pack" % name)
                config_names.add(name)
                if pure and gid not in inventory.get(2, {}):
                    candidates.append("group 2 %d %s" % (gid, name))
                    if not os.path.isfile(table):
                        continue
                if not os.path.isfile(table):
                    # A group no decoder claims: its bytes, raw, the revision's
                    # stored group (configs/<rev>/<name>.bin).
                    if not os.path.isfile(os.path.join(content, "configs", rev_name, name + ".bin")):
                        raise Gap("%s:%d: raw config group %s has no configs/%s/%s.bin"
                                  % (path, n, name, rev_name, name))
                    lines.append('%d = %s file("%s/%s")' % (gid, name, rev_name, name))
                    raw_configs.append(name)
                    continue
                stats["types"] += 1
                # One table for both: the client takes its pinned lines, the
                # server every line (rscache_packrevconfig.h: a bare line is
                # server-only by definition).
                lines.append("%d = %s @ %s.pack" % (gid, name, name))
                server_lines.append("%d = %s @ %s.pack" % (gid, name, name))
            base_name = os.path.splitext(f)[0]
            files[CONFIGS_CLIENT_PACK] = header + "\n".join(lines) + "\n"
            files[base_name + ".server.pack"] = (header + "; The server's cache: every "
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
            # (3rd/rscache/src/rscache_packline.h): the name hash the
            # revision's line states, then where its bytes are, as it states.
            fields = ""
            if attr:
                fields += " " + HASH_ATTR.match(attr).group(1)
                stats["hashes"] += 1
            if file_:
                fields += ' file("%s")' % file_
            lines.append("%d = %s%s" % (gid, name, fields))
        client_packs[index] = f
        if own:
            # The revision's own layout lists its source file as it is: it
            # is the cache's groups (checked above).
            continue
        files[f] = header + "\n".join(lines) + "\n"

    # ---- index 24: the gamevals ------------------------------------------
    # A revision's unpack has a gameval index only if its cache had one.
    gv = gameval_groups(content)
    # A raw group's bytes are the revision's statement, filed under it
    # (gamevals/<rev>/<name>.bin; docs/PACK_REVCONFIG.md, "First seen"); a
    # namespace's group is written from its names and has no file.
    gv_raw = raw_gameval_ids(gv)
    gv_file = {g: "%s/%s" % (rev_name, n) for g, n in gv if g in gv_raw}
    if pure:
        candidates += ["group 24 %d %s" % (g, n) for g, n in gv
                       if g not in inventory.get(24, {})]
        gv = [(g, n) for g, n in gv if g in inventory.get(24, {})]
        # The cache's own gameval groups, stated in the pool by
        # tools/pack_revision_statements.py (gamevals/<rev>/<name>.bin): Jagex's names
        # are the cache's statement, not the tree's to derive.
        for g, n in gv:
            if not os.path.isfile(os.path.join(content, "gamevals", rev_name, n + ".bin")):
                raise Gap("gamevals/%s/%s.bin: a pure layout packs the cache's gameval "
                          "group %d from it; run tools/pack_revision_statements.py --apply"
                          % (rev_name, n, g))
        gameval_names_check(content, rev_name, gv, cache_held)
        gv_file = {g: "%s/%s" % (rev_name, n) for g, n in gv}
    if gv:
        files["24_gamevals.pack"] = (
            header +
            "; The gameval index. A line with a file(\"<rev>/<name>\") is that group's\n"
            "; stored bytes, gamevals/<rev>/<name>.bin, raw; one without is written\n"
            "; from its namespace's names.\n\n"
            + "\n".join(("%d = %s file(\"%s\")" % (g, n, gv_file[g])) if g in gv_file
                        else "%d = %s" % (g, n) for g, n in gv) + "\n")
        client_packs[24] = "24_gamevals.pack"
        stats["groups"] += len(gv)

    # ---- the server-only index ----------------------------------------------
    if SERVER_INDEX in client_packs:
        raise Gap("%s/: the client already uses index %d, the server-only index"
                  % (src_rel, SERVER_INDEX))
    # A scripts directory named on the command line is the layout's whether or
    # not it is compiled yet: the revconfig must not depend on the state of a
    # build directory. Unnamed, the new world's place (scripts_place) is used
    # when it holds a compiled scripts.pack.
    scripts_named = scripts is not None
    if scripts is None:
        scripts = os.path.join(content, *scripts_place(content, out_name).split("/"))
    scripts = os.path.abspath(scripts)
    have_scripts = scripts_named or os.path.isfile(os.path.join(scripts, SCRIPTS_PACK))
    if have_scripts and SCRIPTS_INDEX in client_packs:
        raise Gap("%s/: the client already uses index %d, the scripts index"
                  % (src_rel, SCRIPTS_INDEX))
    fixed = SERVER_GROUPS + ([SCRIPTS_GROUP] if have_scripts else [])
    server_lines = ["%d = %s" % (g, n) for g, n in enumerate(fixed)]
    # The server-only name tables: the layout's own `<ns>.pack` that is no
    # index's pack file and no config type's id table (stat, category). The
    # script-var tables (varn, vars) are the compiler's and the text boot's,
    # never a server group.
    names = sorted(m.group(1) for m in map(NAME_PACK.match, os.listdir(out_dir)) if m
                   and m.group(1) not in config_names and m.group(1) not in SCRIPT_VAR_TABLES) \
        if os.path.isdir(out_dir) else []
    for ns in names:
        if ns in fixed or ns == SCRIPTS_GROUP or ns in SPAWNS_GROUPS or ns == ENGINE_IDS_GROUP:
            raise Gap("%s/%s.pack: a name table named like a fixed server group"
                      % (rel(out_dir, content), ns))
        server_lines.append("%d = %s @ %s.pack" % (len(server_lines), ns, ns))
        stats["name_tables"] += 1
    server_pack = "%d_server.pack" % SERVER_INDEX
    files[server_pack] = (
        header +
        "; The server cache's server-only index. `stamp`, `client_ids`, `fields`,\n"
        "; `names`, `inputs` (and `scripts`, when the world compiles scripts) are\n"
        "; written by the server's packer; each `<ns> @ <file>` is a server-only\n"
        "; name table, one file per name.\n\n"
        + "\n".join(server_lines) + "\n")
    server_packs[SERVER_INDEX] = server_pack
    if have_scripts:
        server_packs[SCRIPTS_INDEX] = rel(os.path.join(scripts, SCRIPTS_PACK), out_dir)
        stats["scripts"] = rel(scripts, out_dir)
    if listed_spawns(out_dir):
        if SPAWNS_INDEX in client_packs:
            raise Gap("%s/: the client already uses index %d, the map spawns index"
                      % (src_rel, SPAWNS_INDEX))
        spawns_pack = "%d_mapspawns.pack" % SPAWNS_INDEX
        files[spawns_pack] = (
            header +
            "; The server cache's map spawns. Both groups are written by the server's\n"
            "; packer from the files spawn.packsources names\n"
            "; (src/torirsserver/torirs_mapspawns.h).\n\n"
            + "\n".join("%d = %s" % (g, n) for g, n in enumerate(SPAWNS_GROUPS)) + "\n")
        server_packs[SPAWNS_INDEX] = spawns_pack
        stats["spawns"] = SPAWN_LIST

    # ---- the revconfig ----------------------------------------------------
    out = [revconfig_header(out_name)]
    out.append("[pack]\nrevision = %s\nepoch = dat2\n" % revision)
    out.append(IDS_SECTION.replace("wide = none\n", "wide = %s\n" % wide))
    out.append("[sources]\n"
               "; The content tree. A build reads the files its <type>.packsources name,\n"
               "; each record stated once, whole, wherever the file is. `rev` is the\n"
               "; profile the cache is read and written under. The base cache is the\n"
               "; build's argument (torirspack build --base DIR), not a path in this file.\n"
               "; The client half is what the group lines' tables name, nothing else.\n"
               "content = %s\nrev = %s\n%s"
               % (rel(content, out_dir), rev_name,
                  ("; sscompile's output: the scripts index's blobs and pack file.\n"
                   "scripts = %s\n" % stats["scripts"]) if have_scripts else ""))
    out.append(statements_section(content, out_dir, rev_name, pack_dir, raw_configs,
                                  os.path.join(content, "configs", rev_name),
                                  [gv_file[g] for g, _ in gv if g in gv_file]))
    out.append("[dat2_pack:client]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, client_packs[i]) for i in sorted(client_packs)))
    out.append("[dat2_pack:server]\nmaster_index = 255\n" +
               "".join("%d = %s\n" % (i, server_packs[i]) for i in sorted(server_packs)))
    files[os.path.basename(revconfig)] = "\n".join(out)
    # Beside it, the server's rules for the world. Not reached from the pack
    # revconfig, so not in the layout hash.
    if client_revconfig is None:
        client_revconfig = os.path.join(REPO, "revconfig", out_name,
                                        "client_revconfig_%s.ini" % out_name)
    files["server_revconfig_%s.ini" % out_name] = server_revconfig_text(
        out_name, wire or out_name, client_revconfig)

    write_new(out_dir, files)
    stats["files"] = len(files)
    return revconfig, stats


# The gameval groups whose names the tree also holds, as the name table of
# the config type its ids are (the kind a var's tree name carries is stripped).
# Sprites (12) and the nested dbtable (10) and interface (14) groups are not
# checked: the cache's names there are a spelling the tree does not keep
# (`icon_...,60`), or a structure, not a name per id.
GAMEVAL_CHECKED = {3: ("varp", "varp_"), 4: ("varbit", "varbit_"), 15: ("varc", "varc_"),
                   7: ("seq", ""), 8: ("spotanim", ""), 9: ("dbrow", "")}


def gameval_names_check(content, out_name, gv, cache_held=None):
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
        # The revision's id table's pins (a bare line is a server-only name).
        table = os.path.join(content, "pack", out_name, "%s.pack" % ty)
        tree = {i: nm for i, nm, _ in read_table_pins(table)} if os.path.isfile(table) else {}
        for i in sorted(stated):
            # A gameval name of an id the cache holds no record of names no
            # record, and the table lists records only.
            if cache_held is not None and ty in cache_held and i not in cache_held[ty]:
                continue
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
#             scripts   = <sscompile output dir>, relative to the content root
#   [names]   <ns> = <name table file>, relative to the content root
# and pack/<rev>/script.packsources lists every script source the world
# compiles, pack/<rev>/spawn.packsources every .spawn file (a [spawns]
# section is the retired form and is refused).

WORLD_INI = "world.ini"
SCRIPT_SOURCES = "script.packsources"


def read_world(path):
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=True,
                                    allow_no_value=True, delimiters=("=",))
    ini.optionxform = str
    if os.path.isfile(path):
        ini.read(path)
    return ini


def generate_revision(tree, out_name, wire=None, client_revconfig=None):
    """A revision filed into the shared folders (pack/<rev>/meta.ini): its
    pack folder's config, server and spawn pack files and revconfigs, written
    once (refused when pack/<rev>/pack_revconfig_<rev>.ini exists). Its index
    pack files are the unpack's sources, listed as they are."""
    tree = os.path.abspath(tree)
    out_dir = os.path.join(tree, "pack", out_name)
    revconfig = os.path.join(out_dir, "pack_revconfig_%s.ini" % out_name)
    refuse_existing(revconfig)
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
    if src.get("configs") is not None:
        raise Gap("%s [sources] configs is gone: pack/%s/<type>.packsources name the "
                  "files the revision reads" % (os.path.join(out_dir, WORLD_INI), out_name))
    names_tables = set(world["names"]) if world.has_section("names") else set()

    files = {}
    stats = {"groups": 0, "types": 0, "hashes": 0, "name_tables": 0,
             "scripts": None, "spawns": None}
    header = pack_header(out_name)

    client_packs = {}
    server_packs = {}
    for f in sorted(os.listdir(out_dir)):
        m = PACK_FILE.match(f)
        if m and int(m.group(1)) != 2 and int(m.group(1)) < SERVER_INDEX:
            # The cache's name hashes are on the pack file's lines
            # (`hashname("...")` / `hashcode(N)`, rscache_packline.h).
            client_packs[int(m.group(1))] = f

    # Config groups: the revision's own member indexes, whole.
    lines, server_lines, raw_configs = [], [], []
    for gid, value, n in read_id_table(groups, "pack"):
        name, attr = split_pack_value(groups, n, value)
        stats["groups"] += 1
        # The type's id table, the revision's own (pack/<rev>/<type>.pack),
        # unless world.ini [names] names that file a server-only name table
        # (osrs1's hitsplat.pack: revision 1 has no hitmark configs).
        table = os.path.join(out_dir, "%s.pack" % name)
        if name in names_tables:
            table = os.path.join(out_dir, "%s.none" % name)
        if not os.path.isfile(table) and not os.path.isfile(
                os.path.join(cfg, "%s.bin" % name)):
            stats["absent"] = stats.get("absent", []) + [name]
            continue
        if not os.path.isfile(table):
            # A group no decoder claims: the client's bytes only, the
            # revision's stored group (configs/<rev>/<name>.bin).
            lines.append('%d = %s file("%s/%s")' % (gid, name, out_name, name))
            raw_configs.append(name)
            continue
        stats["types"] += 1
        lines.append("%d = %s @ %s.pack" % (gid, name, name))
        server_lines.append("%d = %s @ %s.pack" % (gid, name, name))
    files["2_configs.pack"] = header + "\n".join(lines) + "\n"
    files["2_configs.server.pack"] = (header + "; The server's cache: every type, every "
                                      "table.\n\n" + "\n".join(server_lines) + "\n")
    client_packs[2] = "2_configs.pack"
    server_packs[2] = "2_configs.server.pack"

    # The server-only index: the fixed groups, then what world.ini names.
    scripts = src.get("scripts")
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
        header +
        "; The server cache's server-only index: the packer's fixed groups, then\n"
        "; the name tables world.ini names.\n\n"
        + "\n".join(srv) + "\n")
    server_packs[SERVER_INDEX] = server_pack
    if have_scripts:
        server_packs[SCRIPTS_INDEX] = rel(os.path.join(tree, scripts, SCRIPTS_PACK), out_dir)
        stats["scripts"] = scripts
    if world.has_section("spawns"):
        raise Gap("%s [spawns] names spawn folders; the spawn files are the lines of pack/%s/%s "
                  "(run tools/revconfig_lists.py convert)" % (WORLD_INI, out_name, SPAWN_LIST))
    spawns = listed_spawns(out_dir) or []
    if spawns:
        files["%d_mapspawns.pack" % SPAWNS_INDEX] = (
            header +
            "; The server cache's map spawns, built by the server's packer from the\n"
            "; files spawn.packsources names.\n\n"
            + "\n".join("%d = %s" % (g, n) for g, n in enumerate(SPAWNS_GROUPS)) + "\n")
        server_packs[SPAWNS_INDEX] = "%d_mapspawns.pack" % SPAWNS_INDEX
        stats["spawns"] = SPAWN_LIST

    out = [revconfig_header(out_name)]
    out.append("[pack]\nrevision = %s\nepoch = dat2\n" % revision)
    out.append(IDS_SECTION)
    text = ("[sources]\n"
            "; The content root (the shared asset folders: each pack file line says\n"
            "; which file is that id, `file(\"...\")`; a build reads the files its\n"
            "; <type>.packsources name, each record stated once, whole), and the\n"
            "; profile. The base cache is `torirspack build\n"
            "; --base` (the cache this unpacks).\n"
            "content = %s\n"
            "rev = %s\n"
            "; The revision's names (pack files, member indexes, records, meta.ini) are\n"
            "; in pack/%s/ and configs/%s/, not the tree's pack/ and configs/.\n"
            "names = revision\n"
            % (rel(tree, out_dir), rev_name, rev_name, rev_name))
    if src.get("registers"):
        text += ("; The engine's field registers (fields/<type>.ini), named: the revision's\n"
                 "; records state no server key, so each takes its register default.\n"
                 "registers = %s\nserver_keys = optional\n" % rel(os.path.join(tree, src["registers"]), out_dir))
    if engine_ids:
        text += "; What the engine's built-in names mean in this world.\nids = %s\n" % engine_ids
    if have_scripts:
        # The revision's scripts place is world.ini's (hand-written), not
        # scripts_place(): it is a revision filed into the pool, not a world.
        text += ("; sscompile's output (every source pack/%s/%s lists).\n"
                 "scripts = %s\n" % (out_name, SCRIPT_SOURCES, rel(os.path.join(tree, scripts), out_dir)))
    out.append(text)
    # The map keys are a statement like the others: 5_maps.xteas.json, when the
    # unpack wrote it beside 5_maps.pack.
    gv_files = [f for _, f in pack_file_fields(os.path.join(out_dir, client_packs[24]))] \
        if 24 in client_packs else []
    out.append(statements_section(tree, out_dir, rev_name, out_dir, raw_configs, cfg, gv_files))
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

    write_new(out_dir, files)
    stats["files"] = len(files)
    return revconfig, stats


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True, help="the content tree")
    ap.add_argument("--name", help="the new world's or revision's name (default: meta.ini "
                                   "rev_name)")
    ap.add_argument("--base", help="the base cache directory (default: meta.ini "
                                   "[source] dir)")
    ap.add_argument("--pure", dest="pure", action="store_true", default=None,
                    help="hold the client half to the base cache (the default for a name "
                         "like osrs243; a new world is made with it)")
    ap.add_argument("--scripts", help="sscompile's output directory (default: the new "
                                      "world's place, scripts_place(): server/scripts/"
                                      "build_<name>, server/scripts/build for the tree's "
                                      "revision); its scripts.pack is the server's "
                                      "scripts index")
    ap.add_argument("--wire", help="the server revconfig's [server] wire (default: the "
                                   "name, as the package's --rev)")
    ap.add_argument("--client-revconfig", help="the client revconfig whose [logout] the "
                                               "server revconfig carries (default: "
                                               "revconfig/<name>/client_revconfig_<name>.ini)")
    ap.add_argument("--wide", default="none", help="the pack's [ids] wide: none, all, or "
                                                  "types in RSCACHE_WIDE_* order (loc npc ...)")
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
            path, stats = generate_revision(args.content, name, wire=args.wire)
        else:
            pure = is_labelled(name) if args.pure is None else args.pure
            path, stats = generate(args.content, name, args.base, args.scripts,
                                   wire=args.wire, pure=pure,
                                   client_revconfig=args.client_revconfig, wide=args.wide)
    except Gap as gap:
        print("pack_revconfig_init: design gap: %s" % gap, file=sys.stderr)
        return 1
    print("wrote %s and its %d files, once: they are the world's own from here on "
          "(hand-kept; nothing regenerates them)" % (path, stats["files"]))
    print("  server revconfig: %s" % os.path.join(os.path.dirname(path),
                                                  "server_revconfig_%s.ini" % name))
    print("  %(groups)d groups, %(types)d config types, %(hashes)d name hashes, "
          "%(name_tables)d server-only name tables" % stats)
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
        print("  spawns: no %s names a .spawn: the server output packs no map spawns"
              % SPAWN_LIST)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
