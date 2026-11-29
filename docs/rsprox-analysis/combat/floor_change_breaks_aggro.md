# A floor change breaks an npc's fight

Owner, 2026-11-29: "When going up and down stairs, after the player is away for
more than a tick, the npc should lose aggro. Look at the rsprox recording where
I'm blackjacking and using a ladder to break aggro."

## The rule

An npc fighting a player (`combat_target`) keeps the target through ONE of its
turns with the player on another floor and drops it on the second
(`ToriRSServer_CombatNpcTick`, torirs_server_combat.c, `combat_target_away_ticks`).
The drop is `ToriRSServer_CombatStopNpc`: target cleared, entity face reset.
Nothing else changes: an aggressive npc's hunt may take the player again once he
is back on its floor.

Npc turns run before player turns, so a ladder climbed on tick T (the teleport
is the player's script) is seen away by the npc on T+1 and T+2 and dropped on
T+2; a round trip whose return lands on T+1 is seen away once and kept.

## The recordings

Every short plane round trip in the cached transcripts (4,790 files) with an
npc that was facing the recorder in the five ticks before he left
(`[teleport]` to another plane and back within 8 ticks, 150 trips, 15 with an
engaged npc; ladders and stairs, not followers):

| session | ticks | npc | away | on the return |
|---|---|---|---|---|
| index 4433 | [1310..1312] | renegade_knight (3517), swinging (hit 2 on [1310]) | 2 | squared up under the player's tile while away (2769,3402 -> 2770,3402), re-added with no face, walks off, no swing |
| index 4368 | [598..602] | aggressive_black_knight (517), swinging [596] | 4 | re-added with no face, walks off west |
| index 4368 | [650..654] | aggressive_black_knight_f (11953), chasing | 4 | re-added with no face where it stood; later faces another player |
| index 4536 | [4035..4039] | bandit (feud_arabian_guard2_multi 1976), swinging [4031], [4035] | 4 | re-added under the player's tile with NO face, does not swing for 4 ticks; swings at [4043] after the recorder steps off it at [4042] (a new fight: an add restates a held entity face, and none was sent) |
| index 4543 (blackjacking) | [1432..1438], [2220..2226] | the same bandit | 6 | no face, no swing; the knock-out allowed (or "glances off" and the bandit answers that, [1440..1441]) |
| index 4543 | [2142..2152], [3670..3680], [3692..3701], [4192..4203], [768..782] | the same bandit | 9..14 | no face, no swing, the knock-out allowed |

The add's facing is the decider: the face-latch rule (rsprox-content §9, fit
3441/3441) sends an entity face on every add whose npc still holds one, and no
recorded return carries one. The step taken under the player's old tile while he
is away (4433, 4536 [4039], 4543 [782], [2226]) shows the target lives through
the first away turn. No session has a one-tick round trip with an engaged npc
(9 one-tick trips, none engaged): "kept" for it is the same count, and the
owner's wording.

Before this change ours kept the target for ever (`target_within_maxrange`
reads no level), walked under the player's tile and swung on his return.

## Test

`test/combat/stairs_break_aggro.lua`: a man swings at the player beside the
Pollnivneach house ladder (feud_ladder 3364,3003); the player climbs, stays 6
ticks, climbs down: no swing, no face, one face reset while away. Then a
two-tick cheat round trip (broken) and a one-tick one (kept, he swings again).
The man is stepped off first when he stands in the player's square: neither
Jagex's npc nor ours steps out (4536 [4039..4042]). On the build before the
change, `ladder.fight_broken` and `two_ticks.fight_broken` fail (3 hits each).

## Open

- The bandit's step ONTO the player's old tile while he is away (4543 [782],
  [2226], 4536 [4039]) is not reproduced: our chase approaches the square
  beside the player, which an adjacent npc already holds.
- The blackjack content (skill_thieving/scripts/blackjack.rs2) does not match
  these sessions: Jagex says "You smack the bandit over the head and render them
  unconscious." / "Your blow only glances off the bandit's head." where ours
  says "You knock the bandit out cold." / "You fail to knock the bandit out.",
  and "You can't knock-out the bandit during combat." is gated on the npc's
  mode where Jagex's follows the player's own combat state (4536 [4042]: the
  bandit held no target, the last hit on the player 7 ticks before; refused).
  Not ported here.
