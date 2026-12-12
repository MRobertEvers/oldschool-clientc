#!/usr/bin/env python3
"""Pin RS2012 NPC ids and the revision-239 high-id transformation contract."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import name_ids  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
NAMES = ROOT / "OSRS-Content/osrs-content/configs/torirs_extras/npc.names"
LEDGER = ROOT / "OSRS-Content/osrs-content/port/rs2012_qbd_td.map"
MANIFEST = ROOT / "ports/rs2012_qbd_td.ini"
ENCODER = ROOT / "src/torirsserver/torirs_server_encode.c"
EXPECTED = tuple(range(25000, 25010))


def main() -> int:
    # The QBD/TD npcs are client-visible: every line is pinned (`id=name`).
    # The torirs_extras table also restates torirs's names and adds summoning's.
    rows = [row for row in name_ids.read_table(str(NAMES)) if row[1].startswith("rs2012_")]
    assert all(ident is not None for ident, _ in rows), f"RS2012 NPC left unpinned: {rows}"
    ids = tuple(ident for ident, _ in rows)
    assert ids == EXPECTED, f"RS2012 NPC pins drifted: {ids}"
    assert "npc_base=25000" in MANIFEST.read_text()

    ledger_ids = tuple(
        int(fields[3])
        for line in LEDGER.read_text().splitlines()
        if (fields := line.split("\t")) and fields[0] == "npc"
    )
    assert ledger_ids == EXPECTED, f"NPC ledger disagrees with the pins: {ledger_ids}"
    encoder = ENCODER.read_text()
    assert "npc_add_requires_transformation(npc)" in encoder
    assert "force_type_latch ? npc->type : npc->change_type" in encoder
    assert "rsprot_p2_21_add128" in encoder
    print("rs2012 NPC wire ids: PASS (25000..25009 use rev239 transformation update)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
