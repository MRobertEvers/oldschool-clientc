#!/usr/bin/env python3
"""Condense an RSProx transcript to the lines a thieving audit needs, per tick.
condense.py <txt> <from> <to>"""
import re, sys
keep = re.compile(r"\[(opnpc\d?\w*|oploc\w*|move_gameclick|move_minimapclick|message_game|sequence|spotanim|hit|update_stat\w*|synth_sound|say|facing|exactmove|tele|walk|run|crawl|update_inv_partial|varbit\] id=busy|opheld\w*|if_button\w*)", re.I)
path, lo, hi = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
tick = None; inplayer = False
for line in open(path, encoding="utf-8", errors="replace"):
    m = re.match(r"^\[(\d+)\]", line)
    if m:
        tick = int(m.group(1)); continue
    if tick is None or tick < lo or tick > hi: continue
    s = line.strip()
    if s.startswith("[player_info]"): inplayer = True; continue
    if s.startswith("[npc_info") : inplayer = False; continue
    if re.match(r"\[(walk|run|crawl)\]", s) and not inplayer: continue
    if "league_trophy" in s or "date_" in s: continue
    if keep.search(s): print("%5d  %s" % (tick, s[:170]))
