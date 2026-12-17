#!/usr/bin/env python3
"""Structural acceptance for the Phase-6a private BoB container in the torirs_extras world.

This is deliberately a container *foundation*, not a shop or a Beast-of-Burden
UI.  The world states one cache-native, player-owned thirty-slot inventory
(summoning_bob.inv, named by its inv.packsources), pins it in the world's own inv
table (pack/torirs_extras/inv.pack), and leaves it out of the tree's and
the torirs world's tables, so neither osrs243 nor torirs carries it.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import config_text
import name_ids

sys.path.insert(0, str(Path(__file__).resolve().parent))
import torirs_extras_world as world  # noqa: E402


REPO = Path(__file__).resolve().parents[1]
BOB = "summoning_bob"
BOB_ID = 2001
BOB_SIZE = 30
# The server band the record states (fields/inv.ini): a private, persistent
# container with no shop policy.
BOB_SERVER = {"scope": "perm", "restock": "no", "allstock": "no", "stackall": "no"}


def parse_sections(path: Path, config: bool = False) -> dict[str, list[tuple[str, str]]]:
    """Read the small INI dialect used by fields and rank-1 configs.

    `config` marks cachepack config text, whose `key=default` / `key=empty`
    marker lines state an absent key and are dropped as the missing line.
    """
    sections: dict[str, list[tuple[str, str]]] = {}
    current: str | None = None
    for line_no, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if config:
            raw = config_text.filter_line(raw)
            if raw is None:
                continue
        text = raw.strip()
        if not text or text.startswith((";", "#", "//")):
            continue
        if text.startswith("[") and text.endswith("]"):
            current = text[1:-1]
            if current in sections:
                raise ValueError(f"{path}:{line_no}: duplicate section {current!r}")
            sections[current] = []
            continue
        if current is None or "=" not in text:
            raise ValueError(f"{path}:{line_no}: expected section entry")
        key, value = (part.strip() for part in text.split("=", 1))
        sections[current].append((key, value))
    return sections


def values(entries: list[tuple[str, str]], label: str) -> dict[str, str]:
    result: dict[str, str] = {}
    for key, value in entries:
        if key in result:
            raise ValueError(f"duplicate {label} key {key!r}")
        result[key] = value
    return result


def names_table(path: Path) -> dict[str, int | None]:
    """One id table (tools/name_ids.py): name -> pinned id, or None for
    a bare (server-only) line. A name listed twice is malformed."""
    result: dict[str, int | None] = {}
    for ident, name in name_ids.read_table(str(path)):
        if name in result:
            raise ValueError(f"{path}: {name} listed twice")
        result[name] = ident
    return result


def pinned_names(path: Path) -> list[str]:
    """The names a table pins, in order: what that tree's client cache holds."""
    return [name for name, ident in names_table(path).items() if ident is not None]


def validate_bob_record(records: dict[str, list[tuple[str, str]]]) -> str | None:
    if set(records) != {BOB}:
        return f"expected only [{BOB}], got {sorted(records)}"
    if values(records[BOB], BOB) != {"size": str(BOB_SIZE), **BOB_SERVER}:
        return f"[{BOB}] must state size={BOB_SIZE} and {BOB_SERVER}, no stock"
    return None


def validate_world_membership(lines: list[str]) -> str | None:
    """The world's inv.pack pins the BoB (its client holds the record)."""
    if BOB not in lines:
        return f"the world's inv.pack must pin {BOB}, got {lines}"
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=None,
                        help="content root (default: $TORIRSSERVER_CONTENT_DIR, else the submodule)")
    args = parser.parse_args()
    tree = world.content(args.tree)

    errors: list[str] = []
    checks = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            errors.append(message)

    content = tree / "content.ini"
    fields = tree / "fields/inv.ini"
    config = world.file(tree, "summoning_bob.inv")
    root_names = Path(name_ids.tree_pack(str(tree))) / "inv.pack"
    torirs_names = tree / "pack/torirs/inv.pack"
    world_names = world.table(tree, "inv")
    inputs = (content, fields, config, root_names, world_names)
    expect(all(path.is_file() for path in inputs), "Phase-6a source inputs are incomplete")
    if not all(path.is_file() for path in inputs):
        return finish(errors, checks)

    try:
        content_sections = parse_sections(content)
        # inv states nothing in content.ini: its names are the cache's (the
        # register's default) and a record's client half is its pin in the
        # world's inv.pack.
        expect(values(content_sections.get("namespace:inv", []), "namespace:inv") == {},
               "content.ini must state nothing for inv (names from the cache, membership from inv.pack)")

        # inv.size is the cache-native half; everything else is the server
        # band (a shop's definition), dropped from the client.
        field_sections = parse_sections(fields)
        expect(values(field_sections.get("inv.size", []), "inv.size") ==
               {"scope": "client", "client": "native"},
               "fields/inv.ini must expose only cache-native inv.size to the client")
        for name, entries in field_sections.items():
            if name == "inv.size":
                continue
            field = values(entries, name)
            expect(field.get("scope") == "server" and field.get("client") == "drop",
                   f"fields/inv.ini {name} reaches the client: {field}")

        record_error = validate_bob_record(parse_sections(config, config=True))
        expect(record_error is None, record_error or "invalid summoning_bob record")
        bob_text = config_text.read_text(config, encoding="utf-8")
        expect(not any(line.startswith("stock") for line in bob_text.splitlines()),
               "summoning_bob must hold no shop stock")
        expect(not any(line.lstrip().startswith(";") for line in bob_text.splitlines()),
               "cachepack config comments must use //, never INI-style ;")

        # Neither the tree (osrs243) nor the torirs world names it: only this
        # world's table does, pinned (its client holds the record).
        root = names_table(root_names)
        expect(BOB not in root,
               f"the tree's inv.pack must not list {BOB}, got {root.get(BOB)!r}")
        if torirs_names.is_file():
            expect(BOB not in names_table(torirs_names),
                   f"the torirs world's inv.pack must not list {BOB}")
        world_mapping = names_table(world_names)
        expect(world_mapping.get(BOB) == BOB_ID,
               f"the world's inv.pack pins {BOB} at {world_mapping.get(BOB)!r}, expected {BOB_ID}")
        ids = world.ids(tree, "inv")
        expect(ids.get(BOB) == BOB_ID,
               f"the build gives {BOB} inv id {ids.get(BOB)!r}, expected {BOB_ID}")
        expect(BOB_ID >= 2000 and BOB_ID not in {
            ident for name, ident in ids.items() if name != BOB
        }, "summoning_bob is not a distinct inv id")

        membership_error = validate_world_membership(pinned_names(world_names))
        expect(membership_error is None, membership_error or "invalid world inv.pack")
    except (OSError, ValueError) as exc:
        errors.append(f"cannot parse Phase-6a source contract: {exc}")

    # Mutation controls hold the little validator helpers themselves to the
    # contract: an altered capacity or a world table pinning nothing cannot
    # become a false green due to a weakened assertion.
    expect(validate_bob_record({BOB: [("size", "29"), *BOB_SERVER.items()]}) is not None,
           "capacity mutation was accepted")
    expect(validate_bob_record({BOB: [("size", str(BOB_SIZE)), *{**BOB_SERVER, "scope": "shared"}.items()]})
           is not None, "shared-scope mutation was accepted")
    expect(validate_world_membership([]) is not None,
           "a world table pinning nothing was accepted")

    # The id rule's own check (what RSCache_NameIdsLoadTable refuses): every
    # table of the world is well formed and no name is bound two ways, in inv
    # and in every other namespace.
    for ns in name_ids.namespaces(str(tree)):
        table = world.table(tree, ns)
        try:
            name_ids.name_ids(str(tree), ns, world=str(table))
        except ValueError as exc:
            errors.append(f"pack/{world.WORLD}/{ns}.pack does not load: {exc}")
        checks += 1

    return finish(errors, checks)


def finish(errors: list[str], checks: int) -> int:
    for error in errors:
        print(f"test_summoning_phase6: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase6: {checks} checks, {len(errors)} errors")
    return 1 if errors or checks == 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
