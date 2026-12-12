#!/usr/bin/env python3
"""Real-client acceptance for the runtime Summoning obelisk and Renew-points."""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world


REPO = Path(__file__).resolve().parents[1]

# Where the Obelisk (0_50_50_24_20) draws, standing on world.HOME in the
# manifest's 807-wide frame, and its menu's second row, Renew-points.
OBELISK_XY = (505, 195)
RENEW_ROW_XY = (505, 225)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", type=Path, default=REPO / "src/torirs")
    parser.add_argument("--pair", type=Path, default=world.DEFAULT_PAIR,
                        help="the torirs_extras pair (client/ and server/)")
    parser.add_argument("--manifest", type=Path, default=world.MANIFEST)
    parser.add_argument("--out", type=Path, default=REPO / "build/summoning-phase4e")
    args = parser.parse_args()

    errors: list[str] = []
    checked = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checked
        checked += 1
        if not condition:
            errors.append(message)

    for label, path in (
        ("embedded client", args.client),
        ("pair client cache", args.pair / "client" / "main_file_cache.dat2"),
        ("pair server cache", args.pair / "server" / "main_file_cache.dat2"),
        ("manifest", args.manifest),
    ):
        expect(path.is_file() and path.stat().st_size > 0, f"missing {label}: {path}")

    wire = (REPO / "src/torirsserver/wire/osrs239/osrs239_wire.c").read_text(encoding="utf-8")
    expect(
        "case PKT_NAME_LOC_ADD_CHANGE:" in wire and "rsprot_p2_21_add128(buf, id);" in wire,
        "rev239 LOC_ADD_CHANGE no longer writes the loc config as an exact 16-bit p2Alt3",
    )
    bridge = (REPO / "src/torirsserver/torirs_server_encode.c").read_text(encoding="utf-8")
    expect(
        "subject->masks & TORIRSSERVER_PMASK_SPOTANIM" in bridge
        and "ext.has_spotanim = 1" in bridge
        and "ext.spotanims[i].id = subject->spotanims[i].id" in bridge,
        "rev239 player-info bridge does not forward SPOTANIM_PL",
    )
    script = (
        REPO
        / "OSRS-Content/osrs-content/server/scripts/torirs_extras/summoning"
        / "scripts/summoning_points.rs2"
    ).read_text(encoding="utf-8")
    expect("[oploc2,summoning_obelisk]" in script, "Renew-points is not bound to loc op2")
    expect(
        "spotanim_pl(summoning_renew_points_gfx, 0, 0);" in script,
        "Renew-points does not request its imported graphic",
    )

    # The world's pins: the Obelisk loc, and the Renew spotanim/sequence chain.
    root = world.content()
    obelisk = world.pinned(root, "loc")["summoning_obelisk"]
    spotanims = world.pinned(root, "spotanim")
    seqs = world.pinned(root, "seq")
    renew_gfx = spotanims["summoning_renew_points_gfx"]
    renew_anim = seqs["summoning_renew_points_anim"]

    if errors:
        return finish(errors, checked, args.out)

    args.out.mkdir(parents=True, exist_ok=True)
    bmp = (args.out / "renew-points.bmp").resolve()
    with tempfile.TemporaryDirectory(prefix="summoning_phase4e_saves_") as saves:
        world.seed_save(saves, args.manifest, at=world.HOME)
        env = world.client_env(args.pair, world.content())
        env.update(
            {
                "TORIRSSERVER_SAVES": saves,
                "TORIRSSERVER_EXT_DEBUG": "1",
                "SDL_VIDEODRIVER": "dummy",
                "TORIRS_MAX_FRAMES": "390",
                "TORIRS_NET_CHEAT": "summoning_unlock;summoning_demo;drain summoning 1 0",
                # Right-click the projected imported obelisk, then choose its
                # real second menu entry. These are ordinary input events, not
                # a direct server-script or component-hook dispatch.
                "TORIRS_SIM_CLICK_AT": f"240,{OBELISK_XY[0]},{OBELISK_XY[1]},1;270,{RENEW_ROW_XY[0]},{RENEW_ROW_XY[1]}",
                "TORIRS_CLICK_DEBUG": "1",
                "TORIRS_NET_DEBUG": "1",
                "TORIRS_ANIM_DEBUG": "1",
                "TORIRS_PICK_DEBUG": "all",
                "TORIRS_WORLD_PICK_DEBUG": "1",
                "TORIRS_LOC_CFG": str(obelisk),
                "TORIRS_EMIT_LOC": str(obelisk),
                "TORIRS_EXIT_BMP": str(bmp),
            }
        )
        result = subprocess.run(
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
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=90,
            check=False,
        )

    (args.out / "renew-points.log").write_text(result.stdout, encoding="utf-8")
    expect(result.returncode == 0, f"client exited {result.returncode}")
    expect("SKIP" not in result.stdout, "client reported SKIP")
    expect("CS2VM2: abort" not in result.stdout, "clientscript aborted")
    expect(
        f"loc_cfg {obelisk}: name='Obelisk' size=2x2 seq={seqs['summoning_seq_8510']}"
        in result.stdout,
        "client did not decode the imported Obelisk config",
    )
    expect("group 0: shape=-1 models(1): 100005" in result.stdout,
           "Obelisk did not resolve imported model 100005")
    expect(f"emit_loc {obelisk}" in result.stdout, "Obelisk never reached the scene draw list")
    expect(f"loc={obelisk} size=2x2" in result.stdout,
           "real mouse picking did not hit the runtime Obelisk")
    expect(f"sim_click_at: frame=240 move {OBELISK_XY[0]},{OBELISK_XY[1]} right=1" in result.stdout,
           "real right-click was not injected")
    expect(f"sim_click_at: frame=270 move {RENEW_ROW_XY[0]},{RENEW_ROW_XY[1]} right=0" in result.stdout,
           "real Renew-points menu click was not injected")
    expect("Summoning points: 0/1" in result.stdout, "test never established drained points")
    expect("Summoning points: 1/1" in result.stdout, "Renew-points did not restore the stat")
    expect("message_game: You renew your summoning points." in result.stdout,
           "loc op2 did not execute Renew-points")
    expect(f"spotanim={renew_gfx}/0" in result.stdout and f"seq={renew_anim}/0" in result.stdout,
           "server did not place both Renew masks in one rev239 player update")
    expect(f"player_info: spotanim idx=0 slot=0 id={renew_gfx} height=0 delay=0" in result.stdout,
           f"client did not decode Renew spotanim {renew_gfx}")
    expect(f"player_info: sequence idx=0 id={renew_anim} delay=0" in result.stdout,
           f"client did not decode Renew animation {renew_anim}")
    expect(f"entity_spotanim: combine id={renew_gfx} " in result.stdout
           and f"seq={seqs['summoning_seq_7662']} frame=0" in result.stdout,
           "client did not load and combine the imported Renew model/sequence chain")
    expect(bmp.is_file() and bmp.stat().st_size > 54, "active-effect framebuffer is absent")
    if bmp.is_file() and bmp.stat().st_size > 54:
        expect(
            green_effect_pixels(bmp, 0, 0, 530, 335) >= 100,
            "Renew graphic is absent from the player-area framebuffer",
        )

    return finish(errors, checked, args.out)


def green_effect_pixels(path: Path, x0: int, y0: int, x1: int, y1: int) -> int:
    data = path.read_bytes()
    offset = struct.unpack_from("<I", data, 10)[0]
    width = struct.unpack_from("<i", data, 18)[0]
    height = struct.unpack_from("<i", data, 22)[0]
    bits = struct.unpack_from("<H", data, 28)[0]
    if width <= 0 or height <= 0 or bits != 32:
        return 0
    stride = width * 4
    count = 0
    for y in range(max(0, y0), min(height, y1)):
        row = offset + (height - 1 - y) * stride
        for x in range(max(0, x0), min(width, x1)):
            blue, green, red, _ = data[row + x * 4 : row + x * 4 + 4]
            # The Renew streak's light green (about 103,149,60). Lit grass
            # (96,128,48), green trousers and the Obelisk's teal veins all
            # fail it: a refused Renew at the same Obelisk scores 0 over the
            # whole viewport, the granted one about 200.
            if green >= 120 and green >= red + 30 and blue >= 40 and green >= blue + 50:
                count += 1
    return count


def finish(errors: list[str], checked: int, out: Path) -> int:
    for error in errors:
        print(f"test_summoning_phase4e: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase4e: {checked} checks, {len(errors)} errors ({out})")
    if checked == 0:
        return 1
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
