#!/usr/bin/env python3
"""Headless acceptance for the Summoning stat slice.

The "flag" is the world: the torirs_extras pair carries Summoning, the torirs
pair (`make -C src torirsserver-servcache-torirs`) does not.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world


REPO_ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", type=Path, default=REPO_ROOT / "src" / "torirs")
    parser.add_argument("--pair", type=Path, default=world.DEFAULT_PAIR,
                        help="the torirs_extras pair (client/ and server/): Summoning on")
    parser.add_argument("--base-pair", type=Path,
                        default=REPO_ROOT / "build" / "servcache" / "torirs",
                        help="the torirs pair (client/ and server/): Summoning off")
    parser.add_argument("--manifest", type=Path, default=world.MANIFEST)
    parser.add_argument("--out", type=Path, default=REPO_ROOT / "build" / "summoning-phase1")
    args = parser.parse_args()

    errors: list[str] = []
    checked = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checked
        checked += 1
        if not condition:
            errors.append(message)

    for label, path in (
        ("client", args.client),
        ("pair client cache", args.pair / "client" / "main_file_cache.dat2"),
        ("pair server cache", args.pair / "server" / "main_file_cache.dat2"),
        ("base pair client cache", args.base_pair / "client" / "main_file_cache.dat2"),
        ("base pair server cache", args.base_pair / "server" / "main_file_cache.dat2"),
        ("manifest", args.manifest),
    ):
        expect(path.is_file(), f"missing {label}: {path}")
    if errors:
        for error in errors:
            print(f"test_summoning_phase1: error: {error}", file=sys.stderr)
        print(f"test_summoning_phase1: {checked} checks, {len(errors)} errors")
        return 1

    args.out.mkdir(parents=True, exist_ok=True)

    content = world.content()
    stats_source = (world.assets(content, "interfaces") / "stats.if").read_text(encoding="utf-8")
    # The world replaces staticons2,14 with the rev-530 wolf head.
    icon_path = world.assets(content, "sprites") / "staticons2_14/0.bmp"
    obelisk = world.pinned(content, "loc")["summoning_obelisk"]
    quest_charm = world.pinned(content, "obj")["summoning_wolf_whistle_gold_charm"]
    # summoning_stats_init's group in the world's clientscripts pack.
    stats_init_id = {name: ident for ident, name
                     in world.pack_rows(content, "12_clientscripts.pack").items()}["summoning_stats_init"]
    icon_meta = icon_path.with_name("pack.meta").read_text(encoding="utf-8")
    expect(
        "[sailing]\nif3=yes\ntype=0\nx=127\ny=211" in stats_source,
        "source: Sailing moved out of its native grid cell",
    )
    expect(
        "[total]\nif3=yes\ntype=0\nx=64\ny=241\nwidth=126\nheight=30"
        in stats_source,
        "source: Total level is not a two-cell box on the scrollable ninth row",
    )
    expect(
        "[summoning_stats_cell]\nif3=yes\ntype=0\nx=1\ny=241\nwidth=62\nheight=30"
        in stats_source,
        "source: Summoning is not the first cell on the scrollable ninth row",
    )
    world_scripts = world.assets(content, "scripts")
    stats_script = (world_scripts / "summoning_stats_init.cs2").read_text(encoding="utf-8")
    # The native skills keep the tree's own clientscript 393.
    native_stats_script = (content / "scripts/stats_init.cs2").read_text(encoding="utf-8")
    expect(
        "if_setscrollsize(190, 271, $viewport7);" in stats_script
        and "if_setscrollpos(0, 0, $viewport7);" in stats_script,
        "source: Summoning stats clientscript does not create a scrollable viewport",
    )
    expect(
        'if_setonscrollwheel("summoning_stats_scroll($viewport7, event_mousey)", $viewport7);'
        in stats_script
        and (world_scripts / "summoning_stats_scroll.cs2").is_file(),
        "source: Summoning stats viewport has no IF3 wheel handler",
    )
    expect(
        f"onload=i:{stats_init_id},i:-2147483645,i:20971553,i:25,i:2" in stats_source,
        "source: Summoning does not use the rev-530 wolf-head x nudge",
    )
    summoning_cell = stats_source.split("[summoning_stats_cell]", 1)[1]
    expect(
        "clickmask=6" in summoning_cell
        and "op1=*" in summoning_cell
        and "op2=*" in summoning_cell,
        "source: Summoning stats cell is not clickable",
    )
    expect(
        "cc_setposition(calc(3 + $int3), 0, ^setpos_abs_left, ^setpos_abs_top);"
        in stats_script
        and re.search(r"^cc_setposition\(calc\(3 \+ \$\w*int3\), 4, \^setpos_abs_left, "
                      r"\^setpos_abs_top\);", native_stats_script, re.M) is not None,
        "source: Summoning/native skill icon offsets are not independently aligned",
    )
    expect(
        "cc_setposition(32, 4, ^setpos_abs_left, ^setpos_abs_top);" in stats_script
        and "cc_setposition(32, 4, ^setpos_abs_left, ^setpos_abs_top);"
        in native_stats_script,
        "source: skill levels are shifted above their native vertical position",
    )
    expect(
        "if_setsize(126, 30, ^setsize_abs, ^setsize_abs, stats:25);"
        in stats_script,
        "source: Total XP box is not a full-height ninth-row panel",
    )
    expect(
        "[com_26]\nif3=yes\ntype=5\nx=36\nwidth=36\nheight=36"
        in stats_source
        and "[com_27]\nif3=yes\ntype=5\nx=72\nwidth=36\nheight=36"
        in stats_source
        and "graphic=20025" in stats_source
        and "graphic=20023" in stats_source
        and "graphic=20024" in stats_source,
        "source: Total XP panel does not use the original extended border sprites",
    )
    expect(
        stats_source.count("graphic=20025\nhidden=yes") == 2,
        "source: unused Total XP middle strips can protrude behind the border caps",
    )
    expect(
        'if_setop(2, "View <col=ff981f><$string0></col> guide", $component0);'
        in stats_script
        and 'if_setop(1, "Toggle <col=ff981f><$string0></col> XP", $component0);'
        in stats_script
        and 'if_setop(1, "View <col=ff981f><$string0></col> guide", $component0);'
        in stats_script,
        "source: Summoning clientscript does not install click operations",
    )
    expect(
        'if_setonvartransmit("summoning_stats_init($component0, $int1, $int2, $int3)'
        in stats_script,
        "source: Summoning can regain native click operations after a var transmit",
    )
    expect(
        "sprite0=25,25,22,23,0,2" in icon_meta,
        "source: Summoning icon canvas metadata is not the rev-530 sprite",
    )
    expect(
        hashlib.sha256(icon_path.read_bytes()).hexdigest()
        == "89726834d13ce73b8fff38eb34567ed2e52c7757b2d8405577e801979e4178cd",
        "source: Summoning icon pixels are not rev-530 sprite pack 222",
    )

    def run(
        name: str,
        pair_dir: Path,
        saves: Path,
        cheat: str | None = None,
        sim_oploc: str | None = None,
        sim_wheel: str | None = None,
    ) -> str:
        bmp = args.out / f"{name}.bmp"
        log_path = args.out / f"{name}.log"
        # A tutorial graduate, so the run logs in to the game.
        world.seed_save(saves, args.manifest)
        env = world.client_env(pair_dir, content)
        env.update(
            {
                "TORIRSSERVER_SAVES": str(saves),
                "SDL_VIDEODRIVER": "dummy",
                "TORIRS_MAX_FRAMES": "430",
                "TORIRS_EXIT_BMP": str(bmp),
                "TORIRS_DUMP_TREE_EXIT": "1",
                # The Stats tab of the manifest's 807-wide frame: its
                # panel's text is only current once the panel is shown.
                "TORIRS_SIM_CLICK_AT": "200,577,186",
            }
        )
        if cheat is not None:
            env["TORIRS_NET_CHEAT"] = cheat
        else:
            env.pop("TORIRS_NET_CHEAT", None)
        if sim_oploc is not None:
            env["TORIRS_SIM_OPLOC"] = sim_oploc
        else:
            env.pop("TORIRS_SIM_OPLOC", None)
        if sim_wheel is not None:
            env["TORIRS_SIM_WHEEL"] = sim_wheel
            env["TORIRS_TRACE_DRAG"] = "1"
        else:
            env.pop("TORIRS_SIM_WHEEL", None)
            env.pop("TORIRS_TRACE_DRAG", None)
        # A run with no cheat of its own must not send the manifest's
        # (setlevel prayer 99; setlevel summoning 99) either.
        if pair_dir == args.base_pair:
            manifest = world.no_cheat_manifest(args.manifest, as_world="torirs")
        else:
            manifest = args.manifest if cheat is not None else world.no_cheat_manifest(args.manifest)
        command = [
            str(args.client),
            str(pair_dir.resolve() / "client"),
            "--manifest",
            str(manifest),
            "--soft3d",
        ]
        result = subprocess.run(
            command,
            cwd=REPO_ROOT,
            env=env,
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=180,
            check=False,
        )
        log_path.write_text(result.stdout, encoding="utf-8")
        expect(result.returncode == 0, f"{name}: client exited {result.returncode}")
        expect(bmp.is_file() and bmp.stat().st_size > 54, f"{name}: no non-empty BMP")
        expect("SKIP" not in result.stdout, f"{name}: headless run reported SKIP")
        return result.stdout

    with tempfile.TemporaryDirectory(prefix="summoning_phase1_") as temporary:
        root = Path(temporary)
        locked = run("account_locked", args.pair, Path(tempfile.mkdtemp(dir=root)))
        wolf_saves = Path(tempfile.mkdtemp(dir=root))
        wolf_complete = run(
            "wolf_whistle_complete",
            args.pair,
            wolf_saves,
            # ::tele takes one word: the coord literal of 3224,3220.
            "tele 0_50_50_24_20",
            f"180,3,3224,3220,{obelisk}",
        )
        wolf_relog = run("wolf_whistle_relog", args.pair, wolf_saves)
        level1 = run(
            "flag_on_level1",
            args.pair,
            Path(tempfile.mkdtemp(dir=root)),
            "summoning_unlock",
            sim_wheel="300,642,300,-1,1",
        )
        persistent_saves = Path(tempfile.mkdtemp(dir=root))
        level20 = run(
            "flag_on_level20",
            args.pair,
            persistent_saves,
            "summoning_unlock;setlevel summoning 20",
        )
        persisted = run("flag_on_persisted", args.pair, persistent_saves)
        flagoff = run("flag_off", args.base_pair, Path(tempfile.mkdtemp(dir=root)))

        expect('text="Total level: 33"' in locked, "account_locked: total still includes Summoning")
        wolf_save = world.save_path(wolf_saves, args.manifest).read_text(encoding="utf-8")
        expect(
            "Congratulations! You have completed Wolf Whistle!" in wolf_complete,
            "Wolf Whistle obelisk interaction did not announce itself in the real client",
        )
        expect(
            f"sim_oploc: op=3 tile=3224,3220 loc={obelisk}" in wolf_complete
            and "summoning_wolf_whistle_complete' -> debugproc" not in wolf_complete,
            "Wolf Whistle did not traverse the ordinary client OPLOC3 path",
        )
        # `<stat> = <boosted> <xp_tenths>`: Summoning's boosted slot is its
        # points pool, which a level-up leaves where it stands
        # (ToriRSServer_CombatAddXp), so 276 XP is level 4 with 1 point.
        expect(
            "24 = 1 2760" in wolf_save,
            "Wolf Whistle completion did not grant the source's 276 Summoning XP",
        )
        expect(
            # The save names its objs.
            "summoning_wolf_whistle_gold_charm 275" in wolf_save
            and quest_charm is not None,
            "Wolf Whistle completion did not persist 275 quest-copy gold charms",
        )
        expect("320<<16|34" in wolf_complete, "Wolf Whistle completion did not unlock the skill tab")
        expect("320<<16|34" in wolf_relog, "Wolf Whistle unlock did not survive relog")
        expect("320<<16|34" in level1, "flag_on_level1: Summoning cell is absent")
        expect(
            "12000<<16|0" in level1
            and 'text="Summoning points: 1/1"' in level1
            and "if-opensub: target" not in level1,
            "flag_on_level1: familiar sidebar did not mount into the live gameframe",
        )
        # Row nine's cell is at y=241 like the Total box beside it (whose text
        # draws at 448, two below its top), and the icon sits at the cell's
        # y=0 (asserted on the source above): 446.
        expect(
            "dynamic graphic=229 abs=555,446 25x25 hidden=0" in level1,
            "flag_on_level1: wolf-head sprite is not rendered in row nine",
        )
        expect(
            "static font=494 color=0xffff00 text=\"Total level: 34\" abs=615,448 126x29"
            in level1,
            "flag_on_level1: two-cell Total level box does not render beside Summoning",
        )
        expect(
            "setscrollpos id=20971520 req_sy=10 max_y=10 applied_sy=10 "
            "scroll_h=271 abs_h=261" in level1,
            "flag_on_level1: mouse wheel did not scroll the Summoning stats viewport",
        )
        expect('text="Total level: 34"' in level1, "flag_on_level1: total is not 34")
        expect(
            "cheat 'setlevel summoning 20' -> debugproc not found" in level20
            and "Set stat 24 to 20." in level20,
            "flag_on_level20: named setlevel did not resolve to stat 24",
        )
        expect("320<<16|34" in level20, "flag_on_level20: Summoning cell is absent")
        expect('text="Total level: 53"' in level20, "flag_on_level20: total is not 53")
        expect('text="20"' in level20, "flag_on_level20: level 20 text is absent")
        save_text = world.save_path(persistent_saves, args.manifest).read_text(encoding="utf-8")
        expect("24 = 20 44700" in save_text, "save: stat 24 level/XP did not persist")
        expect("320<<16|34" in persisted, "flag_on_persisted: Summoning cell is absent")
        expect('text="Total level: 53"' in persisted, "flag_on_persisted: total is not 53")
        expect('text="20"' in persisted, "flag_on_persisted: level 20 text is absent")
        expect('text="Total level: 33"' not in persisted, "relog: account unlock did not persist")
        expect("320<<16|34" not in flagoff, "flag_off: Summoning cell leaked")
        expect('text="Total level: 33"' in flagoff, "flag_off: total is not 33")

    for error in errors:
        print(f"test_summoning_phase1: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase1: {checked} checks, {len(errors)} errors")
    print(f"test_summoning_phase1: seven BMPs and logs in {args.out}")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
