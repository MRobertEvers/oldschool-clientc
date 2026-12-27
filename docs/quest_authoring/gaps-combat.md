# Section 8 gaps: fights, vars, shops, budgets and cheats

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `scripts/<area or feature>/<rev>/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.

## What the ledger, the gate and the linter will not tell you

*Origin: section 8 ("Gaps reported by authors").*

What the ledger, the gate and the linter will not tell you. The "grade this row `true` and let the
following `t.blocked()` carry the verdict" shape that `makinghistory.lua` and `pryingtimes.lua` use
is a RULE, not their private habit: a real FAIL immediately before a BLOCKED row is the rejected
shape (trap 15), so the last row before `t.blocked()` is a RECORDING row --
`t.check(name, true, "<what was read>")` -- and the reading lives in its detail.

`gate.py`'s `shooting_row_names` collects row NAMES from the whole source, not from the branch that
ran, so reusing one name across an `if`/`else` where one arm uses `t.exec`/`t.check` (auto-shoots)
and the other `t.expect` (never shoots) is RED for "no shot recorded" on a row that never shot --
give each arm its own name. `lint_quest.py` checks a `t.var.varp`/`varbit` symbol against the UNION
of `pack/osrs243/varp.pack` and `pack/osrs243/varbit.pack`, so the documented "call the broken name right before
`t.blocked()` to print live proof" is lint-refused for a name missing from BOTH; `t.quest.stage()`
is not in lint's verb list and drives the identical resolver.

### Unaddressable varps read through the server; untransmitted base varps; random coords

The never-arriving-varp bullet above has a second root cause, and it needs no workaround any more: a
varp whose id the client's array cannot address at all (a content id, 6262, in
`pack/<world>/varp.pack`, against the cache's ids topping out at 5704) is read through the server's own copy by
`t.quest.stage()`/`expect_complete()`, which print `[server content]`. The journal cross-check above
remains the answer for the DIFFERENT shape, a varbit whose BASE varp is never transmitted
(`[makinghistory]`, `[kr_varp1]`): that reads a confident `0`, not `not_found`, so nothing can tell
it from a quest that has not progressed.

A varp holding a coord the SERVER rolled at RANDOM is a third case the `^*_coord` decode does not
cover: the client cannot read which of the documented tiles was picked
(`%fluffs_crate = random(6)`), so loop the candidates and let the one that answers be the evidence.

### Three world facts: attack's presence precheck, private drops, prayer-bypass rolls

Finally, three world facts each cost a run: `t.player.attack`'s own presence precheck is
`npc.nearest(sym, 0)` with no caller-facing radius and answers `no_row` for an npc the same click
just `npc_add`ed, so pair it with `t.npc.await_present`; a private ground drop (`obj_add_private`)
lags the zone packet exactly like a backpack grant, so poll `t.world.obj_near` before `click_obj`;
and an npc's attack script can carry a prayer-bypass branch keyed on the player's MAGIC level
independent of melee defence (`roving_mossgiant` killed a 99 hitpoints / 99 defence / 1 magic
character mid-fight), so raise every level that npc's own `.rs2` rolls against, not just the melee
three.

### Retry loops: record the OUTCOME row only

A retry loop that writes a `t.step` row per ATTEMPT fails the every-row-PASS rule over attempts that
were only a walk: `click_loc`/`use_on` routinely closes the distance on one tick and picks or packs
on the next (measured on Karamja's banana trees and Luthas's export crate, ten items in 25 and 14
attempts), and an attempt whose own non-effect is a walk is not a click failure. Record the loop's
OUTCOME row only -- the count reached against the count needed -- which is trap 15's rule read
forwards.

### The `quest.scroll` photograph can be taken before the scroll mounts

And `quest.expect_complete()`'s `quest.scroll` photograph is taken BEFORE `scroll.title()`'s own
eight-tick mount await (`quest.lua`; `read.lua`'s `scroll.title`), so a completion whose scroll
mounts a tick late publishes a frame with no scroll in it (`hunt/102-quest.scroll.png` against
`druid/63-quest.scroll.png`) while `gate.py` only checks that the FILE exists: settle before
`expect_complete()`, and open that shot yourself before calling a run green.

### `quest.journal` can time out after a real completion: hand-roll the rows

And `quest.expect_complete()`'s own `quest.journal` row can time out AFTER a real completion on a
quest whose `t.ui.journal_open(display)` has already answered `ok` five times in the same run for
the stage rows: that row opens a FRESH journal immediately after its own `scroll.close()`, with no
settle between the two, and on Roving Elves it read
`row 72 clicked, but no painted journal within 20 ticks` on three separate attempts -- the bare
verb, a hand-rolled replica with a `t.settle()` added, and again with `t.ticks(3)` between the close
and the press.

Deterministic, not flaky, and nothing a quest file can reach fixes it. Section 7's minimum shape is
the intended way out, and this is the case it is FOR -- `quest.journal` is not itself required -- so
drive the completion through the rows that DO land, each written by hand with `t.check`:
`quest.varp_complete` (a `t.quest.stage()` read against `constants.complete`), `quest.scroll_title`,
`quest.points`, plus the reward rows. Say in the details which channel answered and why
`quest.journal` is absent. Never ship a row you have measured to time out. The same timeout was
seen again on Tai Bwo Wannai Trio (matthew-mbp-m4-b49), where `tbwt.lua` hand-rolls the four rows.

### `sscompile` contention; outcome rows for real sentences; content-allocated varps lint clean (2026-09-26)

Last, a wall-clock fact with no signal attached: `run.py` compiles all ~38k scripts, and several
sessions share this worktree, so a `sscompile` that normally takes a minute can take five or ten
while other batches build (`ps` shows the concurrent runs). That is contention, not a stall -- look
at `ps` before you kill it and re-run. The retry-loop rule covers an attempt that answers a REAL
server sentence too: a maple depleting and regrowing mid-loop answers "Nothing interesting happens."
on an attempt that is not a failure (`misc.lua`'s chop loop) -- outcome row only.

And `lint_quest.py`'s symbol check now also reads the content's own varps (2026-09-26), so a var content
allocated above the cache ids (`%twocats_locator_found`, 7166) lints clean: grade a step on the var
that says it HAPPENED, never swap to a cache-native one that only proves a press -- A Tail of Two
Cats was sent back for three locate rows reading `direction 1 -> 4` while the amulet never lit and a
debugproc teleport did the finding.

## `t.player.attack`'s settle can read `timeout` on a fight that is engaged

*Origin: section 8 ("Gaps reported by authors").*

`t.player.attack`'s own settle can read `timeout` on a fight that is genuinely engaged and
eventually won. Its deadline waits for a hitsplat, a health-bar move or the npc leaving the pool
(`combat.lua`), and none of those has to arrive inside any practical window at low accuracy --
measured at 15, 25 and 50 ticks, attack 40 then 70. The press still happened: the verb stamps
`QD._combat_last` PAST the timeout return, so the engagement is real and
`npc.await_dead`/`await_dead_engaged` is what grades the kill.

Grade the attack row on the press being accepted (`ok`-or-`timeout`, with the verb's own detail --
it names the row text pressed and the hp it read), and put the outcome in `npc.await_dead`'s row.
Raising `ticks` is not the fix and neither is more accuracy.

## `use_item_on_item` order: `[opheldu,item_b]` first; `last_item` vs `last_useitem`; `sscompile` argument counts (seam20)

*Origin: section 8 ("Gaps reported by authors").*

`use_item_on_item(item_a, item_b)` arms `item_a` and clicks `item_b`. The server tries the CLICKED
item's trigger `[opheldu,item_b]` first, then the dragged one's `[opheldu,item_a]`, then the two
categories (`ToriRSServer_ScriptsRunOpheldu`, rungs 1-4, LostCity's order). (Corrected in seam pass
matthew-mbp-m4-b49-seam1: this heading said `[opheldu,item_a]` fires, which the Current Affairs
example below already contradicted.) A rung-1 script that answers instead of declining swallows the
pair: Tai Bwo Wannai Trio's `("banana", "knife")` hits `[opheldu,knife]` (fletching's
`cut_logs.rs2`) and says `Nothing interesting happens.`, while `("knife", "banana")` reaches
`[opheldu,banana]` and slices (`quest_tbwt.rs2:233`); `("tbwt_sliced_banana", "karamja_rum")` makes
the banana rum. Content declares only ONE direction of most pairs. Current Affairs'
`use_item_on_item("current_affairs_form", "charcoal")` answered `Nothing interesting happens.` for a
whole run because no `[opheldu,charcoal]` exists;
`use_item_on_item("charcoal", "current_affairs_form")` is the same physical act and lands.

Grep the pack for `[opheldu,` on BOTH names before picking the order, and expect the ingredient to
be the armed half and the target to be the clicked one (Murder Mystery's print comparison is the
reverse of its own flour steps for exactly this reason, and says so in a comment). A CATEGORY-bound
handler (`[opheldu,_sacred_oil]`) is reached from either order, but inside it `last_item` is always
the item the script is bound to and `last_useitem` the other one (`opheldu_orient`,
`torirs_server_scripts.c`); a handler that tests `last_item` for the partner, or a sibling category
handler whose `case default` answers instead of `trigger_decline`, reads as
`Nothing interesting happens.` in both orders -- a content seam, sourced from that invariant
(Mort'ton's pyre logs, seam7).

In a plain `[opheldN]` trigger the subject is `last_item`; `last_useitem` is only the use-on half
and reads -1 there (LostCity engine.rs2:151) -- `trail_hotcold.rs2` answered "Nothing interesting
happens." from the master device over it (fixed seam20; `trail_read.rs2`'s clue Read/Check-steps
still has it). And `sscompile` now counts an argument that is one fixed-return command (`coord`,
`npc_coord`, `movecoord(...)`) exactly, so a short call like `obj_add_private(npc_coord, x, 1, 100)`
is refused at compile time (`'<cmd>' takes N argument(s), M given`) instead of underflowing the VM
stack at run time (seam20).

## A fight that lands exactly ONE blow (engine seam, fixed 2026-09-21)

*Origin: section 8 ("Gaps reported by authors").*

A fight that lands exactly ONE blow and then stands still was an engine seam, fixed 2026-09-21, and
should stop being written into quest files as a driver limitation. `p_opnpc(2)` -- the call
content's own `[label,player_melee_attack]` uses to arm every swing after the first -- read the
npc's menu verb through an accessor that gates the whole record on it having a NAME, and every
multinpc shell in this cache is nameless (2,458 of them), so the re-arm was dropped in silence: no
refusal, no message, no log line, the npc still swinging back.

`npc_menu_verb` now resolves the verb child-then-base through the ungated row. If you see the shape
again, run with `TORIRSSERVER_COMBAT_TRACE=1` and read whether the interaction latch survives the
tick after the swing; a `target=-1 interact=kind0/op0` line on the tick after a hitsplat is the
re-arm being refused, not the script waiting.

## A crowded spawn: `await_dead_engaged` `ok` while the slot still fights

*Origin: section 8 ("Gaps reported by authors").*

A crowded spawn is a SECOND shape of "a kill is never proved by an empty pool": with three
`roving_mossgiant` rows a few tiles apart (`m39_153.spawn`) and the player alive the whole time,
`await_dead_engaged` still answered `ok` while `TORIRSSERVER_COMBAT_TRACE=1` showed the engaged slot
trading hits for ~40 more ticks. The player-death fence does not cover same-symbol neighbours --
corroborate an `ok` against the quest's own unambiguous signal (there, the seed's `obj_add_private`
drop) before crediting the kill.

## Shops: only for an item the quest's own script makes you BUY

*Origin: section 8 ("Gaps reported by authors").*

A SHOP is now reachable (`t.shop.*`), and what it is for is narrow: an item the quest's own script
makes you BUY. Shades of Mort'ton is the case that forced it -- `timberbeam` exists in exactly one
place in this content pack, `razmire_builders_merchants.inv`, the store Razmire opens as the quest's
own reward for five shades, and `~add_temple_resources` will not fire without it -- so `::give`ing
the materials would be cheating the quest's own work (trap 16).

An item a shop merely HAPPENS to sell, that Quest Helper lists as brought along, is still a setup
`::give`; COINS are brought along too, and a quest whose setup has no coins row cannot shop. Proved
end to end in `build/quest_gate/shop_mortton_proof2/ledger.tsv`: the same wall at the same stage
answers "To repair the temple you need to increase your material resource pool..." with an empty
pack and, after `shop.open`/three `shop.buy`s/`shop.close`, moves `temple_resources` 0 -> 792 and
`morttonquest` 50 -> 55.

## A varbit your quest writes is invisible unless its carrier varp is declared

*Origin: section 8 ("Gaps reported by authors").*

A VARBIT YOUR QUEST WRITES IS INVISIBLE UNLESS ITS CARRIER VARP IS DECLARED. A varbit is a bit range
inside a varp (the osrs243 `.varbit` records names the `basevar`), and `ToriRSServer_WorldMarkVarp` returns
early on `!def->transmit` -- a varp whose per-quest `configs/*.varp` does not declare it defaults to
transmit OFF, so every varbit packed into it is written server-side and then seen by nobody and
saved nowhere. `t.var.server(<varbit>)` is the CLIENT's record of the last server-confirmed varp, so
it answers `ok / 0` rather than `not_found` and reads exactly like content that did not run: Throne
of Miscellania's 10,000gp reward read 0 from every channel, and `::setvar varbit_misc_coffers 4242`
answered ok and read back 0.

Declare the carrier `protect=no / transmit=yes / scope=perm` in the quest's own `configs/*.varp`
(`quest_pryingtimes` is the worked example), then re-drive the quest end to end -- see trap 28, the
declaration is what makes a wrong multinpc table visible too.
`make -C src check-quest-contract-sweeps` now fails when a quest's progress varp (or its varbit's
basevar) has no transmit=yes scope=perm declaration under `scripts` -- the osrs243 `.varp` records is
symbol-only and is never loaded as a def (seam20 declared six).

## A run has about 2,000 server ticks; `[debugproc]` grind hooks; `max_frames`

*Origin: section 8 ("Gaps reported by authors").*

A RUN HAS ABOUT 2,000 SERVER TICKS IN IT BY DEFAULT: `TORIRS_MAX_FRAMES` is 60000 unless the quest
declares its own budget (`max_frames`, later in this item) and `net_transport_embed.c` pays 30
frames to one server tick under `TORIRS_EMBED_CLOCK_MS=20`. Mort'ton's 706-tick run is a third of
the budget. Any content wait longer than a few hundred ticks cannot be driven at all and needs a
harness hook -- and the right hook is a real timer PLUS a `[debugproc]` that calls the same advance
body once per step (A Tail of Two Cats' `::twocats_growpotatoes`), never a shortcut that writes the
end state, so the ledger row stays proof of the growth logic rather than proof of the cheat.

Mort'ton corroborates the ceiling from the other end: a real shade hunt (592 ticks) plus a
self-re-arming temple-wall-repair grind that alone measured 900-1100+ ticks for PARTIAL progress
totalled 1810 ticks in one run's own ledger -- most of the budget, with no fast-forward hook for the
wall. A quest whose grind re-arms itself needs that `[debugproc]` written before it can be a tier-1
row at all.

### `::mortton_repairtemple`: materials bind, not ticks

Mort'ton's is `::mortton_repairtemple` (2026-09-22): the wall grind is 150 separate repair actions
-- fifteen wall locs x ten `next_loc_stage` steps -- and no finite raise of the session budget makes
it deterministic, so the budget was deliberately NOT raised. It runs the real build body against a
real wall, so what binds now is MATERIALS, not ticks: 800 pool per 5 swamp paste + 1 limestone brick
+ 1 timber beam, ~9 pool spent per repair at Crafting 20 and ~31 at Crafting 99, and Razmire's store
stocks 5 of each -- buy across several restocks and call the hook after each load, and it resumes
from wherever the walls are. The hook needs no player position -- unlike the click grind it
replaces, it acts on the walls directly, so do not walk to the temple first.

### A quest may declare its own frame budget (`max_frames`)

A QUEST MAY DECLARE ITS OWN FRAME BUDGET as a `max_frames = <n>,` field beside `fixture = "..."` in
its table (`run.py` reads it by regex, applies it to `TORIRS_MAX_FRAMES` for that run only, and
scales the wall-clock `--timeout` by the same ratio; a `--script` copy carries it too). The ceiling
is `quest_list.MAX_FRAMES_CEILING` = 240000 (4x the default, ~8,000 ticks); `lint_quest.py` rejects
more and `run.py` asserts on it. Raise it only for a guide whose REAL legs are long (Sheep Herder's
four-sheep herd plus poison/incinerate/hand-in overran 60000), never to absorb a content wait --
that still needs the `[debugproc]` hook above.

## `::passive <npc_symbol>`; spawned npcs vanishing (UNCONFIRMED); npc wander parity (seam 15)

*Origin: section 8 ("Gaps reported by authors").*

`::passive <npc_symbol>` TAKES A WANDERING AGGRESSIVE NPC OUT OF A TEST'S WAY, and a quest fought on
a street full of them needs it. In a SINGLE-WAY area one npc that aggresses claims the player for
`TORIRSSERVER_SINGLEWAY_COMBAT_TICKS` past each swing, and every Attack on the thing you are
actually hunting is refused by the engine with "I'm already under attack." -- Shades of Mort'ton
landed two kills of five in twenty rounds with the chat pane eight lines of that sentence.

`::passive <sym>` holds a TYPE passive for the session (a type, not an npc: the pool is a window and
the setup line runs in Lumbridge), `::passive off <sym>` / `::passive off` restore, bare `::passive`
lists. A passive npc is still attackable, still talks, still takes damage, still dies and still
drops -- what it stops doing is starting fights and fighting back. `docs/QUEST_SERVER_CHEATS.md`
section F has the whole reading.

### UNCONFIRMED: a `::spawn`ed npc can leave the pool

UNCONFIRMED against engine source: a `::spawn`ed npc can leave the client's pool later in the same
run with no death -- Steve Beanie survived a 255-tile round trip, then vanished after a shorter one
whose only difference was a content `npc_add` nearby. Re-`::spawn` and re-resolve it before each
visit rather than trusting a handle from rows earlier.

### NPC wander parity landed (seam 15)

NPC WANDER PARITY LANDED (seam 15, LostCity `Npc.ts` wanderMode): there is no per-tick go-home any
more -- a pushed or prodded npc stays put until the 1-in-8 roll picks it a tile inside its box
around the spawn (or the 500-tick stuck teleport), and Sheep Herder's diseased sheep now bleat and
wander (`wanderrange=3 timer=25`, LostCity `quest_sheepherder.npc`). The RNG stream moved with it,
so wandering npcs (Lumbridge's Men, sheep, toads) stand on different tiles than any run before seam
15: a row that depended on where one happened to be (a chop count before the tree falls, a Man
within five tiles) has to find its subject, not assume it.

## `::complete` takes a DBROW name

*Origin: section 8 ("Gaps reported by authors").*

`::complete` TAKESA DBROW NAME, not the script directory's. Druidic Ritual is
`::complete quest_druidicritual` (`pack/osrs243/dbrow.pack`); `quest_druid` is the folder and answers
nothing -- a prerequisite cheat that silently does nothing leaves the whole downstream cascade
looking like a content bug (Heroes' Quest lost its entire Herblore leg to it).

The Dig Site is the same trap: its folder is `quest_itexam` and its dbrow is `quest_digsite`.
Bone Voyage's first run (matthew-mbp-m4-b54) staged `::complete quest_itexam`, got no line back,
and the dig-site gate stayed shut; `::complete quest_digsite` works. The arm list in
`quests/osrs243/quest_cheat.rs2` names every dbrow that has one.

## `::complete has no arm for that quest.`: Tourist Trap, Temple of Ikov, Troll Stronghold and Wanted! have arms now

*Origin: sampler sonnet-b40 (deserttreasure and deviousminds reviews); fixed by seam33
`complete_cheat_arms`.*

A prerequisite quest's state comes ONLY from `::complete <dbrow>` (owner rule (e)): never
`::setvar` a prerequisite's progress varp. As of seam33 (2026-09-30) these arms exist in
`[proc,quest_cheat_complete]` (`quests/osrs243/quest_cheat.rs2`), each writing what the quest's own
completion script writes, and the cheat pays the row's quest points:

- `::complete quest_touristtrap` -- `%desertrescue` = 30 (`^desertrescue_complete`), +2 QP.
- `::complete quest_templeofikov` -- `%ikov` = 80 (`^ikov_completed_armadyl`, the lower of the two
  endings, so every `>=` gate opens), Lucien off the forest spot, +1 QP.
- `::complete quest_trollstronghold` -- `%troll_quest` = 50 (`^troll_complete`), +1 QP. `quest_troll`
  is the script folder, not a dbrow (see the section above).
- `::complete quest_wanted` -- `wanted_main` = 11, +1 QP. It used to answer "has no arm" and write
  nothing: the row's name is also Wanted!'s carrier varp, and the arm compiled against the varp id.
  Devious Minds' monk refused a player whose other three prerequisites read back fine.

Read the setup's chat line anyway: `<Name> complete.` or `<Name> is already complete.` is a landed
cheat; `::complete has no arm for that quest.` wrote nothing. A row with no arm is a seam for
`quest_cheat.rs2` (report it, `t.blocked` on it); the rows still missing one are listed in
`docs/QUEST_SERVER_CHEATS.md`, "`::complete <quest row>`". State a completion does not
imply is not the arm's to write: freeing Mad Eadgar is optional in Troll Stronghold (the journal
adds his line only when `%troll_freed_eadgar` is set, troll_journal.rs2:52), so Eadgar's Ruse still
stages that flag itself; its `%troll_quest` belongs to `::complete quest_trollstronghold` (the
committed `eadgar.lua` predates the arm and still `::setvar`s it).

## `::complete` writes the prerequisite's `^*_complete` stage, and a later quest gated one stage higher refuses (Animal Magnetism, matthew-mbp-m4-b50)

*Origin: the b50 reviewer of animalmagnetism (content_bug).*

An arm writes the stage that the quest's own completion script writes: its `^*_complete`
constant (QUEST_SERVER_CHEATS.md, `::complete <quest row>`). It writes no later optional stage.
`::complete quest_priestinperil` sets `%varp_priestperil = ^priestperil_complete` (60) and
mausoleum bit 20 (`quests/osrs243/quest_cheat.rs2:993-1003`). Stage 61,
`^priestperil_access_holy_barrier`, comes only from Drezel's optional Morytania warning
(`mausoleum_drezel.rs2:147`). Animal Magnetism has `^anma_pip_gate = 61` (`anma.constant:37`), so
Ava refuses (`anma.rs2:30`) a player who finished Priest in Peril, with or without the cheat.

A prerequisite gate above the prerequisite's `^*_complete` is a content bug in the downstream
quest. Look up both numbers (`grep -n _complete <prereq>.constant` and the gate constant), then
report it with `t.blocked` as a `content_bug`. Never `::setvar` the prerequisite up to the gate:
owner rule (e) forbids writing a prerequisite's varp.

## The scaffold's `::complete <folder>` and the Usage line; Tree Gnome Village and Underground Pass arms (sonnet-b44; arms parity3g)

*Origin: author batch sonnet-b44 (losttribe, mm, regicide).*

- `new_quest.py` writes each prerequisite as `::complete <its script folder>`
  (`tools/quest_gate/new_quest.py`, the `setup_cheats.append` beside "prereq self-reference"), and a
  folder is not always the row. The Lost Tribe scaffold emitted `::complete quest_gobdip`, but Goblin
  Diplomacy's row is `quest_goblindiplomacy`. A folder name that is not a row prints
  `Usage: ::complete quest_cooksassistant - name a quest row.` and writes nothing. Monkey Madness's
  `::complete quest_tree` did the same (Tree Gnome Village's row is `quest_treegnomevillage`), and so
  does `::complete quest_death`: Death Plateau's folder is `quest_death`, its row
  `quest_deathplateau` (troll_love, matthew-mbp-m4-b47). Look the row up with `python3 tools/cache_find.py dbtable quest` or `grep -rn '^\[quest_' $(sed -n 's,^server/,OSRS-Content/osrs-content/server/,p' OSRS-Content/osrs-content/pack/osrs243/dbrow.packsources)` and fix the
  scaffold's line before the first run.
- `quest_treegnomevillage` and `quest_undergroundpass` had no arm, and the b44 authors wrote
  `::setvar varp_treequest 9` (Monkey Madness) and `::setvar varp_upass ^upass_complete` plus
  `::setvar varbit_upass_lathas_met 1` (Regicide) instead. That is the route the rule above forbids.
  Both arms exist since parity3g (2026-10-01, QUEST_SERVER_CHEATS.md "Arms added by parity3g"):
  write `::complete quest_undergroundpass` and `::complete quest_treegnomevillage`. The Underground
  Pass arm writes `%varp_upass` only. Regicide's walk through the pass also reads the orb, badge
  and unicorn varbits (`upass_caveorb_1..4`, `upass_paladinbadge_1..3`, `upass_cave_unicorn`) and
  `upass_lathas_met`, which a finished Underground Pass has set. Those are state the completion
  implies, so they belong in the arm: report it as a `quest_cheat.rs2` seam and do not `::setvar`
  them (the matthew-mbp-m4-b47 sampler sent Regicide back partly for this). Any other prerequisite
  with no arm is the same kind of seam: report it and `t.blocked` on it.

## Feldip hunting ground: the damage comes from the wolves; the lent ogre bow is the reward

In Big Chompy Bird Hunting the chompy (level 6) is not what hurts. Wolves roam the swamp bubbles
where the toads are inflated. The committed run was at 10 of 60 hitpoints by `inflateToad.1` (shot
100), began the chompy fight at 11, and ate five lobsters (the `killChompy` detail). An earlier run
without food died after "You start plucking the chompy bird." The `player.died` row came several
rows after the damage and did not name the attacker. Carry food from setup and pass `opts.eat` to
every kill wait here, even a trivial one.

Rantz lends the player his `ogre_bow` (`talkToRantzForBow`), and the test wears it for the kill. The
completion does not add another bow, so `inv.expect_has("ogre_bow")` straight after
`expect_complete` fails. Run `t.player.unequip("ogre_bow")` first, then read the backpack.

## Elvarg dies to the first hit: the spawn is the `elvarg` form, and its block has no hitpoints (FIXED seam31)

*Origin: sampler sonnet-b36 (dragon sent back).*

`m44_150.spawn` places `elvarg`, whose `quest_dragon.npc` block has no `hitpoints=`, so she spawns at
`npc_default.npc`'s 10 HP (the rule in seam pass 24 (a)). Only `elvarg_alive` carries the 80. The
dragon run read her bar at `0/60` after one 10 hitsplat, and she died in 4 ticks
(`234-killElvarg.png`). The gate cannot tell that from a real kill, so check a boss's first bar
reading against its hitpoints. Fix the content block before re-authoring the quest.

FIXED seam31: `quest_dragon.npc [elvarg]` (the multinpc PARENT the spawn places and the server
fights) carries the cache's own block: hitpoints 80, attack/strength/defence/magic 70, and the
defence params (the osrs243 .npc records [elvarg]; OSRS wiki Elvarg). The proof run read her bar 60/60 ->
52/60 after a 10 hitsplat and killed her in 68 ticks with five lobsters eaten. A quest boss whose
spawn is a multinpc parent needs its stats on the parent; the client only draws the child.

## A level-191 boss dies in seven ticks and never hits back: it has no `.npc` block at all (Contact!)

*Origin: sampler matthew-mbp-m4-b53, round 3 (contact sent back).*

**FIXED for Contact! by seam pass matthew-mbp-m4-b53-seam4 (OSRS-Content 4fa2748185).** The new
`quest_contact/osrs243/contact.npc` carries the wiki block (oldid 15328051) and the Contact!
summons (`_b`, levels 66/68). Proof: `b53s4_scarab_fight_e` read 130/130 from the server, 108/130
after 8 ticks, dead after 131 ticks with 13 sharks eaten. The check below still applies to any other
`npc_add` boss. How to stage the fight now: "A real level-191 boss beats a whip" (end of this file).

Contact!'s Giant Scarab (`contact_scarab_boss`) has no block in any server `.npc` file. The only
entry is `npc_anims.generated.npc`, which holds animations and no stats. The engine does not seed
combat stats from the cache's `stat1..stat5` (`npc_def_seed_from_cache` copies only the bonuses), so
the boss spawns with `init_defaults`' 10 hitpoints and attack/strength/defence 1. Its minions
(`contact_insectoid_mage`, `contact_locust_lance`, `contact_locust_bow`) have the same defaults. The
run read the bar at 21/30 after one 3 hitsplat. The boss died 7 ticks after the first swing, and the
player stayed at 99/99. The wiki (Giant_Scarab_(Contact!) oldid 15328051) gives level 191, 130
hitpoints, attack 169, strength 190, defence 169, ranged 190 and a max hit of 20.

The pack report prints `hp` beside `vislevel` for every SPAWNED npc. An npc added by `npc_add` in a
script is not in that report, so grep the server `.npc` files for its `hitpoints=` line. If there is
none, the fight is not real. Author the block, or a `quest_<x>.npc` block for the multinpc parent,
before you write the kill rows. Elvarg (above) had a block without `hitpoints=`. This boss has no
block at all.

## Troll Stronghold: Dad's surrender page is closed by a pending attack click

*Origin: the Troll Stronghold author (sonnet-b36).*

In the Dad fight loop, put `t.ticks(2)` after each `t.player.attack("troll_champion", 2, 3)` before
you look for the chat. Without it, the pending attack click can close Dad's "Stop! You win." page
before the loop reads it, which makes the fight flaky. `troll.lua` has the working loop.

## A large boss's guide WorldPoint is its centre tile; "You need a Slayer level of 40" (Royal Trouble, vm-b1-seam1)

A Quest Helper `NpcStep` WorldPoint for an npc bigger than one tile is the tile under its model's
centre (RuneLite `Actor.getWorldLocation`), not the south-west anchor `npc_add` and `t.npc.nearest`
report: subtract `(size-1)/2` on each axis. Royal Trouble's Giant Sea Snake (5x5) is at the guide's
2615,10280 as its middle, `nearest` reads SW 2613,10278; melee it from 2613..2617,10277, anywhere
else on the shingle it shoots you (poison). It needs Slayer 40: below that, Attack writes "You need
a Slayer level of 40 to attack this creature." and no swing (`hp no bar -> no bar`). Stats are the
wiki's (100 hp, def 160): seam-facts, Seam pass vm-b1-seam1 (d).

## Shooting through an arrow slit; `I can't reach that!` on a target behind walls (Heroes' Quest, b51-seam2)

A wall whose loc has `blockrange=0` (Heroes' Quest's `snipable_wall`, 2780,3198 in `maps/m43_49.jl2`)
lets a ranged or magic attack through from the tile beside it, and only from there: stand ON the
slit tile with a plain `walk_to` inside the room (never a goto), wear the bow and arrows, then
`t.player.attack(npc, 2, ticks)` and `t.npc.await_dead_engaged`. The same press on a target with no
line through the slit (Grip at his spawn, 2774,3192, before the partner's lure) answers `refused ...
the SERVER refused the swing: 'I can't reach that!'` with `hp no bar -> no bar`: the target is out of
reach, not unhittable. Bring the target into line first (for Grip, `::hero_partner_lure`,
seam-facts: Seam pass matthew-mbp-m4-b51-seam2 (a)), then attack. Proof:
`build/quest_gate/seam2_hero_full_a` rows 35 (refused before the lure) and 38-41 (hit 22/30, dead
in 8 ticks, player still on 2780,3198).

## A drain row reads the stat back at base; an owner-raised boss stands still (Porcine of Interest, b52-seam1)

Two engine facts that bite a row asserting a boss's special effect. First (FIXED b53-seam2, see
the next heading): ANY xp gain used to raise a drained stat back to its base level, which LostCity's
`addXp` does not do, so a Sourhog spit's 90% Attack drain was gone the moment you earned Attack xp.
A drain now survives xp; still poll the stat each tick.
Second, a quest boss raised with `npc_setowner` + `npc_setmode(opplayer2)` (`porcine_sourhog_second`)
does not walk to an idle owner. Engage it with `t.player.attack` before you wait on its attacks.
The second is an OPEN engine seam (seam-facts: Seam pass matthew-mbp-m4-b52-seam1 (d)).

## "Your Magic level is not high enough" after a draining walk; "Your hands are full, mister!" (Desert Treasure, b53-seam2)

A drained stat now STAYS drained through xp gains (LostCity `Player.ts:1841-1851`; seam-facts: Seam
pass matthew-mbp-m4-b53-seam2 (a)), and a level-up adds only the levels gained. So a content drain
(the Ice Path cold, the Sourhog spit, a `stat_sub`) is real for the rest of the walk, and a cast or
wield gated on that stat can refuse after it. That is the game, not a driver bug: bring the guide's
restore potions and drink them before the gated action. Desert Treasure leg 5: the cold leaves
Magic 57/99 at Kamil and Fire Blast needs 59; `::give 4dosestatrestore 2` as a bring-along (Quest
Helper DesertTreasure.java:685 `restorePotions`), then `t.player.inv_op(<dose>, 1)` per dose. Prove
the drink with the skill reading (`attack 57/99 -> 96/99`), not the verb's settle: a dose swaps the
obj. A hand-over into a full pack refuses ("Your hands are full, mister!", deserttreasure.rs2:1163),
and `::give shark N` fills free slots only ("Gave 4 x Shark, 12 did not fit"), so eat or drop one
first (`freeSlot-eatShark`).

## A drop hunt lands too few drops for its kills, or the kill loop reads "I'm already under attack." (In Search of Knowledge, matthew-mbp-m4-b52)

Symptom: a kill-for-drops loop runs out of frames well short of the drops the quest needs. In Search
of Knowledge needs twelve tattered pages, and red dragons drop one in 10 (`[proc,isok_page_drop]`,
`insearchofknowledge_locs.rs2:166-176`; hosdun spiders 1 in 30, baby red dragons 1 in 25, druids
1 in 20). Sixty kills used 415,000 frames and landed six pages. Two things slowed the loop down:

- Attacks refused with "I'm already under attack." The Forthos dungeon is single-way, and every
  aggressive type in it claims the player between kills, including the type you are hunting. Put
  `::passive` in the setup for every type there (`red_dragon` to `red_dragon4`, `babyreddragon`,
  `hosdun_druid`, `hosdun_spider`). A passive npc still dies and still drops (`::passive <npc_symbol>`
  above).
- Misses. A rune scimitar against a red dragon's defence took 80 kills (8 pages) to reach the
  480,000-frame ceiling. A high-accuracy weapon (`osmumtens_fang`) gets twelve pages inside it. Stage
  it with the combat levels, an anti-dragon shield (`dragonfire_shield`) and food as bring-alongs.

Before raising `max_frames`, count the kills: pages needed times the drop rate. A `::give` of the
drops is not the fix (coverage-and-gate: "A `-- GUIDE-GAP:` over a `::give` of a quest drop").

## A boss's first bar reading cannot tell 130 hitpoints from 10: read the server

*Origin: seam pass matthew-mbp-m4-b53-seam4 (Contact!'s Giant Scarab).*

The client health bar is 30 units wide whatever the npc's hitpoints, so `hp no bar -> 21/30,
hitsplat 3` reads the same on a 10-hp npc and on a 130-hp one. To prove a boss carries its real
block, read the server. Contact! has `t.cheat("::contact_scarab_hp")`, answered by
`t.msg.expect("Giant Scarab hitpoints")` with `Giant Scarab hitpoints 130/130 attack 169 strength
190 defence 169 ranged 190` (`[debugproc,contact_scarab_hp]`, `contact_scarab.rs2`). For another
boss, a `[debugproc]` that prints `npc_stat(hitpoints)`/`npc_basestat(...)` of the nearest copy is a
test read, not a content change. Then check the bar falls slowly: Contact!'s boss read 108/130
after 8 ticks of melee.

## A real level-191 boss beats a whip, no armour and 10 lobsters: stage the guide's gear

*Origin: seam pass matthew-mbp-m4-b53-seam4 (Contact!).*

Once Contact!'s Giant Scarab had its wiki block (130 hp, max hit 20, poison 9, four level-66/68
summons), the round-3 staging (abyssal whip, no armour, 10 lobsters, eat below 50) died 73 ticks
into `await_dead_engaged`. Slash against its slash defence 99 barely lands. The staging that wins is
`rune_full_helm`, `rune_chainbody`, `rune_platelegs`, a `zamorak_spear` (the wiki's advice: weaker
to stab) and sharks. It took 131 to 213 ticks. `rune_platebody` refuses without Dragon Slayer, so
use `rune_chainbody`.

Food is not reproducible from one run. The embedded server's clock is not locked, so the same staging
ate 18 sharks in one run and all 20 in the next (lowest hp 19/99). Give a quarter more food than the
worst run you saw (Contact!: 25 sharks), or add prayer. Take the gear from the guide's
"recommended" list and the boss page's weakness. Do not take it from the last green run.

## "You have been poisoned!" right after a death respawn

*Origin: seam pass matthew-mbp-m4-b53-seam4 (open, not fixed).*

A ranged hit that poisons is queued. If the player dies before it lands, it lands after the
respawn: `b53s4_scarab_fight_b` printed "You have been poisoned!" in Lumbridge. Death does not clear
the queue (`skill_combat/osrs243/poison.rs2`, engine/shared). If a row after a death reads poison or
hp, expect it. The fix is an engine/shared seam.

## A boss you cannot reach on foot drains 21 Prayer a swing at range, and outlasts the food (Swan Song's Sea Troll Queen, b54-seam3)

The Sea Troll Queen stands in the sea at 2347,3704. No route reaches a tile beside her: an Attack from
melee answered `I can't reach that!` (`b54s3_queen_melee_a`), and `m36_57` blocks the shore at z 3702
and 3703. So the wiki's strategy, melee with Protect from Magic, cannot be used, and the fight is at
range. Fight from the open beach tile `goto_tile(2347, 3701, 0)`.

- **With any overhead protection prayer on, at range, every swing drains 21 Prayer and does no damage**
  (wiki Sea_Troll_Queen oldid 15215925: "drains over 20 Prayer points at once"). Measured: Protect from
  Magic on, prayer 99 -> 34 in 9 ticks, hitpoints unchanged (`b54s3_queen_rcb_a`). Prayer potions cannot
  keep up. A dose restores 31, she drains 21 every 4 ticks, and `t.player.inv_op` on a potion took
  14-18 ticks to settle (`b54s3_queen_pray_d` died with the Queen at 85/200).
- **Without prayer she hits Water Wave for 30+ every 4 ticks.** With 99 Ranged, a magic shortbow and rune
  arrows, a coif, d'hide chaps and vambraces, and Defence 80, the kill ate 16 sharks
  (`b54s3_round4_copy_a`, lowest hp 23/99) and 22 sharks (`b54s3_queen_kit_b`, lowest 13/99). One run
  died after 23 sharks with her bar at 28/80 (`b54s3c_full_franklin`). That is more food than the setup
  can hold beside the quest's own items. A mid-run `::give` of food is a trap 16 cheat. The driver now
  has bank verbs (below, "Bank the fight food"), so the food can wait in a bank; the reach from the
  beach is still an open map seam. Do not paper over it in the test.
- Her bar is 80 units wide, so read the server: `t.cheat("::swansong_queen_hp")` then
  `t.msg.expect("Sea Troll Queen hitpoints 200/200")` (seam-facts: Seam pass matthew-mbp-m4-b54-seam3 (a)).

## Bank the fight food: `::bankgive` in setup, `t.bank.withdraw` before the fight (b56-seam2)

*Origin: seam bank_withdraw_and_deposit_verbs, matthew-mbp-m4-b56-seam2, for Dream Mentor (ecd69a678).
The verbs live on batch branch matthew-mbp-m4-b56 and reach v3 with its PR.*

- **Stock the bank in `setup`, never in `run()`.** `::bankgive <obj> <n>`
  (`general/osrs243/misc/cheat_bank.rs2`) puts objs straight into the bank and replies `Banked N x
  Shark; the bank holds N.` It is the bank-side twin of a setup `::give`: only what the guide lists as
  brought along. `t.cheat("::bankgive ...")` after `t.quest.bind` answers `refused ... SETUP cheat`
  and sends nothing (core.lua `QD.cheat`).
- **Open the bank by its booth, walked to.** `t.bank.open("lunar_moonclan_bankbooth", 2, { at = {
  2099, 3920 } })` presses the booth's own Bank op (op 2 on 60 of the 78 booth records, op 1 on
  chests, `bank_booths.rs2`) and waits for `bankmain` and the bank container. Walk into the bank room;
  never `goto_tile` past its door. The Lunar Isle bank's south doorway at x 2099 has no door loc.
- **Free slots first, then withdraw.** Deposit the tools whose steps are done
  (`t.bank.deposit("hammer", 1)`), then `t.bank.withdraw("shark", n)`. Leave a slot for a reward item.
  `ok` means both counts moved: `bank.withdraw: shark backpack 2 -> 24 (+22), bank 24 -> 2 (-22)`
  (build/quest_gate/s2dm_bank3 row 213). A full backpack is `refused backpack full -- ... the server
  said: You don't have enough inventory space.`; an obj the bank does not hold is `not_found` with no
  press. `n` may be `"all"`.
- **Close it with `t.check("x-bank-close", t.bank.close())`.** `t.exec(name, t.bank.close)` is `bad
  verb/target`, because close takes no argument. `t.bank.count(item)` reads only an OPEN bank and is
  `closed` otherwise.
- **The fixture's bank is not empty.** `fresh_lumbridge.ini` carries ten bank slots, 250000 coins
  among them (`s2bank_probe1` row 9). Do not assume a fresh bank holds nothing.

## Fewer sharks at the boss than the setup gave; the food runs out and the kill still passes at 1 hp (Swan Song round 5, b54 sampler)

*Origin: the matthew-mbp-m4-b54 round-5 author and reviewer doc_gaps, and the sampler's send-back.*

- **`::wield` in setup frees the slot, so wear the gear before the food is given.** A `::give X` then
  `::wield X` pair leaves the backpack empty of X. Give and wield the bow, arrows and armour first,
  then `::give shark N` last. Round 5's first run gave 14 sharks while the gear was still in the pack,
  and only 11 fit.
- **`::give` truncates and the setup still passes.** The server prints "Gave 4 x Shark, 12 did not fit",
  but no row fails. Read the food you really carry at the fight (`t.inv.count("shark")` in a
  `killQueen-food` row). The ledger is the only place that shows it.
- **The food is capped by the leg where the pack peaks, unless you bank it** (next section: the bank
  verbs landed in matthew-mbp-m4-b56-seam2). Without a bank, count the slots there, not at the boss. Swan Song peaks on the fishing leg: 4 bones, 2 soft clay, the hammer, the net
  and 5 raw monkfish leave room for 15 sharks, and with 16 the fifth cast failed (`inv.await` 4 -> 4).
  Drop each tool once its step is done (tinderbox and logs after the firebox, the net after Arnold,
  the hammer after the walls) with `t.player.drop` and an `expect_absent` row.
- **A kill that ate every shark is not a green.** `await_dead_engaged`'s detail saying `OUT OF shark`,
  or a death shot whose hitpoints orb reads 1, means the next run can die. The sampler sent round 5
  back for that: 15 sharks eaten, the Queen at 4/80 when they ran out, the player at 1 hp at the scroll.
  Lower her hit chance with gear before you add food. `black_dragonhide_body` (magic defence +45) is
  not quest-gated: `levelrequire.rs2:178` gates only the green `dragonhide_body`. With the coif, chaps
  and vambraces that takes magic defence from 35 to 80. Eat to full before the first Attack, too
  (round 5 opened the fight at 72/99 because 72 was above `below=60`).

## A note says one more food item cannot fit: count the pack leg by leg first (Swan Song round 6, b54 sampler)

*Origin: the matthew-mbp-m4-b54 sampler's check of round 6.*

- **Round 6 kept 15 sharks** and noted that a 16th was impossible because of the hammer slot at Franklin.
  Counted leg by leg, 16 fits:
  - setup: 3 rune stacks, 5 bars, 2 soft clay, logs, tinderbox and 16 sharks make 28 slots;
  - entrance: the runes are gone and 3 bones are added, so 28;
  - Franklin: the log is burned, the tinderbox dropped and the hammer added, so 27;
  - fishing: the sheets are used and the hammer dropped; 4 bones, 2 clay, the net, 5 raw monkfish and
    16 sharks make 28.
  The sampler's scratch copy proved it (`fish-cast-5-raw` 4 -> 5), and the fight ended with 4 sharks
  left instead of 3.
- **Prove a slot claim with a scratch copy, not a note.** Run
  `run.py --script <copy.lua> --name <name> --no-build --no-publish`; Swan Song takes 18 seconds.
- **Put the margin in the margin row.** `t.exec` returns the verb's detail. Read the lowest hp and the
  ticks from it: `local _, d = t.exec("killQueen-dead", t.npc.await_dead_engaged, ...)`, then
  `d:match("lowest hp (%d+)/")` and `d:match("dead after (%d+) tick")`. Record the food staged, eaten
  and left beside them.
- **A rerun of the same file is not a variance sample here.** Five quest-mode runs (two with 15 sharks,
  three with 16) all read 144 ticks, 12 eaten and lowest hp 24. The same 16-shark kit run through
  `--script` read 130 ticks and 11 eaten. Two identical greens are one data point, so a quarter more
  food than the worst run is still the rule.

## An Evil Creature's bar reads `30/30` and the hp orb falls: it is 1 hp, and it hits back for at most 1 (The Eyes of Glouphrie, matthew-mbp-m4-b55)

*Origin: the round-3 reviewers and sampler of matthew-mbp-m4-b55.*

The reviewers wrote that Evil Creatures are 30 hp here, against the wiki's 1 hp. Half of that is
wrong. `30/30` is the health bar, which is 30 units wide whatever the npc's hitpoints (see "A
boss's first bar reading" above). All twelve blocks in `quest_theeyesofglouphrie/osrs243/eyeglo.npc`
say `hitpoints=1`. The fights took 4 to 24 ticks only because the staged player had Strength 1:
a bronze sword's max hit is then 1, and half the rolls are 0.

The other half is true, and it is the real game. The creatures hit back, at most 1 a swing. In
the round-3 run the player went from 40 to 35 hp over the six fights, with no food eaten.
Settled by seam matthew-mbp-m4-b55-seam1 from the source: wiki Evil_Creature oldid 15349482's
infobox gives `max hit = 1`, Crush, attack speed 4, and an "Attacking" sound effect, and nothing on
the page says they do not fight back. The cache ships the swing (`all.seq [eyeglo_fluffie_attack]`).
An earlier version of this note, and the parity manifest ("retaliate off", "never swings back"),
said the opposite; both were wrong.

`~npc_retaliate(0)` in each `[opnpc2,eyeglo_fluffie_N]` is not what makes them swing. The engine
starts retaliation on every hit (`torirs_server_combat.c` `ToriRSServer_CombatHitNpc`, opted out
only by `retaliate=no`). The proc only starts the fight on the Attack click instead of on the
first splat. Their max hit is 1 because of `strength=1` and `param=strengthbonus,0` in
`configs/eyeglo.npc`: `[proc,npc_melee_maxhit]` gives (1 + 9) * 64 = 640, then (640 + 320) / 640
= 1. `check_theeyesofglouphrie` refuses a `retaliate=no` or any strength other than 1.

What an author does: stage hitpoints and a little food, and record the measured numbers in each
kill row (ticks to death, and hp before and after from `t.skill.read`). Expect the orb to fall by
a point or two on the slower kills. Do not write "30 hp" in a comment. Do not write "hp untouched"
or "they never retaliate" either.

## `t.player.attack` never answers on an npc with no hitpoints: press op 2 (Tale of the Righteous, matthew-mbp-m4-b56)

Tale of the Righteous' Strange Device (`shayzienquest_puzzle_piece`) offers "Attack" but has no
hitpoints, so it never takes a hit and shows no health bar. `t.player.attack` settles on the fight
it expects, and on this npc that fight never starts, so the verb does not answer `ok`, even though
the content ran (`The strange device hums and a crystal turns white.`).

Press the op directly instead:

```lua
local device = t.player.by_symbol("npc", "shayzienquest_puzzle_piece")
t.exec("attackWithMelee", t.drive.click_minimenu, device, 2)
t.exec("attackWithMelee.cleansed", t.msg.expect, "crystal turns white")
```

`click_minimenu`'s `option` is the numeric op slot (2 = Attack here). It is not the menu label.
Grade the content's own message, because no kill row can prove the step. A spell on the same
device still goes through `t.player.cast`.

## A melee quest npc hits once and then stands still: applayer2 with no `[ai_applayer2]` handler (Ghosts Ahoy giant lobster, FIXED matthew-mbp-m4-b56-seam1)

The hp orb stays flat for the whole fight after one hit (quest_ghostsahoy/play 885-896, 23/40).
`ahoy_book.rs2` put the melee giant lobster in `applayer2`, the ranged/magic AP mode ("mostly used
for ranged and magic npc's", LostCity skill_combat/scripts/npc/npc_combat.rs2:22), from its spawn
proc, `[ai_spawn]` and `[ai_queue1]`, with no `[ai_applayer2,giant_lobster]` and no
`[ai_applayer2,_]`: every hit the player landed re-armed a mode with no swing. Fixed in
OSRS-Content 83c8fa8b73: the spawn sets `npc_setmode(opplayer2)` (LostCity
quest_ball/scripts/witches_experiement.rs2:8-9) and the default `[ai_queue1,_]` rung answers
retaliation; `check_quest_combat_contract.py` now refuses applayer2 for it. The lobster hits now
(wiki oldid 15272821: max hit 4): ghostsahoy took the player 23 -> 14 hp, and from about 17 hp
without food a probe ended at 3, so a test should carry food for it. The OPEN rest of this
entry is FIXED in matthew-mbp-m4-b56-seam2 (next section).

## Three more quest monsters never swung: the Slagilith, the Kendal and the Skeleton Hellhound (FIXED matthew-mbp-m4-b56-seam2)

*Origin: seam applayer2_npcs_that_never_swing, matthew-mbp-m4-b56-seam2. All 66
`npc_setmode(applayer2)` calls under `quests/` were audited.*

- **The symptom.** The fight passes, but the hp orb never moves and no health bar shows over the
  player. A Defence 1 probe took 0 hp drops in 60 ticks from each of One Small Favour's Slagilith,
  Mountain Daughter's Kendal (`mdaughter_bearman_fighter`) and In Search of the Myreque's Skeleton
  Hellhound. The hound's own `[ai_opplayer2]` only re-set applayer2, so every swing on its attack
  clock was spent on a mode change.
- **The fix**, the lobster's: the spawn proc sets `npc_setmode(opplayer2)` and the applayer2
  `[ai_spawn]`/`[ai_queue1]`/`[ai_opplayer2]` overrides are gone, so the default melee rungs answer
  (`[ai_queue1,_]`, `[ai_opplayer2,_]`; LostCity skill_combat/scripts/npc/npc_combat.rs2:1-4).
  After it the probe read 10 / 7 / 10 drops with largest steps 13 / 9 / 12, the wiki max hits
  (Slagilith oldid 15258101, The_Kendal 15199460, Skeleton_Hellhound 15199509).
  `check_quest_combat_contract.py` pins opplayer2 and refuses applayer2 for all three.
- **What a test sees now.** These fights cost hp: routequest's hound took the player to 41-50/80,
  onesmallfavour's Slagilith to 70, mountaindaughter's Kendal to 49. All three committed tests stay
  fail=0, but carry food and write a margin row.
- **The rest swing.** thrantax, bim_golem_boss, ga_beast (its own `[ai_opplayer2]`) and
  hauntedmine_boss_ghost (it swings from `[ai_timer]`) hit the probe player; every other applayer2
  quest npc has its own or a category `[ai_applayer2]`. The 218 calls outside `quests/` are not
  audited.
- **Rule for content.** A quest monster that attacks the player is spawned in `opplayer2`.
  `applayer2` is only for an npc with an `[ai_applayer2,<npc>]` handler; with none the engine fires
  nothing (`torirs_server_world.c:5249`, `torirs_server_combat.c:3013`).
- **Probe recipe.** `::spawn <npc>` fires `[ai_spawn]` (`world.c:15056`), so "stand beside it at
  Defence 1, attack, count the hp drops over 60 ticks" tests any quest monster's swing without
  staging the quest; only the varps its `[opnpc2]` gate reads need `::setvar`
  (`build/seam_state/matthew-mbp-m4-b56-seam2/a2probe/`).
- **Not fixed:** `aggressive_melee` huntmode never aggroes (`torirs_server_content.c:1851` maps
  only `aggressive`), and the Slagilith's and Kendal's attackrate is 6 where the wiki says 4.

## A margin row reads full hp after a real fight: prove the npc swung (Ides of Milk's Brutus, b60 sampler; Brutus FIXED b62-seam1)

`killBrutus.margin` read `lowest hp 99/99, eaten 0` in all three fixer runs. That looks like a
fight that never threatened anyone. It was a real fight. Brutus's melee has attack 12
(idesofmilk.npc:31), so it cannot land on 99 Defence and rune armour. His specials ignore defence
(`~cowboss_special_damage`, idesofmilk_locs.rs2), but each one rolls `randominc(19)`.
The sampler's probe run read the chat ring after the kill with `t.msg.last(40)`. It found three
`You dodge out of the way of Brutus's charge.` lines while the player stood still, attacking.

Most likely the growl lane (`~cowboss_growl_hit`) is measured from `npc_coord`, which is a
multi-tile npc's south-west tile. A player beside his east side at z+2 is then outside the
lane's `abs(cz - oz) <= 1`, so a stationary attacker on that side dodges every charge. This is a
content seam and not a test defect. FIXED matthew-mbp-m4-b62-seam1 (seam-facts: Seam pass
matthew-mbp-m4-b62-seam1 (d)): both specials are measured from his 3x3 footprint and resolve after
3 ticks; the re-run's `killBrutus.margin` read 85/99 and 95/99.

When a margin row reads full hp, put the npc's own attack evidence in the detail: its attack or
special chat lines from `t.msg.last`, or a block hitsplat. A reviewer can then tell "it swung and
missed" from "it never swung" (see "Three more quest monsters never swung" above).

## A margin at 99 Defence and 99 Hitpoints proves nothing when the guide names no levels (Vampyre Slayer, b60)

The committed Vampyre Slayer stages 99 Attack, Strength, Defence and Hitpoints. Count Draynor
then never hits, so `killDraynor.margin` reads `lowest hp 99/99` and the margin row checks nothing.
Quest Helper names no combat levels for the fight. A copy staged at the gear's own minimum levels
(Attack 40, Strength 40, Defence 30, Hitpoints 40 for the committed weapon and armour) still
passed 60/60. Its lowest hp was 39/40 with no food eaten, because the garlic weakens him
(`build/orchestrator/fix_b60/r2/vampire_guidelevels.lua`, `vampire.run2-guidelevels.log`).

When the guide names no levels, stage the lowest levels the staged gear needs to be worn, not 99.
The fight is then a real one, and a full-hp margin row is evidence and not an artefact of
staging. Spirits of the Elid's golems read 60/60 at Defence 50 for the same reason. A probe at
Defence 1 showed them landing hits.

## A quest boss with no `hitpoints=` fights on the engine's 10: `hp no bar -> 24/30` after one hit on a "level-150" (matthew-mbp-m4-b67-seam1, b68-seam1)

*Origin: the b67 triage of Rum Deal's Evil spirit and Wanted!'s Solus Dellagar.*

A quest boss with no `hitpoints=` in any `.npc` section fights on the engine default (10 hp, stats
1). The ledger tell is the first bar reading: `hp no bar -> 24/30` after one ordinary hit on a boss
the wiki gives 90 hp, and a kill in a handful of ticks. **FIXED for both in b67-seam1:**
`quest_rumdeal/osrs243/rumdeal.npc [deal_evil_spirit]` (wiki Evil_spirit oldid 15199641: hp 90,
170/146/100, crush, speed 4, aggressive, 30% Air weakness) and `wanted.npc [solus]` (wiki
Solus_Dellagar oldid 15204754: hp 40, 25/25/25, strbns 16, magic def 72, speed 3). The spirit now
reads `27/30, hitsplat 7` after the first hit and dies in 56 ticks (was 16); Solus in 36 (was 8).

A page max hit above what the sourced stats roll through `~npc_melee_maxhit` (the Evil spirit's 28
against 16) is a sourced disagreement, not a reason to invent a strength bonus: the fix is the
boss's own swing rolling a constant (Swan Song's `ssq_queen_melee` pattern). **FIXED for the spirit
in matthew-mbp-m4-b68-seam1:** `[ai_opplayer2,deal_evil_spirit]` (`deal_combat.rs2`) rolls
`^deal_evil_spirit_melee_maxhit = 28` (`rumdeal.constant`) with the spirit's own crush accuracy and
lands through `~playerhit_n_melee`. A scratch fight at Defence 1 read one-tick hp drops of
`26,26,16,16,24,24,...,27` (largest 27; the default roll could never pass 16). The committed Rum
Deal fight on 99 Defence then ate all 10 sharks (`killSpirit.margin` lowest 44/99, sharks left 0,
and `killSpider.margin` has none left): pray Protect from Melee for it (the test stages Prayer 47;
the page and `docs/archive/2026-09/quests/rum_deal.md` section 4 say it negates the swing).

**The other 29 test-fought npcs FIXED in matthew-mbp-m4-b68-seam1**, one quest-local block each
(wiki oldid and the osrs243 `.npc` records line in the block's header; `tools/check_quest_combat_contract.py`
`check_test_fought_npc_blocks` pins every line and the manifest row pins the oldid): the Elid golems
(`spiritsoftheelid.npc`), the Feud's Tough Guy and Bandit champion (`thefeud.npc`), both Mourners on
their multinpc ROOT records (`area_ardougne_west/osrs243/mourner.npc` `mournerstew2`, `mend1.npc`
`mourning_overpass_mourner`), Sir Leye, the drink troll, the Ancient Guardian, Cuthbert, the Sand
Snake, Ulfric, the Sourhog, A Soul's Bane's ten (`soulbane_confu_creeper` is cache id 1067, the page's
version 2, STAB; the four fakes are version 1, crush), Twig and Berry (merged into the existing
awake sections of `quest_troll.npc`) and Nazastarool's three forms. Real stats move these fights:
a green test that goes red on one is fixed in the TEST (wait budget, food, a protection prayer),
never by weakening the npc. Two page max hits are still not what the stats roll: the Sourhog's
melee 6 against 4 (its `[ai_opplayer2]` already throws the 20-30 spit), and the hybrid Tolna and
Hopeless creature swing melee only; both are in the combat manifest's known_gaps (those rows stay
`audit-pending`: only the stat blocks were audited, not the encounters' triggers and loot).
