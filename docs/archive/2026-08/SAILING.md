# Sailing — research notes

Current implementation and visual evidence (2026-09-06):
[validation report](../2026-09/sailing_validation/README.md), [fast harness](../2026-09/sailing_harness.md),
and [separate collision maps](../2026-09/sailing_collision.md). Earlier prototype values
and stamped-water test results below are historical; use the current acceptance
records when assessing the implementation.

Research for implementing OSRS Sailing (world-entity boats) in this client and
its embedded server. Reference deob: osrs239 (`src_osrs239_rl1_12_33`). Sailing
shipped in the real game on 19 November 2025, so revision 239 contains the
released implementation, not a beta.

## 1. What a world entity is

A **world entity** is a portion of the map that is projected onto another
location, typically the ocean. The only current uses are boats (player and NPC
owned) and trawling shoals.

The key illusion: boats do not actually move through map geometry. Each boat is
a **stationary rectangle of real map, far off to the north-east of the main
map, oriented with the bow facing south**, and the client *projects* that
rectangle onto the sea at the boat's current position and heading. Players and
NPCs standing on the boat live in the boat's own coordinate space and move
around it with ordinary tile movement; the boat itself translates and rotates
under them.

Jagex described it as a genuinely new entity class in the engine: alongside
"player" entities and "NPC" entities, Sailing added a **"world" entity, which
allows rendering players inside boats, interacting with them, while the boat
moves independently**. On the rendering side they also added a z-buffer to the
(C++) client and increased draw distance on the legacy Java client.

## 2. Movement model (server-driven)

All movement is server-side; the client only interpolates what it is told.

- **Position** is in *fine coordinates*: 128 units per tile. Boats travel an
  integer multiple of **0.25 tiles (32 fine units) per tick**, i.e. movement
  snaps to quarter-tiles.
- **Heading** is one of **16 compass directions**, expressed in the standard
  2048-unit angle space (each of the 16 headings is a multiple of 128 units).
- **Speed** tiers supported by the engine: 0.5, 1, 1.5, 2 tiles/tick.
  Announced ship classes: small ~1.5 t/t base with 2 ticks per 90° turn; large
  1 t/t, 4 ticks per 90°; colossal 1 t/t, 6 ticks per 90°.
- **Turning is arc-like**: the boat does not snap to the requested heading; it
  turns at a capped angular rate per tick (turn rate depends on hull class and
  wind), so a course change traces an arc. The player clicks a direction (a
  white arrow appears around the boat toward the cursor); the boat then moves
  *perpetually* in that heading until stopped or steered again.
- **Control scheme**: one player takes the helm ("navigate" on the wheel locks
  the character in place); their clicks steer the boat instead of moving the
  character. Other players on deck walk around normally. Speed is set from an
  interface (with reverse); sails must be set to move; trimming sails on wind
  gusts gives temporary speed boosts. Winds affect speed dynamically and are
  identical for all nearby players; currents are static directional fields at
  fixed map locations.
- **Collision**: there is deliberately no functional boat-vs-boat collision
  ("visual collision" only) — overlapping ships render as shadow/ghost
  versions passing beneath. Exception: charter ships block movement instead of
  ghosting. Boat-vs-terrain collision exists (a boat moves until it collides
  with something or is stopped).

## 3. Rendering rules observed in the live game

- Each boat is its own little world (own scene, own tile grid, own locs), drawn
  inside the main scene at the boat's interpolated position/heading.
- **Stacked/overlapping world entities**: only one (the topmost/active one)
  renders in full detail; the others degrade — the live game shows them as
  "shadows passing unimpeded beneath". Contrary to the common assumption that
  these are baked billboard models, the deob shows the flattened render is a
  degenerate re-draw of the same sub-scene (Y-scale 0.01, flat colour, actors
  skipped) — see §5.3.
- The camera can target the boat (not just the player) while navigating;
  crow's-nest lookout re-centers the camera without affecting the ship.

## 4. Server model

- A boat's deck is a **small instance** (dynamic map) built from cache
  template zones. Sizes are measured in **zones (8×8 tiles)** — the raft is a
  single zone; deck layouts include the helm/sail locs at fixed deck
  coordinates. Published hull footprints: raft 1×3 tiles of deck, skiff 2×5,
  sloop 3×10 (deck sizes; the instance around them is zone-granular).
- Boarding = teleporting the player into the deck instance; the engine then
  maps deck coordinates to root-world coordinates through the entity's current
  position for everything that needs a world position (visibility, player
  info, interactions with the shore or with other boats).
- The reference protocol implementation (rsprot, used by ClockworkRS's design)
  models it as a **WorldEntityAvatar**: index (1–4095), fine-coord position,
  angle 0–2047, size in zones, level count; per tick a mover writes fine
  coords + angle, and the protocol layer encodes smooth motion vs teleport.
  Deck map data is sent with a *rebuild world entity* packet (absolute zone
  coords + per-zone template references, like an instance rebuild), and
  subsequent zone updates for the deck are wrapped in a **SET_ACTIVE_WORLD**
  prefix so the client applies them to the right sub-world. Camera targeting
  of an entity uses a cam-target packet carrying the world-entity index.
- Direction math used by that design: heading is one of 16 compass points
  scaled ×128 into 0–2047; per tick `dx = -sin(θ)`, `dz = -cos(θ)` in fine
  units, angular velocity capped (e.g. 128 units/tick), linear acceleration
  ramped (e.g. 64 fine units/tick²).
- Ownership/spawn state persists as varbits; the entity materializes at the
  dock on login and despawns on disembark.

## 5. Deob findings (osrs239)

From `C:\Users\mrobe\Documents\git_repos\Deob\src_osrs239_rl1_12_33\deob\`.
Name map (obfuscated → meaning): `class467` = WorldEntity, `class100` =
WorldView, `class112` = Scene (and itself a Renderable), `class387` =
WorldEntityConfig, `class61` = the world-view manager, `class166` = a transform
{x, y, z, angle}, `class458` = the interpolator, `class276` = draw-priority
group, `class291` = click-mode enum, `class575`/`class556` = oriented footprint
boxes, `class149` = HSL colour override.

Two decompiler landmines the port must not copy: `class467.method10489` and
`method10492` have wrong field mappings (use the `Statics.method10487` /
`Statics.method10410` twins), and `class166`'s x/z accessors are partially
aliased (use `method5537` for x, `Statics.method5566` for z, `method5540` for
angle).

### 5.1 WorldEntity data structures

- **`class467` (WorldEntity)** owns: its id (= its world-view id), its own
  `class100` WorldView, its `class387` config, the **current interpolated
  transform** `field5692` (x, y/height, z world units; angle 0–2047), a target
  queue `class462[10]` (slot 0 = newest, max 9 pending), a `class458`
  interpolator, the **parent** world-view id `field5700`, a `class276`
  draw-priority group, a 5-bit op-enabled mask, and two animation controllers.
- **`class100` (WorldView)** is a full map view: per-plane object arrays,
  its own player list, npc list, **nested world-entity list**, tile heights
  `int[4][sx+1][sy+1]`, tile settings, and its own `class112` Scene. Capacity
  split: the top-level view (id 0) is sized 512 players / 128 npcs / 32 world
  entities; a sub-view gets **8 / 8 / 1** (nesting is supported — the
  per-frame driver `client.method1894` recurses into nested entities).
- **`class61`** registers all views in one table of **16**; the top-level
  scene is **104×104 tiles, 4 planes**; each world entity spawns its own view
  sized from a packed byte: `sizeX = (b>>4 & 0xF) * 8`, `sizeY = (b & 0xF) * 8`
  — **sub-world sizes are multiples of 8 tiles (zones)**.
- A sub-view is real map: it has `baseX/baseY` in main-world coordinate space
  (the off-map staging region — the "stationary rectangle to the north-east")
  and loads real map regions through the normal rebuild path. The entity's
  transform is what maps that region to where the boat visually is.
- Membership of actors is **purely geometric** (`class109.method3823`): a
  player materializes in whichever view's `[baseX, baseX+sizeX) ×
  [baseY, baseY+sizeY)` rectangle contains its global position; the local
  player is "aboard" (`client.field768 = view id`) iff inside a non-zero
  view's rectangle. Actors carry view-local fine coordinates (128/tile) and
  are drawn into their view's own scene.

### 5.2 Painter recursion and the entity-as-loc trick

- `class112` (Scene) **extends Renderable**. That single fact is the whole
  mechanism: a sub-scene is handed to the parent scene's per-tile object list
  exactly like a Model, and the "draw" virtual on it re-enters the scene
  renderer. The deob uses plain virtual-call recursion; there is no explicit
  stack (our port will use one, per project requirement).
- **Insertion is per-frame and transient** (`Statics.method1449`): every frame
  each world entity is re-inserted into the parent scene as a *temporary*
  GameObject around `(x, z)` with radius **60**: the bounds are
  `floor((fine−60)/128)..floor((fine+60)/128)`, giving a **1×1 footprint at
  tile centre and up to 2×2 across tile boundaries**, menu-hash type 4, and
  its y set from the parent terrain height under it. Temporary objects live in
  per-zone lists cleared at end of frame (max 5 game objects per tile). It
  therefore painter-sorts naturally against real locs, actors and projectiles.
- **The descent transform** (`class112.method4034`), applied to every vertex
  of the sub-scene, in order:
  1. translate by `(-sizeX_tiles*64 − cfgPivotX, flattenYOffset,
     -sizeY_tiles*64 − cfgPivotY)` — recenter on the rotation pivot;
  2. scale `(1, flattenYScale, 1)` — 1.0 normally, **0.01 flattened**;
  3. multiply by the **animation matrix** — the entity's seq drives bone 0 of
     a skeleton and that bone's matrix rocks the entire sub-scene (boat
     bob/pitch/roll);
  4. rotate by yaw (angle & 0x7FF) and translate to the entity position in
     the parent;
  5. the parent camera view matrix.
  The camera is also transformed **into** sub-scene space (inverse of the
  model matrix applied to eye and focus) so the sub-scene's own painter
  ordering and culling run correctly inside the boat.
- Roof-removal behaviour of the main scene switches to sub-view rules while
  the player is aboard (scene mode `class126.field1885` vs `field1886`).

### 5.3 "Billboard" baking — there is no bake

The stacked-boats low-detail render is **not** a baked merged model, sprite,
or render-to-texture. Grep confirms no billboard/impostor machinery. What the
deob actually does (`class467.method10419`) is a **degenerate re-render of the
same sub-scene geometry**:

- Y scale = **0.01** (the whole boat collapses onto its deck plane);
- pre-scale Y offset = **−1200** (−12 world units after scaling — a
  z-fighting bias lifting the silhouette off the water);
- every triangle forced to one **flat HSL colour at strength 127** — from
  config opcode 27, default **39188** (h 38, s 2, l 84) — the "shadow" look;
- **no actors, projectiles, or graphics objects are populated at all** for a
  flattened entity (the population code short-circuits);
- flattened entities are excluded from clicking and from NPC-on-boat tests.

Nothing is precomputed or invalidated; the state is two floats and a colour
recomputed every frame. The savings come from skipping actors and the flat
shading, not from reduced geometry.

**Which boats flatten** (`Statics.method9253`, `method2832`, `method1003`):

- The entity the local player is aboard is drawn first and **never** flattened.
- Remaining entities draw in priority-group order **2, 0 (default), then 1
  last**, in list order within a group.
- A CS2-controlled budget (`client.field824`, default **30**) caps placed
  entities **separately for each priority group**. Opcode 7900 sets a
  nonnegative limit and 7901 reads it. Entities past that group's cap are
  **omitted**, not flattened; the aboard entity is placed separately.
- **Overlap rule** (`method1003` returns "should flatten"): an entity
  flattens if (a) a player's rectangle intersects its nearest-16-heading
  oriented footprint, (b) a resolved NPC type with a named operation has such
  an intersection, or (c) its fine-coordinate enclosing rectangle intersects
  another world entity **already drawn this frame**. See the port note below
  for why (a)/(b) make sense.
- The **topmost determination** is a frame-stamp: each sub-scene is stamped
  with the frame counter when placed. Entity/entity overlap uses
  `method8755` to rotate the footprint's corners at the actual yaw and take
  their fine-unit min/max rectangle; `class521.method11500` compares those
  rectangles. Actor/entity overlap instead uses the oriented polygon test
  (`method12436` / `method2978`). Neither path rounds the hull to whole tiles.
  First-placed wins; stamps reset each frame.

> Port note on test (a)/(b): `method1003` is evaluated **only for priority
> group 1** (drawn last). Group-1 entities are the "yield" group (e.g.
> trawling shoals): they flatten when a player/NPC/another entity already
> occupies their space. Groups 2 and 0 do not use this overlap flattening.
> This gives the live behaviour "shoals render as shadows passing beneath
> boats". The earlier budget description was incorrect: reinspection of
> revision-239 `Statics.method2832` shows its counter initialized inside each
> group call and `method1449` called only while below the limit.

### 5.4 Packets and config

**WORLDENTITY_INFO** (`Statics.method977`) — per view, per tick:

```
u8 count                      // entities that remain, in list order
repeat count times:
  u8 op                       // 0=despawn, 1=flags only, 2=enqueue move, 3=snap/teleport
  if op is 2 or 3:
    u8 mask                   // 2 bits per axis: dx, dy(height), dz, dangle
                              // 0 → 0, 1 → i8, 2 → i16, 3 → i32
    (deltas as sized above)
  u8 updateFlags              // bit 1: u16 seq id + u8 delay (65535 clears)
then, while bits remain:      // new entities
  u16 id
  u8  updateFlags
  u8  sizeByte                // sizeX=(b>>4&0xF)*8, sizeY=(b&0xF)*8 tiles
  u8  ownerTypeIndex          // → class276 priority group
  u16 configId
  absolute transform          // x,z tiles<<7, y=0, angle=0, then same 4-delta bitfield
```

Op 2 **enqueues** the target (queue depth 9), op 3 snaps. Trailing entities
beyond `count` despawn.

**Interpolation** (`class458`): each queued segment is evaluated over
**30 client cycles = 600 ms = exactly one game tick** (segment end = enqueue
cycle + 30). Pure **linear lerp on x/z**; **shortest-arc linear lerp on the
2048-unit angle** (`d = (to−from) & 0x7FF; if (d > 1024) d −= 2048`). No
splines, no easing — the server's per-tick quarter-tile steps plus 600 ms
client lerp produce the smooth arc. Height is *not* interpolated: it is
overwritten every frame from the parent terrain under the boat.

**REBUILD for a specific view**: the rebuild packet is prefixed with a world
entity id (0 = main world) + plane; the client throws if the id is unknown.
(At rev 239 that prefix is gone from `REBUILD_WORLDENTITY` itself — V2 wrote a
u16 index, V3/V4 dropped it, and the target view now comes from the preceding
`SET_ACTIVE_WORLD`. `REBUILD_NORMAL` still carries its own `world_area`;
`REBUILD_REGION` carries none, so it is root by construction. **V4's entire
header is `p2 baseX, p2 baseZ`** — the view's SW corner in absolute root-world
tiles — followed by the `encodeRegionV2` grid, whose dimensions the server
takes from the view's spawn-time size and does *not* put on the wire
(`3rd/rsprot/packets/rebuild_worldentity_v4.c`). The **plane** likewise never
appears on the rebuild at 239: it is the level byte of the `SET_ACTIVE_WORLD`
that aimed it. See `docs/archive/2026-08/SAILING_PLAN.md` C0.3 for the routing and the
assert-internally / refuse-on-the-wire contract this implies.)
The targeted view then loads map regions exactly like a main-world rebuild
(instance-template or normal), and player lists are re-bucketed geometrically.

**Config** (`class387`, config index **archive 72**, file = id): op 2 plane;
ops 4/5 pivot offset x/y (**signed** — −64 occurs); ops 6/7 signed bounds
x/z offsets and ops 8/9 unsigned bounds width/height (baked into
16-orientation corner tables, with margin variants
256/334/362); op 12 name; op 14 a **parameterless flag** (no payload); ops
**15–19** the five right-click ops; op 20 category; op 23 click mode; op 24 u8
(purpose unknown); op 25 default animation (the bob); op 26 u16 (unknown,
seq-id-shaped); op 27 flattened HSL (default 39188).

> Ops 14–19 were originally written here as "right-click ops", and ops 24/26
> were missing. Decoding all 14 records that archive 72 actually holds in
> `cache.osrs239` settled it: op 14 is always followed immediately by the next
> opcode, and the op strings start at 15 ("Board" on *The Zenith*). A loader
> built from the old table mis-parses 6 of the 14 entries. Op 27 never appears
> in this cache, so every hull uses the 39188 default; its u16 width is taken
> from the deob, not from data. The 6–9 assignment is now confirmed by
> `class387` constructing `class575(op8, op9, op6, op7)` and the box's printed
> field order. Config 3's box is 384×1280 with offset (0,−256). The Zenith
> (config 9) has zero authored bounds and uses its declared extent fallback.
> Client and server now share `WevConfig_Decode`; see `sailing_collision.md`.

**Click routing**: the menu hash gains a **world-view id in bits 52–63**
(4095 = none) alongside type (4 = world entity, 5 = blocker). While drawing a
sub-scene, a per-projection "hash override" substitutes the boat's hash for
non-interactive geometry, honouring the config click mode: 0 = boat always
wins, 1 = contents only (forced while you are aboard your own boat), 2
(default) = interactive contents win / dead geometry falls through to the
boat, 3 = swallow everything. Flattened entities are skipped entirely during
menu construction.

**Camera**: always works in main-world coordinates. The local player's
position is transformed out of its sub-view through the boat transform for
the camera focus (smoothed /16 per frame within ±500 units, else snap), and
the focus height = deck height inside the sub-view **plus** main-world
terrain height under the boat.

### 5.5 Magic numbers

| Value | Meaning |
|---:|---|
| 128 (`<<7`/`>>7`) | world units per tile |
| 2048 (`& 0x7FF`) | full circle, fixed-point angle |
| 1024 | shortest-arc threshold for angle lerp |
| 16 × 128 | orientation buckets for footprint boxes |
| 104×104 / 4 | top-level scene tiles / planes |
| ×8 tiles | sub-world size granularity (packed nibbles) |
| 60 | pseudo-loc insertion radius ⇒ 1×1-tile footprint |
| 0.01 / −1200 | flatten Y scale / pre-scale Y offset |
| 39188 / 127 | default flat HSL (h38 s2 l84) / override strength |
| 30 cycles | interpolation window (= 600 ms = 1 tick) |
| 9 / 10 | max queued targets / queue slots |
| 72 | config-index archive for WorldEntityConfig |
| 16 | max simultaneous world views |
| 512/128/32 vs 8/8/1 | top-level vs sub-view actor/entity capacity |
| bit 19; bits 52–63 | menu hash: "not interactive"; world-view id |

## 7. Launch controls (wiki, Nov 19 2025) — and this engine's mapping

Sailing launched 19 Nov 2025. The **beta-era click-to-move-the-boat scheme**
(2023 blog, May-2024 Milestone 1: "click a tile, the boat navigates there")
was replaced before launch by a heading-and-throttle model. What the wiki
documents at launch ([Sailing](https://oldschool.runescape.wiki/w/Sailing),
[Helm](https://oldschool.runescape.wiki/w/Helm),
[Sailing Options](https://oldschool.runescape.wiki/w/Sailing_Options),
[Hull](https://oldschool.runescape.wiki/w/Hull),
[Boat](https://oldschool.runescape.wiki/w/Boat),
[Mooring point](https://oldschool.runescape.wiki/w/Mooring_point)):

- **Taking control**: board via a gangplank/mooring point (boarding swaps the
  Combat Options tab for Sailing Options), then **click the helm** at the
  stern — ops "navigate" / "escape". Navigate flips the control scheme from
  click-pathing-the-player to a heading selector for the boat.
- **Steering**: a **white arrow** appears around the boat pointing at the
  cursor; **clicking sets the boat's intended direction**. The boat **rotates
  toward it** (an arc, not a snap — 2023 figures: 2/4/6 ticks per 90° by hull
  class), including on the spot while stationary.
- **Throttle**: speed **up/down arrows** step the speed in **0.5 tile/tick
  increments** (2023 blog's units); the hull sets base speed and cap
  (1.5–3.0 base, 2.5–3.5 cap by material/tier). The **set/un-set sails
  toggle starts or stops movement instantly**. **Reverse** is allowed only
  "if stationary with the sails un-set".
- **Wind**: launch keeps only the **gust-trim** mechanic (a gust appears
  ~every 49 ticks; trim within 12 s for a ~20-tick speed boost + Sailing xp).
  Persistent wind-direction speed modifiers from the 2023 design blog are not
  documented on the live pages.
- **Stopping/docking**: no anchor exists — un-set sails is the stop. Docking
  = sail to a gangplank/mooring point and click it (56+ points, each with a
  Sailing level requirement). Boat HP 0 = capsize (teleport to the last
  gangplank, cargo lost).
- **Boats**: the three player tiers are the **Raft (tiny, 1×3)**, **Skiff
  (small, 2×5)** and **Sloop (medium, 3×10)** — exactly the bounds of
  archive-72 configs 1/2/3 in cache.osrs239, whose minimap sprites are
  7288/7289/7290 (config opcode 26).
- **Crew**: passengers walk the deck normally; NPC crew can hold the helm and
  auto-trim, but heading clicks and the speed icons stay manual.
- **Collisions**: no boat-vs-boat collision (overlaps render as flattened
  "shadow" hulls); land blocks (a launch patch fixed boats becoming stuck);
  named hazard waters slow/damage rather than shallow-water mechanics.
- **Minimap**: undocumented by the wiki; the deob's answer is §5's — the
  config's op-26 sprite rotated by hull yaw, actor dots pushed through the
  boat transform.

### This engine's mapping (implemented)

**Updated 2026-09-07.** The rows below were written when the cheat commands were
the only way to drive a boat, and four of them said "not implemented" about
things that now work through content and real mouse input. Each correction names
the evidence.

| Launch control | Here |
|---|---|
| Click the helm → navigate | **Done through content, not the cheat.** The hull right-clicks (C5.2): an unclassifiable pick inside a view is `WORLD_PICK_WEV` and `rs_minimenu_world.c` adds the config's masked type-4 op rows below Walk here — picking one sends `::vesselop <view> <op>` (op 0 boards). Deck LOCS are clickable end to end: an interactive deck loc classifies through the VIEW world's tables (SCENERY pick carrying the view id + deck-local tile), builds its own op/Examine rows, and dispatch sends OPLOC at `view.base + local`, where the server finds the loc in the vessel's pinned deck window and runs `[oploc<n>]`. **Corrected:** this row used to end "a rev-239 cache authors no helm loc on any deck template, so `::helm` remains the stand-in". Content now places one — the sailing dbrows state each tier's sail/steering loc and its template-absolute placement, `[proc,sailing_deck_built]` places them with `loc_add_op`, and the `[oploc1]` handlers call `vessel_here`/`vessel_sails`/`vessel_helm`. Measured: right-clicking the **physical** deck helm loc **59537** gives "Navigate Helm / Walk here / Examine Helm / Cancel"; clicking it prints "You take the helm. Click the water to steer.", flips the Facilities panel from *Not steering* to *Steering* and sets `sailing.player.navigating = 1` (`sailing_validation/lifecycle-helm-menu.png`, `lifecycle-dock-helm.png`). `::helm` survives only as a harness shortcut |
| White-arrow heading click | While navigating, an ordinary ground click is reinterpreted server-side in `handle_move`: the clicked ABSOLUTE tile's bearing from the hull quantizes to the 16-point heading (`ToriRSServer_VesselHeadingToward`) — no new wire packet. **Corrected:** "the white cursor arrow itself is not drawn yet" is stale. A white bearing diamond is drawn on the water beside the hull whenever the helm is held, and the top-left mouseover reads `Set heading` — visible in `lifecycle-turn-heading8.png`, `lifecycle-native-steering.png`, `deck-sailing.png` and `collision-underway.png`. It is a diamond marker rather than the live game's arc-of-arrow, which is a cosmetic difference, not a missing control |
| Set/un-set sails | `::sails`, and the Facilities sails control by mouse — `vessel->sails_set` gates translation in `vessel_tick`; turning still happens with sails down (rotate toward the heading in place). The control lights red in the Facilities row while under way (`lifecycle-native-steering.png`) |
| Speed up/down arrows | `::speedup` / `::speeddown` — `speed_tier` 1..4 = 0.5..2.0 tiles/tick (the wiki's 0.5 steps; per-hull caps are content data we don't carry yet) |
| Reverse (stationary, sails down) | `::reverse` — moves backward at 0.5 t/t only while `!sails_set` |
| Escape / capsize teleport, mooring | **Done.** `ToriRSServer_VesselFree`'s rider disembark (SAIL-54) evacuates captain and guest to walkable shore, pinned by the server suite. Recovery uses actual gangplank/mooring positions across 59 native docks, and `ToriRSServer_VesselRecover` requires a berth clear at **all 16 headings** so a recovered hull can turn. Boarding and disembarking run through the gangplank and the native selector 934, not a cheat (`lifecycle-shore-board-menu.png` → `lifecycle-dock-boat-selector.png`; `lifecycle-disembark-menu.png` → `lifecycle-disembarked.png`, "You walk down the gangplank.") |
| Gust trimming, boat HP, hazards | **Corrected: no longer "not implemented".** Gust trimming works — a gust appears, chat prompts "Wait for a gust before trimming the sails." then "A gust fills the sails. Trim them for a burst of speed!", and trimming awards the speed burst (`activity-wind-gust.png`, `activity-wind-released.png`, and the crew station in `crew-trimming.png`). Hull HP is real: a wooden skiff has **80 HP**, grounding costs **2**, and repair kits consume actual inventory for native amounts ("The boat runs aground.", 80 → 78; "You patch the hull. 80/80"). Named hazard waters remain content that is not implemented |
| Anchor | **This engine has one, the live game does not.** The wiki is explicit that no anchor exists at launch and un-setting sails is the stop; this tree additionally carries an anchor facility (`utility-anchor-lowered.png`, `-turn.png`, `-restored.png`). Recorded as a deliberate divergence so nobody "fixes" the wiki text to match the code |

`::vesselsail` (harness) and the `vessel_setheading` script op set the sails
themselves — they mean "sail there", and predate the gate.

**A blocked step is no longer silent.** The mover parks a commanded hull on a
blocked step (whole step or none), which used to happen without a word while
content had just announced that the boat was getting under way. The vessel now
raises a one-shot `blocked_notice`, the tick reports it to whoever holds the
helm, and content words it (`[proc,sailing_boat_blocked]`); `ToriRSServer_Say`
is silent when a pack defines none, so the engine never invents a sentence.

Flattening (C4) is implemented **as the deob does it, with no bake at all**.
This paragraph previously described a merged-model bake and is corrected here
(2026-09-06): `app_wev_flat_ensure`, `app_wev_flat_free`, `App_WevFlatInvalidate`
and the `TORIRS_WEV_BUDGET` environment override have all been **deleted**.

What runs now: the per-frame selection picks victims by priority group (2/0/1,
first-placed wins overlap, the aboard hull exempt) against the **CS2** budget —
`WORLDENTITY_SETDRAWLIMIT` 7900 / `WORLDENTITY_GETDRAWLIMIT` 7901, default 30,
counted separately per priority group (`Statics.method11128`). A flattened hull
is then rendered live: the frame view carries `flatten_scale = 0.01`,
`flatten_y_offset = -1200` and the config's `flat_hsl`, and the emit path
substitutes a scaled, recoloured, texture-free model per draw
(`src/render/torirs_frame_flat.u.h`). Actors, projectiles/graphics and picks are
suppressed for that view; runtime scenery on the deck is retained. Because there
is no persistent bake, a REBUILD needs no invalidation, and the deck's live
geometry changes are visible in the flat silhouette on the next frame.

That live rendering is one of two strategies behind `struct AppWevFlatOps`
(`src/render/wev_flat.h`), chosen at init by `TORIRS_WEV_FLAT`:

- `live` -- the deob path above (`app_wev_flat_live.c`).
- `outline` (default, not the deob's) -- `app_wev_flat_outline.c` rasterises
  the deck's terrain and scenery faces once into a 1/8-tile XZ grid, merges the
  filled cells into rectangles and keeps them as ONE flat-shaded root-dynamic
  scene element. The painter emits that element in place of the deck
  (`painter_set_world_entity_element`). The frame view is marked `flat` with no
  `flat_hsl`, so the model draws as-is: unposed, unpickable, under the same
  0.01 transform. It rebuilds when `World::geometry_serial` moves AND the
  deck's records hash differently. Animations are ignored, and a hull nested
  on a flattened deck is not drawn. On RSProx 4281 (24 flat hulls, 1239x921,
  software z-buffer): `live` 25 fps, `outline` 55 fps. The outline is about
  44 rectangles a hull, built from 12-25k faces.

Actors aboard a flattened hull are suppressed under both strategies.

The bob is implemented too (deob class467.method10419 → class112.method4034:
the active animaya seq's root-bone pose matrix multiplies the whole sub-scene
transform). Config op 25 names the looping idle (13424/13426/13428 — the
kandarin raft/skiff/sloop, 240 frames = 4.8 s); the wire's updateFlags-0x1
seq is a one-shot override (the sink family, 13425/27/29, 180 frames) whose
completion restarts the idle at frame 0. Flattened hulls bob too — the deob's
`class467.method10419` applies the current animation matrix to the full and the
flattened sub-scene alike, so the earlier "flattened hulls skip the bob" was
wrong and the skip has been removed. This engine samples the baked
skeletal palette's bone-0 Y translation (negated, per the deob's Y flip) into
the descent transform's Y (`app_wev_advance_bobs` →
`app_wev_bind_frame_xforms`), so deck, locs and everyone aboard bob together;
pitch/roll from the full 4×4 needs a wider descent transform and is deferred.
`::vesselseq <view> <seq> [delay]` plays a one-shot from the server.

## 8. What the official client sends (RSProx index 4407, rev 241)

The owner's Pandemonium session (index 4407, rev 241.1, Port Sarim tutorial
through the shipyard) is the reference for the CLIENT's side of boats. Read
with `tools/rsprox/rsprox_index.py get 4407`; the transcript has 47
`oploc1_v2`, 3 `oploc2_v2`, 41 `opnpc*_v2` and **no `OPWORLDENTITY*` at all**:

- **Boarding and leaving are a loc op** on the gangplank:
  `oploc1_v2 sailing_gangplank_port_sarim (59835)` from the quay at
  `(3051, 3193, 0)` [6140] and from the deck at `(3051, 3193, 1)` [5754]
  (refused mid-tutorial: "Now's not the time to be disembarking."); the
  shipyard's `sailing_gangplank_shipyard (59719)` the same [19059], [19404].
  The server answers `varbit sailing_boarded_boat_world` = the world id
  [4764].
- **A loc ON the boat is a loc op in the boat's own map**: the helm
  `sailing_intro_navigating (59620)` at `(15300, 10182, 1)` [6753],
  the sails `(15300, 10181, 1)` [7703], the salvaging hook `(15299, 10178, 1)`
  [5807], a facility placeholder `(15299, 10178, 1)` [19140]. The coordinate
  is the world entity's map, not the port's.
- **An npc on the boat is an ordinary `opnpc` by index** [5607], [5860].
- The server marks the boat with `set_interaction_mode worldentity=(index,
  id, coord, sizex, sizez) tileinteractionmode=walk entityinteractionmode=all`
  [6759] and `reset_interaction_mode` [8316].

A hull's op is OPWORLDENTITY1..5 with the hull's world-entity index, and its
examine OPWORLDENTITY6 with its type (RSProx index 4128, rev 238:
`opworldentity2 worldentity=(index=1503, id=14 ...)` -> "You can only attack
a boat with a weapon mounted on another boat!"; `opworldentity6
worldentity=13` -> MESSAGE_GAME 47 "Pining for Plunder."). Since 2026-11-17
our client sends those too (app_minimenu.c, UI_MINIMENU_PICK_WEV) and the
server reads them at 239/241/242 (`vessel_op`, `handle_opworldentity_packet`);
the `::vesselop <view> <op>` cheat it used before is only the fallback for a
revision without the packets. Jagex's hull examine texts are server data no
recording has given us yet; ours answers "It's a boat."

At 242 the loc ops are `OPLOC1..5_V3` (the 242 menu handler; v3
c9d2a0e5f), so a deck loc from RuneLite arrives as OPLOC*_V3 at the boat-map
coordinate.

## Sources

- [World entity — OSRS Wiki](https://oldschool.runescape.wiki/w/World_entity)
- [Sailing — OSRS Wiki](https://oldschool.runescape.wiki/w/Sailing)
- [Adding A New Skill: Sailing Navigation Mechanics — OSRS Wiki](https://oldschool.runescape.wiki/w/Update:Adding_A_New_Skill:_Sailing_Navigation_Mechanics)
- [Sailing Development Progress Update — Milestone 1: Navigation — OSRS Wiki](https://oldschool.runescape.wiki/w/Update:Sailing_Development_Progress_Update_-_Milestone_1:_Navigation)
- [Behind the Scenes of Sailing: Volume 1 — OSRS Wiki](https://oldschool.runescape.wiki/w/Update:Behind_the_Scenes_of_Sailing:_Volume_1)
- [March 2025 Sailing Alpha — OSRS Wiki](https://oldschool.runescape.wiki/w/March_2025_Sailing_Alpha)
- [ClockworkRS — Sailing world-entity boat engine design](https://clockworkrs.com/docs/content/skills/sailing/engine-worldentity)
