#!/usr/bin/env python3
"""The places of the world stream's test (src/worldstream/test/stream_areas.h), from the real client.

  worldstream_areas.py visit --client <binary> --checkout <dir> --out <trace> [--only <trip>]
      runs the client through the trips below (TRIPS) with an embedded server, its window
      hidden and silent, and keeps what the world stream is told on the way: the telemetry
      source `world_areas`. <checkout> has the content built and the cache; the client may
      be of another one.
      The trip "edit" needs the client's map editor and its server (torirsmaped beside the
      client's objects), and a content tree of your own: it changes a tile and throws it away.
  worldstream_areas.py table <trace>... > src/worldstream/test/stream_areas.h
      makes the table of it.

A trip is a walk or a teleport through named places, one window after another; the test
makes its zones of what the client made of them. A new place is a line in TRIPS.
"""

import argparse
import os
import re
import signal
import subprocess
import sys

# (trip, [(place, what brings the player there, server ticks to stay)]). The first place of
# a trip is come to from far away, so all of its window is made. Two places a trip goes
# between whose windows meet are a STEP, with what of the next window the client said is
# as before: only such a step can be taken by the test. So a walk goes both ways between
# every two of its places.
TRIPS = [
    ("town", [("Lumbridge", "::goto 3222 3218 0", 8)]),
    ("country", [("the Kharidian Desert", "::goto 3300 2890 0", 8)]),
    ("edge", [("Varlamore's south-west corner", "::goto 1270 1260 0", 8)]),
    ("walk", [
        ("Varrock's square", "::goto 3212 3424 0", 8),
        ("Varrock's east gate", "::goto 3262 3424 0", 8),
        ("Varrock's square", "::goto 3212 3424 0", 8),
        ("Varrock's palace", "::goto 3240 3470 0", 8),
        ("Varrock's east gate", "::goto 3262 3424 0", 8),
        ("Varrock's palace", "::goto 3240 3470 0", 8),
        ("Varrock's square", "::goto 3212 3424 0", 8),
    ]),
    ("raid", [("the Chambers of Xeric", "::coxseed 7", 14)]),
]

# The deck's: a skiff boarded at the Pandemonium, as test/raids/sailing_tour.lua buys it.
DECK_SETUP = """
        for _ = 1, 60 do
            if t.await({ level = function() return t.chat.kind() == "levelup" end, note = "a level-up box" }, 6) ~= "ok" then break end
            t.levelup.continue_()
            t.ticks(1)
        end
        t.check("area.deck.0", true, "the Pandemonium's shore")
        t.exec("deck.talk", t.player.talk_to, "junior_jim", 1)
        t.exec("deck.buy", t.chat.play, { "choose:Buy a boat", "choose:/^Skiff/" })
        t.exec("deck.board", t.sail.select_boat, 1)
        t.ticks(8)
        t.check("area.deck.1", true, "the Pandemonium's harbour")
"""

SCRIPT = """return {
    id = "%(name)s", fixture = "fresh_lumbridge.ini", max_frames = 60000,
    setup = { %(setup)s },
    run = function(t)
%(body)s
        t.finish(0)
    end,
}
"""


def visit_script(trip):
    if trip == "deck":
        setup = ["::clearinv", "::maxstats", "::setlevel sailing 99", "::setlevel construction 99",
                 "::complete quest_pandemonium", "::give coins 5000000", "::tele 0_47_46_52_37"]
        body = DECK_SETUP
    else:
        setup = ["::clearinv"]
        body = "        t.ticks(8)\n"
        # From far away: nothing of the first is there already.
        body += '        t.cheat("::goto 3500 3480 0", false)\n        t.ticks(8)\n'
        body += '        t.check("area.start", true, "")\n'
        for i, (place, cheat, ticks) in enumerate(dict(TRIPS)[trip]):
            body += '        t.cheat("%s", false)\n        t.ticks(%d)\n' % (cheat, ticks)
            body += '        t.check("area.%s.%d", true, "%s")\n' % (trip, i, place)
    return SCRIPT % {"name": "areas_" + trip, "setup": ", ".join('"%s"' % s for s in setup), "body": body}


# The map editor's: a tile raised twice in the square it opens on. Nothing is saved.
EDIT_PLACE = ("Lumbridge in the map editor", 3222, 3228)


def visit_edit(client, checkout, log, kept):
    """An edit is the editor's alone. It is quit with what was changed thrown away."""
    folder = os.path.dirname(log)
    port = os.path.join(folder, "port")
    environment = dict(os.environ, TORIRS_WINDOW_HIDDEN="1", SDL_AUDIODRIVER="dummy",
                       TORIRS_TELEMETRY_ONLY="world_areas", TORIRS_MAPED_NO_EXTERNAL_EDITOR="1")
    for name in ("EDITOR_LAYOUT", "EDITOR_HOTKEYS", "EDITOR_PREFS", "EDITOR_RECENT", "PREFS"):
        environment["TORIRS_" + name] = os.path.join(folder, name.lower() + ".ini")

    def agent(*words):
        subprocess.run([sys.executable, os.path.join(checkout, "tools", "agent", "torirs_agent.py"),
                        "--port-file", port] + list(words), cwd=checkout, env=environment, check=True,
                       stdout=subprocess.DEVNULL)

    place, x, z = EDIT_PLACE
    at = ["x=%d" % x, "z=%d" % z]
    seen = 0
    agent("start", os.path.join("manifests", "manifest_osrs243_mapeditor.ini"), "--window", "1200x800",
          "--exe", client, "--log", log, "--wait", "100", "--content-is-mine")
    try:
        agent("camera", *at)
        agent("action", "tool.height")
        # The first click opens the square and sets the height the tool goes to.
        for step in range(3):
            agent("world_click", *at, "level=0")
            agent("wait", "until=idle", "timeout_ms=60000")
            with open(log, encoding="utf-8", errors="replace") as handle:
                lines = [line for line in handle if line.startswith("world_areas:")]
            kept.writelines(lines[seen:])
            seen = len(lines)
            kept.write("QUEST areas_edit PASS area.edit.%d why=%s\n" % (step, place))
    finally:
        agent("quit", "discard=true")


def visit(client, checkout, out, only):
    """One client for each trip, one after another."""
    sys.path.insert(0, os.path.join(checkout, "tools", "quest_gate"))
    import run as gate

    trips = [name for name, _ in TRIPS] + ["deck", "edit"]
    assert only is None or only in trips, only
    manifest = gate.write_manifest()
    with open(out, "w", encoding="utf-8") as kept:
        for trip in trips:
            if only is not None and trip != only:
                continue
            name = "areas_" + trip
            directory, saves = gate.prepare_session(name, "fresh_lumbridge.ini")
            log = os.path.join(directory, "client.log")
            if trip == "edit":
                kept.write("trip edit\n")
                visit_edit(client, checkout, log, kept)
                print("edit: done (%s)" % log, flush=True)
                continue
            source = os.path.join(directory, name + ".src.lua")
            script = os.path.join(directory, name + ".lua")
            with open(source, "w", encoding="utf-8") as handle:
                handle.write(visit_script(trip))
            gate.write_wrapper_script(source, script)
            environment = gate.client_env(directory, saves, script, 60000)
            # A GPU cuts the zones into its parts; its window is never shown.
            environment.pop("SDL_VIDEODRIVER", None)
            environment.update({
                "TORIRS_WINDOW_HIDDEN": "1", "TORIRS_RENDER_SKIP": "0",
                "TORIRS_TELEMETRY_ONLY": "world_areas", "TORIRSSERVER_RUN_NAME": name,
            })
            command = [client, "--manifest", manifest, "--user", name, "--pass", gate.QUEST_PASSWORD,
                       "--opengl3", "--window", "765x503"]
            # Not one file for both: a line of the one would stand in a line of the other.
            with open(log, "w", encoding="utf-8") as handle, open(log + ".out", "w") as other:
                process = subprocess.Popen(command, cwd=checkout, env=environment, stdout=other,
                                           stderr=handle, start_new_session=True)
                try:
                    code = process.wait(timeout=300)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    code = "timeout"
            kept.write("trip %s\n" % trip)
            with open(log, encoding="utf-8", errors="replace") as handle:
                for line in handle:
                    if line.startswith("world_areas:") or " area." in line:
                        kept.write(line)
            print("%s: exit %s (%s)" % (trip, code, log), flush=True)


# ---- the table ------------------------------------------------------------------

LINE = re.compile(r"(\w+)=(\S+)")


class Window:
    """One window as the client had it: what it was told of it, and of each zone made for it."""

    def __init__(self, trip, fields, before):
        at, side = fields["at"].split("/")
        self.trip = trip
        self.view = int(fields["view"])
        self.base = tuple(int(v) for v in at.split(","))
        self.side = int(side)
        self.units = int(fields["units"])
        self.edit = fields["edit"] == "1"
        self.same = fields["same"]
        self.before = before
        self.held = 0
        self.made = 0
        self.zones = {}  # (x, z) -> [bytes, parts, lacks]
        self.name = None

    def places(self):
        return [(self.base[0] + i % self.side, self.base[1] + i // self.side)
                for i in range(self.side * self.side)]


def read_trace(paths):
    windows = []
    for path in paths:
        trip, by_region, by_zone, last, held, begun = None, {}, {}, {}, 0, 0
        with open(path, encoding="utf-8") as handle:
            for line in handle:
                f = dict(LINE.findall(line))
                if line.startswith("trip "):
                    trip, by_region, by_zone, last, held = line.split()[1], {}, {}, {}, 0
                    begun = len(windows)
                elif line.startswith("world_areas: held"):
                    held = max(held, int(f["packets"]))
                elif line.startswith("world_areas: window"):
                    w = Window(trip, f, last.get(f["view"]))
                    if w.view == 0:
                        w.held, held = held, 0
                    by_region[f["view"], f["region"]] = last[f["view"]] = w
                    by_region[f["region"]] = w
                    windows.append(w)
                elif line.startswith("world_areas: zone"):
                    at = tuple(int(v) for v in f["at"].split(","))
                    zone = [int(f["bytes"]), [], False]
                    by_region[f["region"]].zones[at] = by_zone[f["id"]] = zone
                    by_region[f["region"]].made += 1
                elif line.startswith("world_areas: part"):
                    by_zone[f["id"]][1].append((int(f["bytes"]), int(f["vertices"])))
                elif line.startswith("world_areas: changed") and f["why"] == "lacks":
                    at = tuple(int(v) for v in f["at"].split(","))
                    last[f["view"]].zones[at][2] = True
                elif " area." in line and "area.start" not in line:
                    name = line.split("why=", 1)[1].split(" [frame")[0].strip()
                    for w in windows[begun:]:
                        if w is last.get("0"):
                            w.name = name
                        elif w.view != 0:
                            w.name = "a skiff's deck"
    return windows


def whole(w):
    """Every zone of a window: those that were carried are as the window before made them."""
    for at in w.places():
        if at not in w.zones:
            assert w.before is not None and at in whole(w.before), (w.name, at)
            w.zones[at] = w.before.zones[at]
    return w.zones


def meets(a, b):
    return (abs(a.base[0] - b.base[0]) < max(a.side, b.side) and
            abs(a.base[1] - b.base[1]) < max(a.side, b.side))


def table(paths):
    windows = [w for w in read_trace(paths) if w.name is not None]
    places, steps, parts, zones = [], [], [], []
    at = {}
    for w in windows:
        whole(w)
        key = (w.name, w.base, w.view != 0)
        if key not in at:
            at[key] = len(places)
            # An edit's own units are its step's.
            full = w
            while full.edit:
                full = full.before
            places.append((w, full, len(zones)))
            for p in w.places():
                size, cut, lacks = w.zones[p]
                zones.append((size, len(parts), len(cut), int(lacks)))
                parts.extend(cut)
        if w.before is not None and w.before.name is not None and meets(w, w.before):
            step = (at[w.before.name, w.before.base, w.view != 0], at[key], w.edit)
            if step not in [s[:3] for s in steps]:
                steps.append(step + (w,))
    out = []
    out.append("/* Made by tools/worldstream_areas.py from the client: do not edit. What the world stream was\n"
               " * told of each place, and of each step between two whose windows meet. */\n")
    out.append("""
#include "worldstream/worldstream.h"

/* What a zone came to: its bytes, its GPU parts from `part` on, and whether it was made
 * without a neighbour, which the client then says is a change (stream_land). */
struct StreamAreaZone
{
    uint32_t bytes;
    uint16_t part;
    uint8_t parts;
    uint8_t lacks;
};

struct StreamPlace
{
    char const* name;
    struct WorldStreamWindow window;
    /* To read of its region when nothing of it is there, and the most packets that were
     * held for it. */
    uint32_t units;
    uint32_t held;
    /* Its zones, x + z * side, from here on in k_area_zones. */
    int zones;
    /* A view of its own beside the root's. */
    bool deck;
};

struct StreamStep
{
    int from;
    int to;
    bool edit;
    uint32_t units;
    uint32_t held;
    /* The zones the client made for it: all the others were carried. */
    int made;
    /* '1': the client said the zone is as it is in the window before (`same`). */
    char const* same;
};

""")
    out.append("/* clang-format off */\n")
    out.append("static struct WorldStreamPart const k_area_parts[] = {\n")
    out.append(rows("{%d,%d}" % p for p in parts))
    out.append("};\n\n/* Bytes, its first part, how many, and whether it was made without a neighbour. */\n")
    out.append("static struct StreamAreaZone const k_area_zones[] = {\n")
    out.append(rows("{%d,%d,%d,%d}" % z for z in zones))
    out.append("};\n\nstatic struct StreamPlace const k_places[] = {\n")
    for w, full, first in places:
        out.append('    { "%s", { %d, %d, %d }, %d, %d, %d, %s },\n' % (
            w.name, w.base[0], w.base[1], w.side, full.units, w.held, first, "true" if w.view else "false"))
    out.append("};\n\n/* From, to, an edit, its units, the packets held, the zones made, and what is as before. */\n")
    out.append("static struct StreamStep const k_steps[] = {\n")
    for a, b, edit, w in steps:
        out.append("    { %d, %d, %s, %d, %d, %d,\n" % (
            a, b, "true" if edit else "false", w.units, w.held, w.made))
        for z in range(w.side):
            out.append('      "%s"\n' % w.same[z * w.side:(z + 1) * w.side])
        out.append("    },\n")
    out.append("};\n/* clang-format on */\n")
    sys.stdout.write("".join(out))


def rows(items):
    lines, line = [], "   "
    for item in items:
        if len(line) + len(item) > 98:
            lines.append(line)
            line = "   "
        line += " " + item + ","
    lines.append(line)
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    v = sub.add_parser("visit")
    v.add_argument("--client", required=True)
    v.add_argument("--checkout", required=True)
    v.add_argument("--out", required=True)
    v.add_argument("--only")
    t = sub.add_parser("table")
    t.add_argument("trace", nargs="+")
    a = parser.parse_args()
    if a.what == "visit":
        visit(os.path.abspath(a.client), os.path.abspath(a.checkout), os.path.abspath(a.out), a.only)
    else:
        table(a.trace)


if __name__ == "__main__":
    main()
