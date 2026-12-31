#!/usr/bin/env python3
"""Pin the torirs_extras world's RS2012 NPC ids and the high-id transformation
contract the wire needs for them.

The world pins 11 RS2012 npcs, 25000..25010 (pack/torirs_extras/npc.pack),
each with its client record in the world's own npc records. The eleventh,
`rs2012_qbd_prioritized_authored` (25010, "QBD_Original_Unported"), is the A/B
npc that carries the preserved original QBD models 110660/110661
(docs/archive/2026-08/backporting_zbuffer_models.md): it is spawned by id to compare against
the ported default form, so no script names it, but it is a client record and
its models are the world's.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import torirs_extras_world as world  # noqa: E402
import name_ids  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
ENCODER = ROOT / "src/torirsserver/torirs_server_encode.c"
EXPECTED = tuple(range(25000, 25011))
AB_NPC = "rs2012_qbd_prioritized_authored"
AB_MODELS = {110660: "rs2012_model_70260_original", 110661: "rs2012_model_69766_original"}


def main() -> int:
    content = world.content()
    # The QBD/TD npcs are client-visible: every line is pinned (`id=name`).
    # The torirs_extras table also restates torirs's names and adds summoning's.
    rows = [row for row in name_ids.read_table(str(world.table(content, "npc")))
            if row[1].startswith("rs2012_")]
    assert all(ident is not None for ident, _ in rows), f"RS2012 NPC left unpinned: {rows}"
    ids = tuple(ident for ident, _ in rows)
    assert ids == EXPECTED, f"RS2012 NPC pins drifted: {ids}"

    # Every pin is a record of the world and every record is pinned.
    records = {name: body for name, body in world.records(content, "npc").items()
               if name.startswith("rs2012_")}
    pinned_names = {name for _ident, name in rows}
    assert set(records) == pinned_names, (
        f"pins without a record {sorted(pinned_names - set(records))}, "
        f"records without a pin {sorted(set(records) - pinned_names)}")

    # The A/B npc's models are the world's own.
    models = world.pack_rows(content, "7_models.pack")
    body = records[AB_NPC]
    for ident, name in AB_MODELS.items():
        assert models.get(ident) == name, f"model {ident} is not {name} in 7_models.pack"
        assert f"={ident}\n" in body, f"{AB_NPC} does not draw model {ident}"

    encoder = ENCODER.read_text()
    assert "npc_add_requires_transformation(npc)" in encoder
    assert "force_type_latch ? npc->type : npc->change_type" in encoder
    assert "rsprot_p2_21_add128" in encoder
    print(f"rs2012 NPC wire ids: PASS ({EXPECTED[0]}..{EXPECTED[-1]}, {len(EXPECTED)} "
          "pinned records, use the high-id transformation update)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
