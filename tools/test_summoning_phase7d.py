#!/usr/bin/env python3
"""Fresh-client acceptance for the bounded Clockwork-cat pet lifecycle."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world

REPO = Path(__file__).resolve().parents[1]
CONTENT = REPO / "OSRS-Content/osrs-content"
OUT = REPO / "build/summoning-phase7d"
NPC, ITEM, BODY, HEAD, READY = 27300, 47300, 123000, 123001, 25300
# Server-only varps. A save names its varps, so the test reads them by name;
# the lookup only proves the world still declares them.
_VARPS = world.ids(CONTENT, "varp")
PET_ACTIVE = "varp_torirs_summoning_pet_active"
PET_TYPE = "varp_torirs_summoning_pet_type"
assert PET_ACTIVE in _VARPS and PET_TYPE in _VARPS


def run(args: argparse.Namespace, saves: Path, clicks: str, frames: int, cheat: str = "") -> str:
    world.seed_save(saves, args.manifest)
    env = world.client_env(args.pair, CONTENT)
    for key in ("TORIRS_NET_CHEAT", "TORIRS_SIM_CLICK_AT", "TORIRS_MAX_FRAMES"):
        env.pop(key, None)
    env.update({
        "TORIRSSERVER_SAVES": str(saves), "SDL_VIDEODRIVER": "dummy",
        "TORIRS_SIM_CLICK_AT": clicks, "TORIRS_MAX_FRAMES": str(frames),
        "TORIRS_NET_DEBUG": "1", "TORIRS_CLICK_DEBUG": "1",
        "TORIRS_MINIMENU_DEBUG": "1", "TORIRS_ANIM_DEBUG": "1",
        "TORIRS_MODEL_FMT_DEBUG": "1",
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


def save_varp(path: Path, varp: str) -> int | None:
    text = path.read_text(encoding="utf-8")
    match = re.search(rf"(?m)^\s*{re.escape(varp)}\s*=\s*(-?\d+)\s*$", text)
    return int(match.group(1)) if match else None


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
        if not ok:
            errors.append(message)

    script_root = CONTENT / "server/scripts/torirs_extras/summoning/scripts"
    pet_script_path = script_root / "summoning_pet_clockwork_cat.rs2"
    core_script_path = script_root / "summoning_core.rs2"
    for path in (
        args.client,
        args.pair / "client" / "main_file_cache.dat2",
        args.pair / "server" / "main_file_cache.dat2",
        pet_script_path,
        core_script_path,
    ):
        expect(path.is_file(), f"missing required input {path}")
    if errors:
        return finish(checks, errors)
    # The pet's closure, as the world pins and packs it (rev-530 npc 3598,
    # obj 7771, models 34024/34040/34083, seqs 9158/9157, animset 2260,
    # framemap 2035).
    for ns, name, ident in (
        ("npc", "summoning_pet_clockwork_cat", NPC),
        ("obj", "summoning_pet_clockwork_cat_item", ITEM),
        ("seq", "summoning_pet_clockwork_cat_ready", READY),
        ("seq", "summoning_pet_clockwork_cat_walk", 25301),
    ):
        expect(world.pinned(CONTENT, ns).get(name) == ident, f"world {ns}.names does not pin {ident}={name}")
    for pack, ident, source in (
        ("7_models.pack", BODY, "model_34024"),
        ("7_models.pack", HEAD, "model_34040"),
        ("7_models.pack", 123002, "model_34083"),
        ("0_animations.pack", 25300, "animset_2260"),
        ("1_skeletons.pack", 11300, "framemap_2035"),
    ):
        expect(source in world.pack_rows(CONTENT, pack).get(ident, ""),
               f"world {pack} does not pack {source} at {ident}")
    script = "\n".join(
        path.read_text(encoding="utf-8") for path in (pet_script_path, core_script_path)
    )
    for token in (
        "[opheld5,summoning_pet_clockwork_cat_item]",
        "[opnpc1,summoning_pet_clockwork_cat]",
        "[opnpc5,summoning_pet_clockwork_cat]",
        "[proc,summoning_pet_clockwork_cat_release]",
        "[proc,summoning_pet_clockwork_cat_pickup]",
        "[proc,summoning_on_death]",
        "~summoning_pet_clockwork_cat_pickup(false);",
        "[proc,summoning_login]",
        "[proc,summoning_logout]",
    ):
        expect(token in script, f"pet lifecycle binding missing {token}")
    expect("varp_torirs_summoning_familiar_ticks" not in script[script.index("[proc,summoning_pet_clockwork_cat_release]"):script.index("[proc,summoning_pet_clear_state]")], "pet release reused familiar timer state")
    if errors:
        return finish(checks, errors)

    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="summoning_phase7d_") as root:
        saves = Path(root) / "saves"; saves.mkdir()
        # Provision only. The right-click Release row is then selected through
        # the normal inventory menu and canonical OPHELD5 path.
        release = run(args, saves, "220,582,230,1;270,582,260", 380,
                      "summoning_unlock;summoning_clockwork_cat")
        (OUT / "release.log").write_text(release)
        expect('"Release @lre@Clockwork cat"' in release, "real Release row was absent")
        expect("You release your Clockwork cat." in release, "real Release did not execute")
        expect(f"entity_sync: npc type replacement={NPC}" in release, "released pet did not reach the client")
        expect(f"model_fmt: id={BODY} " in release, "released pet body model was not loaded")
        expect(re.search(rf"seq_bind: element=\d+ seq={READY} .*kind=1", release) is not None, "released pet ready animation was not bound")
        guest = world.save_path(saves, args.manifest)
        expect(save_varp(guest, PET_ACTIVE) == 1 and save_varp(guest, PET_TYPE) == 1, "pet active/type state did not persist after release")

        relog = run(args, saves, "", 260)
        (OUT / "relog.log").write_text(relog)
        expect(f"entity_sync: npc type replacement={NPC}" in relog, "relog did not reconstruct the persisted pet")
        expect("You release your Clockwork cat." not in relog, "relog reconstructed pet by replaying release")

        # ::die queues [queue,player_death], the queue a fatal hit arms,
        # not a direct pet-state shortcut. A Clockwork cat runs off instead of
        # returning an item, preserving its independent pet lifecycle.
        death = run(args, saves, "", 420, "summoning_clockwork_cat_die")
        (OUT / "death.log").write_text(death)
        expect("Oh dear, you are dead!" in death, "death trigger did not run")
        expect("No familiar" in death, "death did not synchronize the cleared pet state to the sidebar")
        expect(
            save_varp(guest, PET_ACTIVE) in (None, 0) and save_varp(guest, PET_TYPE) in (None, 0),
            "death did not clear persisted pet state",
        )
    return finish(checks, errors)


def finish(checks: int, errors: list[str]) -> int:
    for error in errors:
        print(f"test_summoning_phase7d: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase7d: {checks} checks, {len(errors)} errors ({OUT})")
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
