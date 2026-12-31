#!/usr/bin/env python3
"""Every recorded instance of one player verb, where it happened and what the
server answered: the survey that an engine-level verb (logout, home teleport, a
death's respawn, an idle kick) needs before its rule is written down.

A verb's MAJORITY outcome is the easy part and the wrong place to stop. The
special cases -- a minigame that turns the logout button into a pause request, a
hold after a random event, a chatmenu that asks first -- are each a few rows in a
thousand, in one map square, with their own message lines. This tool lists every
press across every cached transcript, so they cannot be averaged away:

  python3 tools/rsprox/rsprox_verb_survey.py --click logout:logout --click 182:8 \\
      --answer '^\\[logout' --summary

--click   a substring of the press line (an `[if_button*]` / `[resume_*]` /
          `[op*]` client line). Give EVERY spelling: rev-227 transcripts print a
          bare id (`com=182:8`), later ones the name (`com=logout:logout (182:8)`).
          A survey that names one form misses every session of the other.
--answer  a regex on the server's answer line that ends the window early (the
          logout itself, a teleport's rebuild). Rows with no answer are kept and
          reported as NONE: a refused press is a finding, not noise.
--window  ticks after the press to collect (default 20).

Default output: one TSV row per press (session, tick, map square, coord, answer,
answer delay, the events in the window). --summary instead prints, per map
square, the press count and the outcomes, then EVERY distinct message line seen
inside a window with its chat type and count, then every varbit/varp a press
moved. Read all three lists to the end: an `type=engine` line is an engine-level
refusal; a line seen in one square only is a special case to look up.
"""
import argparse
import collections
import glob
import os
import re
import sys

ARCH = os.path.expanduser("~/.rsprox-index-cache/home-default/.rsprox/binary/archive")
TICK = re.compile(r"^\[(\d+)\]")
COORD = re.compile(r"(?:newcoord|coord)=\((\d+), (\d+), (\d+)\)")
MSG = re.compile(r'type=([a-z_0-9]+)(?:, name="[^"]*")?, message="(.*)"$')
VAR = re.compile(r"^\[(varbit|varp|varp_large)\] id=([^,]+), old=(-?\d+), new=(-?\d+)")
OPEN = re.compile(r"id=([a-z0-9_]+) \(\d+\)")
SKIP_VARS = ("date_", "map_clock", "_potion_time", "tracking_playtime")
PRESS = ("[if_button", "[resume_", "[op", "[if_buttonx", "[if_buttond")


def survey(path, clicks, answer, window):
    sid = os.path.basename(path)[3:-4]
    tick = 0
    in_pinfo = False
    coord = None
    pending = []
    out = []
    with open(path, errors="replace") as f:
        for line in f:
            m = TICK.match(line)
            if m:
                tick = int(m.group(1))
                in_pinfo = False
                for p in list(pending):
                    if tick - p[0] > window:
                        out.append(p)
                        pending.remove(p)
                continue
            s = line.strip()
            if s.startswith("[player_info]"):
                in_pinfo = True
                continue
            if in_pinfo and line.startswith("        [") and "player=(" in s:
                cs = COORD.findall(s)
                if cs:
                    coord = tuple(int(v) for v in cs[-1])
            elif line.startswith("    ["):
                in_pinfo = False
            if s.startswith(PRESS) and any(c in s for c in clicks):
                pending.append([tick, coord, []])
                continue
            if not pending:
                continue
            ev = None
            if answer.search(s):
                ev = ("answer", s[:120])
            elif s.startswith("[message_game]"):
                mm = MSG.search(s)
                ev = ("msg", (mm.group(1), mm.group(2)) if mm else ("?", s[:120]))
            elif s.startswith("[if_opensub]") or s.startswith("[if_opentop]"):
                mm = OPEN.search(s)
                ev = ("open", mm.group(1) if mm else s[:80])
            elif s.startswith("[if_closesub]"):
                ev = ("close", "")
            elif s.startswith("[runclientscript]") and "values=[\"" in s:
                ev = ("script", s.split("values=", 1)[1][:160])
            else:
                vm = VAR.match(s)
                if vm and not any(k in vm.group(2) for k in SKIP_VARS):
                    ev = ("var", f"{vm.group(1)} {vm.group(2)} {vm.group(3)}->{vm.group(4)}")
            if ev:
                for p in pending:
                    p[2].append((tick - p[0], ev))
                if ev[0] == "answer":
                    out.extend(pending)
                    pending = []
    out.extend(pending)
    rows = []
    for t, c, evs in out:
        sq = f"{c[0] >> 6}_{c[1] >> 6}" if c else "?"
        rows.append((sid, t, sq, c, evs))
    return rows


def fmt(ev):
    kind, v = ev
    if kind == "msg":
        return f"msg[{v[0]}] {v[1][:110]}"
    return f"{kind} {v}".strip()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--click", action="append", required=True)
    ap.add_argument("--answer", required=True)
    ap.add_argument("--window", type=int, default=20)
    ap.add_argument("--archive", default=ARCH)
    ap.add_argument("--summary", action="store_true")
    a = ap.parse_args()
    answer = re.compile(a.answer)
    files = sorted(glob.glob(os.path.join(a.archive, "idx*.txt")))
    rows = []
    for path in files:
        try:
            rows.extend(survey(path, a.click, answer, a.window))
        except Exception as e:  # one unreadable transcript must not hide the rest
            print(f"# {path}: {e}", file=sys.stderr)
    if not a.summary:
        for sid, t, sq, c, evs in rows:
            ans = next(((d, v) for d, (k, v) in evs if k == "answer"), None)
            other = " | ".join(f"+{d} {fmt(e)}" for d, e in evs if e[0] != "answer")[:500]
            print("\t".join([sid, str(t), sq, str(c), ans[1] if ans else "NONE",
                             "" if ans is None else str(ans[0]), other]))
        return
    print(f"# {len(rows)} presses in {len(files)} transcripts ({a.archive})")
    by_sq = collections.defaultdict(list)
    for r in rows:
        by_sq[r[2]].append(r)
    print("\n## by map square (presses, outcomes, example session:tick)")
    for sq, rs in sorted(by_sq.items(), key=lambda kv: -len(kv[1])):
        outc = collections.Counter()
        ex = {}
        for sid, t, _, _, evs in rs:
            ans = next((v for _, (k, v) in evs if k == "answer"), "NONE")
            outc[ans] += 1
            ex.setdefault(ans, f"{sid}:{t}")
        parts = ", ".join(f"{n}x {o[:50]} ({ex[o]})" for o, n in outc.most_common())
        print(f"{sq:>8} {len(rs):5}  {parts}")
    for kind, title in (("msg", "every message line inside a window"),
                        ("var", "every var a window moved"),
                        ("open", "every interface a window opened"),
                        ("script", "every clientscript string a window ran")):
        c = collections.Counter()
        where = collections.defaultdict(set)
        ex = {}
        for sid, t, sq, _, evs in rows:
            for _, (k, v) in evs:
                if k != kind:
                    continue
                key = fmt((k, v)) if kind != "var" else v.rsplit(" ", 1)[0]
                c[key] += 1
                where[key].add(sq)
                ex.setdefault(key, f"{sid}:{t}")
        print(f"\n## {title} (count, squares, first session:tick)")
        for key, n in c.most_common():
            sqs = sorted(where[key])
            print(f"{n:5}  {key[:150]}  [{','.join(sqs[:6])}{'...' if len(sqs) > 6 else ''}] {ex[key]}")


if __name__ == "__main__":
    main()
