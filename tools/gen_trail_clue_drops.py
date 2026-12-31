#!/usr/bin/env python3
"""List the clue-scroll drops the pinned wiki corpus states that the hand-kept
table lacks, or rates differently.

Reads   OSRS-Content/osrs-content/wiki/monsters/*.wikitext
        OSRS-Content/osrs-content/pack/osrs243/npc.pack   (id -> gameval)
        the osrs243 world's trail_clue_drops.dbrow (minigames/game_trail), the
        file pack/osrs243/dbrow.packsources names

The table was first written by this tool (2026-08-20, last run 2026-12-17)
and is kept by hand: the tool never writes it. Run it for a new cache or a new
wiki snapshot and fold the rows it prints into the table by hand.

WHY THIS EXISTS
---------------
`drop_tables/osrs243/shared_droptables.rs2` §2 records that `~trail_*cluedrop`
was deleted from all 21 LostCity sites, deliberately: "a stub that drops a clue
scroll nothing can read is worse than no clue at all", with a note that the
sites are recoverable. Clues are readable now (queue slices A1-A5), so the
drops come back — but not from those 21 sites, because this tree has something
better pinned already.

The OSRS Wiki states clue drops with a dedicated template,
`{{DropsLineClue|type=<tier>|rarity=A/B}}`, and this repo's `wiki/monsters/`
corpus holds 978 monster pages carrying 346 of them across 260 monsters. Those
are the real per-npc rates, per tier, from the source the rest of the drop
tables in this tree already cite.

THE JOIN IS BY ID
-----------------
Same rule as tools/wiki_droptable.py (tools/wiki_npc_join.py): a page speaks
for every npc whose id, its pin in pack/osrs243/npc.pack, one of the page's
infobox versions lists. Never by name. (The per-npc stats ledgers that once
recorded this join for a roster of 1,700 npcs were deleted on 2026-12-17; the
id join gives the same page for every npc they named, and joins the npcs they
did not cover.)

KNOWN COARSENESS, stated rather than hidden
-------------------------------------------
A wiki page can describe several npc records (Hobgoblin is armed and unarmed;
Guard is several) and a clue line can sit under a `dropversion` that applies to
only some of them. This applies a page's clue drops to EVERY gameval sourced
from that page. The alternative is modelling drop versions, which the whole
`wiki_*` table family does not do either (see any of its headers). It makes a
handful of npcs drop a clue their wiki variant does not; it never invents a
rate and never moves one between tiers.

  python3 tools/gen_trail_clue_drops.py
"""

import argparse
import collections
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import config_text  # noqa: E402
import wiki_npc_join  # noqa: E402
import world_lists  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = os.path.join(ROOT, "OSRS-Content", "osrs-content")
MONSTERS = os.path.join(CONTENT, "wiki", "monsters")
# The table, found by the world's list (tools/world_lists.py).
OUT_SPEC = "minigames/game_trail/trail_clue_drops.dbrow"

TIERS = {"beginner": 0, "easy": 1, "medium": 2, "hard": 3, "elite": 4, "master": 5}
CLUE_RE = re.compile(r"\{\{DropsLineClue\|([^}]*)\}\}")


def load_title_to_gamevals():
    """page file stem -> [gameval]: the npcs whose osrs243 id the page's
    infobox lists (wiki_npc_join), keyed as collect() names a page (its
    wiki/monsters/ file name, wiki_fetch.safe_filename)."""
    out = {}
    for title, gamevals in wiki_npc_join.gamevals_by_title(CONTENT).items():
        stem = re.sub(r"[^A-Za-z0-9._ -]", "_", title).strip()
        out.setdefault(stem, []).extend(gamevals)
    return out


def parse_rate(raw):
    """`1/128` -> 128. Returns None for anything not a plain 1-in-N."""
    raw = raw.strip()
    match = re.match(r"^1\s*/\s*([0-9]+)$", raw)
    if match:
        return int(match.group(1))
    # A few pages write `2/128`; express as the nearest 1-in-N so the roller
    # stays a single `random(N) = 0`, and report it so the rounding is visible.
    match = re.match(r"^([0-9]+)\s*/\s*([0-9]+)$", raw)
    if match and int(match.group(1)) > 0:
        return max(1, round(int(match.group(2)) / int(match.group(1))))
    return None


def collect():
    titles = load_title_to_gamevals()
    rows = {}
    unjoined = collections.Counter()
    odd_rates = []
    for path in sorted(glob.glob(os.path.join(MONSTERS, "*.wikitext"))):
        title = os.path.splitext(os.path.basename(path))[0]
        text = open(path, encoding="utf-8", errors="replace").read()
        found = CLUE_RE.findall(text)
        if not found:
            continue
        gamevals = titles.get(title)
        if not gamevals:
            unjoined[title] = len(found)
            continue
        for body in found:
            fields = {}
            for part in body.split("|"):
                if "=" in part:
                    key, value = part.split("=", 1)
                    fields[key.strip()] = value.strip()
            tier = TIERS.get(fields.get("type", "").lower())
            if tier is None:
                continue
            rate = parse_rate(fields.get("rarity", ""))
            if rate is None:
                odd_rates.append((title, fields.get("rarity", "")))
                continue
            if fields.get("rarity", "").strip() != "1/%d" % rate:
                odd_rates.append((title, fields.get("rarity", "")))
            for gameval in gamevals:
                key = (gameval, tier)
                # The rarest statement wins when a page states one twice: a
                # duplicate is a per-version repeat, not two chances.
                if key not in rows or rate > rows[key]:
                    rows[key] = rate
    return rows, unjoined, odd_rates


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    table = world_lists.path(CONTENT, "osrs243", OUT_SPEC)
    have = {}
    with open(table, encoding="utf-8") as handle:
        for line in handle:
            match = re.match(r"^data=drop,([A-Za-z0-9_]+),(\d+),(\d+)\s*$", line)
            if match:
                have[(match.group(1), int(match.group(2)))] = int(match.group(3))

    rows, unjoined, odd_rates = collect()
    tiers = {tier: name for name, tier in TIERS.items()}
    missing = 0
    differing = 0
    for (gameval, tier), rate in sorted(rows.items()):
        if (gameval, tier) not in have:
            missing += 1
            print("missing   data=drop,%s,%d,%d   (%s 1/%d)" % (gameval, tier, rate, tiers[tier], rate))
        elif have[(gameval, tier)] != rate:
            differing += 1
            print("differs   data=drop,%s,%d,%d   (table 1/%d, wiki 1/%d)"
                  % (gameval, tier, rate, have[(gameval, tier)], rate))
    print("gen_trail_clue_drops: %d row(s) in the table; the wiki states %d, %d missing, %d at another rate"
          % (len(have), len(rows), missing, differing))
    print("  unjoined pages: %d, rounded rates: %d" % (len(unjoined), len(set(odd_rates))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
