# Script name collisions — closed

**Status: the queue is empty and `sscompile` now rejects a duplicate.** This
file is kept as the explanation of what the rule is and why, because the
failure it describes is invisible at run time and the fix is not obvious from
the error alone.

## The rule

A `[trigger,subject]` may be declared **once** in the whole tree.

Two declarations do not compose and there is no precedence rule. Both take a
script id, but `finish_script` resolves every body back to the **first**
matching name, so whichever file the compiler reaches **last** silently
replaces the other's body — and the loser's id is left permanently empty.

Nothing reported this. The pack loaded, the ids resolved, and the npc or loc
just ran a script that was not its own. It is how these became dead content:

| Quest | What was dead | Beaten by |
|---|---|---|
| Sheep Shearer | Fred the Farmer's entire dialogue | `quest_coldwar` |
| Rune Mysteries | Sedridor's entire dialogue | `quest_templeoftheeye` |
| A Tail of Two Cats | Unferth's quest start; the fireplace chore | its own later stanzas |
| Romeo & Juliet, One Small Favour | the Varrock Apothecary | `quest_atailoftwocats` |
| Giant Mole | mud never extinguished a light | a `return;` stub in `giantmole_ai.rs2` |
| The Great Brain Robbery | every bookcase in the game searched for its book | vs `general_use/scripts/bookcases.rs2` |
| Fletching, leather craft, cooking | knife / needle / leather / cooked_meat uses | assorted quest `[opheldu]`s |

67 groups in all, spanning `opnpc1`, `oploc1`, `oplocu`, `opheldu`, `opnpcu`,
`ai_queue3` and `proc`.

## Sharing an npc or loc between files

One trigger, in the file that owns the subject — normally `areas/`, or the
base quest for a quest's own npc. Every other file keeps its body in a
`[label,...]` of its own, and the canonical trigger branches into it on that
quest's varp:

```
// areas/area_lumbridge/scripts/fred_the_farmer.rs2 — the ONE trigger
[opnpc1,fred_the_farmer]
if (%peng_quest = ^coldwar_fred) {
    @coldwar_fred_talk;          // body lives in quest_coldwar
    return;
}
...Sheep Shearer's own dialogue follows
```

Put the branch for the *narrower* condition first, and never give a shared
trigger a catch-all `else` that answers for states it does not own — a
fallback like `~chatnpc("Afternoon.")` is what swallowed Fred's quest.

For an `[opheldu]` shared by two skills, branch on `last_useitem` (the item
dragged onto this one) rather than declaring the subject twice; where the
canonical trigger's fallback is itself an action — `~attempt_brew_potion`, say
— list the other file's targets explicitly instead of falling through.

## Stacked headers are not duplicates

```
[oploc1,hunting_sapling_full_green]
[oploc1,hunting_sapling_full_orange]
[oploc1,hunting_sapling_full_red]
~hunter_net_take;
```

Distinct names sharing one body. That is supported, and is the right way to
give every variant of a thing one handler. (It was silently broken too — only
the last name got the code, 1,287 times — see `alias_script` in
`src/serverscript/ssc_compile.c`.)

## The related rule: a subject must be of the trigger's own kind

`oploc*` takes a **loc**, `opnpc*`/`ai_*` take an **npc**, `opheld*` takes an
**obj**. Nothing enforced that, and a name can exist in more than one namespace,
so a subject naming the wrong kind still compiled — it just resolved through
whichever namespace sorted first and registered the body under an unrelated id.
Two ways that showed up, 30 times:

    [oploc1,grim_pendant]         grim_pendant is obj 11197 AND loc 24780; OBJ
                                  sorts first, so Grim Tales' pendant filed
                                  itself under an unrelated loc
    [opheldu,mdaughter_cliff_boulder]   the boulder is a loc, so "use rope on
                                  boulder" was never an item-on-item action and
                                  the rope did nothing

The visible symptom is always the same: the thing you click does nothing. 21
were `[opheldu,<loc>]` that meant `oplocu`, 6 were `[opnpc*/ai_*,<loc>]`, 2 were
`[opheldu,<npc>]` that meant `opnpcu`, and one named a varbit that has no loc at
all.

`sscompile` now closes this two ways. It resolves a subject in the namespace the
trigger implies **before** trying "any", which is what fixed `grim_pendant`
without touching content; and when the name exists but not as that kind, it is a
hard error rather than a fallback — a fallback would have quietly recreated the
same 21 inert triggers. `opheldt`/`opnpct` are exempt: their subject is an
interface component (`magic_spellbook:magic_dart`), and the colon is what says
so.

## And the one after that: a name-addressed script with no call site

`proc`/`label`/`queue`/`timer` carry `lookup_key -1` — no trigger finds them, so
a call site is the only way in. A label nothing calls is dead however far the
quest gets, and that is a third distinct way content here has been shipped
unreachable: A Tail of Two Cats had no route to its own completion step, and
nothing in the tree wrote Observatory Quest's `^itgronigen_complete`.

This is the one class the compiler cannot close, because "declared but uncalled"
is legal for a library proc and a caller may live in any file — or in C.
`tools/script_orphans.py` is the checker. It has to discount three kinds of
caller it cannot see, and each of them, left in, produces more noise than signal:
`debugproc` (typed as `::name`), `selftest*.rs2` (driven by the C harness), and
the 153 scripts the engine invokes through `SSVM_ProviderGetByName` with a
literal bracket name.

What it reports now is 1 label (`not_written_yet`, a deliberate placeholder), 2
queues (the trawler flood control, a deferral stated in its own file), and 69
procs. 32 of those are the `general/scripts/misc` parity library and ~19 more
carry a stated deferral. The remaining **18 are silent** — a helper written and
its caller never wired:

    crystal_add_charges_held      crystal_get_charges       demon_has_prysin_key
    dov_spawn_chaos_golem         elem2_started             forget_meets_requirements
    farming_compost_sync_transmit farming_falador_herb_row  farming_falador_herb_set
    farming_patch_get_state       farming_patch_set_state   farming_patch_is_weeded
    garden_has_vine_seeds         hunter_net_restore_tree   mta_alchem_try_alch
    probe_rangebonus              sa_reset                  trawler_rip_net

Left as a queue on purpose. Each needs a judgement about where its caller
belongs, and guessing is worse than the gap: `farming_patch_set_state` next to a
patch system that now stores state another way would double-write it.
