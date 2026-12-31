#!/usr/bin/env python3
"""The functions of v3 that v3's app or main called, that v4 links, and that nobody calls now.

    make -C v4 uncalled B=mine                    after a build of B=mine: names the ones that are new
    v4/tools/uncalled.py v4/build/mine            the same
    v4/tools/uncalled.py v4/build/mine --all      every one, with who called it in v3 and what is said of it

v4 replaces src/app and src/main and keeps the rest of v3. When a caller goes, a call that it made into what is kept can
be forgotten: nothing fails to link, no picture differs, and what the call did is not done any more. That is how zones
were never freed, settings did nothing, and the orb of oculus could not be left.

Each function that needs no call has its reason in uncalled.txt. What is missing stands there too, under "MISSING".
Who removes the last call of such a function, or takes over a new version of v3, is told here of what he has let go.

It reads symbols (nm). v3's callers are the object files of build/v3_reference (tools/build_v3_reference.sh); without
them there is nothing to compare with, and it says so and ends well.
"""

import collections
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
KNOWN = pathlib.Path(__file__).with_name("uncalled.txt")
APP = re.compile(r"(app|main)(_.*)?\.o")


def read_symbols(files):
    """By file: what it defines for others, and what it needs."""
    found = {}
    names = [str(f) for f in files]
    for at in range(0, len(names), 200):
        run = subprocess.run(["nm", "-gA", *names[at : at + 200]], capture_output=True, text=True)
        for line in run.stdout.splitlines():
            name, _, rest = line.partition(": ")
            words = rest.split()
            if len(words) >= 2:
                found.setdefault(name, (set(), set()))[1 if words[-2] == "U" else 0].add(words[-1])
    return found


def read_known():
    """By function: the reason that stands over it."""
    known = {}
    reason = None
    for line in KNOWN.read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or not line.strip():
            continue
        if not line.startswith(" "):
            reason = line.strip()
            continue
        for name in line.split():
            if name in known:
                sys.exit("uncalled.txt: %s stands there twice" % name)
            known[name] = reason
    return known


def v3_reference():
    """In a worktree too: the reference is beside the first checkout."""
    common = subprocess.run(
        ["git", "-C", str(ROOT), "rev-parse", "--path-format=absolute", "--git-common-dir"], capture_output=True, text=True
    ).stdout.strip()
    for root in (ROOT, pathlib.Path(common).parent):
        objects = root / "build" / "v3_reference" / "src" / "build_ref_opt"
        if objects.is_dir():
            return objects
    return None


def find_uncalled(build):
    """By function: v3's file that has it, and the files of v3's app and main that called it."""
    objects = v3_reference()
    if not objects:
        return None
    callers = collections.defaultdict(set)
    for file, (_, needs) in read_symbols(f for f in sorted(objects.glob("*.o")) if APP.fullmatch(f.name)).items():
        for symbol in needs:
            callers[symbol].add(pathlib.Path(file).stem)
    v3 = read_symbols(sorted((build / "v3").glob("*.o")))
    v4 = read_symbols(f for f in sorted((build / "v4").rglob("*.o")) if "test" not in f.relative_to(build).parts)
    if not v3 or not v4:
        sys.exit("uncalled: nothing is built in %s" % build)
    called = set().union(*(needs for _, needs in (*v3.values(), *v4.values())))
    found = {}
    for file, (has, _) in v3.items():
        for symbol in has & callers.keys() - called:
            home = re.sub(r"\.[cm]\.o$", "", pathlib.Path(file).name).replace("__", "/")
            found[symbol.removeprefix("_")] = (home, sorted(callers[symbol]))
    return found


def main():
    args = [a for a in sys.argv[1:] if a != "--all"]
    if len(args) != 1:
        sys.exit(__doc__)
    found = find_uncalled(pathlib.Path(args[0]))
    known = read_known()
    if found is None:
        print("uncalled: SKIPPED, there is no build/v3_reference (v4/tools/build_v3_reference.sh)")
        return 0
    if "--all" in sys.argv:
        for name in sorted(found, key=lambda n: (found[n][0], n)):
            print("%s %s <- %s: %s" % (found[name][0], name, ",".join(found[name][1]), known.get(name, "NEW")))
        return 0
    new = sorted(set(found) - set(known), key=lambda n: (found[n][0], n))
    for name in new:
        print("uncalled: %s (%s): in v3 %s called it, and here nobody does" % (name, *map(str, (found[name][0], ", ".join(found[name][1])))))
    # A platform may call what another does not: so these are said, and are no fault.
    called_now = sorted(set(known) - set(found))
    if called_now:
        print("uncalled: of uncalled.txt, called by now or gone from v3: %s" % " ".join(called_now))
    missing = sum(r.startswith("MISSING") for n, r in known.items() if n in found)
    print("uncalled: %d functions, %d of them for something that is missing; %s" % (len(found), missing, "%d NEW" % len(new) if new else "PASS"))
    return 1 if new else 0


if __name__ == "__main__":
    sys.exit(main())
