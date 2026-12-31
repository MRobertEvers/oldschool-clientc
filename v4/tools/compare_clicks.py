#!/usr/bin/env python3
"""The same clicks send the same packets? What was recorded with v3 (v4/tools/clicks_v3.py, which runs here for scenes
that nobody has recorded yet) is played in v4, and what each of them sent is compared: which packets, in which order,
with what in them.

    python3 v4/tools/compare_clicks.py v4/build/mine/torirs4 all          22 scenes
    python3 v4/tools/compare_clicks.py v4/build/mine/torirs4 bank use --renderer gl3 [--show]

Two things are not in a recording, so three numbers may differ a little, and it is said where they do:
  how far v3's clock was into a step (0..19 ms) when its first frame began: that is tried, in steps of 2 ms;
  how long each of v3's frames took, by which it moves the player and turns the camera; v4 does that in whole steps. So
  v3 does not send the same twice either when it plays its own file. After the camera was turned: the angle in the
  minimap's packet by up to 24 of 2048, and the tile of a walk by 1. And the place in its tile where a player stands who
  is still on his way, by up to 24 of 128.
Exit 0: all are equal, and at least one was compared.
"""
import argparse, os, re, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

import clicks_v3
from clicks_v3 import OUT, ROOT

SOURCE = open(ROOT + "/src/net/rev/osrs243/osrs243_exec.c").read()
TABLE = SOURCE[SOURCE.index("k_out_size[TOP] = {"):]
WORDS = {"PKTIN_LENGTH_VARU8": -1, "PKTIN_LENGTH_VARU16": -2, "NO_PROT": None}
SIZE = {int(a): WORDS[b] if b in WORDS else int(b)
        for a, b in re.findall(r"\[(\d+)\] = ([-\w]+)", TABLE[:TABLE.index("};")])}
NAME = {int(op): name for name, op, after in
        re.findall(r"/\* ([A-Z0-9_]+), opcode (\d+) \*/\nstatic \w+\n(\w+)", SOURCE) if after.startswith("out_")}
M = 0xFFFFFFFF
class Isaac:
    def __init__(s, seed):
        s.rsl = [x & M for x in seed] + [0] * (256 - len(seed)); s.mem = [0] * 256; s.a = s.b = s.c = 0; s.init(); s.n = 256
    def init(s):
        r = [0x9e3779b9] * 8
        def mix():
            for i, k in enumerate((11, -2, 8, -16, 10, -4, 8, -9)):
                j = (i + 1) & 7
                r[i] ^= (r[j] << k) & M if k > 0 else r[j] >> -k
                r[(i + 3) & 7] = (r[(i + 3) & 7] + r[i]) & M
                r[j] = (r[j] + r[(i + 2) & 7]) & M
        for _ in range(4): mix()
        for src in (s.rsl, s.mem):
            for i in range(0, 256, 8):
                for k in range(8): r[k] = (r[k] + src[i + k]) & M
                mix(); s.mem[i:i + 8] = r
        s.scramble()
    def scramble(s):
        s.c = (s.c + 1) & M; s.b = (s.b + s.c) & M
        for i in range(256):
            x = s.mem[i]; k = i & 3
            s.a ^= [(s.a << 13) & M, s.a >> 6, (s.a << 2) & M, s.a >> 16][k]
            s.a = (s.a + s.mem[(i + 128) & 255]) & M
            y = s.mem[i] = (s.mem[(x >> 2) & 255] + s.a + s.b) & M
            s.rsl[i] = s.b = (s.mem[(y >> 10) & 255] + x) & M
    def next(s):
        if s.n == 0: s.scramble(); s.n = 256
        s.n -= 1; return s.rsl[s.n]


def packets(data):
    """Of one connection, by the key that both clients were given: (name, what is in it)."""
    if not data:
        return
    at = 1 if data[0] == 14 else 0
    if at + 3 > len(data):
        return
    yield "LOGIN_%d" % data[at], b""  # it holds the time and the like
    at += 3 + struct.unpack(">H", data[at + 1:at + 3])[0]
    ran = Isaac([4711] * 4)
    while at < len(data):
        op = (data[at] - ran.next()) & 255
        at += 1
        if op == 255 and data[at:at + 4] == b"TORI":  # src/net/torirs_control.h
            size = 12 + struct.unpack("<I", data[at + 8:at + 12])[0]
            yield "TORIRS_%d" % data[at + 4], data[at:at + size]
            at += size
            continue
        size = SIZE.get(op)
        if size is None:
            yield "NO_SUCH_%d" % op, data[at:]
            return
        if size == -1:
            size = data[at]
            at += 1
        elif size == -2:
            size = struct.unpack(">H", data[at:at + 2])[0]
            at += 2
        yield NAME.get(op, "OP_%d" % op), data[at:at + size]
        at += size


def sent(path):
    if not os.path.exists(path):
        return []
    return [p for p in packets(open(path, "rb").read()) if p[0] != "NO_TIMEOUT"]  # by the clock


def u16(data, at):
    return data[at] << 8 | data[at + 1]


def near(a, b):
    """What differs between two packets, if it is no more than the above allows, "" if nothing, else None."""
    if a == b:
        return ""
    if a[0] != b[0] or len(a[1]) != len(b[1]):
        return None
    x, y = a[1], b[1]
    if a[0] == "MOVE_GAMECLICK":  # x; z, low byte first and with 128 more; ctrl
        z = [p[3] << 8 | (p[2] - 128) & 255 for p in (x, y)]
        if x[4] == y[4] and abs(u16(x, 0) - u16(y, 0)) <= 1 and abs(z[0] - z[1]) <= 1:
            return "the tile by 1"
    if a[0] == "MOVE_MINIMAPCLICK" and len(x) == 18:
        turned = (u16(x, 7) - u16(y, 7) + 1024) % 2048 - 1024
        moved = max(abs(u16(x, 13) - u16(y, 13)), abs(u16(x, 15) - u16(y, 15)))
        if x[:7] == y[:7] and x[9:13] == y[9:13] and x[17:] == y[17:] and abs(turned) <= 24 and moved <= 24:
            return " and ".join(filter(None, (abs(turned) and "the angle by %d of 2048" % abs(turned),
                                             moved and "the place by %d of 128" % moved)))
    return None


def play(client, scene, phase, renderer):
    """v4's packets, how it ended, and what it said when that was badly."""
    out = OUT + "/%s.v4.%d" % (scene, phase)
    if os.path.exists(out):
        os.unlink(out)
    env = dict(os.environ, DYLD_INSERT_LIBRARIES=clicks_v3.shim(), TORIRS_WINDOW_HIDDEN="1", SDL_AUDIODRIVER="dummy",
               TORIRS_PREFS=OUT + "/v4_preferences.ini")
    try:
        r = subprocess.run([client, "--manifest", OUT + "/v4.ini", "--renderer", renderer, "--window", "765x503",
                            "--play", OUT + "/%s.trscmd" % scene, "--sent", out, "--play-phase", str(phase),
                            "--user", clicks_v3.who(scene), "--password", "test"],
                           cwd=ROOT, env=env, capture_output=True, text=True, errors="replace", timeout=100)
    except subprocess.TimeoutExpired:
        return [], 1, "it did not end in 100 s"
    said = [l for l in r.stderr.split("\n") if "ssert" in l]
    return sent(out), r.returncode, said[-1][:150] if said else ""


def compare(client, scene, renderer, show):
    want = sent(OUT + "/%s.v3.1" % scene)
    best = None
    with ThreadPoolExecutor(3) as pool:
        for phases in ([0], [2, 4, 6], [8, 10, 12], [14, 16, 18]):
            for phase, (got, status, said) in zip(phases, pool.map(lambda p: play(client, scene, p, renderer), phases)):
                differ = [near(a, b) for a, b in zip(want, got)]
                bad = sum(d is None for d in differ) + abs(len(want) - len(got)) + 100 * (status != 0)
                if best is None or (bad, sum(map(bool, differ))) < best[0]:
                    best = ((bad, sum(map(bool, differ))), phase, got, differ, said)
            if best[0] == (0, 0):
                break
    (bad, little), phase, got, differ, said = best
    equal = bad == 0 and len(want) > 3  # the login alone is no comparison
    print("%-9s %-9s %2d packets of v3, %2d of v4%s%s" % (
        scene, "EQUAL" if equal else "DIFFERS", len(want), len(got),
        "; " + ", ".join(sorted(set(filter(None, differ)))) if little else "", "; " + said if said else ""), flush=True)
    if show or not equal:
        for i in range(max(len(want), len(got))):
            one = lambda l: "%s %s" % (l[i][0], l[i][1].hex()[:44]) if i < len(l) else "-"
            print("   %s %-64s %s" % (" " if i < len(differ) and differ[i] == "" else "*", one(want), one(got)))
    return equal


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("client")
    p.add_argument("scenes", nargs="+")
    p.add_argument("--renderer", default="soft")
    p.add_argument("--show", action="store_true", help="every packet of both, not only where they differ")
    args = p.parse_args()
    known = [s.__name__ for s in clicks_v3.ALL]
    scenes = known if args.scenes == ["all"] else args.scenes
    for s in scenes:
        if s not in known:
            sys.exit("compare_clicks: no scene %s; there are: %s" % (s, " ".join(known)))
    missing = [s for s in scenes if not os.path.exists(OUT + "/%s.trscmd" % s)]
    if missing:
        print("compare_clicks: v3 plays %s first" % " ".join(missing), flush=True)
        clicks_v3.record(missing)
    clicks_v3.manifest(1, OUT + "/v4.ini")  # no server is asked
    text = open(OUT + "/v4.ini").read()
    open(OUT + "/v4.ini", "w").write(re.sub(r"(?m)^plugins=.*$", "plugins=none", text))
    equal = sum([compare(os.path.abspath(args.client), s, args.renderer, args.show) for s in scenes])
    print("%d of %d scenes equal" % (equal, len(scenes)))
    sys.exit(equal != len(scenes))


if __name__ == "__main__":
    main()
