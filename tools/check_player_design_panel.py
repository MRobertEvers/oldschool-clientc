#!/usr/bin/env python3
"""The design panel's arrows are addressed by child id; hold the ids to the panel.

`src/game/rs_design_panel.c` recognises an arrow by its component's child id --
the seven body-part rows from 15 and the five colour rows from 46, four
components to a row -- so that a click can be stepped on the client before the
server answers it. The panel itself is content
(the component names beside the file the world's interface pack line
`player_design` names, `interfaces/<folder>/player_design.compack`), and content
moves.

A row inserted into the panel would slide every id after it by four. Nothing
would fail: the prediction would step the WRONG row for one tick and then the
server's appearance would put it back, which reads as a rendering glitch rather
than as a moved component. So the stride is checked against the compack's own
names instead of trusted.

  python3 tools/check_player_design_panel.py [--content DIR] [--world NAME]
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import world_lists  # noqa: E402

PANEL = os.path.join(ROOT, "src", "game", "rs_design_panel.c")
CONTENT = os.path.join(ROOT, "OSRS-Content", "osrs-content")
LINE = re.compile(r'^\s*\d+\s*=\s*player_design(?:\s|$)(?:.*?\bfile\("([^"]+)"\))?')

# The panel's rows, in the order the client numbers them: design parts are the
# idk table's own bodypart numbering, colour slots the order the appearance
# block carries them.
KIT_ROWS = ["head", "jaw", "torso", "arms", "hands", "legs", "feet"]
COLOUR_ROWS = ["hair", "torso_col", "legs_col", "feet_col", "skin"]


def client_constants():
    """The five enum values rs_design_panel.c states."""
    text = open(PANEL, encoding="utf8").read()
    wanted = [
        "DESIGN_KIT_ROW_FIRST",
        "DESIGN_KIT_ROW_COUNT",
        "DESIGN_COLOUR_ROW_FIRST",
        "DESIGN_COLOUR_ROW_COUNT",
        "DESIGN_ROW_STRIDE",
    ]
    out = {}
    for name in wanted:
        m = re.search(r"^\s*%s\s*=\s*(\d+)" % name, text, re.M)
        if not m:
            print("check_player_design_panel: no %s in %s" % (name, PANEL), file=sys.stderr)
            return None
        out[name] = int(m.group(1))
    return out


def compack_path(content, world):
    """The panel's component names: the `.compack` beside the file the world's
    interface pack (`[dat2_pack:client] 3`) names on its `player_design` line,
    under interfaces/. None when the world packs no such interface."""
    pack = world_lists.ini(content, world).get("dat2_pack:client", {}).get("3")
    if not pack:
        return None
    for line in open(os.path.join(content, "pack", world, pack), encoding="utf8"):
        m = LINE.match(line)
        if m:
            return os.path.join(content, "interfaces", (m.group(1) or "player_design") + ".compack")
    return None


def compack_children(compack):
    """`<id>=<name>` -> {name: id}."""
    out = {}
    for line in open(compack, encoding="utf8"):
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        cid, _, name = line.partition("=")
        if not name:
            continue
        out[name.strip()] = int(cid)
    return out


def check_rows(kind, rows, first, count, stride, children, problems):
    if count != len(rows):
        problems.append(
            "%s row count is %d in the client and %d in the panel" % (kind, count, len(rows))
        )
        return
    for i, row in enumerate(rows):
        for offset, side in ((0, "left"), (1, "right")):
            name = "%s_%s" % (row, side)
            want = first + i * stride + offset
            have = children.get(name)
            if have is None:
                problems.append("%s: the panel has no `%s`" % (kind, name))
            elif have != want:
                problems.append(
                    "%s: `%s` is child %d, the client steps it at %d" % (kind, name, have, want)
                )


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", default=CONTENT, help="the content root")
    ap.add_argument("--world", default="osrs243", help="the world whose panel is held")
    args = ap.parse_args()
    client = client_constants()
    if client is None:
        return 1
    compack = compack_path(args.content, args.world)
    if not compack or not os.path.isfile(compack):
        print("check_player_design_panel: world %s names no player_design interface with "
              "component names (%s)" % (args.world, compack), file=sys.stderr)
        return 1
    children = compack_children(compack)
    if not children:
        print("check_player_design_panel: %s is empty" % compack, file=sys.stderr)
        return 1

    problems = []
    check_rows(
        "kit",
        KIT_ROWS,
        client["DESIGN_KIT_ROW_FIRST"],
        client["DESIGN_KIT_ROW_COUNT"],
        client["DESIGN_ROW_STRIDE"],
        children,
        problems,
    )
    check_rows(
        "colour",
        COLOUR_ROWS,
        client["DESIGN_COLOUR_ROW_FIRST"],
        client["DESIGN_COLOUR_ROW_COUNT"],
        client["DESIGN_ROW_STRIDE"],
        children,
        problems,
    )
    if problems:
        for line in problems:
            print("check_player_design_panel: %s" % line, file=sys.stderr)
        return 1

    print(
        "check_player_design_panel: %d kit rows from %d and %d colour rows from %d, stride %d"
        % (
            client["DESIGN_KIT_ROW_COUNT"],
            client["DESIGN_KIT_ROW_FIRST"],
            client["DESIGN_COLOUR_ROW_COUNT"],
            client["DESIGN_COLOUR_ROW_FIRST"],
            client["DESIGN_ROW_STRIDE"],
        )
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
