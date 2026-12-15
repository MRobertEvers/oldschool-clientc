#!/usr/bin/env python3
"""Rebuild the world's `.spawn` roster from an external spawn dump.

    RMV=~/Documents/git_repos/rs-map-viewer
    tools/gen_spawns.py \
        --content OSRS-Content/osrs-content \
        --npc-json  $RMV/src/mapviewer/data/npc/npc-spawns-osrs.json \
        --obj-json  $RMV/src/mapviewer/data/obj/obj-spawns.json \
        --out OSRS-Content/osrs-content/server/scripts/osrs243/areas/world/configs \
        --report /tmp/spawn_report.txt \
        --source "dennisdev/rs-map-viewer"

The committed tree is this dump's output (docs/ITEM_AND_NPCS.md section 7).
xrsps-typescript's server/data/npc-spawns.json is NOT the same roster: its
Varrock guards are already other ids, so 38 npc rules match nothing there and
the run refuses to write.

An OldSchool cache holds no spawns — where an npc stands and what lies on the
ground is server state, so it has to come from outside the cache and then be
*checked against* it. That check is the whole point of this script, and
docs/ITEM_AND_NPCS.md is the long form of why.

A dump carries bare ids. This tree does not: a spawn names its npc, resolved
through `configs/osrs243/all.<type>.compack`. Rewriting an id as a name is what makes a
cache bump visible, because an id that has been reallocated between the dump's
revision and this one stops meaning what the dump thought it meant --- and the
dump's own `name` field is the second opinion that catches it.

Rules, in the order they run:

  1. **The id must exist** in this cache's config table. An id past the end is
     dropped, named in the report. So is an id whose symbol the table still
     lists but whose record this cache deleted (`configs/osrs243/all.npc` has no block
     for it): rev 242 deleted the Lumbridge tutors that way.
  2. **The name must agree**, comparing case- and punctuation-insensitively and
     following `multinpc` chains --- a spawn of a multinpc *base* is correct and
     legitimately reports the display name of whichever variant is live, so the
     base's whole reachable name set is what the dump is checked against.
     Disagreement is `drift`: the id now names a different creature. Dropped.
  3. **A record with no name anywhere** (no `name=`, no named variant) has
     nothing to contradict and is kept, counted separately.
  4. **The map square must exist** under `maps/`. A spawn on a square this cache
     does not ship has no terrain to stand on. Dropped.
  5. Level must be 0..3; exact duplicates collapse.

Ground objs are the weak half and the report says so out loud: the obj dump
carries no name, so rule 2 cannot run on it and only rule 1 does.

Output is one file per map square, `m<mx>_<mz>.spawn`, holding that square's
`==== NPC ====` and `==== OBJ ====` sections in the grammar
`src/torirsserver/torirs_server_content.c` reads. Files are rewritten wholesale: the
directory is cleared of `.spawn` first, so a spawn that leaves the dump leaves
the tree.
"""

import argparse
import collections
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import name_ids  # noqa: E402  (tools/name_ids.py)

import config_text


# ---------------------------------------------------------------- cache side


def load_compack(path):
    """`configs/osrs243/all.<type>.compack` --- `id=name`, the id authority."""
    out = {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            if not line or line.startswith("//"):
                continue
            ident, name = line.split("=", 1)
            out[int(ident)] = name
    return out


def load_blocks(path):
    """`configs/osrs243/all.<type>` --- `[name]` blocks of `key=value`.

    First value wins for a repeated key, which is what the multi-valued keys
    (`multinpc1`, `multinpc2`, ...) need, since each is its own key anyway.
    """
    out = {}
    current = None
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in config_text.filter_lines(handle):
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                current = line[1:-1]
                out[current] = {}
            elif current is not None and "=" in line and not line.startswith("//"):
                key, value = line.split("=", 1)
                out[current].setdefault(key, value)
    return out


def normalise(text):
    """Compare display names the way a person would.

    `<col=00ffff>Iceberg</col>` and `Iceberg` are the same npc; so are
    `Al Kharid warrior` and `Al-Kharid warrior`, and `Tea Seller` and
    `Tea seller`. None of those is id drift, and a comparison that called them
    drift would bury the 60-odd cases that are.
    """
    return re.sub(r"[^a-z0-9]", "", re.sub(r"<[^>]*>", "", text or "").lower())


# Audited display-name aliases for rows whose id and cache symbol are stable,
# but whose external dump used a genuinely different presentation. Each key is
# `(cache symbol, dump display name)` and each value is the reachable cache
# display name that must still be present. Requiring all three facts keeps this
# narrow: if a later cache reallocates the id/symbol or renames the variant, the
# row goes back to `name drift` instead of being admitted by a fuzzy match.
NPC_NAME_ALIASES = {
    ("head_wizard", normalise("Sedridor")): {normalise("Archmage Sedridor")},
    # Terry Balando, The Dig Site's expert: the dump still says "Archaeological
    # expert"; the cache renamed the record and kept id 3639. Without this the
    # quest has no expert to hand the tablet to (spawn_report: name drift 3639).
    ("archaeological_expert", normalise("Archaeological expert")): {normalise("Terry Balando")},
    # Same id, renamed record (seam matthew-mbp-m4-b51-seam1, name drift audit).
    # Each dump row's id IS this cache's record; the game renamed it after the
    # dump was taken, so the rows were dropped as drift and the npcs vanished.
    #
    # Warrior woman -> Warrior, id 3260: the wiki page "Warrior woman" redirects
    # to "Warrior (Thieving)" (oldid 15323393, id1 = 3260), whose LocLines are
    # the dump's East Ardougne / Ardougne Castle / Fishing Guild / Varrock Palace
    # tiles. skill_thieving/scripts/pickpocket.rs2 binds [opnpc3,warrior_woman];
    # without these rows the level-25 pickpocket had no target.
    ("warrior_woman", normalise("Warrior woman")): {normalise("Warrior")},
    # Jungle savage -> Tormented Warrior, id 3959: "Jungle savage" redirects to
    # "Tormented Warrior" (oldid 15356071, id 3959, Kharazi Jungle; its LocLine
    # lists the dump's 2862,2904 / 2821,2927 / 2802,2903 ... tiles).
    ("jungle_savage", normalise("Jungle savage")): {normalise("Tormented Warrior")},
    # Desert snake -> Snake, id 3544: "Desert snake" redirects to "Snake
    # (desert)" (oldid 15355586, id 3544,12084) whose five LocLines -- Pollnivneach,
    # north of Nardah, the Smoke Dungeon entrance, the Genie's crevice, Uzer --
    # are exactly the dump's 33 rows (Uzer's are 12084, not in the dump).
    ("feud_desert_snake", normalise("Desert snake")): {normalise("Snake")},
    # Ethereal Lady 778 / Ethereal Man 777 -> Ethereal Being: both pages
    # (oldids 15353426, 15353427) say they "were removed and replaced by an
    # Ethereal Being" on 26 June 2024; "Ethereal Being" (oldid 14995837) carries
    # id1 = 777, id2 = 778 at 1761,5088,2, the Lunar Diplomacy Dream World.
    ("lunar_moon_dream_lady", normalise("Ethereal Lady")): {normalise("Ethereal Being")},
    ("lunar_moon_dream_man", normalise("Ethereal Man")): {normalise("Ethereal Being")},
    # Chief Farmer -> Dale, id 6957: "Chief Farmer" redirects to "Dale" (oldid
    # 14864551, id 6957, Hosidius, map 1751,3536 r=4; the dump row is 1749,3534).
    ("hosidius_chief_farmer", normalise("Chief Farmer")): {normalise("Dale")},
    # The Fremennik Isles' frenzied ice trolls, ids 5823-5826: each wiki page
    # ("Frenzied ice troll runt/male/female/grunt", Infobox id 5823/5824/5825/
    # 5826) records the 5 July 2023 Forestry rename from "Ice troll <kind>" to
    # "Frenzied ice troll <kind>", and its LocLine tiles are exactly the dump's
    # 18 rows on the western side of the Ice Troll Caves (2376..2401,
    # 10268..10286,1, plus one female at 2420,10274). They are the quest's ten
    # kills (wiki The_Fremennik_Isles: "kill 10 frenzied ice trolls (of any
    # kind) ... before you can cross the bridge to the south"); dropped as
    # drift, Bork's camp held no troll at all and the step could not be played.
    ("fris_baby_troll_lowxp", normalise("Ice troll runt")): {normalise("Frenzied ice troll runt")},
    ("fris_trollm_lowxp", normalise("Ice troll male")): {normalise("Frenzied ice troll male")},
    ("fris_trollf_lowxp", normalise("Ice troll female")): {normalise("Frenzied ice troll female")},
    ("fris_troll_bodyguard_lowxp", normalise("Ice troll grunt")): {normalise("Frenzied ice troll grunt")},
}

# These three records are scenery/cage occupants in the external map dump, not
# live world combatants.  Fight Arena creates an owner-private copy for the
# player whose round is active; retaining the dump rows would expose an
# attackable public duplicate and permit cross-player quest credit.
#
# Source audit: https://oldschool.runescape.wiki/w/Fight_Arena?oldid=15240956
# Whole map squares whose every npc belongs to an instance rather than to the
# world. A per-tile exclusion list is the wrong shape for these: the Theatre of
# Blood's squares hold the six bosses AND whatever the external dump happened
# to be carrying when it was taken, and both are equally wrong in public space.
#
# What the dump actually put in the Maiden room, before this: one Maiden at
# (3162,4444) and a 2x5 GRID of `tob_verzik_phase2_bloodnylocas_story` at
# x=3170/3176, y=4438..4454. Verzik's blood nylocas, parked in Maiden's room, in
# rows. They are not a spawn anybody intended - they are an artefact of the
# import - and in game they read as "the boss room is full of crabs before the
# fight starts".
#
# The Maiden was worse than cosmetic. `map_instance_from_square` COPIES a
# square's spawns into the instance, so a world-spawned boss becomes two: the
# public one and the instanced one, standing side by side. Every ToB room is
# built by `~tob_build_room`, which adds its own boss with party-scaled
# hitpoints, so the square must ship empty.
#
# Squares: 12613 Maiden, 13125 Bloat, 13122 Nylocas, 13123 Sotetseg + 13379 its
# shadow realm, 12612 Xarpus, 12611 Verzik, 12867 the loot room, 12869 the
# corridor. Named as (square_x, square_z), which is `region >> 8` and
# `region & 0xFF`.
INSTANCED_SQUARES = {
    (49, 69),   # Maiden
    (51, 69),   # Bloat
    (51, 66),   # Nylocas
    (51, 67),   # Sotetseg
    (52, 67),   # Sotetseg's shadow realm
    (49, 68),   # Xarpus
    (49, 67),   # Verzik
    (50, 67),   # loot room
    (50, 69),   # corridor

    # The same bug, found by auditing every `map_instance_from_square` caller
    # against its square. All three squares hold ONLY the encounter's actors,
    # so the exclusion costs no public npc:
    (37, 79),   # Fight Cave  - a world-spawned TzTok-Jad, copied per instance
    (35, 83),   # Inferno     - THREE `inferno_jad_finalwave`, ditto
    (28, 80),   # Dream Mentor - The Inadequacy
}

# Worth stating why this is fixed here rather than in each encounter: the
# Inferno already survives it, by deleting every npc inside its fresh instance
# on build (`npc_findallany` + `npc_del` in inferno.rs2). That is a workaround
# for this bug, and it works, which is exactly why the bug went unnoticed for
# so long - the arena looked right while the square underneath it was wrong.
# The Theatre had no such sweep, so its Maiden simply appeared twice.

NPC_SPAWN_EXCLUSIONS = {
    # Contact!: Maisa stands in the real chasm (m35_67) via
    # quest_contact/configs/contact.spawn; the dump row is in empty instance space.
    ("contact_maisa_multi", 3218, 9246, 0),
    ("arena_scorpion", 2608, 3159, 0),
    ("arena_bouncer", 2608, 3162, 0),
    ("arena_ogre", 2608, 3165, 0),
    # Fight Arena (rev 241, RSProx index 4395): the dump's compound predates the
    # quest's rework. quest_arena/configs/quest_arena.spawn places rev 241's npcs.
    ("arena_guard4", 2564, 3146, 0),
    ("arena_guard4", 2567, 3149, 0),
    ("arena_guard4", 2570, 3142, 0),
    ("arena_guard4", 2577, 3162, 0),
    ("arena_guard4", 2579, 3171, 0),
    ("arena_guard4", 2580, 3166, 0),
    ("arena_guard4", 2583, 3149, 0),
    ("arena_guard1", 2584, 3141, 0),
    ("fightslave_joe", 2587, 3142, 0),
    ("fightslave_kelvin", 2589, 3142, 0),
    ("arena_guard4", 2589, 3193, 0),
    ("arena_guard1", 2591, 3139, 0),
    ("arena_guard4", 2592, 3182, 0),
    ("arena_guard4", 2592, 3185, 0),
    ("arena_guard4", 2593, 3179, 0),
    ("arena_guard4", 2594, 3176, 0),
    ("arena_guard1", 2595, 3139, 0),
    ("arena_guard4", 2596, 3184, 0),
    ("hengrad", 2598, 3142, 0),
    ("arena_guard4", 2598, 3182, 0),
    ("arena_guard4", 2599, 3193, 0),
    ("arena_guard4", 2606, 3171, 0),
    ("arena_guard4", 2607, 3183, 0),
    ("arena_guard4", 2607, 3185, 0),
    ("arena_guard4", 2608, 3186, 0),
    ("arena_guard4", 2609, 3149, 0),
    ("arena_guard4", 2610, 3149, 0),
    ("arena_guard3", 2610, 3193, 0),
    ("arena_guard1", 2614, 3150, 0),
    ("arena_guard4", 2614, 3186, 0),
    ("arena_guard1", 2617, 3172, 0),
    ("arena_guard1", 2618, 3159, 0),
    ("arena_guard1", 2618, 3166, 0),
    ("arena_guard1", 2594, 3162, 3),
    # Priest in Peril's Temple Guardian has been instanced since 2017. The
    # quest zone creates one owner-private actor for each eligible player.
    ("priestperilguarddog", 3405, 9902, 0),
    # Underground Pass encounter actors are recreated owner-privately by the
    # quest controller. Keep the pinned dump's scenery/public copies out.
    ("upass_paladin1", 2424, 9721, 0),
    ("upass_paladin2", 2422, 9718, 0),
    ("upass_paladin3", 2426, 9718, 0),
    ("kalrag", 2356, 9911, 0),
    ("othainian", 2122, 4562, 1),
    ("holthion", 2132, 4554, 1),
    ("doomion", 2134, 4565, 1),
    ("iban", 2133, 4647, 1),
    ("ibanmonk", 2149, 4646, 1),
    ("ibanmonk", 2150, 4648, 1),
    ("ibanmonk", 2153, 4646, 1),
    ("ibanmonk", 2153, 4649, 1),
    ("ibanmonk", 2156, 4646, 1),
    ("ibanmonk", 2157, 4649, 1),
    ("ibanmonk", 2159, 4635, 1),
    ("ibanmonk", 2159, 4642, 1),
    ("ibanmonk", 2159, 4646, 1),
    ("ibanmonk", 2159, 4650, 1),
    ("ibanmonk", 2160, 4662, 1),
    ("ibanmonk", 2163, 4653, 1),
    ("ibanmonk", 2163, 4660, 1),
    # Regicide creates the trail-blocking Tyras guard privately at the exact
    # dense-forest crossing. These dump rows are occupants of the later tent
    # cutscene map and must not become public quest-credit targets.
    ("regicide_old_camp_guard", 2312, 4556, 0),
    ("regicide_old_camp_guard", 2314, 4556, 0),
    ("regicide_old_camp_guard", 2316, 4556, 0),
    # Tai Bwo Wannai Trio's two Tamayu/Shaikahan cutscene pairs are created
    # owner-privately when the player joins a hunt.
    ("tbwt_tamayu_hunter", 2523, 4567, 0),
    ("tbwt_beast_cutscene", 2524, 4567, 0),
    ("tbwt_beast_cutscene", 2540, 4566, 0),
    ("tbwt_tamayu_final_hunter", 2541, 4565, 0),
    # Troll Stronghold recreates Dad and the two prisoners owner-privately so
    # one player's surrender/cell state cannot advance another player's quest.
    # Eadgar's post-rescue cave spawn (2890, 10086, plane 2) remains public.
    ("troll_champion", 2911, 3612, 0),
    ("troll_godric", 2827, 10077, 0),
    ("troll_eadgar", 2829, 10083, 0),
    # Sleeping Giants (matthew-mbp-m4-b56-parity): the dump's Hill Giant at the
    # Giants' Plateau cave mouth (3361,3147) IS Kovac in his "Strike" form, but as a
    # plain gh_giant2 it is attackable and answers nothing. The quest owns the tile
    # through the multinpc shell giants_foundry_kovac_multi_outside
    # (quest_sleepinggiants/configs/sleepinggiants.spawn), which shows the Strike giant
    # at stage 0..4, Kovac at 5..9 and nothing from 10 (wiki Sleeping_Giants oldid
    # 15241064; Quest Helper SleepingGiants.java strikeHillGiant WorldPoint 3361,3147).
    ("gh_giant2", 3361, 3147, 0),
    # The Lumbridge tidy-up (3 November 2026, rev 242): "Deadman Nigel moves to
    # the Grand Exchange in Varrock on normal worlds, while staying in Lumbridge
    # on Deadman worlds." Rev 242's deadman_nigel shows -1 unless deadman_mode
    # is set, and the normal-world Nigel is a new type, deadman_nigel_varrock
    # (areas/area_varrock/configs/varrock.spawn). RSProx index 4478 (rev 242.1) stood
    # within 13 tiles of 3243,3201 and was never sent one; rev 241 sent him
    # there (index 4464 and others, x 3242-3243, z 3201-3203).
    ("deadman_nigel", 3243, 3201, 0),
    # Varrock Palace's second-floor barracks holds nine guards, not the dump's
    # eleven: RSProx index 4408 and 4409 (rev 241) each add nine there. The
    # other nine dump rows take the reworked types (NPC_SPAWN_ID_CORRECTIONS).
    ("fai_varrock_guard", 3206, 3478, 2),
    ("fai_varrock_guard", 3222, 3470, 2),
}


# Rows the dump places on a tile this cache no longer has the room on, keyed
# `(cache symbol, x, z, plane)` -> `(x, z, plane)`. The relocation runs BEFORE
# every other rule, so the moved row is checked (square, exclusion, duplicate)
# at its corrected tile and a regeneration keeps it there.
#
# Hazel Cult, the Carnillean kitchen. LostCity (2004) builds the kitchen at
# maps/m40_151.jm2 local x 4..8, z 4..8 -- cookingutensils 391 at 4,4 and 4,7,
# bigtable2 595 at 4,5, stools 1102 at 5,5 / 5,6, carnilleanrange 2859 at 4,8
# (LOC lines 6914-6954) -- with Claus (npc 886) at 6,6 (NPC line 8660), the
# knife (946) at 4,5 and the bread (2309) at 4,6 (OBJ lines 8689-8690). That is
# 2566,9670 / 2564,9669 / 2564,9670, exactly the dump's tiles. The osrs239 cache
# moved the kitchen: m40_151 local 4..8,4..8 is now bare blocked rock (jm2
# `o42;0;0 f1`, no locs), and the same furniture stands in maps/m39_151.jl2 --
# cookingutensils at 42,31 / 42,34 (lines 116-117), bigtable2 at 42,32 (119),
# stools at 43,32 / 43,33 (149-150), carnilleanrange at 42,35 (537),
# carnillean_ladder_up at 48,30 (540) -- i.e. the LostCity room shifted by
# local (+38, +27), world (-26, +27). Each row keeps its place in the room:
# Claus 6,6 -> 44,33 = 2540,9697; the knife on the table 4,5 -> 42,32 =
# 2538,9696; the bread 4,6 -> 42,33 = 2538,9697 (jm2 lines 2723-2852: all three
# tiles are `o12;0;0` floor with no blocking flag).
NPC_SPAWN_RELOCATIONS = {
    ("claus_carnillean", 2566, 9670, 0): (2540, 9697, 0),
    # The Lumbridge tidy-up (3 November 2026, rev 242): "The Leagues tutor has
    # also moved to the Grand Exchange in Varrock." Rev 241 sent him on
    # 3226,3215 in 20 of 20 courtyard lives (index 4454, 4464, ...); rev 242.1
    # sends him on 3155,3512 (index 4474, 2 of 2) and never in the courtyard,
    # which 4465, 4466 and 4478 all had in view.
    ("league_tutor", 3225, 3213, 0): (3155, 3512, 0),
    # Duke Horacio stands in his study, by its door: every recorded add of him
    # is on 3209..3211,3223..3224 (RSProx index 4556 and older sessions: 3209,3223
    # most, 13 adds), never on the dump's 3212,3220, which is behind the
    # study's east wall -- the Dragon Slayer test could not reach him from
    # the door in three runs (2026-11-12).
    ("duke_of_lumbridge", 3212, 3220, 1): (3209, 3223, 1),
    # Motherlode Mine (RSProx index 4658..4674, rev 242.1, 2026-11-23/24): every
    # recorded add of each dwarf is on one tile (miner_3 44/44 on 3727,5642,
    # miner_6 62/62 on 3766,5667, ...); miner_4 and miner_10 walk between
    # veins and are relocated to the post they were added on most.
    ("motherlode_miner_2", 3720, 5661, 0): (3722, 5654, 0),
    ("motherlode_miner_1", 3721, 5679, 0): (3720, 5680, 0),
    ("motherlode_miner_3", 3728, 5641, 0): (3727, 5642, 0),
    ("motherlode_miner_12", 3738, 5685, 0): (3735, 5686, 0),
    ("motherlode_miner_9", 3741, 5689, 0): (3749, 5686, 0),
    ("motherlode_miner_4", 3745, 5638, 0): (3742, 5640, 0),
    ("motherlode_miner_8", 3755, 5688, 0): (3754, 5687, 0),
    ("motherlode_miner_10", 3758, 5673, 0): (3762, 5676, 0),
    ("motherlode_miner_11", 3764, 5668, 0): (3764, 5667, 0),
    ("motherlode_miner_5", 3766, 5644, 0): (3769, 5646, 0),
    ("motherlode_miner_6", 3768, 5663, 0): (3766, 5667, 0),
    ("motherlode_miner_7", 3768, 5681, 0): (3768, 5676, 0),
    ("motherlode_mguild_guard", 3719, 5678, 0): (3720, 5677, 0),
}


# Dump rows whose id this cache reallocated, keyed `(dump id, x, z, plane)` ->
# the cache symbol that stands there now. Keyed on the exact row like
# OBJ_SPAWN_ID_CORRECTIONS, so no other spawn of the old id is admitted, and the
# corrected symbol must still carry the dump's display name (rule 2 runs on it).
#
# Turael, Burthorpe's slayer master: the dump has `401 Turael` at 2931,3536;
# in this cache 401 is `tog_light_creature`, so the row was dropped as name
# drift and Burthorpe had no Turael -- Animal Magnetism's blessed axe (Quest
# Helper AnimalMagnetism.java:228 talkToTurael, WorldPoint(2931, 3536, 0);
# steps 160/170) was unreachable, and so was every slayer assignment from him.
# The cache's Turael is `slayer_master_1_tureal` (13618, name=Turael), the
# symbol skill_slayer/scripts/slayer_masters.rs2 and anma.rs2 bind.
#
# The rest of the name drift audit (seam matthew-mbp-m4-b51-seam1): every row
# below was dropped because While Guthix Sleeps (402/405/2457/2458/2473), Jack
# Frost (6481) and Mac (1053) took the old id, and the npc it named had no other
# spawn anywhere in the tree (world squares, quest .spawn files, npc_add). The
# symbol is the one the wiki infobox's current id names -- each is the named
# variant, like Turael's, and the one content binds (slayer_masters.rs2
# [opnpc1,slayer_master_2_mazchna] / [opnpc1,slayer_master_5_duradel],
# slayer_equipment_shop.rs2 [opnpc4,...], warriorsguild_doors.rs2
# warguild_ghommal_npc). Every dump tile lies inside the wiki's map marker.
#   Mazchna   oldid 15356066  id 13620  Canifis, Map x=3511 y=3509 r=3
#   Duradel   oldid 15351702  id 13622  Shilo Village, Map x=2869 y=2982 plane=1
#   Harrallak Menarous oldid 14974775 id 13615 Warriors' Guild, x=2866 y=3547 r=5
#   Ghommal   oldid 15357780  id 13613  in front of the Warriors' Guild, x=2879 y=3547 r=4
#   Sloane    oldid 15318784  id 13616  Warriors' Guild, 2855,3553 plane=1 rect 5x8
#   Mac       oldid 15318674  id 1053   Mac's island, polygon 2787..2796, 3536..3543
#   Patchy    oldid 15295198  id 5870   Mos Le'Harmless, Map x=3677 y=2978 r=5
NPC_SPAWN_ID_CORRECTIONS = {
    (401, 2931, 3536, 0): "slayer_master_1_tureal",
    (402, 3511, 3509, 0): "slayer_master_2_mazchna",
    (405, 2869, 2982, 1): "slayer_master_5_duradel",
    (2458, 2866, 3546, 0): "warguild_harrallak_npc",
    (2457, 2877, 3546, 0): "warguild_ghommal_npc",
    (2473, 2855, 3552, 1): "warguild_sloane_npc",
    (6481, 2791, 3539, 0): "mac",
    (1053, 3677, 2978, 0): "patchy_the_pirate",
    # The Black Knights' Fortress has female knights (11953, name=Black Knight)
    # among the male ones; the dump predates the type and lists every knight as
    # 517. RSProx index 4368 (rev 241, 2026-10-24) saw 3 of 8 on the ground
    # floor, 2 of 4 on the first, 1 of 3 on the second; each row below is the
    # dump tile nearest one recorded _f knight's first tile (the meeting room's
    # two at 3020,3518 and 3024,3512; the south yard's at 3032,3499; 3016,3516
    # and 3023,3511 upstairs; 3023,3516 on the top floor). Which knight stands
    # on which of its room's dump tiles is fitted to that one session.
    (517, 3023, 3517, 0): "aggressive_black_knight_f",
    (517, 3027, 3512, 0): "aggressive_black_knight_f",
    (517, 3032, 3503, 0): "aggressive_black_knight_f",
    (517, 3015, 3515, 1): "aggressive_black_knight_f",
    (517, 3023, 3512, 1): "aggressive_black_knight_f",
    (517, 3023, 3514, 2): "aggressive_black_knight_f",
    # Pollnivneach, The Feud: the dump lists each quest npc as the rung its
    # multinpc shows during the quest; Jagex spawns the shell (`id=` on every
    # recorded add, RSProx index 4448/4451/4452/4453), whose feud_var rung 29
    # is the post-quest npc and whose ops the server dispatches on. Which of
    # the two wandering camels is feud_camel2_multi is not decided by any
    # recording (they wander between both tiles).
    (3534, 3360, 2957, 0): "feud_drunken_ali_multi",
    (3535, 3361, 2955, 0): "feud_ali_the_barman_multi",
    (3536, 3352, 2974, 0): "feud_kebabman_multi",
    (3538, 3350, 2967, 0): "feud_ali_the_discount_camel_seller_multi",
    (3541, 3346, 2987, 0): "feud_hag_multi",
    (3542, 3354, 2953, 0): "feud_snakecharmer_multi",
    (3543, 3342, 2962, 0): "feud_camel_multi",
    (3543, 3343, 2964, 0): "feud_camel2_multi",
    (3548, 3334, 2949, 0): "feud_egyptian_minder_multi",
    (3442, 3364, 3001, 0): "feud_dye_lady_multi",
    # Paterdomus has one hooded leader (priestperilevilmonk3); the dump lists
    # two. RSProx index 4459 (rev 241, 2026-11-02) adds the ground floor's
    # monks as 2 x monk1, 2 x monk2 and 1 x monk3 every time the player
    # arrives ([499], [717..724], [1075..1080]); the dump's second leader is
    # the level-17 monk that walks there. The first floor's are 3 x monk1 and
    # 2 x monk2 ([1142], [1210], [1490]): its dump leader is a monk1.
    (3486, 3415, 3485, 0): "priestperilevilmonk2",
    (3486, 3416, 3491, 1): "priestperilevilmonk1",
    # Varrock's guards were reworked into male and female variants
    # (fai_varrock_guard02*, fai_varrock_guard_captain02, the _training02* and
    # _trainer02 of the palace training room); the dump predates it and lists
    # 3010..3013, which no RSProx session sends (0 of 4553, the oldest rev 223)
    # and the 02 types arrive in 283. Each place's roster is what the rev
    # 239..242 sessions add there at once (90 sessions; e.g. the west gate
    # guard02 + f_variant02 + captain02 in 44 of 54, the palace yard's six in
    # 23 of 46, the east gate's four in 14 of 25, the south gate's three in
    # 8 of 10); the training room's six stand still, identical in index 4375,
    # 4408 and 4409. Within a place the guards wander, so which dump tile takes
    # which type is the nearest recorded first add, not a recorded fact.
    # West gate.
    (3010, 3173, 3429, 0): "fai_varrock_guard02_f_variant02",
    (3010, 3175, 3423, 0): "fai_varrock_guard02",
    (3011, 3175, 3428, 0): "fai_varrock_guard_captain02",
    (3010, 3180, 3401, 0): "fai_varrock_guard02_variant02",
    (3010, 3175, 3403, 1): "fai_varrock_guard02_f",
    (3011, 3175, 3414, 1): "fai_varrock_guard_captain02",
    # South gate.
    (3010, 3205, 3379, 0): "fai_varrock_guard02_f",
    (3011, 3211, 3378, 0): "fai_varrock_guard_captain02",
    (3010, 3211, 3381, 0): "fai_varrock_guard02_variant02",
    # East gate.
    (3010, 3271, 3428, 0): "fai_varrock_guard02",
    (3011, 3273, 3430, 0): "fai_varrock_guard_captain02",
    (3010, 3275, 3422, 0): "fai_varrock_guard02_variant01",
    (3010, 3275, 3428, 0): "fai_varrock_guard02_f_variant02",
    # Palace yard, north wall, and the pair east of the palace.
    (3010, 3206, 3462, 0): "fai_varrock_guard02_variant02",
    (3010, 3211, 3463, 0): "fai_varrock_guard02",
    (3010, 3212, 3462, 0): "fai_varrock_guard02_f_variant01",
    (3011, 3213, 3465, 0): "fai_varrock_guard_captain02",
    (3010, 3215, 3464, 0): "fai_varrock_guard02_variant01",
    (3010, 3217, 3461, 0): "fai_varrock_guard02_f",
    (3010, 3204, 3496, 0): "fai_varrock_guard02",
    (3010, 3240, 3500, 0): "fai_varrock_guard02_variant01",
    (3010, 3246, 3501, 0): "fai_varrock_guard02_f_variant02",
    # Palace first floor.
    (3010, 3201, 3495, 1): "fai_varrock_guard02_f",
    (3010, 3204, 3491, 1): "fai_varrock_guard02",
    (3010, 3205, 3494, 1): "fai_varrock_guard02_variant02",
    (3010, 3205, 3498, 1): "fai_varrock_guard02_f_variant02",
    # Palace second floor: the barracks (two dump rows excluded,
    # NPC_SPAWN_EXCLUSIONS) and the training room.
    (3010, 3203, 3479, 2): "fai_varrock_guard02_f_variant02",
    (3010, 3204, 3477, 2): "fai_varrock_guard02_f",
    (3010, 3206, 3481, 2): "fai_varrock_guard02_variant02",
    (3010, 3221, 3483, 2): "fai_varrock_guard02_variant02",
    (3010, 3207, 3476, 2): "fai_varrock_guard02_variant01",
    (3010, 3208, 3473, 2): "fai_varrock_guard02",
    (3010, 3209, 3471, 2): "fai_varrock_guard02_f_variant01",
    (3010, 3210, 3474, 2): "fai_varrock_guard02",
    (3010, 3211, 3468, 2): "fai_varrock_guard02",
    (3012, 3209, 3490, 2): "fai_varrock_guard_training02",
    (3012, 3211, 3490, 2): "fai_varrock_guard_training02_f_variant01",
    (3012, 3213, 3490, 2): "fai_varrock_guard_training02",
    (3012, 3215, 3490, 2): "fai_varrock_guard_training02_f",
    (3012, 3217, 3490, 2): "fai_varrock_guard_training02_variant01",
    (3013, 3213, 3491, 2): "fai_varrock_guard_trainer02",
}
#
# Getting Ahead, Gordon and Mary's farmhouse upstairs: the dump lays the empty
# pot (the one the flour barrel fills) on 1239,3682,1, and maps/m19_57.jl2 line
# 397 (`1 23 34: 3025 11 2`) stands `fai_varrock_sack_pile` -- a blocking
# centrepiece -- on that very tile, so Take answers "I can't reach that!". The
# next tile north-west of the pile, 1239,3681,1 (local 23,33), carries no loc.
# Quest Helper GettingAhead.java `takePot` sends the player to this pot upstairs
# (zone 1238..1244, 3677..3687, plane 1); the wiki's Gordon and Mary's farm
# (oldid 15229525) names the upstairs flour source.
OBJ_SPAWN_RELOCATIONS = {
    ("knife", 2564, 9669, 0): (2538, 9696, 0),
    ("bread", 2564, 9670, 0): (2538, 9697, 0),
    ("pot_empty", 1239, 3682, 1): (1239, 3681, 1),
    # Draynor Manor's fish food: every zone send of it in RSProx index 4363
    # (rev 241, 3/3) and the pickup at [98] are on 3108,3356,1, a tile
    # south-west of the dump's.
    ("fish_food", 3109, 3357, 1): (3108, 3356, 1),
    # The Temple spiders' den, red spiders' eggs: RSProx index 4517..4528
    # (rev 242.1) send eleven, 40..67 times a tile on its zone loads; the dump
    # has ten of them one to four tiles off (1837,9958 it has right). Each dump
    # row goes to the nearest recorded tile (OSRS-Content 84836f800c hand-edited
    # m28_155 to these).
    ("red_spiders_eggs", 1832, 9946, 0): (1831, 9950, 0),
    ("red_spiders_eggs", 1831, 9951, 0): (1830, 9954, 0),
    ("red_spiders_eggs", 1830, 9956, 0): (1829, 9959, 0),
    ("red_spiders_eggs", 1830, 9961, 0): (1829, 9963, 0),
    ("red_spiders_eggs", 1830, 9965, 0): (1829, 9966, 0),
    ("red_spiders_eggs", 1837, 9960, 0): (1837, 9961, 0),
    ("red_spiders_eggs", 1840, 9955, 0): (1839, 9956, 0),
    ("red_spiders_eggs", 1840, 9960, 0): (1841, 9960, 0),
    ("red_spiders_eggs", 1845, 9965, 0): (1846, 9965, 0),
    ("red_spiders_eggs", 1850, 9960, 0): (1848, 9960, 0),
}


# The obj dump is the weak half --- it carries a bare id and no name, so rule 2
# cannot run on it and a row that names the wrong member of an id family sails
# straight through. Each entry here is `(dump id, x, z, plane)` -> the cache
# symbol the row must resolve to instead. Pinning all four coordinates keeps it
# narrow: the correction applies to the one tile that was audited and to no
# other spawn of the same id.
#
# `druid_pouch_empty` (2957) is the pouch; `druid_pouch` (2958) is stackable and
# is how this tree represents a single *charge* --- `[label,druid_pouch_fill]`
# in quest_druidspirit.rs2 adds `druid_pouch` x <charges> once three herbs are
# in. So the dump's 2958 in the Nature Grotto lays down one loose charge and no
# container, which is not a replacement for a lost pouch; Filliman's own
# recovery path hands out `druid_pouch_empty`, and the grotto respawn has to
# agree with it. Audited against
# https://oldschool.runescape.wiki/w/Druid_pouch and quest_druidspirit.rs2.
#
# Death Plateau, the five mechanism balls in the Burthorpe barracks: the dump
# lays five `death_cannonball_green` (3113) on 2893,3561..3565. LostCity's
# maps/m45_55.jm2 OBJ section (`0 13 41..45`) lays one of each colour --
# 3111 yellow, 3113 green, 3112 purple, 3110 blue, 3109 red, in that order
# (LostCity pack/obj.pack) -- and quest_death's mechanism needs all five
# colours (OSRS-Content b6aef218bc hand-edited m45_55.spawn to this; folded
# in here so a regeneration keeps it).
OBJ_SPAWN_ID_CORRECTIONS = {
    (2958, 3443, 9741, 1): "druid_pouch_empty",
    (3113, 2893, 3561, 0): "death_cannonball_yellow",
    (3113, 2893, 3563, 0): "death_cannonball_purple",
    (3113, 2893, 3564, 0): "death_cannonball_blue",
    (3113, 2893, 3565, 0): "death_cannonball_red",
    # Biohazard, the pigeon cages behind Jerico's house: the dump lays three
    # EMPTY cages (425 pigeoncage) at 2618,3323..3325; LostCity maps/m40_51.jm2
    # OBJ `0 58 59..61: 424` lays three cages WITH pigeons (424 pigeons), which
    # the quest has you take (OSRS-Content 4420b02611 hand-edited this).
    (425, 2618, 3323, 0): "pigeons",
    (425, 2618, 3324, 0): "pigeons",
    (425, 2618, 3325, 0): "pigeons",
    # Murder Mystery, the dagger by the Sinclair mansion: the dump lays the
    # dusted copy (1814 murderweapondust); LostCity maps/m42_55.jm2 OBJ
    # `0 58 58: 1813` lays the undusted `murderweapon`, which the player dusts
    # for prints (OSRS-Content 0ee0ee5e9d hand-edited this).
    (1814, 2746, 3578, 0): "murderweapon",
    # The Dig Site, the panning tray on the ground by the panning point: the dump
    # lays the full tray (679 tray_mud); RSProx index 4446 (rev 241.1) sends the
    # EMPTY tray (677 tray_empty) on 3369,3378, 16 of 16 times
    # (docs/rsprox-analysis/quests/the_dig_site.md [460]; OSRS-Content
    # b64480d04d hand-edited m52_52 to this).
    (679, 3369, 3378, 0): "tray_empty",
}


# Obj rows the dump carries that the real game does not lay on the ground in
# public. Keyed `(cache symbol, x, z, plane)` like NPC_SPAWN_EXCLUSIONS, so a
# regeneration keeps the tile empty and no other spawn of the id is touched.
#
# Recruitment Drive, Miss Cheevers' trial: the dump lays `rd_metal_spade_no_handle`
# (5587, the spade HEAD) on her table at 2473,4941. The table's spade is the
# whole metal spade (5586) and the head is what the Bunsen burner makes of it --
# https://oldschool.runescape.wiki/w/Metal_spade : "It is found on the table in
# Miss Cheevers's trial" (item 5586, respawn 10 ticks) and "It is used on a
# bunsen burner to remove the handle"; https://oldschool.runescape.wiki/w/Recruitment_Drive :
# "Take the metal spade, and use it on the Bunsen burner to remove the wood."
# A public head let a player skip that step. The quest places the table spade
# per player (`obj_add_private(0_38_77_41_13, rd_metal_spade, ...)` in
# quest_recruitmentdrive/scripts/recruitmentdrive_cheevers.rs2), so the tile
# needs no public row at all.
#
# Getting Ahead: the dump lays red AND yellow dye on one tile, 1240,3688 -- the
# tile of `ga_shelves`. In the game the dyes are not ground items: the player
# Searches the shelves and picks one ("Take some red dye." -- Quest Helper
# GettingAhead.java `takeDye`, an ObjectStep on GA_SHELVES at 1240,3688;
# https://oldschool.runescape.wiki/w/Shelves_(Getting_Ahead)?oldid=15202355).
# quest_gettingahead's [oploc,ga_shelves] is that search, so a public pile of
# both dyes beside it would only be a second, wrong source.
#
# Dwarf Cannon: the dump lays mcannonremains (obj 0) on the watch tower's top
# floor, 2567,3444,2. Jagex's remains there are the loc mcannonremains_multiloc,
# shown only at stage 3 and taken by its op (RSProx index 4409 [596], [604..607]);
# no obj is ever sent on that tile. A public obj was a second, wrong source.
#
# Gerrant's Fishy Business, Port Sarim: the dump lays a plain white_apron on
# 3016,3229 as well as piratetreasure_apron, the apron on its hook. Jagex sends
# only piratetreasure_apron there (RSProx index 4378 [obj_add_specific] x3,
# [261] its Take gives the white_apron); the plain one lay flat on the floor.
#
# Port Sarim, 3018,3232 is the Rat Pits manhole. The dump lays a cheese on it,
# taken from the wiki's "Port Sarim - Rat Pits (in the rat trap next to the
# bar)", whose tile is the entrance's, not the trap's. Jagex sends no obj there:
# the zone beside it was loaded 93 times across the RSProx archive (its hook
# apron, 3016,3229) without a cheese on the manhole, while the wiki's other
# cheeses were sent every time (3083,3260 x147, 1646,3094 x92).
#
# The same doubling, everywhere else it happens: the dump lays the real item on
# a tile where Jagex lays a stand-in for it -- a loc drawn as the item, or a
# display obj whose Take gives the real one -- so the two lay stacked. Each row
# was checked against every cached RSProx transcript of its map square
# (obj_add on the tile, per session that loaded objs in its zone); the stand-ins'
# Takes are player/scripts/pickup_display.rs2 unless noted.
#
#   * bronze_axe on log_withaxe ("Logs", Take-axe; quest_ribbitingtale's
#     [oploc1,log_withaxe] gives the axe): Draynor 3097,3239 (0 of 15 sessions),
#     Lumbridge 3232,3296 (0 of 17), Camelot 2729,3479 (same loc; no session
#     loaded an obj in its zone).
#   * bronze_axe at 3368,3238 beside the coins: coins 2 of 2, the axe 0.
#   * net on the `net` loc ("Small fishing net", Take; RSProx index 3258
#     [9351], 1842 [13823]): 0 of 11 at Lumbridge Swamp, 0 of 10 at Catherby,
#     0 of 3 / 1 at Mort'ton / Karamja; the other three tiles carry the same loc.
#   * Olaf's Quest walkway: olaf2_walkway_repair_rope / _barrel only (2..3 of
#     2..3), never rope / olaf2_walkway_repair_barrel_inv; olaf_dungeon.rs2
#     takes either form.
#   * Deep Wilderness Dungeon: fake_wine_of_zamorak only (index 457, 458).
#   * The Great Brain Robbery deck: brain_deck_gun_powder_barrel only (index
#     3015, 3 zone loads); its Take is in brain_door.rs2.
#   * Trouble Brewing: game_brew_instruction_book_dummy only (7 of 7); its Take
#     gives the guide (index 1833 [434]).
#   * Hosidius 1672,3159,1: bread 3 of 3, the papyrus beside it 0.
OBJ_SPAWN_EXCLUSIONS = {
    ("bronze_axe", 2729, 3479, 0),
    ("bronze_axe", 3097, 3239, 0),
    ("bronze_axe", 3232, 3296, 0),
    ("bronze_axe", 3368, 3238, 0),
    ("net", 2169, 2983, 0),
    ("net", 2608, 3398, 0),
    ("net", 2935, 5779, 0),
    ("net", 3000, 3699, 0),
    ("net", 3167, 2838, 0),
    ("net", 3244, 3159, 0),
    ("net", 3245, 3156, 0),
    ("net", 3511, 3189, 0),
    ("rope", 2700, 10163, 0),
    ("rope", 2703, 10155, 0),
    ("rope", 2718, 10163, 0),
    ("olaf2_walkway_repair_barrel_inv", 2710, 10157, 0),
    ("olaf2_walkway_repair_barrel_inv", 2711, 10157, 0),
    ("wine_of_zamorak", 3018, 10353, 0),
    ("brain_inv_gun_powder_barrel", 3801, 2870, 1),
    ("brain_inv_gun_powder_barrel", 3801, 2876, 1),
    ("brain_inv_gun_powder_barrel", 3803, 2870, 1),
    ("brain_inv_gun_powder_barrel", 3803, 2876, 1),
    ("game_brew_instruction_book", 3804, 3010, 0),
    ("game_brew_instruction_book", 3812, 3017, 0),
    ("game_brew_instruction_book", 3813, 3014, 0),
    ("game_brew_instruction_book", 3818, 2998, 0),
    ("game_brew_instruction_book", 3818, 3010, 0),
    ("game_brew_instruction_book", 3823, 3001, 0),
    ("papyrus", 1672, 3159, 1),
    ("mcannonremains", 2567, 3444, 2),
    ("white_apron", 3016, 3229, 0),
    ("cheese", 3018, 3232, 0),
    ("rd_metal_spade_no_handle", 2473, 4941, 0),
    ("reddye", 1240, 3688, 0),
    ("yellowdye", 1240, 3688, 0),
}


# Obj rows the dump lacks and the quest cannot be finished without, keyed like
# OBJ_SPAWN_EXCLUSIONS: `(cache symbol, x, z, plane, count)`.
#
# The Dig Site: the compound that blows the rockfall needs an arcenia root, and
# the only cave the player can reach before the rockfall is gone is m52_153
# (z 9792..9855); m52_152 (z 9728..9791, the four roots the dump does carry) is
# the cavern behind it. LostCity lays four roots in each --- maps/m52_153.jm2
# lines 8817-8829 (local 20,27 / 23,32 / 37,37 / 41,43, obj 708) against
# m52_152.jm2 lines 8831-8843 --- so the dump's single set leaves the quest
# uncompletable on a fresh save. These four are the m52_153 set, at the
# LostCity tiles minus (1,1): the osrs239 caves sit one tile north-west of
# LostCity's (the dump's own m52_152 roots are the LostCity rows minus (1,1),
# as the ladders 2352/2353 and the brick 2362 are).
OBJ_SPAWN_ADDITIONS = (
    ("arcenia_root", 3328 + 19, 9792 + 26, 0, 1),
    ("arcenia_root", 3328 + 22, 9792 + 31, 0, 1),
    ("arcenia_root", 3328 + 36, 9792 + 36, 0, 1),
    ("arcenia_root", 3328 + 40, 9792 + 42, 0, 1),
    # The Dig Site, the north-west cave's floor: RSProx index 4446 (rev 241.1)
    # sends three iron pickaxes, three empty buckets and eleven bones there on
    # every zone load (5..9 times each; docs/rsprox-analysis/quests/the_dig_site.md
    # [3259], [3429], [3436]); the dump has none of them (OSRS-Content b64480d04d
    # hand-edited m52_153 to these).
    ("iron_pickaxe", 3347, 9817, 0, 1),
    ("iron_pickaxe", 3348, 9816, 0, 1),
    ("iron_pickaxe", 3350, 9815, 0, 1),
    ("bucket_empty", 3354, 9823, 0, 1),
    ("bucket_empty", 3355, 9818, 0, 1),
    ("bucket_empty", 3357, 9820, 0, 1),
    ("bones", 3364, 9813, 0, 1),
    ("bones", 3366, 9812, 0, 1),
    ("bones", 3367, 9814, 0, 1),
    ("bones", 3368, 9816, 0, 1),
    ("bones", 3371, 9816, 0, 1),
    ("bones", 3375, 9821, 0, 1),
    ("bones", 3383, 9816, 0, 1),
    ("bones", 3383, 9819, 0, 1),
    ("bones", 3384, 9812, 0, 1),
    ("bones", 3384, 9817, 0, 1),
    ("bones", 3385, 9811, 0, 1),
    # Getting Ahead: the knife the clay head is carved with and the bucket the
    # sink fills to soften the clay are both taken in the farmhouse, and the dump
    # carries neither. Quest Helper GettingAhead.java: `takeKnife` "Take the knife
    # near Mary." at WorldPoint(1241, 3679, 0); `takeBucket` "Take the bucket in
    # the house." at WorldPoint(1244, 3682, 0). docs/quests/getting_ahead.md
    # (section 5, local supply sources) records the missing knife.
    ("knife", 1241, 3679, 0, 1),
    ("bucket_empty", 1244, 3682, 0, 1),
    # Trouble Brewing: two more Brewin' guide dummies the dump lacks, sent on
    # every zone load of RSProx index 1833 (3 of 3, [obj_add] 8990).
    ("game_brew_instruction_book_dummy", 3811, 2953, 0, 1),
    ("game_brew_instruction_book_dummy", 3817, 2953, 0, 1),
)


# Npc rows the dump lacks and a quest cannot be played without, keyed
# `(cache symbol, x, z, plane)`. The dump's own Children of the Sun rows are all
# name drift (ids 6782-6791 / 6923-6924 / 7083-7087 now name VMQ1 actors but the
# dump saw Hosa, Arcis, Plough ... elsewhere) and carry the old Kourend/Hosidius
# coordinates, so none of the quest's actors stood anywhere in Varrock. Every
# tile is Quest Helper ChildrenOfTheSun.java (commit 5ea99d5ea9ba) unless noted:
# Alina 3225,3426 (talkToAlina); Tobyn 3211,3437 (talkToTobyn); roof Tobyn
# 3202,3473 plane 2 (finishQuest); the ten guards 3208,3422 / 3221,3430 /
# 3246,3429 / 3237,3427 (impostors 1-4, markGuard1-4) and 3227,3424 / 3218,3424 /
# 3230,3430 / 3206,3431 / 3239,3433 / 3218,3433 (genuine 5-10, unmarkWrongGuard1-6).
# Noah (start npc, wiki Children of the Sun oldid 15241067: "east of Varrock
# Square") stands beside Alina; Itzla and the roof-cell bandit stand beside roof
# Tobyn; the house bandits and the static bag guard stand inside the door at
# 3259,3400 (attemptToEnterHouse), x 3260-3262, z 3398-3402 (maps/m50_53.jl2:
# the house walls are the x=3259|3260 line and z 3396/3404 rows).
NPC_SPAWN_ADDITIONS = (
    ("vmq1_alina", 3225, 3426, 0),
    ("vmq1_noah", 3224, 3427, 0),
    ("vmq1_guard_sergeant", 3211, 3437, 0),
    ("vmq1_guard_sergeant_roof", 3202, 3473, 2),
    ("vmq1_itzla", 3204, 3473, 2),
    ("vmq1_bandit_4_cell", 3200, 3473, 2),
    ("vmq1_guard_1", 3208, 3422, 0),
    ("vmq1_guard_2", 3221, 3430, 0),
    ("vmq1_guard_3", 3246, 3429, 0),
    ("vmq1_guard_4", 3237, 3427, 0),
    ("vmq1_guard_5", 3227, 3424, 0),
    ("vmq1_guard_6", 3218, 3424, 0),
    ("vmq1_guard_7", 3230, 3430, 0),
    ("vmq1_guard_8", 3206, 3431, 0),
    ("vmq1_guard_9", 3239, 3433, 0),
    ("vmq1_guard_10", 3218, 3433, 0),
    ("vmq1_bag_guard_varrock", 3260, 3400, 0),
    ("vmq1_bandit_1_varrock", 3261, 3398, 0),
    ("vmq1_bandit_2_varrock", 3262, 3399, 0),
    ("vmq1_bandit_3_varrock", 3261, 3402, 0),
    ("vmq1_bandit_4_varrock", 3262, 3401, 0),
    # Meat and Greet (matthew-mbp-m4-b55-parity): the dump predates Varlamore's
    # Rising Darkness (25 September 2024), so none of the quest's npcs stand
    # anywhere. Tiles: Emelio 1754,3074 (wiki Meat_and_Greet oldid 15355341
    # `startmap`; Quest Helper MeatAndGreet.java talkToEmelioToStartQuest has
    # 1753,3074 / 1754,3074); the three "connoisseurs" outside his house stand
    # beside Renata's guide tile 1750,3072 (giveExperimentalKebabToRenata); the
    # Spice Merchant 1685,3101 (talkToSpiceMerchantInBazaar); Alba 1587,3126
    # (talkToAlba); Lelia 1819,9484 (talkToLelia, the Colosseum's southern
    # lobby room). The connoisseurs are multinpc shells (varbit_mag 6..14
    # shows them, the cache's own multinpc7..15), so the BASE is spawned.
    ("mag_emelio", 1754, 3074, 0),
    ("mag_renata", 1750, 3072, 0),
    ("mag_lucas", 1751, 3072, 0),
    ("mag_vincens", 1749, 3072, 0),
    ("fortis_shop_spices", 1685, 3101, 0),
    ("mag_alba", 1587, 3126, 0),
    ("mag_lelia", 1819, 9484, 0),
    # The Eyes of Glouphrie (matthew-mbp-m4-b55-parity): the six "cute creatures"
    # stand in the world from the start, Brimstail's Izzie first. They are the
    # multi-npc wrappers keyed on each player's eyeglo_killed_eye_N varbit
    # (0 cute, 1 evil and attackable, 2 gone), so the machine's reveal spawns
    # nothing. The dump has none of them; the tiles are Quest Helper's NpcStep
    # WorldPoints for killCreature1..6 (TheEyesOfGlouphrie.java, setupSteps),
    # except creature 1: Quest Helper's 2408,9819 is inside eyeglo_roundtable's 2x2
    # blockwalk footprint (2408,9818) with eyeglo_chair on its other two sides, so
    # no melee could reach it from an open tile. 2409,9820 is the nearest open tile
    # (diagonal to it, north of the table), joined to Brimstail's room.
    ("eyeglo_fluffie_1", 2409, 9820, 0),
    ("eyeglo_fluffie_2", 2465, 3494, 0),
    ("eyeglo_fluffie_3", 2466, 3496, 3),
    ("eyeglo_fluffie_4", 2422, 3526, 0),
    ("eyeglo_fluffie_5", 2461, 3388, 0),
    ("eyeglo_fluffie_6", 2462, 3443, 0),
)


def reachable_names(blocks, name, depth=0, seen=None):
    """Every display name this record can present as, following `multinpc`.

    A multinpc base has no `name=` of its own --- it is a shell that a varp or
    varbit resolves to one of its variants. A dump that observed the live world
    saw the variant, so the base has to be checked against the variants' names
    rather than against nothing. Checking against nothing is how npc 401
    (`tog_light_creature`, a Tears of Guthix light creature) passed as Turael.
    """
    seen = set() if seen is None else seen
    if name in seen or depth > 4 or name not in blocks:
        return set()
    seen.add(name)
    block = blocks[name]
    out = set()
    if "name" in block:
        out.add(normalise(block["name"]))
    for key, value in block.items():
        if key.startswith("multinpc") and value != "-1":
            out |= reachable_names(blocks, value, depth + 1, seen)
    return out


def load_squares(maps_dir):
    """The map squares this cache ships, as `(mx, mz)`."""
    out = set()
    for entry in os.listdir(maps_dir):
        match = re.match(r"^m(\d+)_(\d+)\.", entry)
        if match:
            out.add((int(match.group(1)), int(match.group(2))))
    return out


# --------------------------------------------------------------- dataset side


# `(map square x, map square z)` -> planes to add to every npc row of that square.
NPC_SQUARE_PLANE_SHIFTS = {(22, 157): -1}

Spawn = collections.namedtuple("Spawn", "kind name x z level count")


def rule_symbols():
    """Every cache symbol an override table names, as (table, symbol, kind)."""
    for (name, _claimed) in NPC_NAME_ALIASES:
        yield "NPC_NAME_ALIASES", name, "npc"
    for (name, _x, _z, _level) in NPC_SPAWN_EXCLUSIONS:
        yield "NPC_SPAWN_EXCLUSIONS", name, "npc"
    for (name, _x, _z, _level) in NPC_SPAWN_RELOCATIONS:
        yield "NPC_SPAWN_RELOCATIONS", name, "npc"
    for name in NPC_SPAWN_ID_CORRECTIONS.values():
        yield "NPC_SPAWN_ID_CORRECTIONS", name, "npc"
    for (name, _x, _z, _level) in OBJ_SPAWN_RELOCATIONS:
        yield "OBJ_SPAWN_RELOCATIONS", name, "obj"
    for name in OBJ_SPAWN_ID_CORRECTIONS.values():
        yield "OBJ_SPAWN_ID_CORRECTIONS", name, "obj"
    for (name, _x, _z, _level) in OBJ_SPAWN_EXCLUSIONS:
        yield "OBJ_SPAWN_EXCLUSIONS", name, "obj"
    for (name, _x, _z, _level, _count) in OBJ_SPAWN_ADDITIONS:
        yield "OBJ_SPAWN_ADDITIONS", name, "obj"
    for (name, _x, _z, _level) in NPC_SPAWN_ADDITIONS:
        yield "NPC_SPAWN_ADDITIONS", name, "npc"


def fail_on_rules(problems, why):
    """A rule that cannot apply is never skipped: a renamed symbol (the
    2026-10 var rename showed how wide a rename can be) or a dump row that
    moved would turn an audited fix into a silent no-op, and the regenerated
    roster would quietly undo it -- Turael vanished from Burthorpe exactly
    that way, through an id the name check could not follow. Stop before
    anything is written, and name every rule."""
    if not problems:
        return
    print("gen_spawns: %d override rule(s) %s -- nothing written:" % (len(problems), why), file=sys.stderr)
    for line in problems:
        print("  " + line, file=sys.stderr)
    print("Re-audit each against the cache (configs/osrs243/all.npc|obj.compack) and the dump; a renamed symbol takes "
          "its new name, a gone dump row takes the rule out.", file=sys.stderr)
    sys.exit(2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--content", required=True, help="unpacked content tree")
    parser.add_argument("--npc-json", required=True)
    parser.add_argument("--obj-json", required=True)
    parser.add_argument("--out", required=True, help="directory for the .spawn files")
    parser.add_argument("--report", help="where to write the drop report (default stdout)")
    parser.add_argument("--source", default="unspecified",
                        help="one line naming the dump, written into every file header")
    args = parser.parse_args()

    content = os.path.expanduser(args.content)
    configs = os.path.join(content, "configs")

    npc_ids = load_compack(os.path.join(configs, "osrs243", "all.npc.compack"))
    obj_ids = load_compack(os.path.join(configs, "osrs243", "all.obj.compack"))
    npc_blocks = load_blocks(os.path.join(configs, "osrs243", "all.npc"))
    squares = load_squares(name_ids.tree_asset_dir(content, "maps"))

    known = {"npc": set(npc_ids.values()), "obj": set(obj_ids.values())}
    fail_on_rules(["%s names %s %r, which this cache does not have" % (table, kind, name)
                   for table, name, kind in rule_symbols() if name not in known[kind]],
                  "name a symbol this cache does not have")
    hits = collections.Counter()

    reject = collections.Counter()
    corrected = collections.Counter()
    relocated = collections.Counter()
    drift = {}
    absent_square = collections.Counter()
    kept = collections.defaultdict(list)
    seen = set()

    names_cache = {}

    with open(os.path.expanduser(args.npc_json), encoding="utf-8") as handle:
        npc_rows = json.load(handle)
    with open(os.path.expanduser(args.obj_json), encoding="utf-8") as handle:
        obj_rows = json.load(handle)

    unnamed = 0
    for row in npc_rows:
        ident = row["id"]
        name = npc_ids.get(ident)
        npc_correction = NPC_SPAWN_ID_CORRECTIONS.get((ident, row["x"], row["y"], row["level"]))
        if npc_correction is not None:
            hits[("NPC_SPAWN_ID_CORRECTIONS", (ident, row["x"], row["y"], row["level"]))] += 1
            corrected["npc %d -> %s (%d,%d,%d)" % (ident, npc_correction, row["x"], row["y"], row["level"])] += 1
            name = npc_correction
        if name is None:
            reject["npc: id past the end of this cache's npc table"] += 1
            continue
        if name not in npc_blocks:
            reject["npc: record deleted from this cache"] += 1
            continue
        if name not in names_cache:
            names_cache[name] = reachable_names(npc_blocks, name)
        candidates = names_cache[name]
        if not candidates:
            unnamed += 1
        else:
            claimed = normalise(row["name"])
            alias_targets = NPC_NAME_ALIASES.get((name, claimed), set())
        if candidates and claimed not in candidates and (candidates & alias_targets):
            hits[("NPC_NAME_ALIASES", (name, claimed))] += 1
        if candidates and claimed not in candidates and not (candidates & alias_targets):
            if npc_correction is not None:
                fail_on_rules(["NPC_SPAWN_ID_CORRECTIONS %r: %s presents as %s, not the dump's %r"
                               % ((ident, row["x"], row["y"], row["level"]), name,
                                  "/".join(sorted(candidates)), row["name"])],
                              "correct a row to an npc that does not carry the dump's name")
            reject["npc: name drift"] += 1
            drift.setdefault(ident, [name, sorted(candidates), row["name"], 0])
            drift[ident][3] += 1
            continue
        level = row["level"]
        target = NPC_SPAWN_RELOCATIONS.get((name, row["x"], row["y"], level))
        if target is not None:
            hits[("NPC_SPAWN_RELOCATIONS", (name, row["x"], row["y"], level))] += 1
            relocated["npc %s (%d,%d,%d) -> (%d,%d,%d)" % (
                (name, row["x"], row["y"], level) + target)] += 1
            row = dict(row, x=target[0], y=target[1])
            level = target[2]
        if not 0 <= level <= 3:
            reject["npc: level outside 0..3"] += 1
            continue
        square = (row["x"] // 64, row["y"] // 64)
        if square not in squares:
            reject["npc: map square not in this cache"] += 1
            absent_square["m%d_%d" % square] += 1
            continue
        key = ("npc", name, row["x"], row["y"], level)
        if (row["x"] // 64, row["y"] // 64) in INSTANCED_SQUARES:
            reject["npc: instanced encounter square"] += 1
            # Same reason as the per-tile case below: keep the empty file, so
            # it still states that the square has no public actors.
            kept[square]
            continue
        if (name, row["x"], row["y"], level) in NPC_SPAWN_EXCLUSIONS:
            hits[("NPC_SPAWN_EXCLUSIONS", (name, row["x"], row["y"], level))] += 1
            reject["npc: scripted owner-private encounter actor"] += 1
            # Preserve an empty generated file when every row on a shipped map
            # square is intentionally excluded. Contract checks use the file
            # as the authoritative statement that the square has no public
            # encounter actors.
            kept[square]
            continue
        if key in seen:
            reject["npc: duplicate"] += 1
            continue
        seen.add(key)
        kept[square].append(Spawn("npc", name, row["x"], row["y"], level, None))

    for row in obj_rows:
        ident = row["id"]
        name = obj_ids.get(ident)
        if name is None:
            reject["obj: id past the end of this cache's obj table"] += 1
            continue
        correction = OBJ_SPAWN_ID_CORRECTIONS.get(
            (ident, row["x"], row["y"], row["plane"]))
        if correction is not None:
            hits[("OBJ_SPAWN_ID_CORRECTIONS", (ident, row["x"], row["y"], row["plane"]))] += 1
            corrected["%s -> %s @ (%d,%d,%d)" % (
                name, correction, row["x"], row["y"], row["plane"])] += 1
            name = correction
        level = row["plane"]
        target = OBJ_SPAWN_RELOCATIONS.get((name, row["x"], row["y"], level))
        if target is not None:
            hits[("OBJ_SPAWN_RELOCATIONS", (name, row["x"], row["y"], level))] += 1
            relocated["obj %s (%d,%d,%d) -> (%d,%d,%d)" % (
                (name, row["x"], row["y"], level) + target)] += 1
            row = dict(row, x=target[0], y=target[1])
            level = target[2]
        if not 0 <= level <= 3:
            reject["obj: level outside 0..3"] += 1
            continue
        count = max(1, int(row.get("count", 1)))
        square = (row["x"] // 64, row["y"] // 64)
        if (name, row["x"], row["y"], level) in OBJ_SPAWN_EXCLUSIONS:
            hits[("OBJ_SPAWN_EXCLUSIONS", (name, row["x"], row["y"], level))] += 1
            reject["obj: audited map-dump artefact (OBJ_SPAWN_EXCLUSIONS)"] += 1
            continue
        if square not in squares:
            reject["obj: map square not in this cache"] += 1
            absent_square["m%d_%d" % square] += 1
            continue
        key = ("obj", name, row["x"], row["y"], level, count)
        if key in seen:
            reject["obj: duplicate"] += 1
            continue
        seen.add(key)
        kept[square].append(Spawn("obj", name, row["x"], row["y"], level, count))

    tables = {
        "NPC_NAME_ALIASES": NPC_NAME_ALIASES, "NPC_SPAWN_EXCLUSIONS": NPC_SPAWN_EXCLUSIONS,
        "NPC_SPAWN_RELOCATIONS": NPC_SPAWN_RELOCATIONS, "NPC_SPAWN_ID_CORRECTIONS": NPC_SPAWN_ID_CORRECTIONS,
        "OBJ_SPAWN_ID_CORRECTIONS": OBJ_SPAWN_ID_CORRECTIONS, "OBJ_SPAWN_RELOCATIONS": OBJ_SPAWN_RELOCATIONS,
        "OBJ_SPAWN_EXCLUSIONS": OBJ_SPAWN_EXCLUSIONS,
    }
    fail_on_rules(["%s %r" % (table, key) for table, rules in tables.items() for key in rules
                   if not hits[(table, key)]],
                  "matched no dump row (renamed symbol, moved tile, or a row the dump no longer has)")

    for name, x, z, level, count in OBJ_SPAWN_ADDITIONS:
        assert name in obj_ids.values(), name
        square = (x // 64, z // 64)
        assert square in squares, square
        key = ("obj", name, x, z, level, count)
        assert key not in seen, key
        seen.add(key)
        kept[square].append(Spawn("obj", name, x, z, level, count))

    for name, x, z, level in NPC_SPAWN_ADDITIONS:
        square = (x // 64, z // 64)
        assert square in squares, square
        key = ("npc", name, x, z, level)
        assert key not in seen, key
        seen.add(key)
        kept[square].append(Spawn("npc", name, x, z, level, None))

    # The dump puts every npc of the Chasm of Fire square one plane too high:
    # RSProx index 4498, 798 and 3268 have the Voice of Yama and the black demons
    # on plane 0, the greater demons on 1, the lesser demons on 2 (900 adds, every
    # one); ours were 1, 2, 3 and the Voice could not be reached.
    for square, shift in NPC_SQUARE_PLANE_SHIFTS.items():
        assert square in kept, square
        kept[square] = [s._replace(level=s.level + shift) if s.kind == "npc" else s
                        for s in kept[square]]

    # ---------------------------------------------------------------- write

    out_dir = os.path.expanduser(args.out)
    os.makedirs(out_dir, exist_ok=True)
    for entry in os.listdir(out_dir):
        if entry.endswith(".spawn"):
            os.unlink(os.path.join(out_dir, entry))

    npc_total = 0
    obj_total = 0
    for square in sorted(kept):
        npcs = sorted((s for s in kept[square] if s.kind == "npc"),
                      key=lambda s: (s.level, s.x, s.z, s.name))
        objs = sorted((s for s in kept[square] if s.kind == "obj"),
                      key=lambda s: (s.level, s.x, s.z, s.name))
        npc_total += len(npcs)
        obj_total += len(objs)
        lines = [
            "// Map square m%d_%d --- %d npc, %d obj." % (square[0], square[1], len(npcs), len(objs)),
            "//",
            "// Generated by tools/gen_spawns.py; do not hand-edit, the next run",
            "// overwrites it. Source: %s" % args.source,
            "// Method, and how to redo this for another revision: docs/ITEM_AND_NPCS.md",
            "",
        ]
        if npcs:
            lines.append("==== NPC ====")
            for spawn in npcs:
                lines.append("%-44s %5d %5d %d" % (spawn.name, spawn.x, spawn.z, spawn.level))
            lines.append("")
        if objs:
            lines.append("==== OBJ ====")
            for spawn in objs:
                lines.append("%-44s %5d %5d %d %d"
                             % (spawn.name, spawn.x, spawn.z, spawn.level, spawn.count))
            lines.append("")
        path = os.path.join(out_dir, "m%d_%d.spawn" % square)
        with open(path, "w", encoding="utf-8") as handle:
            handle.write("\n".join(lines))

    # --------------------------------------------------------------- report

    out = open(os.path.expanduser(args.report), "w", encoding="utf-8") if args.report else sys.stdout
    print("source: %s" % args.source, file=out)
    print("read:    %d npc rows, %d obj rows" % (len(npc_rows), len(obj_rows)), file=out)
    print("written: %d npc, %d obj across %d map squares in %s"
          % (npc_total, obj_total, len(kept), args.out), file=out)
    print("", file=out)
    print("kept without a name check (record and every variant unnamed): %d npc" % unnamed, file=out)
    print("obj spawns carry no name in the dump, so NONE of them got a name check.", file=out)
    print("", file=out)
    print("audited id corrections (NPC_SPAWN_ID_CORRECTIONS, OBJ_SPAWN_ID_CORRECTIONS):", file=out)
    for note, count in sorted(corrected.items()):
        print("  %-64s %d" % (note, count), file=out)
    if not corrected:
        print("  (none applied)", file=out)
    print("", file=out)
    print("audited relocations (NPC_SPAWN_RELOCATIONS / OBJ_SPAWN_RELOCATIONS):", file=out)
    for note, count in sorted(relocated.items()):
        print("  %-64s %d" % (note, count), file=out)
    unused = (len(NPC_SPAWN_RELOCATIONS) + len(OBJ_SPAWN_RELOCATIONS)) - len(relocated)
    if unused:
        print("  %d relocation(s) matched no dump row -- re-audit them" % unused, file=out)
    print("", file=out)
    print("dropped:", file=out)
    for reason, count in reject.most_common():
        print("  %-52s %d" % (reason, count), file=out)
    print("", file=out)
    print("name drift --- the id names a different record in this cache than the dump saw.", file=out)
    print("Each line is a spawn this tree does NOT have as a result.", file=out)
    print("  %-6s %-6s %-44s %-40s %s" % ("id", "count", "this cache calls it", "and it presents as", "the dump said"),
          file=out)
    for ident, (name, candidates, claimed, count) in sorted(drift.items(), key=lambda kv: -kv[1][3]):
        print("  %-6d %-6d %-44s %-40s %s"
              % (ident, count, name, "/".join(candidates) or "(unnamed)", claimed), file=out)
    print("", file=out)
    print("map squares the dump has spawns on and this cache does not ship:", file=out)
    for square, count in absent_square.most_common():
        print("  %-10s %d" % (square, count), file=out)
    if out is not sys.stdout:
        out.close()
        print("report written to %s" % args.report)
    print("%d npc + %d obj spawns across %d squares" % (npc_total, obj_total, len(kept)))


if __name__ == "__main__":
    main()
