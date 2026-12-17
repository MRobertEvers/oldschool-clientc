#!/usr/bin/env python3
"""Unpack a revision's cache into the content tree's shared asset folders.

    python3 tools/content_assets.py --rev osrs1 --cache cache.osrs1 \\
        --content <tree> [--cachepack <binary>] [--force] [--check]
    python3 tools/content_assets.py --rev osrs243 --cache cache.osrs243 \\
        --content <tree> --names <tree>/pack/osrs243        # the tree's own

Assets are filed by kind and by the first Jagex revision that had their value
(docs/PACK_REVCONFIG.md, "First seen: one folder per kind, one subfolder per
revision"): `models/osrs1/` holds the models OS1's cache has, `models/osrs243/`
the ones 243 added, and every revision's pack names its groups there. The
revisions, oldest first, are REVISIONS. This command runs
`cachepack unpack --rev <rev> --assets` into a scratch directory and files
what it wrote into the tree.

WHAT "THE SAME VALUE" MEANS. The first revision that has a value gets it;
a later revision's pack line just names that file. A group's value is the
unpacked asset: the files the unpack writes for it, each by its suffix
after the group's stem and its bytes (group_value), with the file ids the
cache's reference table gives the group (packing one set of files gives one
set of ids). It is not the cache's stored bytes: 243 stores 29 interfaces,
9 sprite packs and 23 clientscripts in an encoding that differs from OS1's
(a newer interface field set, a clientscript trailer, a sprite palette
order) while unpacking to exactly OS1's files, and those files pack to
either revision's bytes, because the encoder is the revision's
(pack/<rev>/*.groups, 8_sprites.encoding).

Which unpack is compared is what keeps the rule reproducible:
  - the revision being unpacked: what this run writes for the group (a
    revision of its own puts its text through the tree's names first);
  - an earlier revision with pack/<r>/assets.manifest (one unpacked on its
    own, osrs1): its manifest, the sha256 of each file as its unpack wrote
    it. Each committed file is held to it, or to pack/<r>/assets.curated
    (text the tree authored over the unpack, CURATED TEXT below), so a hand
    edit that is not recorded stops the run rather than steering it;
  - an earlier revision without one (one that was the tree's own, whose
    folders hold curated text: component names, script locals): a fresh
    unpack of its cache (`--earlier-cache REV=CACHE`, default `cache.<rev>`
    beside tools/; or `--earlier-unpacked REV=DIR`), named by its committed
    pack folder as `--names` would.
So the answer depends on the caches, the committed pack folders and the
unpacker, never on text the tree wrote over an unpack. The unpack is not
normalised: an id or a name it writes into a file (a sprite pack.meta's
`// Sprite pack 1024`, a script's `// 25`) is part of the value, so two
groups under different ids rarely share one, and the earlier revision's
group with the same id is asked first. An encrypted map square needs no
special case: the unpack decrypts it with pack/<rev>/5_maps.xteas.json.

  - Each index's groups (one line of the unpack's `pack/<rev>/<n>_<index>.pack`:
    `id=name`, the group's files being `<kind>/<name>.*` or `<kind>/<name>/`).
    A group whose value an earlier revision has (its group of the same id
    first, else its lowest group with that value; the earliest revision
    that has it) is not written: its line names that revision's file, `id=<name> file("<r>/<path>")`. A new
    group is written to `<kind>/<rev>/<name>...` and named the same way.
    Nothing outside `<kind>/<rev>/` is written, so nothing an earlier
    revision stored is renamed or replaced, and nothing goes at the top of
    `<kind>/`.
  - Within one revision too, the first file with a value gets it: Jagex
    ships duplicates under different ids, and every later group of the
    revision with the same value names the first group's file (the lowest
    id's). Only the file is shared: each group keeps its own line (its id,
    name and hash field) and is packed into the cache as its own group.

CURATED TEXT. The tree de-obfuscates what an unpack writes (a clientscript's
header, callee and local names; an interface's component names). That text
packs to the same bytes, so it is the group's file whatever revision names
it, and a run never throws it away:
  - a group whose value an earlier revision has, curated in this revision's
    folder (its seed's file differs from the unpack's): the shared file takes
    the curated text (`carry`), recorded in the earlier revision's
    pack/<r>/assets.curated when it keeps a manifest; this revision's copy
    goes. If the shared file is curated too, differently, neither is lost:
    the group keeps its own file and the run lists it ("kept apart");
  - two groups of one revision with one value: the first file keeps or takes
    whichever's curated text; two different curated texts stay apart;
  - a revision of its own records its curated files in pack/<r>/assets.curated
    (`<sha256 of the text>  <path>`); its manifest keeps the unpack's sha256
    for the same path, which is the value every comparison uses. A re-unpack
    keeps a recorded file; `--curate` records every text file (.if,
    .compack, .cs2) that differs from the unpack (the owner's hand edits);
    `--check` accepts either hash.
Whether curated text still packs each revision's bytes is the packer's to
say (the worlds' caches are compared byte for byte, docs/PACK_REVCONFIG.md):
the text is the same program, so names are the only question. A shared
clientscript calls its callees by name, which every world must resolve: a
revision of its own gives a script line the tree's name when the tree's line
for the same id carries the same cache name hash (`[proc,closebutton_action]`
is OS1's 26 as much as 243's), so `~closebutton_action` is 26 in OS1's world
too.
  - The line's own name stays the unpack's (or the seed's): it is the
    record's symbol (what a clientscript or a config record calls it), and
    `file("...")` is only where its bytes are; cachepack, sscompile and the
    server read the file from it (the revconfig's `[sources] names =
    revision`). A two-revision folder: the first revision to store a file
    names it, a later one may call the same file something else.

SEEDS. A revision's committed pack folder can steer a re-unpack: `--names
PACKDIR` takes each line's name (its file() dropped) instead of the
cache's, so a curated name survives; `--stems PACKDIR` keeps only where
each group the revision stores is filed (the unpack's own names, for a
revision whose text must not be renamed, OS1's). Only the asset packs
(name_ids.ASSET_PACKS) are read from a seed. A revision of its own (OS1)
derives every line's name from its unpack (the unpack's, the tree's names
and pack/<rev>/names.ini, the cache's own name hash: tree_names) and its
text is the unpack's put through that rename, so its names are never
seeded: `--names` there gives the stems only (a line the folder names
otherwise is listed), and with no seed its committed pack/<rev>/ gives
them, so `content_assets.py --rev osrs1 --cache cache.osrs1 --content <tree>`
on the committed tree writes nothing. What a run writes but no manifest
records: the world's own files (WORLD_KEPT, its id tables `<type>.pack`
too, and the stated orders `all.<type>.order`, which the organized unpack
writes with the records; none of them written once the world is made) and
the dump (scripts/_unpack/, never committed).

TWO MODES.

  - A revision of its own (osrs1; any revision but the tree's): its config
    records are the cache's dump, written whole to content_layout.unpack_dir
    (`scripts/_unpack/<rev>/all.<type>`: named by no list; organize gives
    each record its feature's home and the world's lists name those). The
    unpack writes the revision's world, pack/<rev>/ (`cachepack unpack --rev
    <rev>`; the world is named for its revision), and states there every
    other file it wrote: the raw config groups' and gameval groups' bytes
    are the `file("...")` of their lines in `2_configs.pack` and
    `24_gamevals.pack`, and its revconfig's `[statements]` name the member
    lists (`<name>.memberpack`) and the opcode orders (`all.<type>.order`).
    Exactly those files are filed, where the unpack wrote them (configs/<rev>/,
    gamevals/<rev>/): nothing is found by the revision's name. The pack
    files go to `pack/<rev>/`, the unpack's `meta.ini` to
    `pack/<rev>/meta.ini`, and its statements (each index's `<stem>.groups`,
    `8_sprites.encoding`, `12_clientscripts.long.vars`, `5_maps.xteas.json`)
    beside them. The world's own files (WORLD_KEPT: the index-2 and index-24
    lists, the revconfig, the lists) are the unpack's until the generator
    makes the world (tools/pack_revconfig_init.py, which writes its
    revconfig whole); from then on they are hand-kept: never written, and
    the run stops if the world's revconfig does not state a file the unpack
    states (the build would not read it). They are in no manifest. No folder
    is marked: a world builds what its lists name and its revision is its
    inis'. `pack/<rev>/assets.manifest` lists every other file written with
    its sha256:
    a second run changes nothing, a written file that no longer matches is
    refused unless `--force`, and `--check` verifies and writes nothing.
  - The tree's own revision (`--own`, assumed when --rev is meta.ini's
    rev_name): only the asset folders and the asset packs'
    lines are written; the config records, meta.ini and the name tables
    are the tree's and the cache upgrade's (tools/cache_upgrade.py). There
    is no manifest: a file already in `<kind>/<rev>/` that the unpack
    would write differently is the tree's text (curated names) and is
    kept, and listed, unless `--force`. `--changed-from CACHE` (an older
    cache of the same revision) replaces exactly the groups whose bytes
    changed (a cache's own bytes, group_keys: the tree's file for an
    unchanged group is the tree's text, not the unpack's). A file the unpack no longer names is reported, not removed.

ADDING A REVISION. Put it in REVISIONS in cache order. A revision after
every other is just an unpack. One that goes BETWEEN two (a backfill of
184, 222-224 or 239) is unpacked, then every later revision is unpacked
again with its committed pack folder as `--names` seed: the values the
inserted revision had first move to its folder, the later revisions' lines
name them there, and their now-unnamed files are listed for removal.
"""

import argparse
import atexit
import bz2
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import zlib

import content_layout
import name_ids
import pack_revconfig_init
import world_lists

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(ROOT, "3rd", "rscache", "tools", "cachepack", "cachepack")
MANIFEST = "assets.manifest"
# Text the tree authored over a revision's unpack (docs/PACK_REVCONFIG.md, "First
# seen": a shared file keeps curated text): `<sha256 of the tree's file>  <path>`.
# The manifest keeps the unpack's sha256 for the same path: the value.
CURATED = "assets.curated"
PACK_FILE = re.compile(r"^(\d+)_([a-z0-9_]+)\.pack$")
LINE = re.compile(r"^(\d+)=(\S+)(.*)$")
FILE_FIELD = re.compile(r'\s*file\("[^"]*"\)')


def die(message):
    sys.exit("content_assets: " + message)


# The world's own index lists: the config groups (index 2) and the gameval
# groups (index 24) the unpack carries as bytes, each raw line naming its file.
WORLD_LISTS = ("2_configs.pack", "24_gamevals.pack")


def world_kept(rev, name):
    """Whether pack/<rev>/<name> is a file the world keeps by hand once made:
    its index lists, its revconfigs, its source lists and its id tables
    (`<type>.pack`: each world's complete table per type, restating every
    name it packs, docs/PACK_REVCONFIG.md "The content layout as it is")."""
    return name in WORLD_LISTS or name in ("pack_revconfig_%s.ini" % rev,
                                           "server_revconfig_%s.ini" % rev) \
        or name.endswith(".packsources") \
        or (name.endswith(".pack") and not PACK_FILE.match(name))


# The records' stated opcode orders (`all.<type>.order`, a [statements] line of
# the revconfig): written with the records (`cachepack unpack --organized`), so
# the world keeps them once made, as it keeps its records' homes; the unpack's
# until then. In no manifest.
STATED_ORDER = re.compile(r"(^|/)all\.[a-z0-9_]+\.order$")


def unrecorded(rev, rel):
    """Whether `rel` (from the content root) is a file this command may write
    but no manifest records: the world's own (world_kept, STATED_ORDER) and
    the dump. An older manifest's line for one is not read."""
    head, _, base = rel.rpartition("/")
    return (head == "pack/%s" % rev and world_kept(rev, base)) or bool(STATED_ORDER.search(rel)) \
        or rel.startswith(content_layout.unpack_dir(rev) + "/")


def world_made(content, world):
    """pack/<world>/ has its whole revconfig (the generator's, with
    [dat2_pack:client]): its own files are hand-kept from then on."""
    path = os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world)
    return os.path.isfile(path) and pack_revconfig_init.has_section(path, "dat2_pack:client")


def line_file_fields(path):
    """The `file("...")` of every line of a pack file."""
    out = []
    for line in read_lines(path):
        m = re.search(r'file\("([^"]*)"\)', line)
        if m and not line.lstrip().startswith(("//", ";", "#")):
            out.append(m.group(1))
    return out


def file_hash(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def rel_files(root):
    """Every file under `root`, '/'-joined relative paths, sorted."""
    out = []
    for parent, dirs, files in os.walk(root):
        dirs.sort()
        for name in files:
            out.append(os.path.relpath(os.path.join(parent, name), root).replace(os.sep, "/"))
    out.sort()
    return out


def groups_of(files):
    """stem -> [suffix]: a file `a/b.x.y` is stem `a/b` with suffix `.x.y`;
    a file `a/b/0.bmp` is also stem `a/b` with suffix `/0.bmp` (a group
    that is a directory, as a sprite pack is)."""
    out = {}
    for rel in files:
        head, _, base = rel.rpartition("/")
        dot = base.find(".")
        if dot > 0:
            stem = (head + "/" if head else "") + base[:dot]
            out.setdefault(stem, []).append(base[dot:])
        if head:
            out.setdefault(head, []).append("/" + base)
    return out


# The folder each asset pack file's groups are in (`worldmap/geography` for
# 18_worldmapgeography): name_ids.ASSET_PACKS, by pack file stem.
KIND_OF_PACK = {stem: kind for kind, stem in name_ids.ASSET_PACKS.items()}


def kind_of(scratch, names, pack_stem=None):
    """The unpack folder an index's groups live in: name_ids.ASSET_PACKS's for
    its pack file, else the one holding its first names' files."""
    kind = KIND_OF_PACK.get(pack_stem)
    if kind is not None and os.path.isdir(os.path.join(scratch, kind)):
        return kind
    for kind in sorted(os.listdir(scratch)):
        path = os.path.join(scratch, kind)
        if kind in ("pack", "configs") or not os.path.isdir(path):
            continue
        for name in names[:3]:
            if os.path.isdir(os.path.join(path, name)):
                return kind
            parent, _, base = name.rpartition("/")
            d = os.path.join(path, parent)
            if os.path.isdir(d) and any(f.startswith(base + ".") for f in os.listdir(d)):
                return kind
    return None


def read_lines(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read().splitlines()


# ---- the cache's own group identifiers ----------------------------------------

def djb2(name):
    h = 0
    for c in name.encode("latin-1"):
        h = (h * 31 + c) & 0xFFFFFFFF
    return h - (1 << 32) if h & 0x80000000 else h


_DATS = {}


def _open_dat(path):
    """One open handle per dat2 for the run (closed at exit)."""
    if path not in _DATS:
        _DATS[path] = open(path, "rb")
        atexit.register(_DATS[path].close)
    return _DATS[path]


def _cache_reader(cache):
    """(read(index, group) -> the group's stored container or None, the
    indexes on disk). Seeks per group: the dat2 is never read whole."""
    dat_path = os.path.join(cache, "main_file_cache.dat2")
    if not os.path.isfile(dat_path):
        die("%s has no main_file_cache.dat2" % cache)
    dat = _open_dat(dat_path)
    idx = {}
    for name in os.listdir(cache):
        m = re.match(r"^main_file_cache\.idx(\d+)$", name)
        if m:
            with open(os.path.join(cache, name), "rb") as f:
                idx[int(m.group(1))] = f.read()

    def read(index, group):
        table = idx.get(index)
        if table is None:
            return None
        e = table[group * 6:group * 6 + 6]
        if len(e) < 6:
            return None
        size = int.from_bytes(e[0:3], "big")
        sector = int.from_bytes(e[3:6], "big")
        if sector == 0 or size == 0:
            return None
        big = group > 0xFFFF
        head = 10 if big else 8
        out = bytearray()
        while len(out) < size:
            dat.seek(sector * 520)
            block = dat.read(520)
            n = min(520 - head, size - len(out))
            out += block[head:head + n]
            sector = int.from_bytes(block[head - 4:head - 1], "big")
        return bytes(out)
    return read, idx


def _xtea_decrypt(raw, key):
    """A container with its body (after the 5-byte header) XTEA-decrypted the
    way the client does: whole 8-byte blocks, 32 rounds, the tail as stored."""
    key = [k & 0xFFFFFFFF for k in key]
    if not any(key):
        return raw
    out = bytearray(raw)
    mask = 0xFFFFFFFF
    delta = 0x9E3779B9
    end = 5 + (len(raw) - 5) // 8 * 8
    for o in range(5, end, 8):
        v0 = int.from_bytes(raw[o:o + 4], "big")
        v1 = int.from_bytes(raw[o + 4:o + 8], "big")
        total = (delta * 32) & mask
        for _ in range(32):
            v1 = (v1 - ((((v0 << 4) ^ (v0 >> 5)) + v0) ^ (total + key[(total >> 11) & 3]))) & mask
            total = (total - delta) & mask
            v0 = (v0 - ((((v1 << 4) ^ (v1 >> 5)) + v1) ^ (total + key[total & 3]))) & mask
        out[o:o + 4] = v0.to_bytes(4, "big")
        out[o + 4:o + 8] = v1.to_bytes(4, "big")
    return bytes(out)


def map_keys(pack_dir):
    """{group: XTEA key} of a revision's map keys (pack/<rev>/5_maps.xteas.json)."""
    path = os.path.join(pack_dir, "5_maps.xteas.json")
    if not os.path.isfile(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return {int(e["group"]): e["key"] for e in json.load(f) if any(e.get("key") or [])}


def _container_payload(raw):
    """A group container's payload; None when it does not decompress (an
    XTEA-encrypted map square without its key)."""
    try:
        kind = raw[0]
        n = int.from_bytes(raw[1:5], "big")
        if kind == 0:
            return raw[5:5 + n]
        body = raw[9:9 + n]
        if kind == 1:
            return bz2.decompress(b"BZh1" + body)
        return zlib.decompress(body, 31)
    except (OSError, ValueError, EOFError, IndexError, zlib.error):
        return None


def reference_tables(cache, indexes=None):
    """{index: {group: (identifier, file ids)}} of the cache's reference
    tables (3rd/rscache/src/reference_table.c), for `indexes` or every one."""
    read, _ = _cache_reader(cache)
    if not os.path.isfile(os.path.join(cache, "main_file_cache.idx255")):
        die("%s has no reference tables (main_file_cache.idx255)" % cache)
    tables = {}
    index = -1
    while True:
        index += 1
        raw = read(255, index)
        if raw is None:
            if index > 64:
                break
            continue
        if indexes is not None and index not in indexes:
            continue
        b = _container_payload(raw)
        if b is None:
            die("%s: reference table %d does not decompress" % (cache, index))
        proto = b[0]
        p = 5 if proto >= 6 else 1
        flags = b[p]
        p += 1

        def num(q):
            if proto >= 7 and b[q] >= 128:
                return int.from_bytes(b[q:q + 4], "big") & 0x7FFFFFFF, q + 4
            return int.from_bytes(b[q:q + 2], "big"), q + 2
        count, p = num(p)
        ids = []
        last = 0
        for _ in range(count):
            d, p = num(p)
            last += d
            ids.append(last)
        names = [0] * count
        if flags & 1:
            names = [int.from_bytes(b[p + 4 * i:p + 4 * i + 4], "big", signed=True)
                     for i in range(count)]
            p += 4 * count
        p += 4 * count                      # crcs
        if flags & 2:
            p += 64 * count                 # whirlpool digests
        if flags & 4:
            p += 8 * count                  # compressed + uncompressed sizes
        p += 4 * count                      # versions
        children = []
        for _ in range(count):
            c, p = num(p)
            children.append(c)
        out = {}
        for i, gid in enumerate(ids):
            files = []
            last = 0
            for _ in range(children[i]):
                d, p = num(p)
                last += d
                files.append(last)
            out[gid] = (names[i], tuple(files))
        tables[index] = out
    return tables


def cache_identifiers(cache):
    """{index: {group: identifier}} for every index whose reference table is
    named. The unpack names a group it has no name for `<kind>_<id>`; the line
    then has to carry the cache's identifier, or the built table hashes the
    stand-in name."""
    return {index: {g: ident for g, (ident, _) in groups.items()}
            for index, groups in reference_tables(cache).items()
            if any(ident for ident, _ in groups.values())}


def group_keys(cache, index, table=None, xteas=None):
    """{group: key} of one index: the cache's bytes (the decompressed
    payload's sha256) and the file ids the reference table gives its files.
    `--changed-from` asks which groups a newer cache of the SAME revision
    changed; first seen across revisions is the value, not this
    (earlier_values)."""
    read, _ = _cache_reader(cache)
    if table is None:
        table = reference_tables(cache, {index}).get(index, {})
    out = {}
    for gid, (_, files) in table.items():
        raw = read(index, gid)
        if raw is None:
            continue
        if xteas and gid in xteas:
            raw = _xtea_decrypt(raw, xteas[gid])
        payload = _container_payload(raw)
        # An encrypted group (an OS1 loc square) is not readable without its
        # key: None, and only an unchanged None matches.
        out[gid] = None if payload is None else (hashlib.sha256(payload).hexdigest(), files)
    return out


def hash_field(name, where, identifier, known=()):
    """(what a pack line adds so the built table holds `identifier`, the
    group's own name when that is one). Nothing when the line's name already
    hashes to it; else a name that does -- the pool file the bytes are shared
    with, or `known` (the tree's name for the same id): a plain identifier is
    the group's name, Jagex's own (`q8_full`), and needs no field; any other
    is `hashname("scape main")`. Else the number itself."""
    if identifier == 0 or djb2(name) == identifier:
        return "", None
    stem = where.rsplit("/", 1)[-1]
    for candidate in (name.replace("_", " "), stem, stem.replace("_", " ")) + tuple(known):
        if candidate and djb2(candidate) == identifier:
            if OWN_NAME.match(candidate):
                return "", candidate
            return ' hashname("%s")' % candidate, None
    return " hashcode(%d)" % identifier, None


OWN_NAME = re.compile(r"^[a-z_][a-z0-9_]*$")

# The Jagex revisions the tree files assets for, earliest first: an asset is
# stored in `<kind>/<rev>/` of the earliest whose unpack has its value
# (docs/PACK_REVCONFIG.md, "First seen"). Unpacking a revision reuses what an
# earlier one stored and writes only new values to its own folder.
REVISIONS = ["osrs1", "osrs243"]


def revisions_through(rev):
    """The revisions whose folders an unpack of `rev` dedupes against: every
    earlier one, then `rev` itself."""
    if rev not in REVISIONS:
        die("%s is not a revision the tree files assets for (REVISIONS: %s)"
            % (rev, " ".join(REVISIONS)))
    return REVISIONS[:REVISIONS.index(rev) + 1]


def line_files(path, names=False):
    """{group id: file stem under <kind>/} of a pack file: each line's
    `file("...")`, else its name; with `names`, {group id: (name, stem)}."""
    out = {}
    if not os.path.isfile(path):
        return out
    for line in read_lines(path):
        e = LINE.match(line.replace(" = ", "=", 1))
        if e:
            f = re.search(r'file\("([^"]*)"\)', e.group(3))
            stem = f.group(1) if f else e.group(2)
            out[int(e.group(1))] = (e.group(2), stem) if names else stem
    return out


# Files whose `//` lines are the unpack's note about the group, not the
# group: a sprite pack's pack.meta opens `// Sprite pack <id> -- <n> sprites.`,
# and its reader (cachepack's sprite_read, a config file) skips comments. The
# value drops them, so a sprite pack another revision has under another id is
# still that pack. Nothing else is normalised: a clientscript's `// <id>`
# line is inside the text its lossless stamp hashes (cs2_compile.c), and an
# interface's or a script's text is read as written.
COMMENT_NOTE_FILES = ("/pack.meta",)


def group_value(root, stem, suffixes, text=None):
    """The VALUE of a group: what the unpack wrote for it, file by file
    (each file's suffix after the stem -- `.if`, `/0.bmp` -- and the sha256
    of its bytes, COMMENT_NOTE_FILES without their `//` lines), sorted.
    `text(suffix, data)`, when given, is the rewrite the run puts its text
    files through before writing them (a revision of its own: the tree's
    names, plan's rename)."""
    out = []
    for suffix in suffixes:
        path = os.path.join(root, stem + suffix)
        if text is None and not suffix.endswith(COMMENT_NOTE_FILES):
            out.append((suffix, file_hash(path)))
            continue
        with open(path, "rb") as f:
            data = f.read()
        if text is not None:
            data = text(suffix, data)
        if suffix.endswith(COMMENT_NOTE_FILES):
            data = b"".join(line for line in data.splitlines(True)
                            if not line.lstrip().startswith(b"//"))
        out.append((suffix, hashlib.sha256(data).hexdigest()))
    return tuple(sorted(out))


def earlier_values(content, rev, pack_name, kind, refs, unpacked):
    """[(revision, {group id: (key, stem)}, {key: stem}, {stem: {suffix: sha256}})],
    earliest revision first, of every group each earlier revision has in this
    index; `stem` is where that revision's pack line stores it (its file()),
    under <kind>/, and the last map is what that revision's UNPACK wrote for
    each such file (whatever text the tree keeps there: carry_curated).

    A group's key is (its file ids, its value). The value is what that
    revision's unpack writes for the group (group_value):
      - a revision with pack/<r>/assets.manifest (one unpacked on its own,
        osrs1) is its manifest: each file's sha256 as the unpack wrote it.
        A file the tree keeps as curated text (pack/<r>/assets.curated, text
        authored over the unpack: a script's de-obfuscated names) has its
        unpack's value all the same; any other file that differs from the
        manifest stops the run;
      - any other (one that was the tree's own, its files the tree's curated
        text) is a fresh unpack of its cache, `unpacked[r]`, named by its
        committed pack folder (`--names pack/<r>`), as a re-unpack of it
        would write it.
    `refs[r]` is that revision's reference tables (the file ids)."""
    out = []
    index = int(PACK_FILE.match(pack_name).group(1))
    for r in revisions_through(rev)[:-1]:
        files = line_files(os.path.join(content, "pack", r, pack_name))
        if not files:
            continue
        table = refs[r].get(index, {})
        _, manifest = read_manifest(os.path.join(content, "pack", r, MANIFEST))
        curated = read_curated(os.path.join(content, "pack", r, CURATED))
        by_id = {}
        by_key = {}
        unpack_of = {}
        if manifest:
            root = os.path.join(content, kind)
            have = groups_of("%s/%s" % (r, rel) for rel in rel_files(os.path.join(root, r)))
            for gid, stem in sorted(files.items()):
                suf = have.get(stem)
                if not suf:
                    die("pack/%s/%s: group %d's file %s/%s is not in the tree"
                        % (r, pack_name, gid, kind, stem))
                if stem not in unpack_of:
                    shas = {}
                    for suffix in suf:
                        rel = "%s/%s%s" % (kind, stem, suffix)
                        digest = file_hash(os.path.join(root, stem + suffix))
                        if manifest.get(rel) != digest and curated.get(rel) != digest:
                            die("%s is not what %s's unpack wrote (pack/%s/%s), nor text recorded "
                                "as curated (pack/%s/%s): the dedupe reads an earlier revision's "
                                "files as its unpack; restore it (content_assets.py --rev %s "
                                "--force) or record it (--curate)" % (rel, r, r, MANIFEST, r,
                                                                       CURATED, r))
                        if rel in curated and suffix.endswith(COMMENT_NOTE_FILES):
                            die("%s: a %s is not text a tree curates" % (rel, suffix))
                        shas[suffix] = manifest.get(rel)
                    unpack_of[stem] = shas
                # The unpack's value: a curated file is valued as the unpack
                # wrote it (its manifest line), never as the tree's text.
                if any(unpack_of[stem][s] != file_hash(os.path.join(root, stem + s)) for s in suf):
                    value = tuple(sorted(unpack_of[stem].items()))
                else:
                    value = group_value(root, stem, suf)
                key = (table.get(gid, (0, ()))[1], value)
                by_id[gid] = (key, stem)
                by_key.setdefault(key, stem)
        else:
            if r not in unpacked:
                die("no unpack of %s to read its values from" % r)
            names = line_files(os.path.join(unpacked[r], "pack", r, pack_name))
            root = os.path.join(unpacked[r], kind)
            have = groups_of(rel_files(root)) if os.path.isdir(root) else {}
            for gid, stem in sorted(files.items()):
                name = names.get(gid)
                if name is None or not have.get(name):
                    continue
                key = (table.get(gid, (0, ()))[1], group_value(root, name, have[name]))
                by_id[gid] = (key, stem)
                by_key.setdefault(key, stem)
                unpack_of.setdefault(stem, {s: file_hash(os.path.join(root, name + s))
                                            for s in have[name]})
        out.append((r, by_id, by_key, unpack_of))
    return out


def first_seen_at(seen, gid, key):
    """(revision, stem) where the group `gid` with `key` is stored if an
    earlier revision has its value: the earliest revision that does, its own
    group `gid` when that is the same value, else its lowest group with the
    value. None: new."""
    for r, by_id, by_key, _ in seen:
        same = by_id.get(gid)
        if same is not None and same[0] == key:
            return r, same[1]
        if key in by_key:
            return r, by_key[key]
    return None


def first_seen(seen, gid, key):
    """The stem of first_seen_at, or None."""
    hit = first_seen_at(seen, gid, key)
    return hit[1] if hit else None


def plan(scratch, content, rev, cache, own_rev=False, earlier=None, seeds=None, changed_from=None,
         replace=None, earlier_unpacked=None, curate=None, carry=None, folded=None,
         conflicts=None, curated_rec=None, accept_curated=False, force=False, world_files=None):
    """{relpath under content: source path or bytes} for everything this
    revision's unpack puts in the tree, and per-index counts.

    First seen (docs/PACK_REVCONFIG.md): a group whose value (its file ids
    and the files the unpack writes for it, earlier_values) an earlier
    revision has, under the same group id or failing that another, is that
    revision's file, named in place; any other is written to `<kind>/<rev>/`,
    under the stem `seeds` gives it there (`--names`: a re-unpack keeps the
    revision's own file names), else under its name; a later group of this
    revision with the value of one already placed names that file.
    `world_files` is filled with the files the plan writes that no manifest
    records: the world's own (world_kept and STATED_ORDER: the unpack's until
    the world is made) and the dump (content_layout.unpack_dir, not committed).
    `curate`, `carry`, `folded` and `conflicts` are filled with the curated
    text the run keeps (CURATED TEXT in the module docstring). `earlier`: {revision: cache} of revisions_through(rev)'s
    earlier ones; `earlier_unpacked`: {revision: its unpack} of those that
    keep no manifest (earlier_values). `own_rev`: the revision is the tree's own (meta.ini
    rev_name): its asset folders and pack lines only. `changed_from`: an
    older cache of the same revision; the files of a group whose bytes it
    does not have go into `replace` (the tree's copy is the older bytes')."""
    earlier = earlier or {}
    earlier_unpacked = earlier_unpacked or {}
    seeds = seeds or {}
    curate = {} if curate is None else curate
    carry = {} if carry is None else carry
    folded = set() if folded is None else folded
    conflicts = [] if conflicts is None else conflicts
    world_files = set() if world_files is None else world_files
    out = {}
    group_of = {}          # a written file -> its group's unpack name
    report = []
    matched = set()
    refs = reference_tables(cache)
    earlier_refs = {}
    for r in revisions_through(rev)[:-1]:
        if r not in earlier:
            die("no cache for %s: the first-seen dedupe reads its file ids" % r)
        earlier_refs[r] = reference_tables(earlier[r])
    # A revision of its own writes its text files with the tree's names
    # (tree_names, below): its groups' values are taken as written.
    rename = {} if own_rev else tree_names(scratch, content, rev, report)
    identifiers = {index: {g: ident for g, (ident, _) in groups.items()}
                   for index, groups in refs.items()}
    # Groups whose name the cache's own hash gives back: {unpack name: name}.
    own = {}
    # The scratch unpack ran with --rev: the world it writes is pack/<rev>/.
    pack_dir = os.path.join(scratch, "pack", rev)
    made = world_made(content, rev)
    for pack_name in sorted(os.listdir(pack_dir)):
        m = PACK_FILE.match(pack_name)
        if not m:
            continue
        lines = read_lines(os.path.join(pack_dir, pack_name))
        entries = [(i, LINE.match(l)) for i, l in enumerate(lines)]
        names = [e.group(2) for _, e in entries if e]
        if pack_name in WORLD_LISTS:
            # The world's own index lists (the config groups, the gameval
            # groups it carries as bytes): filed with the world's other own
            # files below, as the unpack wrote them; the generator writes the
            # pack files that give each config group its tables.
            continue
        table = identifiers.get(int(m.group(1)), {})
        tree_pack = read_ids(os.path.join(name_ids.tree_pack(content), pack_name))
        tree_scripts = read_idents(os.path.join(name_ids.tree_pack(content), pack_name))
        kind = kind_of(scratch, names, pack_name[:-len(".pack")])
        if kind is None:
            die("%s: no unpack folder holds its groups" % pack_name)
        src_root = os.path.join(scratch, kind)
        src_groups = groups_of(rel_files(src_root))
        index = int(m.group(1))
        file_ids = refs.get(index, {})
        # First seen: what an earlier revision already had, by its value (the
        # files its unpack writes). Nothing in `<kind>/` is looked at but the
        # files their pack lines name: a later revision's folder, a world's,
        # or anything left at the top is not where an earlier revision's
        # groups are.
        seen = earlier_values(content, rev, pack_name, kind, earlier_refs, earlier_unpacked)
        # A newer cache of the same revision: which groups' BYTES changed.
        xteas = map_keys(pack_dir) if pack_name.startswith("5_") else None
        keys = group_keys(cache, index, file_ids, xteas) if changed_from else {}
        before = group_keys(changed_from, index, xteas=xteas) if changed_from else {}
        text = None
        if rename and kind in ("interfaces", "clientscripts"):
            def text(suffix, data, kind=kind):
                # The same rewrite the text pass below gives a written file.
                if not suffix.endswith(TEXT_SUFFIXES):
                    return data
                interface = text.group if kind == "interfaces" else None
                return renamed_text(data.decode("latin-1"), rename, interface).encode("latin-1")
        seed = seeds.get(pack_name, {})
        stored = {}            # where -> the key of the group written there
        # The first file of this revision with each value: key -> (where, the
        # tree's curated text there or None). Every later group of the
        # revision with that value names it (one file, a line per group).
        first_file = {}
        reused = written = folded_here = 0
        new_lines = []
        tree_root = os.path.join(content, kind)

        def rendered(name, suf):
            """{suffix: bytes} the run writes for the unpack's group `name`."""
            got = {}
            for s in suf:
                with open(os.path.join(src_root, name + s), "rb") as f:
                    data = f.read()
                got[s] = text(s, data) if text is not None else data
            return got

        def tree_files(stem, suf):
            """{suffix: bytes} of the tree's files of a group at `stem`, or None."""
            got = {}
            for s in suf:
                path = os.path.join(tree_root, stem + s)
                if not os.path.isfile(path):
                    return None
                with open(path, "rb") as f:
                    got[s] = f.read()
            return got

        def authored(stem, name, suf):
            """The tree's curated text for this group at `stem` (its seed's
            file of this revision), {suffix: bytes}, or None when the tree's
            files there are what the unpack writes, or are not there. In a
            revision of its own only text recorded in pack/<rev>/assets.curated
            (or, with --curate, any text file) is curated: anything else that
            differs was refused before the run."""
            if (force and own_rev) or not stem or not stem.startswith(rev + "/") \
                    or stem in stored:
                # (A stem an earlier group of this run already placed is that
                # group's file: its curated text was that group's question.
                # --force replaces the tree's own revision's kept text; in a
                # revision of its own it replaces only an unrecorded edit,
                # below: text assets.curated records is never thrown away.)
                return None
            have = tree_files(stem, suf)
            if have is None:
                return None
            if text is not None:
                text.group = name
            want = rendered(name, suf)

            def bare(files):
                # A sprite pack.meta's `//` note is not the group (group_value).
                return {s: (b"".join(l for l in d.splitlines(True)
                                     if not l.lstrip().startswith(b"//"))
                            if s.endswith(COMMENT_NOTE_FILES) else d)
                        for s, d in files.items()}
            if bare(have) == bare(want):
                return None
            if not own_rev:
                for s in suf:
                    rel = "%s/%s%s" % (kind, stem, s)
                    if have[s] != want[s] and not accept_curated and \
                            (curated_rec or {}).get(rel) != hashlib.sha256(have[s]).hexdigest():
                        return None
            return have

        for i, e in entries:
            if not e:
                new_lines.append(lines[i])
                continue
            gid, name, rest = e.group(1), e.group(2), FILE_FIELD.sub("", e.group(3)).rstrip()
            suf = src_groups.get(name)
            if not suf:
                die("%s: group %s (%s) has no files in %s/" % (pack_name, gid, name, kind))
            if text is not None:
                text.group = name
            key = (file_ids.get(int(gid), (0, ()))[1], group_value(src_root, name, suf, text))
            # Where this revision's tree keeps the group's own file: the seed's
            # stem, else the name the unpack files it under.
            seed_stem = seed.get(int(gid), (None, None))[1] or "%s/%s" % (rev, name)
            # A group a newer cache of the same revision changed is the cache's
            # again (--changed-from): the tree's text was over the older bytes.
            changed = changed_from and before.get(int(gid)) != keys.get(int(gid))
            mine = None if changed else authored(seed_stem, name, suf)
            hit = first_seen_at(seen, int(gid), key)
            if hit is not None and mine is not None:
                # The tree curated this group's text (a script's de-obfuscated
                # names) in this revision's folder, and an earlier revision
                # has its value: the shared file keeps the curated text.
                r, where = hit
                unpack_of = next(u for rr, _, _, u in seen if rr == r)[where]
                theirs = tree_files(where, suf)
                if theirs is None or sorted(theirs) != sorted(mine):
                    die("%s: group %s (%s): %s/%s does not have this group's files"
                        % (pack_name, gid, name, kind, where))
                theirs_curated = any(hashlib.sha256(theirs[s]).hexdigest() != unpack_of.get(s)
                                     for s in suf)
                if not theirs_curated:
                    for s in suf:
                        carry[(r, "%s/%s%s" % (kind, where, s))] = mine[s]
                    report.append("  %-22s group %s (%s): its curated text goes to %s/%s"
                                  % (pack_name, gid, name, kind, where))
                elif theirs != mine:
                    # Both sides curated, differently: neither is lost. The
                    # group keeps this revision's file.
                    report.append("  %-22s group %s (%s): %s/%s and %s/%s carry different "
                                  "curated text; kept apart" % (pack_name, gid, name, kind, where,
                                                               kind, seed_stem))
                    conflicts.append("%s/%s" % (kind, seed_stem))
                    hit = None
            if hit is not None:
                where = hit[1]
                # Bytes an earlier cache had are its file, as it is: never
                # renamed below (that revision's line names it).
                matched.update("%s/%s%s" % (kind, where, s) for s in suf)
                if seed_stem and seed_stem.startswith(rev + "/") and seed_stem != where:
                    folded.update("%s/%s%s" % (kind, seed_stem, s) for s in suf)
                reused += 1
            else:
                shared = first_file.get(key)
                if shared is not None and mine is not None and shared[1] is not None \
                        and shared[1] != mine:
                    # Two groups of this revision with one value, curated
                    # differently: neither text is lost; this one keeps its file.
                    report.append("  %-22s group %s (%s): %s/%s and %s/%s carry different "
                                  "curated text; kept apart" % (pack_name, gid, name, kind,
                                                               shared[0], kind, seed_stem))
                    conflicts.append("%s/%s" % (kind, seed_stem))
                    shared = None
                if shared is not None:
                    # The first file with this value: this line names it.
                    where = shared[0]
                    if mine is not None and shared[1] is None:
                        for s in suf:
                            curate["%s/%s%s" % (kind, where, s)] = mine[s]
                        first_file[key] = (where, mine)
                    if seed_stem and seed_stem.startswith(rev + "/") and seed_stem != where:
                        folded.update("%s/%s%s" % (kind, seed_stem, s) for s in suf)
                    folded_here += 1
                else:
                    where = seed_stem
                    if where is None or not where.startswith(rev + "/") or \
                            stored.get(where, key) != key:
                        where = "%s/%s" % (rev, name)
                    if stored.get(where, key) != key:
                        die("%s: group %s (%s) and another group of %s are both %s/%s"
                            % (pack_name, gid, name, rev, kind, where))
                    if where not in stored:
                        stored[where] = key
                        for s in suf:
                            out["%s/%s%s" % (kind, where, s)] = os.path.join(src_root, name + s)
                            group_of["%s/%s%s" % (kind, where, s)] = name
                            if replace is not None and changed_from and \
                                    before.get(int(gid)) != keys.get(int(gid)):
                                replace.add("%s/%s%s" % (kind, where, s))
                    if mine is not None:
                        if where != seed_stem:
                            die("%s: group %s (%s): curated text at %s/%s, written to %s/%s"
                                % (pack_name, gid, name, kind, seed_stem, kind, where))
                        for s in suf:
                            curate["%s/%s%s" % (kind, where, s)] = mine[s]
                    first_file.setdefault(key, (where, mine))
                written += 1
            # The seed's name is the group's (the unpack prefers a gameval name
            # to a stand-in the tree kept, `model_8333`): the tree names it.
            name = seed.get(int(gid), (None, None))[0] or name
            # The cache's name hash, when the line's name does not hash to it,
            # is on the line before file(): `hashname("...")` or `hashcode(N)`
            # (3rd/rscache/src/rscache_packline.h).
            field = ""
            if int(gid) in table and "hashname(" not in rest and "hashcode(" not in rest:
                known = [tree_pack[int(gid)]] if int(gid) in tree_pack else []
                field, own_name = hash_field(name, where, table[int(gid)], known)
                tree_line = tree_scripts.get(int(gid)) if kind == "clientscripts" and not own_rev else None
                if own_name is None and tree_line and tree_line[1] == table[int(gid)]:
                    # A clientscript's name hash is of `[trigger,name]`: the
                    # tree's line for the same id carrying the same hash is
                    # the same script, and takes the tree's name, so a shared
                    # script's curated text calls it by that name in this
                    # revision's world too (`~closebutton_action`, 26).
                    field, own_name = tree_line[2], tree_line[0]
                if own_name and own_name != name and own_name not in names \
                        and seed.get(int(gid), (None, None))[0] is None:
                    own[name] = own_name
                    name = own_name
                elif own_name and own_name != name and not field:
                    field = ' hashname("%s")' % own_name
            # file() before a trailing comment, which is the line's to the end.
            code, comment = re.match(r"^(.*?)(\s*//.*)?$", rest).groups()
            new_lines.append("%s=%s%s%s file(\"%s\")%s" % (gid, name, field, code, where, comment or ""))
        # The folder the `file("...")` paths are in: every reader of the line.
        # (The tree's own pack files state no more than their lines.)
        if not own_rev:
            new_lines.insert(0, "// files: %s/" % kind)
        out["pack/%s/%s" % (rev, pack_name)] = ("\n".join(new_lines) + "\n").encode()
        report.append("  %-22s %-11s %6d group(s): %6d already in %s/, %6d new in %s/%s/"
                      " (%d naming another group's file of %s)"
                      % (pack_name, kind, reused + written, reused, kind, written, kind, rev,
                         folded_here, rev))
    # The unpack's records: the revision's dump (content_layout.unpack_dir),
    # where the unpack wrote it. The tree's own revision's records are the
    # files its lists name, not this command's.
    dump = content_layout.unpack_dir(rev)
    for rel in ([] if own_rev else rel_files(os.path.join(scratch, dump))):
        out["%s/%s" % (dump, rel)] = os.path.join(scratch, dump, rel)
        # Written for organize to read, never committed (the tree ignores
        # scripts/_unpack/): in no manifest, or --check fails on every clone.
        world_files.add("%s/%s" % (dump, rel))
    # Every other file the unpack wrote outside its world folder, as the world
    # states it: each raw group's bytes, its index list's file() (configs/,
    # gamevals/), and what the unpack's revconfig [statements] name (the
    # member lists, the stored orders). Filed where the unpack wrote them;
    # the tree's own revision's are the tree's, not this command's.
    stated_texts = set()
    unpack_rc = os.path.join(pack_dir, "pack_revconfig_%s.ini" % rev)
    unpack_stated = pack_revconfig_init.read_statements(unpack_rc) or []
    if not own_rev:
        for kind, list_name in (("configs", "2_configs.pack"), ("gamevals", "24_gamevals.pack")):
            path = os.path.join(pack_dir, list_name)
            for f in (line_file_fields(path) if os.path.isfile(path) else []):
                src = os.path.join(scratch, kind, *f.split("/")) + ".bin"
                if not os.path.isfile(src):
                    die("pack/%s/%s: file(\"%s\") names %s/%s.bin, which the unpack did not "
                        "write" % (rev, list_name, f, kind, f))
                out["%s/%s.bin" % (kind, f)] = src
        for key, src in unpack_stated:
            where = os.path.relpath(src, scratch).replace(os.sep, "/")
            if where.startswith("pack/%s/" % rev) or not os.path.isfile(src):
                continue  # beside the pack files (below), or asked for and not written
            if where.startswith("../"):
                die("%s: [statements] %s = %s is outside the unpack" % (unpack_rc, key, where))
            if STATED_ORDER.search(where):
                if made:
                    continue
                world_files.add(where)
            out[where] = src
            if not where.endswith((".bin", ".memberpack")):
                stated_texts.add(where)
    # A made world states every file the unpack states, where this command
    # files it (its revconfig is hand-kept; the build reads only what it states).
    if made:
        world_rc = os.path.join(content, "pack", rev, "pack_revconfig_%s.ini" % rev)
        mine = dict(pack_revconfig_init.read_statements(world_rc) or [])
        missing = []
        for key, src in unpack_stated:
            if not os.path.isfile(src):
                continue
            where = os.path.normpath(os.path.join(content, os.path.relpath(src, scratch)))
            if key not in mine or (not own_rev and os.path.normpath(mine[key]) != where):
                missing.append("%s = %s" % (key, os.path.relpath(
                    where, os.path.dirname(world_rc)).replace(os.sep, "/")))
        if missing:
            die("%s does not state %d file(s) the unpack states, first: %s (state them: the "
                "build reads only what the world states)" % (world_rc, len(missing),
                                                           "; ".join(missing[:5])))
    # The unpack's statements beside its pack files (pack/<rev>/: each index's
    # <stem>.groups, 8_sprites.encoding, 12_clientscripts.long.vars,
    # 5_maps.xteas.json, the map keys), keyed by group id: copied as they are.
    # The asset pack files themselves were rewritten above. The world's own
    # files (world_kept) are the unpack's until the world is made.
    for rel in rel_files(pack_dir):
        if "/" not in rel and PACK_FILE.match(rel) and rel not in WORLD_LISTS:
            continue
        if "/" not in rel and world_kept(rev, rel):
            if made or own_rev:
                continue
            world_files.add("pack/%s/%s" % (rev, rel))
        out["pack/%s/%s" % (rev, rel)] = os.path.join(pack_dir, rel)
    if own_rev:
        # The tree's own revision: its meta.ini is the tree's, and its names
        # are the tree's already (`--names`).
        return out, report
    out["pack/%s/meta.ini" % rev] = os.path.join(scratch, "meta.ini")
    if own:
        report.append("  names: %d group(s) named by the cache's own name hash" % len(own))
        for old, new in own.items():
            rename.setdefault(old, new)
    for rel in sorted(out):
        src = out[rel]
        text_file = rel.startswith(content_layout.unpack_dir(rev) + "/") or rel in stated_texts
        text_file = text_file or (rel.startswith(("interfaces/%s/" % rev, "clientscripts/%s/" % rev))
                                  and rel.endswith(TEXT_SUFFIXES))
        text_file = text_file or rel.startswith("pack/%s/3_interfaces" % rev) or \
            rel == "pack/%s/2_configs.pack" % rev
        if not text_file or rel in matched:
            continue
        data = src if isinstance(src, bytes) else open(src, "rb").read()
        interface = None
        if rel.startswith("interfaces/%s/" % rev):
            interface = group_of.get(rel, os.path.basename(rel).split(".")[0])
        if rel.startswith("pack/"):
            # The line's name is the symbol; the file("...") path is not.
            lines = []
            for line in data.decode("latin-1").split("\n"):
                m = LINE.match(line)
                if m and m.group(2) in rename:
                    line = "%s=%s%s" % (m.group(1), rename[m.group(2)], m.group(3))
                lines.append(line)
            out[rel] = "\n".join(lines).encode("latin-1")
            continue
        out[rel] = renamed_text(data.decode("latin-1"), rename, interface).encode("latin-1")
    return out, report


# ---- names from the tree's own revision ---------------------------------------
#
# A revision with no gameval index names its records by id (`npc_0`). Where a
# record is plainly the same thing as one the tree already names (the tree's
# configs/ and interfaces/ are 243's), it takes that name, so a script ported
# from the tree reads like its source. "Plainly the same", per type:
#
#   npc, obj, loc  the same id and the same display name (`name=`), or a
#                  display name exactly one record has on each side, or the
#                  same display name and look (first model, recolours, size), the
#                  tree's lowest id of those (the original its copies were
#                  made from); an npc also by its look alone
#   inv            the same id and the same size
#   seq            the same id and the same frame delays (frame groups were
#                  renumbered)
#   varp           the same id (the tree's names state it: `varp_tutorial`)
#   varbit         the same id, base var and bit range
#   interface      the same id, and at least half of its components the same
#                  type and size at the same index; each such component takes
#                  the tree's component name
#
# Everything else keeps its id name. The rename is applied to every text file
# the revision writes (its records, member indexes, interfaces, clientscripts)
# and to its pack lines' names; ids, and so the packed bytes, do not change.

IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*(?::[A-Za-z_][A-Za-z0-9_]*)?")
TEXT_SUFFIXES = (".if", ".compack", ".cs2")
# Names that are also words of the script languages (a type, a trigger's
# subject class): the tree's inv 93 is `inv`, and `{inv}` in a clientscript's
# transmit list means something else. Such a record keeps its id name.
RESERVED = {"inv", "obj", "npc", "loc", "stat", "enum", "int", "string", "component",
            "interface", "graphic", "seq", "coord", "boolean", "struct", "param",
            "category", "model", "synth", "namedobj", "varp", "varbit", "spotanim",
            "idk", "fontmetrics", "mapelement", "dbrow", "dbtable", "char", "long"}


def read_records(path):
    """{name: {key: value}} of a `[name]` / `key=value` file."""
    out = {}
    cur = None
    if not os.path.isfile(path):
        return out
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                cur = out.setdefault(line[1:-1], {})
            elif cur is not None and "=" in line and not line.startswith("//"):
                k, _, v = line.partition("=")
                cur.setdefault(k, v)
    return out


def seq_delays(path, records):
    """Each seq record's frame delays, as `delays` (a seq states one `frame=`
    line per frame, which read_records keeps only the first of)."""
    if not os.path.isfile(path):
        return
    cur = None
    delays = {}
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                cur = line[1:-1]
            elif cur is not None and line.startswith("frame="):
                delays.setdefault(cur, []).append(line.rpartition(",")[2])
    for name, d in delays.items():
        records.setdefault(name, {})["delays"] = ",".join(d)


HASHNAME = re.compile(r'\bhashname\("([^"]*)"\)')
HASHCODE = re.compile(r"\bhashcode\((-?\d+)\)")


def read_idents(path):
    """{id: (name, the cache identifier the line builds, its hash field or "")}
    of a pack file's lines (3rd/rscache/src/rscache_packline.h)."""
    out = {}
    if not os.path.isfile(path):
        return out
    for line in read_lines(path):
        e = LINE.match(line.replace(" = ", "=", 1))
        if not e:
            continue
        rest = e.group(3)
        hn, hc = HASHNAME.search(rest), HASHCODE.search(rest)
        if hn:
            out[int(e.group(1))] = (e.group(2), djb2(hn.group(1)), ' hashname("%s")' % hn.group(1))
        elif hc:
            out[int(e.group(1))] = (e.group(2), int(hc.group(1)), " hashcode(%s)" % hc.group(1))
        else:
            out[int(e.group(1))] = (e.group(2), djb2(e.group(2)), "")
    return out


def read_ids(path):
    """{id: name} of an `id=name` file."""
    out = {}
    if not os.path.isfile(path):
        return out
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            m = LINE.match(line.strip())
            if m:
                out[int(m.group(1))] = m.group(2)
    return out


def same_record(ty, a, b, a_ids_to_tree):
    if ty in ("npc", "obj", "loc"):
        name = a.get("name")
        return name not in (None, "", "null", "default") and name == b.get("name")
    if ty == "inv":
        return a.get("size") is not None and a.get("size") == b.get("size")
    if ty == "varp":
        return True
    if ty == "seq":
        # Frame groups were renumbered; the timing is the animation's own.
        return a.get("delays") is not None and a.get("delays") == b.get("delays")
    if ty == "varbit":
        return (a.get("startbit"), a.get("endbit")) == (b.get("startbit"), b.get("endbit")) \
            and a_ids_to_tree.get(a.get("basevar")) == b.get("basevar")
    return False


def interface_blocks(if_path, compack_path):
    """{component id: (name, type, width, height)} of an interface."""
    names = read_ids(compack_path)
    recs = read_records(if_path)
    out = {}
    for cid, name in names.items():
        r = recs.get(name, {})
        out[cid] = (name, r.get("type"), r.get("width", "0"), r.get("height", "0"))
    return out


def tree_records(content, ty):
    """{name: {key: value}} of the tree world's `ty` records: the files its
    pack/<world>/<ty>.packsources names (no list: none)."""
    world = name_ids.tree_rev(content)
    if not os.path.isfile(os.path.join(content, "pack", world, ty + ".packsources")):
        return {}
    out = {}
    for rel in world_lists.listed(content, world, ty):
        recs = read_records(os.path.join(content, rel))
        if ty == "seq":
            seq_delays(os.path.join(content, rel), recs)
        for name, rec in recs.items():
            out.setdefault(name, rec)
    return out


def tree_names(scratch, content, rev, report):
    """{old name: new name}, qualified component names included."""
    rename = {}
    for ty in ("varp", "varbit", "inv", "seq", "npc", "obj", "loc"):
        taken = set()
        # The id tables: the scratch unpack's (pack/<rev>/<ty>.pack) and the
        # tree revision's (its pins; a bare line is a server-only name).
        mine_ids = read_ids(os.path.join(scratch, "pack", rev, "%s.pack" % ty))
        tree_ids = read_ids(name_ids.table_path(content, ty))
        if not mine_ids or not tree_ids:
            continue
        # The scratch unpack's records: its dump (content_layout.unpack_dir).
        dump = os.path.join(scratch, content_layout.unpack_dir(rev))
        mine = read_records(os.path.join(dump, "all.%s" % ty))
        tree = tree_records(content, ty)
        if ty == "seq":
            seq_delays(os.path.join(dump, "all.seq"), mine)
        count = 0
        for i, old in sorted(mine_ids.items()):
            new = tree_ids.get(i)
            if new is None or new in taken or new in mine_ids.values() or new in RESERVED:
                continue
            if same_record(ty, mine.get(old, {}), tree.get(new, {}), rename):
                rename[old] = new
                taken.add(new)
                count += 1
        by_id = count
        by_look = 0
        if ty in ("npc", "obj", "loc"):
            # Ids moved between revisions (OS1's npc 0 is Hans; 243's is not):
            # a display name that only one record has on each side is the
            # same thing too.
            def unique(records, ids):
                seen = {}
                for nm in ids.values():
                    dn = records.get(nm, {}).get("name")
                    if dn not in (None, "", "null", "default"):
                        seen.setdefault(dn, []).append(nm)
                return {dn: v[0] for dn, v in seen.items() if len(v) == 1}
            mine_u = unique(mine, mine_ids)
            tree_u = unique(tree, tree_ids)
            for dn in sorted(mine_u):
                old, new = mine_u[dn], tree_u.get(dn)
                if new is None or old in rename or new in taken or new in mine_ids.values() \
                        or new in RESERVED:
                    continue
                rename[old] = new
                taken.add(new)
                count += 1
            by_name = count - by_id
            # A record the tree has several copies of (Tutorial Island's
            # guides, and the later tutorials' copies of them): the same
            # display name and the same look, the tree's lowest id -- the
            # original the copies were made from. For npcs, the look alone
            # when the display name changed (RuneScape Guide is the tree's
            # Gielinor Guide).
            def first_by(records, ids, key):
                out = {}
                for i, nm in sorted(ids.items()):
                    k = key(records.get(nm, {}))
                    if k is not None:
                        out.setdefault(k, []).append(nm)
                return out

            def look(r):
                if ty == "npc":
                    # The first model, the size and the recolours: Jagex
                    # re-dressed npcs (the models after the first) without
                    # making them someone else.
                    if r.get("model1") in (None, "default"):
                        return None
                    return (r.get("model1"), r.get("size"),
                            tuple(sorted((k, v) for k, v in r.items()
                                         if k.startswith("recol") and k != "recolall")))
                sig = tuple(sorted((k, v) for k, v in r.items()
                                   if k.startswith(("model", "recol", "retex")) or k == "size"))
                return sig if any(k.startswith("model") for k, _ in sig) else None

            def named_look(r):
                s = look(r)
                dn = r.get("name")
                return None if s is None or dn in (None, "", "null", "default") else (dn, s)

            keys = [named_look] + ([look] if ty == "npc" else [])
            for key in keys:
                tree_k = first_by(tree, tree_ids, key)
                mine_k = first_by(mine, mine_ids, key)
                for k, olds in sorted(mine_k.items()):
                    if len(olds) != 1 or olds[0] in rename or k not in tree_k:
                        continue
                    new = next((n for n in tree_k[k] if n not in taken
                                and n not in mine_ids.values() and n not in RESERVED), None)
                    if new is None:
                        continue
                    rename[olds[0]] = new
                    taken.add(new)
                    count += 1
            by_look = count - by_id - by_name
        report.append("  names: %-9s %6d of %6d take the tree's name (%d by id, %d by a "
                      "display name unique on both sides, %d by look)"
                      % (ty, count, len(mine_ids), by_id, count - by_id - by_look, by_look))
    mine_ifs = read_ids(os.path.join(scratch, "pack", rev, "3_interfaces.pack"))
    tree_ifs = read_ids(os.path.join(name_ids.tree_pack(content), "3_interfaces.pack"))
    named = coms = 0
    taken = set()
    for i, old in sorted(mine_ifs.items()):
        new = tree_ifs.get(i)
        if new is None or new in taken or new in RESERVED:
            continue
        a = interface_blocks(os.path.join(scratch, "interfaces", old + ".if"),
                             os.path.join(scratch, "interfaces", old + ".compack"))
        tree_if = name_ids.asset_path(content, "interfaces", new)
        b = interface_blocks(tree_if + ".if", tree_if + ".compack")
        same = [c for c in a if c in b and a[c][1:] == b[c][1:]]
        if not a or 2 * len(same) < len(a):
            continue
        rename[old] = new
        taken.add(new)
        named += 1
        for c in same:
            if a[c][0] != b[c][0]:
                rename["%s:%s" % (old, a[c][0])] = "%s:%s" % (new, b[c][0])
                rename[(old, a[c][0])] = b[c][0]
                coms += 1
    report.append("  names: interface %6d of %6d take the tree's name (%d components)"
                  % (named, len(mine_ifs), coms))
    stated = stated_names(content, rev, mine_ifs, rename)
    if stated:
        report.append("  names: %d stated in pack/%s/%s" % (stated, rev, NAMES_FILE))
    return rename


# A revision's own statement of what one of its records is, where no rule above
# can see it (OS1's game frame is the tree's `toplevel` in role, not in shape):
# pack/<rev>/names.ini, hand-written.
#
#   [interface]
#   interface_548 = toplevel
#   [component]
#   interface_548:com_92 = chatmodal
NAMES_FILE = "names.ini"


def stated_names(content, rev, mine_ifs, rename):
    path = os.path.join(content, "pack", rev, NAMES_FILE)
    if not os.path.isfile(path):
        return 0
    section = None
    count = 0
    applied = set()
    known = set(mine_ifs.values())
    for n, raw in enumerate(read_lines(path), 1):
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        old, eq, new = (x.strip() for x in line.partition("="))
        if not eq or not old or not new:
            die("%s:%d: want `<unpack name> = <name>`" % (path, n))
        if section == "interface":
            if old not in known and new in known:
                # Already the unpack's name (`--names` gave it): stated before.
                applied.add(old)
                count += 1
                continue
            if old not in known:
                die("%s:%d: %s is not one of this revision's interfaces" % (path, n, old))
            other = [k for k, v in rename.items() if v == new and k != old and k in known]
            if other or (new in known and new != old):
                die("%s:%d: %s is already this revision's name for %s"
                    % (path, n, new, (other or [new])[0]))
            rename[old] = new
        elif section == "component":
            group, colon, com = old.partition(":")
            if colon and group in applied:
                count += 1
                continue
            if not colon or group not in known:
                die("%s:%d: %s is not `<interface>:<component>`" % (path, n, old))
            rename[old] = "%s:%s" % (rename.get(group, group), new)
            rename[(group, com)] = new
        else:
            die("%s:%d: a line outside [interface] / [component]" % (path, n))
        count += 1
    return count


def renamed_text(text, rename, interface=None):
    """`text` with every identifier in `rename` replaced; inside interface
    `interface`'s own files, its bare component names too."""
    def sub(m):
        tok = m.group(0)
        # `interface_589:5`: a component by number is the clientscript codec's
        # id form (it reads it lexically, in a hook's argument list too); a
        # renamed group before it would no longer encode.
        if text[m.end():m.end() + 1] == ":" and text[m.end() + 1:m.end() + 2].isdigit():
            return tok
        if tok in rename:
            return rename[tok]
        group, colon, com = tok.partition(":")
        if colon:
            if tok in rename:
                return rename[tok]
            return rename.get(group, group) + ":" + com
        if interface is not None and (interface, tok) in rename:
            return rename[(interface, tok)]
        return tok
    return IDENT.sub(sub, text)


def unnamed_files(content, rev, out):
    """Files under `<kind>/<rev>/` of every asset kind that `out` (a plan)
    does not write: what a run of the tree's own revision leaves. Every group
    the revision stores is in `out`, written or found unchanged."""
    stale = []
    for kind in sorted(KIND_OF_PACK.values()):
        root = os.path.join(content, kind, rev)
        if not os.path.isdir(root):
            continue
        for rel in rel_files(root):
            path = "%s/%s/%s" % (kind, rev, rel)
            if path not in out and not os.path.basename(rel).startswith("."):
                stale.append(path)
    return stale


def seed_names(names_dir, pack_dir):
    """The unpack's names, before it runs: every asset pack file of `names_dir`
    as `id=name` lines (with any hashname/hashcode field), its `file("...")`
    dropped, so the unpack names each group as that folder does and writes
    its files under the name, where this command finds them. The dedupe then
    decides where they are stored. `cache_upgrade.py` gives the name merge's
    folder; a re-unpack of a revision gives the revision's own."""
    if not os.path.isdir(names_dir):
        die("--names %s is not a directory" % names_dir)
    os.makedirs(pack_dir, exist_ok=True)
    for pack_name in sorted(os.listdir(names_dir)):
        m = PACK_FILE.match(pack_name)
        if not m or pack_name[:-len(".pack")] not in KIND_OF_PACK:
            continue
        lines = []
        for line in read_lines(os.path.join(names_dir, pack_name)):
            e = LINE.match(line.replace(" = ", "=", 1))
            if e:
                lines.append("%s=%s%s" % (e.group(1), e.group(2), FILE_FIELD.sub("", e.group(3)).rstrip()))
        with open(os.path.join(pack_dir, pack_name), "w", encoding="latin-1") as f:
            f.write("\n".join(lines) + "\n")


def unpack(cachepack, cache, rev, scratch, names=None):
    """`cachepack unpack --rev <rev> --assets` of `cache` into `scratch`, its
    groups named by the pack folder `names` when given (seed_names)."""
    if not os.access(cachepack, os.X_OK):
        die("no cachepack at %s (make -C 3rd/rscache/tools)" % cachepack)
    if names:
        seed_names(names, os.path.join(scratch, "pack", rev))
    # From the cache's parent, by its base name: meta.ini records the
    # `--cache` argument, so the unpack is the same bytes whichever
    # directory and spelling the command is run with.
    run = subprocess.run(
        [os.path.abspath(cachepack), "unpack", "--cache", os.path.basename(cache),
         "--rev", rev, "--src", scratch, "--assets"],
        cwd=os.path.dirname(cache),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if run.returncode != 0:
        sys.stdout.write(run.stdout[-4000:])
        die("cachepack unpack of %s failed (exit %d)" % (rev, run.returncode))


def manifest_text(header, entries):
    return header + "\n" + "".join("%s  %s\n" % (h, rel) for rel, h in sorted(entries.items()))


def read_manifest(path):
    if not os.path.isfile(path):
        return None, {}
    lines = read_lines(path)
    entries = {}
    for line in lines[1:]:
        digest, _, rel = line.partition("  ")
        entries[rel] = digest
    return lines[0] if lines else "", entries


def read_curated(path):
    """{path: sha256 of the tree's text} of a revision's assets.curated."""
    if not os.path.isfile(path):
        return {}
    out = {}
    for line in read_lines(path)[1:]:
        digest, _, rel = line.partition("  ")
        if rel:
            out[rel] = digest
    return out


def curated_text(rev, entries):
    return ("# assets.curated rev=%s: text the tree authored over the unpack; the manifest "
            "keeps the unpack's sha256\n" % rev
            + "".join("%s  %s\n" % (h, rel) for rel, h in sorted(entries.items())))


def write_curated(content, rev, entries):
    path = os.path.join(content, "pack", rev, CURATED)
    if not entries:
        if os.path.isfile(path):
            os.remove(path)
        return
    text = curated_text(rev, entries)
    if not os.path.isfile(path) or open(path, encoding="utf-8").read() != text:
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)


def differences(content, entries, curated=None, curate=False):
    """What differs from the manifest: a file that is neither the unpack's
    (its manifest line) nor the tree's recorded curated text, or with
    `curate` a text file of any content (it is about to be recorded)."""
    out = []
    curated = curated or {}
    for rel, digest in sorted(entries.items()):
        path = os.path.join(content, rel)
        if not os.path.isfile(path):
            out.append("removed  " + rel)
            continue
        have = file_hash(path)
        if have == digest or curated.get(rel) == have:
            continue
        if curate and rel.endswith(TEXT_SUFFIXES):
            continue
        out.append("edited   " + rel)
    return out


def content_hash(src):
    if isinstance(src, bytes):
        return hashlib.sha256(src).hexdigest()
    return file_hash(src)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rev", required=True,
                    help="the cachepack profile (osrs1), and the world it files: `cachepack "
                         "unpack --rev` writes the revision's world, pack/<rev>/")
    ap.add_argument("--cache", required=True, help="the cache directory")
    ap.add_argument("--content", required=True, help="the content tree")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--force", action="store_true",
                    help="overwrite written files that no longer match the manifest (text "
                         "pack/<rev>/assets.curated records is curated, kept; with --own, "
                         "replace the tree's files that differ from the unpack)")
    ap.add_argument("--check", action="store_true",
                    help="verify the written files against the manifest; write nothing")
    ap.add_argument("--names", metavar="PACKDIR",
                    help="the tree's own revision (--own): a pack folder whose lines name the "
                         "groups (`id=name`, its file() dropped): the unpack takes its names "
                         "from there, not the cache's. A revision of its own derives its names "
                         "from its unpack, so there it is --stems (a line it names otherwise "
                         "is listed)")
    ap.add_argument("--stems", metavar="PACKDIR",
                    help="like --names for where a group is stored only: a group this "
                         "revision stores keeps the file stem that folder's line gives it; "
                         "the names are the unpack's. A revision of its own defaults to its "
                         "committed pack/<rev>/, so a re-unpack reproduces it")
    ap.add_argument("--unpacked", metavar="DIR",
                    help="an unpack `cachepack unpack --rev <rev> --assets` already wrote; "
                         "read, not run (nor removed)")
    ap.add_argument("--earlier-cache", action="append", default=[], metavar="REV=CACHE",
                    help="an earlier revision's cache (default: cache.<rev> beside tools/): "
                         "its file ids, and its unpack when it keeps no manifest")
    ap.add_argument("--earlier-unpacked", action="append", default=[], metavar="REV=DIR",
                    help="an unpack of an earlier revision that keeps no manifest, named by its "
                         "pack folder (`cachepack unpack --assets` after seeding pack/<rev>/ as "
                         "--names does): read, not run")
    ap.add_argument("--changed-from", metavar="CACHE",
                    help="an older cache of the same revision: with --own, a group whose "
                         "bytes it has keeps the tree's files, a changed one is written")
    ap.add_argument("--curate", action="store_true",
                    help="a revision of its own: every text file (.if, .compack, .cs2) the tree "
                         "keeps that differs from the unpack is curated text, kept and recorded "
                         "in pack/<rev>/assets.curated (the manifest keeps the unpack's value)")
    ap.add_argument("--own", action="store_true",
                    help="the revision is the tree's own (meta.ini rev_name, which is "
                         "assumed when --rev is it): asset folders and pack lines only")
    args = ap.parse_args()

    content = os.path.abspath(args.content)
    if not os.path.isdir(content):
        die("%s is not a directory" % args.content)
    own = args.own
    if not own and os.path.isfile(os.path.join(content, "meta.ini")):
        try:
            own = name_ids.tree_rev(content) == args.rev
        except ValueError:
            pass
    manifest_path = os.path.join(content, "pack", args.rev, MANIFEST)
    # The tree's own revision keeps no manifest: its folders are the tree's,
    # edited by hand (a script's local names), and never replaced (main).
    _, old = read_manifest(manifest_path) if not own else (None, {})
    old = {rel: h for rel, h in old.items() if not unrecorded(args.rev, rel)}
    old_curated = read_curated(os.path.join(content, "pack", args.rev, CURATED)) if not own else {}
    if own and args.check:
        die("--check reads pack/%s/%s; the tree's own revision has none" % (args.rev, MANIFEST))

    if args.check:
        if not old:
            die("%s does not exist" % manifest_path)
        bad = differences(content, old, old_curated)
        for line in bad[:20]:
            print(line)
        if bad:
            die("%d file(s) do not match %s" % (len(bad), manifest_path))
        print("content_assets: %d file(s) match %s (%d of them curated text, %s)"
              % (len(old), manifest_path, len(old_curated), CURATED))
        return

    bad = differences(content, old, old_curated, args.curate)
    if bad and not args.force:
        for line in bad[:20]:
            print(line)
        die("%d file(s) this command wrote were changed since; the unpack is not "
            "edited by hand. Pass --force to write them again" % len(bad))

    if not args.unpacked and not os.access(args.cachepack, os.X_OK):
        die("no cachepack at %s (make -C 3rd/rscache/tools)" % args.cachepack)
    dat2 = os.path.join(args.cache, "main_file_cache.dat2")
    if not os.path.isfile(dat2):
        die("%s has no main_file_cache.dat2" % args.cache)
    header = "# assets.manifest rev=%s dat2_size=%d" % (args.rev, os.path.getsize(dat2))

    cache = os.path.abspath(args.cache)
    earlier = {}
    for spec in args.earlier_cache:
        r, eq, path = spec.partition("=")
        if not eq:
            die("--earlier-cache wants REV=CACHE, not %s" % spec)
        earlier[r] = os.path.abspath(path)
    for r in revisions_through(args.rev)[:-1]:
        earlier.setdefault(r, os.path.join(ROOT, "cache." + r))
        if not os.path.isfile(os.path.join(earlier[r], "main_file_cache.dat2")):
            die("no cache for %s at %s: the first-seen dedupe reads the earlier revisions' "
                "caches (--earlier-cache %s=<dir>)" % (r, earlier[r], r))
    seeds = {}
    if args.names and args.stems:
        die("--names already gives the stems; pass one of --names and --stems")
    names_dir, stems_dir = args.names, args.stems
    named = {}             # pack file -> {group id: the --names folder's name}
    if not own:
        # A revision of its own: every name its pack lines carry is derived
        # from its unpack (the unpack's, the tree's by tree_names and
        # names.ini, the cache's own hash), and its text is the unpack's put
        # through that rename. Its seed gives the stems alone: a seed's names
        # fed back into the unpack would make the unpack write them itself
        # (`toplevel:88` for `interface_548:88`, an interface's components no
        # longer the ones the rename knows). With no seed, a re-unpack keeps
        # where its committed pack folder stores each group.
        if names_dir:
            for pack_name in sorted(os.listdir(names_dir)):
                if PACK_FILE.match(pack_name) and pack_name[:-len(".pack")] in KIND_OF_PACK:
                    named[pack_name] = {g: n for g, (n, _) in line_files(
                        os.path.join(names_dir, pack_name), names=True).items()}
            stems_dir, names_dir = names_dir, None
        elif not stems_dir and os.path.isdir(os.path.join(content, "pack", args.rev)):
            stems_dir = os.path.join(content, "pack", args.rev)
    for folder, keep_names in ((names_dir, True), (stems_dir, False)):
        if not folder:
            continue
        for pack_name in sorted(os.listdir(folder)):
            if PACK_FILE.match(pack_name):
                lines = line_files(os.path.join(folder, pack_name), names=True)
                seeds[pack_name] = {g: (n if keep_names else None, f) for g, (n, f) in lines.items()}
    earlier_unpacked = {}
    for spec in args.earlier_unpacked:
        r, eq, path = spec.partition("=")
        if not eq:
            die("--earlier-unpacked wants REV=DIR, not %s" % spec)
        earlier_unpacked[r] = os.path.abspath(path)
    made = []
    if args.unpacked:
        scratch = os.path.abspath(args.unpacked)
        if not os.path.isdir(os.path.join(scratch, "pack", args.rev)):
            die("%s has no pack/%s/: not an unpack of --rev %s" % (args.unpacked, args.rev, args.rev))
    else:
        scratch = os.path.join(os.path.dirname(content), ".%s.unpack.%d" % (args.rev, os.getpid()))
        shutil.rmtree(scratch, ignore_errors=True)
        os.makedirs(scratch)
    try:
        if not args.unpacked:
            unpack(args.cachepack, cache, args.rev, scratch, names_dir)
        # An earlier revision with no manifest (one that was the tree's own:
        # its folders hold the tree's curated text) is compared by its unpack,
        # named by its committed pack folder (earlier_values).
        for r in revisions_through(args.rev)[:-1]:
            if r in earlier_unpacked or os.path.isfile(os.path.join(content, "pack", r, MANIFEST)):
                continue
            where = os.path.join(os.path.dirname(content), ".%s.earlier.%d" % (r, os.getpid()))
            shutil.rmtree(where, ignore_errors=True)
            os.makedirs(where)
            made.append(where)
            unpack(args.cachepack, earlier[r], r, where, os.path.join(content, "pack", r))
            earlier_unpacked[r] = where
        replace = set()
        curate = {}            # rel -> the tree's curated text, written in place of the unpack's
        carry = {}             # (earlier revision, rel) -> curated text its shared file takes
        folded = set()         # this revision's files no line names any more
        conflicts = []
        world_files = set()    # written, in no manifest: the world's own files, the dump
        out, report = plan(scratch, content, args.rev, cache, own, earlier, seeds,
                           os.path.abspath(args.changed_from) if args.changed_from else None,
                           replace, earlier_unpacked, curate, carry, folded, conflicts,
                           old_curated, args.curate, args.force, world_files)
        entries = {rel: content_hash(src) for rel, src in out.items()}
        wrote = 0
        kept = []
        for rel, src in sorted(out.items()):
            path = os.path.join(content, rel)
            if rel in curate:
                # Curated text over this group's unpack: the tree's, kept (or
                # carried here from another group with the same value).
                want = curate[rel]
                if not os.path.isfile(path) or open(path, "rb").read() != want:
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    with open(path, "wb") as f:
                        f.write(want)
                    wrote += 1
                elif own:
                    kept.append(rel)
                continue
            if os.path.isfile(path) and file_hash(path) == entries[rel]:
                continue
            if own and os.path.isfile(path) and rel not in old and not args.force \
                    and not rel.startswith("pack/") and rel not in replace:
                # The tree's own revision's files are the tree's: a script's
                # local names, an authored interface. The unpack does not
                # replace one it did not write (docs/CACHE_UPGRADE.md §6).
                kept.append(rel)
                continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            if isinstance(src, bytes):
                with open(path, "wb") as f:
                    f.write(src)
            else:
                shutil.copyfile(src, path)
            wrote += 1
        for rel in kept:
            del entries[rel]
        # The world's own files are no manifest's: the generator writes the
        # revconfig whole, and a made world keeps them by hand.
        for rel in world_files:
            entries.pop(rel, None)
        # Curated text a shared file of an earlier revision takes: written
        # there, and recorded as curated where that revision keeps a manifest
        # (its value stays the unpack's).
        carried = {}
        for (r, rel), data in sorted(carry.items()):
            path = os.path.join(content, rel)
            if open(path, "rb").read() != data:
                with open(path, "wb") as f:
                    f.write(data)
                wrote += 1
            carried.setdefault(r, {})[rel] = hashlib.sha256(data).hexdigest()
        for r, recs in sorted(carried.items()):
            if os.path.isfile(os.path.join(content, "pack", r, MANIFEST)):
                cur = read_curated(os.path.join(content, "pack", r, CURATED))
                cur.update(recs)
                write_curated(content, r, cur)
        # A file the previous run wrote that this one does not: gone from the
        # cache's unpack (or its group now names another group's file with
        # the same value), so gone from the tree.
        removed = 0
        # (A file the run wrote is not gone, recorded or not: the dump, a world's
        # own file an older manifest still listed.)
        for rel in sorted(set(old) - set(out)):
            path = os.path.join(content, rel)
            if os.path.isfile(path):
                os.remove(path)
                removed += 1
                parent = os.path.dirname(path)
                while parent != content and os.path.isdir(parent) and not os.listdir(parent):
                    os.rmdir(parent)
                    parent = os.path.dirname(parent)
        # The tree's own revision: a file of a group that now names another
        # group's file (an earlier revision's, or this one's first with the
        # value), its curated text, if any, carried there.
        if own:
            for rel in sorted(folded - set(out)):
                path = os.path.join(content, rel)
                if os.path.isfile(path):
                    os.remove(path)
                    removed += 1
                    parent = os.path.dirname(path)
                    while parent != content and os.path.isdir(parent) and not os.listdir(parent):
                        os.rmdir(parent)
                        parent = os.path.dirname(parent)
        if not own:
            write_curated(content, args.rev,
                          {rel: hashlib.sha256(data).hexdigest() for rel, data in curate.items()
                           if rel in entries and hashlib.sha256(data).hexdigest() != entries[rel]})
        if conflicts:
            print("content_assets: %d group(s) kept apart: their curated text differs from "
                  "the shared file's, first: %s" % (len(conflicts), ", ".join(conflicts[:5])))
        text = manifest_text(header, entries)
        if not own:
            os.makedirs(os.path.dirname(manifest_path), exist_ok=True)
            if not os.path.isfile(manifest_path) or open(manifest_path).read() != text:
                with open(manifest_path, "w", encoding="utf-8") as f:
                    f.write(text)
        for line in report:
            print(line)
        # A --names line whose name the run does not derive (written with the
        # derived one): a name its pack folder carries that its unpack does not
        # give any more.
        renamed = []
        for pack_name, by_id in sorted(named.items()):
            data = out.get("pack/%s/%s" % (args.rev, pack_name))
            if not isinstance(data, bytes):
                continue
            for line in data.decode("latin-1").split("\n"):
                e = LINE.match(line)
                if e and by_id.get(int(e.group(1)), e.group(2)) != e.group(2):
                    renamed.append("%s %s: %s, not %s" % (pack_name, e.group(1), e.group(2),
                                                          by_id[int(e.group(1))]))
        if renamed:
            print("content_assets: %d line(s) of --names %s name their group otherwise than "
                  "%s's unpack, written with the unpack's name, first: %s"
                  % (len(renamed), args.names, args.rev, "; ".join(renamed[:5])))
        if own:
            # What no line of the revision names any more (a group a later
            # unpack found an earlier cache had, a file an older unpack left):
            # listed, not removed, since the folders are the tree's.
            stale = unnamed_files(content, args.rev, out)
            if stale:
                print("content_assets: %d file(s) in the %s folders no line names, first: %s"
                      % (len(stale), args.rev, ", ".join(stale[:5])))
        if kept:
            print("content_assets: %d file(s) of the tree differ from the unpack and were kept "
                  "(--force replaces them), first: %s" % (len(kept), ", ".join(kept[:5])))
        if wrote or removed:
            print("content_assets: %s: wrote %d file(s), removed %d, of %d"
                  % (args.rev, wrote, removed, len(entries)))
        else:
            print("content_assets: %s unchanged (%d files)" % (args.rev, len(entries)))
    finally:
        if not args.unpacked:
            shutil.rmtree(scratch, ignore_errors=True)
        for where in made:
            shutil.rmtree(where, ignore_errors=True)


if __name__ == "__main__":
    main()
