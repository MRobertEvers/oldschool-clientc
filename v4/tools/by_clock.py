#!/usr/bin/env python3
"""The same recordings by the real clock, with the background thread and without it: do both end in the
same state, and with the same picture?

    v4/tools/by_clock.py v4/build/mine/torirs4 [--renderer gl3|soft] [--die MB] idx4684:700 idx4752:900 ...

Each is played up to that server tick, as fast as it goes (--replay-from), with a frame for each step of
the game. A map comes earlier or later by the machine, and what waited for it too: so the state after a
tick on the way may differ in `zones` and `scene`, and is counted; the last one may not, in no domain.
--die: the thread is lost as soon as it holds so much, in the middle of a map (v3's TORIRS_WORKER_CAP_MB).
Exit 0: something was compared, and all was the same.
"""
import argparse, os, re, subprocess, sys, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
LINE = re.compile(r"replay: digest tick=(\d+)((?: \w+=[0-9a-f]{16})*)")


def play(client, renderer, recording, tick, worker, die, out):
    env = dict(os.environ, TORIRS_WINDOW_HIDDEN="1", SDL_AUDIODRIVER="dummy", TORIRS_PLUGINS="0", TORIRS_PREFS=os.path.join(out, "none"),
               TORIRS_DIGEST_LAST_TICK=str(tick))
    if die:
        env["TORIRS_WORKER_CAP_MB"] = str(die)
    picture = os.path.join(out, "%d.bmp" % worker)
    path = os.path.expanduser("~/.rsprox-index-cache/bin/%s.bin" % recording)
    run = subprocess.run([client, "--manifest", "manifests/manifest_osrs243_replay.ini", "--window", "1024x768", "--renderer", renderer,
                          "--replay", path, "--digest-by-clock", "--replay-from", str(tick + 1), "--worker", str(worker), "--present-bmp", picture],
                         cwd=ROOT, env=env, capture_output=True, text=True, errors="replace")
    ticks = {int(m.group(1)): dict(p.split("=") for p in m.group(2).split()) for m in LINE.finditer(run.stdout + run.stderr)}
    if run.returncode or tick not in ticks or not os.path.exists(picture):
        sys.exit("by_clock: %s, thread %d: ended with %d, %d ticks:\n%s" % (recording, worker, run.returncode, len(ticks), (run.stdout + run.stderr)[-600:]))
    return ticks, open(picture, "rb").read(), run.stderr


p = argparse.ArgumentParser()
p.add_argument("client")
p.add_argument("--renderer", default="gl3")
p.add_argument("--die", type=int, default=0)
p.add_argument("recordings", nargs="+")
a = p.parse_args()
bad = 0
for one in a.recordings:
    recording, tick = one.split(":")
    tick = int(tick)
    with tempfile.TemporaryDirectory() as out:
        without, picture_a, _ = play(os.path.abspath(a.client), a.renderer, recording, tick, 0, 0, out)
        again, picture_c, _ = play(os.path.abspath(a.client), a.renderer, recording, tick, 0, 0, out)
        with_it, picture_b, said = play(os.path.abspath(a.client), a.renderer, recording, tick, 1, a.die, out)
    lives, died = "background thread: yes" in said, "it has died" in said
    way = {}
    for t in range(1, tick):
        for domain in without[t]:
            way[domain] = way.get(domain, 0) + (without[t][domain] != with_it[t][domain])
    # What depends on how long the client was up before it logged in (a model that turns in the interface)
    # is another one in every run by the clock.
    unsteady = [d for d in without[tick] if without[tick][d] != again[tick][d]] + ["the picture"] * (picture_a != picture_c)
    end = [d for d in without[tick] if without[tick][d] != with_it[tick][d]]
    pixels = sum(picture_a[i:i + 3] != picture_b[i:i + 3] for i in range(54, len(picture_a), 4)) if len(picture_a) == len(picture_b) else -1
    fine = not unsteady and not end and pixels == 0 and lives and died == bool(a.die) and len(picture_a) > 100000
    bad += not fine
    if unsteady:
        print("by_clock: %s:%d says nothing: two runs without the thread differ in %s. Take another tick" % (recording, tick, " ".join(unsteady)))
        continue
    print("by_clock: %s, %d ticks, %s%s: %s; the end %s; %d pixels differ; on the way: %s" % (
        recording, tick, a.renderer, ", the thread died" if died else "", "SAME" if fine else "NOT THE SAME",
        "differs in " + " ".join(end) if end else "is the same in all %d domains" % len(without[tick]), pixels,
        ", ".join("%s %d" % (d, n) for d, n in way.items() if n) or "the same"))
sys.exit(1 if bad else 0)
