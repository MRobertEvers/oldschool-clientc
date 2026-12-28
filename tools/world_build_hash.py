#!/usr/bin/env python3
"""What the world builder builds, as one hash a scene, against the committed ones.

Runs coop_world_test (twelve scenes, each made by the rebuild's sealed tasks on
this thread, on a worker thread, and there in a shuffled order, the three
compared byte for byte), hashes each scene's bytes with scene_canon -- every
element's record and model bytes, then the world's half (heights, collision,
minimap, scenery records, painter) -- and compares with the committed file. A
change to the ORDER the build works in must not move one.

    world_build_hash.py <objdir> <directory holding cache.osrs242> <hash file> [--update | --late | --whole] [--binary NAME]

--late: late_models_test instead, which builds each scene in one builder, then
again with its models brought late, and compares the bytes itself; the build it
compares with is hashed here. `make -C src test-late-models` runs it.

--whole: the first of those builds alone. These run with TORIRS_ZONE_FINAL_CHECK:
a zone the build has finished may not change before the build is over
(world_zone_final.u.c).

--binary NAME: that build of the test (zone_light_variant.u.c).

The caches are only read. The parts are written under <objdir>/world_build_hash
and overwritten by the next run. `make -C src test-world-build-hash` runs it.
"""
import os
import re
import subprocess
import sys


def main():
    objdir, root, hash_file = sys.argv[1:4]
    update = "--update" in sys.argv[4:]
    late = "--late" in sys.argv[4:]
    whole = "--whole" in sys.argv[4:]
    test = "late_models_test" if late or whole else "coop_world_test"
    if "--binary" in sys.argv[4:]:
        test = sys.argv[sys.argv.index("--binary") + 1]
    out = os.path.join(objdir, "world_build_hash")
    os.makedirs(os.path.join(out, "derived"), exist_ok=True)
    env = dict(os.environ, TORIRS_DERIVED_DIR=os.path.join(out, "derived"), WRW_PARTS=os.path.join(out, "p"),
               TORIRS_ZONE_FINAL_CHECK="1")
    run = subprocess.run(
        [os.path.join(objdir, test), root] + ([os.path.join(out, "p")] if late or whole else []) + (["whole"] if whole else []), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = run.stdout.decode("utf-8", "replace")
    with open(os.path.join(out, "log"), "w") as f:
        f.write(log)
    if run.returncode != 0:
        print("\n".join(log.splitlines()[-8:]))
        print("world_build_hash: FAIL (%s exited %d)" % (test, run.returncode))
        return 1
    checked = log.count("none changed after its zone was finished")
    scenes = len(re.findall(r"^scene \d", log, re.M))
    builds = scenes * (6 if late else 1 if whole else 0)
    if checked < builds:
        print("world_build_hash: FAIL (%d of %d builds checked their finished zones)" % (checked, builds))
        return 1
    lines = []
    for x, z in re.findall(r"^scene (\d+),(\d+):", log, re.M):
        parts = os.path.join(out, "p_%s_%s.bin" % (x, z))
        canon = subprocess.run([os.path.join(objdir, "scene_canon"), parts], stdout=subprocess.PIPE, check=True)
        text = re.sub(r"canon parts=\d+ bytes=\d+ ", "", canon.stdout.decode()).strip()
        lines.append("%s,%s %s" % (x, z, text))
    if update:
        with open(hash_file, "w") as f:
            f.write("\n".join(lines) + "\n")
        print("world_build_hash: wrote %d scenes to %s" % (len(lines), hash_file))
        return 0
    with open(hash_file) as f:
        want = f.read().splitlines()
    bad = 0
    for i in range(max(len(want), len(lines))):
        a = want[i] if i < len(want) else "(none)"
        b = lines[i] if i < len(lines) else "(none)"
        if a != b:
            bad += 1
            print("- %s\n+ %s" % (a, b))
    print("world_build_hash: %s (%d of %d scenes as committed%s)" %
          ("FAIL" if bad else "PASS", len(want) - bad, len(want),
           "; %d builds, no finished zone changed" % checked if builds else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
