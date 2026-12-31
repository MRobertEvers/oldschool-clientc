#!/usr/bin/env python3
"""What each module needs to be linked by itself: which other modules of v4, and how many of v3's files.

    make -C v4 dependencies B=mine        after a build of B=mine
    v4/tools/dependencies.py build/mine [module]     and which of v3's files cost the most

THE GOAL: a module has no dependency that matters. It is linked and tested with what is its own, and is handed the rest
as plain values. The numbers go down, and none goes up again: one that has grown is a fault, and so is a call up through the
layers. What grew it is named with [module]. Whoever cannot do without it says why over MOST, and asks first.
"""

import collections
import pathlib
import subprocess
import sys

from layers import MAY

V4 = pathlib.Path(__file__).resolve().parents[1]

# v3's files, all that they pull in included, on 2026-12-30.
# On 2026-12-31: revision and session two more (v3's older logins and their messages are two files each now), configs
# seven (the 2004 songs and their SoundFont hang on the loaders of the old cache), scene one (the zones that are held).
# One a line: several people change this list at once.
# On 2026-12-31, chat: v3 has split rs_chat.c, the text functions are a file of their own; and two more, the prompt over a
# closed line and its names of keys, which need nothing themselves (ui/chat_line.c, input/torirs_keymap.c).
# On 2026-12-31, title: one more, v3's table of names (ui/uitree_role.c). It finds its components by their names itself, which
# GameCore did until then.
# On 2026-12-31, overlays: one more, which needs nothing itself but fonts: where a wave puts each letter of what is said, and
# which colour it has (game/rs_overhead_speech.c).
# On 2026-12-31, pluginsnapshots: two more. The player's marked tiles are kept from run to run, so v3 has a file that says which
# of them the map has (game/rs_shown_tiles.c), and one for an instance's copies (game/rs_instance_grid.c). They need nothing.
MOST = {
    "actors": 28,
    "camera": 8,
    "canvas": 0,
    "chat": 18,
    "conditions": 17,
    "configs": 31,
    "device": 4,
    "duelisteners": 2,
    "gameframe": 13,
    "interface": 18,
    "maploading": 1,
    "mapmaking": 65,
    "minimap": 9,
    "modelbuilder": 7,
    "overlays": 7,
    "painter": 20,
    "phone": 3,
    "picture": 5,
    "playerdata": 10,
    "plugindrawing": 8,
    "pluginobjects": 10,
    "plugins": 8,
    "pluginsnapshots": 9,
    "pluginwindow": 38,
    "pointer": 36,
    "recipes": 0,
    "revision": 32,
    "sailing": 14,
    "scene": 9,
    "scheduler": 2,
    "scripts": 9,
    "session": 23,
    "settings": 2,
    "settingspickers": 15,
    "sound": 3,
    "timing": 1,
    "title": 16,
    "worker": 0,
    "world": 27,
    "worldbuilder": 17,
    "worldmap": 2,
}



def read_symbols(files):
    """By file: what it defines, and what it needs."""
    found = {str(f): (set(), set()) for f in files}
    names = list(found)
    for at in range(0, len(names), 200):
        run = subprocess.run(["nm", "-gA", *names[at : at + 200]], capture_output=True, text=True)
        for line in run.stdout.splitlines():
            name, _, rest = line.partition(": ")
            words = rest.split()
            if len(words) >= 2 and name in found:
                found[name][1 if words[-2] == "U" else 0].add(words[-1])
    return found


def close_over(start, v3, home, without=None):
    seen = set(start) - {without}
    left = list(seen)
    while left:
        for symbol in v3[left.pop()][1]:
            file = home.get(symbol)
            if file and file != without and file not in seen:
                seen.add(file)
                left.append(file)
    return seen


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    build = pathlib.Path(sys.argv[1])
    v3 = read_symbols(sorted((build / "v3").glob("*.o")))
    assert v3, f"nothing is built in {build}"
    home = {}
    for file, (defined, _) in v3.items():
        for symbol in defined:
            home.setdefault(symbol, file)
    needs = collections.defaultdict(set)
    module_of = {}
    for folder in sorted(p for p in (build / "v4").iterdir() if p.is_dir() and p.name != "test"):
        # An object whose source is gone, or is in another module now, is of an earlier build.
        objects = [o for o in sorted(folder.rglob("*.o")) if (V4 / o.relative_to(build / "v4")).with_suffix(".c").exists()]
        for defined, needed in read_symbols(objects).values():
            needs[folder.name] |= needed
            module_of.update((symbol, folder.name) for symbol in defined)

    faults = 0
    for module in sorted(set(needs) & set(MAY) - set(MOST) - {"platform", "compare"}):
        print(f"{module:13} FAULT: it is not in MOST")
        faults += 1
    for module, most in MOST.items():
        if len(sys.argv) == 3 and sys.argv[2] != module:
            continue
        direct = {home[s] for s in needs[module] if s in home and s not in module_of}
        count = len(close_over(direct, v3, home))
        others = {module_of[s] for s in needs[module] if s in module_of} - {module}
        wrong = others - set(MAY[module])
        note = ""
        if wrong:
            note += "  FAULT: it may not call (tools/layers.py) " + " ".join(sorted(wrong))
        if count > most:
            note += f"  FAULT: grown, {most} until now"
        elif count < most:
            note += f"  (was {most}: write {count} into MOST)"
        faults += bool(wrong) or count > most
        print(f"{module:13}{count:4} of v3's files  {' '.join(sorted(others))}{note}")
        if len(sys.argv) == 3:
            saved = sorted(((count - len(close_over(direct, v3, home, f)), f) for f in direct), reverse=True)
            for less, file in saved[:8]:
                print(f"    {less:4} fewer without {pathlib.Path(file).stem.replace('__', '/')}")
    print("dependencies: " + ("FAIL" if faults else "PASS"))
    return bool(faults)


if __name__ == "__main__":
    sys.exit(main())
