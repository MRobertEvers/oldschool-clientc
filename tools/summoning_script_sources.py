#!/usr/bin/env python3
"""Helpers for inspecting the modular Summoning server-script lane: the
torirs_extras world's `summoning_*.rs2` modules, found by its script list."""

from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import world_lists  # noqa: E402


REPO = Path(__file__).resolve().parents[1]
CONTENT = REPO / "OSRS-Content/osrs-content"
WORLD = "torirs_extras"
# The lane's modules are the `summoning_*.rs2` files of the world's script list
# (its 17 modules and the 78 familiar modules): a name, never a folder.
PREFIX = "summoning_"
EXPECTED_MODULES = frozenset(
    {
        # First written by gen_familiar_normal_combat.py (retired); the
        # familiar sounds that are not npc fields.
        "summoning_audio_table.rs2",
        "summoning_bindings.rs2",
        "summoning_bob.rs2",
        "summoning_combat.rs2",
        # First written by gen_familiar_normal_combat.py (retired); the
        # per-familiar style/animation/cadence/reach table `summoning_combat.rs2` reads.
        "summoning_combat_table.rs2",
        "summoning_core.rs2",
        "summoning_debug.rs2",
        "summoning_dialogue.rs2",
        "summoning_infuse.rs2",
        "summoning_interact.rs2",
        "summoning_pet_clockwork_cat.rs2",
        "summoning_points.rs2",
        "summoning_registry.rs2",
        "summoning_special_core.rs2",
        "summoning_special_immediate.rs2",
        "summoning_special_targeted.rs2",
        "summoning_tab.rs2",
    }
)

_HEADER = re.compile(r"^\[([^\]]+)\][^\n]*\n", re.MULTILINE)


def script_dir(content: Path = CONTENT) -> Path:
    """The content tree the lane is read from (its modules are found by the
    world's script list, see script_paths)."""
    return Path(content)


def script_paths(content: Path) -> list[Path]:
    """Every Summoning module the torirs_extras world compiles (the
    `summoning_*.rs2` files its script.packsources names), sorted by path."""
    return sorted(Path(content) / p
                  for p in world_lists.listed(str(content), WORLD, "script")
                  if p.endswith(".rs2") and p.rsplit("/", 1)[-1].startswith(PREFIX))


def read_all(content: Path) -> str:
    """Read all modules for global token/ownership checks."""
    return "\n".join(path.read_text(encoding="utf-8") for path in script_paths(content))


def read_module(content: Path, filename: str) -> str:
    """Read one concern-specific module (found by the world's script list)."""
    return (Path(content) / world_lists.find(str(content), WORLD, filename)).read_text(encoding="utf-8")


def definition(content: Path, name: str) -> str:
    """Return one uniquely owned top-level declaration, including its header."""
    found: list[tuple[Path, str]] = []
    for path in script_paths(content):
        source = path.read_text(encoding="utf-8")
        headers = list(_HEADER.finditer(source))
        for index, header in enumerate(headers):
            if header.group(1) != name:
                continue
            end = headers[index + 1].start() if index + 1 < len(headers) else len(source)
            found.append((path, source[header.start():end]))
    if len(found) != 1:
        owners = ", ".join(str(path) for path, _body in found) or "none"
        raise ValueError(f"expected one [{name}] declaration, found {len(found)} in {owners}")
    return found[0][1]


def declaration_owners(content: Path) -> dict[str, list[Path]]:
    """Map every top-level header to its owning modules."""
    owners: dict[str, list[Path]] = {}
    for path in script_paths(content):
        source = path.read_text(encoding="utf-8")
        for header in _HEADER.finditer(source):
            owners.setdefault(header.group(1), []).append(path)
    return owners
