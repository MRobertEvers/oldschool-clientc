#!/usr/bin/env python3
"""Real-client acceptance for authored Summoning pouch infusion."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world


REPO = Path(__file__).resolve().parents[1]
CONTENT = REPO / "OSRS-Content/osrs-content"
INTERFACES = world.assets(CONTENT, "interfaces")
# The Obelisk's id is the world's pin (configs/torirs_extras/loc.names).
OBELISK = world.pinned(CONTENT, "loc")["summoning_obelisk"]
SUMMONING_SCRIPTS = CONTENT / "server/scripts/torirs_extras/summoning"
# Where the Obelisk (0_50_50_24_20) draws, standing on world.HOME in the
# manifest's 807-wide frame, and the infuse panel's Spirit wolf pouch row.
OBELISK_XY = (505, 195)
POUCH_ROW_XY = (299, 170)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", type=Path, default=REPO / "src/torirs")
    parser.add_argument("--pair", type=Path, default=world.DEFAULT_PAIR,
                        help="the torirs_extras pair (client/ and server/)")
    parser.add_argument("--manifest", type=Path, default=world.MANIFEST)
    parser.add_argument("--out", type=Path, default=REPO / "build/summoning-phase4f")
    args = parser.parse_args()

    errors: list[str] = []
    checked = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checked
        checked += 1
        if not condition:
            errors.append(message)

    for label, file_path in (
        ("embedded client", args.client),
        ("pair client cache", args.pair / "client" / "main_file_cache.dat2"),
        ("pair server cache", args.pair / "server" / "main_file_cache.dat2"),
        ("manifest", args.manifest),
        ("infusion interface", INTERFACES / "summoning_infuse.if"),
        ("infusion component pack", INTERFACES / "summoning_infuse.compack"),
    ):
        expect(file_path.is_file() and file_path.stat().st_size > 0, f"missing {label}: {file_path}")

    interface = read(INTERFACES / "summoning_infuse.if")
    interface_pack = read(INTERFACES / "summoning_infuse.compack")
    interface_groups = world.pack_rows(CONTENT, "3_interfaces.pack")
    script = read(SUMMONING_SCRIPTS / "scripts/summoning_infuse.rs2")
    points_script = read(SUMMONING_SCRIPTS / "scripts/summoning_points.rs2")
    import_manifest = read(REPO / "docs/summoning_port/spirit_wolf_import.ini")

    expect(interface_groups.get(12001) == "summoning_infuse",
           "the authored infusion group is not allocated")
    expect(
        "[universe]" in interface and "if3=yes" in interface and "width=360" in interface,
        "infusion window is not a fresh target IF3 universe",
    )
    expect(
        "[spirit_wolf]" in interface and "clickmask=62" in interface,
        "Spirit wolf row does not expose ordinary IF3 operations",
    )
    for operation_number, operation in enumerate(
        ("Infuse", "Infuse-5", "Infuse-10", "Infuse-X", "Infuse-All"), start=1
    ):
        expect(
            f"op{operation_number}={operation}" in interface,
            f"missing authored pouch operation: {operation}",
        )
    expect(
        "9=pouch_model" in interface_pack and "model=100002" in interface,
        "pouch output model is not authored into the panel",
    )
    expect("[oploc1,summoning_obelisk]" in points_script, "Obelisk op1 does not open infusion")
    expect(
        "%varp_torirs_summoning_infuse_obelisk_coord = loc_coord;" in points_script,
        "oploc1 does not preserve the actual clicked obelisk",
    )
    expect(
        "if_opensub(toplevel_osrs_stretch:mainmodal, summoning_infuse, 0);" in script,
        "infusion is not mounted through the target mainmodal role alias",
    )
    for trigger in range(1, 6):
        expect(
            f"[if_button{trigger},summoning_infuse:spirit_wolf]" in script,
            f"missing server handler for pouch operation {trigger}",
        )
    expect(
        "loc_find(%varp_torirs_summoning_infuse_obelisk_coord, summoning_obelisk)" in script,
        "button action does not recover its saved live obelisk",
    )
    expect(
        "anim(summoning_infuse_anim, 0);" in script
        and "loc_anim(summoning_obelisk_charge);" in script
        and "loc_anim(summoning_seq_8510);" in script,
        "craft does not use the imported player/active/idle animations",
    )
    # Source seq 9068 holds: framestep 27 of 41 frames, no maxloops, so the
    # client replays its tail 99 times unless the server ends it -- and a
    # playing primary seq also freezes the entity's draw position, so the
    # player is animating in place and cannot walk for minutes afterwards.
    expect(
        "anim(null, 0);" in script,
        "craft never ends the held infusion animation",
    )
    expect(
        "inv_del(inv, summoning_blank_pouch, $amount);" in script
        and "inv_del(inv, summoning_charm_gold, $amount);" in script
        and "inv_del(inv, wolf_bones, $amount);" in script
        and "summoning_spirit_wolf_infuse_shards" in script,
        "craft does not consume the complete pouch recipe",
    )
    expect(
        "stat_advance(summoning, calc($amount * ^summoning_spirit_wolf_infuse_xp));" in script,
        "craft does not award target-native tenths of Summoning XP",
    )
    expect(
        "2209" not in script and "5344" not in script,
        "craft still embeds the source obelisk coordinate",
    )
    # The craft plays the official lore_craft_pouch (skilling sounds, phase 3,
    # 2026-08-12); a synth the world itself carries (4_soundeffects.pack) has
    # not crossed the audio fidelity boundary and must not be played here.
    world_synths = set(world.pack_rows(CONTENT, "4_soundeffects.pack").values())
    played = set(re.findall(r"sound_synth\((\w+)", script))
    expect(
        not (played & world_synths),
        "craft uses a source synth that has not crossed the audio fidelity "
        f"boundary: {sorted(played & world_synths)}",
    )
    expect(
        "12155=blank_pouch" in import_manifest
        and "8509=obelisk_charge" in import_manifest
        and "9068=infuse_anim" in import_manifest,
        "pouch and craft-animation source imports are not documented in the manifest",
    )

    # The client reads these: each is pinned (`id=name`) in the world's table.
    obj_alloc = world.table(CONTENT, "obj")
    seq_alloc = world.table(CONTENT, "seq")
    pouch_id = allocated_id(obj_alloc, "summoning_spirit_wolf_pouch")
    shard_id = allocated_id(obj_alloc, "summoning_shard")
    charm_id = allocated_id(obj_alloc, "summoning_charm_gold")
    blank_pouch_id = allocated_id(obj_alloc, "summoning_blank_pouch")
    charge_seq_id = allocated_id(seq_alloc, "summoning_obelisk_charge")
    infuse_seq_id = allocated_id(seq_alloc, "summoning_infuse_anim")
    idle_seq_id = allocated_id(seq_alloc, "summoning_seq_8510")
    wolf_bones_id = named_config_id(CONTENT / "configs/osrs243/all.obj.compack", "wolf_bones")
    for label, value in (
        ("Spirit wolf pouch id", pouch_id),
        ("Spirit shard id", shard_id),
        ("Gold charm id", charm_id),
        ("blank pouch id", blank_pouch_id),
        ("obelisk charge sequence id", charge_seq_id),
        ("infuse sequence id", infuse_seq_id),
        ("obelisk idle sequence id", idle_seq_id),
        ("wolf bones id", wolf_bones_id),
    ):
        expect(value is not None, f"could not resolve {label} from target allocation/config")

    if errors:
        return finish(errors, checked, args.out)
    assert pouch_id is not None
    assert shard_id is not None
    assert charm_id is not None
    assert blank_pouch_id is not None
    assert charge_seq_id is not None
    assert infuse_seq_id is not None
    assert idle_seq_id is not None
    assert wolf_bones_id is not None

    args.out.mkdir(parents=True, exist_ok=True)
    render_code, render_log, render_bmp = render_panel(args)
    (args.out / "render.log").write_text(render_log, encoding="utf-8")
    expect(render_code == 0, f"render: client exited {render_code}")
    expect("SKIP" not in render_log, "render: client reported SKIP")
    expect("CS2VM2: abort" not in render_log, "render: clientscript aborted")
    expect(
        f"loc_cfg {OBELISK}: name='Obelisk' size=2x2 seq={idle_seq_id}" in render_log,
        "render: imported runtime Obelisk config did not decode",
    )
    expect(f"emit_loc {OBELISK}" in render_log, "render: runtime Obelisk never reached the scene draw list")
    expect(f"loc={OBELISK} size=2x2" in render_log, "render: ordinary mouse pick did not hit the Obelisk")
    expect(
        f"sim_click_at: frame=240 move {OBELISK_XY[0]},{OBELISK_XY[1]} right=0" in render_log,
        "render: ordinary Obelisk op1 click was not injected",
    )
    expect(
        "if-opensub: iface=12001 target=0x00a10010" in render_log,
        "render: op1 did not mount the authored mainmodal panel",
    )
    expect(
        "if_setevents: com=786497543 (12001:7)" in render_log,
        "render: server did not arm pouch row operations",
    )
    expect(
        "BOUNDS com=0x2ee10000 (12001|0)" in render_log,
        "render: authored panel has no final layout bounds",
    )
    # kind=6 is UITREE_EMIT_MODEL (ui/uitree_emit.h).
    pouch_emit = next(
        (line for line in render_log.splitlines()
         if line.startswith("EMIT_EXIT") and "(12001|9)" in line),
        "",
    )
    expect(
        " kind=6 " in pouch_emit and " model=100002 " in pouch_emit,
        f"render: pouch model did not reach the final draw list (got {pouch_emit or 'nothing'})",
    )
    expect(
        render_bmp.is_file() and render_bmp.stat().st_size > 54,
        "render: panel framebuffer is absent",
    )

    craft_code, craft_log, save_text, craft_bmp = make_pouch(args)
    (args.out / "make.log").write_text(craft_log, encoding="utf-8")
    expect(craft_code == 0, f"make: client exited {craft_code}")
    expect("SKIP" not in craft_log, "make: client reported SKIP")
    expect("CS2VM2: abort" not in craft_log, "make: clientscript aborted")
    expect(
        "loc_anim with no active loc" not in craft_log,
        "make: button action lost its interacted Obelisk",
    )
    expect(
        f"sim_click_at: frame=240 move {OBELISK_XY[0]},{OBELISK_XY[1]} right=0" in craft_log,
        "make: ordinary Obelisk click was not injected",
    )
    expect(
        f"sim_click_at: frame=340 move {POUCH_ROW_XY[0]},{POUCH_ROW_XY[1]} right=0" in craft_log,
        "make: ordinary pouch-row click was not injected",
    )
    expect(
        "clickdbg: send op1 target=0x2ee10007 sub=-1 state=2" in craft_log,
        "make: pouch row did not send the real IF_BUTTON1 packet",
    )
    expect(
        "if-closesub: unmount uid=0x00a10010" in craft_log,
        "make: successful craft did not close its mounted panel",
    )
    expect(
        f"player_info: sequence idx=0 id={infuse_seq_id} delay=0" in craft_log,
        "make: player craft animation did not reach the client",
    )
    # The held infusion seq has to be cancelled when the action ends, and it
    # has to be cancelled after it started: a reset the client never receives
    # leaves the player looping the animation, and frozen where they stand.
    craft_anim_at = craft_log.find(f"player_info: sequence idx=0 id={infuse_seq_id} delay=0")
    reset_at = (
        craft_log.find("player_info: sequence idx=0 id=-1 delay=0", craft_anim_at)
        if craft_anim_at >= 0
        else -1
    )
    expect(reset_at > craft_anim_at, "make: craft animation was never cancelled")
    expect(
        f"loopback: seq={infuse_seq_id} " not in craft_log,
        "make: the infusion animation replayed its frame-step loop instead of ending",
    )
    # The Obelisk's scene element, as the client numbered it this run.
    element = re.search(rf"emit_loc {OBELISK} el=(\d+)", craft_log)
    expect(element is not None, "make: runtime Obelisk never reached the scene draw list")
    obelisk_el = element.group(1) if element else "none"
    charge_marker = f"seq_bind: element={obelisk_el} seq={charge_seq_id} "
    idle_marker = f"seq_bind: element={obelisk_el} seq={idle_seq_id} "
    charge_at = craft_log.find(charge_marker)
    idle_at = craft_log.find(idle_marker, charge_at + len(charge_marker)) if charge_at >= 0 else -1
    expect(charge_at >= 0, "make: active obelisk charge animation did not reach the client")
    expect(idle_at > charge_at, "make: Obelisk did not return to idle after its charge animation")
    expect(
        "message_game: You infuse a Spirit wolf pouch." in craft_log,
        "make: pouch-production server path did not complete",
    )
    expect(
        craft_bmp.is_file() and craft_bmp.stat().st_size > 54,
        "make: production framebuffer is absent",
    )

    # The save names its objs; read them back as the ids pinned above.
    obj_ids = {
        "summoning_spirit_wolf_pouch": pouch_id,
        "summoning_shard": shard_id,
        "summoning_charm_gold": charm_id,
        "summoning_blank_pouch": blank_pouch_id,
        "wolf_bones": wolf_bones_id,
    }
    stats, inventory, unknown = parse_save(save_text, obj_ids)
    expect(not unknown, f"save: inventory holds objs this test does not know: {unknown}")
    expect(
        inventory.get(pouch_id, 0) == 1,
        f"save: expected one Spirit wolf pouch {pouch_id}, got {inventory.get(pouch_id, 0)}",
    )
    for label, item_id in (
        ("Gold charm", charm_id),
        ("blank pouch", blank_pouch_id),
        ("wolf bones", wolf_bones_id),
        ("Spirit shards", shard_id),
    ):
        expect(
            inventory.get(item_id, 0) == 0,
            f"save: {label} {item_id} was not consumed ({inventory.get(item_id, 0)} remain)",
        )
    expect(
        stats.get(24) == (1, 48),
        f"save: expected Summoning stat 24 = 1 48, got {stats.get(24)}",
    )

    return finish(errors, checked, args.out)


def render_panel(args: argparse.Namespace) -> tuple[int, str, Path]:
    bmp = (args.out / "render.bmp").resolve()
    with tempfile.TemporaryDirectory(prefix="summoning_phase4f_render_saves_") as saves:
        result = run_client(
            args,
            saves,
            {
                "TORIRS_MAX_FRAMES": "340",
                "TORIRS_NET_CHEAT": "summoning_unlock;summoning_infuse_supplies",
                "TORIRS_SIM_CLICK_AT": f"240,{OBELISK_XY[0]},{OBELISK_XY[1]}",
                "TORIRS_CLICK_DEBUG": "1",
                "TORIRS_NET_DEBUG": "1",
                "TORIRS_ANIM_DEBUG": "1",
                "TORIRS_PICK_DEBUG": "all",
                "TORIRS_WORLD_PICK_DEBUG": "1",
                "TORIRS_LOC_CFG": str(OBELISK),
                "TORIRS_EMIT_LOC": str(OBELISK),
                "TORIRS_DUMP_BOUNDS": "12001",
                "TORIRS_DUMP_EMIT_EXIT": "12001",
                "TORIRS_EXIT_BMP": str(bmp),
            },
        )
    return result.returncode, result.stdout, bmp


def make_pouch(args: argparse.Namespace) -> tuple[int, str, str, Path]:
    bmp = (args.out / "make.bmp").resolve()
    with tempfile.TemporaryDirectory(prefix="summoning_phase4f_make_saves_") as saves:
        save_path = world.save_path(saves, args.manifest)
        result = run_client(
            args,
            saves,
            {
                "TORIRS_MAX_FRAMES": "560",
                "TORIRS_NET_CHEAT": "summoning_unlock;summoning_infuse_supplies",
                # The first click is the actual runtime loc. The second is the
                # mounted row's center, after IF_OPENSUB has completed.
                "TORIRS_SIM_CLICK_AT": f"240,{OBELISK_XY[0]},{OBELISK_XY[1]};340,{POUCH_ROW_XY[0]},{POUCH_ROW_XY[1]}",
                "TORIRS_CLICK_DEBUG": "1",
                "TORIRS_NET_DEBUG": "1",
                "TORIRS_ANIM_DEBUG": "1",
                "TORIRS_PICK_DEBUG": "all",
                "TORIRS_WORLD_PICK_DEBUG": "1",
                "TORIRS_LOC_CFG": str(OBELISK),
                "TORIRS_EMIT_LOC": str(OBELISK),
                "TORIRS_EXIT_BMP": str(bmp),
            },
        )
        save_text = read(save_path)
    return result.returncode, result.stdout, save_text, bmp


def run_client(
    args: argparse.Namespace, saves: str, extra: dict[str, str]
) -> subprocess.CompletedProcess[str]:
    world.seed_save(saves, args.manifest, at=world.HOME)
    env = world.client_env(args.pair, world.content())
    env.update(
        {
            "TORIRSSERVER_SAVES": saves,
            "TORIRSSERVER_EXT_DEBUG": "1",
            "SDL_VIDEODRIVER": "dummy",
        }
    )
    env.update(extra)
    return subprocess.run(
        [
            str(args.client.resolve()),
            str(args.pair.resolve() / "client"),
            "--manifest",
            str(args.manifest.resolve()),
            "--soft3d",
        ],
        cwd=REPO,
        env=env,
        text=True,
        encoding="utf-8",
        errors="replace",
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=120,
        check=False,
    )


def allocated_id(alloc_path: Path, name: str) -> int | None:
    """The id `name` is pinned at in a `.names` table, or None (absent, or a
    bare server-only line)."""
    for line in read(alloc_path).splitlines():
        match = re.fullmatch(r"(\d+)=" + re.escape(name), line.strip())
        if match:
            return int(match.group(1))
    return None


def named_config_id(config_path: Path, name: str) -> int | None:
    for line in read(config_path).splitlines():
        match = re.fullmatch(r"(\d+)=" + re.escape(name), line.strip())
        if match:
            return int(match.group(1))
    return None


def parse_save(
    text: str, obj_ids: dict[str, int]
) -> tuple[dict[int, tuple[int, int]], dict[int, int], list[str]]:
    """Stats and the inventory by obj id. An [inv] line names its obj (or, in
    an older save, gives its id); a name not in `obj_ids` is returned in the
    third value rather than dropped."""
    section = ""
    stats: dict[int, tuple[int, int]] = {}
    inventory: dict[int, int] = {}
    unknown: list[str] = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        match = re.fullmatch(r"(\d+)\s*=\s*(\S+)\s+(\d+)", line)
        if not match:
            continue
        left, token, second = int(match.group(1)), match.group(2), int(match.group(3))
        if section == "stats" and token.isdigit():
            stats[left] = (int(token), second)
        elif section == "inv":
            if token.isdigit():
                obj = int(token)
            elif token in obj_ids:
                obj = obj_ids[token]
            else:
                unknown.append(token)
                continue
            inventory[obj] = inventory.get(obj, 0) + second
    return stats, inventory, unknown


def read(file_path: Path) -> str:
    try:
        return file_path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return ""


def finish(errors: list[str], checked: int, out: Path) -> int:
    for error in errors:
        print(f"test_summoning_phase4f: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase4f: {checked} checks, {len(errors)} errors ({out})")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
