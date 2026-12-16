#!/usr/bin/env python3
"""Regenerate a world's world map geography from its edited map squares.

The world map (the full-screen map, and the editor's map under the Squares
panel) is drawn at run time from cache table 18, one geography record per map
square: each tile's underlay, its overlays per plane, and the locs the map
draws as walls, scenery symbols and icons. The build carries the revision's
geography unchanged (worldmap/geography/<rev>/worldmapgeo_<group>.wmg), so a
floor painted or a loc or map icon placed in a world's square never reached
the world map. This tool writes the world's geography of a square,
worldmap/geography/<world>/worldmapgeo_<group>.wmg, for every square whose
world file differs from the revision's, and removes one that no longer
differs. It writes the world's line for the group itself (nothing regenerates
a world's pack files): pack/<world>/18_worldmapgeography.pack's line keeps its
id, name and hash and says file("<world>/worldmapgeo_<group>") while the
world's geography file is there, and file("<rev>/worldmapgeo_<group>") again
when it goes (tools/pack_lines.py set_file: only that field changes).

Which squares. A square's file is the one its pack line names: the world's is
what pack/<world>/5_maps.pack's line for mX_Z names, the revision's what
pack/<rev>/5_maps.pack's line names (<rev>: the world's revconfig `[sources]
rev`). A square whose two lines name the same file is the revision's; the
folder a file is in means nothing.

How a square is regenerated. Only the tiles that differ between the world's
square (maps/<its file>.jm2/.jl2) and the revision's (maps/<the revision's
file>.jm2/.jl2) are written again; every other tile keeps the
revision's geography text byte for byte. That keeps what Jagex's generator
decided for untouched tiles (bridges, roofs, the levels it shows) and needs
only its plain rules for the edited ones, measured against the revision's own
geography (`--measure`): a tile's underlay is its level-0 underlay; its
overlays are its overlays by level; its locs on a level are those of wall
shapes 0, 2, 3 and 9, and of shapes 10, 11 and 22 whose loc type has
`mapscene=` or `mapfunction=` (99.8% of level-0 tiles of the revision agree).
A tile on a bridge (level 1 links below) moves its levels, and is left as the
revision has it (said in the report).

The output is a function of its inputs only: the revision's and the world's
squares, the revision's geography, the compositemap (which squares map onto
themselves) and the loc records. `--state FILE` skips squares none of whose
inputs moved since the last run (size and mtime in nanoseconds; a file whose
mtime is within RACY_S of the state's own write is hashed, as the packers'
racy-file rule does); `--all` regenerates every square. Both give the same
bytes.

    python3 tools/worldmap_regen.py --content OSRS-Content/osrs-content --world torirs
        [--state build/sessions/<w>/worldmap_regen.state] [--all] [--quiet]
    python3 tools/worldmap_regen.py --content <tree> --measure [N]
"""
import argparse
import collections
import glob
import hashlib
import json
import os
import re
import sys
import time

RACY_S = 2.0
WALL_SHAPES = (0, 2, 3, 9)
SYMBOL_SHAPES = (10, 11, 22)
TILE_LINE = re.compile(r'(\d+) (\d+) (\d+): (.*)')
GEO_LINE = re.compile(r'(\d+): (.*)')


class Gap(Exception):
    pass


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack_lines  # noqa: E402


# ---- the content tree --------------------------------------------------------

def tree_rev(content):
    """The tree's revision (meta.ini rev_name)."""
    with open(os.path.join(content, "meta.ini"), encoding="utf-8") as f:
        for line in f:
            m = re.match(r'\s*rev_name\s*=\s*(\S+)', line)
            if m:
                return m.group(1)
    raise Gap("%s/meta.ini states no rev_name" % content)


def world_rev(content, world):
    """The world's revision: its revconfig's `[sources] rev` (the tree's
    rev_name when the world has none)."""
    path = os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world)
    section = None
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                s = line.split(";", 1)[0].strip()
                m = re.match(r'^\[(.+)\]$', s)
                if m:
                    section = m.group(1).strip()
                    continue
                m = re.match(r'^rev\s*=\s*(\S+)$', s)
                if section == "sources" and m:
                    return m.group(1)
    return tree_rev(content)


def square_files(content, world):
    """{square name mX_Z: (the file the world's line names, the file the
    revision's line names or None)} for every map square of the world's
    pack (a line with no file() names its group's name)."""
    def squares(w):
        path = os.path.join(content, "pack", w, "5_maps.pack")
        out = {}
        for name, (_ident, f) in pack_lines.read_files(path).items():
            if re.match(r'^m\d+_\d+$', name):
                out[name] = f if f is not None else name
        return out
    rev = world_rev(content, world)
    mine = squares(world)
    theirs = squares(rev) if rev != world else mine
    return {name: (f, theirs.get(name)) for name, f in mine.items()}


# Loc names to ids (symbol_locs fills it): a square the editor saved names a
# loc it placed by name (`0 8 35: thistle_haybales 10`), not by id.
LOC_IDS = {}


def loc_id(word, path):
    if word.lstrip("-").isdigit():
        return int(word)
    if word not in LOC_IDS:
        raise Gap("%s names loc %s, which no loc table names" % (path, word))
    return LOC_IDS[word]


def read_squares(path, locs):
    """{(level, x, y): fields} of a .jm2, or {(level, x, y): [(id, shape, rot)]}
    of a .jl2 (in file order; a loc named by its name is its id)."""
    out = collections.defaultdict(list) if locs else {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = TILE_LINE.match(line)
            if not m:
                continue
            key = (int(m.group(1)), int(m.group(2)), int(m.group(3)))
            words = m.group(4).split()
            if locs:
                out[key].append((loc_id(words[0], path), int(words[1]),
                                 int(words[2]) if len(words) > 2 else 0))
            else:
                out[key] = {w[0]: w[1:] for w in words}
    return out


def read_geography(path):
    """(header lines, {index: record text}) of a .wmg."""
    head = []
    tiles = {}
    with open(path, encoding="utf-8", newline="") as f:
        for line in f:
            m = GEO_LINE.match(line)
            if m:
                tiles[int(m.group(1))] = m.group(2).rstrip("\r\n")
            else:
                head.append(line.rstrip("\r\n"))
    return head, tiles


def write_geography(head, tiles):
    return "".join(l + "\n" for l in head) + "".join(
        "%d: %s\n" % (i, tiles[i]) for i in sorted(tiles))


def identity_squares(content, rev):
    """The squares the main compositemap draws onto themselves, whole (kind
    0, source = destination): the only records a square's tiles land in as
    they are."""
    path = os.path.join(content, "worldmap", "areas", rev, "compositemap.wmc")
    out = set()
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r'region\d+=(.*)', line.strip())
            if not m:
                continue
            v = [int(x) for x in m.group(1).split(",")]
            kind, srx, sry, scx, scy, drx, dry, dcx, dcy = v[0], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10]
            if kind == 0 and (srx, sry, scx, scy) == (drx, dry, dcx, dcy):
                out.add((srx, sry))
    return out


def loc_files(content, rev, world):
    """The loc record files the world builds from: what pack/<world>/
    loc.packsources names (the revision's homes and its dump, then the world's
    own), in list order; each with whether it is the world's own (configs/
    <world>/ or server/scripts/<world>/): a world's record states the type whole
    and replaces the revision's. Nothing is globbed."""
    out = []
    with open(os.path.join(content, "pack", world or rev, "loc.packsources"), encoding="utf-8") as f:
        for line in f:
            rel = line.strip()
            if not rel or rel.startswith(("//", ";", "#")):
                continue
            own = bool(world) and (rel.startswith("configs/%s/" % world) or
                                   rel.startswith("server/scripts/%s/" % world))
            out.append((os.path.join(content, rel), own))
    return out


def symbol_locs(content, rev, world):
    """The loc ids whose type has mapscene= or mapfunction=: the world's id
    table (pack/<world>/loc.pack, every loc it packs; the revision's with no
    world), then the files its list names."""
    ids = {}
    with open(os.path.join(content, "pack", world or rev, "loc.pack"), encoding="latin-1") as f:
        for line in f:
            i, sep, name = line.strip().split(" ", 1)[0].partition("=")
            if sep and i.isdigit():
                ids[name] = int(i)
    marked = {}

    def scan(path, replaces):
        name = None
        with open(path, encoding="latin-1") as f:
            for line in f:
                if line.startswith("["):
                    name = line.strip()[1:-1]
                    # The world's record states the type whole: what the
                    # revision's said is not inherited.
                    if replaces and name in ids:
                        marked[ids[name]] = False
                elif name is not None and (line.startswith("mapscene=") or line.startswith("mapfunction=")):
                    value = line.split("=", 1)[1].strip()
                    if name in ids and value not in ("default", "-1", ""):
                        marked[ids[name]] = True

    LOC_IDS.update(ids)
    files = loc_files(content, rev, world)
    for path, own in files:
        if not own:
            scan(path, False)
    for path, own in files:
        if own:
            scan(path, True)
    return {i for i, on in marked.items() if on}


# ---- a geography record ------------------------------------------------------

def parse_record(text):
    """{short, u, ov: [str|None per plane], ov_stated, lv, locs: [[str] per
    plane]}. A record reads back as written (format_record) until it is
    edited: the revision's records are not all in one canonical form (a tile
    with nothing but an underlay is now `s u59`, now `u59 lv2`, now
    `u59 lv2 ov:0`), so an untouched one keeps the form it has."""
    rec = {"u": 0, "ov": [], "ov_stated": False, "lv": 0, "locs": [], "short": False, "edited": False}
    for w in text.split():
        if w == "s":
            rec["short"] = True
        elif w.startswith("ov:"):
            rec["ov"] = [None if x == "0" else x for x in w[3:].split(",")]
            rec["ov_stated"] = True
        elif w.startswith("lv"):
            rec["lv"] = int(w[2:])
        elif w.startswith("u"):
            rec["u"] = int(w[1:])
        elif w.startswith("o"):
            rec["ov"] = ["%s;0;0" % w[1:]]
        elif w.startswith("L"):
            plane, _, body = w[1:].partition(":")
            plane = int(plane)
            while len(rec["locs"]) <= plane:
                rec["locs"].append([])
            rec["locs"][plane] = body.split(",") if body else []
        else:
            raise Gap("a geography field %r this tool does not know" % w)
    return rec


def empty_record():
    return {"u": 0, "ov": [], "ov_stated": False, "lv": 0, "locs": [], "short": True, "edited": True}


def format_record(rec):
    ov = list(rec["ov"])
    locs = list(rec["locs"])
    if rec["edited"]:
        while ov and ov[-1] is None:
            ov.pop()
        while locs and not locs[-1]:
            locs.pop()
    fits_short = not locs and len(ov) <= 1 and (not ov or (ov[0] is not None and ov[0].endswith(";0;0")))
    if rec["short"] and fits_short:
        out = "s u%d" % rec["u"]
        if ov:
            out += " o%s" % ov[0].split(";")[0]
        return out
    lv = max(rec["lv"], len(locs), 1)
    out = "u%d lv%d" % (rec["u"], lv)
    if ov or (rec["ov_stated"] and not rec["edited"]):
        out += " ov:" + ",".join("0" if o is None else o for o in ov)
    if locs:
        if rec["edited"]:
            while len(locs) < lv:
                locs.append([])
        out += "".join(" L%d:%s" % (p, ",".join(l)) for p, l in enumerate(locs))
    return out


# ---- a tile from a square ----------------------------------------------------

def tile_view(terrain, locs, symbols, x, y):
    """What the map draws of tile (x, y) of a square, by level: the level-0
    underlay, overlays and the drawn locs per level. `bridge`: level 1 links
    below, which moves the levels (left to the revision's record)."""
    u = int(terrain.get((0, x, y), {}).get("u", "0") or 0)
    ov = []
    lc = []
    for level in range(4):
        o = terrain.get((level, x, y), {}).get("o")
        ov.append(o)
        drawn = []
        for (i, shape, rot) in locs.get((level, x, y), []):
            if shape in WALL_SHAPES or (shape in SYMBOL_SHAPES and i in symbols):
                drawn.append("%d;%d;%d" % (i, shape, rot))
        lc.append(drawn)
    flags = int(terrain.get((1, x, y), {}).get("f", "0") or 0)
    return {"u": u, "ov": ov, "locs": lc, "bridge": bool(flags & 2)}


def regenerate_square(rev_tiles, rev_t, rev_l, w_t, w_l, symbols, report):
    """The world square's geography records: the revision's, with each
    edited tile written again."""
    out = dict(rev_tiles)
    for x in range(64):
        for y in range(64):
            a = tile_view(rev_t, rev_l, symbols, x, y)
            b = tile_view(w_t, w_l, symbols, x, y)
            if a == b:
                continue
            idx = (x << 6) | y
            if a["bridge"] or b["bridge"]:
                report["bridge"] += 1
                continue
            rec = parse_record(out[idx]) if idx in out else empty_record()
            rec["edited"] = True
            if a["u"] != b["u"]:
                rec["u"] = b["u"]
            for plane in range(4):
                if a["ov"][plane] != b["ov"][plane]:
                    while len(rec["ov"]) <= plane:
                        rec["ov"].append(None)
                    rec["ov"][plane] = b["ov"][plane]
                if a["locs"][plane] != b["locs"][plane]:
                    while len(rec["locs"]) <= plane:
                        rec["locs"].append([])
                    rec["locs"][plane] = b["locs"][plane]
            if rec["u"] == 0 and not any(rec["ov"]) and not any(rec["locs"]):
                out.pop(idx, None)
            else:
                out[idx] = format_record(rec)
            report["tiles"] += 1
    return out


# ---- the run -----------------------------------------------------------------

def file_key(path, now):
    """[size, mtime ns, sha1 or None] of `path`, or None when it is absent.
    The hash is taken when the file changed within RACY_S of `now`: a later
    write in the same timestamp tick would leave size and mtime as they were
    (the packers' racy-file rule)."""
    try:
        st = os.stat(path)
    except OSError:
        return None
    digest = None
    if st.st_mtime >= now - RACY_S:
        with open(path, "rb") as f:
            digest = hashlib.sha1(f.read()).hexdigest()
    return [st.st_size, st.st_mtime_ns, digest]


def file_same(path, stored):
    """`path` is as `stored` (a file_key) says: same size and mtime, and the
    same bytes when the stored key was racy."""
    if stored is None:
        return not os.path.exists(path)
    try:
        st = os.stat(path)
    except OSError:
        return False
    if [st.st_size, st.st_mtime_ns] != stored[:2]:
        return False
    if stored[2] is None:
        return True
    with open(path, "rb") as f:
        return hashlib.sha1(f.read()).hexdigest() == stored[2]


def regenerate(content, world, state_path=None, everything=False, quiet=False):
    rev = world_rev(content, world)
    geo_rev = os.path.join(content, "worldmap", "geography", rev)
    geo_world = os.path.join(content, "worldmap", "geography", world)
    maps = os.path.join(content, "maps")
    geo_pack = os.path.join(content, "pack", world, "18_worldmapgeography.pack")
    state = {}
    now = time.time()
    if state_path and not everything and os.path.isfile(state_path):
        try:
            with open(state_path, encoding="utf-8") as f:
                state = json.load(f)
        except (OSError, ValueError):
            state = {}
    identity = identity_squares(content, rev)
    symbols = None
    report = collections.Counter()
    new_state = {}
    files = square_files(content, world)
    # The squares whose world file is not the revision's: the world's edits.
    squares = sorted(name[1:] for name, (mine, theirs) in files.items() if mine != theirs)
    loc_inputs = [os.path.join(content, "pack", world, "loc.packsources"),
                  os.path.join(content, "pack", world, "loc.pack")] + \
        [path for path, _own in loc_files(content, rev, world)]
    loc_key = [file_key(p, now) for p in loc_inputs]
    wanted = set()
    for sq in squares:
        x, z = (int(v) for v in sq.split("_"))
        group = (x << 8) | z
        name = "worldmapgeo_%d.wmg" % group
        mine, theirs = files["m" + sq]
        if theirs is None:
            report["not_on_map"] += 1
            continue
        inputs = [os.path.join(maps, mine + ".jm2"), os.path.join(maps, mine + ".jl2"),
                  os.path.join(maps, theirs + ".jm2"), os.path.join(maps, theirs + ".jl2"),
                  os.path.join(geo_rev, name)]
        if (x, z) not in identity or not all(os.path.isfile(p) for p in inputs):
            report["not_on_map"] += 1
            continue
        wanted.add(name)
        paths = inputs + loc_inputs
        out_path = os.path.join(geo_world, name)
        prior = state.get(sq)
        if prior and prior.get("paths") == paths and all(file_same(p, k) for p, k in zip(paths, prior["key"])) \
                and file_same(out_path, prior["out"]):
            new_state[sq] = prior
            report["unchanged"] += 1
            continue
        if symbols is None:
            symbols = symbol_locs(content, rev, world)
        head, rev_tiles = read_geography(os.path.join(geo_rev, name))
        tiles = regenerate_square(rev_tiles, read_squares(inputs[2], False), read_squares(inputs[3], True),
                                  read_squares(inputs[0], False), read_squares(inputs[1], True), symbols, report)
        if tiles == rev_tiles:
            if os.path.isfile(out_path):
                os.remove(out_path)
                report["removed"] += 1
        else:
            text = write_geography(head, tiles)
            old = None
            if os.path.isfile(out_path):
                with open(out_path, encoding="utf-8", newline="") as f:
                    old = f.read()
            if old != text:
                os.makedirs(geo_world, exist_ok=True)
                with open(out_path + ".tmp", "w", encoding="utf-8", newline="") as f:
                    f.write(text)
                os.replace(out_path + ".tmp", out_path)
                report["written"] += 1
            else:
                report["same"] += 1
        new_state[sq] = {"paths": paths, "key": [file_key(p, now) for p in inputs] + loc_key,
                         "out": file_key(out_path, now)}
    # A world geography file whose square is no longer the world's (or no
    # longer on the map).
    if os.path.isdir(geo_world):
        for path in glob.glob(os.path.join(geo_world, "worldmapgeo_*.wmg")):
            if os.path.basename(path) not in wanted:
                os.remove(path)
                report["removed"] += 1
        if not os.listdir(geo_world):
            os.rmdir(geo_world)
    report["lines"] = len(geography_lines(content, world, rev, geo_pack, geo_world))
    if state_path:
        os.makedirs(os.path.dirname(os.path.abspath(state_path)), exist_ok=True)
        with open(state_path + ".tmp", "w", encoding="utf-8") as f:
            json.dump(new_state, f, sort_keys=True)
        os.replace(state_path + ".tmp", state_path)
    if not quiet:
        print("worldmap_regen: %s: %d square(s): %d written, %d the same, %d unchanged inputs, %d removed, "
              "%d not on the map; %d tile(s) regenerated, %d on a bridge left as the revision has them; "
              "%d pack line(s) set"
              % (world, len(squares), report["written"], report["same"], report["unchanged"], report["removed"],
                 report["not_on_map"], report["tiles"], report["bridge"], report["lines"]))
    return report


def geography_lines(content, world, rev, geo_pack, geo_world):
    """The world's lines in pack/<world>/18_worldmapgeography.pack agree
    with its geography files: a group whose file is there names it
    (`<world>/worldmapgeo_<g>`); a line naming one of the world's that is
    gone names the revision's again (`<rev>/worldmapgeo_<g>`). Returns the
    names whose line changed. A group with a file and no line fails (the
    line is the world's to have)."""
    have = set()
    if os.path.isdir(geo_world):
        have = {os.path.basename(p)[:-len(".wmg")] for p in glob.glob(os.path.join(geo_world, "worldmapgeo_*.wmg"))}
    if not have and not os.path.isfile(geo_pack):
        return []
    lines = pack_lines.read_files(geo_pack) if os.path.isfile(geo_pack) else {}
    want = {}
    for name in have:
        want[name] = "%s/%s" % (world, name)
    for name, (_ident, f) in lines.items():
        if name not in have and f == "%s/%s" % (world, name):
            want[name] = "%s/%s" % (rev, name)
    if not want:
        return []
    try:
        return pack_lines.set_files(geo_pack, want)
    except (KeyError, OSError) as e:
        raise Gap("pack/%s/18_worldmapgeography.pack: %s" % (world, e))


def measure(content, count):
    """How often the tile rules agree with the revision's own geography, on
    level-0-only tiles of `count` squares; and that every record reads back as
    it is written."""
    rev = tree_rev(content)
    symbols = symbol_locs(content, rev, None)
    agree = collections.Counter()
    files = sorted(glob.glob(os.path.join(content, "worldmap", "geography", rev, "*.wmg")))
    for path in files:
        _, tiles = read_geography(path)
        for idx, text in tiles.items():
            agree["roundtrip " + ("ok" if format_record(parse_record(text)) == text else "differs")] += 1
    squares = sorted(glob.glob(os.path.join(content, "maps", rev, "m*_*.jl2")))[:count]
    for jl2 in squares:
        sq = os.path.basename(jl2)[1:-4]
        x, z = (int(v) for v in sq.split("_"))
        g = os.path.join(content, "worldmap", "geography", rev, "worldmapgeo_%d.wmg" % ((x << 8) | z))
        if not os.path.isfile(g):
            continue
        t = read_squares(jl2[:-4] + ".jm2", False)
        l = read_squares(jl2, True)
        _, tiles = read_geography(g)
        for idx, text in tiles.items():
            tx, ty = idx >> 6, idx & 63
            if any(t.get((lv, tx, ty)) for lv in (1, 2, 3)) or any(l.get((lv, tx, ty)) for lv in (1, 2, 3)):
                continue
            v = tile_view(t, l, symbols, tx, ty)
            rec = empty_record()
            rec.update(u=v["u"], ov=list(v["ov"]), locs=[list(l) for l in v["locs"]])
            agree["tile " + ("ok" if format_record(rec) == text else "differs")] += 1
    print("worldmap_regen: measure: %s" % dict(agree))
    return agree


def main(argv):
    """With --unchanged-stamp FILE (tools/unchanged_stamp.py): skip the run
    when nothing it read moved; its own --state is its memo, not an input."""
    if "--unchanged-stamp" in argv:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import unchanged_stamp
        state = argv[argv.index("--state") + 1] if "--state" in argv[:-1] else None
        return unchanged_stamp.run(argv, generate_main, "worldmap_regen",
                                   leave_out=(state, state + ".tmp") if state else ())
    return generate_main(argv)


def generate_main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--world")
    ap.add_argument("--state")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--measure", type=int, nargs="?", const=200)
    a = ap.parse_args(argv)
    try:
        if a.measure is not None:
            measure(a.content, a.measure)
            return 0
        if not a.world:
            ap.error("--world is required")
        regenerate(a.content, a.world, a.state, a.all, a.quiet)
    except Gap as gap:
        sys.stderr.write("worldmap_regen: %s\n" % gap)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
