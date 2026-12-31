# Pickpocketing: cadence, stun, coin pouches (and the stall loot pass)

2026-12-02. Owner report: "I was thieving on a recent ToriRS session and the
thieving stall [stun] didn't apply to the player and the rates seem wrong."

## The live session

`~/torirs/live/saves/recordings/mrobertevers/20261202-190244.bin` on the NUC
(rev 243, 3,009 ticks), read with `tools/rsprox/torirs_rec_walk.py`
(rsprox-c has no 243 decoder). It holds pickpocketing only, on Kourend men, at
Thieving 1-4: 57 attempts, 37 picks, 20 fails. There are no stall steals in it.
What it shows:

| tick | ours | Jagex (below) |
|---|---|---|
| t2273, t2274, t2275 | an attempt on every tick while clicked every tick | never under 2 ticks |
| every pick | `coins` +3 in the pack | `pickpocket_coin_pouch_citizen` x1 |
| S=t2265 -> t2273, S=t2299 -> t2307 | re-pick on S+8 | S+7 |
| any stun | nothing stops a walk: the stun was only `%action_delay`, read by the pickpocket op alone | no step before S+8, "You're stunned!" |

The success rate (37/57 = 65% at levels 1-4; the curve gives 71%) is within
noise.

## Recorded rules (S = the "You've been stunned!" tick, F = the fail line)

Sessions: index 334 (Master Farmer, rev 230, normal world), 4523 (HAM guard,
rev 242), 4536/4537/4541/4543 (the owner's Pollnivneach bandits, rev 242),
4444 (Kourend man, rev 241). Tools: `tools/rsprox/thieving_{condense,stuns,cadence}.py`.

- **Fail shape** (334 [143..145], 4523 [7523..7525]): F fail line (spam) +
  npc say + `busy` varbit 1; F+1 player defend seq, spotanim
  `stunned_thieving` 245 h124, npc attack seq, synth `stunned` 2727; F+2 = S
  "You've been stunned!" (spam), the hit and its sound, `busy` 0. Ours already
  matched this; unchanged.
- **Cadence** (4543: 709 picks, 4541: 140): attempt-to-attempt gaps are 2 (333
  + 65), 4 and 7 (the blackjack's knock-out cycles), never 1. Of the clicks on
  A+1, 117 + 23 ran on A+2.
- **Pickpocket re-opens on S+7**: Master Farmer 334 click [152] = S+7 runs on
  [152]; bandits 4536 [3440] -> [3447], click on S [3450] runs on S+7, 4537
  [421] click S+9 runs at once. A click made during the stun is KEPT and runs
  when the gate opens.
- **Movement re-opens on S+8**: 4536 [4083] the recorder clicks a door every
  tick from S+3; each tick says "You're stunned!" (spam) and the engine's "I
  can't reach that!"; the first step is [4091] = S+8. [3747] -> [3756] the same.
- **Stun damage** = the wiki's column: bandit fails hit 5 ([3095] [3440] [3747]
  [4083]), Master Farmer 3, HAM 2 (1-3).
- **Pouches** (4444 [801], 4541 [2720]): an awake pick pays one pouch of that
  npc's kind; a knocked-out (blackjacked) pick pays the coins (4541 [197], 40).
  At 28 pouches of the kind, the op says (game message) "You need to empty your
  coin pouches before you can continue pickpocketing." plus synth
  `pillory_wrong` 2277 and no attempt line (4541 [200], 47/47).

The wiki agrees with every count: "NPCs may be pickpocketed every two ticks";
"Being stunned prevents the player from moving for nine ticks (5.4 seconds),
and from further pickpocketing for eight ticks (4.8s)". Its counts run from
F+1, the tick the birds appear: F+1+8 = S+7, F+1+9 = S+8.

## What changed (OSRS-Content e09b02204b, skill_thieving)

- `[proc,thieving_stun](ticks)`, called on F+1 from `~fail_pick_pocket` (and
  from the Feud villager's stun): `%varp_torirs_action_delay` = now + ticks (the
  pickpocket gate), `%varp_torirs_thieving_stunned` = now + ticks + 1, and
  `walktrigger(stunned)`. `[walktrigger,stunned]` is LostCity's movecheck.rs2
  one: "You're stunned!", `p_walk(coord)`, re-arm. Not `p_stun`, because that
  drops every world click during the stun, and Jagex keeps them.
- `~pick_pocket` sets `%action_delay` = now + 2 at the attempt: the 2-tick
  cadence.
- `pickpocket.dbtable` column `pouch`; 22 rows name their pouch (the wiki's
  Coin_pouch table, the same amounts `coin_pouch.rs2` pays).
  `~pick_pocket_check_for_reward($data, $pouched)` pays it on an awake pick;
  blackjack's knocked-out pick and the Feud lessons pass `false`.
- The 28-pouch refusal in `[label,attempt_pick_pocket]` (`^coin_pouch_max`).
- Stun damage to the wiki: bearded bandit 2 -> 5, bandit 3 -> 5, Menaphite
  thug 3 -> 5, Pollnivneach villager 1 -> 2, hero 4 -> 3. Levels and XP of
  every row already matched.
- `TORIRSSERVER_VARP_SERVER_HEADROOM` 3456 -> 3584 (torirs_server.h): 9855 was
  the last id under the old ceiling (taken the same hour by the quest-XP work).

## Stalls (the same pass)

Levels, XP and refill times of every stall row match the wiki's table. Fixed:
- Silver stalls (Ardougne, Prifddinas): ore 4/5, silver bar 3/20, tiara 1/20
  (wiki Silver_stall; index 1102: 12 / 4 / 1 of 17). Keldagrim's stays ore only.
- Spice stalls: "You steal a pot of spice." (1102, 4/4), not "some spice".
- Two duplicated copies of the Hosidius comment removed from stealing.dbrow.

## Test

`test/thieving/pickpocket_stun.lua` (scriptrun, Kourend man): cadence gaps all
2, citizen pouches and no coins, re-pick on S+7, "You're stunned!" then the
first step on S+8. 7/7 on the change. On a content overlay holding the HEAD
thieving and Feud sources (build/thieving_private/ov, its own packs) it fails
6: gaps 1,1,1..., 51 coins, re-pick S+8, a step on S+1. The four older thieving
tests pass (`varrock_guard` now expects the guard's pouch).

## Open

- The Ardougne diary's 56/84/140 pouch limits; the diaries' success bonus.
- The loot tracker clientscripts after a pick are sent since 2026-12-31
  (`~loot_tracker_npc_source`, `~loot_tracker_npc_item`): 7192's second argument
  is an event number, another for every pick (3649, 3650 ... 3880 in 4536/4541);
  ours is the tick. 7191 goes before it as for a kill in 4397 and 4632; those are
  the only recordings of clients that have the tracker, and neither picks a pocket.
- Pirate: the wiki's pirate page says "Coins 20, 170/200" while its pouch table
  says a pirate pouch holds 72; `coin_pouch.rs2` pays 72.
- The Ardougne-cloak 100% levels the wiki prints are one level under what the
  man/farmer/warrior/rogue curves give with a plain x1.1; how Jagex rounds the
  bonus is unknown, so the curves are unchanged.
- The Feud test stops at stage 11 on HEAD as well (DEFECTS.tsv
  QUEST-THEFEUD-STAGE11-HAG-SNAKE).
