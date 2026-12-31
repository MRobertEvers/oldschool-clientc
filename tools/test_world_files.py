#!/usr/bin/env python3
"""A world's record files are the files its lists name, wherever they are.

The packer takes a list of files per type (`pack/<world>/<type>.packsources`)
and decides nothing by a file's folder: which records a world's client holds
comes from its id tables and the revision's cache (cp_pack.c client_member),
and each is encoded from what its block states (client_view_finish). This test
holds it to that on a small tree it writes (every config type, two records
each, packed from text into the revision's cache; no Jagex cache is read):

  1. the world's record files moved to ARBITRARY paths (every one of the 20
     types; one under an area folder of the world, one under another world's
     folder, its own records' file too) and the lists naming them there: the
     world's client is byte for byte the same; so is the revision's own (exact)
     client with ITS files moved;
  2. a name, an op and a param the cache does not state, edited into the
     world's file of a loc, an npc and an obj: exactly those three config
     groups change, the world's client decodes with the edits, and each
     record's file-mate is as it was;
  3. the same op and param in the REVISION's own file: its build is refused,
     each line named by file:line (a labelled revision's client is Jagex's
     cache: such a change is made in a world);
  4. a listed file taken out of a world's list: the build is refused, naming
     each record the id tables give the world and no listed file states; a
     type whose list names no file at all is refused too.

    python3 tools/test_world_files.py --cachepack 3rd/rscache/tools/cachepack/cachepack
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402

FAILS = []
REV = "osrs243"
WORLD = "fxw"
# Each config type's group in the config index, and two records with the
# keys they state (every other key is written `key=default`).
TYPES = (
    ("underlay", 1, [("fx_underlay_a", {"colour": "0x282820"}), ("fx_underlay_b", {"colour": "0xB7D49A"})]),
    ("idk", 3, [("fx_idk_a", {"model1": "246", "bodypart": "1"}), ("fx_idk_b", {"model1": "28515", "bodypart": "2"})]),
    ("overlay", 4, [("fx_overlay_a", {"colour": "0xAAAAAA"}), ("fx_overlay_b", {"colour": "0x444444"})]),
    ("inv", 5, [("fx_inv_a", {"size": "8"}), ("fx_inv_b", {"size": "3"})]),
    ("loc", 6, [("fx_loc_a", {"name": "Door", "models": "7434", "op1": "Open"}),
                ("fx_loc_b", {"name": "Crate", "models": "7435", "width": "2"})]),
    ("enum", 8, [("fx_enum_a", {"inputtype": "int", "outputtype": "int", "val": "0,5", "default": "0"}),
                 ("fx_enum_b", {})]),
    ("npc", 9, [("fx_npc_a", {"name": "Guard", "model1": "6318", "op1": "Talk-to"}),
                ("fx_npc_b", {"name": "Cow", "model1": "8236"})]),
    ("obj", 10, [("fx_obj_a", {"name": "Bread", "model": "2512", "cost": "4"}),
                 ("fx_obj_b", {"name": "Cake", "model": "2513"})]),
    ("param", 11, [("fx_param", {"type": "int", "default": "0"}), ("fx_param_b", {"type": "int", "default": "1"})]),
    ("seq", 12, [("fx_seq_a", {"frame": "971243521,30"}), ("fx_seq_b", {"frame": "971309057,30"})]),
    ("spotanim", 13, [("fx_spotanim_a", {"model": "16931"}), ("fx_spotanim_b", {"model": "62689"})]),
    ("varbit", 14, [("fx_varbit_a", {"basevar": "fx_varp", "startbit": "0", "endbit": "3"}),
                    ("fx_varbit_b", {"basevar": "fx_varp", "startbit": "4", "endbit": "7"})]),
    ("varp", 16, [("fx_varp", {}), ("fx_varp_b", {"clientcode": "1"})]),
    ("varc", 19, [("fx_varc_a", {}), ("fx_varc_b", {})]),
    ("hitsplat", 32, [("fx_hitsplat_a", {"text": "%1", "duration": "50"}), ("fx_hitsplat_b", {})]),
    ("healthbar", 33, [("fx_healthbar_a", {"opcode2": "250", "sprite_a": "2176", "sprite_b": "2177"}),
                       ("fx_healthbar_b", {})]),
    ("struct", 34, [("fx_struct_a", {"param": "fx_param,3"}), ("fx_struct_b", {})]),
    ("mapelement", 35, [("fx_mapelement_a", {"sprite": "1454", "flags": "3"}), ("fx_mapelement_b", {})]),
    ("dbrow", 38, [("fx_row_a", {"table": "fx_table"}), ("fx_row_b", {"table": "fx_table"})]),
    ("dbtable", 39, [("fx_table", {}), ("fx_table_b", {})]),
)
GROUP = {t: g for t, g, _ in TYPES}
# The world's own client records (not in the revision's cache), pinned in its
# id tables after the cache's ids.
OWN = {"loc": ("fx_world_loc", 2, {"name": "Well", "models": "7436", "op1": "Look-in"})}


def check(cond, what, detail=""):
    print(("ok   " if cond else "FAIL ") + what + ("" if cond or not detail else ": " + detail))
    if not cond:
        FAILS.append(what)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(text.encode("latin-1"))


def read(path):
    with open(path, "rb") as f:
        return f.read().decode("latin-1")


def run(cmd, what, want_rc=0):
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = proc.stdout.decode("latin-1")
    ok = (proc.returncode == 0) == (want_rc == 0)
    if not ok:
        print(out[-3000:])
    check(ok, "%s (exit %d)" % (what, proc.returncode))
    return out


def groups(cache):
    """{"index/group": sha1 of the stored container} of a dat2 folder."""
    out = {}
    with open(os.path.join(cache, "main_file_cache.dat2"), "rb") as dat:
        data = dat.read()
    for name in os.listdir(cache):
        if not name.startswith("main_file_cache.idx"):
            continue
        index = int(name[len("main_file_cache.idx"):])
        idx = open(os.path.join(cache, name), "rb").read()
        for g in range(len(idx) // 6):
            e = idx[g * 6:g * 6 + 6]
            size = (e[0] << 16) | (e[1] << 8) | e[2]
            sector = (e[3] << 16) | (e[4] << 8) | e[5]
            if sector == 0:
                continue
            body = bytearray()
            head = 10 if g > 0xFFFF else 8
            while len(body) < size:
                block = data[sector * 520:sector * 520 + 520]
                take = min(size - len(body), 520 - head)
                body += block[head:head + take]
                sector = int.from_bytes(block[6:9] if head == 10 else block[4:7], "big")
            out["%d/%d" % (index, g)] = hashlib.sha1(bytes(body)).hexdigest()
    return out


def differ(a, b):
    return sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))


def block(text, name):
    """The lines of record `name`'s block in `text` (its header first)."""
    out, on = [], False
    for line in text.splitlines():
        if line.startswith("["):
            on = line == "[%s]" % name
        if on and line.strip():
            out.append(line)
    return out


def set_key(text, name, key, value):
    """`text` with record `name`'s `key=` line stating `value` (the dump
    states every key, so the line is there)."""
    lines = text.split("\n")
    on = False
    for i, line in enumerate(lines):
        if line.startswith("["):
            on = line == "[%s]" % name
        elif on and line.startswith(key + "="):
            lines[i] = "%s=%s" % (key, value)
            return "\n".join(lines)
    raise AssertionError("[%s] states no %s=" % (name, key))


def line_of(path, name, key):
    """The 1-based line of record `name`'s `key=` line in `path` (its header
    line for key None)."""
    on = False
    for n, line in enumerate(read(path).split("\n"), 1):
        if line.startswith("["):
            on = line == "[%s]" % name
            if on and key is None:
                return n
        elif on and key is not None and line.startswith(key + "="):
            return n
    raise AssertionError("[%s] states no %s= in %s" % (name, key, path))


# ---- the tree ----

KEYS = {}   # type -> [(key, kind)], from `cachepack keys` (build_tree)


def whole_block(t, name, stated=None):
    """A record's block, every key of its type stated (`key=default` where
    the record sets nothing)."""
    stated = stated or {}
    out = ["[%s]" % name]
    for key, kind in KEYS[t]:
        if key in stated:
            out.append("%s=%s" % (key, stated[key]))
        elif kind == "indexed" and key + "1" in stated:
            out.append("%s1=%s" % (key, stated[key + "1"]))
        else:
            out.append(key + "=default")
    return "\n".join(out) + "\n\n"


def rev_home(t):
    """Where the revision keeps type t's records."""
    return content_layout.home("areas/area_fx", REV, "fx.%s" % t)


def table_text(world, t, lines):
    return ("// The %s world's %s ids: `id=name` pinned (its client holds it), "
            "`name` alone server-only.\n" % (world, t) + "".join(l + "\n" for l in lines))


def world_tables(root, world, own):
    """The world's id tables, pack/<world>/<type>.pack: every name the
    revision's table has, restated, and its own client records pinned."""
    for t, _g, _r in TYPES:
        lines = [l for l in read(os.path.join(root, "pack", REV, "%s.pack" % t)).splitlines()
                 if l and not l.startswith("//")]
        if t in own:
            name, ident, _text = own[t]
            lines.append("%d=%s" % (ident, name))
        write(os.path.join(root, "pack", world, "%s.pack" % t), table_text(world, t, lines))


def statement_lines(root, world):
    """A world's [statements] (docs/PACK_REVCONFIG.md; required: no folder is
    read for one): every `<n>_<kind>.groups` of pack/<rev>/ by n, then the
    other statements the revision's folder has, each named by its path from
    the world's folder, and the stored orders the unpack wrote
    (`all.<type>.order`, read only as stated). No raw config group here, so no
    .memberpack line."""
    d = os.path.join(root, "pack", REV)
    groups = sorted((f for f in os.listdir(d) if re.match(r"^\d+_[a-z]+\.groups$", f)),
                    key=lambda f: int(f.split("_", 1)[0]))
    extra = [f for f in ("5_maps.xteas.json", "8_sprites.encoding", "12_clientscripts.long.vars", "client.crcs")
             if os.path.isfile(os.path.join(d, f))]
    at = "" if world == REV else "../%s/" % REV
    cfg = os.path.join(root, "configs", REV)
    orders = sorted(f for f in os.listdir(cfg) if re.match(r"^all\.[a-z]+\.order$", f)) \
        if os.path.isdir(cfg) else []
    return ("".join("%s = %s%s\n" % (f, at, f) for f in groups + extra)
            + "".join("%s = ../../configs/%s/%s\n" % (f, REV, f) for f in orders))


def revconfig(root, world):
    d = os.path.join(root, "pack", world)
    for half in ("client", "server"):
        write(os.path.join(d, "2_configs.%s.pack" % half),
              "".join("%d = %s @ %s.pack\n" % (g, t, t) for t, g, _ in TYPES))
    write(os.path.join(d, "pack_revconfig_%s.ini" % world),
          "[pack]\nrevision = 243\nepoch = dat2\n\n[ids]\nwide = none\n\n"
          "[sources]\ncontent = ../..\nrev = %s\n\n%s"
          "[dat2_pack:client]\nmaster_index = 255\n2 = 2_configs.client.pack\n\n"
          "[dat2_pack:server]\nmaster_index = 255\n2 = 2_configs.server.pack\n"
          % (REV, "[statements]\n%s\n" % statement_lines(root, world)))
    write(os.path.join(d, "script.packsources"), "// scripts\n")
    write(os.path.join(d, "spawn.packsources"), "// spawns\n")


def lists(root, world, files):
    for t, _g, _r in TYPES:
        write(os.path.join(root, "pack", world, "%s.packsources" % t),
              "// The .%s record files the %s world builds.\n" % (t, world) +
              "".join(p + "\n" for p in files.get(t, [])))


def build_tree(cp, work):
    """The revision's cache packed from text; the content tree: its dump in
    the revision's home files, the revision's lists, and a world over it whose
    lists name the same files and its own."""
    keys_out = subprocess.check_output([cp, "keys", "--rev", REV]).decode()
    keys = KEYS
    for line in keys_out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            keys.setdefault(parts[0], []).append((parts[1], parts[2]))
    meta = "[cache]\ngame = 1\nepoch = 2\nrevision = 243\nquirks = 0\nrev_name = %s\n" % REV
    src = os.path.join(work, "src")
    root = os.path.join(work, "content")

    whole = whole_block
    write(os.path.join(src, "meta.ini"), meta)
    for t, _g, records in TYPES:
        body = "".join(whole(t, name, stated) for name, stated in records)
        table = "".join("%d=%s\n" % (i, n) for i, (n, _s) in enumerate(records))
        write(os.path.join(src, content_layout.home("fx", REV, "all." + t)), body)
        write(os.path.join(src, "pack", REV, "%s.pack" % t), table)
        write(os.path.join(src, "pack", REV, "%s.packsources" % t), content_layout.home("fx", REV, "all." + t) + "\n")
        # the revision's id tables: an unpack keeps the names it finds
        write(os.path.join(root, "pack", REV, "%s.pack" % t),
              table_text(REV, t, ["%d=%s" % (i, n) for i, (n, _s) in enumerate(records)]))
    write(os.path.join(src, "pack", REV, "script.packsources"), "// nothing\n")
    # The text tree's world: its content root and profile; it reads no statement.
    src_revconfig = os.path.join(src, "pack", REV, "pack_revconfig_%s.ini" % REV)
    write(src_revconfig, "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % REV)
    cache = os.path.join(work, "cache")
    types = ",".join(t for t, _g, _r in TYPES)
    run([cp, "pack", "--revconfig", src_revconfig, "--out", cache, "--types", types],
        "the revision's cache packs from text")
    # The raw dump, the stored orders, client.crcs; and the statements of how
    # the cache stores its groups (what an exact build restates).
    run([cp, "unpack", REV, cache, "--src", root], "the revision's cache unpacks")
    old = os.path.join(work, "old")
    run([cp, "unpack", "--cache", cache, "--rev", REV, "--src", old, "--types", types],
        "the cache's group statements")
    write(os.path.join(root, "pack", REV, "2_configs.groups"), read(os.path.join(old, "pack", REV, "2_configs.groups")))
    write(os.path.join(root, "meta.ini"), meta)
    dump = content_layout.unpack_dir(REV)
    revconfig(root, REV)
    # The cache as an exact build states it (the text-packed one stores its
    # containers otherwise; Jagex's cache is what an exact build reproduces,
    # and so is this), built from the dump: its client.crcs, which the
    # revision's own build checks and a world's membership reads.
    boot = "boot/%s" % REV
    for t, _g, _r in TYPES:
        write(os.path.join(root, boot, "all." + t), read(os.path.join(root, dump, "all." + t)))
    lists(root, REV, {t: ["%s/all.%s" % (boot, t)] for t, _g, _r in TYPES})
    os.remove(os.path.join(root, "pack", REV, "client.crcs"))
    exact = os.path.join(work, "exact")
    run([cp, "pack", "--revconfig", "%s/pack/%s/pack_revconfig_%s.ini" % (root.replace(os.sep, "/"), REV, REV),
         "--output", "client", "--out", exact, "--exact"], "the revision's cache as an exact build states it")
    shutil.rmtree(os.path.join(root, dump))
    run([cp, "unpack", REV, exact, "--src", root] +
        sum((["--organized", os.path.join(root, "pack", REV, "%s.packsources" % t)] for t, _g, _r in TYPES), []),
        "its client.crcs")
    revconfig(root, REV)  # its [statements] now name the client.crcs too
    # The revision's records in its home files, its lists naming them.
    for t, _g, _r in TYPES:
        write(os.path.join(root, rev_home(t)),
              "// The fixture's %s records.\n\n" % t + read(os.path.join(root, boot, "all." + t)))
        os.remove(os.path.join(root, boot, "all." + t))
    shutil.rmtree(os.path.join(root, dump), ignore_errors=True)
    lists(root, REV, {t: [rev_home(t)] for t, _g, _r in TYPES})
    world_tables(root, WORLD, OWN)
    revconfig(root, WORLD)
    files = {t: [rev_home(t)] for t, _g, _r in TYPES}
    for t, (name, _ident, stated) in OWN.items():
        own = "elsewhere/%s/own.%s" % (WORLD, t)
        write(os.path.join(root, own), "// The %s world's own %s records.\n\n" % (WORLD, t) + whole(t, name, stated))
        files[t] = sorted(files[t] + [own])
    lists(root, WORLD, files)
    return root


def pack(cp, root, world, out, what, want_rc=0):
    """The world's client from nothing (--exact). Returns (groups or None, output)."""
    shutil.rmtree(out, ignore_errors=True)
    text = run([cp, "pack", "--revconfig", "%s/pack/%s/pack_revconfig_%s.ini" % (root.replace(os.sep, "/"), world, world),
                "--output", "client", "--out", out, "--exact"], what, want_rc)
    ok = want_rc == 0 and os.path.isfile(os.path.join(out, "main_file_cache.dat2"))
    return (groups(out) if ok else None), text


def decoded(cp, root, cache, work, label, types):
    """The client's records of `types` as text, by the revision's names."""
    u = os.path.join(work, "u_" + label)
    shutil.rmtree(u, ignore_errors=True)
    for t in set(types) | {"param"}:
        own = OWN.get(t)
        names = "".join(l + "\n" for l in read(os.path.join(root, "pack", REV, "%s.pack" % t)).splitlines()
                        if l and not l.startswith("//"))
        names += "%d=%s\n" % (own[1], own[0]) if own else ""
        write(os.path.join(u, "pack", REV, "%s.pack" % t), names)
    run([cp, "unpack", "--cache", cache, "--rev", REV, "--src", u, "--types", ",".join(types)],
        "  decode %s's client (%s)" % (label, ",".join(types)))
    # The unpack's records are its dump (content_layout.unpack_dir).
    dump = os.path.join(u, content_layout.unpack_dir(REV))
    return {t: read(os.path.join(dump, "all." + t)) if os.path.isfile(os.path.join(dump, "all." + t))
            else "" for t in types}


def move_lists(root, world, moves):
    """Each file of `moves` (old -> new path) moved and the world's lists
    naming it there."""
    for old, new in moves.items():
        write(os.path.join(root, new), read(os.path.join(root, old)))
    for t, _g, _r in TYPES:
        path = os.path.join(root, "pack", world, "%s.packsources" % t)
        write(path, "".join((moves.get(l, l)) + "\n" for l in read(path).splitlines()))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cachepack", required=True)
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder and print it")
    args = ap.parse_args()
    cp = os.path.abspath(args.cachepack)
    work = tempfile.mkdtemp(prefix="world_files_")
    try:
        root = build_tree(cp, work)
        pristine = os.path.join(work, "pristine")
        shutil.copytree(root, pristine)

        def fresh():
            shutil.rmtree(root)
            shutil.copytree(pristine, root)

        rev_base, _ = pack(cp, root, REV, os.path.join(work, "rev_base"), "the revision's own exact client builds")
        # 0. a revconfig with no [statements]: refused by name, nothing read from a folder
        ini = os.path.join(root, "pack", WORLD, "pack_revconfig_%s.ini" % WORLD)
        kept = read(ini)
        write(ini, re.sub(r"\[statements\]\n(?:[^\[\n][^\n]*\n|\n)*", "", kept))
        check("[statements]" not in read(ini), "0. the world's revconfig with its [statements] taken out")
        _g, out = pack(cp, root, WORLD, os.path.join(work, "nostate"),
                       "0. a revconfig with no [statements]: refused", 1)
        hit = [l for l in out.splitlines() if "no [statements] section" in l]
        check(any(("pack/%s/pack_revconfig_%s.ini" % (WORLD, WORLD)) in l.replace(os.sep, "/") for l in hit),
              "  ... naming the revconfig", hit[0] if hit else " | ".join(out.splitlines()[-3:]))
        write(ini, kept)
        base, _ = pack(cp, root, WORLD, os.path.join(work, "base"), "the world's client builds")
        check(base is not None and all("2/%d" % g in base for _t, g, _r in TYPES),
              "  ... holding a config group of every one of the %d types" % len(TYPES))
        own_name = OWN["loc"][0]
        u = decoded(cp, root, os.path.join(work, "base"), work, "base", ["loc"])["loc"]
        check(block(u, own_name)[1:2] == ["name=Well"], "  ... and the world's own loc [%s]" % own_name)

        # 1. arbitrary paths, every type
        def where(t, world):
            if t == "loc":
                return content_layout.home("areas/area_fx", world, "fx.loc")   # an area folder of the world
            if t == "npc":
                return content_layout.home("odd/place", "osrs1", "mobs.npc")   # another world's folder
            if t == "obj":
                return "models/%s/items.obj" % world                      # an asset folder
            return "anywhere/%s/%s/x.%s" % (world, t, t)
        moves = {rev_home(t): where(t, WORLD) for t, _g, _r in TYPES}
        moves["elsewhere/%s/own.loc" % WORLD] = "scripts/area_fx/%s/well.loc" % WORLD
        move_lists(root, WORLD, moves)
        before = {p: read(os.path.join(pristine, p)) for p in moves}
        moved, _ = pack(cp, root, WORLD, os.path.join(work, "moved"),
                        "1. the world's %d record files at other paths: the client builds" % len(moves))
        d = differ(base or {}, moved or {})
        check(moved is not None and not d, "  ... byte for byte the same client (%d groups)" % len(moved or {}),
              " ".join(d))
        check(all(read(os.path.join(root, p)) == before[p] for p in moves), "  ... the files it was moved from untouched")
        rev_moves = {rev_home(t): "elsewhere/%s/%s/r.%s" % (REV, t, t) for t, _g, _r in TYPES}
        move_lists(root, REV, rev_moves)
        rev_moved, _ = pack(cp, root, REV, os.path.join(work, "rev_moved"),
                            "   the revision's files at other paths: its own exact client builds")
        d = differ(rev_base or {}, rev_moved or {})
        check(rev_moved is not None and not d, "  ... byte for byte the same client", " ".join(d))

        # 2. name, op, param edits in the world's file of a loc, an npc and an obj
        edits = (("loc", "fx_loc_a", "fx_loc_b", "op2"), ("npc", "fx_npc_a", "fx_npc_b", "op2"),
                 ("obj", "fx_obj_a", "fx_obj_b", "op2"))
        for t, name, _mate, op in edits:
            path = os.path.join(root, where(t, WORLD))
            text = read(path)
            text = set_key(text, name, "name", "Pk10 " + name)
            text = set_key(text, name, op, "Pk10")
            text = set_key(text, name, "param", "fx_param,7")
            write(path, text)
        edited, _ = pack(cp, root, WORLD, os.path.join(work, "edited"),
                         "2. a name, an op and a param edited into the world's loc, npc and obj: the client builds")
        d = [k for k in differ(moved or {}, edited or {}) if not k.startswith("255/")]
        want = sorted("2/%d" % GROUP[t] for t, _n, _m, _o in edits)
        check(d == want, "  ... exactly the loc, npc and obj config groups differ", "differ %s, want %s" % (d, want))
        now = decoded(cp, root, os.path.join(work, "edited"), work, "edited", ["loc", "npc", "obj"])
        was = decoded(cp, root, os.path.join(work, "moved"), work, "moved", ["loc", "npc", "obj"])
        for t, name, mate, op in edits:
            b = block(now[t], name)
            check("name=Pk10 %s" % name in b, "  ... %s [%s]: the client says the new name" % (t, name))
            check("%s=Pk10" % op in b, "  ... %s [%s]: and the new %s" % (t, name, op))
            check(any(l.startswith("param=") and "7" in l and "default" not in l for l in b),
                  "  ... %s [%s]: and the param" % (t, name), " ".join(l for l in b if l.startswith("param")))
            check(block(now[t], mate) == block(was[t], mate), "  ... %s [%s]: its file-mate as it was" % (t, mate))

        # 3. the same in the revision's own file: refused, by file:line (a
        #    build stops at the first type it refuses: one build each)
        refused = (("loc", "fx_loc_a", "op2", "Pk10", "Jagex's cache does not state `op2`"),
                   ("npc", "fx_npc_a", "op2", "Pk10", "Jagex's cache does not state `op2`"),
                   ("obj", "fx_obj_a", "param", "fx_param,7", "param `fx_param`: Jagex's cache does not state it"))
        for t, name, key, value, said in refused:
            fresh()
            path = os.path.join(root, rev_home(t))
            write(path, set_key(read(path), name, key, value))
            _g, out = pack(cp, root, REV, os.path.join(work, "rev_refused"),
                           "3. %s=%s on the revision's %s [%s], which its cache does not state: refused"
                           % (key, value, t, name), 1)
            at = "%s:%d" % (rev_home(t), line_of(path, name, key))
            hit = [l for l in out.splitlines() if said in l and "[%s]" % name in l]
            check(any(at in l for l in hit), "  ... named at %s" % at,
              hit[0] if hit else "no such line: " + " | ".join(out.splitlines()[-4:]))

        # 4. a listed file taken out of the world's list: the backstop names
        #    every record the id tables give the world and no file states
        for t, cut, names in (("loc", "elsewhere/%s/own.loc" % WORLD, [own_name]),
                              ("loc", rev_home("loc"), ["fx_loc_a", "fx_loc_b"])):
            fresh()
            path = os.path.join(root, "pack", WORLD, "%s.packsources" % t)
            write(path, "".join(l + "\n" for l in read(path).splitlines() if l != cut))
            _g, out = pack(cp, root, WORLD, os.path.join(work, "cut"),
                           "4. %s out of the world's %s list: refused" % (cut, t), 1)
            for name in names:
                hit = [l for l in out.splitlines() if "%s [%s]" % (t, name) in l and "no file" in l]
                check(bool(hit), "  ... naming %s [%s]" % (t, name))
            check("have no statement in a listed file" in out, "  ... and saying why the build stops")
        # and a type whose list names no file at all: refused, naming the type
        fresh()
        write(os.path.join(root, "pack", WORLD, "npc.packsources"), "// nothing\n")
        _g, out = pack(cp, root, WORLD, os.path.join(work, "cut"), "4. the world's npc list naming no file: refused", 1)
        check("npc: nothing encodes it" in out, "  ... naming the type")

        # 5. membership is the world's id table and nothing else: a record a
        #    bare line names is the server's (its client unchanged); a record
        #    no line names is refused at its file and line
        fresh()
        own_path = os.path.join(root, "elsewhere", WORLD, "own.loc")
        enum_path = os.path.join(root, "elsewhere", WORLD, "server.enum")
        table = os.path.join(root, "pack", WORLD, "enum.pack")
        write(enum_path, whole_block("enum", "fx_server_enum"))
        write(table, read(table) + "fx_server_enum\n")
        lst = os.path.join(root, "pack", WORLD, "enum.packsources")
        write(lst, read(lst) + "elsewhere/%s/server.enum\n" % WORLD)
        bare, _ = pack(cp, root, WORLD, os.path.join(work, "bare"),
                       "5. a world enum its table names bare (server-only): the client builds")
        d = [k for k in differ(base or {}, bare or {}) if not k.startswith("255/")]
        check(bare is not None and not d, "  ... and is the client it was", " ".join(d))
        write(own_path, read(own_path) + whole_block("loc", "fx_stray_loc"))
        _g, out = pack(cp, root, WORLD, os.path.join(work, "stray"),
                       "5. a world loc no line of its table names: refused", 1)
        at = "elsewhere/%s/own.loc:%d" % (WORLD, line_of(own_path, "fx_stray_loc", None))
        hit = [l for l in out.splitlines() if "[fx_stray_loc]" in l and "no line of the world's id table" in l]
        check(any(at in l for l in hit), "  ... named at %s" % at,
              hit[0] if hit else "no such line: " + " | ".join(out.splitlines()[-4:]))
    finally:
        if args.keep:
            print("kept: " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("world files: %s" % ("all checks passed" if not FAILS else "%d failed" % len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
