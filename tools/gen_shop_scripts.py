#!/usr/bin/env python3
"""
gen_shop_scripts — author one `.rs2` + one `.inv` for each NEW shop from the catalogue.

    tools/gen_shop_catalog.py --write     # wiki/shop_catalog.csv, shop_stock.csv
    tools/wiki_shop_owners.py --write     # wiki/shop_owners.csv
    tools/gen_shop_inv_map.py --write     # wiki/shop_inv_map.tsv (hand-reviewed)
    tools/gen_shop_scripts.py --write     # this — one file pair per ready shop

See docs/SHOPS_PLAN.md §4. Every shop this writes calls the shared
`~openshop` proc in the osrs243 world's shop/shop.rs2 — this tool never
authors shop mechanics, only the per-shop facts: which npc opens it, what
inv backs it, its three multipliers, its title, its stock.

## What counts as ready

A shop generates only when every one of these holds; anything else is
skipped and counted in the report, never silently dropped or guessed:

  * not a duplicate of another catalogued table (`duplicate_of` empty)
  * an inv binding marked verified. A multi-table page's 2nd+/3rd+ section
    (`__N` in the shop key: conditional/account-mode sub-stocks such as
    skillcape tiers and GIM variants) has one only where
    gen_shop_inv_map.py's skillcape-naming derivation matched it
    (docs/SHOPS_PLAN.md §8)
  * all three price multipliers present (a coin shop, not a token shop)
  * every stock line resolved with no review flag
  * at least one owner npc gameval is spawned in this world, unless the shop
    is explicitly listed as quest-gated and opened by a hand-authored handler
  * `shop_inv_map.tsv` marks its cache inv binding `verified`
  * that cache inv is not already claimed by an earlier shop in this run
    (a real collision in the map — logged, first claim wins)
  * the wiki stock table fits the cache inv's slot count (§2.4 of the plan)
  * every live owner gameval's `[opnpc3,<gameval>]` trigger is either absent
    from the tree, or is a bare "nothing to trade" stub this tool can safely
    replace (see `patch_stub` below) — anything else (quest-gated dialogue,
    a second copy of the same gameval) is left alone and the shop is skipped

## What gets written

    <shop_key>.rs2 and <shop_key>.inv of the feature shop/<area> in the osrs243
    world, each named by the world's list (script.packsources, inv.packsources)

A new shop's files go where tools/content_layout.py home() puts them, and get
their list lines. `<area>` is the wiki's `location=`, slugged, purely for
navigability — it carries no semantics and a shop never needs to find another
by it.

## A first version only

This tool is used up front and for shops Jagex releases; the files it writes
are hand-maintained afterwards (the owner's rule for every generator). Every
output opens with `// First written by tools/gen_shop_scripts.py (<date>);
kept by hand — see docs/SHOPS_PLAN.md §4.`, and a shop one of whose two files
exists is kept by hand: it is left alone (never rewritten, its open call never
refreshed) and its inv stays claimed. The 615 shops in the tree were first
written 2026-08-13; the map editor's Shop panel edits them
(src/editor/editor_shop.h), recognising a shop by its shape, not by this line.
"""

from __future__ import annotations

import argparse
import csv
import collections
import datetime
import os
import re
import sys

import config_text
import content_layout
import world_lists

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")
WIKI = os.path.join(CONTENT, "wiki")
CATALOG = os.path.join(WIKI, "shop_catalog.csv")
STOCK = os.path.join(WIKI, "shop_stock.csv")
OWNERS = os.path.join(WIKI, "shop_owners.csv")
INV_MAP = os.path.join(WIKI, "shop_inv_map.tsv")
WORLD = "osrs243"

def first_written_mark(date: str) -> str:
    """Line 1 of both files of a shop this tool writes on `date` (ISO)."""
    return f"// First written by tools/gen_shop_scripts.py ({date}); kept by hand — see docs/SHOPS_PLAN.md §4."

# A shop priced in something other than coins (the catalogue's `currency`
# column) opens through ~openshop_currency with the obj a purchase takes.
# Recorded currencies (RSProx: TokKul, trade sticks, mermaid tears, Hallowed
# marks) and the rest the catalogue names that are objs. A currency that is
# not an obj (points, NMZ, League Points) is skipped and counted: those shops
# are not shopmain shops paid from the backpack.
CURRENCY_OBJS: dict[str, str] = {
    "": "coins",
    "Coins": "coins",
    "Tokkul": "tzhaar_token",
    "Trading sticks": "village_trade_sticks",
    "Golden nugget": "motherlode_nugget",
    "Mermaid's tear": "fossil_mermaid_tear",
    "Hallowed mark": "hallowed_mark",
    "Stardust": "star_dust",
    "Unidentified minerals": "mguild_minerals",
    "Mark of grace": "grace",
}

STUB_MES_RE = re.compile(r'^\s*mes\("[^"]*nothing to trade[^"]*"\);\s*$', re.IGNORECASE)

# These shops are intentionally opened by quest-state handlers rather than a
# raw owner NPC trigger.  The wiki owner crawl sees pre-quest and cutscene
# variants as spawned owners; binding op3 to those variants would expose the
# shop before its post-quest reward dialogue.  An empty override is therefore
# meaningful: emit the reusable open label/inventory, but no NPC trigger.
QUEST_GATED_OWNER_OVERRIDES: dict[str, list[str]] = {
    "razmire_general_store": [],
    "tamayus_spear_stall__1": [],
    "tiadeches_karambwan_stall": [],
    # The Fremennik Isles: Vanligga sells contraband yak produce only to a
    # player who refunded her window tax (fris_tax.rs2 opens the label).
    "contraband_yak_produce": [],
    # The Lost Tribe: Nardok refuses a surface-dweller before the treaty
    # (RSProx index 4454 [1092], Trade); losttribe_tunnels.rs2 opens the label.
    "nardoks_bone_weapons": [],
    # Fadli's shop is his op5 "Buy" and a Talk-to branch, not op3 (op3 is
    # his bank); duel_staff.rs2 calls the label from both.
    "fadli": [],
}

# Reviewed corrections to a catalogue row, each a fact checked against the
# wiki page or the cache, applied before the gates below. Keyed by shop_key.
#   not_duplicate  gen_shop_catalog.py folds tables with identical stock into
#                  one, which is wrong when two different owners sell the same
#                  lines: Fadli's rotten tomato is not Pelters' Veg Stall, and
#                  Tostig's three ales are not the Dancing Donkey's beer.
#   inv            the cache inv, where shop_inv_map.tsv has no verified row.
#   owners         the owner gamevals to bind op3 on, replacing the crawl's.
#   stock_obj      {slot: obj gameval} for a line the name match left in review.
#   drop_slots     lines the cache inv has no room for, with the reason.
#   shop_name / location   the storefront title and the area folder.
CATALOG_OVERRIDES: dict[str, dict] = {
    # The catalogue lists the page twice and marks the second a duplicate of
    # the first under the same key, so the surviving row is the duplicate.
    "gem_trader": {"not_duplicate": True, "shop_name": "Gem Trader.", "location": "Al Kharid"},
    "fadli": {"not_duplicate": True, "shop_name": "Shop of Distaste", "location": "Al Kharid"},
    # Tostig runs The Toad and Chicken (Burthorpe); death_pub is that pub's
    # 3-slot inv ("death" is Death Plateau's prefix, as death_generalshop).
    "tostig": {"not_duplicate": True, "inv": "death_pub", "shop_name": "The Toad and Chicken",
               "location": "Burthorpe"},
    # Thessalia (Varrock): clotheshop is LostCity's binding for her, 14 slots.
    # The spawned npc is the multinpc base `thessalia`, which the rest of her
    # dialogue (areas/area_varrock/osrs243/thessalia.rs2) binds as well.
    "thessalias_fine_clothes": {"inv": "clotheshop", "owners": ["thessalia"], "location": "Varrock"},
    # "Beach boxing gloves (pink)" is beachparty_boxinggloves_purple in this
    # cache (11706, displayed pink); the yellow line resolved correctly.
    "diangos_toy_store": {"stock_obj": {6: "beachparty_boxinggloves_yellow", 7: "beachparty_boxinggloves_purple"}},
    # wine_merchant is 4 slots; the wiki's 5th line, the jug of vinegar, is
    # sold during Rag and Bone Man II by Fortunato's own dialogue
    # (quest_ragandboneman/osrs243/ragandboneman_fortunato.rs2).
    "wine_shop": {"drop_slots": {5}},
}


def apply_override(shop_key: str, shop: dict, stock_rows: list[dict]) -> tuple[dict, list[dict]]:
    o = CATALOG_OVERRIDES.get(shop_key)
    if not o:
        return shop, stock_rows
    shop = dict(shop)
    if o.get("not_duplicate"):
        shop["duplicate_of"] = ""
    for k in ("shop_name", "location"):
        if k in o:
            shop[k] = o[k]
    # A page catalogued twice under one key carries its stock twice.
    seen: set[str] = set()
    rows = []
    for r in stock_rows:
        if r["slot"] in seen or int(r["slot"]) in o.get("drop_slots", ()):
            continue
        seen.add(r["slot"])
        r = dict(r)
        if int(r["slot"]) in o.get("stock_obj", {}):
            r["obj_gameval"] = o["stock_obj"][int(r["slot"])]
            r["review"] = ""
        rows.append(r)
    shop["lines"] = str(len(rows))
    shop["lines_needing_review"] = str(sum(1 for r in rows if r.get("review")))
    return shop, rows


def slug(text: str) -> str:
    text = text.lower().replace("'", "")
    text = re.sub(r"[^a-z0-9]+", "_", text)
    return text.strip("_") or "misc"


# ------------------------------------------------------------------
# Load the pipeline's own output
# ------------------------------------------------------------------


def load_catalog() -> dict[str, dict]:
    with open(CATALOG, newline="", encoding="utf-8") as f:
        return {r["shop_key"]: r for r in csv.DictReader(f)}


def load_stock() -> dict[str, list[dict]]:
    out: dict[str, list[dict]] = collections.defaultdict(list)
    with open(STOCK, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            out[row["shop_key"]].append(row)
    return out


def load_owners() -> dict[str, list[dict]]:
    out: dict[str, list[dict]] = collections.defaultdict(list)
    with open(OWNERS, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            if row["spawned"] == "yes":
                out[row["shop_key"]].append(row)
    return out


def load_inv_map() -> dict[str, dict]:
    with open(INV_MAP, newline="", encoding="utf-8") as f:
        return {r["shop_key"]: r for r in csv.DictReader(f, delimiter="\t") if r["shop_key"]}


def load_inv_sizes() -> dict[str, int]:
    sizes: dict[str, int] = {}
    name = None
    # every inv record osrs243's list names (its homes, docs/ORGANIZE.md)
    for line in config_text.revision_text(CONTENT, "osrs243", "inv").splitlines():
        line = line.split("//", 1)[0].strip()
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
        elif line.startswith("size=") and name:
            sizes[name] = int(line[5:])
    return sizes


# ------------------------------------------------------------------
# Trigger-stub scan: is `[opnpc3,<gameval>]` free to take over?
# ------------------------------------------------------------------


CALL_RE = re.compile(r"^@(\w+);$")


def find_opnpc3_blocks(gameval: str) -> list[tuple[str, int, int, bool]]:
    """Every `[opnpc3,<gameval>]` trigger in the tree: (path, start_line,
    end_line, inline).

    Two shapes content uses for a one-line trigger, both seen in this tree's
    own shop stubs:

        [opnpc3,bob]                       (block form — bob.rs2)
        ~chatnpc(...);
        mes("...nothing to trade...");

        [opnpc3,generalshopkeeper2] @generalshop_trade_stub;   (inline —
                                                          generalshop.rs2)

    `inline=True` means the header line itself carries the whole body after
    the `]`; `inline=False` means the body is every line up to the next
    `[...]` header, matching `find_opnpc3_blocks`'s original block-only
    behaviour. Missing the inline shape was a real bug (2026-08-13): four
    `generalshop.rs2` triggers are inline, `line.strip() != header` never
    matched them, so they read as "no existing trigger" and a freshly
    generated file declared the same `[opnpc3,...]` a second time — the
    duplicate `make torirsserver-scripts` caught.
    """
    header = f"[opnpc3,{gameval}]"
    hits: list[tuple[str, int, int, bool]] = []
    for rel in world_lists.files(CONTENT, None, (".rs2",)):
        path = os.path.join(CONTENT, rel)
        lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
        for i, line in enumerate(lines):
            stripped = line.strip()
            if stripped == header:
                j = i + 1
                while j < len(lines) and not (
                    lines[j].startswith("[") and lines[j].rstrip().endswith("]")
                ):
                    j += 1
                hits.append((path, i, j, False))
            elif stripped.startswith(header + " ") or stripped.startswith(header + "\t"):
                hits.append((path, i, i + 1, True))
    return hits


def shop_file(area: str, name: str) -> str:
    """A shop's file: where the world's lists name it, or (a new shop) where
    content_layout.home() puts it."""
    found = world_lists.find_all(CONTENT, WORLD, f"shop/{area}/{name}")
    assert len(found) <= 1, found
    rel = found[0] if found else content_layout.home(f"shop/{area}", WORLD, name)
    return os.path.join(CONTENT, rel)


def add_to_list(kind: str, path: str) -> None:
    """Name a file this tool wrote in pack/<WORLD>/<kind>.packsources, in its
    sorted place (a file it names already is left alone)."""
    rel = os.path.relpath(path, CONTENT).replace(os.sep, "/")
    lst = os.path.join(CONTENT, "pack", WORLD, f"{kind}.packsources")
    with open(lst, encoding="utf-8", newline="") as fh:
        lines = fh.read().split("\n")
    entries = [i for i, s in enumerate(lines) if s.strip() and not s.strip().startswith(world_lists.COMMENT)]
    if any(lines[i].strip() == rel for i in entries):
        return
    at = next((i for i in entries if lines[i].strip() > rel), (entries[-1] + 1) if entries else len(lines))
    lines.insert(at, rel)
    with open(lst, "w", encoding="utf-8", newline="") as fh:
        fh.write("\n".join(lines))
    world_lists._listed.cache_clear()


def find_label_body(lines: list[str], name: str) -> list[str] | None:
    """The body of `[label,name]` or `[proc,name]` in `lines`, or None."""
    for i, line in enumerate(lines):
        stripped = line.strip()
        if stripped in (f"[label,{name}]", f"[proc,{name}]") or re.match(
            rf"^\[proc,{re.escape(name)}\]\(", stripped
        ):
            j = i + 1
            while j < len(lines) and not (lines[j].startswith("[") and lines[j].rstrip().endswith("]")):
                j += 1
            return lines[i + 1 : j]
    return None


def stub_body_ok(lines: list[str], body: list[str]) -> bool:
    """A block is a stub this tool may take over when its last non-blank line
    is either a bare `mes("...nothing to trade...")`, or a call to a label
    whose own body (one level of indirection, checked in the same file) is
    exactly that. The second case is `generalshop.rs2`'s shape:
    `@generalshop_trade_stub;` where `[label,generalshop_trade_stub]`'s whole
    body is the mes() line."""
    last = next((ln for ln in reversed(body) if ln.strip()), "")
    if STUB_MES_RE.match(last):
        return True
    m = CALL_RE.match(last.strip())
    if not m:
        return False
    target = find_label_body(lines, m.group(1))
    if target is None:
        return False
    target_last = next((ln for ln in reversed(target) if ln.strip()), "")
    return bool(STUB_MES_RE.match(target_last))


def patch_stub(path: str, start: int, end: int, inline: bool, replacement_call: str) -> bool:
    """Replace a stub's trailing `mes(...)` (or, for the indirect shape, the
    whole `[opnpc3,...]` line) with a call to the new shop's open label.
    `stub_body_ok` is the check that must have already passed; this function
    trusts it and only re-derives which physical line to rewrite."""
    lines = open(path, encoding="utf-8").read().split("\n")
    if inline:
        gameval = re.match(r"^\[opnpc3,(\w+)\]", lines[start].strip()).group(1)
        lines[start] = f"[opnpc3,{gameval}] {replacement_call}"
        open(path, "w", encoding="utf-8").write("\n".join(lines))
        return True
    body = lines[start + 1 : end]
    last_i = len(body) - 1
    while last_i >= 0 and not body[last_i].strip():
        last_i -= 1
    if last_i < 0:
        return False
    if STUB_MES_RE.match(body[last_i]):
        body[last_i] = replacement_call
    else:
        m = CALL_RE.match(body[last_i].strip())
        if not m:
            return False
        target = find_label_body(lines, m.group(1))
        if target is None:
            return False
        # The call target's own body still says "nothing to trade" and may be
        # shared by other npcs (generalshop_trade_stub is); leave it alone and
        # just stop routing *this* trigger through it.
        body[last_i] = replacement_call
    lines[start + 1 : end] = body
    open(path, "w", encoding="utf-8").write("\n".join(lines))
    return True


# ------------------------------------------------------------------
# Content emission
# ------------------------------------------------------------------


def render_inv(shop_key: str, shop: dict, stock_rows: list[dict], cache_inv: str, mark: str) -> str:
    lines = [
        mark,
        f"// {shop['shop_name']}",
        f"// https://oldschool.runescape.wiki/w/{shop['page_title'].replace(' ', '_')}",
        f"// Wiki revision {shop['revid']}, scraped {shop['fetch_date']}.",
        f"[{cache_inv}]",
        "scope=shared",
        "restock=yes",
        # Every shop stacks, general store or not. A shop's stock line is a
        # *count*, not a pile of physical items: the wiki writes "Bronze axe
        # x10" for a shop that has never held ten cells, and OSRS itself
        # merges a sold-back axe into the line it already shows. Without this
        # an unstackable item has nowhere to go — `inv_itemspace` asks for one
        # free slot per unit, and a specialty shop's cache inv is sized to its
        # stock table exactly (Bob's is 7 slots for 7 lines), so every sale to
        # every non-general shop died on "The shop has run out of space."
        # LostCity states `stackall=yes` on all 121 of its shop invs for the
        # same reason.
        "stackall=yes",
    ]
    # `allstock` is the *acceptance* rule and stays general-store-only: a
    # general store "usually accept[s] all tradeable items", a specialty shop
    # buys only what it already stocks
    # (https://oldschool.runescape.wiki/w/General_store,
    # https://oldschool.runescape.wiki/w/Shop). It also gates the one-per-minute
    # destock of a line the shop never had a baseline for.
    if shop.get("special", "").lower() == "general store":
        lines.append("allstock=yes")
    for i, row in enumerate(stock_rows, start=1):
        lines.append(f"stock{i}={row['obj_gameval']},{row['stock']},{row['restock']}")
    lines.append("")
    return "\n".join(lines)


def render_rs2(
    shop_key: str,
    shop: dict,
    owner_gamevals: list[str],
    fresh_gamevals: list[str],
    cache_inv: str,
    mark: str,
) -> str:
    """`fresh_gamevals` (a subset of `owner_gamevals`) get a `[opnpc3,...]`
    trigger declared here. The rest already have one — an existing "nothing to
    trade" stub this run's `patch_stub` rewrote in place to call this shop's
    open label directly — and declaring it a second time here would be the
    same trigger bound twice (a real duplicate the compiler warns about and
    silently resolves by last-compiled-wins, not a state to ship)."""
    label = f"{shop_key}_open"
    title = shop["shop_name"].replace('"', "'")
    # The owner line of the citation header. It sat in render_inv, which has
    # no owners and never used it, so both renderers raised NameError
    # (render_inv on `owner_gamevals`, this one on `owner_note`) and --write
    # could not run; the ToriRSEd shop builder (src/editor/editor_shop.c)
    # matches this output byte for byte (test-editor-shop-quest).
    owner_note = (
        f"Owner: {', '.join(owner_gamevals)}."
        if owner_gamevals
        else "Owner access: quest-gated by hand-authored dialogue."
    )
    triggers = "\n".join(f"[opnpc3,{g}] @{label};" for g in fresh_gamevals)
    patched_note = (
        f"// {', '.join(sorted(set(owner_gamevals) - set(fresh_gamevals)))} already had an "
        f"[opnpc3] trade stub — that trigger now calls @{label} in place.\n"
        if set(owner_gamevals) - set(fresh_gamevals)
        else ""
    )
    lines = [
        mark,
        f"// {shop['shop_name']}",
        f"// https://oldschool.runescape.wiki/w/{shop['page_title'].replace(' ', '_')}",
        f"// Wiki revision {shop['revid']}, scraped {shop['fetch_date']}.",
        f"// {owner_note} "
        f"{'Members. ' if shop.get('members', '').lower().startswith('y') else ''}"
        f"{shop.get('special', '')}.",
        patched_note.rstrip("\n"),
        "",
        triggers,
        "",
        f"[label,{label}]",
        open_call(shop, cache_inv),
        "",
    ]
    return "\n".join(l for l in lines if l is not None)


def open_call(shop: dict, cache_inv: str) -> str:
    """The one line that opens the shop: ~openshop for coins,
    ~openshop_currency with the currency obj for anything else."""
    title = shop["shop_name"].replace('"', "'")
    args = f'{cache_inv}, {shop["buymultiplier"]}, {shop["sellmultiplier"]}, {shop["delta"]}, "{title}"'
    currency = CURRENCY_OBJS[shop.get("currency", "")]
    if currency == "coins":
        return f"~openshop({args});"
    return f"~openshop_currency({args}, {currency});"


def call_for_stub(shop_key: str) -> str:
    return f"@{shop_key}_open;"


# ------------------------------------------------------------------
# The pass
# ------------------------------------------------------------------


def run(write: bool) -> None:
    mark = first_written_mark(datetime.date.today().isoformat())
    catalog = load_catalog()
    stock = load_stock()
    owners = load_owners()
    inv_map = load_inv_map()
    sizes = load_inv_sizes()

    skipped = collections.Counter()
    claimed_invs: dict[str, str] = {}
    generated: list[str] = []
    kept_by_hand: list[str] = []

    for shop_key in sorted(catalog):
        shop, shop_stock = apply_override(shop_key, catalog[shop_key], stock.get(shop_key, []))
        override = CATALOG_OVERRIDES.get(shop_key, {})

        if shop["duplicate_of"]:
            skipped["duplicate"] += 1
            continue
        # A `__N` key is not, on its own, a reason to skip — `__1` (the base
        # table) is an ordinary shop that happens to share its page with a
        # conditional sub-stock, and generates exactly like any other shop.
        # A `__2`/`__3` sub-table only reaches here with a *verified* binding
        # if `gen_shop_inv_map.py`'s skillcape-naming derivation matched it
        # (docs/SHOPS_PLAN.md §8) — everything else stays gated by "inv
        # binding not verified" below, same as a single-table shop would be.
        if not (shop["sellmultiplier"] and shop["buymultiplier"] and shop["delta"]):
            skipped["not coin-priced"] += 1
            continue
        if shop.get("currency", "") not in CURRENCY_OBJS:
            skipped[f"currency '{shop['currency']}' is not an obj"] += 1
            continue
        if int(shop["lines_needing_review"]) or not int(shop["lines"]):
            skipped["stock has unreviewed lines"] += 1
            continue

        discovered_owners = sorted({o["npc_gameval"] for o in owners.get(shop_key, [])})
        live_owners = QUEST_GATED_OWNER_OVERRIDES.get(shop_key, override.get("owners", discovered_owners))
        if not live_owners and shop_key not in QUEST_GATED_OWNER_OVERRIDES:
            skipped["no spawned owner"] += 1
            continue

        binding = inv_map.get(shop_key)
        if "inv" in override:
            binding = {"confidence": "verified", "cache_inv": override["inv"]}
        if not binding or binding["confidence"] != "verified" or not binding["cache_inv"]:
            skipped["inv binding not verified"] += 1
            continue
        cache_inv = binding["cache_inv"]

        # Written before (by this tool or by hand) and kept by hand since: left
        # alone, never rewritten, and — critically — not something to re-scan
        # for a "bare stub" to patch. The stub this shop's first run patched
        # now ends in its own `@..._open;` call, which no longer looks like a
        # stub to the scan below.
        area = slug(shop.get("location") or "misc")
        rs2_path = shop_file(area, f"{shop_key}.rs2")
        inv_path = shop_file(area, f"{shop_key}.inv")
        if os.path.exists(rs2_path) or os.path.exists(inv_path):
            claimed_invs[cache_inv] = shop_key
            kept_by_hand.append(shop_key)
            continue

        if cache_inv in claimed_invs:
            skipped[f"inv '{cache_inv}' already claimed by {claimed_invs[cache_inv]}"] += 1
            continue

        rows = [r for r in shop_stock if r["obj_gameval"]]
        if len(rows) != int(shop["lines"]):
            skipped["some stock lines have no obj_gameval"] += 1
            continue
        # A stock line the wiki gave no restock rate for would be written as
        # `stockN=obj,count,` and the server pack refuses the whole inv band
        # ("inv.stock: value(s) not written"). Not guessed: the shop waits.
        if any(not str(r.get("restock", "")).strip() for r in rows):
            skipped["some stock lines have no restock rate"] += 1
            continue
        size = sizes.get(cache_inv)
        if size is None:
            skipped[f"inv '{cache_inv}' has no cache size"] += 1
            continue
        if len(rows) > size:
            skipped[f"stock ({len(rows)}) exceeds inv '{cache_inv}' size ({size})"] += 1
            continue

        # Every live owner's op3 trigger must be free — absent, or a stub this
        # tool can safely replace. One unsafe/ambiguous owner blocks the whole
        # shop rather than binding only some of its staff. `fresh` gamevals
        # (no existing trigger at all) get one declared in the new file;
        # `patched` ones keep their existing trigger, rewritten in place to
        # call the same label — declaring both would bind op3 twice.
        patches: list[tuple[str, int, int, bool]] = []
        fresh: list[str] = []
        patched_gamevals: list[str] = []
        blocked = False
        for gameval in live_owners:
            hits = find_opnpc3_blocks(gameval)
            if len(hits) == 0:
                fresh.append(gameval)
                continue
            if len(hits) > 1:
                skipped[f"[opnpc3,{gameval}] appears in >1 file"] += 1
                blocked = True
                break
            path, start, end, inline = hits[0]
            lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
            body = [lines[start].split("]", 1)[1].strip()] if inline else lines[start + 1 : end]
            if not stub_body_ok(lines, body):
                skipped[f"[opnpc3,{gameval}] is not a bare trade stub"] += 1
                blocked = True
                break
            patches.append((path, start, end, inline))
            patched_gamevals.append(gameval)
        if blocked:
            continue

        claimed_invs[cache_inv] = shop_key
        generated.append(shop_key)

        if not write:
            continue

        os.makedirs(os.path.dirname(rs2_path), exist_ok=True)
        os.makedirs(os.path.dirname(inv_path), exist_ok=True)
        open(rs2_path, "w", encoding="utf-8").write(
            render_rs2(shop_key, shop, live_owners, fresh, cache_inv, mark)
        )
        config_text.write_config(inv_path, render_inv(shop_key, shop, rows, cache_inv, mark))
        add_to_list("script", rs2_path)
        add_to_list("inv", inv_path)
        for path, start, end, inline in patches:
            ok = patch_stub(path, start, end, inline, call_for_stub(shop_key))
            if not ok:
                print(f"warning: {path}: stub patch expected but did not apply "
                      f"(re-scan drifted?) for {shop_key}", file=sys.stderr)

    print(
        f"{len(generated)} new shop(s) written"
        + (" (dry run)" if not write else "")
        + f", {len(kept_by_hand)} kept by hand (left alone)"
    )
    for reason, count in skipped.most_common():
        print(f"  {count:4d}  skipped: {reason}")
    if generated:
        inv_of = {k: i for i, k in claimed_invs.items()}
        print("\ngenerated:")
        for k in generated:
            print(f"  {k} -> {inv_of.get(k, '?')}")


def main() -> None:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--write", action="store_true",
                    help="write the new shops' files and patch stubs (default: report only)")
    args = ap.parse_args()
    run(args.write)


if __name__ == "__main__":
    main()
