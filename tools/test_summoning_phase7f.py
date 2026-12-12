#!/usr/bin/env python3
"""Audit that the torirs_extras world holds no deferred Summoning pet/audio record.

docs/summoning_port/phase7_completion_audit.json gives every review-only
synth source a disposition (admitted or withheld) and withholds every
review-only pet row but the separately admitted Clockwork cat. The world is
what enforces it: its index packs, name tables and records
(configs/torirs_extras) and its synth folder must carry nothing withheld.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import torirs_extras_world as world  # noqa: E402

REPO = Path(__file__).resolve().parents[1]
AUDIT = REPO / "docs/summoning_port/phase7_completion_audit.json"
REVIEW_PET = "summoning_roster_530_pet_"
ADMITTED_PET = "summoning_pet_clockwork_cat"


def main() -> int:
    errors: list[str] = []
    checks = 0

    def expect(ok: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not ok:
            errors.append(message)

    tree = world.content()
    configs = world.configs(tree)
    data = json.loads(AUDIT.read_text(encoding="utf-8"))
    expect(data.get("schema") == 1, "unsupported audit schema")
    sources = data["synth_sources"]
    expect(sources.get("188", "").startswith("admitted_"), "source synth 188 admission missing")
    withheld = {int(key) for key, value in sources.items() if key != "188"}
    expect(all(sources[str(source)].startswith("withheld_") for source in withheld),
           "review synth must remain explicitly withheld")
    expect(data["review_only_pet_rows"].get("disposition", "").startswith("withheld_"),
           "review-only pets lost their withheld disposition")

    # Every name and file the world states, as one text to search.
    world_text = "\n".join(path.read_text(encoding="latin-1", errors="ignore")
                           for path in sorted(configs.iterdir()) if path.is_file())
    synth_files = {path.stem for path in world.assets(tree, "synth").glob("*")}
    summoning_synths = {name for name in world.pack_rows(tree, "4_soundeffects.pack").values()
                        if name.startswith("summoning")} | {
                        name for name in synth_files if name.startswith("summoning")}
    for source in sorted(withheld):
        leaked = sorted(name for name in summoning_synths if re.search(rf"synth_{source}$", name))
        expect(not leaked, f"withheld synth {source} reached the world: {leaked}")
    expect(REVIEW_PET not in world_text, "a review-only pet record reached the world")
    pets = {name for kind in ("npc", "obj") for name in world.records(tree, kind)
            if "_pet_" in name and not name.startswith("summoning_guide_pet")}
    expect(all(name.startswith(ADMITTED_PET) for name in pets),
           f"a pet other than the admitted Clockwork cat reached the world: {sorted(pets)}")
    expect(any(name.startswith(ADMITTED_PET) for name in pets),
           "the admitted Clockwork cat pet is missing from the world")

    for error in errors:
        print(f"test_summoning_phase7f: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase7f: {checks} checks, {len(errors)} errors")
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
