#!/usr/bin/env python3
"""Hermetic structural checks for the torirs_extras world's RS2012 QBD interfaces.

The world's interface, sprite and clientscript rows are its own index packs
(configs/torirs_extras/{3_interfaces,8_sprites,12_clientscripts}.pack); the
assets are under interfaces/, sprites/ and clientscripts/torirs_extras/.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import name_ids  # noqa: E402
import torirs_extras_world as world  # noqa: E402


# The two rev-727 interfaces the port brought (tools/port_rs2012_qbd_ui.py).
INTERFACES = {
    1284: "rs2012_qbd_coffer",
    1285: "rs2012_qbd_hud",
}
SPRITE_SOURCES = (
    7920,
    7921,
    7922,
    8278,
    *range(8384, 8399),
    8444,
    8445,
    8446,
    *range(10959, 10969),
)
SPRITE_BASE = 13000
COMPONENT_NAMES = {
    1284: {
        5: "frame",
        7: "contents",
        8: "bank_all",
        # These follow the visible children in the 727 archive: component 9
        # owns the "Abandon all" label and component 10 owns "Take all".
        # The original generic op strings were all "Bank-all", so deriving
        # the names from those strings silently swaps two destructive actions.
        9: "abandon_all",
        10: "take_all",
        29: "close",
    },
    1285: {
        0: "root",
        5: "green_bar",
        8: "artefact_1_dormant",
        9: "artefact_2_dormant",
        10: "artefact_3_dormant",
        11: "artefact_4_dormant",
        12: "artefact_1_active",
        13: "artefact_2_active",
        14: "artefact_3_active",
        15: "artefact_4_active",
        16: "artefact_1_restored",
        17: "artefact_2_restored",
        18: "artefact_3_restored",
        19: "artefact_4_restored",
        25: "damage_bar",
        26: "damage_left",
        27: "damage_fill",
        28: "damage_right",
        29: "status",
        33: "time_overlay",
        34: "time_fill",
    },
}


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def parse_rows(path: Path) -> dict[int, str]:
    """`id=name` rows (a tree index pack, a .compack): the first word after `=`."""
    result: dict[int, str] = {}
    for raw in path.read_text().splitlines():
        line = raw.split("//", 1)[0].split("#", 1)[0].split(";", 1)[0].strip()
        if not line or "=" not in line:
            continue
        ident, name = line.split("=", 1)
        result[int(ident)] = name.split()[0]
    return result


def component_blocks(text: str) -> dict[str, str]:
    matches = list(re.finditer(r"(?ms)^\[([^]]+)]\n.*?(?=^\[|\Z)", text))
    return {match.group(1): match.group(0) for match in matches}


def field_values(text: str, field: str) -> list[int]:
    return [
        int(value)
        for value in re.findall(rf"(?m)^{re.escape(field)}=(-?\d+)\s*$", text)
    ]


def main() -> int:
    tree = world.content()
    interface_pack = world.pack_rows(tree, "3_interfaces.pack")
    interface_files = world.pack_files(tree, "3_interfaces.pack")
    sprite_pack = world.pack_rows(tree, "8_sprites.pack")
    sprite_files = world.pack_files(tree, "8_sprites.pack")
    clientscript_pack = world.pack_rows(tree, "12_clientscripts.pack")
    tree_pack = Path(name_ids.tree_pack(str(tree)))
    base_interfaces = parse_rows(tree_pack / "3_interfaces.pack")
    base_sprites = parse_rows(tree_pack / "8_sprites.pack")

    hud_scripts = {ident: name for ident, name in clientscript_pack.items()
                   if name.startswith("rs2012_")}
    require(
        hud_scripts == {
            13000: "rs2012_qbd_hud_pool",
            13001: "rs2012_qbd_hud_pool_fade",
        },
        f"native QBD HUD clientscript allocation drifted: {hud_scripts}",
    )
    for name in hud_scripts.values():
        script = world.assets(tree, "scripts") / f"{name}.cs2"
        require(script.is_file() and not script.is_symlink(), f"HUD clientscript {name} is missing")

    for ident, name in INTERFACES.items():
        require(interface_pack.get(ident) == name, f"missing interface {ident}={name}")
        require(interface_files.get(ident) == f"{world.WORLD}/{name}",
                f"interface {ident} is not the world's file")
        require(ident not in base_interfaces, f"interface {ident} collides with the tree's cache")

    expected_sprite_ids = set(range(SPRITE_BASE, SPRITE_BASE + len(SPRITE_SOURCES)))
    require(not (expected_sprite_ids & set(base_sprites)), "QBD sprite range collides with the tree's cache")
    for index, source in enumerate(SPRITE_SOURCES):
        destination = SPRITE_BASE + index
        name = f"rs2012_qbd_sprite_{source}"
        require(sprite_pack.get(destination) == name, f"bad sprite row {destination}")
        require(sprite_files.get(destination) == f"{world.WORLD}/{name}",
                f"sprite {destination} is not the world's file")
        directory = world.assets(tree, "sprites") / name
        require(directory.is_dir() and not directory.is_symlink(), f"missing sprite {source}")
        files = list(directory.iterdir())
        require(all(path.is_file() and not path.is_symlink() for path in files), f"unsafe sprite {source}")
        require((directory / "pack.meta").is_file(), f"sprite {source} lacks metadata")
        require(any(path.suffix == ".bmp" for path in files), f"sprite {source} lacks frames")

    interfaces = world.assets(tree, "interfaces")
    expected_counts = {1284: 47, 1285: 35}
    for ident, name in INTERFACES.items():
        source = interfaces / f"{name}.if"
        compack = interfaces / f"{name}.compack"
        require(source.is_file() and compack.is_file(), f"interface {ident} is incomplete")
        text = source.read_text()
        names = parse_rows(compack)
        expected_names = {
            component: COMPONENT_NAMES.get(ident, {}).get(component, f"com_{component}")
            for component in range(expected_counts[ident])
        }
        require(names == expected_names, f"interface {ident} component names drifted")
        require(set(component_blocks(text)) == set(names.values()), f"interface {ident} blocks drifted")
        require(not re.search(r"(?m)^on[a-z0-9_]*=", text), f"interface {ident} retained RS727 hooks")
        require(set(field_values(text, "graphic")) <= expected_sprite_ids, f"interface {ident} has a foreign sprite")
        for layer in field_values(text, "layer"):
            require(layer >> 16 == ident, f"interface {ident} has a foreign layer {layer}")

    coffer = (interfaces / "rs2012_qbd_coffer.if").read_text()
    coffer_blocks = component_blocks(coffer)
    require("op1=Bank-all" in coffer_blocks["bank_all"], "bank-all binding drifted")
    require("op1=Abandon-all" in coffer_blocks["abandon_all"], "abandon-all binding drifted")
    require("op1=Take-all" in coffer_blocks["take_all"], "take-all binding drifted")
    # The visible labels are separate children in the authentic archive.  Pin
    # these alongside the named click parents so destructive actions cannot be
    # silently swapped again.
    require("text=Abandon all" in coffer_blocks["com_42"], "visible abandon label drifted")
    require("text=Take all" in coffer_blocks["com_46"], "visible take label drifted")
    require(set(field_values(coffer, "font")) == {495}, "coffer font is not p12_full")

    hud = (interfaces / "rs2012_qbd_hud.if").read_text()
    hud_blocks = component_blocks(hud)
    # Source component 0 is a full-screen, no-click-through sentinel. It has no
    # children; unhiding it would intercept every arena click while adding no
    # visible HUD content. The rootless status/time components render on their
    # own, exactly as in the source interface.
    require("hidden=yes" in hud_blocks["root"], "HUD root must remain hidden")
    require("hidden=yes" in hud_blocks["time_overlay"], "time-stop overlay starts visible")
    require("hidden=yes" in hud_blocks["damage_bar"], "damage-flash bar starts visible")
    # Source model 70127 and sequence 9390, at the world's ids.
    models = {name: ident for ident, name in world.pack_rows(tree, "7_models.pack").items()}
    seqs = world.pinned(tree, "seq")
    require(field_values(hud, "model") == [models["rs2012_model_70127"]], "HUD model mapping drifted")
    require(field_values(hud, "modelanim") == [seqs["rs2012_seq_9390"]], "HUD sequence mapping drifted")

    print(
        "test_rs2012_qbd_ui_port: 2 interfaces, 82 named components, "
        "32 sprite groups, 2 native HUD scripts, references, HUD safety and destructive-button bindings OK"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, ValueError, KeyError) as exc:
        print(f"test_rs2012_qbd_ui_port: {exc}", file=sys.stderr)
        raise SystemExit(1)
