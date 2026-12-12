#!/usr/bin/env python3
"""Fresh-client acceptance for Spirit terrorbird Beast-of-Burden storage."""

from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world

REPO = Path(__file__).resolve().parents[1]
CONTENT = REPO / "OSRS-Content/osrs-content"
OUT = REPO / "build/summoning-phase6b"
# The world's pins: the BOB and sidebar interface groups, the terrorbird.
_GROUPS = {name: ident for ident, name in world.pack_rows(CONTENT, "3_interfaces.pack").items()}
BOB_GROUP = _GROUPS["summoning_bob"]
SIDEBAR_GROUP = _GROUPS["summoning_familiar"]
TERRORBIRD = world.pinned(CONTENT, "npc")["summoning_cohort_spirit_terrorbird_spirit_terrorbird"]
# The save names its containers ([container.summoning_bob]).
BOB_INV = "summoning_bob"
assert BOB_INV in world.pinned(CONTENT, "inv")
# The item stored: a seeded save's backpack is empty (no start kit), so the
# first run gives Leather gloves, and they sit in the BOB panel's first
# backpack slot. The save names its objs.
HELM = "leather_gloves"
# Screen points in the manifest's 807-wide frame, standing on world.HOME with
# the terrorbird summoned one tile east: its body, the Store row of its
# right-click menu, and the BOB panel's first backpack slot.
BIRD_XY = (470, 215)
STORE_ROW_XY = (470, 245)
BOB_SLOT_XY = (170, 197)
# The familiar panel, reached as a player does: the Equipment tab, then its
# familiar button (wornitems.if summoning_entry); Dismiss in that panel; and
# the BOB panel's first familiar-inventory slot.
EQUIPMENT_TAB_XY = (677, 185)
FAMILIAR_ENTRY_XY = (576, 228)
DISMISS_XY = (644, 440)
BOB_ITEM_XY = (142, 78)
# Where the dismissed familiar's Leather gloves land (its tile, one east).
SPILL_XY = (432, 285)


def run(args: argparse.Namespace, saves: Path, clicks: str, frames: int, cheat: str = "") -> str:
    world.seed_save(saves, args.manifest, at=world.HOME)
    env = world.client_env(args.pair, CONTENT)
    for key in ("TORIRS_NET_CHEAT", "TORIRS_SIM_CLICK_AT", "TORIRS_MAX_FRAMES"):
        env.pop(key, None)
    env.update({
        "TORIRSSERVER_SAVES": str(saves), "SDL_VIDEODRIVER": "dummy",
        "TORIRS_SIM_CLICK_AT": clicks, "TORIRS_MAX_FRAMES": str(frames),
        "TORIRS_NET_DEBUG": "1", "TORIRS_CLICK_DEBUG": "1",
        "TORIRS_MINIMENU_DEBUG": "1",
    })
    if cheat:
        env["TORIRS_NET_CHEAT"] = cheat
    result = subprocess.run([str(args.client), str(args.pair.resolve() / "client"),
                             "--manifest", str(args.manifest), "--soft3d"],
                            cwd=REPO, env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=180, check=False)
    if result.returncode:
        raise RuntimeError(f"client exited {result.returncode}\n{result.stdout[-4000:]}")
    return result.stdout


def held(path: Path) -> bool:
    text = path.read_text(encoding="utf-8")
    section = re.search(rf"(?ms)^\[container\.{BOB_INV}\]\s*$(.*?)(?=^\[|\Z)", text)
    return section is not None and re.search(rf"(?m)^\d+\s*=\s*{HELM}\s+1\s*$", section.group(1)) is not None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", type=Path, default=world.DEFAULT_CLIENT)
    parser.add_argument("--pair", type=Path, default=world.DEFAULT_PAIR,
                        help="the torirs_extras pair (client/ and server/)")
    parser.add_argument("--manifest", type=Path, default=world.MANIFEST)
    args = parser.parse_args()
    errors: list[str] = []
    checks = 0
    def expect(ok: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not ok: errors.append(message)

    expect(args.client.is_file()
           and (args.pair / "client" / "main_file_cache.dat2").is_file()
           and (args.pair / "server" / "main_file_cache.dat2").is_file(),
           "missing built client or torirs_extras pair")
    script = (CONTENT / "server/scripts/torirs_extras/summoning/scripts/summoning_bob.rs2").read_text()
    bob_interface = (CONTENT / "interfaces/torirs_extras/summoning_bob.if").read_text()
    expect("^summoning_bob_slots = 12" in (CONTENT / "server/scripts/torirs_extras/summoning/configs/summoning.constant").read_text(), "terrorbird 12-slot limit absent")
    expect("[opnpc3,summoning_cohort_spirit_terrorbird_spirit_terrorbird]" in script, "real Store menu binding absent")
    expect(
        "onload=i:227,i:-2147483645,s:Spirit terrorbird inventory" in bob_interface
        and "graphic=173" in bob_interface
        and "summoning_bob:items, summoning_bob, 6, 2" in script
        and "summoning_bob:backpack, inv, 7, 4" in script,
        "BOB inventory is not using the bank frame and compact bank-style grids",
    )
    if errors:
        return finish(checks, errors)
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="summoning_phase6b_") as root:
        saves = Path(root) / "saves"; saves.mkdir()
        # Actual pouch summon, NPC Store menu, then Store a real backpack item.
        first = run(args, saves,
                    f"220,582,230,1;270,582,260;420,{BIRD_XY[0]},{BIRD_XY[1]},1;"
                    f"435,{STORE_ROW_XY[0]},{STORE_ROW_XY[1]};475,{BOB_SLOT_XY[0]},{BOB_SLOT_XY[1]}", 560,
                    "summoning_unlock;setlevel summoning 52;summoning_spirit_terrorbird_pouch;"
                    "give leather_gloves 1")
        (OUT / "store.log").write_text(first)
        expect("You summon a Spirit terrorbird." in first, "real pouch did not summon terrorbird")
        expect(f"if-opensub: iface={BOB_GROUP}" in first, "real Store menu did not open BOB interface")
        expect("Store<col=ff9040> @lre@Leather gloves" in first, "real BOB Store row was not clicked")
        expect(held(world.save_path(saves, args.manifest)), "stored item was not persisted in summoning_bob")
        # Dismiss from a copy that still carries the item. This is deliberately
        # separate from the withdraw copy: the ground spill must reach the
        # client (an OBJ_ADD in the zone's enclosed update), not be silently
        # dropped, so the run ends by right-clicking the spilled gloves.
        spill_saves = Path(root) / "spill_saves"
        shutil.copytree(saves, spill_saves)
        spill = run(args, spill_saves,
                    f"350,{EQUIPMENT_TAB_XY[0]},{EQUIPMENT_TAB_XY[1]};"
                    f"390,{FAMILIAR_ENTRY_XY[0]},{FAMILIAR_ENTRY_XY[1]};"
                    f"430,{DISMISS_XY[0]},{DISMISS_XY[1]};"
                    f"475,{SPILL_XY[0]},{SPILL_XY[1]},1", 490)
        (OUT / "dismiss-spill.log").write_text(spill)
        expect("You dismiss your familiar." in spill, "real sidebar Dismiss did not execute")
        dismiss_at = spill.rfind(f"clickdbg: send op1 target={(SIDEBAR_GROUP << 16) | 29:#x}")
        expect(
            dismiss_at >= 0
            and "'Take @lre@Leather gloves'" in spill[dismiss_at:],
            "dismiss spill did not reach the client as a ground obj",
        )
        expect(not held(world.save_path(spill_saves, args.manifest)), "Dismiss did not clear the BOB container")
        # No cheat: relog restores the familiar/container; open the same menu and withdraw.
        second = run(args, saves,
                     f"180,{BIRD_XY[0]},{BIRD_XY[1]},1;195,{STORE_ROW_XY[0]},{STORE_ROW_XY[1]};"
                     f"235,{BOB_ITEM_XY[0]},{BOB_ITEM_XY[1]}", 300)
        (OUT / "relog-withdraw.log").write_text(second)
        expect(f"entity_sync: npc type replacement={TERRORBIRD}" in second, "relog did not restore terrorbird")
        expect("Withdraw<col=ff9040> @lre@Leather gloves" in second, "relog BOB panel did not render stored item")
        expect(not held(world.save_path(saves, args.manifest)), "real Withdraw did not clear persisted BOB item")
    return finish(checks, errors)


def finish(checks: int, errors: list[str]) -> int:
    for error in errors: print(f"test_summoning_phase6b: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase6b: {checks} checks, {len(errors)} errors ({OUT})")
    return int(bool(errors))


if __name__ == "__main__": raise SystemExit(main())
