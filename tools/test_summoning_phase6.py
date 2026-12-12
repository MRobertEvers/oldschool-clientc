#!/usr/bin/env python3
"""Structural and staging acceptance for the Phase-6a private BoB container.

This is deliberately a container *foundation*, not a shop or a Beast-of-Burden
UI.  It admits one cache-native, player-owned thirty-slot inventory into the
feature-on Summoning overlay, proves that its pinned (client-visible) name stays
in that lane's name table, and leaves shared scope, stock, restock, and transfer policy to a
later dedicated slice.
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import io
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from types import ModuleType

import config_text
import name_ids


REPO =Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO / "OSRS-Content/osrs-content"
STAGER = REPO / "tools/stage_summoning_overlay.py"

LANE_REL = Path("ported/scape2009_summoning")
BOB = "summoning_bob"
BOB_ID = 2001
BOB_SIZE = 30
REVIEW = "summoning_roster_530"


def load_module(name: str, path: Path) -> ModuleType:
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot import {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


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
    """One `.names` table (tools/name_ids.py): name -> pinned id, or None for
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


def file_digest(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_bob_record(records: dict[str, list[tuple[str, str]]]) -> str | None:
    if set(records) != {BOB}:
        return f"expected only [{BOB}], got {sorted(records)}"
    if values(records[BOB], BOB) != {"size": str(BOB_SIZE)}:
        return f"[{BOB}] must state only size={BOB_SIZE}"
    return None


def validate_lane_membership(lines: list[str]) -> str | None:
    if lines != [BOB]:
        return f"the lane's inv.names must pin only {BOB}, got {lines}"
    return None


def supports_inv_staging(config_suffixes: set[str], admission_suffixes: set[str]) -> bool:
    return ".inv" in config_suffixes and ".inv" in admission_suffixes


def marker_hits(root: Path, stage_module: ModuleType, admission: object,
                text_suffixes: set[str]) -> list[str]:
    """Return unadmitted review-cohort references in a staged tree.

    The roster boundary permits a small, explicit set of dependency records
    from the preserved import experiment.  Looking for the raw prefix alone
    makes those admitted references indistinguishable from a real staging
    leak, so use the stager's policy helper as the single source of truth.
    """
    found: list[str] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(root).as_posix()
        if stage_module.review_only_tokens(relative, admission):
            found.append(relative)
            continue
        if (path.suffix in text_suffixes and
                stage_module.review_only_tokens(path.read_bytes().decode("latin-1"), admission)):
            found.append(relative)
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE)
    args = parser.parse_args()
    tree = args.tree.resolve()
    lane = tree / LANE_REL

    errors: list[str] = []
    checks = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            errors.append(message)

    content = tree / "content.ini"
    fields = tree / "fields/inv.ini"
    config = lane / "configs/summoning_bob.inv"
    root_names = Path(name_ids.tree_pack(str(tree))) / "inv.names"
    lane_names = lane / "pack/inv.names"
    inputs = (content, fields, config, root_names, lane_names)
    expect(all(path.is_file() for path in inputs), "Phase-6a source inputs are incomplete")
    if not all(path.is_file() for path in inputs):
        return finish(errors, checks)

    try:
        content_sections = parse_sections(content)
        expect(values(content_sections.get("namespace:inv", []), "namespace:inv") ==
               {"membership": "authored"},
               "content.ini must declare cache-named inv membership as authored only")

        field_sections = parse_sections(fields)
        expect(values(field_sections.get("inv.size", []), "inv.size") ==
               {"scope": "client", "client": "native"},
               "fields/inv.ini must expose only cache-native inv.size")
        expect(set(field_sections) == {"inv.size"},
               "fields/inv.ini widened into shared/shop semantics")

        record_error = validate_bob_record(parse_sections(config, config=True))
        expect(record_error is None, record_error or "invalid summoning_bob record")
        # `scope=default` is the unstated scope, i.e. private by default.
        bob_text = config_text.read_text(config, encoding="utf-8")
        expect("scope=" not in bob_text.lower(),
               "summoning_bob must remain private by default, not declare scope")
        expect(not any(line.lstrip().startswith(";") for line in bob_text.splitlines()),
               "cachepack config comments must use //, never INI-style ;")

        root = names_table(root_names)
        lane_mapping = names_table(lane_names)
        # The flag-off client never holds it: the base world's inv.names does
        # not name it at all; only the lane's table does.
        expect(BOB not in root,
               f"the tree's inv.names must not list {BOB}, got {root.get(BOB)!r}")
        expect(lane_mapping == {BOB: BOB_ID},
               f"Summoning lane inv.names changed: {lane_mapping}")
        ids = name_ids.id_map(str(tree), "inv")
        expect(ids.get(BOB) == BOB_ID,
               f"the build gives {BOB} inv id {ids.get(BOB)!r}, expected {BOB_ID}")
        expect(BOB_ID >= 2000 and BOB_ID not in {
            ident for name, ident in ids.items() if name != BOB
        }, "summoning_bob is not a distinct inv id")

        membership_error = validate_lane_membership(pinned_names(lane_names))
        expect(membership_error is None, membership_error or "invalid lane inv.names")
    except (OSError, ValueError) as exc:
        errors.append(f"cannot parse Phase-6a source contract: {exc}")

    # Mutation controls hold the little validator helpers themselves to the
    # contract.  The normal checks above cover the committed files; these ensure
    # a missing client entry, altered capacity, or a lost staging suffix cannot
    # become a false green due to a weakened assertion.
    expect(validate_bob_record({BOB: [("size", "29")]}) is not None,
           "capacity mutation was accepted")
    expect(validate_lane_membership([]) is not None,
           "a lane table pinning nothing was accepted")
    try:
        stage_module = load_module("summoning_phase6_stager", STAGER)
    except (OSError, RuntimeError) as exc:
        errors.append(f"cannot load staging gate: {exc}")
    else:
        expect(supports_inv_staging(stage_module.CONFIG_SUFFIXES,
                                    stage_module.ADMISSION_TEXT_SUFFIXES),
               "stager does not classify and admission-audit .inv rank-1 configs")
        expect(".inv" not in stage_module.REVIEW_FILTER_SUFFIXES,
               "stager would line-filter a structured .inv config")
        expect(not supports_inv_staging(stage_module.CONFIG_SUFFIXES - {".inv"},
                                        stage_module.ADMISSION_TEXT_SUFFIXES),
               "lost .inv config suffix mutation was accepted")

        before = {path: file_digest(path) for path in inputs}
        with tempfile.TemporaryDirectory(prefix="summoning_phase6_stage_") as temporary:
            staged = Path(temporary) / "stage"
            output = io.StringIO()
            try:
                with redirect_stdout(output), redirect_stderr(output):
                    stage_result = stage_module.stage(tree, staged, REPO /
                                                      "docs/summoning_port/roster_boundary_530.json")
                    admission = stage_module.load_roster_boundary(
                        REPO / "docs/summoning_port/roster_boundary_530.json")
                    exclusion_checks = stage_module.assert_review_only_absent(staged, admission)
            except (OSError, ValueError) as exc:
                errors.append(f"feature-on staging failed: {exc}")
            else:
                expect(stage_result == 0 and exclusion_checks > 0,
                       "feature-on staging did not complete its admission audit")
                staged_config = staged / "configs/summoning_bob.inv"
                expect(staged_config.is_file(), "feature-on stage omitted summoning_bob.inv")
                if staged_config.is_file():
                    expect(validate_bob_record(parse_sections(staged_config, config=True)) is None,
                           "staged summoning_bob record changed")
                staged_names = Path(name_ids.tree_pack(str(staged))) / "inv.names"
                expect(staged_names.is_file() and names_table(staged_names) == {BOB: BOB_ID},
                       "feature-on stage omitted or changed the BoB pinned name")
                expect((staged / "fields/inv.ini").is_file(),
                       "feature-on stage omitted the native inv field contract")
                review_hits = marker_hits(staged, stage_module, admission,
                                          stage_module.ADMISSION_TEXT_SUFFIXES)
                expect(not review_hits,
                       "feature-on stage leaked review-only roster data: " +
                       ", ".join(review_hits[:10]))
        after = {path: file_digest(path) for path in inputs}
        expect(after == before, "feature-on staging modified a Phase-6a source input")

    # The id rule's own check (what RSCache_NameIdsLoad refuses): every table
    # of the tree is well formed and no name is bound two ways, in inv and in
    # every other namespace the tree has a table for.
    for ns in name_ids.namespaces(str(tree)):
        try:
            name_ids.name_ids(str(tree), ns)
        except ValueError as exc:
            errors.append(f"pack/<rev>/{ns}.names does not load: {exc}")
        checks += 1

    return finish(errors, checks)


def finish(errors: list[str], checks: int) -> int:
    for error in errors:
        print(f"test_summoning_phase6: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase6: {checks} checks, {len(errors)} errors")
    return 1 if errors or checks == 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
