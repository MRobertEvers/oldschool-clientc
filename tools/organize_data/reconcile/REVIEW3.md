# Round 3 review

15,992 of the 105,126 answers (0051-0471) change; none touches a round-1/2 record. 8,679 go `stay` to a home (rules R1/R2/R3 require it), 81 go home to `stay` (a cert whose base is `stay`).

## Answers changed by rule
- **R1 derived:** 15,370 cert_/placeholder_/stack-variant objs have a base found through `used_by` (12,505 in these answers; 2,865 are rule-filed). 8,291 answers change (5,566 stay to home); 282 have no base obj, 18 are ambiguous: untouched.
- **R2 follows owner:** 5,183: dbrow 1,157, seq 1,719, struct 1,109, enum 502, varbit 221, param 231, varp 96, spotanim 74, mapelement 31, dbtable 28, inv 16. Owners that are `stay` carry no vote; quest-list dbrows (quest_*) are excluded.
- **R3 families:** mah3_ 202 and mom2_ 130 to Curse of Arrav; luc2_ 113 to While Guthix Sleeps; rocko_ 60 to `general`; bas_ 25 to sailing; ga_ 23; skillcape 15; candle/oil lanterns 9; brut_ obj 6; scar_ 5; 100_ 4; mourning_ (by script evidence only) a few; P4 aspect 13; P10 shared scenery 54.
- **R4 folder merges:** 911 (observatory to `quest_itgronigen`, digsite to `quest_itexam`, leagues/osb/christmas into `seasonal`, trouble brewing, tithe farm, adventure paths, tai bwo cleanup, wildwars to `game_wildyevents`, nex to godwars, chickenquest to Recipe for Disaster, snailquest to `quest_shellofafriend`, scar essence mine to DT2, group ironman to `player`).
- **R5:** `area_spellings.tsv` has 45 rows (no overrides for spelling).
- **R6:** 1,232 guessed file names normalised.

## Decisions worth a look
- **Data:** mah3_/mom2_ are Curse of Arrav (coa_ seqs are used by their locs), so 200 mah3_ locs leave Defender of Varrock. `favour_*` is One Small Favour (script folder), not Tai Bwo Wannai: 19 placeholders follow it through R1. `brut_*` is Barbarian Training (dbrow). `brew_*` is Trouble Brewing.
- **Knowledge only:** `bas_*` to sailing (Burial at Sea; matches round-1 npcs), `brew_*` as Trouble Brewing, `rocko_*` in `general` (no quest named; round 2 chose general), quest_anl kept under its code.

## Still split, and why
- `brew_*`: round-2's 18 locs are in Rum Deal and 4 round-1 npcs in Great Brain Robbery (fixed points; recommend moving them to `minigame_trouble_brewing`).
- `luc2_*`: tormented demons seqs and archive nose locs keep script-owned homes; `mah3_` bookcases stay general_use.
- `fai_falador/barbarian/wiztower` stay in their areas (81-90% of placements); `fai_varrock` spans 37 areas (P10).
- `burgh_*`: town scenery vs quest-scripted locs, kept by agents.
- `brut_*` locs stay with Ancient Cavern (items go to the quest).
- `100_*` interface_bank/ladders are round-1/2 rule-filed.

## Not settled
`tbwt_` round-1 items for the cleanup; `goat_pit_*` (stay); `wilderness_cape_*` (port_sarim script only); the `areas/dorgeshkaan` spelling (LostCity has no area); `macro_events` (41 loose records) beside per-event macro folders; `trail` now canonical `minigames/game_trail`.
