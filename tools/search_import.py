#!/usr/bin/env python3
"""Bind Search on the household locs no script answers, from RSProx.

Found by docs/rsprox-analysis/missing_content_audit (2026-11-28): 829 loc
types offer "Search" with nothing bound, so the engine said "Nothing
interesting happens." where Jagex says what the player found.

Two sources, in order:

1. The record's OWN recorded answer (`--responses`, a TSV of
   record \\t name \\t "line xN; line xN" from every cached transcript): when
   the most common answer is one plain line that gives nothing, the record
   says that line on the op tick, as recorded.
2. Otherwise the record's cache NAME family, each from recorded searches of
   other records in the family:
     Crate / Crates   "You search the crate but find nothing."   (crate x24, slp_crate,
                       brain_mill_crate_stacked, viking_crate, fai_barbarian_small_crates)
     Boxes            "There is nothing interesting in these boxes."  (boxes2 x4, fai_varrock_boxes x4)
     Drawers          "The drawers are empty."                   (grim_witch_house_drawers_open x3)
     Wardrobe         "The wardrobe is empty."                   (grim_witch_house_spookywardrobe_open x3)
     Chest / Open chest "You search the chest but find nothing." (chestopen, idx4423 [332])
     Skeleton         "You search the skeleton, but find nothing of interest." (mom2_skeleton_looter_03 x10)
     Old Bookshelf    "The bookshelf contains lots of antiquarian books." (wom_bookshelf_old_tall_double x22)
     Bookcase / Bookshelf / Grand bookshelf
                      spam "You search the books..." on the op tick + 1, then
                      "You don't find anything that you'd ever want to read." two
                      ticks later (fai_varrock_posh_bookcase_short_east_offset,
                      idx3909 [1872..1875])
   A record of another name is left unbound: quest searches (Pillar of
   Light, Odd markings, Recess, Mechanism, Floor, Wall) need their quest.

A record some other script already binds on that slot is skipped, and so is
a record whose recorded answer is a find, a dialogue or a mechanic
(written to --leftover for the audit).

    python3 tools/search_import.py --static <op_coverage static tsv> --responses <tsv>
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import world_lists  # noqa: E402  (tools/world_lists.py)

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = os.path.join(HERE, "OSRS-Content", "osrs-content")
# The output, found by the osrs243 world's script list.
OUT_SPEC = "general_use/search_generated.rs2"
HDR = re.compile(r"^\[(oploc[1-5]),([a-z0-9_]+)\]", re.M)

CRATE = "You search the crate but find nothing."
FAMILIES = [
    (re.compile(r"^crates?$", re.I), [CRATE]),
    (re.compile(r"^boxes$", re.I), ["There is nothing interesting in these boxes."]),
    (re.compile(r"^drawers$", re.I), ["The drawers are empty."]),
    (re.compile(r"^wardrobe$", re.I), ["The wardrobe is empty."]),
    (re.compile(r"^(open )?chest$", re.I), ["You search the chest but find nothing."]),
    (re.compile(r"^skeleton$", re.I), ["You search the skeleton, but find nothing of interest."]),
    (re.compile(r"^old bookshelf$", re.I), ["The bookshelf contains lots of antiquarian books."]),
    (re.compile(r"^(bookcase|bookshelf|grand bookshelf)$", re.I), "BOOKS"),
]
# A recorded answer that is a find, a dialogue, a mechanic or noise.
NOT_PLAIN = re.compile(
    r"^None$|<chat interface>|\||You find|You take|You've|you find|find (an?|some|the) |"
    r"You grab|You start|You eat|You open the chest and|^<col=|Congratulations|"
    r"can't do that|I can't reach|haven't selected|Nothing interesting happens|clue|casket",
    re.I)


# Any recorded answer like these makes the record a mechanic (it gives
# something, or depends on state), never a flat line.
FINDS = re.compile(r"You find|You take|you take|and find|You've|You grab|You start|find (an?|some|the) [a-z]|"
                   r"<chat interface>|\|", re.I)


# Records whose recorded line opens a mechanic the line alone would fake (an
# underwater find roll, a theft, a web, a random book, quest locks).
MECHANIC_RECORDS = {
    "fossil_chest_open", "fossil_clam_open", "hos_basket_apple", "wild_sack",
    "fai_wiztower_bookcase", "fai_wiztower_bookcase_wall", "sarim_bookcase2_offset",
    "sangvesti_bookshelf_1", "sangvesti_shed", "surok_rat_cart", "brain_boat_locker_open",
}


def bound_elsewhere(out_path):
    """Every (trigger, loc) a script of any world's lists binds, but the output's."""
    out = set()
    for rel in world_lists.files(CONTENT, None, (".rs2",)):
        path = os.path.join(CONTENT, rel)
        if path != out_path:
            with open(path, errors="replace") as h:
                for m in HDR.finditer(h.read()):
                    out.add((m.group(1), m.group(2)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--static", required=True)
    ap.add_argument("--responses", required=True)
    ap.add_argument("--leftover")
    args = ap.parse_args()

    recorded, mechanic = {}, set()
    for line in open(args.responses, errors="replace"):
        parts = line.rstrip("\n").split("\t")
        if len(parts) < 3:
            continue
        answers = [re.sub(r" x\d+$", "", a) for a in parts[2].split("; ")]
        if any(FINDS.search(a) for a in answers):
            mechanic.add(parts[0])
        plain = [a for a in answers if not NOT_PLAIN.search(a)]
        recorded[parts[0]] = plain[0] if plain else answers[0]

    OUT = world_lists.path(CONTENT, "osrs243", OUT_SPEC)
    bound = bound_elsewhere(OUT)
    rows, leftover = [], []
    for line in open(args.static, errors="replace"):
        p = line.rstrip("\n").split("\t")
        if len(p) < 8 or p[0] != "loc" or p[1] != "Search" or p[-1] != "UNBOUND":
            continue
        slot, rec, name = p[2], p[3], p[4]
        trig = "oploc" + slot[2:]
        if (trig, rec) in bound:
            continue
        if rec in mechanic or rec in MECHANIC_RECORDS:
            leftover.append((rec, name, "mechanic: " + recorded.get(rec, "")))
            continue
        if rec in recorded:
            r = recorded[rec]
            if r == "You search the books...":
                rows.append((trig, rec, name, "BOOKS", "recorded"))
                continue
            if NOT_PLAIN.search(r):
                leftover.append((rec, name, r))
                continue
            rows.append((trig, rec, name, [r], "recorded"))
            continue
        for pat, lines in FAMILIES:
            if pat.match(name.strip()):
                rows.append((trig, rec, name, lines, "family"))
                break
        else:
            leftover.append((rec, name, "-"))

    out = [
        "// Search on household locs no other script answers.\n",
        "//\n",
        "// First written by tools/search_import.py (2026-11-30); kept by hand. Each line is\n",
        "// Jagex's, from RSProx: the record's own recorded answer where one exists\n",
        "// ('recorded'), else the answer recorded for its cache name ('family'); the\n",
        "// importer's docstring cites each family. Said on the op tick with the\n",
        "// engine's face and no anim, as every recorded search of these is.\n",
        "// %d bindings (%d recorded, %d by family).\n" % (
            len(rows), sum(1 for r in rows if r[4] == "recorded"), sum(1 for r in rows if r[4] == "family")),
    ]
    for trig, rec, name, lines, why in sorted(rows, key=lambda r: r[1]):
        if lines == "BOOKS":
            out.append("\n[%s,%s] ~search_books; // %s\n" % (trig, rec, why))
            continue
        out.append("\n[%s,%s] mes(\"%s\"); // %s\n" % (trig, rec, lines[0].replace('"', '\\"'), why))
    with open(OUT, "w") as h:
        h.write("".join(out))
    if args.leftover:
        with open(args.leftover, "w") as h:
            for r in leftover:
                h.write("\t".join(r) + "\n")
    print("search_import: %d bindings -> %s; %d left for their content" % (len(rows), OUT, len(leftover)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
