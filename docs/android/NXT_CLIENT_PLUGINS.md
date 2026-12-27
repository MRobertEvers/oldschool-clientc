# The "Activities" settings, as builtin plugins

> **Historical implementation record — plugin API examples are superseded.**
> This document preserves the research and rollout history for Activities
> settings. Its `ToriRS_PluginDef`, flat `ToriRS_PluginApi`, and subscription
> examples describe the removed V1 API; new and maintained plugins use native
> V2 modules and callbacks from
> [GAMECHROME_PLUGINAPI_V2.md](../archive/2026-09/android/GAMECHROME_PLUGINAPI_V2.md).

The **All Settings** panel (interface `134`, `settings`) has an **Activities**
category, and until now not one row in it did anything. The rows are drawn --
the panel is built entirely by clientscripts and those work -- and every toggle
writes its varbit. Nothing then reads it. Turning "Highlight hovered tile" on
moves a checkbox and changes nothing on the screen.

This document is the list of what has to be implemented and the shape it is
implemented in.

## Where the list comes from

Nothing here is invented. The category is `struct_3620` (`param_744 =
"Activities"`), whose `param_745` names **`enum_4024`** -- 86 entries, in the
order the panel lays them out. Each entry is a setting struct:

| param | meaning |
|-------|---------|
| `param_1077` | the **setting id**, which every hub switches on |
| `param_1078` | row kind: 0 toggle, 2 dropdown, 4 slider, 5 section header, 6 button, 7 spacer, 9 colour |
| `param_1086` / `param_1087` | title (desktop / mobile) |
| `param_1096` / `param_1097` | description (desktop / mobile) |
| `param_1084` | **display INVERSION, not a default** — see below |
| `param_1230` | default colour |
| `param_1091` | the choice enum, for a dropdown |
| `param_1080` / `param_1081` | the setting this row depends on |
| `param_740` | mobile-only row -- **skipped below** |

The var behind each row was read out of the cache's own hubs rather than
guessed:

- **toggles** -- read `proc script6716(id)`, written `clientscript script3965(id)`
- **dropdowns** -- read `proc script3962(id)`, written `clientscript script3967(id, v, v2)`
- **sliders** -- read `proc script3964(id)`
- **colours** -- read `proc script4181(id)`, which returns `%varN - 1`
- **buttons** -- `clientscript script3969(id)`, whose switch has no case for
  either of ours; the only thing it does for them is `%varbit9657 = id`

Every one of those helpers opens with `if (~script100 = 0) return`, and
`~script100` is true here: `~script1445` returns 1 for `clienttype` 4, 5 **and
10**, and this client reports 10. So the toggles do reach their varbits. The
gap is entirely on the reading side.

To re-derive any of it:

```sh
3rd/rscache/tools/cs2/cs2 decompile --cache cache.osrs239 --rev osrs239 --out /tmp/cs2 6716 3965 3962 4181
```

## Status: 54 of 74

| | rows | |
|---|---:|---|
| **working** | 54 | 30 driven by the cache, 5 by builtins, 17 by the server, 2 by the client |
| **partial** | 4 | 164, and 173 / 176 / 179 |
| **not started** | 16 | classified below -- 6 + 10, and **bucket C is empty** |

The count moved by twelve, and **bucket C -- the twelve rows this document called
"the only open problems" -- is empty**. The paragraph that justified calling them
problems was wrong in a way worth reading before trusting any other
classification here: see bucket C below.

Earlier, the count moved by one. What moved underneath it is larger: **five rows that a
builtin was faking are now driven by the cache's own scripts**, two builtins
are deleted, and the two subsystems that were blocking the whole of bucket A
are implemented.
See "Client triggers" and "Scripted entity overlays" below.

### Working

| id | setting | by |
|---:|---------|----|
| 112 | Tile highlighting | cache |
| 113 | Tile highlight colour | cache + client (picker) |
| 117 | Clear your highlighted tiles | client (button) |
| 172 | Highlight hovered tile | cache |
| 173 | Highlight hovered tile - Always on top | cache |
| 174 | Highlight hovered tile - Colour | cache |
| 175 | Highlight current tile | cache |
| 176 | Highlight current tile - Always on top | cache |
| 177 | Highlight current tile - Colour | cache |
| 178 | Highlight destination tile | cache |
| 179 | Highlight destination tile - Always on top | cache |
| 180 | Highlight destination tile - Colour | cache |
| 189 | Bird nest notification | `nxt-bird-nest` |
| 190 | Highlight entities on mouse-over | cache |
| 247 | Cannon hud | cache |
| 248 | Cannon low on ammo notification | `nxt-cannon-ammo` |
| 249 | Cannon low on ammo amount | `nxt-cannon-ammo` |
| 250 | Cannon out of ammo notification | `nxt-cannon-ammo` |
| 118 | Chambers of Xeric helper | `nxt-cox-helper` -- see "118 is the C++ client's own overlay" |
| 165 | Highlight Agility shortcuts | cache |
| 210 | Highlight Agility shortcuts - Shortcut Requirements | cache |
| 258 | NPC highlight - Display name | cache |
| 259 | NPC highlight - Highlight tile | cache |
| 260 | NPC highlight - Highlight outline | cache |
| 261 | NPC highlight | cache |
| 262 | NPC highlight - Highlighting colour | cache |
| 263 | NPC highlight - Text colour | cache |
| 264 | Display all NPC names above their body | cache |
| 266 | NPC names text colour | cache |
| 267 | Clear your highlighted NPCs | client (button) |
| 269 | Blast Furnace highlights | cache |
| 187 | Ore respawn timer | cache + server (mining lane) |
| 188 | Woodcutting respawn timer | cache + server (woodcutting lane) |
| 243 | Hunter trap timers | cache + server (hunter lane) |
| 367 | Highlight quest start points | cache |
| 368 | Filter quest start highlights based on requirements | cache |
| 374 | Beginner clue scroll warning | server (trail lane) |
| 375 | Easy clue scroll warning | server (trail lane) |
| 376 | Medium clue scroll warning | server (trail lane) |
| 377 | Hard clue scroll warning | server (trail lane) |
| 378 | Elite clue scroll warning | server (trail lane) |
| 379 | Master clue scroll warning | server (trail lane) |
| 416 | NPC highlight - Tagging | cache |
| 451 | STASH units take equipped items | server (trail lane) |
| 453 | Highlight poll booths | cache -- gated on an active poll, which this server never declares |

Every **colour** row above -- 113, 174, 177, 180, 262, 263, 266 -- is "cache"
only for the READ. The cache has no apply for one; the picker that writes it is
this client's, and is the same one for all of them. See "The third half".

### Partial

| id | setting | what is missing |
|---:|---------|-----------------|
| 164 | Highlight Agility obstacles | the objtype half populates; the obstacles need a per-course script |

### Not started, by what each needs

Derived by grepping every clientscript that reads each row's var and
looking at what it CALLS -- measured, not guessed.

**A. reachable now** -- 6 rows, and two of them are now proven

The two things that blocked these are implemented (see below): the cache's
scripts for them are found and run, and the overlays they build are drawn. What
is left per row is a scene that exercises it -- a fishing spot, a cannon, a clue
in hand -- which the mock server does not currently place.

| id | setting | what it needs to be seen |
|---:|---------|--------------------------|
| 120 | Fishing spot indicators | **works** -- see below |
| 121 | Fishing spot indicators - Tools only | **works**, and it is what hid 120 |
| 122 | Fishing spot indicators - Mouse over tooltip | ditto, plus a hover |
| 270 | Clue scroll helper - Overlay | a read clue (`%var3546`) |
| 271 | Clue scroll helper | ditto |
| 277 | Clue scroll helper - Entity highlights | ditto |

### 120 and 121 work, and 121 is why 120 looked broken

Driven at the Lumbridge fishing spots (`0_50_50_freshfish`, absolute 3238,3252,
npc category **280**) rather than reasoned about. The whole chain runs:

```
trigger: npc 35 (subject=1527 category=280) -> script 4531
overlay: op 7200 args ...            <- 3721 creates the layer on the ACTIVE NPC
overlay: op 104  args 39             <- 4553 empties it
overlay: op 103  args 39 5 0         <- ... and creates the icon child
overlay: #39 anchor=0 band=1 box=17,106 36x32 kids=1
highlight: op 7001 (npc) 19 ... 11   <- the spot joins highlight group 11
```

The middle line is the one that was missing, and the reason it was missing is
setting **121** doing exactly what it says. Clientscript 4553 opens with

```
if (%varbit12350 = 0 & $int8 = 0 & $int9 = 0) { ...highlight_npc_off(11); return; }
```

`%varbit12350` is row 121 and it is **inverted**, so 0 is "Tools only ON";
`$int8`/`$int9` are "do I hold the lure/bait tool". A default account standing at
a fishing spot with no rod therefore gets the layer created, emptied, and left
empty -- which on screen is indistinguishable from the feature not existing.
Setting 121 to 1 ("show regardless of tools") fills it immediately.

So both rows are honoured; what was missing was a rod, not an implementation.
That is worth writing down because "the overlay has no children" was the same
symptom the scripted-overlay work chased for a different reason, and the two are
told apart only by `TORIRS_OVERLAY_SCRIPT_DEBUG` showing op 104 without op 103.

Recipe (note the UNDERSCORES -- see below):

```sh
SDL_VIDEODRIVER=dummy TORIRS_OVERLAY_SCRIPT_DEBUG=1 \
  TORIRS_SIM_VARBIT="600,12349,0;610,12350,1" \
  TORIRS_NET_CHEAT="tele 0_50_50_38_52" TORIRS_MAX_FRAMES=1100 \
  ./run-live.sh manifests/manifest_osrs239.ini testc test
```

### `::tele` takes underscores, and the comma form fails SILENTLY

`::tele 0_50_50_38_52`, not `0,50,50,38,52`. The comma form answers "nowhere
called 0,50,50,38,52" in the chatbox and the run then continues from wherever
the player already was -- so a headless recipe using it has been exercising the
login tile and reporting whatever that showed. Several older recipes in
`docs/` carry the comma form and are annotated now.

`~tele_resolve` (cheat_tele.rs2) reads ONE word and decides name-or-coord from
its first character; a comma literal is neither, which is why it is a miss
rather than a parse error.

### 247 landed, and what it took

Worth writing down because none of the four things in the way was a missing
opcode, and three of them were silent.

1. **The trigger never fired for it.** LOC_ADD was raised for the map's own
   locs at world-load and for nothing else. A Dwarf multicannon is placed by a
   zone packet four ticks after you click, so it was never a loc the sweep saw.
   The runtime loc-change path raises it now, which covers every server-placed
   loc rather than only this one.
2. **`loc_find` answers a BOOLEAN, and the cannon content read it as a handle.**
   `def_loc $here = loc_find(...); if ($here ! null) loc_del(1);` compiles and is
   wrong in the worst way -- `0` is not `null` for a loc, so the guard passed on
   a MISS and `loc_del` ran with no active loc. Placing the first stage aborted
   the script every time. Pre-existing, and nothing to do with settings;
   `star.rs2:50` still has the same shape.
3. **Two sets of varps for one cannon.** This content keeps its state in varps
   it allocated (`cannon_coord`, `cannon_balls`); the cache's hud reads the ones
   Jagex named (`ownedmcannon_temp`, `rockthrower`). They are mirrored by one
   proc, `~cannon_hud_publish`, called from every writer of either.
4. **A varp with no declaration is server-only.** `ToriRSServer_WorldMarkVarp`
   drops anything without `transmit=yes`, so the values were correct on the
   server and the client never heard them -- which looks exactly like a hud that
   does not work. Both are declared in `cannon.varp` now.

Verified on screen: `overlay: op 7204 args 53185700 6 1 78 42 0` (the cannon's
coord + (1,1), which is `~script6661(3, coord)`), a type-4 text child, and a red
`0` over the barrel -- red because clientscript 6676 colours the count red at
five or fewer.

The same publish is what makes **248 / 249 / 250** fire: `nxt-cannon-ammo` reads
`rockthrower` and `ownedmcannon_temp` too, and until now no cannon ever wrote
either.

**250 no longer fires on this lane, and that is correct.** `cannon.rs2`'s tick
timer says "Your cannon is out of ammunition!" the tick after the count reaches
zero, so the builtin holds its own empty notice for two server ticks and drops
it when the lane speaks -- two messages for one event was the defect. On an
OSRS239 lane the only line this plugin has left is **249**'s, the low one, and
nothing anywhere pre-empts that. It also has no default, on purpose: a harness
that does not write `%varbit14176` is a harness in which the row can never
fire, which is what kept this builtin silent in 307 captures. See
`tools/porcelain_gate/shots/README.md`, `cannon-*`.

**B. the cache implements it; it needs the right context** -- 10 rows

Reclassified by measurement rather than by eye. For every row, the scripts that
READ its var were separated from the one that WRITES it and from the settings
hubs (`6716`, `3962`, `3964`, `4181`, `3965`, `3967`). A row with a real reader
is one the cache already implements; what it is missing is a situation.

| id | setting | its readers | what it is waiting for |
|---:|---------|-------------|------------------------|
| 81 | Last Man Standing fog colour | 1346 | being in LMS |
| 111 | Show normal health overlay | 4731 | interface 303, which only the server opens |
| 116 | Data orbs - Regeneration indicators | 4718 4723 6052 6060 | the orbs' own layout pass |
| 242 | Tears of Guthix timers | 6679 | content that starts one -- the drawable and the server entry points are done; see the timer note below |
| 245 | Herbiboar helper | 4743 6853 | being at a herbiboar |
| 274 | Clue scroll helper - Menu highlights | 6477 6479 | a clue in hand |
| 276 | Clue scroll helper - Clue text | 6634..6644 | a clue in hand |
| 299 | Show enemy name on health overlay | 2103 | interface 303 |
| 300 | Compact boss health overlay | 2101 | interface 303 |
| 301 | Health overlay display type | 2103 | interface 303 |

Three shapes, and none of them is a missing opcode:

- **An interface only the server opens.** 111 / 299 / 300 / 301 all live on
  interface 303 (`hpbar_hud`) and read `%hpbar_hud_npc`, the npc being fought.
  Nothing in the cache opens 303; in the reference the server does, with
  `IF_OPENSUB`.

  **The server half is written** (`src/torirsserver/torirs_server_hpbar.c`):
  once per tick, after the swing, the player's combat target becomes
  `%hpbar_hud_npc` / `%hpbar_hud_hp` / `%hpbar_hud_basehp` and the interface is
  opened into the gameframe's floater slot; a linger keeps it up across the gap
  between one npc dying and the next click, and switching setting 111 off
  closes it on the next tick. Every one of those names is the cache's own --
  including `hpbar_hud_standard_disabled`, which is the row's inversion
  *stated* rather than inferred.

  Verified on the wire with `TORIRS_HPBAR_DEBUG=1` and the `::fightcave`
  harness:

  ```
  hpbar: open iface 303 into 548:43 (live gameframe 548) for npc type 3116 (10/10)
  if-opensub: mount iface=303 under uid=0x0224001c (548<<16|28) type=1
  ```

  `hpbar_hud_boss` stays 0 deliberately. Which npcs are "certain bosses" is a
  per-encounter decision the reference leaves to the boss's own content, and
  inventing a list would light the wide bar for the wrong monsters.

  **The ordering is the whole trick, and the obvious order is the wrong one.**
  Clientscript 2099 is 303's onload and it paints nothing -- all it does is

  ```
  if_setonsubchange("script2100(...)", $component0);
  if_setonvartransmit("script2102(...){var1682, var1683}", $component6);
  ```

  so the first paint comes from a var TRANSMIT, not from the load. Writing the
  varps before the `IF_OPENSUB` -- which reads as the careful order, "data
  ready before the panel that shows it" -- is a change with nobody listening,
  and the panel stays blank until the npc's hitpoints happen to move. It opens
  first and feeds on the following tick, and that first feed is FORCED
  (`ToriRSServer_WorldMarkVarp`), because the varp writers dedupe on the
  current value and re-opening onto the same npc at the same hitpoints would
  otherwise send nothing at all.

  What is NOT closed: I have the open on the wire and the mount in the client
  (`if-opensub: mount iface=303 under uid=0x0224001c`), but no screenshot of
  the panel drawing. The `::fightcave` harness is slow and flaky -- the wave
  restarts before an npc spawns more often than not -- so the ordering fix
  above is reasoned from clientscript 2099 rather than observed.
- **A server-driven timer.** 187 / 188 / 242 / 243 all end at
  `[proc,script5482]`-shaped gates, and the overlay itself is 5471 (npc) or
  5478 (coord) -- "run a countdown on this thing for N ticks", which nothing in
  the cache calls because the SERVER calls it by `RUNCLIENTSCRIPT`. (There is a
  third, 5475, for a loc; it is the REFRESH form and takes an explicit start
  and slot, so it is the cache's to call and not ours.)

  **The server half is written.** `~overlay_timer_coord` / `~overlay_timer_npc`
  in `general/osrs243/misc/overlay_timers.rs2`, with the kinds and the entry
  points in `overlay_timer.constant`; the ore respawn is wired at its four
  depletion sites through a new `~mining_rock_deplete`, which does the
  `loc_change` and the countdown together because the duration is one number
  and reading it twice is how the two drift. `::~timer <kind> <ticks>` fires one
  on the tile you stand on, because none of the four rows is reachable from a
  headless session otherwise.

  **The drawable is written too, and it was the last thing.** The three
  segments are component **type 10** shaped by opcode **1128**, and this client
  had neither: `cc_create` mapped type 10 to its `default:` arm (an objbox,
  which draws nothing until SETOBJECT fills it) and 1128 was balanced and
  ignored. Now `UIELEM_RS_ARC` carries the two angles, `CC_SETARC` / `IF_SETARC`
  write them, and `UITREE_EMIT_ARC` reaches the frame translator.

  What it is NOT is a fourth render command. The reference draws one with
  `NXTPix2D::DrawCircularArc`, which is an **annulus** sector -- it carries an
  inner radius as well as an outer one -- so `cc_setfill(true)` and
  `cc_setfill(false) + cc_setlinewid(1)` are one shape with two inner radii, not
  two primitives. `render/torirs_arc.c` answers "the runs of row N" and
  `torirs_frame.c` steps them out as ordinary `FILL_RECT`s, which is why the
  four backends learned nothing: the same argument `torirs_polygon.h` already
  makes, that every renderer can fill an axis-aligned run and the geometry is
  worth solving once.

  Verified end to end with `::~timer 1 200` and `TORIRS_EXIT_BMP`, read as a
  delta against the same frame with no timer running: a 25-pixel disc at the
  layer's box, a translucent wedge from straight up sweeping clockwise, and an
  **opaque** one-pixel band along the arc and nowhere else -- the reference's
  outline is the arc band, not the wedge's radial edges. A second run with
  `::~timer 1 2000` shows the same pie as a thin sliver pointing straight up,
  which is what fixes the angle convention: 0 is up, 65536 is a full turn, the
  sweep runs clockwise.

  `make -C src test-uitree` pins the model and the geometry, because the picture
  cannot: "the setting is off", "the server never started a timer", "type 10 has
  no arm", "1128 is ignored" and "the arc drew wrong" are all the same empty
  patch of grass.

  **And the settings that gate it are measured, not assumed.** The gate is
  `[clientscript,script5477]` -> `[proc,script5479]` -> one of 5482 / 5483 /
  6679 / 6680, all of it the cache's; the server only says a countdown started.
  Run them through the CS2 harness with the rows driven by `TORIRS_SIM_VARBIT`
  (`tools/perf/cs2_cases/overlay_timer_gates.json`):

  | gate | all on | dropdown = 1 | all off |
  |------|-------:|-------------:|--------:|
  | 187 ore `5482` | 1 | **0** | 0 |
  | 188 woodcutting `5483` | 1 | **1** | 0 |
  | 242 Tears of Guthix `6679` | 1 | 1 | 0 |
  | 243 hunter trap `6680` | 1 | 1 | 0 |
  | `~script5324` find a pickaxe | -1 | -1 | -1 |
  | `~script5314` find an axe | 1359 | 1359 | 1359 |

  The middle column is the one worth reading. **187 and 188 are given the same
  dropdown value and answer differently**: 187's "only while mining" mode calls
  `~script5324`, which walks `enum_5984` against `inv_total(inv_93, ..)` and
  finds nothing, so the row says no; 188's calls `~script5314` and finds the
  rune axe (1359) the test character carries, so it says yes. That is row 187
  behaving as the **dropdown** it is -- 0 always / 1 only while mining / 2 never
  -- discriminating on the real inventory, and it is not something a boolean
  could have produced.

  **What is NOT closed:** the gate is measured at the script, not observed as a
  suppressed pie. `TORIRS_NET_CHEAT="~timer .."` fires at *login*, before
  `TORIRS_SIM_VARBIT` can land, so a run cannot both set a row and then start a
  timer; and the `RUNCLIENTSCRIPT` it sends is lost outright if it arrives
  before the script host is up, which makes the create racy below ~1500 frames.
  Reaching that end to end wants a frame-scheduled cheat, or
  `TORIRS_SIM_RUNSCRIPT` widened past its four-argument cap (5478 takes five).

  **The call sites are wired**: ore through `~mining_rock_deplete` (row 187),
  woodcutting at the felling site in `woodcut.rs2` (188), and hunter traps in
  `~hunter_trap_slot_init` (243) -- which is where all eight placeable methods
  already route their lay, so the timer arrives with snare, net, box, deadfall,
  pitfall, magic box, rabbit snare and monkey trap at once. Kind 3, Tears of
  Guthix (242), has no content here to start one.
- **A place or an item.** 81, 245, 274, 276 are unverifiable rather than
  unimplemented: a fresh Lumbridge login does not reach LMS, a herbiboar
  or a clue scroll. (118 used to sit here, read off its one cache reader;
  that reader turned out to be the cache stepping ASIDE -- below.)

### 118 is the C++ client's own overlay

The row's one reader, `raids_overlay_content` (4663), does not implement it --
it gets out of the way of it:

```
if (~torirs_duel_notice = 1 & %varbit_cox_helper_disabled = 0) {
    return;
}
```

`~torirs_duel_notice` (proc 100, misnamed here) is "an enhanced client"
(clienttype enhanced / 5 / 10, or 7 / 8), and this client is 10. So with the
row ticked the CS2 points box draws NOTHING -- raid overlay mounted, empty --
and the cache expects the client to draw the helper itself. Unticked, the CS2
box comes back.

The C++ client's helper is in no build we have (the wiki marks it "Mobile and
Steam clients only"; the rev 216 decompilation and the current Mac client lack
every one of its strings, its cache adds only gamevals). Its one picture, the
wiki's `Chambers_of_Xeric_helper.png`, is therefore the spec, and
`nxt-cox-helper` (`src/plugin/plugins/nxt_cox_helper*.c`) is held to it pixel
for pixel: `make -C src test-nxt-cox-helper` paints the picture's eleven rooms
from the shipped art and compares all 25,480 pixels. What it is made of: the
cache's `tradebacking` (graphic_297) at alpha 155, script1192's two frames,
p11 at 0xff981f -- the CS2 box's own art.

What it shows, and from where:

- **the rooms**, in path order, "<kind> ... <name> <A/B/C>", read from the
  instance's dynamic-rebuild TEMPLATES -- the only thing a client is told about
  a layout. The client used to drop that grid after the load; it is kept now
  (`App::rebuild_instance_zones`) and offered as `api->world.instance_zone`.
  A template's row, plane and x cell name the room and its door variant, and
  its rotation plus the variant name its exit, so the path is walked, not
  guessed (`nxt_cox_layout.c`). Checked against the server's own deal:
  `test/raids/cox_helper_layout.lua`, seed 5, all sixteen rows.
- **the points** and **the time**, from the vars
  `raids_overlay_databox_1511` reads. The time is counted by the builtin:
  the cache's own counter (`raids_overlay_timer`, 2289) is installed by the
  script that returned, and only for a clock already above zero -- which is
  why the server now starts it at 1, not 0.
- **the arrow** collapses the room list, as an owned control (a plugin menu
  row sorts under "Walk here").

Unconfirmed, because the picture does not show them: the room names it does
not list (Shamans, Vasa, Vespula, Vanguards, Ice demon, Crabs, Thieving), which
letter is which variant, the collapsed state's look, and the op's wording.

Its shots need the builtin let through the quest gate's plugin rule:
`QUEST_ALSO_PLUGINS=nxt-cox-helper` (and `TORIRS_COX_HELPER_TRACE=1` says why
it is not drawn, and prints its room list).

**C. no reader anywhere -- the client or the server owns it whole** -- 12 rows

~~These are the ones a builtin would have to implement from nothing, and most of
them need a fact this client is not told. 5 wants "whose damage was that", 279
wants "was that my maximum", 182/183 want the server's loot-ownership rule, and
163 / 184 / 268 want per-course, per-task and per-minigame tables that are game
knowledge rather than cache data.~~

**That paragraph was wrong on every count, and the way it was wrong is worth
keeping.** The client IS told whose damage it was and whether it was a maximum;
the per-course and per-task tables are in the cache. The mistake was stopping at
"no clientscript reads this varbit" -- a setting with no cache reader has exactly
two other possible homes, the NXT engine and the SERVER, and neither had been
checked. Both are checkable, and doing so moves eleven of the twelve rows.

The engine reads none of them: grepping the decompilation for all twelve ids
finds three hits and all three are struct offsets, and `ClientVarCache::GetVarbit`
has only four call sites in the whole binary (`Client::GetIfVar`, the CS2
`GET_VARBIT` opcode, `LocType::GetMultiLoc`, `NpcType::IsMultiNpcVisible`).
There is no `HighlightManager`-shaped class for any of these features -- no
`Infobox`, `WorldmapMarker`, `HintArrow`, `BossHealth`, `Slayer`, `Agility`,
`BlastFurnace` or `LootRestrict` symbol exists.

So the reader is the cache after all for two of them, and the server for the
rest. `docs/archive/2026-08/NXT_ACTIVITIES_BUCKET_C.md` is the full measurement.

| id | setting | who reads it | state |
|---:|---------|--------------|-------|
| 5 | Hitsplat tinting | **the cache**, inside the `.hitmark` record | done |
| 279 | Max hit hitsplats | **the cache**, same mechanism | done |
| 280 | Max hit hitsplats threshold | the server (a comparison, not a lookup) | done |
| 10 | Show boss health overlay | the server | done |
| 182 | Iron loot restriction indicator | the server | done |
| 183 | Iron loot restriction messages | the server | done |
| 272 | Clue scroll helper - Worldmap marker | the server, via HINT_ARROW | done |
| 273 | Clue scroll helper - World arrows | the server, via HINT_ARROW | done |
| 163 | Agility helper | the server, via `RUNCLIENTSCRIPT` 5170 | done |
| 184 | Slayer helper | the server, via `RUNCLIENTSCRIPT` 5317 | done |
| 275 | Clue scroll helper - Infobox | the server, via `RUNCLIENTSCRIPT` 6631 | done |
| 268 | Blast Furnace helper | the minigame's own lane, interface 474 | done |

### 5 and 279: the cache branches inside the hitsplat config

`.hitmark` opcodes 17 and 18 are a **multi-var selector** -- a varbit, a varp, a
fallback, then ids indexed by the var's value. It is `LocType::GetMultiLoc` with
the names changed (`HitmarkType::GetMultiHitmark`), and this tree already had the
resolver: `VarPManager_ResolveTransform`.

34 of `cache.osrs239`'s 83 hitmark records are selectors, **25 keyed on varbit
10236 (`hitsplat_tint_disabled`, setting 5) and 9 on 14196
(`hitsplat_maxhit_disabled`, setting 279)**, and nothing in the table is keyed on
anything else. They wrap leaf appearances and they pair: id 16 "damage you
dealt" resolves to leaf 28 either way, id 17 "damage someone else dealt"
resolves to the tinted leaf 29 when tinting is on and to 28 when it is off, and
id 43 is the max-hit wrapper over the same family.

So the fact the old paragraph said the client was not told is **which id the
server sent**. Two halves had to move for it to work: the client resolves the
selector at draw time (`RS_Hitsplats_ResolveType`), and the server sends the
WRAPPER rather than the leaf (`ToriRSServer_HitsplatForViewer`), because a leaf
has no selector and silently answers both settings "off" for every player.

**A third thing had to move that nothing was looking at.** The content tree's
`configs/osrs243/all.hitsplat` had been exported by the *old, broken* hitsplat decoder --
`opcode8=37`, a phantom `opcode49`, `opcode18` as opaque hex. cachepack rejects
those keys, so every `torirsserver-cache` bake wrote near-empty records: **83
records in 318 bytes, every `text` and `duration` gone and all 34 selectors with
them**. Regenerated; `cachepack verify --types hitsplat` now reports 83/83
byte-exact and the client's boot line reads `83 types (83 records, 34 var
selectors)`. That count is printed for exactly this reason -- a cache whose
selectors have been round-tripped away is not a crash and not a warning, it is
two settings that quietly stop having anything to switch.

### The other ten needed one thing, and it was not an opcode

Every server-side row reads a varbit whose base is an ordinary server varp, and
**the panel's write never reached the server**. `VarPManager_SetVarbitOptimistic`
writes the client's copy only, and `VarPManager_ApplySync` overwrites it from
`var_serv` the moment the server speaks about that varp -- so the write was
neither visible to the server nor durable here. `ironman_var_1` alone carries
settings 5, 10 and 279, so one server update to varp 1425 moved all three.

Nothing in the revision closes it. Rev 239's client prot table carries no varp,
varbit or settings packet; NXT's `ClientVarCache::SetVarbit` writes `m_var` and
returns; and interface 134's script family contains no `if_triggerop`. So the
client now mirrors settings writes over `CLIENT_CHEAT` as
`::setting <varbit> <value>` -- see `settings_mirror_varbit` in
`src/game/rs_cs2_host.h` for why that transport and not a new opcode. Scoped by
LEARNING the apply hub from the frame that writes `%varbit9657`, so the 510
clientscripts that write a varbit for some other reason stay silent.

`TORIRS_SIM_VARBIT` mirrors too, which is what makes any of these rows testable
from a headless run at all.

## The reference client settles it

`~/Documents/git_repos/osclient_decompile/osclient-216-mac.c` is a Ghidra
decompilation of the OldSchool **C++** client -- the NXT engine, namespace
`jag::oldscape` -- with mangled symbol names intact. It still carries the
original source paths in its assert and log strings, so the opcode handlers are
findable by name:

```
projects/osclient/ScriptRunnerImpl_7200To7299.cpp
projects/osclient/highlighting/HighlightManager.cpp
```

The opcode switch is a plain `switch` on the opcode number, so a handler is one
grep away -- 7035 is `case 0x1b7b:`, 7200 is `case 0x1c20:`.

Everything below was guessed here first and is now read off that. Two of the
guesses were wrong, and both were wrong in a way nothing on screen would have
called out.

### HIGHLIGHT_*_SETUP, exactly

`HighlightManager::ConfigureChannel(category, channel, colour, thickness,
opacity, flags)`:

| CS2 arg | what it really is |
|---------|-------------------|
| group | channel, asserted `0..31` -- *"Highlight channel ID must be between 0 and %d (inclusive)"* |
| colour | RGB, run through `RunetekColour::RGBToHSL` on the way in |
| **style** | **outline THICKNESS in pixels** (0, 1 or 2) -- not a style enum |
| **opacity** | **fill alpha 0..255**, `jag::math::Clamp(v, 0, 255)` -- not a percent |
| flags | `EntityHighlightBitFlags` |

**`IsEnabled` is four predicates, not one:**

```
HasModelOutline = (flags & 1) && thickness != 0
HasTileOutline  = (flags & 2) && thickness != 0
HasModelFill    = (flags & 4) && opacity   != 0
HasTileFill     = (flags & 8) && opacity   != 0
IsEnabled       = any of the four
```

That is what makes the cache's two odd-looking families work, and testing
either field alone silently drops one of them: the six mouseover groups run at
**opacity 0** (an outline has no wash to be opaque) and clientscript 5198's
hovered tile runs at **thickness 0** (a wash with no border). This client had
guessed "any flag, and a colour", which called a group live on the strength of
bits 16 and 64 alone -- flags that say HOW to draw, not WHAT.

The opacity error was the visible one: treating 0..255 as a percent and scaling
by 255/100 made every wash in the game 2.55x too opaque.

The thickness error outlived it, one layer down. `nxt-highlight` answered
`HasTileOutline` correctly and then had nowhere to put the answer: the engine's
`draw_tile` took an outline COLOUR and no width, and drew the border
unconditionally at the overlay's own two pixels. So the hovered tile wore a
hard opaque rim the cache had switched off -- sampled at the tile's x-centre,
two rows of unblended `0xBEBA6E` above and below a correctly-washed interior --
and the current-tile group's thickness of 2 rendered identically to it, because
both arrived at the same constant. `ToriRS_Graphics::world_tile` carries the
thickness now, and 0 draws no border; `TORIRS_TILE_OUTLINE_WIDTH_DEFAULT` is
the two every caller without a thickness of its own still asks for.

### The membership ops

`highlight_tile_on(coord, group, flags)` -- the last argument is **not** flags.
It is a BOOLEAN, and the handler passes it as `param_4` to
`AddTileHighlight(coord, channel, bool, bool)`, where true means *convert this
world coord to a SOURCE coord first* (`Client::WorldCoordToSourceCoord`). The
tile markers pass 1 and the hovered tile passes 0, which is why a marker
survives an instance and a mouseover mark does not need to.

The `group` argument really is an INDEX, not a mask, even though the manager
stores masks: `AddNPCTypeHighlight` does `*slot = 1 << (channel & 0x1f)` after
asserting `channel < 0x20`.

## Client triggers -- the scripts nothing calls

The single largest thing this client was missing, and it is not an opcode.

Most of what a cache script does, this client already ran: panels open, hooks
fire, buttons work. What it could not reach at all was the family of scripts
that **nobody calls** -- the ones the client is supposed to find and run itself
when an npc walks on screen, when the scene builder places a loc, when the
right-click menu opens. In `cache.osrs239` that is **218 loc scripts and 23 npc
scripts**, and they are where the whole non-highlight half of this category
lives: the fishing spot indicators, the Agility shortcut markers, the cannon
hud, the clue scroll helper, the npc name plates.

The binding is not in a table. It is in the clientscript index's **group
names**:

```
hash       = subject * 256 + trigger          -- this npc type / this loc type
           = trigger - category * 256 - 0x300 -- any subject of this category
           = trigger - 0x200                  -- any subject at all
group name = the decimal string of that hash
name hash  = djb2 of that string
```

and the client walks the three narrowest-first (reference
`ClientScript::Get(ClientTriggerType2::ID, int, int)` ->
`ScriptTriggerHelpers::GetScriptHash` -> `FindTriggeredScript` ->
`HashToJs5GroupString`). See `src/game/rs_client_trigger.h`.

Verified against the cache before a line was written, by dumping the
identifiers out of index 12's reference table and solving the three forms
against them:

| form | example | resolves to |
|------|---------|-------------|
| subject, trigger 37 (loc placed) | 218 loc types | scripts 5110..5720 -- the Agility shortcut handlers |
| category, trigger 35 (npc appeared) | 17 npc categories | scripts 4528..4546 -- the fishing spot handlers |
| global, trigger 35 | -- | script 6693 -- the npc name plate |

The trigger ids come from the reference's own call sites: 35 npc appeared
(`Client::GetNPCPosNewVis`), 36 npc gone (`DestroyNpc`), 37 loc placed
(`OnLoadLocation`), 38 loc changed (`LocChangeUnchecked`), 41/42 player, 82
minimenu opened (`Minimenu::Open`).

**Why this is worth a test rather than a screenshot.** The failure mode is
silence: a formula that hashes the integer instead of its decimal string, or
uses 33 instead of 31, or gets the category bias wrong, answers -1 for every
trigger in the cache -- which is exactly what "not implemented" looked like for
as long as it was. `make -C src test-client-trigger` pins seven real
(hash, group) pairs read straight out of the cache.

### `_7200..7214` is `jag::oldscape::EntityOverlays` -- implemented

The bucket-A family, and it is not a mystery any more:

| op | reference call | anchor |
|----|----------------|--------|
| 7200 | `CreateOverlay()` + `ClientEntity::SetScriptedOverlay(slot, idx)` | the ACTIVE NPC |
| 7201 | `CreateStaticOverlay(slot, coord, LocLayer)` | the ACTIVE LOC |
| 7204 | `CreateStaticOverlay(slot, coord, type=4)` | a COORD argument |
| 7205 | `ClientEntity::GetScriptedOverlayIndex(slot)` | the ACTIVE NPC |
| 7209 | `GetStaticOverlayIndex(slot, coord, type)` | a COORD argument |

The common argument shape is `(slot, X, width, height, Y)`, with the coord
prepended for the 7204/7209 forms. `EntityOverlays::GetLayer(index)` hands back
a `shared_ptr<IfType>` -- **an ordinary interface component** -- and the handler
writes width to `+0x38`, height to `+0x3c` and X to `+0x70` before the script
decorates it with the usual `cc_*` ops. `StaticEntityOverlayType` is bounded by
`IsTypeValid(t) { return t < 5; }`, and `OverlayTypeFromLocLayer` is the
identity, so 0..3 are the four loc layers and 4 is "a bare coord".

`ScriptRunner::SetActiveNPC / SetActiveLoc / SetActiveObj / SetActiveTile /
SetActivePlayer` is the backing state for the `_67xx / _68xx / _69xx` getters,
which confirms the shape this client already implements: one "active subject",
set by a client-op dispatch and by the mouseover.

The `+0x70` field is `IfType::OverlayTypes` -- the BAND, which decides both
where the overlay sits and when it draws relative to the health bar. The scene
pass runs three sweeps against a three-point anchor
(`Client::GetAllOverlayPositions`):

| band | position | draw order |
|-----:|----------|------------|
| 0 | centred on the entity's mid-height point | under the bar |
| 1 | stacked UPWARD from the head | over the bar |
| 2 | stacked DOWNWARD from the feet | under the bar |

Only bands 1 and 2 advance their cursor, which is what lets two overlays in one
band stack instead of overprinting.

**How it is built here.** An overlay is a UITree LAYER parented to the
`entity_overlay` builtin plus a record saying what it hangs off
(`src/game/rs_entity_overlay.h`); `202`/`103`/`104` turn an overlay index into
that layer's component id and then do exactly what the panel-facing op of the
same name does, so `cc_setobject_nonum`, `cc_settext`, `cc_setonvartransmit`
and the rest need no special case. The App projects the anchor and moves the
layer each frame, because where it belongs is a fact about the camera.

Four things went wrong building it, all of them silent, and all four are now
pinned by tests:

- **The npc uid read -1.** `server_slot` is written by the caller *after* the
  spawn helper returns, so the trigger fired too early and every npc's overlay
  keyed on the same absent subject. The trigger moved to the entity-sync path.
- **The subject was written beside the queue call, not into it.**
  `RS_CS2_RunScript` queues; twenty-six npc-add scripts all ran during one
  settle and all saw npc twenty-six. The subject now rides its own one-shot
  task queued in front of the script.
- **Off camera was treated as gone.** An npc that walked behind the camera does
  not project, and reaping on that churned the whole table back to index 0
  every frame. "The subject is gone" and "it does not project" are two answers
  now.
- **A tree rebuild killed every layer, permanently.** Login's gameframe remount
  reclaims everything under the builtin -- including the `cc_setonvartransmit`
  hooks that are the only thing that would ever rebuild an overlay. Nothing in
  the cache re-fires a client trigger, so the client notices a layer that no
  longer resolves and re-raises them.

### Arity errors in this repo's own table

Three, all of the same kind -- a row inherited from the decompiler's vendored
signatures, which is exactly what the table's `known` field flags as unverified:

- **7205 / 7208** were `0 in, 1 out`. Both pop the slot. A GET that did not pop
  answered about whatever the script left below it.
- **202** was guessed as `CC_FINDROOT`, which pushes without popping. It is
  `OVERLAY_FIND`, and **57 call sites in this cache pass it one argument** -- so
  the guess also leaked an int per call. `203` was guessed as
  `CC_CHILDREN_FIND`; it is the overlay's `cc_find`, and nothing in either
  osrs239 or osrs230 calls it.

## Most of it is implemented in the cache, not here

Found after the four plugins below were written, and it changes the shape of
the rest.

The cache does not merely *store* these settings. It **acts** on them, through
the `HIGHLIGHT_*` opcode family (7000..7044) -- 125 clientscripts call one.
Those scripts read the varbit, read the colour row, and hand the client a
highlight GROUP: a colour, a style, an opacity, a flag word, and a membership
list of tiles / npcs / locs / objs / players.

```
[clientscript,script5198]                  // "Highlight hovered tile"
def_int $int2 = ~script5329(174);          //   ... its colour row
if (%varbit12977 = 1) {                    //   ... its own varbit
    if (%varbit12980 = 1) { $int3 = calc($int3 + 16); }   // "always on top"
    _7035(5, $int2, $int0, $int1, $int3);  // HIGHLIGHT_TILE_SETUP(group 5, ...)
} else {
    _7039(5);                              // HIGHLIGHT_TILE_CLEAR(5)
    _7035(5, -1, 0, 0, 0);
}
```

`CS2VM2_Op_Highlight` pops the arguments for all 45 of them and does nothing
with any of them. That is the real reason the category is dead: not that the
varbits are unread, but that the client throws away what the cache tells it.

**24 of the 74 rows name a `HIGHLIGHT_*` script**, and the seven colour rows
feed those same scripts through `~script5329(<setting id>)`. That is where the
Agility obstacles, quest start points, fishing spots, Blast Furnace and clue
scroll helper live -- the cache knows which locs and npcs those are, and this
client has no table for any of them.

Naming a script is not the same as that script doing anything, though: see
"What still does not populate" for what actually fires.

### What landed for it

`CS2VM2_Op_Highlight` already popped every argument correctly; only the host
end was missing. It now has one:

- **`src/game/rs_highlight.{h,c}`** -- the groups, as state. Eight kinds
  (npc / npctype / loc / loctype / obj / objtype / player / tile), each with
  its own 32 groups, each group a (colour, style, opacity, flags) and a
  membership list. It records what the scripts said and answers `GET`
  truthfully; it decides nothing about appearance and draws nothing.
- **`RS_CS2Host::highlight`** -- where it lives, because it is written from
  inside a running script.
- **`api->highlight_next`** -- the groups RESOLVED against live world state,
  one item per thing to draw. The resolution walks the npc, loc and
  ground-item pools, which is the engine's job and not a plugin's.
- **`nxt-highlight`** -- a hidden builtin, ~40 lines, that turns each item's
  flags into draw calls. It has no settings and no opinions: every appearance
  decision was made by a clientscript that read the user's own setting and
  colour, and the moment this plugin starts choosing a colour, All Settings has
  stopped being where that question is answered.

`TORIRS_HIGHLIGHT_DEBUG=1` prints every call with its arguments. When a
highlight does not appear the first question is always "did the script ask for
it", and from outside the VM there is no other way to answer it.

Measured against the real panel rather than reasoned about. Driving a live
headless client to All Settings > Activities and clicking "Highlight hovered
tile":

```sh
SDL_VIDEODRIVER=dummy TORIRS_HIGHLIGHT_DEBUG=1 \
  TORIRS_SIM_CLICK_AT="700,683,482;740,641,448;790,473,317" \
  TORIRS_MAX_FRAMES=860 ./run-live.sh manifests/manifest_osrs239.ini testc test
```

```
highlight: op 7035 (tile) 6 65280 2 50 90        <- on open: the tile MARKERS
highlight: op 7035 (tile) 5 12499566 0 70 10     <- the click: hovered tile
```

`65280` is `#00FF00`, setting 113's default; flags 90 is 2+8+16+64, the marker
group with its minimap bit. `12499566` is `#BEBA6E`, setting 174's default;
flags 10 is 2+8, tile outline and fill. Every constant in the table above, and
every argument slot in `rs_highlight.c`, is confirmed by those two lines.

### The other half: CLIENTOP_* (6700..6709)

Setting up a highlight group is not the same as putting anything in one. The
groups were being set up all along, off their varbits; the scripts that name
SUBJECTS get them from the client-op context, and that was a stub too:

```
[clientscript,script4762]                  // "Mark tile"
if (_7038(_6950, 6, 1) = true) {           //   _6950 = the clicked tile's coord
    highlight_tile_off(_6950, 6, 1);
} else {
    highlight_tile_on(_6950, 6, 1);
}
```

A cache script installs a right-click row with a slot, a label and a script —
`_6708(1, "Mark tile", 4762)`, `_6700(1, "Tag", 6688)` — and removes it with
the DEL form when the setting behind it is switched off. That has landed too:

- **`src/game/rs_clientop.{h,c}`** — the registry (five kinds × eight slots)
  and the dispatch context.
- **`CS2VM2_Op_ClientOpContext`** — the thirteen context getters, routed
  instead of falling to the stack stub.
- **`app_clientop_menu_build` / `app_clientop_run`** in app.c — the rows go on
  the minimenu for their subject kind, and picking one runs its script.

Two things are worth knowing about the dispatch:

**Shift is the client's gate, and the cache asked for it.** Nothing in the
installing scripts tests a key; setting 112's own description does —
"hold shift and right-click the ground to place highlights". Without the gate
every right click on open ground carries a "Mark tile" row above "Walk here".

**The context is scoped by script identity, not by a bracket.**
`RS_CS2_RunScript` queues a task, so the script runs during the frame's settle,
well below the click — a begin/run/clear around the call clears before the
script ever starts, and every context op reads -1. (It did, first time.) So the
context records which script it belongs to and only a root frame of that id may
read it. That is exact here: a client op's script is named by nothing else in
the cache.

`TORIRS_CLIENTOP_DEBUG=1` prints every install and every dispatch.

### The third half: a COLOUR row has no apply anywhere in the cache

Reading a colour row was always the easy half -- `~script5329(<setting id>)`
falls through to `settings_get_colour` (script_4181), a switch from setting id
to `calc(%var<n> - 1)`. WRITING one is not in the cache at all. The op the row
hangs off its swatch is two lines long:

```
[clientscript,settings_colour_input_click](int $int0, int $int1)
if (~settings_op_checker($int0, $int1) = 0) {
    return;
}
```

`~settings_op_checker` plays the panel's click sound and, for a row the player
may not change, prints that row's own refusal message. There is no third
statement. Nothing else in `cache.osrs239` writes `%var3108` -- or any of the
other 48 colour varps -- and interface 288 `colour_pallet` is an empty shell no
clientscript names. In the reference the picker is the ENGINE's, opened from
this op and writing the varp itself.

So "Tile highlight colour" showed the green default swatch, described what it
was for, and did nothing whatever when clicked. Same for every other colour row
on the page. What landed:

- **`RS_CS2Host_ScriptStarted`** (rs_cs2_host.c), called from
  `Task_CS2Run` with the script's arguments already in its locals and no
  opcode run yet. It is the only seam this client has on a script's
  ARGUMENTS, and arguments are the whole of what this one says: which row was
  clicked, and whether the row is enabled. It claims one script id and ignores
  every other.
- **The setting -> varp map, LEARNED rather than tabulated.** A varp read
  performed inside a frame of `settings_get_colour` names that setting's varp,
  and the row builder (clientscript 4182) calls the hub twice while laying the
  row out -- so every row on screen has answered the question before its swatch
  exists to be clicked. Nothing here carries a fifty-line table to keep in step
  with the cache by hand.
- **`app_settings_colour_tick`** in app.c: the picker itself, a
  `TORIRS_CHROME_W_COLORPICK` in the in-canvas chrome, opened beside the swatch
  that asked for it.

Committing to the varp is the whole apply -- the cache does everything after
that, exactly as it always did. Writing `%var3108` fires the var-transmit hooks
the row installed itself, so `settings_colour_input_update` re-fills the swatch
and clientscript 4763 re-runs `_7035(6, <colour>, 2, 50, 90)`. Nothing in the
client knows that the row it just wrote is about tile markers.

Two details are worth keeping:

**`colour + 1`.** The varp holds the colour plus one so that zero can mean
"never chosen", which is what makes the panel fall back to `param_1230`.
Storing the colour raw makes black indistinguishable from unset, and every
value one shade wrong.

**Default is committed verbatim; a pick is quantised.** The chrome's picker
works on the HSL16 axes the renderer draws in, so a picked colour is one of the
palette's 32768 entries -- deliberately, and visibly, since the hex field shows
the entry rather than what was asked for. `param_1230` is not: it is a colour
the cache authored, and "Default" that restored an approximation of it would
never quite get back to where the row started.

### The initialiser is the SERVER's, and it was not being sent

With all of that in place the category was still inert, and the reason was not
in the client at all. Clientscript **4743** is the cache's own initialiser for
the whole layer — it installs the client-op rows and sets up every highlight
group from its varbit. Nothing in the cache calls it. Its two entry points are
clientscript 876, which the reference server runs at login, and 5487, which
takes no arguments; this server sent neither, so a login ran no RUNCLIENTSCRIPT
at all.

`ToriRSServer` now sends **5487** at login, beside the camera-limit script 605
it already sent for the same kind of reason. 5487 rather than 876 because
5488's body is a strict subset of 876's, while 876 additionally wants the login
message's four arguments — a welcome line and a last-login stamp — that this
server does not have. Sending 876 with invented arguments would arm the same
layer and print a wrong welcome message beside it.

### End to end

```sh
SDL_VIDEODRIVER=dummy TORIRS_SIM_KEYHOLD=42 \
  TORIRS_SIM_CLICK_AT="700,250,250,1;720,232,281" \
  TORIRS_MAX_FRAMES=800 TORIRS_EXIT_BMP=/tmp/marked.bmp \
  ./run-live.sh manifests/manifest_osrs239.ini testc test
```

```
clientop: op 6708 set slot 1 script 4762 'Mark tile'      <- login: installed
clientop: tile slot 1 'Mark tile' -> script 4762 (coord=53054608)
highlight: op 7038 (tile) 53054608 6 1                    <- the script's GET
highlight: op 7036 (tile) 53054608 6 1                    <- ... and its ON
```

and the shot has a green tile on the ground, in setting 113's own colour, with
the wash group 6's flags call for. Shift + right-click offers "Mark tile";
picking it marks the tile; picking it again unmarks it.

`TORIRS_SIM_KEYHOLD="<keycode>[,...]"` is new, and exists for exactly this: the
click sims had no way to say "with shift down", and shift is not a decoration
on a right click — it is what makes a whole class of rows appear.

### What the client had to supply

The opcode layer alone drew almost nothing, because a group being SET UP is not
the same as anything being IN it. Five things were missing, and all five have
landed:

- **`CLIENTOP_*` (6700..6709)** and its thirteen context getters -- see above.
  Without them "Mark tile" and "Tag" did not exist and nothing could be put in
  a group by clicking.
- **`MINIMENU_*` (7100..7110)** -- clientscript 5350 is the cache's own
  "Highlight entities on mouse-over": it asks `_7100` what kind of thing the
  pointer is on, confirms with the matching FIND op, and highlights it. While
  TYPE answered 0 the script returned on its first branch. The App publishes a
  per-frame mouseover snapshot into `host->clientop`, and the same snapshot is
  what the `_67xx / _68xx / _69xx` getters fall back to outside a client op --
  those ops are the CURRENT TARGET, not only a client op's subject.
- **`NC_PARAM` (6513) and `LC_PARAM` (6514)** -- 5350 picks which highlight
  group a subject belongs in by reading `param_2312` off its type. Neither
  opcode existed, and neither could: the loc and npc converters dropped the
  param table on the reasoning that "the client is not a script host". It is
  one. Both types now carry the whole table, as objtypes always did.
- **`_3330`** -- the walk destination, `coord`'s sibling. Unrouted it answered
  0, which is a real tile, so clientscript 5210's `if (_3330 ! null)` was always
  true and the destination-tile highlight marked the corner of the map.
- **The three tile refreshers.** 5197 / 5204 / 5210 mark the hovered, current
  and destination tile. Each takes no arguments and reads its subject from an
  opcode (`_6950`, `coord`, `_3330`), and nothing in the cache calls them --
  the reference client re-runs each one when its subject changes, and so does
  this one now, on the edge.

The mouseover highlighter is deliberately NOT driven that way: the cache
re-arms clientscript 4726 on a gameframe component timer and calls 5350 itself.
Measured -- with the client's own edge-triggered call removed, 5350 still ran
89 times over the same window. A second driver for an idempotent script is only
waste.

### What is still not populated, and why

Two reasons now, both measured rather than assumed. There used to be a third,
and it was the biggest:

- ~~**A per-instance hook this client does not raise.** Clientscript 8320 puts
  a poll booth in its group and is called by the reference when a loc comes
  into view; nothing in the cache calls it.~~ **Fixed.** It is not a hook this
  repo had to invent -- it is the cache's own client trigger 37, and 8320 is
  bound to it by group name. It runs now, and so do 240 others, and
  `nxt-poll-booths` is deleted -- see the plugin roster.
- **In-game context.** The Agility obstacle list fills from a per-course
  script, the clue-helper groups from holding a clue. Those are unverified
  rather than broken -- a fresh Lumbridge login does not reach them. What can
  be reached from one was checked: turning setting 367 on adds quest-start npcs
  to npctype group 13, and setting 164 adds its two ground-item types to
  objtype group 9.
- **A server fact.** 453 is gated on `%varbit4337` ("there is an active poll"),
  which this server never writes.

## The shape: hidden builtin plugins

Each feature is a **C plugin**, statically registered in
`src/plugin/torirs_plugin_registry.c`, and marked `.hidden = true` so the
Plugin settings roster does not list it.

The reason for `hidden` rather than just "don't register it in `plugins.ini`":
these are not opt-in extras with a switch of their own. Their switch is the
cache's, in All Settings, where the user already expects to find it. A second
switch in the plugin roster would be a second source of truth for the same
feature, and the two would disagree the first time someone used either one.
So the plugin is *always enabled* and reads the varbit itself; the roster row
would only ever be a way to break it.

`hidden` also keeps the roster honest about what it is: a list of things
*added* to the client. A builtin has no business in it.

### What that costs in API

`ToriRS_PluginDef` grows one flag, and the api table grows the reads a builtin
needs to see its own switch:

```c
struct ToriRS_PluginDef {
    ...
    /** Not listed in the Plugin settings roster. For a builtin whose switch
     *  lives somewhere else -- the cache's own All Settings panel. */
    bool hidden;
};

struct ToriRS_PluginApi {
    ...
    /** The client's live varbit / varp value. READ ONLY: a varp is the
     *  server's, and a plugin that wrote one would be telling the client
     *  something the server never said. */
    int (*varbit)(struct ToriRS_PluginCtx* ctx, int varbit_id);
    int (*varp)(struct ToriRS_PluginCtx* ctx, int varp_id);
    /** A colour row's value, as 0xRRGGBB, or `fallback` when unset. The
     *  cache stores these as `varp - 1`, so 0 means "never chosen". */
    uint32_t (*setting_color)(struct ToriRS_PluginCtx* ctx, int varp_id, uint32_t fallback);
    /** The nearest entity under the pointer -- the one the client's own
     *  left-click would act on. Not hover_tile, which answers with the ground
     *  and is filled even over open grass. */
    int (*hover_entity)(struct ToriRS_PluginCtx* ctx, struct ToriRS_PluginHoverEntity* out);
    /** Where an overhead hangs above an element, in the projector's units --
     *  the anchor the client's own health bars and chat heads use. */
    int (*element_height)(struct ToriRS_PluginCtx* ctx, int element_id);
    /** Locs in the loaded scene -- the door, the tree, the rock. Scene-scoped:
     *  a loc has no server-side identity a client can hold on to, so its tile
     *  is its identity across a rebuild. */
    int (*loc_next)(struct ToriRS_PluginCtx* ctx, int iter, struct ToriRS_PluginLocSnap* out);
};
```

and one event, for the rows that are momentary rather than stateful:

```c
/** An All Settings row was used. Payload: EvSetting. The only way to see a
 *  BUTTON row (117 "Clear your highlighted tiles"), which has no var of its
 *  own -- the panel's only trace of it is `%varbit9657 = <setting id>`. */
TORIRS_PLUGIN_EV_SETTING
```

That event needed an engine seam too, because the write happens inside a
running clientscript and nothing there may touch the plugin bus. All four apply
hubs open with `%varbit9657 = <setting id>`, so `RS_CS2Host` queues the id at
that write (`RS_CS2Host_TakeSettingsAction`) and `App_RunOnce` drains it into
`PluginHost_Setting` once a frame. A queue rather than a latch on the varbit
itself: the var layer drops an equal write, so the varbit cannot say "pressed
twice", and a button that only worked on alternate presses is worse than one
that does not work at all.

`TORIRS_PLUGIN_ABI` is bumped, from 7 to 8, for all of it. The Lua adapter
carries the same additions (`api.varbit`, `api.varp`, `api.setting_color`,
`api.hover_entity`, `on_setting`), because a contract only one language can
reach is not the contract this layer claims to have.

## The list

`var` is what the client actually reads.

**`sense` is the trap.** `param_1084` looks like a default and is not: the row
builder (clientscript 3846) reads it into a boolean and, when it is set, draws
the checkbox as `1 - varbit`. So a row marked **inverted** below is ON when its
varbit reads **0**, and the driving scripts agree — clientscript 6681 installs
the tile-marker client op when `%varbit12342 = 0`, and 8319 lights the poll
booths when `%varbit9538 = 0`.

30 of the 54 desktop toggles are inverted and 24 are not, with no pattern to
them. Reading an inverted row the plain way gives a feature that is on exactly
when the user asked for it to be off, which looks like it works until someone
switches it off — this document said "default" here for a while and one plugin
was written against it. `nxt_activities.h` carries `NXT_ON()` and
`NXT_ON_INVERTED()` so no plugin has to decide again.

For a colour row `sense` is `param_1230`, the swatch the panel shows before
anyone picks one.

Mobile-only rows (`param_740`: 410, 409, 212) are omitted: this client is
`clienttype` 10 and never builds them.


### General

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 112 | toggle | `%varbit12342` | **inverted** | **Tile highlighting** | When enabled, hold shift and right-click the ground to place highlights. |
| 113 | colour | `%var3108` | #00FF00 | **Tile highlight colour** | What colour your marked tiles will show up as. |
| 117 | button | — | — | **Clear your highlighted tiles** |  |
| 190 | toggle | `%varbit13088` | plain | **Highlight entities on mouse-over** | Adds a highlight to entities when you hover the mouse cursor over them. |
| 172 | toggle | `%varbit12977` | plain | **Highlight hovered tile** | When enabled, highlights the tile under the mouse. |
| 173 | toggle | `%varbit12980` | plain | **Highlight hovered tile - Always on top** | When enabled, shows the hovered tile highlight over objects in the world. |
| 174 | colour | `%var3155` | #BEBA6E | **Highlight hovered tile - Colour** | Colour to highlight the tile under the mouse. |
| 175 | toggle | `%varbit12978` | plain | **Highlight current tile** | When enabled, highlights the tile you are currently on. |
| 176 | toggle | `%varbit12981` | plain | **Highlight current tile - Always on top** | When enabled, shows the current tile highlight over objects in the world. |
| 177 | colour | `%var3156` | #9A9733 | **Highlight current tile - Colour** | Colour to highlight the tile you are currently on. |
| 178 | toggle | `%varbit12979` | plain | **Highlight destination tile** | When enabled, highlights the tile you are moving to. |
| 179 | toggle | `%varbit12982` | plain | **Highlight destination tile - Always on top** | When enabled, shows the destination tile highlight over objects in the world. |
| 180 | colour | `%var3157` | #A9A753 | **Highlight destination tile - Colour** | Colour to highlight the tile you are moving to. |
| 261 | toggle | `%varbit14168` | plain | **NPC highlight** | When enabled, tagged NPCs will be highlighted. |
| 258 | dropdown | `%varbit14169` | Off / On - Normal / On - Bold | **NPC highlight - Display name** | When enabled, display the NPC's name above its body. |
| 259 | dropdown | `%varbit14171` | Off / Outline only / Outline and fill | **NPC highlight - Highlight tile** | When enabled, highlight the tiles the NPC is on. |
| 260 | toggle | `%varbit14170` | plain | **NPC highlight - Highlight outline** | When enabled, highlight the NPC. |
| 262 | colour | `%var3540` | #05F8F8 | **NPC highlight - Highlighting colour** | Colour to highlight the NPC's. |
| 263 | colour | `%var3541` | #05F8F8 | **NPC highlight - Text colour** | Colour of the text shown above the highlighted NPC. |
| 416 | toggle | `%varbit11518` | plain | **NPC highlight - Tagging** | When enabled, hold shift and right-click an NPC to tag it for highlighting. |
| 267 | button | — | — | **Clear your highlighted NPCs** |  |
| 264 | dropdown | `%varbit14178` | Off / On - Normal / On - Bold | **Display all NPC names above their body** | When enabled, display the name of every NPC above its body. |
| 266 | colour | `%var3542` | #05F8F8 | **NPC names text colour** | Colour of the text shown above all NPCs. |
| 453 | toggle | `%varbit9538` | **inverted** | **Highlight poll booths** | When enabled, poll booths will be highlighted in the game world when the game is inviting you to vote. |

### Skills

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 163 | toggle | `%varbit12379` | **inverted** | **Agility helper** | When enabled, the Agility helper will be shown when on Agility courses. |
| 164 | toggle | `%varbit12380` | plain | **Highlight Agility obstacles** | When enabled, Agility obstacles will be highlighted in the game world, for the course that you are training on. |
| 165 | dropdown | `%varbit13135` | Off / On / On (Req based) | **Highlight Agility shortcuts** | When enabled, Agility shortcuts will be highlighted in the game world. |
| 210 | toggle | `%varbit13136` | **inverted** | **Highlight Agility shortcuts - Shortcut Requirements** | When enabled on members' worlds, Agility shortcuts you can't use will have an overlay displaying the requirements to use them. |
| 187 | dropdown | `%varbit13085` | On / On carrying a pickaxe / Off | **Ore respawn timer** | When enabled, a respawn timer will be shown when you mine a rock for ore. You can set this to only be shown if you have a pickaxe. |
| 188 | dropdown | `%varbit13086` | On / On carrying an axe / Off | **Woodcutting respawn timer** | When enabled, a respawn timer will be shown when you chopdown a tree. You can set this to only be shown if you have an axe. |
| 189 | toggle | `%varbit13087` | **inverted** | **Bird nest notification** | When enabled, a notification will be displayed if you obtain a bird nest drop while cutting down trees. |
| 120 | toggle | `%varbit12349` | **inverted** | **Fishing spot indicators** | When enabled, fishing spots will be highlighted and the fish the spot gives will be shown above the fishing spot. You can hover over the fish shown to see every fish that can be caught at the spot. |
| 121 | toggle | `%varbit12350` | **inverted** | **Fishing spot indicators - Tools only** | When enabled, fishing spot indicators will only be shown if you have a tool that can be used at the fishing spot. When disabled, show fishing spot indicators regardless of tools. |
| 122 | toggle | `%varbit12351` | **inverted** | **Fishing spot indicators - Mouse over tooltip** | When enabled, hovering over a fishing spot indicator will show all the fish the spot has to offer. |
| 184 | toggle | `%varbit13082` | **inverted** | **Slayer helper** | When enabled, the Slayer helper will be shown while training slayer. |
| 243 | toggle | `%varbit14165` | **inverted** | **Hunter trap timers** | When enabled, shows the time until your trap will be dismantled. Also shows if your trap has caught something or not. |
| 245 | toggle | `%varbit14172` | **inverted** | **Herbiboar helper** | When enabled, highlight starting locations, footprints and inspect locations for herbiboar hunting. |

### Combat

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 116 | toggle | `%varbit12346` | **inverted** | **Data orbs - Regeneration indicators** | When enabled, adds a regeneration timer around your HP and special attack orbs on your minimap. |
| 5 | toggle | `%varbit10236` | **inverted** | **Hitsplat tinting** | When enabled, hitsplats caused by damage that you did not deal are tinted. |
| 279 | toggle | `%varbit14196` | **inverted** | **Max hit hitsplats** | When enabled, your max hit hitsplats will look different from non max hits. (Excludes fixed damage, damage from effects such as recoil, retribution, vengeance, corruption, poison and venom, as well as damage from thralls.) |
| 280 | slider | `%varbit14195` | — | **Max hit hitsplats threshold** | Max hits below this threshold will not show max hit hitsplats. |
| 182 | toggle | `%varbit13039` | **inverted** | **Iron loot restriction indicator** | When enabled, Ironmen will occasionally see indicator icons to warn them if they're attacking a creature that's restricted from dropping loot to them. |
| 183 | toggle | `%varbit13040` | **inverted** | **Iron loot restriction messages** | When enabled, Ironmen will occasionally see chatbox messages warning them if they're attacking a creature that's restricted from dropping loot to them. |
| 10 | toggle | `%varbit12389` | **inverted** | **Show boss health overlay** | When enabled, fighting certain bosses will display a larger health overlay. |
| 111 | toggle | `%varbit12390` | **inverted** | **Show normal health overlay** | When enabled, fighting any enemies will display a small health overlay. |
| 299 | toggle | `%varbit14706` | **inverted** | **Show enemy name on health overlay** | When enabled, the enemy name will be displayed on the health overlay. |
| 301 | dropdown | `%varbit14708` | Exact Value / Percentage | **Health overlay display type** | Determines how values are displayed on the health overlay. |
| 300 | toggle | `%varbit14707` | plain | **Compact boss health overlay** | When enabled, the boss health overlay will be more compact. |
| 118 | toggle | `%varbit12347` | **inverted** | **Chambers of Xeric helper** | When enabled, the Chambers of Xeric helper will be shown when in a Chambers of Xeric raid. |
| 247 | toggle | `%varbit14174` | **inverted** | **Cannon hud** | When enabled, shows how many cannonballs you have left in your cannon. |
| 248 | toggle | `%varbit14175` | plain | **Cannon low on ammo notification** | When enabled, a notification will be sent when you are low on cannonballs. |
| 249 | slider | `%varbit14176` | — | **Cannon low on ammo amount** | A notification is sent when your cannon reaches this quantity of remaining cannonballs. |
| 250 | toggle | `%varbit14177` | plain | **Cannon out of ammo notification** | When enabled, a notification will be sent when your cannon has run out ammo. |

### Quests

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 367 | dropdown | `%varbit9619` | Off / On for last quest viewed / On | **Highlight quest start points** | When enabled, quest start points for unstarted quests will be highlighted. Quest start points can be NPCs or scenery. |
| 368 | toggle | `%varbit9622` | plain | **Filter quest start highlights based on requirements** | When enabled, only quests that you meet all the requirements for will have their quest start point highlighted. |

### Minigames

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 81 | dropdown | `%varbit11865` | Default / Green / Yellow / Red / Blue / White | **Last Man Standing fog colour** | Displays the chosen colour of the fog inside of Last Man Standing. |
| 242 | toggle | `%varbit14167` | **inverted** | **Tears of Guthix timers** | When enabled, shows timers on the Weeping walls. |
| 268 | toggle | `%varbit14180` | **inverted** | **Blast Furnace helper** | When enabled, the Blast Furnace helper will be shown when in the Blast Furnace. |
| 269 | toggle | `%varbit14181` | **inverted** | **Blast Furnace highlights** | When enabled, certain pieces of scenery at the Blast Furnace will be highlighted in the game world. |

### Treasure trails

| id | row | var | sense / choices | setting | what it has to do |
|---:|-----|-----|-----------------|---------|-------------------|
| 374 | toggle | `%varbit10693` | **inverted** | **Beginner clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 375 | toggle | `%varbit10694` | **inverted** | **Easy clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 376 | toggle | `%varbit10695` | **inverted** | **Medium clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 377 | toggle | `%varbit10723` | **inverted** | **Hard clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 378 | toggle | `%varbit10724` | **inverted** | **Elite clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 379 | toggle | `%varbit10725` | **inverted** | **Master clue scroll warning** | When enabled, you will get a message if you do not receive a clue as a drop because you already own one. |
| 451 | toggle | `%varbit17938` | plain | **STASH units take equipped items** | When active, when putting items back into a STASH UNIT, equipped items will be taken. Your inventory takes priority. |
| 271 | toggle | `%varbit14182` | plain | **Clue scroll helper** | When enabled, reading a clue scroll will display extra information to help solve it. |
| 275 | toggle | `%varbit14187` | plain | **Clue scroll helper - Infobox** | When enabled, information about a clue will be shown in an infobox. |
| 276 | toggle | `%varbit14188` | plain | **Clue scroll helper - Clue text** | When enabled, shows the clue text in the infobox. |
| 270 | toggle | `%varbit14189` | plain | **Clue scroll helper - Overlay** | When enabled, shows overlays above any relevant entities. |
| 277 | toggle | `%varbit14184` | plain | **Clue scroll helper - Entity highlights** | When enabled, highlights any relevant entities. |
| 273 | toggle | `%varbit14185` | plain | **Clue scroll helper - World arrows** | When enabled, an arrow will be shown in the world to indicate where the clue step is. |
| 272 | toggle | `%varbit14183` | plain | **Clue scroll helper - Worldmap marker** | When enabled, a marker will be shown on the world map to indicate where the clue step is. |
| 274 | toggle | `%varbit14186` | plain | **Clue scroll helper - Menu highlights** | When enabled, relevant buttons will be highlighted in interfaces. |

## The plugins

One plugin per *feature*, not per row: a row that only qualifies another one
("- Always on top", "- Colour", "- Tools only") belongs to the same plugin as
the row it qualifies, because it is read in the same place and means nothing
apart from it.

Every one of them is `.hidden = true`, always enabled, and reads its own
switch. `src/plugin/plugins/nxt_*.c`, registered in
`src/plugin/torirs_plugin_registry.c`.

| # | plugin | rows | status |
|--:|--------|------|--------|
|  0 | `nxt-highlight` | every row the cache drives | done |
|  1 | `nxt-bird-nest` | 189 | done |
|  2 | `nxt-cannon-ammo` | 248 249 250 | done |
| .. | (the rest) | see "Status" above | not started |


Plugin 0 is the renderer for everything the cache drives itself; 1 and 2 are
per-setting builtins for rows the cache does not drive at all.

Seven more rows are the SERVER's, in the treasure-trail content lane: the six
clue-scroll warnings (374-379) and STASH's equipped-item rule (451). Those
could not be the client's -- the drop it did not give you, and the item it took
off your back, both happen there and the client never learns either happened.
The cache names those varbits for us too: `option_trail_reminder_beginner` and
its five siblings, and `option_hidey_holes_equipped`.

**Six builtins have been deleted**, and that is the point rather than a
retreat. `nxt-tile-markers` went when `CLIENTOP_*` landed and the cache started
installing its own "Mark tile" row; `nxt-tile-indicator` when the three tile
refreshers started running; `nxt-entity-hover` when `MINIMENU_*` let
clientscript 5350 do its job; `nxt-npc-highlight` when the cache's own "Tag"
client op appeared beside it in the menu -- there were briefly two "Tag Duck"
rows, which is exactly the double-draw this was always going to become.

`nxt-npc-names` and `nxt-poll-booths` went last, when the world-anchored
component family and the client triggers landed together.

The poll booths are the clearer of the two, because the cache's answer is
strictly better than the builtin's. The builtin matched booths BY NAME, on the
reasoning that no id list stays complete across revisions -- but the cache
carries loc CATEGORY 761, which is exactly the thirty-four votable booths and
nothing else. The two records it leaves out,
`clanwars_tournament_pollbooth_blue` and `pollbooth_green_noop`, are a prop and
a dead booth, and the name match highlighted both. One behaviour went with it,
deliberately: the builtin lit booths unconditionally, and clientscript 8319
gates on "there is an active poll", so the row is inert against a server that
never declares one. That is the truthful state; a booth that lights up forever
teaches the user to ignore it.


It was the remainder of `nxt-npc-highlight`: the name over an npc is the one
part the cache does not express as a highlight flag, because it builds a
component for it instead (clientscript 6698). The cache's version is better in
a way the fake could not be -- it uses the row's own font, `fontmetrics_495`
for Normal and `496` for Bold, where the builtin had one font and struck the
glyphs twice a pixel apart.

Each was deleted in the change that replaced it. Not before, or those rows go
dark; not after, or they draw twice.

### "- Always on top" (173, 176, 179) is honoured -- by ORDER, not by depth

The row means "draw the marker over the scenery in front of it", and for a
long time this client could only do the ON state: `draw_tile` landed in the
overlay layer, which is composited after the whole scene, so every marker was
always on top whether its group asked for that or not. The two groups the
cache deliberately distinguishes -- the current-tile group (kind 7, group 3,
flags 2|8) and the tile-marker group the "Mark tile" op fills (group 6, flags
2|8|16|64) -- were the same picture, and the first of them washed the boots of
the player standing on the tile it marked.

The fix is not a depth test and does not need one. ToriDraw's z-buffer scratch
is per MODEL (`TORIDRAW_SCENE_MODEL_ZBUFFER`) and the overlay layer has none,
which is what made this look like a renderer project -- but the scene is drawn
by a PAINTER, and a painter's answer to "what is in front" is the order the
commands come in. So a marker whose group does not set bit 16 is emitted
inside the 3D pass, immediately after the ground command of the tile it marks:
everything the painter puts down afterwards -- the locs on that tile, the npc,
the player -- covers it, which is the whole of "not always on top".

Three layers carry it and none of them decides it:

- `nxt_highlight` reads bit 16 and nothing else about it (`nxt_hl_tile_depth`);
- `draw->world_tile` and `Porcelain_Tile` take a `depth` -- an
  `enum ToriRS_TileDepth`, a separate argument and not a bit stolen from a
  colour or a width, because it decides ORDER and nothing else;
- the host stages an IN_SCENE marker's primitives against the tile they mark
  (`app_world_tile_marks_place`) and the world walk replays them at that point
  (`ToriRS_WorldTileMark`). They are the SAME primitives the overlay list
  holds, through the same two polygon helpers, so the two orderings can differ
  in when a marker is drawn and never in what it is made of.

A marked tile the paint never drew -- off screen, culled, under a hidden roof
-- has no ground command to be drawn after, and its marker is not drawn.
That is counted and said out loud under `TORIRS_TRACE_PLUGIN_WORLD`
(`PLUGIN_TILE_MARKS staged= unplaced= overflow=`), because "behind the player"
and "not drawn at all" are the same picture and the log is what tells them
apart. A deck tile aboard a boat keeps the overlay's always-on-top path: it is
addressed in that view's own tile numbers, which collide with the root's.

What is NOT done is hiding a marker when the row is off. That was never what
the row says, and a user turning it off would lose the marker entirely.

### 453's "you have not voted" half is the server's

The row's full sentence is "poll booths will be highlighted when there is an
active poll you have not voted in". Clientscript 8319 reads `%varbit4337` for
the first half; this server never writes it, and nothing carries the second at
all. So the highlight is unconditional while the setting is on, and the gate is
written down as a server feature that does not exist rather than faked -- a
booth that lit up forever would teach the user to ignore it.

453 is also an **inverted** row: the feature is on when `%varbit9538` reads 0.
This plugin read it the plain way at first, which highlighted every booth in
the game for anyone who had switched the setting off.

The booths are found by NAME rather than by an id list, and that is worth
knowing before the next loc-based plugin is written: this cache holds dozens of
separate poll booth locs, all called "Poll booth", and the set is not stable
between revisions. An id table would be right for one cache and quietly
incomplete for every other.

### What each one still needs

The builtins that are done needed `varbit`, `varp`, `setting_color`,
`hover_entity`, `element_height`, `loc_next`, `highlight_next` and
`EV_SETTING`; those have landed, as has the whole `CLIENTOP_*` layer.

**The unblock was never an api, and it is done.** It was the two things named
under "What still does not populate" -- a "this loc came into view" hook and a
"this npc appeared" one. They turned out not to be hooks this repo had to
invent: they are the cache's own **client triggers**, and honouring them turned
241 unreachable scripts into running ones in a single change. Every group that
was set up and empty is now populated by the cache itself. See "Client
triggers" above.

What that leaves for the remaining rows is not plumbing but content: a fishing
spot to stand next to, a cannon to place, a clue to read.

The rows the cache does NOT drive at all are blocked on api the layer does not
have, and the gaps are worth naming because several share one:

- **`inv_next` / `inv_count`** -- read a container. 6 ("Tools only" is "am I
  carrying a rod"), 19 (cannonballs), 24 (do I already hold this clue), 25.
- **a loc despawn/respawn edge** -- 8 times a rock or a stump from the moment
  it changes. `EV_LOC_CHANGE` alongside the obj events.
- **hitsplat and health-bar interception** -- 14, 15, 17. These are not overlay
  drawing: they change what the *entity* draws, which the plugin layer has no
  seam onto at all. Most likely these stay engine-side and read the varbit
  directly rather than becoming plugins.
- **a notification primitive** -- 9, 11, 19, 22 want "say this in the chatbox
  and optionally flash the window". `api->notify`.
- **cache config reads** -- `objtype`/`loctype`/`npctype` params by id. 6, 7,
  20 and 26 all need to recognise things by more than a hardcoded id list.
  Note that the highlight route sidesteps this entirely for the rows it
  covers: the cache already knows which loc is an Agility obstacle and says
  so, which is why honouring the opcodes is worth more than the same rows'
  worth of hand-written plugins would be.

### Rows that are not the client's to implement

- **451 STASH units take equipped items** is a *server* behaviour: the client
  only stores the preference. It is listed for completeness; the row's job on
  this side is done the moment the varbit round-trips.
- **81 Last Man Standing fog colour** needs an LMS fog effect to exist first.

## What landed for bucket C

- **`src/game/rs_hitsplat.{h,c}`** -- `RS_HitsplatVariants` and
  `RS_Hitsplats_ResolveType`, resolving the cache's own selector against the
  player's varbits. Three details are the reference's rather than choices: one
  hop, a resolved -1 means draw nothing, and resolution happens at DRAW time so
  toggling the row re-skins the splats already on screen. `duration` and
  `slot_policy` stay on the type the wire named.
- **`3rd/rscache/.../dat2_config_hitsplat.{h,c}`** -- opcode 17/18's three
  fields named for what they are (`variant_varbit`, `variant_varp`,
  `variant_fallback`) instead of `variant_a/b/c`. cachepack's key follows
  (`variantvar`), and the old spelling is deliberately NOT accepted: a file still
  carrying it was written by the decoder that also emitted `opcode49`.
  (Superseded since: the record's remaining `opcode<n>` keys were given the names
  the reference's renderer gives them, so `variantvar` is now the three lines
  `variantvarbit` / `variantvarp` / `variantdefault`, and sprite and variant
  values are spelled as names. `cp_small.c`'s hitsplat block lists every retired
  spelling and what replaced it.)
- **`OSRS-Content/.../configs/osrs243/all.hitsplat`** -- regenerated. See bucket C above
  for what the stale export had been doing to every baked cache.
- **`ToriRSServer_HitsplatForViewer`** -- content names a family, this promotes it
  to the me/other/max wrapper for each VIEWER. Every name is looked up in the
  content pack, so nothing here is an id. One asymmetry is spelled out at the
  call sites because it is invisible otherwise: `srv->active_player` is the
  ATTACKER in `CombatHitNpc` and the VICTIM in `CombatHitPlayer`, so inferring
  the dealer uniformly would have recorded every npc hit as your own damage --
  wrong in the direction that makes setting 5 look implemented while tinting
  nothing.
- **The settings mirror** -- `RS_CS2Host_TakeSettingsMirror` /
  `QueueSettingsMirror`, drained in `App_RunOnce` onto `::setting`, applied by
  `torirs_server_world.c`. This is the piece all ten server rows were waiting
  for.
- **`app_overlay_build_hint_arrow`** -- HINT_ARROW drawn, for coord, npc and
  player subjects. It had been parsed into `app->hint_arrow` and drawn nowhere
  since the packet existed.
- **`hint_npc` / `hint_coord` / `hint_pl` / `hint_stop`** -- the four script
  opcodes that were in `k_opcode_gap_allowed` with the note that they would
  "delete themselves the day the client's hint-arrow render lane lands". It
  landed; the rows are gone and **that table is now empty**.
- **`ToriRSServer_NpcLootRestrictedFor`** and `damaged_by_players[]` -- the
  ironman rule, accumulated from the first hit rather than at the killing blow,
  because settings 182 and 183 warn while the fight is going on.
- **Setting 10 as a veto** in `torirs_server_hpbar.c`: content proposes the wide
  boss bar, the player's setting can lower it. Nothing raises it here -- which
  npcs are bosses is still the encounter's decision.
- **The world map's hint marker** (row 272) -- the same coord row 273 draws an
  arrow at, marked on the open map. The synthesised flash disc rather than one of
  `worldmap_marker_0..8`: those are the PLAYER-PLACED markers, and reusing one
  would make a server hint indistinguishable from the player's own note to
  themselves.
- **`ToriRSServer_CombatHitPlayerFrom`** -- player-versus-player hitsplat
  attribution. The plain funnel runs with the VICTIM active, so the attacker is
  not on the stack; the `damage` and `p_overhit` opcodes already save it one
  frame out and now pass it. Without this, setting 5 tinted nothing for PvP while
  looking implemented.
- **Row 188's other half** -- `woodcut.rs2` now calls `~overlay_timer_coord` when
  a tree goes down, the way `~mining_rock_deplete` does for row 187. The lane and
  both procs already existed; only the caller was missing.
- **The arc drawable** (`UIELEM_RS_ARC`, `CC_SETARC`, `render/torirs_arc.c`) --
  the last thing standing between rows 187 / 188 / 242 / 243 and a picture. An
  annulus sector rather than a pie plus an outline, and horizontal runs rather
  than a fifth render command, so the four backends learned nothing. Row 243 is
  wired at `~hunter_trap_slot_init`, the one place every placeable Hunter method
  already routes its lay through.

### 182's icon: the right question was not "which sprite"

This section used to say the icon was unfindable, on the grounds that nothing in
the cache is *named* for loot restriction. That is true and it was the wrong
search. The row wants an indicator ICON, and the question that answers it is
**which record in the hitsplat table is not a hit splat**.

Exactly one is, on two independent counts that are each unique across all 83
records: it is the only one with an empty `text=` (so it draws its sprite and no
number) and the only one lasting longer than 100 cycles (150 against 50). Its
sprite is `hitmark_blocked`, a red circle-with-a-slash. See
`ToriRSServer_HitsplatLootRestrictedIcon`, which records the evidence and what
would falsify it.

It is emitted per VIEWER in the encoder, because an npc's splat list is written
once per player watching and the restriction is one player's.

## Verifying

```sh
make -C src test-hitsplat        # the cache's hitsplat selector -- settings 5, 279
make -C src test-uitree          # ... and the countdown pie: type 10, CC_SETARC, its spans

# The four countdown-timer gates, per settings row. TORIRS_SIM_VARBIT writes
# every row each run on purpose: varp 3154 (the base var behind 13085 / 13086)
# is saved with the character, so a row left unwritten inherits the LAST run's
# value and the matrix quietly stops being a matrix.
SDL_VIDEODRIVER=dummy TORIRS_MAX_FRAMES=400 \
  TORIRS_SIM_VARBIT="30,13085,1;32,13086,1;34,14167,0;36,14165,0" \
  TORIRS_CS2_HARNESS=tools/perf/cs2_cases/overlay_timer_gates.json \
  TORIRS_CS2_HARNESS_FRAME=200 TORIRS_CS2_HARNESS_OUT=/tmp/gates \
  ./run-live.sh --skip-checks manifests/manifest_osrs239.ini testc test
# each artifact's last trace record carries the return in `topInt`
make -C src test-clientop        # the CLIENTOP_* registry and its context ops
make -C src test-highlight       # the cache's HIGHLIGHT_* family, as state
make -C src test-client-trigger  # trigger hashes vs real cache identifiers
make -C src test-nxt-plugins     # the builtins against a fake engine
make -C src test-plugin-host     # the host, including the hidden flag
make -C src test-uitree          # includes the scripted-overlay draw path
```

`test-clientop` and `test-highlight` drive real calls, copied out of the
decompiled clientscripts with their arguments intact. The failure it guards is not the bookkeeping but
which argument slot holds the group: three of the eight kinds put it somewhere
different -- `highlight_tile_on(coord, group, flags)`,
`highlight_loc_on(type, coord, group, flags)`,
`highlight_npctype_on(type, group)` -- and reading the wrong one gives a
plausible group number every time. A test written from the table it is testing
would agree with any of those.


`test-uitree`'s two scripted-overlay cases are the only proof that an overlay
reaches the screen. A screenshot cannot be that proof: the cache builds these
only when a setting is on, so "nothing there" is the same picture whether the
feature is off, the trigger never fired, or the layer drew somewhere nobody can
see. The cases pin all three separately -- the child reaches the emit list, it
is hoisted with the world rather than left where the tree lists it (which is
over the inventory), and it is clipped to the viewport.

`test-nxt-plugins` is where a broken builtin actually shows. These plugins have
no roster row, no config page and no log line: a broken one draws nothing,
which looks exactly like a setting somebody left switched off -- which is also
what the whole category looked like before any of this existed. So the tests
drive each row's varbit from off to on and check that the drawing appears, that
it appears in the row's own colour rather than a hardcoded one, and that the
colour rows' `+1` offset is dropped (getting that wrong is a colour one unit
out, which no screenshot can show).

For the client itself:

```sh
SDL_VIDEODRIVER=dummy TORIRS_MAX_FRAMES=60 \
    src/torirs --manifest manifests/manifest_osrs239.ini --offline
```

The boot line names them -- `nxt-highlight, nxt-bird-nest, nxt-cannon-ammo`.

For the cache-driven half, the two debug channels are the tools:

```sh
SDL_VIDEODRIVER=dummy TORIRS_HIGHLIGHT_DEBUG=1 TORIRS_CLIENTOP_DEBUG=1 \
  TORIRS_SIM_KEYHOLD=42 TORIRS_SIM_CLICK_AT="700,250,250,1;720,232,281" \
  TORIRS_MAX_FRAMES=800 ./run-live.sh manifests/manifest_osrs239.ini testc test
```

`TORIRS_HIGHLIGHT_DEBUG` prints every highlight call with its arguments,
`TORIRS_CLIENTOP_DEBUG` every client-op install and dispatch plus the mouseover
target as it changes. When a highlight does not appear the first question is
always "did the script ask for it", and from outside the VM there is no other
way to answer it.

### The settings mirror, end to end

```sh
SDL_VIDEODRIVER=dummy TORIRS_SETTINGS_DEBUG=1 TORIRSSERVER_SETTINGS_DEBUG=1 \
  TORIRS_SIM_VARBIT="450,12379,0" TORIRS_MAX_FRAMES=700 \
  ./run-live.sh manifests/manifest_osrs239.ini testc test
```

```
sim_varbit: 12379 = 0 (base varp 3075, reads back 0)
settings: mirror varbit 12379 = 0 -> server
setting: varbit 12379 = 0 (player testc)
```

Three lines, three separate claims, and they are worth having separately: the
write landed, the client decided to tell the server, and the server applied it.
"the setting does nothing" used to be indistinguishable from any of the three
failing.

`TORIRSSERVER_SPLAT_DEBUG=1` prints every hitsplat promotion with the id content
stated, the dealer and the id that went on the wire -- `stated=28 dealer=0 -> 16`
is a leaf becoming the viewer's own wrapper.

`TORIRS_SIM_KEYHOLD="<keycode>[,...]"` holds keys for the whole run (42 is
shift). The click sims had no way to say "with shift down", and shift is not a
decoration on a right click -- it is what makes the client-op rows appear at
all.

`TORIRS_TRIGGER_DEBUG=1` prints every client trigger raised with its subject,
its category and the script it resolved to (or -1). `TORIRS_OVERLAY_SCRIPT_DEBUG=1`
prints every scripted-overlay op with its arguments, then one line per live
overlay per frame with its anchor, band, box and child count, and a line
whenever one is reaped.

### Turning a setting on without the panel

```sh
TORIRS_SIM_VARBIT="<frame>,<id>,<value>[;...]"
```

Every row in this category is a varbit, and **nothing in the cache writes one**
-- the panel's own row does, through a path that needs a real click on a real
mounted panel. That made all seventy-four rows unverifiable from a headless run
without a click script each. This writes one directly, the way the panel's write
is written (optimistic), and prints the base varp and the value it reads back --
so "the write did not land" and "the write landed and nothing acted on it" are
distinguishable, which they were not.

**Prefer the cache's own writer where there is one.** Most rows have a
clientscript that flips the varbit, reachable through the settings hubs, and
running that does the write AND the apply in one:

```sh
TORIRS_SIM_RUNSCRIPT="<frame>,3965,<setting id>"          # a toggle
TORIRS_SIM_RUNSCRIPT="<frame>,3967,<setting id>,<value>,0"  # a dropdown
```

`3965`'s switch reaches e.g. `~script4578` for row 10 and `~script4579` for
111; `3967`'s reaches `~script6471` for 264. A handful of dropdowns have no
writer script at all -- row 165's `%varbit13135` is one -- because the panel's
own widget writes them; those are what `TORIRS_SIM_VARBIT` is for.

Two caveats, both learned the hard way:

- **Not before the varbit config loads.** Too early and the write is a silent
  no-op; the readback in the log line is what says so (`base varp -1`).
- **The write is not the whole apply.** The panel writes the varbit *and* runs
  the row's apply, and some rows need both. Setting 165 is the example: the
  write alone re-runs the per-loc script and the shortcuts join highlight group
  12, but group 12's *style* is set by clientscript 5325, which only the apply
  path re-runs -- so the group stays inert and nothing outlines. Pair the write
  with `TORIRS_SIM_RUNSCRIPT="<frame>,5488"`, the settings re-init, and the
  outline appears.

```sh
SDL_VIDEODRIVER=dummy TORIRS_HIGHLIGHT_DEBUG=1 \
  TORIRS_SIM_VARBIT="450,13135,1" TORIRS_SIM_RUNSCRIPT="470,5488" \
  TORIRS_MAX_FRAMES=900 TORIRS_EXIT_BMP=/tmp/agility.bmp \
  ./run-live.sh manifests/manifest_osrs239.ini testc test
```

Row 210 ("Shortcut Requirements") is the same run with `13135` set to 2, and
its two branches were checked separately rather than assumed. Both shortcuts in
range go into group 12 (green) with the test account's levels; adding
`TORIRS_NET_CHEAT="setlevel 16 1"` drops Agility to 1 and 19032 and 19036 move
to group 13 (red) while 7527 -- which has no Agility requirement -- stays green.
A helper that colours everything the same colour is the failure this catches,
and it looks correct in a screenshot.
