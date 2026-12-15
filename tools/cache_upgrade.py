#!/usr/bin/env python3
"""Patch the content tree to a newer cache, in place.

    tools/cache_upgrade.py --tree OSRS-Content/osrs-content \\
        --old-cache cache.osrs239 --old-rev osrs239 \\
        --new-cache cache.osrs241 --new-rev osrs241 \\
        --scratch <dir> --cachepack <bin>

There is ONE content tree. A new cache revision is patched into it by this
script; there is never a second copy per revision. The patch is built in a
scratch copy and written back file by file at the end, so sessions that keep
authoring in the tree while it runs lose nothing (step 11). What each step
protects, measured on 239 -> 241 (2026-10-20):

 1. snapshot       the tree -> <scratch>/snapshot and <scratch>/work (APFS
                   clones, mtimes kept).
 2. names          tools/cache_upgrade_names.py: a three-way merge per id of
                   every name table, base = raw old cache, theirs = raw new
                   cache. 868 names followed Jagex (518 of them `chatbox`, whose
                   children 565.. shifted one slot), 0 conflicts. Without it
                   every dialogue opened into `chatbox:567`, which 241 calls
                   `chatoverlay`.
 3. (no step)     server-only names (`name` alone in `pack/<rev>/<ns>.names`)
                   store no id: the build numbers them past the highest
                   pinned id, the new cache's included (rscache_nameids.h),
                   so a newer cache never reaches one and nothing is moved.
 4. world ids      the worlds' pinned locs and underlays (`id=name` in
                   `configs/<world>/<ns>.names`) the new cache reaches are
                   re-minted above it, inside what the wire and map format
                   allow, one mapping for every world (torirs_extras restates
                   torirs's names at the same ids), their `maps/<world>/`
                   rewritten to match (port/lane_id_rebase_<rev>.map).
 5. unpack         the new cache's records (cachepack unpack, no --assets)
                   onto the work copy, and its assets FIRST SEEN
                   (step_first_seen_assets, tools/content_assets.py): a group
                   whose value (the files its unpack writes) an earlier
                   revision had stays that revision's file and the new
                   revision's pack line names it (`file("osrs243/...")`);
                   only new values are written, to
                   `<kind>/<new rev>/`. A new revision gets pack/<new rev>/ and
                   becomes meta.ini's rev_name; pack/<old rev>/ stays the old
                   world's. Nothing is written at the top of `<kind>/`.
 6. CS2            the tree's scripts compile to the cache's exact bytecode
                   (9,725/9,725 in cache.osrs239.baked); what is authored in
                   them is their LOCAL NAMES (`$int2` -> `$dx_int2`). A script
                   whose bytecode did not change is the old revision's file,
                   named in place; one that uses a name the merge changed gets
                   its own re-spelled copy in `scripts/<new rev>/`. A changed
                   script is a fresh decompile there, and the names are
                   carried onto it by alignment against a raw decompile of the
                   old bytecode. A hand-kept `.cs2` where the decompiler only
                   manages `.cs2b` is kept when the bytecode did not change
                   (its names re-spelled by id); when it did, the `.cs2b`
                   stands and the old source is kept for review under
                   port/stale_cs2_<rev>/.
 7. removed        server fields of records the new cache deleted move to
                   port/cache_upgrade_removed_<rev>.<type>; clientscripts it
                   deleted are not in the new pack (their sources stay the old
                   revision's), listed in port/removed_cs2_<rev>.pack.
 8. var kinds      the new vars get `varp_`/`varbit_`/`varc_` names, and the configs are
                   exported again so every value naming one uses the final name.
 9. authored data  config blocks and interface files that differ from a fresh
                   export of the OLD cache are authored (241: `type=string` on
                   varcs, server varbits 20414.., 11 interfaces). They are
                   carried when the new cache left the record alone; otherwise
                   logged as conflicts.
10. references     filler names the new cache named are followed in authored
                   files; authored full records gain the new revision's keys.
                   (The new cache's records are in its `configs/<rev>/all.<ns>.compack`;
                   there is no membership list to extend.)
10b. renames       port/renames.compack gains `<type> <old>=<new>` for every
                   record whose name step 2 changed on the same id, so a player
                   save that names the old one still finds it
                   (cache_upgrade_names.py renames_merge: one line per old
                   name, chains collapsed, a name live again dropped).
11. apply          every file the patch changed is written into the tree where
                   the live file still matches the snapshot; one edited during
                   the run is kept and listed in port/cache_upgrade_kept_<rev>.tsv.

Every step logs into <tree>/port/cache_upgrade_<rev>.log.

A newer cache of the SAME revision (Jagex ships one most weeks) is the same
patch with the protocol and codec steps empty. Give it `--label`, which stands
in for <rev> in every file name above, and `--old-label` for the old cache's
scratch unpack:

    tools/cache_upgrade.py ... --old-cache cache.osrs242.o2757 --old-rev osrs242 \
        --old-label osrs242_2757 --new-cache cache.osrs242.o2772 --new-rev osrs242 \
        --label 242_2772
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOK = re.compile(r"\$([A-Za-z_][A-Za-z0-9_]*)")
LOSSLESS = "// @rscache-lossless-v1 "
BLOCK = re.compile(r"^\[([^\]]+)\]\s*$")
PACK_LINE = re.compile(r"^(\d+)=(\S+)(.*)$")


def tree_pack(tree: Path) -> Path:
    """A tree's pack folder, `pack/<rev>/` by its meta.ini (tools/name_ids.py
    tree_pack): an unpack's by the `--rev` it was given."""
    sys.path.insert(0, str(REPO / "tools"))
    import name_ids  # noqa: E402
    return Path(name_ids.tree_pack(str(tree)))


class Log:
    def __init__(self) -> None:
        self.lines: list[str] = []

    def __call__(self, msg: str) -> None:
        print(msg, flush=True)
        self.lines.append(msg)


def run(cmd: list[str], log: Log, cwd: Path | None = None, out: Path | None = None) -> None:
    log("$ " + " ".join(str(c) for c in cmd))
    if out:
        with out.open("w") as fh:
            rc = subprocess.run([str(c) for c in cmd], cwd=cwd, stdout=fh, stderr=subprocess.STDOUT).returncode
    else:
        rc = subprocess.run([str(c) for c in cmd], cwd=cwd).returncode
    assert rc == 0, f"command failed ({rc}): {cmd}"


def raw_unpack(cachepack: Path, cache: Path, rev: str, dest: Path, log: Log) -> None:
    """A fresh unpack of one cache, cached in the scratch dir by the cache's size."""
    stamp = dest / ".source"
    key = f"{cache.resolve()} {(cache / 'main_file_cache.dat2').stat().st_size} {rev}"
    if stamp.exists() and stamp.read_text() == key:
        log(f"raw {rev}: reusing {dest}")
        return
    if dest.exists():
        shutil.rmtree(dest)
    run([cachepack, "unpack", "--cache", cache, "--rev", rev, "--src", dest, "--assets"], log,
        cwd=dest.parent, out=dest.parent / f"{dest.name}.log")
    stamp.write_text(key)


def read_pack(path: Path) -> dict[int, str]:
    out: dict[int, str] = {}
    if path.exists():
        for ln in path.read_text(encoding="utf-8", errors="replace").splitlines():
            m = PACK_LINE.match(ln)
            if m:
                out[int(m.group(1))] = m.group(2)
    return out


def strip_stamp(text: str) -> str:
    i = text.find(LOSSLESS)
    return text if i < 0 else text[:i]


def fnv1a64(data: bytes) -> int:
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def restamp(text: str) -> str:
    i = text.find(LOSSLESS)
    if i < 0:
        return text
    j = i + len(LOSSLESS)
    k = text.find(" ", j)
    return text[:j] + f"{fnv1a64(text[:i].encode()):016x}" + text[k:]


def code_only(text: str) -> str:
    """The text without whole-line comments, triggers spelled `{varp...}`."""
    lines = [ln for ln in text.splitlines() if not ln.lstrip().startswith("//")]
    return re.sub(r"\{\$(var)", r"{\1", "\n".join(lines))


def local_map(curated: str, raw: str) -> dict[str, str] | None:
    """raw local -> curated local, paired by position.

    The two texts decompile the SAME bytecode, so their `$local` occurrences
    line up one for one; the text between them may differ only in how a
    global was spelled at the time (a name the tree has since given a model,
    say). A pairing that names one raw local two ways is refused.

    Whole-line `//` comments are not code, and a curated one may mention a
    local by name; a var-transmit trigger once printed `{$varp...}` names a
    global, not a local. Neither takes part in the pairing (242: three
    scripts had lost their names to one or the other)."""
    c = TOK.findall(code_only(strip_stamp(curated)))
    r = TOK.findall(code_only(strip_stamp(raw)))
    if len(c) != len(r):
        return None
    m: dict[str, str] = {}
    for rn, cn in zip(r, c):
        if m.setdefault(rn, cn) != cn:
            return None
    if len(set(m.values())) != len(m):
        return None
    return {k: v for k, v in m.items() if k != v}


def apply_map(text: str, m: dict[str, str]) -> str | None:
    out = TOK.sub(lambda x: "$" + m.get(x.group(1), x.group(1)), text)
    names = set(TOK.findall(out))
    # Refuse a rename that would merge two distinct locals into one name.
    if len(names) != len(set(TOK.findall(text))):
        return None
    return out


def content_assets():
    sys.path.insert(0, str(REPO / "tools"))
    import content_assets as ca  # noqa: E402
    return ca


def pack_files(pack_dir: Path, stem: str) -> dict[int, str]:
    """id -> file stem under the kind's folder, of `pack_dir/<stem>.pack`: the
    line's `file("...")` (`osrs243/tt_rewards_init`), else its name (a raw unpack)."""
    return content_assets().line_files(str(pack_dir / f"{stem}.pack"))


def repoint(pack: Path, stems: dict[int, str]) -> None:
    """Give lines `id` the `file("...")` `stems[id]`."""
    out = []
    for ln in pack.read_text(encoding="latin-1").splitlines(keepends=True):
        m = PACK_LINE.match(ln.rstrip("\n"))
        if m and int(m.group(1)) in stems:
            body = re.sub(r'\s*file\("[^"]*"\)', "", ln.rstrip("\n"))
            code, comment = re.match(r"^(.*?)(\s*//.*)?$", body).groups()
            ln = f'{code} file("{stems[int(m.group(1))]}"){comment or ""}\n'
        out.append(ln)
    pack.write_text("".join(out), encoding="latin-1")


def script_files(tree: Path) -> dict[int, Path]:
    """id -> source file (`.cs2`, else `.cs2b`) by the tree's clientscript pack:
    where each line's `file("...")` says (a raw unpack's: under its name)."""
    out = {}
    for ident, stem in pack_files(tree_pack(tree), "12_clientscripts").items():
        for ext in (".cs2", ".cs2b"):
            p = tree / "scripts" / f"{stem}{ext}"
            if p.exists():
                out[ident] = p
                break
    return out


def same_bytes(a: Path, b: Path) -> bool:
    return a.exists() and b.exists() and a.read_bytes() == b.read_bytes()


def id_respell(x: Path, rev: str):
    """old spelling -> new, for every name the name merge changed, keyed the
    way a CS2 source writes it: `%varbit_...` and `obj_33835` bare,
    `chatbox:chatmodal` qualified by its interface. One pass, so a chain
    (565->566->567) cannot cascade."""
    names_log = x / "port" / f"cache_upgrade_names_{rev}.tsv"
    ren: dict[str, str] = {}
    for ln in names_log.read_text(encoding="utf-8").splitlines()[2:]:
        f, _, old, new, _ = ln.split("\t")
        m = re.match(r"interfaces/(\w+)\.compack$", f)
        if m:
            ren[f"{m.group(1)}:{old}"] = f"{m.group(1)}:{new}"
        else:
            ren[old] = new
    if not ren:
        return lambda text: text
    rx = re.compile(r"(?<![A-Za-z0-9_])(" + "|".join(re.escape(k) for k in sorted(ren, key=len, reverse=True))
                    + r")(?![A-Za-z0-9_])")
    return lambda text: rx.sub(lambda m: ren[m.group(1)], text)


def step_cs2(old: Path, raw_old: Path, raw_new: Path, x: Path, rev: str, log: Log) -> None:
    """The curated local names onto the new revision's scripts.

    First seen (step 5): a script whose bytecode the new cache did not change
    is still the old revision's file, named in place by the new pack line. If
    a name it uses was changed by the name merge, the new revision gets its own
    copy, re-spelled, in `scripts/<new rev>/` (the old world keeps its file).
    A changed script is a fresh decompile in `scripts/<new rev>/`; its local
    names are carried from the curated old source by alignment against a raw
    decompile of the old bytecode. A newer cache of the same revision writes
    the changed ones over the old files (content_assets --changed-from)."""
    respell = id_respell(x, rev)
    new_rev = tree_pack(x).name
    x_pack = tree_pack(x) / "12_clientscripts.pack"
    x_stems = pack_files(tree_pack(x), "12_clientscripts")
    old_stems = pack_files(tree_pack(old), "12_clientscripts")
    old_files = script_files(old)
    ro, rn = script_files(raw_old), script_files(raw_new)
    stale_dir = x / "port" / f"stale_cs2_{rev}"
    counts = {"renamed_exact": 0, "renamed_changed": 0, "no_locals": 0, "unaligned": 0,
              "kept_handwritten": 0, "stale_handwritten": 0, "gone": 0, "unchanged": 0,
              "respelled": 0}
    review: list[str] = []
    copies: dict[int, str] = {}
    for ident, cur in sorted(old_files.items()):
        stem = x_stems.get(ident)
        if stem is None or ident not in rn:
            counts["gone"] += 1
            continue
        x_cs2, x_cs2b = x / "scripts" / f"{stem}.cs2", x / "scripts" / f"{stem}.cs2b"
        ro_file = ro.get(ident)
        if ro_file is None:
            continue
        unchanged = same_bytes(ro_file, rn[ident])
        if unchanged and cur.suffix == ".cs2" and (stem == old_stems.get(ident) or same_bytes(cur, x_cs2)):
            # The old source stands for the new bytecode; a name the merge
            # changed is re-spelled by id (241: `%varbit_ge_newoffer_price`).
            text = cur.read_bytes().decode("utf-8", errors="surrogateescape")
            nt = restamp(respell(text))
            counts["unchanged"] += 1
            if nt != text:
                if stem == old_stems.get(ident) and not stem.startswith(new_rev + "/"):
                    stem = f"{new_rev}/{stem.split('/', 1)[-1]}"
                    copies[ident] = stem
                    x_cs2 = x / "scripts" / f"{stem}.cs2"
                    x_cs2.parent.mkdir(parents=True, exist_ok=True)
                x_cs2.write_bytes(nt.encode("utf-8", errors="surrogateescape"))
                counts["respelled"] += 1
                log(f"cs2: {x_cs2.relative_to(x)} re-spelled by id")
            continue
        if cur.suffix != ".cs2":
            continue
        # The decompiler cannot do this script; the tree carries a hand-kept source.
        if ro_file.suffix == ".cs2b":
            if unchanged:
                if x_cs2b.exists():
                    x_cs2b.unlink()
                text = cur.read_bytes().decode("utf-8", errors="surrogateescape")
                x_cs2.write_bytes(restamp(respell(text)).encode("utf-8", errors="surrogateescape"))
                counts["kept_handwritten"] += 1
            else:
                stale_dir.mkdir(parents=True, exist_ok=True)
                shutil.copy2(cur, stale_dir / cur.name)
                if x_cs2.exists() and x_cs2b.exists():
                    x_cs2.unlink()
                counts["stale_handwritten"] += 1
                review.append(f"{ident}\t{cur.stem}\tbytecode changed; hand-kept source in {stale_dir.name}/")
            continue
        if not x_cs2.exists() or ident not in ro:
            continue
        m = local_map(cur.read_text(encoding="utf-8"), ro[ident].read_text(encoding="utf-8"))
        if m is None:
            counts["unaligned"] += 1
            review.append(f"{ident}\t{cur.stem}\tlocal names did not align; left as decompiled")
            continue
        if not m:
            counts["no_locals"] += 1
            continue
        text = x_cs2.read_text(encoding="utf-8")
        new = apply_map(text, m)
        if new is None:
            counts["unaligned"] += 1
            review.append(f"{ident}\t{cur.stem}\trename would merge locals; left as decompiled")
            continue
        x_cs2.write_text(restamp(new), encoding="utf-8")
        counts["renamed_exact" if unchanged else "renamed_changed"] += 1
        if not unchanged:
            review.append(f"{ident}\t{cur.stem}\tbytecode changed; local names carried by slot, check them")
    if copies:
        repoint(x_pack, copies)
    log(f"cs2: {json.dumps(counts)}")
    (x / "port" / f"cache_upgrade_cs2_{rev}.tsv").write_text(
        "id\tscript\tnote\n" + "\n".join(review) + "\n", encoding="utf-8")


def blocks(path: Path) -> tuple[list[str], dict[str, str]]:
    order: list[str] = []
    out: dict[str, str] = {}
    name = None
    buf: list[str] = []
    if not path.exists():
        return order, out
    # surrogateescape, never "replace": configs/osrs243/all.npc carries cache-charset
    # names (`Le-sabr\xe8`), and the blocks read here are written back.
    for ln in path.read_text(encoding="utf-8", errors="surrogateescape").splitlines(keepends=True):
        m = BLOCK.match(ln)
        if m:
            if name is not None:
                out[name] = "".join(buf)
            name = m.group(1)
            order.append(name)
            buf = []
        elif name is not None:
            buf.append(ln)
    if name is not None:
        out[name] = "".join(buf)
    return order, out


def records(root: Path) -> Path:
    """`configs/<rev>/`: a tree's (or an unpack's) config records, filed under the
    revision its meta.ini names (docs/PACK_REVCONFIG.md, "First seen")."""
    meta = (root / "meta.ini").read_text(encoding="utf-8")
    m = re.search(r"^\s*rev_name\s*=\s*(\S+)", meta, re.M)
    assert m, f"{root / 'meta.ini'}: no [cache] rev_name"
    return root / "configs" / m.group(1)


def step_authored_configs(old: Path, base: Path, x: Path, log: Log, conflicts: list[str]) -> None:
    """Carry authored config blocks: base = the OLD tree re-exported from the OLD cache."""
    for f in sorted(records(old).glob("all.*")):
        if f.suffix == ".compack":
            continue
        _, O = blocks(f)
        _, B = blocks(records(base) / f.name)
        xorder, X = blocks(records(x) / f.name)
        carried = added = 0
        for n, body in O.items():
            if n in B and B[n] == body:
                continue
            if n not in B:
                if n not in X:
                    X[n] = body
                    xorder.append(n)
                    added += 1
                continue
            if n in X and X[n] == B[n]:
                X[n] = body
                carried += 1
            elif n in X:
                conflicts.append(f"configs/{f.name}\t[{n}]\tauthored and changed by the new cache")
            else:
                conflicts.append(f"configs/{f.name}\t[{n}]\tauthored; the new cache renamed or removed it")
        if carried or added:
            text = "".join(f"[{n}]\n{X[n]}" for n in xorder)
            whole = (records(x) / f.name).read_text(encoding="utf-8", errors="surrogateescape")
            first = re.search(r"^\[", whole, re.M)
            head = whole[:first.start()] if first else whole
            (records(x) / f.name).write_text(head + text, encoding="utf-8", errors="surrogateescape")
            log(f"configs/{f.name}: {carried} authored blocks carried, {added} authored blocks added")


def step_authored_interfaces(old: Path, base: Path, raw_old: Path, raw_new: Path, x: Path,
                             renamed_ifaces: set[str], log: Log, conflicts: list[str]) -> None:
    """Interface files the old tree authored (they differ from a re-export of
    the old cache) go on: where the new revision's line still names the old
    file (its bytes unchanged, step 5), it is the same file; else the authored
    file replaces the fresh export the line names, when the new cache left the
    interface alone, and is a conflict when it did not."""
    def norm(s: str) -> str:
        return re.sub(r"\\ $", " ", s, flags=re.M)
    old_stems = pack_files(tree_pack(old), "3_interfaces")
    x_stems = pack_files(tree_pack(x), "3_interfaces")
    raw_old_stems = pack_files(tree_pack(raw_old), "3_interfaces")
    raw_new_stems = pack_files(tree_pack(raw_new), "3_interfaces")
    carried = 0
    for ident, stem in sorted(old_stems.items()):
        f = old / "interfaces" / f"{stem}.if"
        b = base / "interfaces" / f"{stem}.if"
        if not f.exists() or not b.exists() or norm(f.read_text(encoding="utf-8", errors="replace")) == \
                norm(b.read_text(encoding="utf-8", errors="replace")):
            continue
        xstem = x_stems.get(ident)
        if xstem is None:
            conflicts.append(f"interfaces/{stem}.if\tauthored, and the new cache deleted it")
            continue
        if xstem == stem:
            carried += 1
            continue
        ro = raw_old / "interfaces" / f"{raw_old_stems.get(ident, '-')}.if"
        rn = raw_new / "interfaces" / f"{raw_new_stems.get(ident, '-')}.if"
        if f.stem in renamed_ifaces or not same_bytes(ro, rn):
            conflicts.append(f"interfaces/{stem}.if\tauthored and changed by the new cache")
            continue
        for ext in (".if", ".compack"):
            if (old / "interfaces" / f"{stem}{ext}").exists():
                shutil.copy2(old / "interfaces" / f"{stem}{ext}", x / "interfaces" / f"{xstem}{ext}")
        carried += 1
    log(f"interfaces: {carried} authored files carried")


# What a world mints in a CACHE-indexed namespace, per namespace: where a
# re-mint starts, the id ceiling the wire or map format allows, and how its
# map files spell the id.
LANE_IDS = {
    # Locs are u16 on the wire (LOC_ADD_CHANGE and friends); `.jl2` loc rows are
    # `x z level: id shape angle`.
    "loc": dict(cap=65535, map_glob="*.jl2", map_re=r"^(\S+ \S+ \S+: )(\d+)(?= )", map_offset=0),
    # A map tile's underlay is written as `id + 81` in a u16 opcode
    # (3rd/rscache/src/datatypes/maps.c); `.jm2` rows spell `u<id + 1>`.
    "underlay": dict(cap=65535 - 81, map_glob="*.jm2", map_re=r"( u)(\d+)(?=\b)", map_offset=1),
}


def tree_worlds(x: Path) -> list[str]:
    """The worlds built on the tree's cache: every `pack/<world>/` that is not a
    revision of its own (`.revision`, osrs1) and not the tree's revision
    folder (meta.ini [cache] rev_name), whose `configs/<world>/` is a world
    folder (`.revision`)."""
    meta = (x / "meta.ini").read_text(encoding="utf-8")
    m = re.search(r"^\s*rev_name\s*=\s*(\S+)", meta, re.M)
    assert m, f"{x / 'meta.ini'}: no [cache] rev_name"
    worlds = []
    for d in sorted((x / "pack").iterdir()):
        if not d.is_dir() or d.name == m.group(1) or (d / ".revision").exists():
            continue
        if (x / "configs" / d.name / ".revision").exists():
            worlds.append(d.name)
    return worlds


def step_lane_ids(x: Path, raw_new: Path, floors: dict[str, int], rev: str, log: Log) -> None:
    """Re-mint the worlds' pinned ids that the new cache now reaches, above it.

    The worlds share one mapping per namespace: a world restates an earlier
    world's names at the same ids, so moving them apart would break that."""
    rows = []
    worlds = tree_worlds(x)
    for ns, spec in LANE_IDS.items():
        cache_max = max(read_pack(records(raw_new) / f"all.{ns}.compack"), default=-1)
        nxt = floors[ns]
        assert nxt > cache_max, f"{ns}: world floor {nxt} is not above the cache's {cache_max}"
        # Only pinned lines carry an id; a bare (server-only) name is numbered
        # by the build above every pinned id, so it never needs moving.
        tables = [(w, x / "configs" / w / f"{ns}.names") for w in worlds]
        tables = [(w, t) for w, t in tables if t.exists()]
        ids = sorted({int(m.group(1)) for _, t in tables
                      for m in re.finditer(r"^(\d+)=", t.read_text(encoding="utf-8"), re.M)})
        if not ids or min(ids) > cache_max:
            continue
        lo = min(ids)
        delta = nxt - lo
        assert max(ids) + delta <= spec["cap"], f"{ns}: world ids would pass {spec['cap']}"
        mapping = {i: i + delta for i in ids}
        for w, table in tables:
            text = table.read_text(encoding="utf-8")
            table.write_text(re.sub(r"^(\d+)=", lambda m: f"{mapping[int(m.group(1))]}=", text, flags=re.M),
                             encoding="utf-8")
            log(f"world {w}: {ns} {lo}..{max(ids)} -> {lo + delta}..{max(ids) + delta}")
        off = spec["map_offset"]
        for w in worlds:
            wmaps = x / "maps" / w
            for mf in (wmaps.glob(spec["map_glob"]) if wmaps.is_dir() else []):
                t = mf.read_text(encoding="utf-8")
                t2 = re.sub(spec["map_re"],
                            lambda m: m.group(1) + str(mapping.get(int(m.group(2)) - off, int(m.group(2)) - off) + off),
                            t, flags=re.M)
                if t2 != t:
                    mf.write_text(t2, encoding="utf-8")
        # The import ledgers' destination column (kind, src id, src name, DEST id, ..., minted).
        for mp in (x / "port").glob("*.map"):
            t = mp.read_text(encoding="utf-8")
            t2 = re.sub(r"^(" + ns + r"\t[^\t]*\t[^\t]*\t)(\d+)(\t[^\t]*\tminted)",
                        lambda m: m.group(1) + str(mapping.get(int(m.group(2)), int(m.group(2)))) + m.group(3),
                        t, flags=re.M)
            if t2 != t:
                mp.write_text(t2, encoding="utf-8")
        rows += [f"{','.join(w for w, _ in tables)}\t{ns}\t{o}\t{n}" for o, n in mapping.items()]
    (x / "port" / f"lane_id_rebase_{rev}.map").write_text(
        "world\tkind\told_id\tnew_id\n" + "\n".join(rows) + "\n", encoding="utf-8")


def step_removed_records(x: Path, raw_old: Path, raw_new: Path, rev: str, log: Log) -> None:
    """Server fields stated for records the new cache deleted.

    241 deleted 51 Colosseum/Waves locs. The tree's authored server-field layer
    (`server/scripts/osrs243/_explicit/configs/server_fields.generated.<type>`) still
    stated them, which cachepack reads as a record with no client half and
    refuses. Their blocks move out of the live file into
    port/cache_upgrade_removed_<rev>.<type>, kept for the record."""
    for gen in sorted((x / "server" / "scripts" / "osrs243" / "_explicit" / "configs").glob("server_fields.generated.*")):
        kind = gen.suffix[1:]
        old_ids = read_pack(records(raw_old) / f"all.{kind}.compack")
        new_ids = read_pack(records(raw_new) / f"all.{kind}.compack")
        if not old_ids or not new_ids:
            continue
        tree_names = read_pack(records(x) / f"all.{kind}.compack")
        gone = {tree_names[i] for i in old_ids if i not in new_ids and i in tree_names}
        if not gone:
            continue
        text = gen.read_text(encoding="utf-8")
        parts = re.split(r"(?m)^(?=\[)", text)
        keep, moved = [], []
        for part in parts:
            m = BLOCK.match(part.split("\n", 1)[0])
            (moved if m and m.group(1) in gone else keep).append(part)
        if not moved:
            continue
        gen.write_text("".join(keep), encoding="utf-8")
        out = x / "port" / f"cache_upgrade_removed_{rev}.{kind}"
        out.write_text(f"// Server fields of {kind} records cache {rev} deleted, moved here from\n"
                       f"// {gen.relative_to(x)} by tools/cache_upgrade.py.\n\n" + "".join(moved),
                       encoding="utf-8")
        log(f"{gen.name}: {len(moved)} blocks for deleted records moved to {out.name}")


FILLER = re.compile(r"^(?:(?:varb|varp|varc)\d+_)?[a-z0-9]+_\d+$")


def step_removed_scripts(x: Path, raw_old: Path, raw_new: Path, rev: str, log: Log) -> None:
    """Clientscripts the new cache deleted leave the new revision's pack.

    The new revision's pack file lists the new cache's groups only (step 5),
    so a deleted script is not packed into it (241: `prayer_isavailable` 464,
    which calls into procs 241 changed, and failed the link). Its source stays
    where it is, the old revision's, for the old world; the deleted ids are
    listed in port/removed_cs2_<rev>.pack for the record."""
    gone = set(read_pack(tree_pack(raw_old) / "12_clientscripts.pack")) - \
        set(read_pack(tree_pack(raw_new) / "12_clientscripts.pack"))
    if not gone:
        return
    still = sorted(gone & set(read_pack(tree_pack(x) / "12_clientscripts.pack")))
    assert not still, f"the new revision's pack still lists deleted clientscripts {still[:5]}"
    names = read_pack(tree_pack(raw_old) / "12_clientscripts.pack")
    (x / "port" / f"removed_cs2_{rev}.pack").write_text(
        f"// Clientscripts cache {rev} deleted; the old revision's sources keep them.\n"
        + "".join(f"{i}={names[i]}\n" for i in sorted(gone)), encoding="utf-8")
    log(f"clientscripts the new cache deleted: {len(gone)}, listed in port/removed_cs2_{rev}.pack")


def step_rename_refs(x: Path, rev: str, log: Log) -> None:
    """References to a FILLER name the new cache gave a real name follow the id.

    `varp_448` and `follower_obj` are one variable (241 named it); an authored
    block or membership line still saying `varp_448` is the same varp under
    its old spelling, and cachepack reads it as a second record. A real
    name that changed (`mouseover_text_enabled` -> `aerial_fishing_whole_fish_
    toggle`, a reused id) is NOT followed: a reference to it then fails to
    resolve, which is the loud outcome a reused id needs."""
    names_log = x / "port" / f"cache_upgrade_names_{rev}.tsv"
    ren = {}
    for ln in names_log.read_text(encoding="utf-8").splitlines()[2:]:
        f, _, old, new, _ = ln.split("\t")
        if f.startswith("configs/") and FILLER.match(old):
            ren[old] = new
    if not ren:
        return
    token = re.compile(r"\b(" + "|".join(re.escape(k) for k in sorted(ren, key=len, reverse=True)) + r")\b")
    touched = 0
    patterns = x / "port" / f".rename_refs_{rev}.tmp"
    patterns.write_text("\n".join(sorted(ren)) + "\n", encoding="utf-8")
    # The worlds' own records and name tables (configs/<world>/) as well:
    # cachepack's export rewrites only the tree's configs/.
    for root in ("server", "pack", *(f"configs/{w}" for w in tree_worlds(x))):
        # Fixed strings as the cheap filter; the token regex below is exact.
        out = subprocess.run(["grep", "-rlIF", "-f", str(patterns), root,
                              "--exclude-dir=build", "--exclude-dir=wiki"],
                             cwd=x, capture_output=True, text=True, env={**os.environ, "LC_ALL": "C"}).stdout
        for rel in out.splitlines():
            f = x / rel
            text = f.read_bytes().decode("utf-8", errors="surrogateescape")
            new = token.sub(lambda m: ren[m.group(1)], text)
            if new != text:
                tmp = f.with_name(f.name + ".refs.tmp")
                tmp.write_bytes(new.encode("utf-8", errors="surrogateescape"))
                os.replace(tmp, f)
                touched += 1
    patterns.unlink()
    log(f"filler names the new cache named: {len(ren)}; references renamed in {touched} file(s)")


def new_keys(raw_old: Path, raw_new: Path, kind: str) -> list[str]:
    """Keys every record of `kind` states in the new export and none did in the
    old: what a revision added to the type (241 obj: flag251, seqs161)."""
    def keys(p: Path) -> list[str]:
        out: list[str] = []
        if not p.exists():
            return out
        with p.open(encoding="utf-8", errors="surrogateescape") as fh:
            started = False
            for ln in fh:
                if BLOCK.match(ln):
                    if started:
                        break
                    started = True
                    continue
                if started and "=" in ln:
                    out.append(ln.split("=", 1)[0])
        return out
    old = set(keys(records(raw_old) / f"all.{kind}"))
    return [k for k in keys(records(raw_new) / f"all.{kind}") if k not in old]


def step_authored_new_keys(x: Path, raw_old: Path, raw_new: Path, log: Log) -> None:
    """An authored FULL record (one the tree mints, like `herb_tar` 49000)
    states every key of its type, so it must state the keys the new revision
    added too -- cachepack refuses it otherwise. They go in as `key=default`,
    after the line the export writes them after."""
    for kind, anchor in (("obj", "getradeable"),):
        added = new_keys(raw_old, raw_new, kind)
        if not added:
            continue
        roots = [x / "server" / "scripts"] + [x / "configs" / w for w in tree_worlds(x)]
        files = [p for root in roots for p in root.rglob(f"*.{kind}")]
        total = 0
        for f in files:
            raw = f.read_bytes()
            text = raw.decode("utf-8", errors="surrogateescape")
            out, n = [], 0
            for part in re.split(r"(?m)^(?=\[)", text):
                lines = part.splitlines(keepends=True)
                has = {ln.split("=", 1)[0] for ln in lines if "=" in ln}
                if f"{anchor}" in has and any(k not in has for k in added):
                    i = next(j for j, ln in enumerate(lines) if ln.startswith(f"{anchor}="))
                    lines[i + 1:i + 1] = [f"{k}=default\n" for k in added if k not in has]
                    n += 1
                out.append("".join(lines))
            if n:
                tmp = f.with_name(f.name + ".keys.tmp")
                tmp.write_bytes("".join(out).encode("utf-8", errors="surrogateescape"))
                os.replace(tmp, f)
                total += n
        log(f"{kind}: {total} authored full record(s) given {', '.join(added)}")


def step_var_prefix(x: Path, log: Log) -> None:
    """The new cache's vars get their kind: `cachepack unpack` writes a var
    the tree does not name yet with the cache's spelling (`piscquest_main`),
    and the tree spells every var `varp_<name>` / `varbit_<name>` /
    `varc_<name>` (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"). The
    table lines and every config value and script that spells one
    (tools/pack_names_migrate.py name_bare_vars, byte-exact on files that are
    not UTF-8)."""
    sys.path.insert(0, str(REPO / "tools"))
    import pack_names_migrate as migrate  # noqa: E402

    refs, files = migrate.name_bare_vars(x, True)
    log(f"var kinds applied ({refs} name(s) in {files} file(s))")


def step_renames(x: Path, rev: str, log: Log) -> None:
    """The rename table gains this upgrade's renames (docs/PACK_REVCONFIG.md
    "Names, not ids, on disk"). After every step that names records, so a name
    the finished tree has is known to be live."""
    sys.path.insert(0, str(REPO / "tools"))
    import cache_upgrade_names as names  # noqa: E402

    rows = names.read_log(x / "port" / f"cache_upgrade_names_{rev}.tsv")
    before, after = names.write_renames(x, rows, f"cache upgrade {rev}")
    if after == before:
        log("renames: none")
        return
    path = x / names.RENAMES_REL
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + ".tmp")
    part.write_text(after, encoding="utf-8")
    os.replace(part, path)
    count = sum(1 for ln in after.splitlines() if names.RENAME_LINE.match(ln.split("//", 1)[0].strip()))
    log(f"renames: {len(names.rename_pairs(rows))} from this upgrade; {path.relative_to(x)} holds {count}")


def same_file(a: Path, b: Path) -> bool:
    sa, sb = a.stat(), b.stat()
    if sa.st_size != sb.st_size:
        return False
    if sa.st_mtime_ns == sb.st_mtime_ns:
        return True
    with a.open("rb") as fa, b.open("rb") as fb:
        while True:
            ca, cb = fa.read(1 << 20), fb.read(1 << 20)
            if ca != cb:
                return False
            if not ca:
                return True


def walk_files(root: Path) -> set[str]:
    out: set[str] = set()
    for d, dirs, files in os.walk(root):
        rel = os.path.relpath(d, root)
        # A script pack is build output, rebuilt from the sources.
        dirs[:] = [x for x in dirs if not (rel.startswith("server/scripts") and x.startswith("build"))]
        for f in files:
            out.add(os.path.normpath(os.path.join(rel, f)))
    return out


def apply_in_place(tree: Path, snap: Path, work: Path, rev: str, log: Log) -> None:
    """Write the patch into the live tree, file by file.

    Other sessions keep editing the tree while the patch is built. A file the
    patch changed is written only where the live file still matches the
    snapshot; one edited meanwhile is left as it is and listed in
    port/cache_upgrade_kept_<rev>.tsv, to be patched by hand or by a re-run."""
    changed = added = removed = 0
    kept: list[str] = []
    for rel in sorted(walk_files(snap) | walk_files(work)):
        s, w, t = snap / rel, work / rel, tree / rel
        if s.exists() and w.exists() and same_file(s, w):
            continue
        live_matches = (not s.exists() and not t.exists()) or (s.exists() and t.exists() and same_file(s, t))
        if not live_matches:
            kept.append(rel)
            continue
        if w.exists():
            t.parent.mkdir(parents=True, exist_ok=True)
            part = t.with_name(t.name + ".upgrade.tmp")
            shutil.copy2(w, part)
            os.replace(part, t)
            if s.exists():
                changed += 1
            else:
                added += 1
        else:
            t.unlink()
            removed += 1
    (work / "port" / f"cache_upgrade_kept_{rev}.tsv").write_text(
        "# Patched by the upgrade but edited in the tree while it ran; left as edited.\n"
        + "\n".join(kept) + "\n", encoding="utf-8")
    shutil.copy2(work / "port" / f"cache_upgrade_kept_{rev}.tsv", tree / "port" / f"cache_upgrade_kept_{rev}.tsv")
    log(f"applied in place: {changed} changed, {added} added, {removed} removed, {len(kept)} kept as edited")


def step_first_seen_assets(x: Path, snap: Path, args, cp: Path, scratch: Path, log: Log) -> None:
    """5. The new cache onto the work copy: its records, then its assets first
    seen (docs/PACK_REVCONFIG.md, "First seen").

    A new revision gets its own names folder, pack/<new rev>/, a copy of the
    merged one (step 2), and becomes the tree's revision (meta.ini rev_name);
    pack/<old rev>/ is put back as it was, the old world's. The records are
    exported (no --assets). The assets are filed by tools/content_assets.py,
    named by the new folder's lines: a group whose value (the files its unpack
    writes) an earlier revision had is that revision's file, named in place
    (`file("osrs243/...")`), and only new values are written, to
    `<kind>/<new rev>/`. The old revision keeps no manifest, so the tool
    unpacks `--earlier-cache` again and compares with that, not with the
    tree's curated text. Nothing is written
    at the top of `<kind>/` and no earlier revision's file is replaced. The new
    revision has to be in content_assets.REVISIONS, after the old one.

    A newer cache of the SAME revision (--label) writes over the revision's
    own files the groups whose bytes changed (`--changed-from` the old cache);
    an unchanged group keeps the tree's file."""
    old_pack = tree_pack(x)
    ca = [sys.executable, REPO / "tools" / "content_assets.py", "--rev", args.new_rev,
          "--cache", args.new_cache, "--content", x, "--cachepack", cp, "--own"]
    if args.new_rev != old_pack.name:
        new_pack = x / "pack" / args.new_rev
        assert not new_pack.exists(), f"{new_pack} exists: the new revision is already in the tree"
        shutil.copytree(old_pack, new_pack)
        shutil.rmtree(old_pack)
        shutil.copytree(tree_pack(snap), old_pack)
        meta = x / "meta.ini"
        meta.write_text(re.sub(r"^(\s*rev_name\s*=\s*)\S+", lambda m: m.group(1) + args.new_rev,
                               meta.read_text(encoding="utf-8"), flags=re.M), encoding="utf-8")
        log(f"first seen: pack/{args.new_rev}/ from the merged names; pack/{old_pack.name}/ as it was")
        ca += ["--earlier-cache", f"{old_pack.name}={args.old_cache}"]
    else:
        new_pack = old_pack
        ca += ["--changed-from", args.old_cache]
    run([cp, "unpack", "--cache", args.new_cache, "--rev", args.new_rev, "--src", x],
        log, cwd=scratch, out=scratch / "unpack_new.log")
    run(ca + ["--names", new_pack], log, cwd=REPO, out=scratch / "content_assets_new.log")
    log((scratch / "content_assets_new.log").read_text(encoding="utf-8").rstrip())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tree", required=True, type=Path,
                    help="the content tree, patched in place (OSRS-Content/osrs-content)")
    ap.add_argument("--old-cache", required=True, type=Path)
    ap.add_argument("--old-rev", required=True)
    ap.add_argument("--new-cache", required=True, type=Path)
    ap.add_argument("--new-rev", required=True)
    ap.add_argument("--label",
                    help="names this upgrade's port/ files and scratch unpacks (default: the new revision's "
                         "number). A newer cache of the SAME revision needs one, or its files would replace "
                         "the revision's own: 242 -> 242 of 2026-11-18 is `242_2772`, its OpenRS2 id.")
    ap.add_argument("--old-label", help="names the old cache's scratch unpack (default: --old-rev)")
    ap.add_argument("--scratch", required=True, type=Path)
    ap.add_argument("--cachepack", required=True, type=Path)
    ap.add_argument("--lane-loc-floor", type=int, default=64400)
    ap.add_argument("--lane-underlay-floor", type=int, default=1100)
    args = ap.parse_args()

    # This pipeline patches the tree's export (configs/<rev>/all.<type>, step
    # "authored configs") and its generated layers. An organized tree has
    # neither: every record is whole in a home its lists name
    # (docs/ORGANIZE.md), and a new cache comes in through `cachepack unpack`
    # into the untracked _unpack dump and `cachepack organize` (docs/UNPACK.md,
    # docs/ORGANIZE.md part 2). Refuse rather than patch nothing.
    if not any((records(args.tree.resolve()) / f"all.{kind}").is_file() for kind in ("npc", "obj", "loc")):
        raise SystemExit("cache_upgrade: %s has no configs/<rev>/all.<type> export -- it is organized "
                         "(docs/ORGANIZE.md); introduce the new cache with `cachepack unpack` and "
                         "`cachepack organize` (docs/UNPACK.md), not this pipeline" % args.tree)

    log = Log()
    args.old_cache = args.old_cache.resolve()
    args.new_cache = args.new_cache.resolve()
    tree = args.tree.resolve()
    scratch = args.scratch.resolve()
    scratch.mkdir(parents=True, exist_ok=True)
    cp = args.cachepack.resolve()
    rev = args.label or args.new_rev.replace("osrs", "")
    old_label = args.old_label or args.old_rev
    new_label = f"osrs{args.label}" if args.label else args.new_rev
    assert old_label != new_label, "the old and new cache need different labels (--label / --old-label)"

    raw_old, raw_new, base = scratch / f"raw_{old_label}", scratch / f"raw_{new_label}", scratch / "base_old"
    raw_unpack(cp, args.old_cache, args.old_rev, raw_old, log)
    raw_unpack(cp, args.new_cache, args.new_rev, raw_new, log)

    # The tree as it stands (the old revision), the copy the patch is built in,
    # and the old tree re-exported from the old cache. `-p` keeps mtimes, so a
    # file nothing touched still matches its snapshot by stat alone.
    old, tmp = scratch / "snapshot", scratch / "work"
    for d in (old, tmp, base):
        if d.exists():
            shutil.rmtree(d)
    run(["cp", "-c", "-p", "-R", tree, old], log)
    run(["cp", "-c", "-p", "-R", old, tmp], log)
    run(["cp", "-c", "-R", old, base], log)
    # The base: the old tree re-exported from the old cache. A file that differs
    # from it in the old tree is authored.
    base_proc = subprocess.Popen([str(cp), "unpack", "--cache", str(args.old_cache.resolve()), "--rev",
                                  args.old_rev, "--src", str(base), "--assets"], cwd=scratch,
                                 stdout=open(scratch / "base_old.log", "w"), stderr=subprocess.STDOUT)

    names_log = tmp / "port" / f"cache_upgrade_names_{rev}.tsv"
    run([sys.executable, REPO / "tools" / "cache_upgrade_names.py", "--tree", tmp, "--base", raw_old,
         "--theirs", raw_new, "--log", names_log, "--write"], log)
    renamed_ifaces = set()
    for ln in names_log.read_text(encoding="utf-8").splitlines()[2:]:
        f = ln.split("\t")[0]
        if f.startswith("interfaces/"):
            renamed_ifaces.add(Path(f).stem)

    step_lane_ids(tmp, raw_new, {"loc": args.lane_loc_floor, "underlay": args.lane_underlay_floor}, rev, log)

    step_first_seen_assets(tmp, old, args, cp, scratch, log)

    step_cs2(old, raw_old, raw_new, tmp, rev, log)
    step_removed_records(tmp, raw_old, raw_new, rev, log)
    step_removed_scripts(tmp, raw_old, raw_new, rev, log)

    # The new vars get their `varbit_` kind in the name tables, and the
    # configs are then exported AGAIN so every value that names one (a dbrow's
    # varp column, a multivarbit, a basevar) is written with the final name --
    # the first export wrote the raw spelling (241: `bossvarp,total_mad_angel_
    # kills`, an unknown varp to the packer). Configs only; the assets stand.
    step_var_prefix(tmp, log)
    run([cp, "unpack", "--cache", args.new_cache.resolve(), "--rev", args.new_rev, "--src", tmp],
        log, cwd=scratch, out=scratch / "unpack_new_configs.log")
    step_var_prefix(tmp, log)

    # After the last export: an export rewrites configs/osrs243/all.* whole.
    rc = base_proc.wait()
    assert rc == 0, "re-export of the old tree failed"
    conflicts: list[str] = []
    step_authored_configs(old, base, tmp, log, conflicts)
    step_authored_interfaces(old, base, raw_old, raw_new, tmp, renamed_ifaces, log, conflicts)
    (tmp / "port" / f"cache_upgrade_conflicts_{rev}.tsv").write_text(
        "what\tdetail\n" + "\n".join(conflicts) + "\n", encoding="utf-8")
    log(f"conflicts: {len(conflicts)}")

    step_rename_refs(tmp, rev, log)
    step_authored_new_keys(tmp, raw_old, raw_new, log)
    step_renames(tmp, rev, log)

    apply_in_place(tree, old, tmp, rev, log)

    # Derived files that state the tree's own path or ids, regenerated for it.
    run([sys.executable, REPO / "tools" / "generate_godwars_combat_manifest.py"], log, cwd=REPO)
    (tree / "port" / f"cache_upgrade_{rev}.log").write_text("\n".join(log.lines) + "\n", encoding="utf-8")
    print(f"done: {tree}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
