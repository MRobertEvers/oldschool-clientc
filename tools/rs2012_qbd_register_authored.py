#!/usr/bin/env python3
"""Register the priority-authored QBD as its own npc, beside the original.

The point is A/B: the world keeps `rs2012_qbd_default` exactly as it is, and
this adds `rs2012_qbd_prioritized_authored` ("QBD_Prioritized_Authored") built
from the same geometry with the bands `rs2012_face_priorities` solved. Same
model, same animations, same size — only the face render priorities differ, so
anything that looks different between the two is the sort and nothing else.

Run the solve first; this only copies what it produced:

    tools/rs2012_qbd_prio.sh
    python3 tools/rs2012_qbd_register_authored.py
    make -C src pack-revconfig-torirs_extras torirsserver-servcache-torirs_extras

Idempotent: re-running replaces the block and the lines rather than doubling
them, so re-solving the models is a two-command refresh.

Five files have to agree or the npc is half-present in a way nothing reports:

    models/torirs_extras/*.ob3               the geometry
    configs/torirs_extras/7_models.pack      `id = name file("torirs_extras/name")`,
                                             how the packer finds it
    rs2012.npc (found by the world's list)  the record itself
    pack/torirs_extras/npc.pack              `id=symbol`: pinned, the client sees it
    port/rs2012_qbd_td.map                   the provenance ledger
"""

import pathlib
import re
import shutil
import sys

import world_lists

REPO = pathlib.Path(__file__).resolve().parents[1]
TREE = REPO / "OSRS-Content" / "osrs-content"
# The torirs_extras world's tables (docs/PACK_REVCONFIG.md, "The extras world:
# torirs_extras"); its records are found by its lists.
TABLES = TREE / "configs" / "torirs_extras"
MODELS = TREE / "models" / "torirs_extras"
SOLVED = REPO / "docs" / "rs2012_qbd_priorities" / "run"

NPC_SYMBOL = "rs2012_qbd_prioritized_authored"
NPC_NAME = "QBD_Prioritized_Authored"
NPC_ID = 25010
CLONE_OF = "rs2012_qbd_default"
# (source model id, destination id) — the default form's model1 and model2.
# Ids continue the world's rs2012 model band, which ends at 110659.
PAIRS = [(70260, 110660), (69766, 110661)]


def main() -> int:
    for src_id, _ in PAIRS:
        src = SOLVED / f"rs2012_model_{src_id}.ob3"
        if not src.exists():
            print(f"missing {src} — run tools/rs2012_qbd_prio.sh first", file=sys.stderr)
            return 1
        shutil.copyfile(src, MODELS / f"rs2012_model_{src_id}_authored.ob3")

    pack = TABLES / "7_models.pack"
    dests = {str(dest) for _, dest in PAIRS}
    lines = [l for l in pack.read_text().splitlines()
             if l.partition("=")[0].strip() not in dests]
    for src_id, dest in PAIRS:
        name = f"rs2012_model_{src_id}_authored"
        lines.append(f'{dest} = {name} file("torirs_extras/{name}")')
    pack.write_text("\n".join(lines) + "\n")

    # Cloned field by field from the form it is being compared against, so the
    # only difference between the two npcs is the models they name.
    cfg = TREE / world_lists.find(str(TREE), "torirs_extras", "rs2012.npc")
    text = re.sub(rf"\n\[{NPC_SYMBOL}\].*?(?=\n\[|\Z)", "", cfg.read_text(), flags=re.S)
    donor = re.search(rf"\[{CLONE_OF}\]\n(.*?)(?=\n\[)", text, re.S)
    if not donor:
        print(f"cannot find [{CLONE_OF}] to clone", file=sys.stderr)
        return 1
    block = [f"[{NPC_SYMBOL}]", f"name={NPC_NAME}"]
    for line in donor.group(1).strip().splitlines():
        if line.startswith("name="):
            continue
        if line.startswith("model1="):
            line = f"model1={PAIRS[0][1]}"
        elif line.startswith("model2="):
            line = f"model2={PAIRS[1][1]}"
        block.append(line)
    cfg.write_text(text.rstrip("\n") + "\n\n" + "\n".join(block) + "\n")

    # The world's npc table (tools/name_ids.py): the npc is client-visible, so
    # it is pinned at its id. Any earlier line for the symbol or the id goes.
    table = TREE / "pack" / "torirs_extras" / "npc.pack"
    rows = [
        l
        for l in table.read_text().splitlines()
        if not l.startswith(f"{NPC_ID}=")
        and (l.strip().split() or [""])[0].rpartition("=")[2] != NPC_SYMBOL
    ]
    rows.append(f"{NPC_ID}={NPC_SYMBOL}")
    table.write_text("\n".join(rows) + "\n")

    ledger = TREE / "port" / "rs2012_qbd_td.map"
    rows = [
        l
        for l in ledger.read_text().splitlines()
        if "_authored" not in l and f"\t{NPC_ID}\t" not in l
    ]
    for src_id, dest in PAIRS:
        rows.append(
            f"model\t{src_id}\tmodel_{src_id}_authored\t{dest}\t"
            f"rs2012_model_{src_id}_authored\tminted\tunreviewed"
        )
    rows.append(
        f"npc\t15454\tqbd_default_authored\t{NPC_ID}\t{NPC_SYMBOL}\tminted\tunreviewed"
    )
    ledger.write_text("\n".join(rows) + "\n")

    print(f"registered {NPC_SYMBOL} as npc {NPC_ID}, models {[d for _, d in PAIRS]}")
    print("re-pack with: make -C src pack-revconfig-torirs_extras "
          "torirsserver-servcache-torirs_extras")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
