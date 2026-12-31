#!/usr/bin/env python3
"""Carry a content tree's names onto a newer cache: a three-way merge per id.

`cachepack unpack` onto an existing tree keeps the tree's name for every id it
already names. That protects an authored name, and it is wrong across a cache
upgrade wherever Jagex moved or reused ids: rev 241 inserted `chatbox:crmclose`
at 565, so 565..568 each shifted down a slot and the tree went on calling 567
`chatmodal` (241: `chatoverlay`; `chatmodal` is 568) -- every dialogue opened
into a component the client does not have. Varbit 4398 (`ge_newoffer_price` ->
`pvptut_loadout_a_inv_00`), dbrow 11239 and seq 14172 are the same failure on
reused ids.

So, per id, with the raw unpacks of both caches as base and theirs:

    ours == base           the tree never renamed it      -> theirs (241's name)
    theirs == base         Jagex never renamed it          -> ours   (authored kept)
    both changed           a real conflict                 -> theirs, and logged

"Equal" compares var names without their kind (`varp_`, `varbit_`, `varc_`;
docs/PACK_REVCONFIG.md "Names, not ids, on disk"), and without the id the
spelling before that carried (`varp<id>_`, `varb<id>_`, `varc<id>_`); a var
name taken from the new cache gets its kind back (`varp_<name>`). A filler
(`varbit_5607`, an id Jagex has not named) already spells its kind. An id 241 no longer has keeps the tree's
line (unpack drops the record; the name is then an orphan the compiler reports).
The exception is an interface component the new cache deleted: its line is
dropped, because the name usually lives on at another id of the same interface
and a component name must mean one id.

It writes only the tree's own world's files: an interface's component table
another revision's folder holds (`file("<other>/<name>")`, first seen there)
is copied, with the interface's other files, to `interfaces/<world>/` and the
world's 3_interfaces.pack line is swapped to it, as the editor's save does.

Run it on a CLONE of the tree, before `cachepack unpack --cache <new>`:

    tools/cache_upgrade_names.py --tree X --base raw239 --theirs raw241 \\
        --log X/port/cache_upgrade_names_241.tsv [--write]

raw239 / raw241 are fresh `cachepack unpack --assets` trees of each cache.

Each changed name is logged with why: `upstream` (the tree had the old cache's
name), `conflict` (the tree had its own name for a record the old cache had)
or `authored` (the old cache had no record at that id: the name is the tree's
own record, which the new cache's record at that id is not).

The RENAME TABLE (`<tree>/port/renames.compack`, docs/PACK_REVCONFIG.md
"Names, not ids, on disk") is written from these logs: a player save names
its objs, invs, varps, varbits and dbrows, and a record that kept its id and
changed its name is found under the old name through `<type> <old>=<new>`.
`renames_merge` merges each upgrade's pairs into it (the upgrade tool that
called it, cache_upgrade.py, is retired); for an upgrade's log:

    tools/cache_upgrade_names.py --renames --tree X \
        --log X/port/cache_upgrade_names_243.tsv [--write]
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

LINE_RE = re.compile(r"^(-?\d+)=([^\s]+)(.*)$")
# A var's kind, as its name spells it now, or with the id it carried before.
VAR_PREFIX = re.compile(r"^(?:(?:varb|varp|varc)\d+_|(?:varbit|varp|varc)_(?!\d+$))")
VAR_KIND = {"varbit.pack": "varbit", "varp.pack": "varp", "varc.pack": "varc"}
# A config id table's row in the log: `pack/<type>.pack`. Logs written before
# the id tables moved into pack/<rev>/ spell it `configs/all.<type>.compack`.
CONFIG_TABLE = re.compile(r"pack/(\w+)\.pack|configs/all\.(\w+)\.compack")


def read_names(path: Path) -> dict[int, str]:
    out: dict[int, str] = {}
    if not path.exists():
        return out
    for ln in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = LINE_RE.match(ln)
        if m:
            out[int(m.group(1))] = m.group(2)
    return out


def norm(name: str) -> str:
    return VAR_PREFIX.sub("", name)


def var_name(kind: str, raw: str) -> str:
    """A Jagex var's full name from the cache's spelling: `varp_<name>`. A
    filler (`varp_6271`) and a name that already spells its kind are kept."""
    if raw.startswith(f"{kind}_"):
        return raw
    return f"{kind}_{raw}"


def tree_file(tree: Path, rel: Path) -> Path:
    """`rel` (a name_files path) in `tree`, so one rel names the same table in
    trees of different revisions: a `pack/<file>` is in the tree's own
    revision's folder, `pack/<rev>/<file>` (tools/name_ids.py tree_pack), and an
    `interfaces/<name>.compack` beside the interface's file, where the tree's
    `3_interfaces.pack` line puts it (`file("<rev>/<name>")`)."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    if rel.parts[0] == "pack":
        return Path(name_ids.tree_pack(str(tree))) / rel.relative_to("pack")
    if rel.parts[0] == "interfaces" and len(rel.parts) == 2:
        return Path(name_ids.asset_path(str(tree), "interfaces", rel.stem) + ".compack")
    return tree / rel


def name_files(tree: Path) -> list[Path]:
    """Every id=name table the cache names, as rels tree_file resolves per tree:
    the config id tables (`pack/<rev>/<type>.pack`, returned as
    `pack/<type>.pack`), the asset archive packs (`pack/<rev>/<idx>_<name>.pack`)
    and each interface's component table (`interfaces/<name>.compack`)."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    rels = []
    pack = Path(name_ids.tree_pack(str(tree)))
    if pack.is_dir():
        for f in sorted(os.listdir(pack)):
            if re.fullmatch(r"\d+_.+\.pack|[a-z]\w*\.pack", f):
                rels.append(Path("pack") / f)
    for name, path in sorted(name_ids.tree_asset_paths(str(tree), "interfaces", "compack").items()):
        rels.append(Path("interfaces") / f"{name}.compack")
    return rels


# The config types the server's rename table takes (torirs_server_content.c
# pack_kind_for_type): a line of any other type is a content error at boot.
# A save names obj, inv, varp, varbit and dbrow; the rest are renamed too, so
# a name a script or a hand-kept file still spells resolves the same way.
RENAME_TYPES = ("dbrow", "dbtable", "enum", "hitsplat", "inv", "loc", "npc", "obj", "param", "seq",
                "spotanim", "struct", "varbit", "varp")
# The server reads these spellings as the same type.
RENAME_TYPE_ALIASES = {"namedobj": "obj", "hitmark": "hitsplat"}
RENAMES_REL = Path("port") / "renames.compack"
RENAME_LINE = re.compile(r"^(\S+)\s+([^=\s]+)\s*=\s*(\S+)\s*$")
RENAMES_HEADER = (
    "// Renames: `<type> <old>=<new>`, one record that kept its id and changed its name.\n"
    "// A player save names its records (docs/PACK_REVCONFIG.md \"Names, not ids, on disk\");\n"
    "// the server looks a name it does not have up here before it holds the line.\n"
    "// Written by tools/cache_upgrade.py (tools/cache_upgrade_names.py renames_merge):\n"
    "// one line per old name, chains collapsed to their last name, and no line for a\n"
    "// name the content has again.\n"
)


def rename_pairs(rows) -> list[tuple[str, str, str]]:
    """`(type, old, new)` for each logged name change that is a rename of one
    record: a config of a type the table takes, and not `authored` (the old
    cache had no record at that id, so the new one there is another record)."""
    out = []
    for f, _ident, old, new, why in rows:
        m = CONFIG_TABLE.fullmatch(f)
        kind = m and (m.group(1) or m.group(2))
        if not kind or kind not in RENAME_TYPES or why == "authored":
            continue
        # A var's prefix is part of its name: `varp5_x` -> `x` is a rename
        # (a save matches only the full spelling, "Names, not ids, on disk").
        if old == new:
            continue
        out.append((kind, old, new))
    return out


def read_log(path: Path) -> list[tuple[str, ...]]:
    rows = []
    for ln in path.read_text(encoding="utf-8").splitlines():
        if not ln or ln.startswith("#") or ln.startswith("file\t"):
            continue
        cols = ln.split("\t")
        if len(cols) == 5:
            rows.append(tuple(cols))
    return rows


def live_names(tree: Path) -> dict[str, set[str]]:
    """Every name the content has, per type, as the server reads them: the
    tree revision's id table (`pack/<rev>/<kind>.pack`: tools/name_ids.py).
    Exactly as they are
    spelled: a save's `bankpin_code` is not `varp_torirs_bankpin_code`."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    live: dict[str, set[str]] = {}
    for kind in RENAME_TYPES:
        names = set(name_ids.id_map(str(tree), kind))
        live[kind] = names
    return live


def renames_merge(text: str, pairs: list[tuple[str, str, str]], live: dict[str, set[str]],
                  label: str = "") -> str:
    """The rename table `text` with `pairs` merged in, in order.

    - one line per `<type> <old>` (the server refuses two): a later pair for
      the same old name replaces the earlier;
    - a chain A->B, B->C is collapsed to A->C, B->C, so a save written before
      both upgrades resolves in one step;
    - a line whose old name the content has again goes: the name resolves as
      it is (A->B then B->A is A live again, and A->B would be a cycle); a
      cycle of names the content has none of goes whole;
    - every other line of the file, comments included, stays where it is, and
      the new pairs are appended under a comment naming `label`.
    """
    lines = text.splitlines(keepends=True) if text else []
    entries: dict[tuple[str, str], str] = {}
    where: dict[tuple[str, str], int] = {}
    keep = [True] * len(lines)
    for i, raw in enumerate(lines):
        body = raw.split("//", 1)[0].strip()
        m = RENAME_LINE.match(body)
        if not m:
            continue
        kind = RENAME_TYPE_ALIASES.get(m.group(1), m.group(1))
        key = (kind, m.group(2))
        if key in where:
            keep[where[key]] = False  # the later line stands, as the later pair would
        where[key] = i
        entries[key] = m.group(3)
    added: list[tuple[str, str]] = []
    for kind, old, new in pairs:
        key = (RENAME_TYPE_ALIASES.get(kind, kind), old)
        if key not in entries and key not in added:
            added.append(key)
        entries[key] = new

    def is_live(kind: str, name: str) -> bool:
        return name in live.get(kind, set())

    final: dict[tuple[str, str], str | None] = {}
    for key in entries:
        kind, old = key
        if is_live(kind, old):
            final[key] = None
            continue
        seen = {old}
        cur = entries[key]
        while (kind, cur) in entries and cur not in seen and not is_live(kind, cur):
            seen.add(cur)
            cur = entries[(kind, cur)]
        if cur in seen:
            final[key] = None  # a cycle: no name in it is the record's now
        else:
            final[key] = cur

    out: list[str] = []
    for i, raw in enumerate(lines):
        body = raw.split("//", 1)[0].strip()
        m = RENAME_LINE.match(body)
        if not m:
            out.append(raw)
            continue
        if not keep[i]:
            continue
        key = (RENAME_TYPE_ALIASES.get(m.group(1), m.group(1)), m.group(2))
        new = final.get(key)
        if new is None:
            continue
        if new != m.group(3):
            comment = raw.split("//", 1)[1].rstrip("\n") if "//" in raw else ""
            raw = f"{key[0]} {key[1]}={new}" + (f" //{comment}" if comment else "") + "\n"
        if not raw.endswith("\n"):
            raw += "\n"
        out.append(raw)
    fresh = [k for k in added if final.get(k) is not None]
    if fresh:
        if not out:
            out.append(RENAMES_HEADER)
        out.append(f"\n// {label or 'cache upgrade'}: {len(fresh)} rename(s)\n")
        for key in sorted(fresh):
            out.append(f"{key[0]} {key[1]}={final[key]}\n")
    return "".join(out)


def write_renames(tree: Path, rows, label: str) -> tuple[str, str]:
    """The tree's rename table before and after this upgrade's `rows`."""
    path = tree / RENAMES_REL
    before = path.read_text(encoding="utf-8") if path.exists() else ""
    after = renames_merge(before, rename_pairs(rows), live_names(tree), label)
    return before, after


def merge_file(rel: Path, tree: Path, base: Path, theirs: Path, log: list, dropped: list) -> str | None:
    ours_path = tree_file(tree, rel)
    B = read_names(tree_file(base, rel))
    T = read_names(tree_file(theirs, rel))
    if not T:
        return None
    kind = VAR_KIND.get(rel.name)
    theirs_names = set(T.values())
    rebuilt = rel.parts[0] == "interfaces" and any(i not in T for i in B)
    lines = ours_path.read_text(encoding="utf-8", errors="replace").splitlines(keepends=True)
    changed = False
    out = []
    for ln in lines:
        m = LINE_RE.match(ln.rstrip("\n"))
        if not m:
            out.append(ln)
            continue
        ident = int(m.group(1))
        ours = m.group(2)
        rest = m.group(3)
        if ident not in T:
            # A component the old cache had and the new one does not: Jagex
            # rebuilt the interface, and the names it kept now sit on other
            # ids. 242 of 2026-11-18 cut `misc_both_manage` from 164 components
            # to 101; the 63 stale lines repeated 28 of the new names, and the
            # server refuses a component name that means two ids. A config id
            # keeps its line (the docstring); a component line goes.
            if rel.parts[0] == "interfaces" and ident in B:
                dropped.append((rel.as_posix(), ident, ours))
                changed = True
                continue
            out.append(ln)
            continue
        theirs_name = T[ident]
        base_name = B.get(ident)
        if norm(theirs_name) == norm(ours):
            out.append(ln)
            continue
        if base_name is not None and norm(theirs_name) == norm(base_name):
            out.append(ln)  # Jagex kept the name; the tree's own spelling stands
            continue
        # Jagex dropped a name the old cache had, and the record is still there:
        # a filler is no name (242: varbit 5607, displayname_changedthissession,
        # became `varbit_5607` and tutorial.rs2 stopped compiling).
        # Not so where the name moved to another id, or in an interface the
        # new cache rebuilt (it lost components): there the id is a different
        # component now, and the old name on it is wrong, or a duplicate
        # (`misc_both_manage:miscb_if_wood_icon1` went from 39 to 7).
        if base_name is not None and re.fullmatch(rf"[a-z]+_{ident}", theirs_name) \
                and not rebuilt and base_name not in theirs_names:
            out.append(ln)
            continue
        new = var_name(kind, theirs_name) if kind else theirs_name
        if base_name is None:
            # The old cache had no record here: `ours` is the tree's own record
            # on an id the cache left blank, and the new cache's is another one.
            log.append((rel.as_posix(), ident, ours, new, "authored"))
        elif norm(ours) == norm(base_name):
            log.append((rel.as_posix(), ident, ours, new, "upstream"))
        else:
            log.append((rel.as_posix(), ident, ours, new, "conflict"))
        # The pack line's trailing fields (a script's hashcode) are re-derived by
        # unpack; only the name is ours to set.
        out.append(f"{ident}={new}{rest}\n")
        changed = True
    return "".join(out) if changed else None


def own_place(tree: Path, rel: Path, write: bool) -> Path:
    """Where an edit of `rel` goes: the file itself when it is in the tree's
    own world's place. An interface's component table in another revision's
    folder (`interfaces/<other>/<name>.compack`, "first seen": the world's
    3_interfaces.pack line says `file("<other>/<name>")`) is that revision's
    file too, so, as the editor's save does, the interface's files are copied
    to `interfaces/<world>/<name>.*` and the world's line is swapped to
    `file("<world>/<name>")`; the other folder is not touched. With `write`
    False nothing moves."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402
    path = tree_file(tree, rel)
    if rel.parts[0] != "interfaces":
        return path
    world = name_ids.tree_rev(str(tree))
    name = rel.stem
    stem = name_ids.asset_files(str(tree), "interfaces").get(name, f"{world}/{name}")
    if stem == f"{world}/{name}":
        return path
    new_stem = f"{world}/{name}"
    if not write:
        return tree / "interfaces" / (new_stem + ".compack")
    old_dir = tree / "interfaces" / os.path.dirname(stem)
    new_dir = tree / "interfaces" / world
    base = os.path.basename(stem)
    moved = [f for f in sorted(os.listdir(old_dir)) if f.split(".", 1)[0] == base]
    for f in moved:
        target = new_dir / (name + f[len(base):])
        if target.exists():
            sys.exit(f"cache_upgrade_names: {target} is there already, and the world's line says "
                     f"its interface is {stem}: say which one {world} means first")
    new_dir.mkdir(parents=True, exist_ok=True)
    for f in moved:
        (new_dir / (name + f[len(base):])).write_bytes((old_dir / f).read_bytes())
    table = Path(name_ids.tree_pack(str(tree))) / (name_ids.ASSET_PACKS["interfaces"] + ".pack")
    lines = table.read_text(encoding="utf-8").splitlines(keepends=True)
    for i, ln in enumerate(lines):
        ident, eq, rest = ln.partition("=")
        if not eq or not ident.strip().isdigit() or not rest.split() or rest.split()[0] != name:
            continue
        body = ln.rstrip("\n")
        if f'file("{stem}")' in body:
            body = body.replace(f'file("{stem}")', f'file("{new_stem}")')
        else:
            body += f' file("{new_stem}")'
        lines[i] = body + ln[len(ln.rstrip("\n")):]
        break
    else:
        sys.exit(f"cache_upgrade_names: {table} has no line for interface {name}")
    table.write_text("".join(lines), encoding="utf-8")
    name_ids._asset_files_cache.clear()
    print(f"interfaces/{stem}.* is another revision's: copied to interfaces/{new_stem}.* "
          f"and {table.name}'s line swapped")
    return new_dir / (name + ".compack")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tree", required=True, type=Path)
    ap.add_argument("--base", type=Path)
    ap.add_argument("--theirs", type=Path)
    ap.add_argument("--log", required=True, type=Path, action="append",
                    help="the name log to write; with --renames, the logs to merge, oldest first")
    ap.add_argument("--renames", action="store_true",
                    help="merge the --log files' renames into <tree>/port/renames.compack")
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    if args.renames:
        path = args.tree / RENAMES_REL
        text = path.read_text(encoding="utf-8") if path.exists() else ""
        live = live_names(args.tree)
        for log_path in args.log:
            text = renames_merge(text, rename_pairs(read_log(log_path)), live, log_path.stem)
        count = sum(1 for ln in text.splitlines() if RENAME_LINE.match(ln.split("//", 1)[0].strip()))
        print(f"{path}: {count} rename(s)" + ("" if args.write else " (dry run; --write to apply)"))
        if args.write:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        return 0
    if args.base is None or args.theirs is None or len(args.log) != 1:
        ap.error("--base, --theirs and one --log are needed to merge names")
    args.log = args.log[0]

    log: list = []
    dropped: list = []
    edits: dict[Path, str] = {}
    for rel in name_files(args.tree):
        text = merge_file(rel, args.tree, args.base, args.theirs, log, dropped)
        if text is not None:
            edits[rel] = text

    by_file: dict[str, list[int]] = {}
    for f, _, _, _, how in log:
        c = by_file.setdefault(f, [0, 0, 0])
        c[("upstream", "conflict", "authored").index(how)] += 1
    for f, (up, conf, own) in sorted(by_file.items(), key=lambda kv: -sum(kv[1]))[:40]:
        print(f"{f:48s} upstream={up:5d} conflict={conf:4d} authored={own:4d}")
    for f in sorted({d[0] for d in dropped}):
        print(f"{f:48s} {sum(1 for d in dropped if d[0] == f):5d} line(s) of deleted components dropped")
    print(f"{len(log)} names in {len(edits)} files"
          + ("" if args.write else " (dry run; --write to apply)"))
    for rel in sorted(edits):
        place = own_place(args.tree, rel, False)
        if place != tree_file(args.tree, rel):
            print(f"{rel.as_posix():48s} is another revision's file: written as {place}"
                  + ("" if args.write else " (on --write)"))
    if not args.write:
        return 0
    for rel, text in edits.items():
        own_place(args.tree, rel, True).write_text(text, encoding="utf-8")
    args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("w", encoding="utf-8") as fh:
        fh.write("# tools/cache_upgrade_names.py: names changed by the cache upgrade.\n")
        fh.write("file\tid\ttree_name\tnew_name\twhy\n")
        for row in log:
            fh.write("\t".join(str(x) for x in row) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
