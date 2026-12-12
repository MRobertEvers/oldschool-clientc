#!/usr/bin/env python3
"""Real-client acceptance for Summoning access inside Worn Equipment."""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import torirs_extras_world as world


REPO = Path(__file__).resolve().parents[1]
WOLF_ICON_SHA256 = "89726834d13ce73b8fff38eb34567ed2e52c7757b2d8405577e801979e4178cd"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", type=Path, default=REPO / "src/torirs")
    parser.add_argument("--pair", type=Path, default=world.DEFAULT_PAIR,
                        help="the torirs_extras pair (client/ and server/)")
    parser.add_argument("--manifest", type=Path, default=world.MANIFEST)
    parser.add_argument("--out", type=Path, default=REPO / "build/summoning-phase4d")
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
        ("manifest", args.manifest),
    ):
        expect(path.is_file() and path.stat().st_size > 0, f"missing {label}: {path}")
    # The world replaces the Stats tab's staticons2,14 with the wolf head
    # (sprites/torirs_extras/staticons2_14), where the lane carried it as its
    # own summoning_staticon group.
    icon = world.assets(world.content(), "sprites") / "staticons2_14/0.bmp"
    expect(
        icon.is_file() and hashlib.sha256(icon.read_bytes()).hexdigest() == WOLF_ICON_SHA256,
        "sidebar icon pixels are not the exact rev-530 sprite-222 wolf head",
    )
    if errors:
        return finish(errors, checked, args.out)

    args.out.mkdir(parents=True, exist_ok=True)

    cases = (
        {
            "label": "equipment",
            # Open Worn Equipment, then its top-left View familiar button
            # (wornitems.if summoning_entry, 387:31).
            "click": "220,677,185;280,576,228",
            "target": "0x183001f",
            "bounds": "12000",
        },
    )

    for case in cases:
        label = str(case["label"])
        with tempfile.TemporaryDirectory(prefix=f"summoning_phase4d_{label}_saves_") as saves:
            env = base_env(args, saves)
            env.update(
                {
                    "TORIRS_MAX_FRAMES": "430",
                    "TORIRS_SIM_CLICK_AT": str(case["click"]),
                    "TORIRS_CLICK_DEBUG": "1",
                    "TORIRS_DUMP_BOUNDS": str(case["bounds"]),
                    "TORIRS_DUMP_EMIT_EXIT": "12000",
                    "TORIRS_NPC_HEAD_DEBUG": "1",
                    "TORIRS_DUMP_COM": str((12000 << 16) | 13),
                    "TORIRS_NET_DEBUG": "1",
                    "TORIRS_EXIT_BMP": str((args.out / f"{label}.bmp").resolve()),
                }
            )
            result = run_client(args, env)
        log_path = args.out / f"{label}.log"
        log_path.write_text(result.stdout, encoding="utf-8")
        bmp = args.out / f"{label}.bmp"

        expect(result.returncode == 0, f"{label}: client exited {result.returncode}")
        expect(bmp.is_file() and bmp.stat().st_size > 54, f"{label}: no framebuffer")
        expect("SKIP" not in result.stdout, f"{label}: client reported SKIP")
        expect("CS2VM2: abort" not in result.stdout, f"{label}: clientscript aborted")
        expect(
            f"clickdbg: send op1 target={case['target']} sub=-1 state=2" in result.stdout,
            f"{label}: familiar button did not send its real IF_BUTTON1 packet",
        )
        expect(
            "clickdbg: send op1 target=0xa1003f sub=-1 state=2" in result.stdout,
            f"{label}: Worn Equipment tab did not open",
        )
        expect(
            "if-opensub: iface=12000 target=0x01830000 (387<<16|0) type=1"
            in result.stdout,
            f"{label}: familiar view was not mounted inside wornitems:universe",
        )
        expect(
            "BOUNDS com=0x2ee00000 (12000|0)" in result.stdout
            and "190x261" in bounds_line(result.stdout, "(12000|0)"),
            f"{label}: familiar panel is not the source-style 190x261 layout",
        )
        expect(
            "target=0x00a10063" not in result.stdout
            and "target=0x02240060" not in result.stdout
            and "target=0x00a40062" not in result.stdout,
            f"{label}: legacy top-level Summoning overlay was mounted",
        )
        expect(
            "EMIT_EXIT" in result.stdout and "(12000|13)" in result.stdout,
            f"{label}: familiar model did not reach the final draw list",
        )
        model_emit = next(
            (line for line in result.stdout.splitlines()
             if "EMIT_EXIT" in line and "(12000|13)" in line),
            "",
        )
        # kind=6 is UITREE_EMIT_MODEL (ui/uitree_emit.h). The widget is an
        # if_setnpchead of the familiar (summoning_tab.rs2), so its model is the
        # composited head id: UITREE_SCENE_NPC_HEAD_BASE | the npc's id.
        wolf_head = 0x50000000 | world.ids(world.content(), "npc")["summoning_spirit_wolf"]
        expect(
            "kind=6" in model_emit and f"model={wolf_head} " in model_emit,
            f"{label}: familiar widget did not emit the Spirit wolf body "
            f"(got {model_emit or 'no model command'})",
        )
        expect(
            "Summoning points: 0/1" in result.stdout,
            f"{label}: live Summoning point count did not render",
        )
        expect("graphic=20016" in bounds_line(result.stdout, "(12000|28)"),
               f"{label}: Call icon did not reach the draw list")
        expect("graphic=20017" in bounds_line(result.stdout, "(12000|30)"),
               f"{label}: Dismiss icon did not reach the draw list")
        expect(
            "message_game: You summon a Spirit wolf." in result.stdout,
            f"{label}: setup did not summon the familiar",
        )
    with tempfile.TemporaryDirectory(prefix="summoning_phase4d_buttons_saves_") as saves:
        env = base_env(args, saves)
        env.update(
            {
                "TORIRS_MAX_FRAMES": "460",
                "TORIRS_SIM_CLICK_AT": "190,677,185;250,576,228;320,591,440;390,644,440",
                "TORIRS_CLICK_DEBUG": "1",
                "TORIRS_DUMP_BOUNDS": "12000",
                "TORIRS_EXIT_BMP": str((args.out / "buttons.bmp").resolve()),
            }
        )
        result = run_client(args, env)
    (args.out / "buttons.log").write_text(result.stdout, encoding="utf-8")
    expect(result.returncode == 0, f"buttons: client exited {result.returncode}")
    expect("clickdbg: send op1 target=0x2ee0001b sub=-1 state=2" in result.stdout,
           "Call button did not send IF_BUTTON1")
    expect("message_game: You call your familiar." in result.stdout,
           "Call button did not execute familiar logic")
    expect("clickdbg: send op1 target=0x2ee0001d sub=-1 state=2" in result.stdout,
           "Dismiss button did not send IF_BUTTON1")
    expect("message_game: You dismiss your familiar." in result.stdout,
           "Dismiss button did not execute familiar logic")
    expect("hidden=1" in bounds_line(result.stdout, "(12000|13)"),
           "Dismiss did not hide the familiar model")

    return finish(errors, checked, args.out)


def base_env(args: argparse.Namespace, saves: str) -> dict[str, str]:
    world.seed_save(saves, args.manifest)
    env = world.client_env(args.pair, world.content())
    env.update(
        {
            "TORIRSSERVER_SAVES": saves,
            "TORIRS_NET_CHEAT": "summoning_unlock;summoning_demo",
            "SDL_VIDEODRIVER": "dummy",
        }
    )
    return env


def run_client(args: argparse.Namespace, env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(args.client), str(args.pair.resolve() / "client"), "--manifest", str(args.manifest), "--soft3d"],
        cwd=REPO,
        env=env,
        text=True,
        encoding="utf-8",
        errors="replace",
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=180,
        check=False,
    )


def bounds_line(log: str, marker: str) -> str:
    return next((line for line in log.splitlines() if line.startswith("BOUNDS ") and marker in line), "")


def emitted_rect(log: str, component: int) -> tuple[int, int, int, int] | None:
    pattern = re.compile(
        rf"EMIT_EXIT.*\(12000\|{component}\).* x=(\d+) y=(\d+) w=(\d+) h=(\d+)"
    )
    matches = [pattern.search(line) for line in log.splitlines()]
    match = next((item for item in reversed(matches) if item is not None), None)
    return tuple(map(int, match.groups())) if match else None


def bmp_orange_count(path: Path, rect: tuple[int, int, int, int]) -> int:
    """Count visible Summoning-gold pixels in the central area of a 32-bit BMP."""
    data = path.read_bytes()
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    bits = struct.unpack_from("<H", data, 28)[0]
    if bits != 32 or width <= 0 or height == 0:
        return 0
    top_down = height < 0
    height = abs(height)
    x, y, w, h = rect
    count = 0
    for py in range(max(0, y + 3), min(height, y + h - 3)):
        row = py if top_down else height - 1 - py
        for px in range(max(0, x + 8), min(width, x + w - 8)):
            pos = offset + (row * width + px) * 4
            blue, green, red = data[pos : pos + 3]
            if red >= 170 and 65 <= green <= 210 and blue <= 100 and red >= green + 35:
                count += 1
    return count


def finish(errors: list[str], checked: int, out: Path) -> int:
    for error in errors:
        print(f"test_summoning_phase4d: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase4d: {checked} checks, {len(errors)} errors")
    print(f"test_summoning_phase4d: framebuffers and logs in {out}")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
