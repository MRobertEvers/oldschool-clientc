#!/usr/bin/env python3
"""Phase 6 of docs/PACK_REVCONFIG.md: the content migration, as a tool.

    python3 tools/pack_names_migrate.py --content <tree> --cache <cache dir>
        [--code <repo>] [--step vars|maps|tables|all] [--write] [--report FILE]

`<tree>` is the content tree (`OSRS-Content/osrs-content`), `<cache dir>` the
Jagex cache of the tree's revision (`cache.osrs243`), `<repo>` a source
checkout whose code and tests spell the tree's names (this repository). Dry
run unless `--write`. Every step is idempotent: run twice, the second run
changes nothing. Other sessions keep committing the old spellings until this
lands, so the migration is re-run at merge time: what it reads is whatever the
tree holds then, never a list captured today.

Steps, in order (`--step all` runs them in this order):

vars    Every varp, varbit and varc name loses its id
        (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"):

            varp1672_piscquest_main     -> varp_piscquest_main
            varb5705_wildwars_damage... -> varbit_wildwars_damage...
            varc181_meslayermode        -> varc_meslayermode
            varp6271_varp_6271          -> varp_6271      (Jagex, unnamed)
            varp6402_bankpin_code       -> varp_torirs_bankpin_code (ours)

        Ours (`torirs` after the kind) is every name a ledger allocated
        (`pack/<rev>/varp.alloc`), every table line at an id the revision's cache
        does not hold that has a record block (the server varbits 20414..,
        a lane's additions), and a lane's own spelling of an id that it
        declares a block for. A line with no block anywhere is a stale
        gameval line the cache upgrade kept and keeps Jagex's shape.
        The name is rewritten wherever it is spelled: it is a single token
        that carries its id, so a whole-token match cannot hit anything
        else. Historical records under `port/` (upgrade logs, rebase maps,
        removed scripts) are left as they were written. One rename line per
        var goes to `port/renames.compack` (`varp varp6402_bankpin_code=
        varp_torirs_bankpin_code`), which the server consults before it
        holds a save's name, and which this step reads back on a later run,
        so an old spelling committed after the first run is still rewritten.
        varn and vars names carry no id and no Jagex name can share them;
        they are left as spelled.
        A Jagex id whose gameval (index 24) gives a name must carry that
        name: any other spelling is an ERROR naming both, and the step
        writes nothing until the tree says the cache's name. An id whose
        gameval gives none is listed for review (an older revision's name,
        or ours on a Jagex id: say so with `--ours` or `// authored`). On a
        revision whose gameval labels every var, that list is empty.

maps    Lane map text (`ported/*/maps/*.jl2`, `*.jm2`) places locs by name
        instead of by id: `0 2 12: 64459 4 3` -> `0 2 12: qbd_cave_wall 4 3`.
        A loc id Jagex's cache names keeps its id only when the name is not
        the tree's (a name is used only where the lane's tables bind it
        exactly once).

tables  Our name tables lose their ids (rule 3). Each `<type>.alloc` (the
        tree's pack/<rev>/ and each lane's pack/) becomes `<type>.names` in the same
        line order: a name that tree's `<type>.client` listed stays pinned
        (`id=name`, a client cache holds it), every other one is a bare name
        the build numbers (rscache_nameids.h); `.alloc`, `.client`,
        `.server` and content.ini's `[namespace:*] base =` floors go.
        `--report-ids FILE` writes `ns old new name lane` per record.

`--code <repo>` applies the vars rename to that checkout's text sources too
(C, headers, Python, makefiles, docs), the same whole-token rule.

`--report FILE` writes the rename table and the counts.
"""

from __future__ import annotations

import argparse
import functools
import os
import re
import struct
import subprocess
import sys
import zlib
import bz2
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

# ---------------------------------------------------------------- dat2 (read)


def _read_group(cache: Path, index: int, group: int) -> bytes:
    with open(cache / f"main_file_cache.idx{index}", "rb") as f:
        f.seek(group * 6)
        entry = f.read(6)
    if len(entry) < 6:
        raise SystemExit(f"{cache}: index {index} has no group {group}")
    size = int.from_bytes(entry[:3], "big")
    sector = int.from_bytes(entry[3:], "big")
    out = bytearray()
    with open(cache / "main_file_cache.dat2", "rb") as d:
        while len(out) < size:
            d.seek(sector * 520)
            if group > 0xFFFF:
                head = d.read(10)
                nxt = int.from_bytes(head[6:9], "big")
                out += d.read(min(510, size - len(out)))
            else:
                head = d.read(8)
                nxt = int.from_bytes(head[4:7], "big")
                out += d.read(min(512, size - len(out)))
            sector = nxt
    return bytes(out)


def _unpack(container: bytes) -> bytes:
    kind = container[0]
    length = struct.unpack(">I", container[1:5])[0]
    if kind == 0:
        return container[5:5 + length]
    body = container[9:9 + length]
    if kind == 1:
        return bz2.decompress(b"BZh1" + body)
    return zlib.decompress(body[10:], -15)


def cache_file_ids(cache: Path, index: int) -> dict[int, list[int]]:
    """group id -> file ids, from index `index`'s reference table."""
    b = _unpack(_read_group(cache, 255, index))
    proto = b[0]
    p = 5 if proto >= 6 else 1
    flags = b[p]
    p += 1

    def smart() -> int:
        nonlocal p
        if proto >= 7 and b[p] & 0x80:
            v = struct.unpack(">I", b[p:p + 4])[0] & 0x7FFFFFFF
            p += 4
            return v
        v = struct.unpack(">H", b[p:p + 2])[0]
        p += 2
        return v

    n = smart()
    groups, acc = [], 0
    for _ in range(n):
        acc += smart()
        groups.append(acc)
    if flags & 1:
        p += 4 * n          # name hashes
    p += 4 * n              # crcs
    if flags & 8:
        p += 4 * n          # uncompressed crcs
    if flags & 2:
        p += 64 * n         # whirlpool
    if flags & 4:
        p += 8 * n          # sizes
    p += 4 * n              # versions
    counts = [smart() for _ in range(n)]
    out = {}
    for g, c in zip(groups, counts):
        acc, files = 0, []
        for _ in range(c):
            acc += smart()
            files.append(acc)
        out[g] = files
    return out


def cache_group_files(cache: Path, index: int, group: int) -> dict[int, bytes]:
    """file id -> bytes of one group (a multi-file archive split)."""
    fids = cache_file_ids(cache, index)[group]
    data = _unpack(_read_group(cache, index, group))
    if len(fids) == 1:
        return {fids[0]: data}
    chunks = data[-1]
    n = len(fids)
    p = len(data) - 1 - chunks * n * 4
    out = [bytearray() for _ in range(n)]
    q, off = p, 0
    for _ in range(chunks):
        acc = 0
        for i in range(n):
            acc += struct.unpack(">i", data[q:q + 4])[0]
            q += 4
            out[i] += data[off:off + acc]
            off += acc
    return {f: bytes(o) for f, o in zip(fids, out)}


# Index 2 groups of the dat2 OldSchool revisions.
CONFIG_GROUP = {"varbit": 14, "varp": 16, "varc": 19}
# The gameval archives (index 24) that name them.
GAMEVAL_GROUP = {"varp": 3, "varbit": 4, "varc": 15}
GAMEVAL_INDEX = 24

# ---------------------------------------------------------------- names

# A var's old spelling: its kind's prefix, its id, its name.
OLD_PREFIX = {"varp": "varp", "varbit": "varb", "varc": "varc"}
OLD_KIND = {v: k for k, v in OLD_PREFIX.items()}
OLD_VAR = re.compile(r"^(varp|varb|varc)(\d+)_([A-Za-z0-9_]+)$")
OLD_TOKEN = re.compile(r"(?<![A-Za-z0-9_])(?:varp|varb|varc)\d+_[A-Za-z0-9_]+")
LINE = re.compile(r"^(\d+)=(\S+)(.*)$")
TORIRS = "torirs"
KEEP_LINE = "pack-names: old spelling"


def new_var_name(kind: str, ident: int, base: str, ours: bool) -> str:
    """The id-free spelling. A placeholder (`varbit_123` as the base of id
    123) is the id as its name: `varbit_123`."""
    if base == f"{kind}_{ident}":
        return f"{kind}_{ident}" if not ours else f"{kind}_{TORIRS}_{ident}"
    if ours:
        if base.startswith(f"{TORIRS}_"):
            return f"{kind}_{base}"
        return f"{kind}_{TORIRS}_{base}"
    return f"{kind}_{base}"


def read_table_notes(path: Path) -> list[tuple[int, str, str]]:
    """(id, name, trailing note) per `id=name  // note` line."""
    out = []
    if not path.exists():
        return out
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = LINE.match(raw)
        if m:
            note = m.group(3).split("//", 1)[1].strip() if "//" in m.group(3) else ""
            out.append((int(m.group(1)), m.group(2), note))
    return out


def read_table(path: Path) -> list[tuple[int, str]]:
    out = []
    if not path.exists():
        return out
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = LINE.match(raw)
        if m:
            out.append((int(m.group(1)), m.group(2)))
    return out


def tree_pack(tree: Path) -> Path:
    """The tree's own pack folder, `pack/<rev>/` by its meta.ini
    (tools/name_ids.py tree_pack). A lane's is `ported/<lane>/pack/`."""
    sys.path.insert(0, str(HERE))
    import name_ids  # noqa: E402
    return Path(name_ids.tree_pack(str(tree)))


def block_names(dirs: list[Path], kind: str) -> set[str]:
    """Every `[name]` a config file of `kind` declares under `dirs`."""
    names: set[str] = set()
    head = re.compile(r"^\[([^\]\s]+)\]", re.M)
    for d in dirs:
        if not d.exists():
            continue
        if under_revision(d):
            continue
        for root, _dirs, files in walk_tree(d):
            for f in files:
                if f == f"all.{kind}" or f.endswith(f".{kind}"):
                    text = Path(root, f).read_text(encoding="utf-8", errors="replace")
                    names.update(head.findall(text))
    return names


class VarMap:
    """Old spelling -> new spelling, for every var the tree's tables name,
    plus every rename line already in `port/renames.compack` (so a second
    run, or an old spelling committed after the first, still resolves)."""

    def __init__(self, tree: Path, cache: Path, ours_list: set[str] | None = None) -> None:
        self.tree = tree
        self.map: dict[str, str] = {}
        self.kind: dict[str, str] = {}
        self.why: dict[str, str] = {}
        # Names at an id the cache holds that the cache's own gameval does
        # not give: an older revision's Jagex name the upgrade kept, or one
        # this tree authored on a Jagex id. Nothing in the tree says which;
        # a `// authored` note on the line, or `--ours`, says ours.
        self.review: list[tuple[str, int, str, str | None]] = []
        # Names at an id the cache holds whose gameval DOES give a name, and
        # a different one: an error, with both spellings (the cache's name
        # wins; nothing is renamed by this tool on its own say-so).
        self.mismatch: list[tuple[str, int, str, str]] = []
        ours_list = ours_list or set()
        files = cache_file_ids(cache, 2)
        in_cache = {k: set(files.get(g, [])) for k, g in CONFIG_GROUP.items()}
        gameval: dict[str, dict[int, str]] = {}
        for k, g in GAMEVAL_GROUP.items():
            try:
                gameval[k] = {i: b.split(b"\0")[0].decode("latin-1")
                              for i, b in cache_group_files(cache, GAMEVAL_INDEX, g).items()}
            except (KeyError, OSError, SystemExit):
                gameval[k] = {}
        authored = {k: {ident for ident, _n, note in read_table_notes(tree / "configs" / f"all.{k}.compack")
                        if "authored" in note} for k in OLD_PREFIX}
        lanes = sorted(p for p in (tree / "ported").iterdir() if p.is_dir() and not is_revision_dir(p)) \
            if (tree / "ported").is_dir() else []

        for kind in OLD_PREFIX:
            main_blocks = block_names([tree / "configs", tree / "server"], kind)
            base = dict(read_table(tree / "configs" / f"all.{kind}.compack"))
            for ident, name in base.items():
                m = OLD_VAR.match(name)
                rest = m.group(3) if m else None
                ours = (ident not in in_cache[kind] and name in main_blocks) \
                    or ident in authored[kind] or name in ours_list or (rest in ours_list)
                # The name as the cache would say it: the old spelling's tail,
                # or a migrated Jagex spelling's (`varbit_<base>`).
                if m:
                    cur = rest
                elif name == f"{kind}_{ident}":
                    cur = name  # the placeholder, as the old spelling's tail was
                elif name.startswith(f"{kind}_") and not name.startswith(f"{kind}_{TORIRS}_"):
                    cur = name[len(kind) + 1:]
                else:
                    cur = None
                given = gameval[kind].get(ident) if gameval[kind] else None
                if cur is not None and ident in in_cache[kind] and not ours and given \
                        and given != cur:
                    self.mismatch.append((kind, ident, name, new_var_name(kind, ident, given, False)))
                elif cur is not None and ident in in_cache[kind] and cur != f"{kind}_{ident}" \
                        and gameval[kind] and given is None:
                    self.review.append((kind, ident, name, None))
                self._add(kind, ident, name, ours=ours, why="table")
            for ident, name in read_table(tree_pack(tree) / f"{kind}.alloc"):
                self._add(kind, ident, name, ours=True, why="alloc")
            # A lane's line is ours when any tree declares its record: two
            # lanes carry one copy of `content_restrict_summoning_serverside`
            # and only one of them its block.
            lane_blocks = main_blocks | block_names(
                [d for lane in lanes for d in (lane / "configs", lane / "server")], kind)
            for lane in lanes:
                for ident, name in read_table(lane / "configs" / f"all.{kind}.compack"):
                    if base.get(ident) == name:
                        continue
                    self._add(kind, ident, name, ours=name in lane_blocks,
                              why=f"lane {lane.name}")
                for ident, name in read_table(lane / "pack" / f"{kind}.alloc"):
                    self._add(kind, ident, name, ours=True, why=f"lane {lane.name} alloc")

        # Renames this tool wrote on an earlier run: still the answer for an
        # old spelling that reappears.
        for kind, old, new in read_renames(tree / RENAMES_REL):
            if kind in OLD_PREFIX and OLD_VAR.match(old) and old not in self.map:
                self.map[old] = new
                self.kind[old] = kind
                self.why[old] = "renames"

        # The current name of every id, for an old spelling no table and no
        # rename line holds any more (a varc's, which the rename table does
        # not take): `varc181_x` is `varc_x` when varc 181 is called that now.
        self.current: dict[tuple[str, int], set[str]] = {}
        for kind in OLD_PREFIX:
            for root, pack in [(tree, tree_pack(tree))] + [(lane, lane / "pack") for lane in lanes]:
                for path in (root / "configs" / f"all.{kind}.compack", pack / f"{kind}.alloc"):
                    for ident, name in read_table(path):
                        self.current.setdefault((kind, ident), set()).add(name)

        seen: dict[tuple[str, str], str] = {}
        for old, new in self.map.items():
            key = (self.kind[old], new)
            other = seen.get(key)
            # Two spellings of one id may land on one name only when they are
            # one record (a lane's copy of a main line is skipped above).
            if other is not None and other != old:
                o, n = OLD_VAR.match(other), OLD_VAR.match(old)
                if not (o and n and o.group(2) == n.group(2)):
                    raise SystemExit(f"vars: {other} and {old} both become {new}")
            seen[key] = old

    def _add(self, kind: str, ident: int, name: str, ours: bool, why: str) -> None:
        m = OLD_VAR.match(name)
        if not m:
            return  # already id-free
        if OLD_KIND[m.group(1)] != kind or int(m.group(2)) != ident:
            raise SystemExit(f"vars: {kind} {ident}={name}: the name's id is not its line's")
        new = new_var_name(kind, ident, m.group(3), ours)
        prev = self.map.get(name)
        if prev is not None and prev != new:
            raise SystemExit(f"vars: {name} is {prev} in one table and {new} in another")
        self.map[name] = new
        self.kind[name] = kind
        self.why[name] = why

    def by_id(self, tok: str) -> str | None:
        m = OLD_VAR.match(tok)
        if not m:
            return None
        kind, ident, base = OLD_KIND[m.group(1)], int(m.group(2)), m.group(3)
        names = self.current.get((kind, ident), set())
        for ours in (False, True):
            new = new_var_name(kind, ident, base, ours)
            if new in names:
                return new
        return None

    def rewrite(self, text: str) -> tuple[str, int, set[str]]:
        """`text` with every old spelling replaced. A line that says
        `pack-names: old spelling` quotes the old shape on purpose (a reader
        that still accepts it) and is left alone."""
        if KEEP_LINE in text:
            parts = text.split("\n")
            total, unknown = 0, set()
            for i, part in enumerate(parts):
                if KEEP_LINE in part:
                    continue
                parts[i], n, unk = self._rewrite(part)
                total += n
                unknown |= unk
            return "\n".join(parts), total, unknown
        return self._rewrite(text)

    def _rewrite(self, text: str) -> tuple[str, int, set[str]]:
        count = 0
        unknown: set[str] = set()

        def sub(m: re.Match) -> str:
            nonlocal count
            tok = m.group(0)
            new = self.map.get(tok) or self.by_id(tok)
            if new is None:
                # A longer token may be a var name glued to a suffix the
                # writer meant as text (`varp101_qp` is the name; `varp101_qp_x`
                # a different word): only whole known tokens are rewritten.
                unknown.add(tok)
                return tok
            count += 1
            return new
        return OLD_TOKEN.sub(sub, text), count, unknown


# ---------------------------------------------------------------- renames

RENAMES_REL = Path("port") / "renames.compack"
# The kinds a save names, and so the server's rename table takes
# (torirs_server_content.c pack_kind_for_type): a varc is never saved.
RENAME_KINDS = ("varp", "varbit")
RENAME_LINE = re.compile(r"^(\S+)\s+([^=\s]+)\s*=\s*(\S+)\s*$")


def read_renames(path: Path) -> list[tuple[str, str, str]]:
    out = []
    if not path.exists():
        return out
    for raw in path.read_text(encoding="utf-8").splitlines():
        s = raw.strip()
        if not s or s.startswith("//") or s.startswith("#"):
            continue
        m = RENAME_LINE.match(s)
        if m:
            out.append((m.group(1), m.group(2), m.group(3)))
    return out


RENAMES_HEADER = (
    "// Renames: `<type> <old>=<new>`, one record that kept its id and changed its name.\n"
    "// A player save names its records (docs/PACK_REVCONFIG.md \"Names, not ids, on disk\");\n"
    "// the server looks a name it does not have up here before it holds the line.\n"
    "// Written by tools/cache_upgrade.py (tools/cache_upgrade_names.py renames_merge)\n"
    "// and tools/pack_names_migrate.py: one line per old name, chains collapsed to\n"
    "// their last name, and no line for a name the content has again.\n"
)


def merge_renames(tree: Path, pairs: list[tuple[str, str, str]]) -> tuple[str, str]:
    """(before, after) text of the rename table with `pairs` merged in.

    One line per `<type> <old>`; a chain A->B, B->C collapses to A->C, B->C;
    an existing line whose new name this run renamed again is re-pointed."""
    path = tree / RENAMES_REL
    before = path.read_text(encoding="utf-8") if path.exists() else ""
    head, rows = [], []
    for raw in before.splitlines():
        s = raw.strip()
        m = RENAME_LINE.match(s) if s and not s.startswith("//") and not s.startswith("#") else None
        if m:
            rows.append([m.group(1), m.group(2), m.group(3)])
        elif not rows:
            head.append(raw)
    rows = [r for r in rows if not (OLD_VAR.match(r[1]) and r[0] not in RENAME_KINDS)]
    index = {(t, o): r for r in rows for t, o in [(r[0], r[1])]}
    for t, old, new in pairs:
        row = index.get((t, old))
        if row is None:
            row = [t, old, new]
            rows.append(row)
            index[(t, old)] = row
        row[2] = new
    # Collapse chains.
    final = {(r[0], r[1]): r[2] for r in rows}
    for r in rows:
        seen = 0
        while (r[0], r[2]) in final and final[(r[0], r[2])] != r[2] and seen < 16:
            r[2] = final[(r[0], r[2])]
            seen += 1
    body = "".join(f"{t} {o}={n}\n" for t, o, n in rows if o != n)
    header = "\n".join(head) + "\n" if head else RENAMES_HEADER
    after = header + body
    return before, after


# ---------------------------------------------------------------- files

SKIP_SUFFIXES = {".png", ".jpg", ".jpeg", ".bmp", ".ogg", ".wav", ".mid", ".jmid",
                 ".dat", ".bin", ".gz", ".zip", ".jar", ".class", ".so", ".o", ".a",
                 ".model", ".ob2", ".ob3", ".dat2", ".idx", ".cs2b", ".png8"}
# Records of what happened, kept as written: upgrade logs, rebase maps, the
# scripts an upgrade removed. Rewriting them would make them lie.
HISTORY = re.compile(r"(^|/)port/(alloc_rebase_|cache_upgrade_|lane_id_rebase_|removed_|stale_)")
MARKER = "// @rscache-lossless-v1 "


def fnv1a64(data: bytes) -> int:
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def _bytes(text: str) -> bytes:
    return text.encode("utf-8", errors="surrogateescape")


def stamp_ok(text: str) -> bool:
    i = text.find(MARKER)
    if i < 0:
        return False
    j = i + len(MARKER)
    return text[j:j + 16] == f"{fnv1a64(_bytes(text[:i])):016x}"


def restamp(text: str) -> str:
    """A decompiled `.cs2` carries a fingerprint of the text above its
    marker. Re-stamped only where the old stamp held (see rewrite_files)."""
    i = text.find(MARKER)
    if i < 0:
        return text
    j = i + len(MARKER)
    return text[:j] + f"{fnv1a64(_bytes(text[:i])):016x}" + text[j + 16:]


# A revision's own folder (`configs/osrs1`, `pack/osrs1`, `server/scripts/osrs1`,
# ...) is marked by a `.revision` file: its names are that revision's cache's,
# not the tree's, so this tool never reads or rewrites anything under one.
REVISION_MARKER = ".revision"


@functools.lru_cache(maxsize=None)
def is_revision_dir(d: Path) -> bool:
    return (d / REVISION_MARKER).is_file()


def under_revision(path: Path) -> bool:
    """`path` is in (or is) a folder a `.revision` file marks."""
    d = path if path.is_dir() else path.parent
    for p in (d, *d.parents):
        if is_revision_dir(p):
            return True
    return False


def walk_tree(top: Path):
    """os.walk, never entering a revision's own folder."""
    for root, dirs, files in os.walk(top):
        if is_revision_dir(Path(root)):
            dirs[:] = []
            continue
        dirs[:] = [d for d in dirs if not is_revision_dir(Path(root) / d)]
        yield root, dirs, files


def git_files(root: Path, sub: str = ".") -> list[Path]:
    # Tracked and not-yet-added files alike (not ignored ones: build output),
    # outside every revision's own folder.
    out = subprocess.run(["git", "-C", str(root), "ls-files", "-z", "-co", "--exclude-standard", "--", sub],
                         capture_output=True, check=True).stdout.decode()
    return [root / f for f in out.split("\0") if f and not under_revision(root / f)]


def text_of(path: Path) -> str | None:
    if path.suffix.lower() in SKIP_SUFFIXES or not path.is_file():
        return None
    data = path.read_bytes()
    if b"\0" in data[:8192]:
        return None
    # Not every text file is UTF-8 (`configs/all.loc` carries cp1252 names):
    # bytes that are not survive the round trip unchanged.
    return data.decode("utf-8", errors="surrogateescape")


def rewrite_files(files: list[Path], root: Path, varmap: VarMap, write: bool,
                  skip=lambda rel: False) -> tuple[int, int, dict[str, set[str]]]:
    changed = refs = 0
    unknown: dict[str, set[str]] = {}
    for path in files:
        rel = path.relative_to(root).as_posix()
        if HISTORY.search(rel) or skip(rel):
            continue
        text = text_of(path)
        if text is None or not OLD_TOKEN.search(text):
            continue
        new, n, unk = varmap.rewrite(text)
        if unk:
            unknown[rel] = unk
        if n and new != text:
            if path.suffix == ".cs2" and stamp_ok(text):
                new = restamp(new)
            changed += 1
            refs += n
            if write:
                path.write_bytes(new.encode("utf-8", errors="surrogateescape"))
    return changed, refs, unknown


SERVER_ONLY_BASE = 0x01000000


def read_names_list(path: Path) -> list[str]:
    """A membership list (`<type>.client`): one name per line."""
    out = []
    if not path.exists():
        return out
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        s = raw.strip()
        if not s or s.startswith(("//", "#", ";")):
            continue
        out.append(s.split()[0])
    return out


NAMES_HEADER = (
    "// Our {ns} names (docs/PACK_REVCONFIG.md, \"Name tables: one format, one id rule\").\n"
    "// `id=name` is pinned: a record a client cache holds, whose id that cache fixes.\n"
    "// `name` alone is server-only: the build numbers it (rscache_nameids.h), so add a\n"
    "// new one at the end and never write an id for it.\n"
)


def strip_transmit(tree: Path, names: set[str], write: bool) -> list[str]:
    """`transmit=yes` -> `transmit=no` in the `.varp` blocks of `names`, in
    the root and every lane. The names whose line changed (or would), sorted."""
    hit = set()
    for path in [p for p in git_files(tree) if p.suffix == ".varp"]:
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        out, block, changed = [], None, False
        for line in text.splitlines(keepends=True):
            m = re.match(r"\[([^\]]+)\]", line.strip())
            if m:
                block = m.group(1)
            elif block in names and re.match(r"transmit\s*=\s*yes\b", line.strip()):
                # `no`, not deleted: a record states every key (fields/varp.ini).
                hit.add(block)
                changed = True
                line = re.sub(r"transmit(\s*)=(\s*)yes\b", r"transmit\1=\2no", line, count=1)
            out.append(line)
        if changed and write:
            path.write_text("".join(out), encoding="utf-8", errors="surrogateescape")
    return sorted(hit)


def step_tables(args, report: list[str]) -> None:
    """Our name tables lose their ids (rule 3 of phase 6).

    Each `<type>.alloc` (the tree's pack/<rev>/, each lane's pack/) becomes
    `<type>.names` beside it in the same line order: a name some `.client` list
    names stays pinned (`id=name`: a client cache holds it), every other one
    is a bare name the build numbers (rscache_nameids.h). `.alloc`, `.client`
    and `.server` are deleted. With `--report-ids FILE`, `ns old new name
    lane` per record: the old ids against the build's (tools/name_ids.py),
    which must be a bijection leaving every pinned id where it is.
    Idempotent: a tree with no `.alloc` has nothing to convert."""
    sys.path.insert(0, str(HERE))
    import name_ids  # noqa: E402

    tree = args.content
    lanes = sorted(p for p in (tree / "ported").iterdir() if p.is_dir() and not is_revision_dir(p)) \
        if (tree / "ported").is_dir() else []
    roots = [("main", tree, tree_pack(tree))] + [(lane.name, lane, lane / "pack") for lane in lanes]
    kinds = sorted({p.name[:-6] for _n, _r, pack in roots for p in pack.glob("*.alloc")})
    # A table pins exactly the names its own tree's `.client` listed: that
    # tree's client cache holds them. A tree's `.client` may list a name only
    # another tree's ledger holds (the summoning lane's 209 guide dbrows are in
    # the root's dbrow.alloc): its table gains the pinned line (a repeat of the
    # root's), so the id is fixed and the record routes to that tree's client
    # only (rscache_nameids.h: a pin anywhere fixes the id everywhere).
    allocs: dict[str, dict[str, int]] = {}
    for _label, _root, pack in roots:
        for ns in kinds:
            for ident, name in read_table(pack / f"{ns}.alloc"):
                allocs.setdefault(ns, {}).setdefault(name, ident)
    old: dict[tuple[str, str], int] = {}
    planned: dict[str, dict[str, bool]] = {}   # ns -> name -> pinned in some table
    written = removed = 0
    for label, _root, pack in roots:
        for ns in kinds:
            alloc = pack / f"{ns}.alloc"
            client = set(read_names_list(pack / f"{ns}.client"))
            lines = [NAMES_HEADER.format(ns=ns)]
            have = set()
            for ident, name in read_table(alloc):
                old.setdefault((ns, name), ident)
                have.add(name)
                lines.append(f"{ident}={name}\n" if name in client else f"{name}\n")
                planned.setdefault(ns, {}).setdefault(name, False)
                if name in client:
                    planned[ns][name] = True
            extra = [n for n in read_names_list(pack / f"{ns}.client")
                     if n not in have and n in allocs.get(ns, {})]
            for name in extra:
                lines.append(f"{allocs[ns][name]}={name}\n")
                planned.setdefault(ns, {})[name] = True
            if not alloc.exists() and not extra:
                continue
            out = pack / f"{ns}.names"
            if args.write:
                out.write_text("".join(lines), encoding="utf-8")
            written += 1
    gone = []
    for _label, _root, pack in roots:
        if pack.is_dir():
            gone += sorted(p for p in pack.iterdir() if p.suffix in (".alloc", ".client", ".server"))
    for path in gone:
        if args.write:
            path.unlink()
        removed += 1
    # content.ini's `[namespace:*] base = N` floors were ss_allocate.py's; the
    # register now refuses them (content_register.c), so they go too.
    floors = 0
    for _label, root, _pack in roots:
        ini = root / "content.ini"
        if not ini.is_file():
            continue
        text = ini.read_text(encoding="utf-8", errors="surrogateescape")
        out_lines, section = [], ""
        for line in text.splitlines(keepends=True):
            s = line.strip()
            if s.startswith("["):
                section = s
            if section.startswith("[namespace:") and re.match(r"base\s*=", s):
                floors += 1
                continue
            out_lines.append(line)
        if args.write and len(out_lines) != len(text.splitlines(keepends=True)):
            ini.write_text("".join(out_lines), encoding="utf-8", errors="surrogateescape")
    report.append(f"tables: {written} .names table(s) written, {removed} .alloc/.client/.server file(s) removed, "
                  f"{floors} content.ini floor(s) removed")
    # A varp of ours no table pins is server-only: no client cache holds it,
    # the encoder has dropped every send of it (it is past the client's varp
    # array), and at the band the server refuses it at boot. So `transmit=yes`
    # becomes `transmit=no`: the statement of what has always happened.
    if planned and not args.write:
        server_varps = {n for n, pinned in planned.get("varp", {}).items() if not pinned}
    else:
        rows = name_ids.name_ids(str(tree), "varp", repeats=True)
        server_varps = {r[0] for r in rows} - {r[0] for r in rows if r[2]}
    untransmitted = strip_transmit(tree, server_varps, args.write)
    report.append(f"tables: {len(untransmitted)} server-only varp(s) go from transmit=yes to transmit=no"
                  + (": " + ", ".join(untransmitted) if untransmitted else ""))
    if not args.write or not old:
        return
    rows = []
    pinned_moved = 0
    news: set[tuple[str, int]] = set()
    for ns in name_ids.namespaces(str(tree)):
        for name, ident, pinned, lane in name_ids.name_ids(str(tree), ns):
            before = old.get((ns, name))
            if pinned and before is not None and before != ident:
                pinned_moved += 1
            news.add((ns, ident))
            rows.append((ns, before, ident, name, lane or "main"))
    report.append(f"tables: {len(rows)} names; old->new "
                  + ("is a bijection" if len(news) == len(rows) == len({(r[0], r[1]) for r in rows}) else
                     "is NOT a bijection")
                  + f"; pinned ids moved: {pinned_moved}")
    if args.report_ids:
        with open(args.report_ids, "w") as f:
            for row in rows:
                f.write("\t".join(str(x) for x in row) + "\n")


def step_vars(args, report: list[str]) -> None:
    tree = args.content
    ours_list = set()
    if getattr(args, "ours", None):
        if args.ours.exists():
            ours_list = {l.split("//")[0].strip() for l in args.ours.read_text().splitlines()} - {""}
    varmap = VarMap(tree, args.cache, ours_list)
    if varmap.mismatch:
        report.append(f"vars: ERROR: {len(varmap.mismatch)} Jagex id(s) whose gameval gives a name "
                      "carry another; the cache's name is the name (nothing written):")
        for kind, ident, name, want in varmap.mismatch:
            report.append(f"  {kind} {ident}: the tree spells `{name}`, gameval says `{want}`")
        args.errors = getattr(args, "errors", 0) + len(varmap.mismatch)
        return
    repo = Path(subprocess.run(["git", "-C", str(tree), "rev-parse", "--show-toplevel"],
                               capture_output=True, text=True, check=True).stdout.strip())
    files = git_files(repo)
    # The table this step replaces documents the old rule; it is regenerated.
    skip = lambda rel: rel in ("docs/VAR_NAMES.md", "tools/var_prefix_names.py") \
        or rel.endswith(RENAMES_REL.as_posix())
    changed, refs, unknown = rewrite_files(files, repo, varmap, args.write, skip)
    kinds = {}
    for old, k in varmap.kind.items():
        ours = TORIRS in varmap.map[old].split("_", 2)[1:2]
        kinds.setdefault((k, ours), 0)
        kinds[(k, ours)] += 1
    report.append(f"vars: {len(varmap.map)} names: " + ", ".join(
        f"{k} {'ours' if o else 'jagex'} {n}" for (k, o), n in sorted(kinds.items())))
    report.append(f"vars: content: {refs} reference(s) in {changed} file(s)")

    pairs = [(k, old, varmap.map[old]) for old, k in sorted(
        varmap.kind.items(), key=lambda kv: (kv[1], int(OLD_VAR.match(kv[0]).group(2)), kv[0]))
        if varmap.why[old] != "renames" and k in RENAME_KINDS]
    before, after = merge_renames(tree, pairs)
    if before != after:
        report.append(f"vars: {RENAMES_REL}: {len(read_renames_text(after)) - len(read_renames_text(before))} line(s) added")
        if args.write:
            (tree / RENAMES_REL).parent.mkdir(parents=True, exist_ok=True)
            (tree / RENAMES_REL).write_text(after, encoding="utf-8")
    else:
        report.append(f"vars: {RENAMES_REL}: unchanged")

    if args.write:
        table = repo / "docs" / "VAR_NAMES.md"
        rows = sorted(((k, int(OLD_VAR.match(o).group(2)), o, varmap.map[o])
                       for o, k in varmap.kind.items()),
                      key=lambda r: ({"varp": 0, "varbit": 1, "varc": 2}[r[0]], r[1], r[2]))
        if table.exists() or (repo / "tools" / "var_prefix_names.py").exists():
            body = ["# Var names: before and after", "",
                    "Every varp, varbit and varc name is its kind and its name, with no id "
                    "(`varp_<name>`, `varbit_<name>`, `varc_<name>`); a var that is not "
                    "Jagex's has `torirs` after the kind. A save written with the old "
                    "spelling loads through `osrs-content/port/renames.compack`. Written by "
                    "`tools/pack_names_migrate.py` in the code repository.", "",
                    "| Kind | Id | Before | After |", "|---|---:|---|---|"]
            body += [f"| {k} | {i} | `{o}` | `{n}` |" for k, i, o, n in rows]
            text = "\n".join(body) + "\n"
            if not table.exists() or table.read_text() != text:
                table.write_text(text)
        old_tool = repo / "tools" / "var_prefix_names.py"
        if old_tool.exists():
            old_tool.unlink()

    if varmap.review:
        report.append(f"vars: {len(varmap.review)} name(s) at an id the cache holds that its gameval "
                      "does not give (an older revision's Jagex name, or ours on a Jagex id; "
                      "list ours with --ours FILE, or mark the line `// authored`):")
        for kind, ident, name, gv in varmap.review:
            report.append(f"  {kind} {ident} {name} -> {varmap.map.get(name, name)} (gameval: {gv or 'none'})")
    unk = sorted({t for s in unknown.values() for t in s})
    if unk:
        report.append(f"vars: {len(unk)} id-carrying token(s) no table names, left as spelled "
                      f"(first: {', '.join(unk[:8])})")

    if args.code:
        code_files = [p for p in git_files(args.code)
                      if not p.relative_to(args.code).as_posix().startswith(("3rd/rscache/test/fixtures/",))]
        c_changed, c_refs, c_unknown = rewrite_files(
            code_files, args.code, varmap, args.write, code_keeps_old)
        report.append(f"vars: code: {c_refs} reference(s) in {c_changed} file(s)")
        cu = sorted({f"{f}: {t}" for f, s in c_unknown.items() for t in s})
        if cu:
            report.append(f"vars: code: {len(cu)} id-carrying token(s) no table names:")
            report.extend("  " + x for x in cu[:200])

    if args.report_vars:
        with open(args.report_vars, "w") as f:
            for old in sorted(varmap.map):
                f.write(f"{varmap.kind[old]}\t{old}\t{varmap.map[old]}\t{varmap.why[old]}\n")


# Code that spells the old shape on purpose: the design and this tool, the
# cache upgrade's rename tests, the readers of the old shape (rewritten by
# hand), and other revisions' client revconfigs, whose labels name another
# cache's vars.
CODE_KEEPS_OLD = (
    "docs/PACK_REVCONFIG.md",
    "tools/pack_names_migrate.py",
    "tools/test_pack_names_migrate.py",
    "tools/cache_upgrade.py",
    "tools/cache_upgrade_names.py",
    "tools/test_cache_upgrade_renames.py",
    "src/editor/editor_vars.c",
    "src/editor/editor_vars.h",
    "src/editor/test/editor_vars_test.c",
    # Proves an id-carrying name (`varb346_golem_a`) is NOT read by the editor.
    "src/editor/test/builder_test.c",
    "3rd/rscache/src/cs2/",
    "src/torirsserver/torirs_server_save.c",
    "src/torirsserver/torirs_server_save.h",
    "revconfig/osrs1/",
    "revconfig/osrs217/",
    "revconfig/osrs239/",
    "revconfig/osrs242/",
)


def code_keeps_old(rel: str) -> bool:
    return any(rel == k or (k.endswith("/") and rel.startswith(k)) for k in CODE_KEEPS_OLD)


def read_renames_text(text: str) -> list[str]:
    return [l for l in text.splitlines() if RENAME_LINE.match(l.strip()) and not l.startswith("//")]


# ---------------------------------------------------------------- maps
#
# A `.jl2` line is `<level> <x> <z>: <loc> <shape> [<angle>]`. A loc the tree
# allocated (a ledger line: `pack/loc.alloc`, a lane's `ported/<lane>/pack/
# loc.alloc`, or after the tables step a bare-name table) is written by its
# name; Jagex's locs keep their ids, which are facts of the cache.

JL2_LINE = re.compile(r"^(\s*\d+\s+\d+\s+\d+:\s*)(\d+)(\s+\d+.*)$")
JL2_NAMED = re.compile(r"^(\s*\d+\s+\d+\s+\d+:\s*)([A-Za-z_][A-Za-z0-9_]*)(\s+\d+.*)$")


def our_loc_ids(tree: Path, lane: Path | None) -> dict[int, str]:
    """id -> name of every loc the tree allocated that a square of `lane`
    (or of the main tree, `None`) can place: the main ledger and the lane's."""
    out: dict[int, str] = {}
    # A loc a client cache holds is pinned in our table (`pack/<rev>/loc.names`;
    # before rule 3, `loc.alloc` beside it).
    sources = [tree_pack(tree) / "loc.alloc", tree_pack(tree) / "loc.names"]
    if lane is not None:
        sources += [lane / "pack" / "loc.alloc", lane / "pack" / "loc.names"]
    for path in sources:
        for ident, name in read_table(path):
            if ident in out and out[ident] != name:
                raise SystemExit(f"maps: loc {ident} is {out[ident]} and {name}")
            out[ident] = name
    names = {}
    for ident, name in out.items():
        if name in names:
            raise SystemExit(f"maps: loc name {name} binds {names[name]} and {ident}")
        names[name] = ident
    return out


def step_maps(args, report: list[str]) -> None:
    tree = args.content
    lanes = sorted(p for p in (tree / "ported").iterdir() if p.is_dir() and not is_revision_dir(p)) \
        if (tree / "ported").is_dir() else []
    roots = [(None, tree / "maps")] + [(lane, lane / "maps") for lane in lanes]
    files = lines = 0
    for lane, maps in roots:
        if not maps.is_dir():
            continue
        ours = our_loc_ids(tree, lane)
        if not ours:
            continue
        for path in sorted(maps.glob("*.jl2")):
            raw = path.read_bytes()
            text = raw.decode("utf-8", errors="surrogateescape")
            n = 0
            out = []
            for line in text.split("\n"):
                m = JL2_LINE.match(line)
                if m and int(m.group(2)) in ours:
                    line = m.group(1) + ours[int(m.group(2))] + m.group(3)
                    n += 1
                out.append(line)
            if n:
                files += 1
                lines += n
                if args.write:
                    path.write_bytes(_bytes("\n".join(out)))
    report.append(f"maps: {lines} loc line(s) in {files} square(s) now name their loc")


# ---------------------------------------------------------------- bare names
#
# `cachepack unpack` writes a var the tree does not name yet with the cache's
# spelling (`piscquest_main`) or a filler (`varp_6271`). The cache upgrade
# then gives each its kind (`varp_piscquest_main`), in its table and wherever
# a config or script spells it. A bare name is an ordinary word (`attack` is
# a stat, `imp` an npc), so it is rewritten only where it is a var reference:

KIND_WORD = {"varp": "varp", "varbit": "varbit", "varc": "varc"}
NAME = r"[A-Za-z0-9_]+"
KEY_KIND = {"basevar": "varp", "multivarp": "varp", "multivarbit": "varbit",
            "variantvarbit": "varbit"}


def is_full(kind: str, name: str) -> bool:
    return name.startswith(f"{kind}_") or bool(OLD_VAR.match(name))


class BareNames:
    """bare spelling -> full name, for the vars of one tree (a lane reads its
    own tables first, then the main tree's)."""

    def __init__(self, tree: Path, parent: "BareNames | None" = None) -> None:
        self.map: dict[str, str] = {}
        self.kind: dict[str, str] = {}
        for kind in KIND_WORD:
            for _ident, name in read_table(tree / "configs" / f"all.{kind}.compack"):
                if not is_full(kind, name):
                    self.map[name] = f"{kind}_{name}"
                    self.kind[name] = kind
        if parent:
            for k, v in parent.map.items():
                self.map.setdefault(k, v)
                self.kind.setdefault(k, parent.kind[k])

    def get(self, name: str, kind: str | None = None) -> str | None:
        new = self.map.get(name)
        if new is None or (kind and self.kind[name] != kind):
            return None
        return new


def rewrite_bare(rel: Path, text: str, table: BareNames) -> tuple[str, int]:
    count = 0
    m_table = re.match(r"^all\.(varbit|varp|varc)\.compack$", rel.name)
    if m_table and rel.parent.name == "configs":
        kind = m_table.group(1)

        def comp(m: re.Match) -> str:
            nonlocal count
            name = m.group(2)
            if is_full(kind, name):
                return m.group(0)
            count += 1
            return f"{m.group(1)}={kind}_{name}{m.group(3)}"
        return re.sub(r"^(\d+)=(\S+)(.*)$", comp, text, flags=re.M), count

    def sub_name(m: re.Match, group: int, kind: str | None = None) -> str:
        nonlocal count
        new = table.get(m.group(group), kind)
        if not new:
            return m.group(0)
        count += 1
        return m.group(0)[:m.start(group) - m.start(0)] + new + m.group(0)[m.end(group) - m.start(0):]

    suffix = rel.suffix
    if suffix in (".varp", ".varbit", ".varc"):
        text = re.sub(rf"^\[({NAME})\]", lambda m: sub_name(m, 1, suffix[1:]), text, flags=re.M)
    if suffix not in (".rs2", ".cs2", ".md", ".txt", ".tsv", ".csv", ".py", ".wikitext"):
        text = re.sub(rf"^(\s*)(basevar|multivarp|multivarbit|variantvarbit)(\s*=\s*)({NAME})",
                      lambda m: sub_name(m, 4, KEY_KIND[m.group(2)]), text, flags=re.M)
    if suffix == ".enum":
        types: dict[str, str] = {}

        def enum_line(line: str) -> str:
            nonlocal count
            if line.startswith("["):
                types.clear()
            m = re.match(r"^(inputtype|outputtype)=(\w+)", line)
            if m:
                types[m.group(1)] = m.group(2)
            m = re.match(rf"^(val=)({NAME}),(.*)$", line)
            if not m:
                return line
            key, value = m.group(2), m.group(3)
            if types.get("inputtype") in KIND_WORD:
                key = table.get(key, types["inputtype"]) or key
            if types.get("outputtype") in KIND_WORD and re.fullmatch(NAME, value):
                value = table.get(value, types["outputtype"]) or value
            new = f"{m.group(1)}{key},{value}"
            if new != line:
                count += 1
            return new
        text = "\n".join(enum_line(line) for line in text.split("\n"))
    text = re.sub(rf"(?<![\w%])%({NAME})\b", lambda m: sub_name(m, 1), text)
    if suffix == ".cs2":
        def triggers(m: re.Match) -> str:
            return "{" + re.sub(rf"(?<![\w%])({NAME})\b",
                                lambda v: sub_name(v, 1, "varp"), m.group(1)) + "}"

        def hook_line(line: str) -> str:
            if "setonvartransmit(" not in line:
                return line
            return re.sub(r"\{([^{}\"]*)\}", triggers, line)
        text = "\n".join(hook_line(line) for line in text.split("\n"))
    return text, count


BARE_SKIP_DIRS = {"models", "animsets", "synth", "samples", "sprites", "maps", "framemaps",
                  "animayas", "songs", "jingles", "patches", "worldmap", "textures", "fonts",
                  "binary", "defaults", "wiki", "build", "port"}


def name_bare_vars(tree: Path, write: bool) -> tuple[int, int]:
    """Give every bare var name in `tree` its kind, in its table and where it
    is referenced (the cache upgrade's step after an unpack). Returns
    (references, files). Idempotent: a full name is never touched."""
    main = BareNames(tree)
    lanes = {}
    if (tree / "ported").is_dir():
        lanes = {p.name: BareNames(p, main) for p in sorted((tree / "ported").iterdir()) if p.is_dir() and not is_revision_dir(p)}
    refs = files = 0
    for root, dirs, names in walk_tree(tree):
        rel_root = Path(root).relative_to(tree)
        dirs[:] = sorted(d for d in dirs if not (rel_root == Path(".") and d in BARE_SKIP_DIRS)
                         and d != ".git")
        for f in sorted(names):
            path = Path(root) / f
            rel = path.relative_to(tree)
            parts = rel.parts
            table = main
            if len(parts) > 1 and parts[0] == "ported":
                table = lanes.get(parts[1], main)
            else:
                for part in parts:
                    if part.startswith("ported_") and part[7:] in lanes:
                        table = lanes[part[7:]]
            text = text_of(path)
            if text is None:
                continue
            new, n = rewrite_bare(rel, text, table)
            if n and new != text:
                refs += n
                files += 1
                if write:
                    if path.suffix == ".cs2" and stamp_ok(text):
                        new = restamp(new)
                    path.write_bytes(_bytes(new))
    return refs, files


# ---------------------------------------------------------------- main


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--content", type=Path, required=True)
    ap.add_argument("--cache", type=Path, required=True)
    ap.add_argument("--code", type=Path)
    ap.add_argument("--step", default="all", choices=["vars", "maps", "tables", "all"])
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--report", type=Path)
    ap.add_argument("--report-vars", type=Path, help="write old<TAB>new per var here")
    ap.add_argument("--report-ids", type=Path, help="tables: write ns<TAB>old<TAB>new<TAB>name here")
    ap.add_argument("--ours", type=Path, default=HERE / "pack_names_ours.txt",
                    help="vars: a file of var names (old spelling or the name after it) that are ours "
                         "although the cache holds their id")
    args = ap.parse_args()
    args.content = args.content.resolve()
    if args.code:
        args.code = args.code.resolve()

    report: list[str] = []
    steps = ["vars", "maps", "tables"] if args.step == "all" else [args.step]
    for step in steps:
        globals()[f"step_{step}"](args, report)
    if not args.write:
        report.append("(dry run; --write to apply)")
    print("\n".join(report))
    if args.report:
        args.report.write_text("\n".join(report) + "\n")
    return 1 if getattr(args, "errors", 0) else 0


if __name__ == "__main__":
    sys.exit(main())
