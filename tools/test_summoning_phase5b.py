#!/usr/bin/env python3
"""Structural acceptance for the admitted Phase-5b Dreadfowl in the torirs_extras world.

Phase 5a deliberately preserved a broad, unaccepted ``summoning_roster_530``
experiment as evidence; it is parked under port/torirs_extras_unported/, and
the world carries only the records roster_boundary_530.json admits by name.
Phase 5b admits one much smaller projection alongside it: the Dreadfowl
familiar and pouch, their three models, two ready/walk sequences, one
animation archive, and one framemap. This test proves that the world holds
exactly that closure at its reserved ids (the world's own records its lists
name, its pins and index packs; the assets under <kind>/torirs_extras/), and that
no review-only roster record reached the world unadmitted.

Runtime interaction, lifecycle, and client-render assertions belong in
test_summoning_phase5b_runtime.py.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import config_text

sys.path.insert(0, str(Path(__file__).resolve().parent))
import torirs_extras_world as world  # noqa: E402


REPO = Path(__file__).resolve().parents[1]
DEFAULT_BOUNDARY = REPO / "docs/summoning_port/roster_boundary_530.json"
DEFAULT_MANIFEST = REPO / "docs/summoning_port/dreadfowl_cohort_530.ini"

COHORT = "summoning_cohort_dreadfowl"
REVIEW = "summoning_roster_530"

# The import contract, less where the importer wrote (a lane once, the world now).
EXPECTED_IMPORT = {
    "from_rev": "rs530",
    "from_cache": "../../../2009scape/Server/data/cache",
    "to_rev": "osrs239",
    "to_tree": "../../OSRS-Content/osrs-content",
    "ledger": "port/summoning_dreadfowl_530.map",
    "prefix": COHORT,
    "material_mode": "face_colour",
    "npc_base": "26000",
    "obj_base": "46000",
    "model_base": "120000",
    "seq_base": "23000",
    "animset_base": "23000",
    "framemap_base": "10000",
    "npc_sounds": "no",
}

# The reviewed Dreadfowl closure may use only these source procedural
# materials.  Values are destination material ids, approved in the cohort's
# texture review record.
EXPECTED_TEXTURE_MAP = {
    "0": "0", "57": "12", "111": "59", "116": "209", "182": "59",
    "347": "209", "364": "209", "439": "209", "466": "209", "471": "209",
}

# The admitted closure: (kind, source id, world id, world name).
EXPECTED_CLOSURE = {
    ("npc", 6825, 26000, f"{COHORT}_dreadfowl"),
    ("obj", 12043, 46000, f"{COHORT}_dreadfowl_pouch"),
    ("model", 30429, 120000, f"{COHORT}_model_30429"),
    ("model", 31147, 120001, f"{COHORT}_model_31147"),
    ("model", 30664, 120002, f"{COHORT}_model_30664"),
    ("seq", 5386, 23000, f"{COHORT}_seq_5386"),
    ("seq", 7808, 23001, f"{COHORT}_seq_7808"),
    ("frame_archive", 1399, 23000, f"{COHORT}_animset_1399"),
    ("framemap", 1255, 10000, f"{COHORT}_framemap_1255"),
}

EXPECTED_BOUNDARY_COHORT = {
    "prefix": COHORT,
    "ledger": "port/summoning_dreadfowl_530.map",
    "expected_ledger_rows": {
        "npc": 1,
        "obj": 1,
        "model": 3,
        "seq": 2,
        "frame_archive": 1,
        "framemap": 1,
    },
    "expected_sources": {
        "npc": [6825],
        "obj": [12043],
        "model": [30429, 31147, 30664],
        "seq": [5386, 7808],
        "frame_archive": [1399],
        "framemap": [1255],
    },
    "destination_ranges": {
        "npc": [26000, 26015],
        "obj": [46000, 46015],
        "model": [120000, 120031],
        "seq": [23000, 23031],
        "frame_archive": [23000, 23031],
        "framemap": [10000, 10031],
    },
}

# Where each kind's world row lives: a name table (pinned) or an index pack.
TABLE_OF = {"npc": "npc", "obj": "obj", "seq": "seq"}
PACK_OF = {"model": "7_models.pack", "frame_archive": "0_animations.pack",
           "framemap": "1_skeletons.pack"}

# The world's config files that name the cohort: its three records, the shared
# skill guide (UI metadata that may point at an admitted pouch), and the index
# packs that list its rows. (Its id tables are pack/torirs_extras/<type>.pack,
# checked by the pins above.)
EXPECTED_NAMING_FILES = {
    "summoning_cohort_dreadfowl.npc",
    "summoning_cohort_dreadfowl.obj",
    "summoning_cohort_dreadfowl.seq",
    "summoning_guide.dbrow",
    "0_animations.pack",
    "1_skeletons.pack",
    "7_models.pack",
}

EXPECTED_ASSETS = {
    ("models", f"{COHORT}_model_30429.model"),
    ("models", f"{COHORT}_model_30664.model"),
    ("models", f"{COHORT}_model_31147.model"),
    ("animsets", f"{COHORT}_animset_1399.anim"),
    ("framemaps", f"{COHORT}_framemap_1255.base"),
}


def parse_ini(path: Path) -> dict[str, list[tuple[str, str]]]:
    sections: dict[str, list[tuple[str, str]]] = {}
    current: str | None = None
    for line_no, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        text = raw.strip()
        if not text or text.startswith("#"):
            continue
        if text.startswith("[") and text.endswith("]"):
            current = text[1:-1]
            if current in sections:
                raise ValueError(f"{path}:{line_no}: duplicate section {current!r}")
            sections[current] = []
            continue
        if current is None or "=" not in text:
            raise ValueError(f"{path}:{line_no}: expected section entry")
        key, value = text.split("=", 1)
        sections[current].append((key.strip(), value.strip()))
    return sections


def section_map(entries: list[tuple[str, str]], label: str) -> dict[str, str]:
    values: dict[str, str] = {}
    for key, value in entries:
        if key in values:
            raise ValueError(f"duplicate {label} key {key!r}")
        values[key] = value
    return values


def config_records(path: Path) -> dict[str, list[str]]:
    records: dict[str, list[str]] = {}
    current: str | None = None
    for line_no, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        # `op2=default` / `frame=empty` state an absent key: drop them exactly
        # as a missing line (filtered per line so line numbers stay true).
        raw = config_text.filter_line(raw)
        if raw is None:
            continue
        text = raw.strip()
        if not text or text.startswith("//"):
            continue
        if text.startswith("[") and text.endswith("]"):
            current = text[1:-1]
            if current in records:
                raise ValueError(f"{path}:{line_no}: duplicate record {current!r}")
            records[current] = []
            continue
        if current is None or "=" not in text:
            raise ValueError(f"{path}:{line_no}: expected config record entry")
        records[current].append(text)
    return records


def properties(lines: list[str], path: Path, record: str) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in lines:
        key, value = line.split("=", 1)
        if key in ("param", "server_param"):
            # One line per param: the record's param is its name's, whichever
            # way it is stated (`server_param`: the server's own, ORGANIZE.md part 4).
            key = "param:" + value.split(",", 1)[0]
        if key in values:
            raise ValueError(f"{path}: duplicate {record} property {key!r}")
        values[key] = value
    return values


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=None,
                        help="content root (default: $TORIRSSERVER_CONTENT_DIR, else the submodule)")
    parser.add_argument("--boundary", type=Path, default=DEFAULT_BOUNDARY)
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    args = parser.parse_args()
    tree = world.content(args.tree)
    revconfig = world.pack_dir(tree) / f"pack_revconfig_{world.WORLD}.ini"

    errors: list[str] = []
    checked = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checked
        checked += 1
        if not condition:
            errors.append(message)

    for path in (revconfig, args.boundary, args.manifest):
        expect(path.exists(), f"required input is missing: {path}")
    if errors:
        return finish(errors, checked)

    try:
        manifest = parse_ini(args.manifest)
        import_values = section_map(manifest.get("import:scape2009", []), "import")
        texture_map = section_map(manifest.get("texture_map", []), "texture map")
        npc_exports = section_map(manifest.get("export:npc", []), "NPC export")
        obj_exports = section_map(manifest.get("export:obj", []), "object export")
    except ValueError as exc:
        errors.append(f"Dreadfowl import manifest is malformed: {exc}")
    else:
        expect(
            set(manifest) == {"import:scape2009", "texture_map", "export:npc", "export:obj"},
            f"Dreadfowl manifest has unexpected sections: {sorted(manifest)}",
        )
        contract = {key: value for key, value in import_values.items() if key not in ("lane", "dest")}
        expect(contract == EXPECTED_IMPORT, f"Dreadfowl import contract changed: {contract}")
        expect(texture_map == EXPECTED_TEXTURE_MAP,
               f"Dreadfowl reviewed texture map changed: {texture_map}")
        expect(npc_exports == {"6825": "dreadfowl"},
               f"Dreadfowl manifest NPC roots changed: {npc_exports}")
        expect(obj_exports == {"12043": "dreadfowl_pouch"},
               f"Dreadfowl manifest object roots changed: {obj_exports}")

    admitted_references: set[str] = set()
    try:
        boundary = json.loads(args.boundary.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        errors.append(f"cannot read Phase-5b boundary: {exc}")
    else:
        expect(boundary.get("schema") == 1 and boundary.get("phase") == "5b",
               "boundary is not the schema-1 Phase-5b contract")
        admitted_cohorts = boundary.get("admitted_cohorts")
        expect(isinstance(admitted_cohorts, list) and COHORT in admitted_cohorts,
               f"boundary does not retain admitted Dreadfowl: {admitted_cohorts!r}")
        cohort_ledgers = boundary.get("cohort_ledgers")
        expect(isinstance(cohort_ledgers, list) and EXPECTED_BOUNDARY_COHORT in cohort_ledgers,
               "boundary Dreadfowl cohort contract changed")
        roots = boundary.get("admitted_root_sources")
        expect(
            isinstance(roots, dict) and 6825 in roots.get("npc", []) and 12043 in roots.get("obj", []),
            "boundary does not explicitly admit the Dreadfowl NPC/pouch roots",
        )
        review_only = boundary.get("review_only_cohorts")
        expect(
            isinstance(review_only, list)
            and [entry.get("prefix") for entry in review_only if isinstance(entry, dict)] == [REVIEW],
            "boundary no longer preserves the known review-only roster experiment",
        )
        admitted_references = set(boundary.get("admitted_review_references", []))

    # ---- the closure is the world's, at its reserved ids ----
    for kind, _source, ident, name in sorted(EXPECTED_CLOSURE):
        if kind in TABLE_OF:
            pins = world.pinned(tree, TABLE_OF[kind])
            expect(pins.get(name) == ident,
                   f"{kind} {name} is not pinned at {ident} in {TABLE_OF[kind]}.pack: {pins.get(name)}")
        else:
            rows = world.pack_files(tree, PACK_OF[kind])
            expect(rows.get(ident) == f"{world.WORLD}/{name}",
                   f"{kind} {ident} is not {world.WORLD}/{name} in {PACK_OF[kind]}: {rows.get(ident)}")
        low, high = EXPECTED_BOUNDARY_COHORT["destination_ranges"][kind]
        expect(low <= ident <= high, f"{kind} {name} id {ident} is outside its reservation")
    for kind, table in TABLE_OF.items():
        cohort = {name for name in world.pinned(tree, table) if name.startswith(f"{COHORT}_")}
        expected = {name for k, _s, _i, name in EXPECTED_CLOSURE if k == kind}
        expect(cohort == expected, f"world {table}.pack Dreadfowl rows changed: {sorted(cohort)}")
    for kind, pack in PACK_OF.items():
        cohort = {ident for ident, name in world.pack_rows(tree, pack).items()
                  if name.startswith(f"{COHORT}_")}
        expected = {ident for k, _s, ident, _n in EXPECTED_CLOSURE if k == kind}
        expect(cohort == expected, f"world {pack} Dreadfowl rows changed: {sorted(cohort)}")
    for kind, filename in sorted(EXPECTED_ASSETS):
        path = world.assets(tree, kind) / filename
        expect(path.is_file() and path.stat().st_size > 0, f"Dreadfowl asset is missing or empty: {path}")

    naming = {path.name for path in world.own_records_and_tables(tree)
              if COHORT.encode() in path.read_bytes()}
    expect(naming == EXPECTED_NAMING_FILES,
           f"Dreadfowl records escaped their exact config closure: {sorted(naming)}")

    npc_path = world.file(tree, f"{COHORT}.npc")
    obj_path = world.file(tree, f"{COHORT}.obj")
    seq_path = world.file(tree, f"{COHORT}.seq")
    try:
        npc_records = config_records(npc_path)
        obj_records = config_records(obj_path)
        seq_records = config_records(seq_path)
        npc = properties(npc_records[f"{COHORT}_dreadfowl"], npc_path, "Dreadfowl")
        pouch = properties(obj_records[f"{COHORT}_dreadfowl_pouch"], obj_path, "Dreadfowl pouch")
    except (KeyError, ValueError, OSError) as exc:
        errors.append(f"Dreadfowl config closure is malformed: {exc}")
    else:
        expect(set(npc_records) == {f"{COHORT}_dreadfowl"},
               f"Dreadfowl NPC config contains extra records: {sorted(npc_records)}")
        expect(set(obj_records) == {f"{COHORT}_dreadfowl_pouch"},
               f"Dreadfowl pouch config contains extra records: {sorted(obj_records)}")
        expect(set(seq_records) == {f"{COHORT}_seq_5386", f"{COHORT}_seq_7808"},
               f"Dreadfowl sequence config contains extra records: {sorted(seq_records)}")
        expect(
            npc.get("model1") == "120000"
            and npc.get("head1") == "120001"
            and npc.get("readyanim") == f"{COHORT}_seq_5386"
            and npc.get("walkanim") == f"{COHORT}_seq_7808",
            "Dreadfowl NPC does not bind its exact body/head/ready/walk closure",
        )
        npc_ops = {key: value for key, value in npc.items() if key.startswith("op")}
        expect(npc_ops == {"op1": "Interact"},
               f"Dreadfowl NPC exposes an unadmitted operation: {npc_ops}")
        pouch_ops = {key: value for key, value in pouch.items() if key.startswith("ifop")}
        expect(pouch.get("model") == "120002" and pouch_ops == {"ifop4": "Summon"},
               f"Dreadfowl pouch does not expose exactly its real fourth held-item Summon op: {pouch_ops}")
        # A param stated at null names nothing (the world's record states its
        # server params whole: `server_param=attack_sound,null`, ORGANIZE.md).
        closure_text = "\n".join(line for line in (*npc_records[f"{COHORT}_dreadfowl"],
                                  *obj_records[f"{COHORT}_dreadfowl_pouch"],
                                  *(line for lines in seq_records.values() for line in lines))
                                  if not re.match(r"^(server_)?param=\w+,null\b", line)).lower()
        expect(not any(token in closure_text for token in ("special", "scroll", "pet", "sound", "synth")),
               "Dreadfowl config closure includes a deferred special/scroll/pet/audio path")
        for name, lines in seq_records.items():
            frames = [line.split("=", 1)[1] for line in lines if line.startswith("frame=")]
            expect(bool(frames), f"{name} has no frames")
            for frame in frames:
                try:
                    frame_id = int(frame.split(",", 1)[0])
                except ValueError:
                    errors.append(f"{name} has malformed frame {frame!r}")
                    continue
                expect(frame_id >> 16 == 23000,
                       f"{name} frame {frame_id} does not use Dreadfowl animation archive 23000")
    for kind in ("loc", "spotanim"):
        for path in world.listed(tree, kind, f"{COHORT}."):
            expect(path.stat().st_size == 0,
                   f"Dreadfowl import unexpectedly contains a {kind} closure")

    # ---- the preserved experiment stays out, except what is admitted by name ----
    review_names = {name for table in ("npc", "obj", "seq", "loc", "spotanim")
                    for name in world.pinned(tree, table) if name.startswith(REVIEW)}
    review_records = {name for kind in ("npc", "obj", "seq", "loc", "spotanim")
                      for name in world.records(tree, kind) if name.startswith(REVIEW)}
    expect(bool(review_records), "the world holds no admitted roster record at all")
    expect(review_records == review_names,
           "an admitted roster record and its pin disagree: "
           f"{sorted(review_records ^ review_names)[:10]}")
    unadmitted = sorted(review_records - admitted_references)
    expect(not unadmitted, f"review-only roster records reached the world unadmitted: {unadmitted[:10]}")
    expect(not any(name.startswith(f"{REVIEW}_") and name.endswith("_pouch") for name in review_records)
           and not any(name in world.pinned(tree, "npc") for name in review_records),
           "a review-only roster familiar or pouch reached the world")

    return finish(errors, checked)


def finish(errors: list[str], checked: int) -> int:
    for error in errors:
        print(f"test_summoning_phase5b: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase5b: {checked} checks, {len(errors)} errors")
    return 1 if errors or checked == 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
