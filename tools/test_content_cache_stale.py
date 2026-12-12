#!/usr/bin/env python3
"""Hermetic test for content_cache_stale.py -- the launchers' bake predicate.

Every case here is a way a launcher could wrongly decide "up to date" and run a
client against a cache that does not contain the content the tree states.
"""

from __future__ import annotations

import importlib.util
import io
import os
import tempfile
from contextlib import redirect_stdout, redirect_stderr
from pathlib import Path


REPO = Path(__file__).resolve().parents[1]
TOOL = REPO / "tools/content_cache_stale.py"


def load_tool():
    spec = importlib.util.spec_from_file_location("content_cache_stale", TOOL)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def put(path: Path, value: str = "x", mtime: float | None = None) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value)
    if mtime is not None:
        os.utime(path, (mtime, mtime))
    return path


def build_fixture(root: Path, now: float) -> tuple[Path, Path, Path]:
    """A content tree, a pristine base cache, and a bake written at `now`."""

    old = now - 100
    tree = root / "content"
    put(tree / "configs/osrs243/all.npc", "[maiden]\n", mtime=old)
    put(tree / "pack/osrs243/npc.names", "0=maiden\n", mtime=old)
    put(tree / "fields/npc.ini", "hitpoints=1\n", mtime=old)
    put(tree / "models/rs_model_1.ob3", mtime=old)
    put(tree / "interfaces/161/0.ifb", mtime=old)
    # A config authored beside the scripts that use it -- rank 1 of cachepack's
    # two config roots -- and the .rs2 sources it sits among.
    put(tree / "server/scripts/minigame_tob/configs/tob.npc", "[maiden]\n", mtime=old)
    put(tree / "server/scripts/minigame_tob/scripts/tob_maiden.rs2", mtime=old)
    # sscompile's output, rewritten on every launch.
    put(tree / "server/scripts/build/script.dat", mtime=old)

    base = root / "cache.base"
    put(base / "main_file_cache.dat2", mtime=old)
    put(base / "main_file_cache.idx7", mtime=old)

    baked = root / "cache.baked"
    for name in ("main_file_cache.dat2", "main_file_cache.idx7", "main_file_cache.idx255"):
        put(baked / name, mtime=now)
    return tree, base, baked


def invoke(tool, argv: list[str]) -> int:
    saved = os.sys.argv
    os.sys.argv = ["content_cache_stale.py"] + argv
    try:
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            return tool.main()
    finally:
        os.sys.argv = saved


def run(tool, tree: Path, cache: Path, base: Path) -> int:
    return invoke(tool, ["--cache", str(cache), "--tree", str(tree), "--base", str(base)])


def check(label: str, got: int, want: int, failures: list[str]) -> None:
    name = {0: "STALE", 1: "FRESH", 2: "ERROR"}
    if got != want:
        failures.append(f"{label}: got {name.get(got, got)}, want {name[want]}")
        print(f"  FAIL {label}: got {name.get(got, got)}, want {name[want]}")
    else:
        print(f"  ok   {label}: {name[want]}")


def main() -> int:
    tool = load_tool()
    failures: list[str] = []
    now = 1_000_000.0

    with tempfile.TemporaryDirectory(prefix="content-cache-stale-test-") as tmp:
        root = Path(tmp)
        tree, base, baked = build_fixture(root, now)

        check("untouched tree", run(tool, tree, baked, base), tool.FRESH, failures)

        os.environ["TORIRS_FORCE_CACHE_BAKE"] = "1"
        check("TORIRS_FORCE_CACHE_BAKE=1", run(tool, tree, baked, base), tool.STALE, failures)
        del os.environ["TORIRS_FORCE_CACHE_BAKE"]

        for label, member in (
            ("exported config", "configs/osrs243/all.npc"),
            ("authored config beside its scripts", "server/scripts/minigame_tob/configs/tob.npc"),
            ("name table", "pack/osrs243/npc.names"),
            ("field register", "fields/npc.ini"),
            ("asset payload", "models/rs_model_1.ob3"),
            ("interface", "interfaces/161/0.ifb"),
        ):
            path = tree / member
            os.utime(path, (now + 10, now + 10))
            check(f"newer {label}", run(tool, tree, baked, base), tool.STALE, failures)
            os.utime(path, (now - 100, now - 100))

        # The two that must NOT bake, and the reason the config root can be
        # watched at all. A `.rs2` is not a cache input (pure server work
        # travels by torirsserver-scripts + torirsserver-servpack), and script.dat is
        # rewritten by every launch -- either one, unfiltered, would rebake
        # 440 MB on every keystroke and never settle.
        for label, member in (
            ("server script source", "server/scripts/minigame_tob/scripts/tob_maiden.rs2"),
            ("compiled script pack", "server/scripts/build/script.dat"),
        ):
            path = tree / member
            os.utime(path, (now + 10, now + 10))
            check(f"newer {label} does not bake", run(tool, tree, baked, base), tool.FRESH, failures)
            os.utime(path, (now - 100, now - 100))

        # A re-unpacked pristine cache moves every record the tree does not state.
        os.utime(base / "main_file_cache.idx7", (now + 10, now + 10))
        check("newer pristine cache", run(tool, tree, baked, base), tool.STALE, failures)
        os.utime(base / "main_file_cache.idx7", (now - 100, now - 100))

        # A bake that died before its idx tables: the oldest file is the stamp.
        os.utime(baked / "main_file_cache.idx255", (now - 200, now - 200))
        check("half-written cache", run(tool, tree, baked, base), tool.STALE, failures)
        os.utime(baked / "main_file_cache.idx255", (now, now))

        check("no cache", run(tool, tree, root / "cache.none", base), tool.STALE, failures)

        # A --tree that is not a content tree cannot be answered, and "nothing
        # changed" is the one answer that must never be invented.
        check("no content tree", run(tool, root / "nowhere", baked, base), tool.ERROR, failures)

    if failures:
        print(f"test_content_cache_stale: FAIL ({len(failures)})")
        return 1
    print("test_content_cache_stale: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
