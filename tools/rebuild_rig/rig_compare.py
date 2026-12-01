#!/usr/bin/env python3
"""The rebuild-window rig's judgement (tools/rebuild_rig/rig.sh).

    rig_compare.py <rig output dir> [scenario ...]

For every scenario, each background mode (bg_default, bg_hold, bg_nohold, bg_translate) against the
blocking run of the same scenario. rig_digest lines are matched by server
tick (the fence serial). A tick at which the background run had a job
pending is IN a window; every other tick both runs reached is AFTER the swap.

What is judged, and where:
  SYNC fields, at EVERY tick after the swap: players (wire tiles, names,
    appearance), ptable, npcs (ids and route heads, absolute), routes (the
    players' route heads, absolute), scene (base, centre, instance grid),
    flag (minimap flag, absolute), varpsx (varps less the wall-clock ones),
    invs, stats, mapfuncs (the minimap's function icons, absolute), seqs
    (every player's and npc's primary seq: a mover the window parked keeps
    its own, and one the frame clock ends ends on the same cycle in both
    runs). Each is set by packets alone (or by the scene a REBUILD names).
  triggers (every client trigger fired so far, with the coord its subject
    was given: what plugin overlays and trigger scripts were told) and
  uiset (every live interface component and the hooks it holds, a
    script-made component's id masked: a label, overlay or panel one flow
    made and the other did not) and
  zones (loc changes and ground items, absolute), at SETTLED points only: the
    replay's own `replay: digest` lines (T and T+64, taken once the client is
    settled) and an embedded run's last digested tick. Between ticks a loc
    change can still be loading its models (a pending Task_LocChange is not
    in the list yet), and when it lands follows the frame clock.
  Reported, not judged (they follow the frame clock, which a window shifts
    by design): ui and cs2 (clientclock-stamped varcs, transitions), fx
    (live effect counts; the effects themselves are judged below), camera
    (smoothing), varps (holds the embedded server's wall-clock varps).
  Every projectile and map graphic (rig_fx lines: kind, id, absolute tiles,
    the world cycle it lands or starts on) must be the blocking run's set:
    shown live in the window, or started at the swap aged by its wait.
  The client's outgoing walk clicks (rig_out lines: the absolute tiles a
    MOVE_* packet carries) must be the blocking run's, in order.
  Also: the replay digests' other domains (ui and cs2 excepted), crashes,
  assertions, "exit=" lines, and whether a window opened at all.

Each window: its length, the packets the background run executed inside it
(by kind), a REBUILD that popped inside it, and from its rig_window blocks
how many movers were drawn off the old scene (route head >= 104).
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PKTNAMES = os.path.join(HERE, "..", "..", "src", "net", "rev", "pktnames.h")
SYNC = {"players", "ptable", "npcs", "routes", "scene", "flag", "varpsx", "invs", "stats", "mapfuncs", "seqs"}
SETTLED = {"zones", "triggers", "loctriggers", "uiset"}
CLOCK_REPLAY = {"ui", "cs2"}


def pkt_names():
    names = []
    try:
        text = open(PKTNAMES).read()
    except OSError:
        return names
    body = text[text.index("enum GameProtoPktName"):]
    body = body[body.index("{") + 1:body.index("};")]
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    body = re.sub(r"//[^\n]*", "", body)
    for tok in body.split(","):
        tok = tok.strip()
        if not tok:
            continue
        if "=" in tok:
            tok = tok.split("=")[0].strip()
        names.append(tok.replace("PKT_NAME_", ""))
    return names


NAMES = pkt_names()


def kind_name(k):
    return NAMES[k] if 0 <= k < len(NAMES) else str(k)


DIGEST = re.compile(r"^rig_digest: tick=(\d+) (.*)$")
REPLAY = re.compile(r"^replay: digest tick=(\d+) (.*?)(?: \(clientclock.*)?$")
ENDED = re.compile(r"^rig_window: window (\d+) (committed|cancelled) after (\d+) frames: zone (-?\d+),(-?\d+) "
                   r"server_tick=(\d+) packets_in_window=(\d+) fences_in_window=(\d+) kinds=\[(.*)\]")
OPENS = re.compile(r"^rig_window: window (\d+) opens: zone (-?\d+),(-?\d+) server_tick=(\d+)")
SUPERSEDED = re.compile(r"^rig_window: window (\d+) .*superseded")
NESTED = re.compile(r"^rig_window: window (\d+): a REBUILD .*popped while its job is pending")
BLOCKING_OVER = re.compile(r"^rebuild_frames: mode=blocking")
BLOCK = re.compile(r"^rig_window: (first|fence|last) window=(\d+) frame=\+(\d+) server_tick=(\d+) "
                   r"drawn_base=(-?\d+),(-?\d+) logical_base=(-?\d+),(-?\d+)")
FX = re.compile(r"^rig_fx: (kind=\d+ id=-?\d+ src=-?\d+,-?\d+ dst=-?\d+,-?\d+ end_cycle=-?\d+) (live|held)( expired)?( window)?")
MOVER = re.compile(r"^rig_window:   (player|npc) .*route=(\d+),(\d+)")
PLAYER_ABS = re.compile(r"^rig_window:   player .*route=(\d+),(\d+) .* abs=(-?\d+),(-?\d+) home=0 ")


def parse(path):
    out = {"ticks": {}, "replay": {}, "windows": [], "opens": {}, "superseded": 0, "trouble": [],
           "blocks": [], "modes": [], "nested": [], "moves": [], "fx": [], "fx_held": 0, "fx_expired": 0, "fx_window": 0}
    if not os.path.exists(path):
        out["trouble"].append("no log")
        return out
    cur = None
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        m = DIGEST.match(line)
        if m:
            fields = dict(kv.split("=", 1) for kv in m.group(2).split())
            # Last line for a tick wins (a tick digested twice is not expected).
            out["ticks"][int(m.group(1))] = fields
            continue
        m = REPLAY.match(line)
        if m:
            out["replay"][int(m.group(1))] = m.group(2)
            continue
        m = OPENS.match(line)
        if m:
            out["opens"][int(m.group(1))] = (int(m.group(2)), int(m.group(3)), int(m.group(4)))
            continue
        mfx = FX.match(line)
        if mfx:
            out["fx"].append(mfx.group(1))
            if mfx.group(2) == "held":
                out["fx_held"] += 1
            if mfx.group(3):
                out["fx_expired"] += 1
            if mfx.group(4):
                out["fx_window"] += 1
            continue
        if line.startswith("rig_out: move "):
            out["moves"].append(line[len("rig_out: move "):])
            continue
        m = NESTED.match(line)
        if m:
            out["nested"].append(int(m.group(1)))
            continue
        if SUPERSEDED.match(line):
            out["superseded"] += 1
            continue
        m = ENDED.match(line)
        if m:
            kinds = []
            for kv in m.group(9).split(","):
                if kv:
                    k, n = kv.split(":")
                    kinds.append((kind_name(int(k)), int(n)))
            out["windows"].append({"serial": int(m.group(1)), "how": m.group(2), "frames": int(m.group(3)),
                                   "zone": (int(m.group(4)), int(m.group(5))), "tick": int(m.group(6)),
                                   "packets": int(m.group(7)), "fences": int(m.group(8)), "kinds": kinds})
            continue
        m = BLOCK.match(line)
        if m:
            cur = {"what": m.group(1), "window": int(m.group(2)), "frame": int(m.group(3)),
                   "tick": int(m.group(4)), "drawn": (int(m.group(5)), int(m.group(6))),
                   "logical": (int(m.group(7)), int(m.group(8))), "movers": 0, "off": 0,
                   "players_abs": 0, "misplaced": 0, "outside": 0}
            out["blocks"].append(cur)
            continue
        m = PLAYER_ABS.match(line)
        if m and cur is not None and int(m.group(3)) >= 0:
            # Where the old scene should draw this player: its wire tile less
            # the DRAWN base. Outside 0..103 it belongs nowhere in the old
            # scene (the layer parks it); inside, its route head must be it.
            rx, rz, ax, az = (int(g) for g in m.groups())
            ex, ez = ax - cur["drawn"][0], az - cur["drawn"][1]
            cur["players_abs"] += 1
            if not (0 <= ex < 104 and 0 <= ez < 104):
                cur["outside"] += 1
            elif (rx, rz) != (ex, ez):
                cur["misplaced"] += 1
        m = MOVER.match(line)
        if m and cur is not None:
            cur["movers"] += 1
            x, z = int(m.group(2)), int(m.group(3))
            if x >= 104 or z >= 104:
                cur["off"] += 1
            continue
        if line.startswith("world rebuild:") or line.startswith("rebuild_frames:"):
            mm = re.search(r"mode=(\w+)", line)
            if mm:
                out["modes"].append(mm.group(1))
        if ("Assertion failed" in line or line.startswith("exit=") or "Abort" in line or
                "AddressSanitizer" in line or "Segmentation" in line):
            out["trouble"].append(line[:200])
    return out


def compare(base, other):
    """Per field: ticks differing in a window, ticks differing after the swap."""
    common = sorted(set(base["ticks"]) & set(other["ticks"]))
    after_diff = {}
    window_diff = {}
    after_ticks = 0
    window_ticks = 0
    for t in common:
        a = base["ticks"][t]
        b = other["ticks"][t]
        in_window = b.get("pending") == "1"
        if in_window:
            window_ticks += 1
        else:
            after_ticks += 1
        for k in sorted(set(a) | set(b)):
            if k in ("pending", "cycle"):
                continue
            if a.get(k) != b.get(k):
                bucket = window_diff if in_window else after_diff
                bucket.setdefault(k, []).append(t)
    return common, after_ticks, window_ticks, after_diff, window_diff


def ranges(ticks):
    if not ticks:
        return ""
    out = []
    start = prev = ticks[0]
    for t in ticks[1:]:
        if t == prev + 1:
            prev = t
            continue
        out.append(f"{start}" if start == prev else f"{start}-{prev}")
        start = prev = t
    out.append(f"{start}" if start == prev else f"{start}-{prev}")
    s = ",".join(out)
    return s if len(s) < 160 else s[:157] + "..."


def judge(scen_dir, name):
    lines = [f"== {name}"]
    base = parse(os.path.join(scen_dir, "blocking", "log.txt"))
    verdicts = {}
    if base["trouble"]:
        lines.append(f"  blocking: TROUBLE {base['trouble'][:3]}")
    lines.append(f"  blocking: {len(base['ticks'])} ticks digested, rebuild modes {sorted(set(base['modes']))}")
    for mode in ("bg_default", "bg_hold", "bg_nohold", "bg_translate"):
        # Older rig outputs carry the hold-era modes; whichever are there.
        path = os.path.join(scen_dir, mode, "log.txt")
        if not os.path.exists(path):
            continue
        o = parse(path)
        common, after_n, window_n, after_diff, window_diff = compare(base, o)
        judged = {k: v for k, v in after_diff.items() if k in SYNC}
        failures = [f"{k} at {len(v)} tick(s) after the swap" for k, v in sorted(judged.items())]
        if not base["replay"] and common:
            last = common[-1]
            for k in sorted(SETTLED):
                # A cancelled window's scene was never built: its LOC_ADD
                # triggers never fire (the one-rebuild-at-a-time rule).
                if k == "loctriggers" and any(w["how"] == "cancelled" for w in o["windows"]):
                    continue
                if base["ticks"][last].get(k) != o["ticks"][last].get(k):
                    failures.append(f"{k} at the last tick ({last})")
        for t, v in sorted(base["replay"].items()):
            ov = o["replay"].get(t)
            bd = dict(kv.split("=", 1) for kv in v.split())
            od = dict(kv.split("=", 1) for kv in ov.split()) if ov else {}
            bad = [k for k in bd if k not in CLOCK_REPLAY and od.get(k) != bd[k]]
            if bad:
                failures.append(f"replay digest {t}: {bad}")
        # Every projectile and map graphic: where, and the cycle it ends
        # (lands) or starts on. Shown live inside the window or started at
        # the swap with what was left of its life, the set is the blocking
        # run's -- an expired held one counted, as the blocking run showed it.
        from collections import Counter
        if Counter(o["fx"]) != Counter(base["fx"]):
            extra = sum((Counter(o["fx"]) - Counter(base["fx"])).values())
            missing = sum((Counter(base["fx"]) - Counter(o["fx"])).values())
            failures.append(f"effects differ ({missing} missing, {extra} extra of {len(base['fx'])})")
        if o["moves"] != base["moves"]:
            first = next((i for i, (a, b) in enumerate(zip(base["moves"], o["moves"])) if a != b),
                         min(len(base["moves"]), len(o["moves"])))
            failures.append(f"outgoing moves differ ({len(base['moves'])} vs {len(o['moves'])}, first at #{first})")
        if o["trouble"]:
            failures.append("trouble")
        # A REBUILD inside a window must cancel the pending job and start
        # again (the window ends "cancelled"); one that committed anyway had
        # a blocking build run over it.
        over = [w for w in o["windows"] if w["serial"] in o["nested"] and w["how"] == "committed"]
        if over:
            failures.append(f"{len(over)} REBUILD(s) built over a pending job")
        if not o["windows"]:
            failures.append("no window opened")
        ok = not failures and bool(common)
        verdicts[mode] = ok
        lines.append(f"  {mode}: {'PASS' if ok else 'FAIL: ' + '; '.join(failures)}")
        if base["fx"] or o["fx"]:
            lines.append(f"    effects: {len(o['fx'])} ({o['fx_window']} shown live inside a window and carried "
                         f"across its swap, {o['fx_held']} held to the swap, {o['fx_expired']} of those landed "
                         f"before it) vs blocking {len(base['fx'])}")
        lines.append(f"    windows={len(o['windows'])} "
                     f"superseded={o['superseded']} ticks common={len(common)} (in window {window_n}, "
                     f"after swap {after_n}) only_blocking={len(set(base['ticks']) - set(o['ticks']))} "
                     f"only_{mode}={len(set(o['ticks']) - set(base['ticks']))}")
        if not o["windows"]:
            lines.append("    no background window was opened: the scenario did not exercise the job")
        if o["trouble"]:
            lines.append(f"    TROUBLE: {o['trouble'][:4]}")
        for k, ts in sorted(after_diff.items()):
            tag = "" if k in SYNC else (" (judged at settled points)" if k in SETTLED else " (not judged: frame clock)")
            lines.append(f"    after swap: {k} differs at {len(ts)} tick(s): {ranges(ts)}{tag}")
        for k, ts in sorted(window_diff.items()):
            lines.append(f"    in window:  {k} differs at {len(ts)} tick(s): {ranges(ts)}")
        if base["replay"]:
            for t, v in sorted(base["replay"].items()):
                ov = o["replay"].get(t)
                if ov == v:
                    lines.append(f"    replay digest tick {t}: equal")
                    continue
                bd = dict(kv.split("=", 1) for kv in v.split())
                od = dict(kv.split("=", 1) for kv in (ov or "").split()) if ov else {}
                diff = [k for k in bd if od.get(k) != bd[k]]
                lines.append(f"    replay digest tick {t}: DIFFERS in {diff if ov else 'missing'}")
        for w in o["windows"]:
            kinds = ", ".join(f"{k}x{n}" for k, n in sorted(w["kinds"], key=lambda kv: -kv[1])[:14])
            lines.append(f"    window {w['serial']} {w['how']} after {w['frames']} frames, zone {w['zone']}, "
                         f"closed at tick {w['tick']}: {w['packets']} packets / {w['fences']} ticks in it"
                         + (f": {kinds}" if kinds else ""))
            if w["serial"] in o["nested"]:
                lines.append("      a REBUILD popped inside it: " + ("cancelled, started again" if w["how"] == "cancelled"
                                                                     else "it was built BLOCKING over the pending job"))
            blocks = [b for b in o["blocks"] if b["window"] == w["serial"]]
            if blocks:
                d = blocks[0]
                dx = d["logical"][0] - d["drawn"][0]
                dz = d["logical"][1] - d["drawn"][1]
                offs = [f"{b['what']}@+{b['frame']}:{b['off']}/{b['movers']}" for b in blocks]
                lines.append(f"      D={dx},{dz}; movers drawn off the old scene (route>=104): "
                             + " ".join(offs[:6]) + (" ..." if len(offs) > 6 else ""))
                mis = sum(b["misplaced"] for b in blocks)
                out_ = sum(b["outside"] for b in blocks)
                seen = sum(b["players_abs"] for b in blocks)
                lines.append(f"      players against their wire tile, over the window's blocks: {seen} seen, "
                             f"{mis} drawn on the wrong old-scene tile, {out_} whose tile is outside the old scene")
    return lines, verdicts


def main():
    out = sys.argv[1]
    want = sys.argv[2:]
    all_lines = []
    summary = []
    for name in sorted(os.listdir(out)):
        d = os.path.join(out, name)
        if not os.path.isdir(d) or (want and name not in want):
            continue
        if not os.path.isdir(os.path.join(d, "blocking")):
            continue
        lines, verdicts = judge(d, name)
        all_lines += lines
        summary.append(f"{name}: " + " ".join(f"{m}={'PASS' if v else 'FAIL'}" for m, v in verdicts.items()))
    print("\n".join(all_lines))
    print("\nSUMMARY")
    print("\n".join(summary))


if __name__ == "__main__":
    main()
