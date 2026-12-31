#!/usr/bin/env python3
"""Pair every recorded player teleport with the client action that caused it.

For each cached RSProx transcript: every `[teleport] player=... newcoord=` of
the recorder (a jump of > 15 tiles or a level change) is matched to the most
recent client packet (if_button*, opheld*, oploc*, opnpc*, resume_*,
if_subop...) within 8 ticks before it, and to the player seqs/spotanims seen
between them. One TSV row per teleport:
  idx rev tick trigger seqs from_x from_z from_l to_x to_z to_l chain
where chain is the last three actions (12 ticks), " >> "-joined, so a Rub
menu's answer keeps the item that opened it. Tab clicks, orbs and the chat
box are not actions here.

    python3 tools/rsprox/teleports/teleport_landings_scan.py landings.tsv
    python3 tools/rsprox/teleports/teleport_landings_spells.py landings.tsv
    python3 tools/rsprox/teleports/teleport_landings_items.py landings.tsv

Reads every transcript in ~/.rsprox-index-cache/home-default (~10 min for
1,450). docs/rsprox-analysis/teleports.md has what it found on 2026-12-03.
"""
import glob, os, re, sys

ARCH = os.path.expanduser("~/.rsprox-index-cache/home-default/.rsprox/binary/archive")
TICK = re.compile(r"^\[(\d+)\]\s*$")
CLIENT = re.compile(r"^    \[(if_button\w*|opheld\w*|oploc\w*|opnpc\w*|opobj\w*|resume_\w*|if_subop\w*|if_run_script\w*|opplayer\w*|clientcheat\w*)\] (.*)$")
TELE = re.compile(r"\[teleport\] player=\(index=\d+, name=.*?, coord=\((\d+), (\d+), (\d+)\)\), newcoord=\((\d+), (\d+), (\d+)\)")
SEQ = re.compile(r"^\s+\[sequence\] id=(\w+) \((\d+)\)")
SPOT = re.compile(r"^\s+\[spotanim\] id=(\w+) \((\d+)\)")
NOISE = re.compile(r"com=(toplevel\w*|orbs\w*|chatbox|chat\w*|xp_drops\w*|minimap\w*|worldmap\w*|stat_boosts\w*|side_channels\w*):")
REV = re.compile(r"^version: (\d+)")

def scan(path, out):
    idx = os.path.basename(path)[3:-4]
    rev = "?"
    tick = 0
    recent = []      # (tick, trigger)
    seen = []        # (tick, seq/spot name) for the recorder block lines
    in_player = False
    with open(path, encoding="utf8", errors="replace") as f:
        for line in f:
            if rev == "?":
                m = REV.match(line)
                if m:
                    rev = m.group(1)
            m = TICK.match(line)
            if m:
                tick = int(m.group(1))
                continue
            m = CLIENT.match(line)
            if m:
                kind, rest = m.group(1), m.group(2)
                if NOISE.search(rest):
                    continue
                recent.append((tick, kind + " " + rest))
                recent = [r for r in recent if r[0] >= tick - 12]
                continue
            if "player=(index=" in line and ("[idle]" in line or "[walk]" in line or "[run]" in line or "[teleport]" in line):
                in_player = True
            elif "npc=(index=" in line:
                in_player = False
            if in_player:
                m = SEQ.match(line) or SPOT.match(line)
                if m and m.group(1) != "-1":
                    seen.append((tick, m.group(1)))
                    seen = [s for s in seen if s[0] >= tick - 8]
            m = TELE.search(line)
            if m:
                fx, fz, fl, tx, tz, tl = (int(v) for v in m.groups())
                if fl == tl and abs(fx - tx) <= 15 and abs(fz - tz) <= 15:
                    continue
                if 1900 <= tx < 2000 and 5700 <= tz < 5760:
                    continue
                trig = [r for r in recent if r[0] >= tick - 12]
                t = trig[-1] if trig else (None, "-")
                chain = " >> ".join(r[1][:110] for r in trig[-3:]) if trig else "-"
                seqs = ",".join(dict.fromkeys(s[1] for s in seen if t[0] is None or s[0] >= t[0]))
                out.write("\t".join(str(v) for v in (idx, rev, tick, t[1][:160].replace("\t", " "), seqs or "-", fx, fz, fl, tx, tz, tl, chain.replace("\t", " "))) + "\n")

def main():
    files = sorted(glob.glob(os.path.join(ARCH, "idx*.txt")))
    with open(sys.argv[1], "w") as out:
        for i, p in enumerate(files):
            try:
                scan(p, out)
            except Exception as e:
                sys.stderr.write(f"{p}: {e}\n")
            if i % 500 == 0:
                sys.stderr.write(f"{i}/{len(files)}\n")

main()
