#!/usr/bin/env python3
"""Bind `~openbank` to every loc this cache puts a "Bank" op on.

Why this exists
---------------
`interaction_engine_loc` in `src/torirsserver/torirs_server_world.c` opened the bank by
`strcmp`ing the loc's *cache menu verb* against "Bank" (and against
"Use-quickly", which matches zero records in this cache). That is content's job:
LostCity binds every booth by name in
`content/scripts/interface_bank/scripts/bank_booth.rs2`
(`[oploc1,bankbooth]`, `[oploc2,bankbooth]`) and in the area scripts that own a
particular one — `tut_bank_booth.rs2`, `shantay_chest.rs2`, `misc_locs.rs2`,
`gundai.rs2`. Not one line of it is in that tree's engine, and not one of those
bindings is by category: the reference names the booth.

Names, not a category — and that was measured, not assumed
----------------------------------------------------------
The obvious alternative is a category binding, the way the retired ladder
importer (`ladder_import.py`) handled the 1,445 climb records. It was tried against
this cache and it **over-reaches**, which is why this file emits names:

  cache category 684  63 members, 58 say "Bank".  The other five include
                      `exchange_bank_wall_exchange`, whose op1 is "Exchange" —
                      the Grand Exchange, not the bank.
  cache category 237  44 members, 11 say "Bank".  The other 33 say "Use", and
                      one of them is `chest_alchemist01_closed01`.
  cache category 1929  1 member,  1 says "Bank".

So binding those three ids would open the bank on 38 records whose menu never
offered it, on the strength of a grouping nobody in either tree has named. An
*authored* category (`category=bank_booth` on exactly the 78) has no
over-reach, but it is the same 78 generated blocks moved from a `.rs2` to a
`.loc`, plus a `pack/<rev>/category.pack` row, plus overwriting the cache's own
category on 70 of them. The name rung costs less and is what the reference
does.

That leaves the objection the C's own comment raised — "OldSchool has dozens of
bank booths and an id list would be a second copy kept by hand, wrong for
whichever booth nobody added". It is answered by *generated* and by `--check`,
not by disagreeing with it: this list was derived from the cache, and `--check`
reports where the file and a new cache disagree. And it is a list of
**names**, which is what a trigger subject is; no id is copied anywhere.

Usage
-----
    python3 tools/bank_import.py [--content <dir>] [--check] [--report]

`--check` writes nothing and exits non-zero if the file on disk differs. The
files are kept by hand (docs/PACK_REVCONFIG.md, "Generators"): run it after a
new cache to see what the cache's Bank locs would change, and edit the files.
"""

import argparse
import collections
import os
import re
import sys

import config_text
import world_lists

# The cache menu verb the engine used to answer. It is spelled here, in the
# tool that reads the cache, and nowhere in C — that is the whole point of the
# move.
BANK_VERB = "Bank"

# The other half of the deleted branch. Kept as a measurement rather than a
# rule: `interaction_engine_loc` treated it as a synonym for "Bank", and it
# matches nothing, so the generator reports the count and emits nothing for it.
DEAD_VERB = "Use-quickly"

HEADER = """\
// Every loc in this cache whose menu says "{verb}".
//
// First written by tools/bank_import.py (2026-08-02); kept by hand. The tool
// stays for a new cache: its output, diffed against this file, shows the Bank
// locs the cache adds or drops.
//
// Where LostCity puts it: content. `interface_bank/scripts/bank_booth.rs2`
// binds `[oploc1,bankbooth]` and `[oploc2,bankbooth]`; the booths that belong
// to an area or a tutorial are bound in that area's own file
// (`tut_bank_booth.rs2`, `shantay_chest.rs2`, `misc_locs.rs2`, `gundai.rs2`).
// Every one of them is a NAME. There is no bank category in either tree.
//
// This tree answered it in C instead — `interaction_engine_loc` compared the
// loc's cache menu verb to "{verb}" and called `ToriRSServer_BankOpen` — which
// covered all {total} records without content saying anything, and was the last
// thing keeping `TORIRSSERVER_FALLBACK_OPLOC` alive. A script cannot read a menu
// verb (no opcode exposes one; a trigger's subject is a name or a category), so
// the verb is restated here as the list of records that carry it, derived from
// the cache rather than typed.
//
// Names, not a category: cache category 684 has 63 members and only 58 say
// "{verb}" (one of the others is the Grand Exchange wall), 237 has 44 members
// and only 11 do (33 say "Use"). Binding those ids would open the bank on 38
// records that never offered it. See the importer's docstring.
//
// {total} records, on the slot the cache puts the verb on: {slots}.
// "{dead}" — the other verb the C treated as a synonym — matches {dead_count}
// records in this cache and is emitted nowhere.
"""


def read_configs(content):
    """{loc: {key: value}}: every loc record osrs243's list names (its homes,
    docs/ORGANIZE.md), a trailing `//` comment cut."""
    records = {}
    current = None
    for line in config_text.revision_text(content, "osrs243", "loc").splitlines():
        match = re.match(r"^\[([^\]]+)\]$", line)
        if match:
            current = match.group(1)
            records[current] = {}
            continue
        if current is None or "=" not in line or line.startswith("//"):
            continue
        key, _, value = line.partition("=")
        value = value.split(" //", 1)[0].rstrip()
        records[current].setdefault(key, value)
    return records


def collect(records, verb):
    """name -> sorted list of op slots stating `verb`."""
    out = {}
    for name, record in records.items():
        slots = [s for s in range(1, 6) if record.get("op%d" % s) == verb]
        if slots:
            out[name] = slots
    return out


# ---------------------------------------------------------------------------
# Bank chests and deposit boxes (2026-11-28, docs/rsprox-analysis/
# missing_content_audit). Their verbs are "Use"/"Collect" and "Deposit", which
# other records share, so they are picked by verb AND the cache's own name:
#   name "Bank chest" (any case), op1 "Use"  -> ~openbank   (RSProx 4426 [874])
#   the same record's op3 "Collect"          -> ~bank_collect (4536 [668]: ge_collect)
#   name "...deposit box/chest/pot", "Deposit" -> ~bank_depositbox_open
#                                               (4033 [7728]: bank_depositbox 192)
# A (slot, record) some other script already binds is left to that script.
CHEST_NAME = re.compile(r"^bank chest$", re.I)
DEPOSIT_NAME = re.compile(r"deposit (box|chest|pot)$", re.I)
# The two outputs, found by the osrs243 world's script list (tools/world_lists.py).
CHEST_SPEC = "interface_bank/bank_chests.rs2"
BOOTHS_SPEC = "interface_bank/bank_booths.rs2"
HEADER_RE = re.compile(r"^\[(oploc[1-5]),([a-z0-9_]+)\]", re.M)

CHEST_HEADER = """\
// Every bank chest ("Bank chest": Use, Collect) and every deposit box, chest
// and pot ("Deposit") in this cache that no other script binds.
//
// First written by tools/bank_import.py (2026-08-02); kept by hand.
// Recorded: a chest's Use opens the bank (RSProx 4426 [874]), its Collect the
// collection box (4536 [668]); every deposit box opens interface 192 (4033
// [7728]). Found missing by docs/rsprox-analysis/missing_content_audit.
//
// {total} bindings.
"""


def existing_bindings(content, skip):
    """Every (trigger, subject) a script of any world's lists binds."""
    bound = set()
    for rel in world_lists.files(content, None, (".rs2",)):
        path = os.path.join(content, rel)
        if os.path.abspath(path) in skip:
            continue
        with open(path, errors="replace") as handle:
            for m in HEADER_RE.finditer(handle.read()):
                bound.add((m.group(1), m.group(2)))
    return bound


def render_chests(records, bound):
    rows = []
    for name in sorted(records):
        record = records[name]
        label = record.get("name", "")
        if re.fullmatch(r"loc_\d+", name):
            continue
        if CHEST_NAME.match(label) and record.get("op1") == "Use":
            rows.append(("oploc1", name, "~openbank;"))
            if record.get("op3") == "Collect":
                rows.append(("oploc3", name, "~bank_collect;"))
        elif DEPOSIT_NAME.search(label):
            for slot in range(1, 6):
                if record.get("op%d" % slot) == "Deposit":
                    rows.append(("oploc%d" % slot, name, "~bank_depositbox_open;"))
    rows = [r for r in rows if (r[0], r[1]) not in bound]
    body = [CHEST_HEADER.format(total=len(rows))]
    for trig, name, call in rows:
        body.append("\n[%s,%s] %s\n" % (trig, name, call))
    return "".join(body), len(rows)


def render(booths, dead_count):
    slots = collections.Counter()
    for name in booths:
        for slot in booths[name]:
            slots[slot] += 1
    total = len(booths)
    body = [
        HEADER.format(
            verb=BANK_VERB,
            total=total,
            dead=DEAD_VERB,
            dead_count=dead_count,
            slots=", ".join("op%d %d" % (s, slots[s]) for s in sorted(slots)),
        )
    ]
    for name in sorted(booths):
        for slot in booths[name]:
            body.append("\n[oploc%d,%s] ~openbank;\n" % (slot, name))
    return "".join(body)


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser()
    parser.add_argument("--content", default=os.path.join(here, "OSRS-Content", "osrs-content"))
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--report", action="store_true")
    parser.add_argument("--chests", action="store_true",
                        help="write only the osrs243 world's interface_bank/bank_chests.rs2 (bank chests and deposit "
                             "boxes no other script binds); with --check, compare it instead")
    args = parser.parse_args()

    if args.chests:
        records = read_configs(args.content)
        chest_path = world_lists.path(args.content, "osrs243", CHEST_SPEC)
        bound = existing_bindings(args.content, {os.path.abspath(chest_path)})
        chest_text, chest_count = render_chests(records, bound)
        if args.check:
            try:
                with open(chest_path) as handle:
                    same = handle.read() == chest_text
            except OSError:
                same = False
            if not same:
                print("bank_import: %s does not match -- re-run tools/bank_import.py --chests" % chest_path,
                      file=sys.stderr)
                return 1
            return 0
        with open(chest_path, "w") as handle:
            handle.write(chest_text)
        print("bank_import: wrote %d chest/deposit bindings to %s" % (chest_count, chest_path))
        return 0

    records = read_configs(args.content)
    booths = collect(records, BANK_VERB)
    dead = collect(records, DEAD_VERB)

    # A nameless record cannot be a trigger subject. `cachepack` writes
    # `loc_<id>` for one, and resolving that by id is the forbidden move, so it
    # would have to be reported and dropped. Measured today: none of them.
    nameless = sorted(n for n in booths if re.fullmatch(r"loc_\d+", n))
    if nameless:
        print(
            "bank_import: %d bank record(s) have no symbol and cannot be bound: %s"
            % (len(nameless), ", ".join(nameless)),
            file=sys.stderr,
        )
        return 1

    text = render(booths, len(dead))
    out_path = world_lists.path(args.content, "osrs243", BOOTHS_SPEC)

    if args.report:
        print("bank_import: %d records say %r" % (len(booths), BANK_VERB))
        print("bank_import: %d records say %r" % (len(dead), DEAD_VERB))
        counts = collections.Counter()
        for name in booths:
            for slot in booths[name]:
                counts[slot] += 1
        print("bank_import: slots %s" % dict(sorted(counts.items())))
        categories = collections.Counter(records[n].get("category", "-1") for n in booths)
        print("bank_import: cache categories %s" % categories.most_common())
        return 0
    if args.check:
        try:
            with open(out_path) as handle:
                on_disk = handle.read()
        except OSError:
            print("bank_import: %s is missing" % out_path, file=sys.stderr)
            return 1
        if on_disk != text:
            print(
                "bank_import: %s does not match the cache — re-run tools/bank_import.py"
                % out_path,
                file=sys.stderr,
            )
            return 1
        return 0

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as handle:
        handle.write(text)
    print("bank_import: wrote %d bindings over %d records to %s"
          % (sum(len(v) for v in booths.values()), len(booths), out_path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
