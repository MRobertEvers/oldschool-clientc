#ifndef WORLD_H
#define WORLD_H

#include "entity_pathing.h"
#include "world_entity.h"
#include "mover_text.h"

#include "world/map/collision_map.h"
#include "world/map/heightmap.h"
#include "world/map/minimap.h"
#include "world/world_seq_table.h"

#include <stdbool.h>
#include <stdint.h>


/* Sized for a rebuild's bulk despawn (projectiles + spotanims + out-of-scene
 * stacks) plus a frame of NPC/player churn. Overflow is a programming error —
 * silently dropping EntityRemoved orphans DYNAMIC scene elements across the
 * next ClearPool(STATIC) and starves the element free list. */
#define WORLD_MAX_EVENTS 8192
#define WORLD_SCENERY_PICK_MAX 4096
/* Bounded on purpose: past this, re-walking the pool is cheaper than
 * tracking every change, and the overflow flag says to do exactly that. */
#define WORLD_SCENERY_CHANGED_MAX 256
/* One record per changed (level, layer, x, z) in the scene. The deob's list
 * has no bound; a player-owned house or an instance the server furnishes with
 * LOC_ADD_CHANGE names several hundred keys, and at 256 every key past that
 * was dropped without a word, to be missing after the next rebuild or zone
 * reset. Past this one the drop is said (World_LocChangePushOps). */
#define WORLD_LOC_CHANGE_MAX 2048

#define WORLD_MAP_TERRAIN_X 64
#define WORLD_MAP_TERRAIN_Z 64
#define WORLD_MAP_TERRAIN_LEVELS 4

enum WorldEventKind
{
    WorldEventKind_EntityRemoved = 0,
    /* A free-standing map spotanim's start delay has just elapsed and it is
     * drawing for the first time. Its sequence must begin HERE, not at spawn:
     * the element exists from spawn so the app can build its model, but a
     * splash timed to a projectile's arrival spends its whole delay invisible,
     * and an animation stepped through that delay is already finished — or
     * cleared — by the time anyone can see it. See App_WorldDrainEntityRemoved
     * and the map anim body (app/app_tasks_effects.c) for the two halves. */
    WorldEventKind_SpotanimStarted = 1,
    /* An entity animation crossed a frame that may carry sounds: `seq_id`,
     * `frame`, and the emitter's draw position `x`/`z` in world units
     * (tiles << 7). The reference emits these from *inside* the cycle loop
     * that steps the frames (deob Statics.method5261/method4366 call the
     * listener once per frame crossed, on the movement track and the action
     * track alike), so a frame carrying a sound is never passed over -- not
     * when several cycles elapse between two rendered frames, and not when an
     * action animation is drawn on top of a looping readyanim. Sampling the
     * frame the renderer happens to see instead is what silently swallowed
     * half of Xarpus' wing flaps. Queued only while World_SetFrameSoundEvents
     * is on. */
    WorldEventKind_AnimFrameSound = 2,
    /* A track was just set to sequence `seq_id` -- a sequence sent, a stance
     * or a movement seq the step chose, a parked sequence waiting on its
     * priority -- and its frames will be needed. Once per seq between two
     * World_EventsClear, and only while World_SetSeqWantEvents is on. */
    WorldEventKind_SeqWanted = 3,
};

struct World_Event
{
    enum WorldEventKind kind;
    int element_id;
    /**
     * Immutable actor state captured before World_NpcDespawn releases its
     * pool slot. EntityRemoved is drained later, after that slot may already
     * have been reused, so an element-id lookup cannot reconstruct a despawn
     * event. NULL for every non-NPC removal.
     *
     * Owned by the event queue and valid until World_EventsClear/World_Free.
     */
    struct WorldEntity_NPC* removed_npc;
    /* AnimFrameSound: seq_id, frame, x, z. SeqWanted: seq_id. */
    int seq_id;
    int frame;
    int x;
    int z;
};

struct World_SceneryPick
{
    int element_id;
    int loc_id;
    int scenery_index;
};


struct World;
struct WorldSet;



struct ToriRS_FeatureTable;



#define WORLD_MAPFUNC_MAX 1000

struct World_MapFunctionIcon
{
    int x;
    int z;
    int level;
    int func;
};

/** Loc "mapscene" minimap icon (reference LocType.mapscene, drawn by
 * Client.ts drawDetail): a Pix8 sprite baked into the minimap image at a loc's
 * footprint. Sourced from wall + centrepiece/roof locs whose config carries a
 * mapscene index (trees, rocks, altars, …); gathered at scene build and plotted
 * per baked level in app_rebuild_world_map. `width`/`length` are the loc's raw
 * config footprint (size_x/size_z, NOT orientation-swapped — drawDetail centers
 * with the raw values). */
/*
 * A loc in the built scene that emits ambient sound.
 *
 * Gathered at scene build the same way mapscene icons are, for the same reason:
 * the builder is the only place that has both the placed loc and its config, and
 * re-deriving either afterwards would mean walking the map again. The audio
 * layer turns each of these into a looping voice whose volume and pan follow the
 * camera, and drops them all when the scene is rebuilt.
 */
struct World_AreaSound
{
    /** Scene-space south-west tile of the loc's footprint. */
    int x;
    int z;
    /** Footprint in tiles, with the loc's orientation already applied. The
     *  reference measures distance to the *box*, not to a point, so a
     *  four-tile waterfall is equally loud along its whole length. */
    int size_x;
    int size_z;
    int level;
    /** The loc's config id, so a scene rebuild can recognise an emitter it is
     *  already playing instead of restarting it. */
    int loc_id;
    /** The continuous sound, or -1 when this loc declares none. Independent of
     *  the random set below: a loc may declare both, and 33 in osrs239 do. */
    int sound_id;
    /** Random alternatives, borrowed from the loc config (which outlives the
     *  scene: configs are cached by the provider, not by the world). */
    const int* sound_ids;
    int sound_id_count;
    /** Ticks between plays for the random set. */
    int ticks_min;
    int ticks_max;
    /** Tiles at which it is inaudible. */
    int distance;
    /** Tiles within which it is at full volume; the falloff runs from here out
     *  to `distance`. Loc opcode 78/79's fourth field. */
    int inner;
};

struct World_MapSceneIcon
{
    int x;
    int z;
    int level;
    int mapscene;
    int width;
    int length;
};

/** Client-side temporary loc change (Client-TS LocChange / deob class99).
 * Coordinates are scene-local; rebuilt maps drop entries that leave [0,104). */
struct World_LocChange
{
    int level;
    int layer;
    int x;
    int z;
    int old_type;
    int old_angle;
    int old_shape;
    int new_type;
    int new_angle;
    int new_shape;
    int start_time;
    int end_time;
    /* The placement's own menu (LOC_ADD_CHANGE_V2): `op_flags` is the 5-bit
     * shown mask, `ops[i]` the replacement label for slot i ("" = the
     * loctype's). Kept so a rebuild re-places the loc with them, as the deob's
     * pending spawn keeps its field656/field661. */
    int op_flags;
    char ops[5][32];
};

/**
 * Every distinct (name, ops) pair the loaded scene shows, owned by the world.
 *
 * A flat array with a precomputed hash per entry, scanned linearly. The scene
 * settles at a few hundred entries against tens of thousands of interns, all
 * of them at build time, so the scan costs less than the hash table that would
 * replace it -- and unlike a table it hands back a pointer that stays valid
 * for the life of the world, which is the whole point.
 */
/* How many buckets index the interned scenery infos. Fixed and generous: a
 * scene interns a few hundred distinct (name, actions) sets, and the table is
 * one per World. */
#define WORLD_SCENERY_INFO_BUCKETS 1024

struct World_SceneryInfoTable
{
    struct WorldEntity_SceneryInfo** entries;
    uint32_t* hashes;
    /*
     * Entry index by hash bucket, and the chain that walks them.
     *
     * The intern used to be a linear scan of every entry already in the table,
     * once per PLACEMENT: a settled Lumbridge scene interns a few hundred
     * distinct sets across eight thousand placements, so the scan compared a
     * few million hashes per rebuild and cost more than the model conversion
     * it sat next to. Same table, same entries, same dedup -- reached through
     * a bucket instead of from the front.
     */
    int* buckets; /* [WORLD_SCENERY_INFO_BUCKETS], entry index or -1 */
    int* chain;   /* [capacity], next entry index in the same bucket, or -1 */
    int count;
    int capacity;

    /*
     * loc id -> the info interned for it, for the length of one build.
     *
     * The name and the five menu actions are the LOC CONFIG's, so every
     * placement of a loc interns the identical two hundred bytes. Doing that
     * per placement meant assembling the probe (a memset, a name copy and five
     * action copies) and hashing all of it eight thousand times a rebuild, to
     * arrive at one of a few hundred answers. Asking once per loc leaves the
     * dedup exactly where it was and skips the arithmetic that led to it.
     *
     * Keyed by loc id and CLEARED PER BUILD (World_SceneryInfoMemoClear, from
     * world_builder_teardown_centerzone): a loc config can be reloaded or
     * morph between rebuilds, and a memo that outlived the build would hand
     * out the previous config's name.
     */
    int* memo_loc_ids;
    struct WorldEntity_SceneryInfo const** memo_infos;
    int memo_capacity;
};


/*
 * What happened to one scenery pool slot, as the scenery journal records it.
 *
 * PLACED: World_SceneryRegister filled `idx` -- a slot just activated, or a
 * live one re-registered as something else (a loc that morphs, a region
 * reload writing over the same element index). REMOVED: World_SceneryRemove
 * is about to release `idx`; the entity is still readable. RESET: the whole
 * pool was cleared (`idx` is -1); the rebuild's PLACED events follow.
 */
enum World_SceneryEvent
{
    WORLD_SCENERY_PLACED = 0,
    WORLD_SCENERY_REMOVED = 1,
    WORLD_SCENERY_RESET = 2
};

/* One record of the scenery journal (World_SceneryJournalAt). */
struct World_SceneryJournalEntry
{
    int idx;
    uint8_t event; /* enum World_SceneryEvent */
};

/* How far back the journal reaches. A reader further behind than this has
 * lost records and re-reads the pool; a rebuild's thousands of PLACED records
 * put every reader there, which is the one full walk a rebuild costs anyway. */
#define WORLD_SCENERY_JOURNAL_MAX 1024

/*
 * THE SCENERY BY TILE: World_SceneryFindAt's index, so a loc change does not
 * walk the pool. A loc-change burst (Daddy's Home's carpet, 30 tiles in a
 * tick) asked World_SceneryFindAt a few times a tile, and each asking walked
 * the ~15,000 scenery entities: 8 ms of a 10 ms frame at 1x on a desktop
 * (2026-12-14). Now a tile's entities are a chain of a hash bucket.
 *
 * The chains hold the pool's live entities in POOL ORDER (the order
 * World_EntityPoolHead/Next walks), so a lookup answers exactly what the walk
 * answered: the first match in pool order. It is exact for the pool epoch it
 * was made at (`epoch`): World_SceneryRegister and World_SceneryRemove keep it
 * so as they change the pool; any other change of the live set (a reset, a
 * wire read, a remap, a swap) moves the epoch past it, and the next lookup
 * builds it again from the pool -- one walk, as the lookup was before.
 * World_SwapScene swaps it with the pool it describes.
 */
#define WORLD_SCENERY_TILE_BUCKETS 16384

struct World_SceneryTileIndex
{
    /* By bucket: its first entity (pool index), -1 none. */
    int* head;
    /* By pool index: the next entity of its bucket (-1), and its bucket (-1:
     * not in the index). `cap` entries each. */
    int* next;
    int* bucket;
    int cap;
    /* Exact for the scenery pool at this epoch, once `valid`. */
    unsigned epoch;
    bool valid;
};

struct ToriMem_Group;

struct World
{
    int _base_tile_x;
    int _base_tile_z;
    int _chunk_sw_x;
    int _chunk_sw_z;
    int _chunk_ne_x;
    int _chunk_ne_z;
    int _offset_x;
    int _offset_z;
    int _scene_size;
    /**
     * Inside a rebuild's window, while packets are placed onto
     * this (old) scene: the scene the server addresses less this one, in
     * tiles (logical base - drawn base); 0 otherwise. The local player's
     * scene-edge band -- the placement rule (World_PlayerPathJumpCollisionAware)
     * and the off-band reset (World_ActorLeftSceneReset) -- is judged in THAT
     * scene, where the reference already stands: a walk that nears the old
     * scene's edge is still a walk. Not part of the swapped scene half. Set
     * and cleared by the App (app_world_job.c).
     */
    int window_dx;
    int window_dz;
    /**
     * A rebuild's window is open (from its first job's start to
     * the swap; a REBUILD that cancels and restarts keeps it open), and
     * `window_effect_mark` is effect_serial when it opened: a projectile or
     * map graphic with a later serial was spawned inside the window, onto
     * this scene's tiles, and is carried across the swap
     * (World_ShiftEffectsSince); one at or before it is cleared there (the
     * reference clears it at the REBUILD).
     */
    int window_open;
    uint32_t window_effect_mark;

    bool load_complete;
    /** Generation counter, bumped every time a rebuild finishes
     * (World_SetLoadComplete(true)). Load *completion* is not detected by
     * polling this (the commit runs App_WorldLoadFinish): it
     * is only a cheap "the scene changed" edge for debug one-shots and
     * staleness checks that would otherwise re-run every frame. */
    unsigned load_seq;

    /** The last projectile or spotanim spawn serial handed out (their
     *  `serial`); 0 before the first. Never 0 once handed out. */
    uint32_t effect_serial;

    /** Bumped whenever a runtime loc change edits the minimap wall bits (door
     * opened/closed): app_world_map_poll rebakes the baked map sprite when this
     * moves, so the red door line follows the world state. */
    unsigned minimap_seq;

    /** Client cycle counter (reference loopCycle): advanced by World_Cycle,
     * stamps exact-move windows / spotanim delays / hitmark expiry. */
    int cycle;

    /** The server's HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS (a cutscene sets them):
     * while set, that kind's world menu offers only Examine (deob client.java
     * packet handlers -> Statics.field2218 / field3892 / field4203, read by the
     * npc / loc / obj menu builders). Held on the root world, which lives for
     * the session, as the reference holds them in statics until the next one. */
    struct
    {
        bool npc;
        bool loc;
        bool obj;
    } hidden_ops;

    /* Seq facts the App copies in (world_seq_table.h). */
    struct World_SeqTable seq_table;

    /* What World_Cycle reports as events; both off by default -- a headless
     * world that plays no sound and loads no frames drains nothing. */
    bool frame_sound_events;
    bool seq_want_events;
    /* SeqWanted already queued since the last World_EventsClear, by seq id. */
    uint8_t seq_wanted_queued[65536 / 8];

    /**
     * The era this world is drawing, from src/features -- read by the mover to
     * pick between the 2004 per-cycle model and rev-239's frame-paced one
     * (enum ToriRS_MoverModel).
     *
     * NULL means the zero table, i.e. classic, per the features header's
     * zero-is-classic rule. A host that knows its era says so with
     * World_SetFeatures; one that does not gets the oldest behaviour rather
     * than the newest, which is the safe direction for a legacy server.
     */
    struct ToriRS_FeatureTable const* features;

    struct World_EntityList entities;
    /** The movers' text: player names, chat while it shows, npc labels
     *  (world/mover_text.h). The records hold handles into it. */
    struct MoverText mover_text;

    /** Shared loc labels; see World_SceneryInfoIntern. */
    struct World_SceneryInfoTable scenery_info;

    /* WORLD_MAX_EVENTS of them from the first on, so one keeps its place while more
     * come. A World that is only a scene has none. */
    struct World_Event* events;
    int event_count;

    struct World_SceneryPick scenery_picks[WORLD_SCENERY_PICK_MAX];
    int scenery_pick_count;

    /* Which scenery elements changed, so a pass over the pool can be
     * MAINTAINED rather than redone.
     *
     * A consumer that tests every loc against some list -- the plugin
     * highlight resolve is the one that exists -- does not need to walk
     * ~23k entities again because one door opened. It needs to know which
     * one. Element ids, appended by World_SceneryRegister and
     * World_SceneryRemove.
     *
     * `overflow` is set when the list would have run over, and by a scene
     * reset, where "what changed" is "all of it". A consumer that sees it
     * falls back to a full pass, which is always correct and merely slow.
     *
     * SINGLE CONSUMER: whoever reads this clears it. A second reader would
     * find it already drained and silently miss changes. */
    int scenery_changed[WORLD_SCENERY_CHANGED_MAX];
    int scenery_changed_count;
    bool scenery_changed_overflow;
    /* Every scenery slot change, in order, in the call that makes it. Where
     * scenery_changed is a list someone drains once a frame, this is read, not
     * drained: any number of readers keep their own cursor against
     * scenery_journal_head (records ever written) and replay what they have
     * not seen before each read -- which keeps a table that mirrors the pool,
     * the quest driver's loc index, exact between frames too. */
    struct World_SceneryJournalEntry scenery_journal[WORLD_SCENERY_JOURNAL_MAX];
    uint64_t scenery_journal_head;
    /* World_SceneryFindAt's index (struct World_SceneryTileIndex). */
    struct World_SceneryTileIndex scenery_tiles;
    /* Bumped whenever a scenery or terrain record is set, removed or reset:
     * the geometry this world draws changed. Any number of readers may hold a
     * copy and compare -- unlike scenery_changed it is never drained. A
     * flattened hull's outline (render/wev_flat_outline.c) is rebuilt on it. */
    uint32_t geometry_serial;
    /* Declared here so the field block above reads with its writer. */

    /* Projectiles read their caster's and target's ground off this world's
     * terrain (World_HeightAt). Off for a deck view, whose projectiles keep
     * their launch height (h1) end to end. */
    bool projectile_terrain_heights;


    /* The views this world shares a client with (world_set.h): where an actor
     * aboard a deck stands in the root frame, a view's staging base. NULL
     * for a world alone -- a headless test, a deck's own world -- where every
     * actor is a root actor. */
    struct WorldSet const* set;

    struct Heightmap* heightmap;
    struct CollisionMap* collision_maps[COLLISION_LEVELS];
    struct Minimap* minimap;

    /** Raw land "settings" byte per scene tile (reference mapl): 0x1 block,
     * 0x2 link-below (bridge), 0x4 remove-roof, 0x8 vis-below. Persisted
     * from the builder flag map so the per-frame roof check can raycast
     * camera->player (Client-TS roofCheck). scene_size^2 per level. */
    uint8_t* tile_flags;

    /** The scene element each tile's terrain mesh draws with, indexed
     *  x + z*scene_size + level*scene_size^2 (World_TerrainTileIdx); -1
     *  where the tile has no mesh. The only per-tile terrain reference: the
     *  painter reads it in place (painter_bind_terrain), the world's lookups
     *  (World_TerrainElementAt) read it, nothing keeps a second copy. */
    int32_t* terrain_element;

    /** Per-tile ground-stack raise height (Client-TS Model.objRaise / LocType
     * raiseobject). Written at loc place when raiseobject==1 as max(-vy);
     * App_WorldObjStackAdd subtracts it from ground Y so items sit on tables.
     * scene_size^2 per level; 0 = flat ground. Survives after the builder's
     * decor_buildmap is freed. */
    int16_t* obj_raise;

    /** Per-tile "last frame a stationary 1x1 entity claimed this square"
     *  stamp (reference Client.tileLastOccupiedCycle) — scene_size^2, compared
     *  against `scene_cycle`. The dynamic-registration pass draws at most one
     *  tile-centred 1x1 entity per tile per frame; the first to claim a tile
     *  (in add order: local player, alwaysontop NPC, other players, normal
     *  NPCs) wins and the rest are skipped, preventing stacked models from
     *  z-fighting. NULL until the scene is allocated. */
    uint16_t* tile_last_occupied_cycle;
    /** Frame counter (reference Client.sceneCycle): bumped once per
     *  dynamic-registration pass. The stamps above are its low 16 bits;
     *  World_SceneCycleAdvance clears them when those wrap, so a stamp
     *  65,536 passes old never reads as this pass's. */
    int scene_cycle;
    /** How many scenery records carry `runtime_spawn` (a LOC_ADD_CHANGE loc
     *  spawned after the static painter set was baked). The per-cycle painter
     *  pass re-registers those every frame, and it used to find them by walking
     *  the WHOLE scenery pool -- every static loc of the scene, tens of
     *  thousands of pointer-chased nodes -- to reach the handful that qualify,
     *  which was 3.5% of the Moto X's frame with an open door or two in view
     *  and exactly as much with none. Maintained at the two seams that write
     *  the flag (the builder's spawn, World_SceneryRemove) and by the pool
     *  reset; the pass skips the walk while it is zero. */
    int runtime_spawn_count;
    /** Server pid of the local player (esync.local_pid), mirrored here so the
     *  render-cycle dynamic pass can register the local player first — the
     *  reference draws `addPlayers(true)` (self) ahead of every other entity,
     *  and self is never dedup-skipped. -1 = offline / not yet bound. */
    int local_pid;
    /** The last spawn serial World_PlayerSpawn / World_NpcSpawn handed out:
     *  every entity gets the next one, so (server slot, spawn serial) names
     *  ONE entity for its whole life, where the pool index and the slot are
     *  both reused (the key a continuation holds, game/rs_pending.h). */
    uint32_t entity_spawn_serial;
    /** Server slot -> npc pool index + 1, and server pid -> player pool index
     *  + 1 (0 = none): World_NpcGetByServerSlot / World_PlayerGetByServerPid
     *  without walking the pool, for every facing target and projectile end
     *  every cycle. Written by World_NpcSetServerSlot /
     *  World_PlayerSetServerPid and the despawns; a hit is checked against the
     *  record, so a slot written around the setter (to -1) reads as none.
     *  Grown to the highest slot seen. */
    uint16_t* npc_by_slot;
    int npc_by_slot_cap;
    uint16_t* player_by_pid;
    int player_by_pid_cap;
    /** The last serial a body or chathead customisation took
     *  (WorldNpcOverride.serial; the reference's class86.field1242 / 1240). */
    uint32_t npc_override_serial;
    /** The npcs' body and chathead customisations (WorldEntity_NPC.body_custom
     *  / head_custom hold `index + 1`). A free entry is inactive and chains
     *  the next free one through `serial` (+1, 0 = none) from
     *  `npc_override_free`. */
    struct WorldNpcOverride* npc_overrides;
    int npc_override_cap;
    int npc_override_free;
    /** How many npcs have `retype_wanted` set: a varp their multinpc chain
     *  depends on changed, and the rung they draw is to be resolved again
     *  (App_EntityNpcRetypeFlush). 0: none, nothing walks. */
    int npc_retype_wanted;

    /** Loc "mapfunction" minimap icons gathered at scene build (reference
     * activeMapFunctionX/Z/Count, Client.ts minimapBuildBuffer): scene tile
     * after the random-walk spread + func (dat1 atlas frame / dat2 mapelement
     * id). */
    struct World_MapFunctionIcon mapfuncs[WORLD_MAPFUNC_MAX];
    int mapfunc_count;

    /** Loc "mapscene" minimap icons gathered at scene build (reference
     * drawDetail's mapscene plot, Client.ts). Grown dynamically: a densely
     * wooded scene has far more of these than mapfunctions, so a fixed cap
     * would silently drop icons. Buffer persists across rebuilds; count is
     * reset in World_ResetSceneAlloc. */
    struct World_MapSceneIcon* mapscenes;
    int mapscene_count;
    int mapscene_capacity;

    /** Ambient-sound emitters gathered at scene build. Same lifetime rules as
     *  mapscenes: buffer persists across rebuilds, count resets. */
    struct World_AreaSound* area_sounds;
    int area_sound_count;
    int area_sound_capacity;
    /** Bumped on every rebuild so the audio layer can tell "same list" from
     *  "new list that happens to be the same length". */
    int area_sound_generation;

    /** Client-side loc-change list (Client-TS locChanges / deob
     * world.field1353): what each changed tile and layer held before its
     * first change and holds now. Pushed when a loc change applies
     * (app/app_tasks_locs.c); shifted on REBUILD_NORMAL and unlinked when out
     * of the 104 window; re-placed after a rebuild
     * (World_LocChangesTakeStanding) and restored by a zone reset. */
    /** WORLD_LOC_CHANGE_MAX of them, from the first on. */
    struct World_LocChange* loc_changes;
    int loc_change_count;
};


/** tile_flags lookup, 0 for out-of-range/unloaded. */
int
World_TileFlagGet(
    struct World const* world,
    int x,
    int z,
    int level);

/**
 * Terrain height under a fine-unit position, in world units.
 *
 * The reference's getAvH, bridge clause included: a column carrying LINK_BELOW
 * is sampled one level up, because the scene push-down moved its geometry down
 * a plane while the heightmap kept raw cache levels. Without that, a mover on a
 * bridge deck sinks to the underpass floor.
 *
 * 0 for a world with no heightmap loaded yet, and for a position outside
 * [0, scene_size) -- the reference returns flat 0 there rather than sampling,
 * and an entity projected past the scene edge would otherwise drive an
 * unguarded base-corner read off the array.
 */
int
World_HeightAt(
    struct World const* world,
    int world_x,
    int world_z,
    int level);

/**
 * Split a packed CS2 coord into SCENE tiles.
 *
 * The packed form is the one every clientscript and every server op speaks:
 * level in bits 28..29, absolute x in 14..27, absolute z in 0..13. What the
 * scene is indexed by is neither -- it is the tile relative to the world's
 * base, and the world slides under the player as it rebuilds.
 *
 * False when the coord is negative, when no terrain is loaded, or when the
 * tile is outside the loaded window. That last case is ordinary rather than
 * exceptional: a coord scrolls off the scene as the player walks, and a
 * caller that treats "outside" as an error draws a stale row instead of
 * dropping it.
 */
/** Every level's roofs are shown. What "do not remove any" answers with. */
#define WORLD_ROOF_LEVEL_SHOW_ALL 3

/**
 * The level whose roofs must be removed to see one tile from another.
 *
 * Answers `level` when ANY tile on the line from (from) to (to) carries a
 * roof, and WORLD_ROOF_LEVEL_SHOW_ALL when none does. Both endpoints count:
 * standing under a roof and looking in from under one are both cases where it
 * has to go.
 *
 * The walk is the reference's own -- a 16.16 fixed-point raster line, stepping
 * the major axis one tile at a time and the minor axis when the accumulator
 * wraps, starting at half a step so the line is centred on the tiles rather
 * than biased to one side. It matters that it is a LINE and not a rectangle:
 * removing every roof in the bounding box takes the lid off buildings either
 * side of the sightline, which is the whole difference between "roofs are
 * removed selectively" and "roofs are all hidden".
 *
 * Coordinates are scene tiles. A tile outside the scene reads as unflagged,
 * which World_TileFlagGet already answers.
 */
int
World_RoofLevelAlongLine(
    struct World const* world,
    int level,
    int from_tile_x,
    int from_tile_z,
    int to_tile_x,
    int to_tile_z);

bool
World_CoordToSceneTile(
    struct World const* world,
    int coord,
    int* out_x,
    int* out_z,
    int* out_level);

/**
 * Bridge columns: the three level spaces a loc lives in, and how to travel
 * between them.
 *
 * A bridge deck is authored one plane above the plane it is walked from
 * (LINK_BELOW on the column's cache level 1). Three different consumers
 * disagree about which plane that means, and each one is right:
 *
 *  - the **cache** level is what the map stream says and what the world keeps —
 *    scenery pool, collision stamps, heightmap reads. Client-TS ClientBuild
 *    places locs on the raw level and lets `World.pushDown` sort the drawing.
 *  - the **paint** level is where the push-down parked that tile
 *    (world_builder_end_passes): cache 1 -> paint 0, and the underside,
 *    cache 0, is parked at paint 3.
 *  - the **wire** level is the plane the server names, which is the plane the
 *    player walks — LostCity `GameMap.loadLocations` shifts once at read time
 *    and every zone event, click and `loc_find` uses that.
 *
 * Non-bridge columns collapse all three, which is why getting this wrong is
 * invisible until a bridge deck carries a loc something mutates.
 */
int
World_LocPaintLevel(
    struct World const* world,
    int x,
    int z,
    int cache_level);

/** The level a terrain mesh authored on `mesh_level` is culled and picked
 *  against: VIS_BELOW answers 0, a LinkBelow column's upper planes answer one
 *  lower, everything else answers the mesh level. The same value the world
 *  builder baked into the painter tile's draw level — reference
 *  class112.method4161 / Client-TS getVisBelowLevel. */
int
World_TerrainDrawLevel(
    struct World const* world,
    int x,
    int z,
    int mesh_level);

/** The level a terrain mesh authored on `mesh_level` is WALKED from: the exact
 *  inverse of World_LocCacheLevel, so a value that came out of a terrain pick
 *  can be handed to anything that speaks the wire (entity positions, heights,
 *  the plugin api) without a second shift.
 *
 *  Deliberately NOT World_TerrainDrawLevel: VIS_BELOW lowers where a mesh is
 *  culled and picked, it does not move the floor, so a VIS_BELOW tile is still
 *  walked from its own plane and answering 0 would drop the player a storey. */
int
World_TerrainWalkLevel(
    struct World const* world,
    int x,
    int z,
    int mesh_level);

/** `[L0|L1|L2|L3]` land-settings decode of a column, for debug readouts:
 *  B block, L link-below, R remove-roof, V vis-below, H force-high-detail,
 *  `-` for none. Always NUL-terminates; truncates rather than overflowing.
 *  Non-const World for the pair's sake — its twin below reads the terrain
 *  entity pool, whose lookup is not const-clean. */
void
World_TileSettingsText(
    struct World* world,
    int x,
    int z,
    char* out,
    int cap);

/** The cache levels of a column that carry a terrain mesh, as digits, or "-"
 *  for none. Separates "no floor" from "floor on an unexpected plane". */
void
World_TerrainMeshLevelsText(
    struct World* world,
    int x,
    int z,
    char* out,
    int cap);

/** Wire (walked) level -> cache level, the trip a zone loc packet has to make
 *  before it can name the loc the map placed. Mirrors app_world_height's own
 *  +1 for heights (Client.ts getAvH), including its `level < 3` guard. */
int
World_LocCacheLevel(
    struct World const* world,
    int x,
    int z,
    int wire_level);

/** Ground-stack raise height for a scene tile (0 if none / out of range). */
int
World_ObjRaiseGet(
    struct World const* world,
    int x,
    int z,
    int level);

/** Keep the max raise height on a tile (Client-TS setObj takes max objRaise). */
void
World_ObjRaiseSetMax(
    struct World* world,
    int x,
    int z,
    int level,
    int raise);

static inline int
World_MapTileCoord(
    int x,
    int z,
    int level)
{
    return x + z * WORLD_MAP_TERRAIN_X + level * (WORLD_MAP_TERRAIN_X * WORLD_MAP_TERRAIN_Z);
}

static inline int
World_ToSceneX(
    struct World* world,
    int mapx,
    int chunk_x)
{
    return (chunk_x - world->_offset_x) + (mapx - world->_chunk_sw_x) * WORLD_MAP_TERRAIN_X;
}

static inline int
World_ToSceneZ(
    struct World* world,
    int mapz,
    int chunk_z)
{
    return (chunk_z - world->_offset_z) + (mapz - world->_chunk_sw_z) * WORLD_MAP_TERRAIN_Z;
}

static inline int
World_TerrainTileIdx(
    struct World* world,
    int x,
    int z,
    int level)
{
    return x + z * world->_scene_size + level * world->_scene_size * world->_scene_size;
}

struct World*
World_New(void);

void
World_Free(struct World* world);

/** Append a loc mapscene minimap icon (reference drawDetail mapscene gather),
 * growing world->mapscenes as needed. Silently no-ops on alloc failure. */
void
World_AddMapSceneIcon(
    struct World* world,
    int x,
    int z,
    int level,
    int mapscene,
    int width,
    int length);

/** Append an ambient-sound emitter (copied), growing world->area_sounds as
 *  needed. Silently no-ops on alloc failure. Takes the whole record rather than
 *  a parameter list because the emitter grew a footprint, an inner radius and a
 *  loc id, and a nine-int call is where transposed arguments live. */
/** Read the environment switches a scene build caches (before a worker thread
 *  builds: WorldBuilder_PrepareStatics). */
void
World_PrepareStatics(void);

void
World_AddAreaSound(
    struct World* world,
    const struct World_AreaSound* source);

/**
 * Drop every emitter whose south-west tile is (x, z) on `level`.
 *
 * For a runtime loc change: a door that opens, a machine that is switched off.
 * Without this the emitter list is only ever rebuilt by a full scene build, so a
 * loc that stops existing keeps humming until the player walks far enough to
 * force a rebuild. Bumps `area_sound_generation` when it removes anything,
 * which is what makes the audio layer re-resolve its live voices.
 *
 * Returns the number removed.
 */
int
World_RemoveAreaSoundAt(
    struct World* world,
    int x,
    int z,
    int level);

/** Projectiles take their source and target heights from this world's
 *  terrain; see World::projectile_terrain_heights. */
void
World_SetProjectileTerrainHeights(
    struct World* world,
    bool on);

/** Turn the projectile just spawned at `idx` into a rev-241 scripted one
 *  (WorldEntity_Projectile.scripted). */
void
World_ProjectileMakeScripted(
    struct World* world,
    int idx,
    int curve_h,
    int curve_a,
    int curve_t,
    int src_offset_x,
    int src_offset_z,
    int dst_offset_x,
    int dst_offset_z,
    int slot);

/*
 * A scripted projectile flies along three curve clientscripts -- side offset,
 * arc offset, progress along the line -- each a function of the flight's
 * progress (deob class56.method1470 runs them every cycle). World runs no
 * script: before each World_Cycle the caller asks which projectiles will step in
 * it and at which progress, runs their curves there, and gives the answers back.
 *
 *     int i = WORLD_ENTITY_NIL;
 *     while( (i = World_ProjectileCurvesNext(world, cycles, i, &curves)) != WORLD_ENTITY_NIL )
 *         ... fill curves.value ..., World_ProjectileCurvesGive(world, i, &curves);
 *     World_Cycle(world, cycles);
 *
 * Both sides read the clock and the progress from the same functions, and the
 * step asserts that it was given the answers for its very progress.
 */
struct World_ProjectileCurves
{
    /** 0..65536: the fraction of the flight, 65536 = 1.0. */
    int progress;
    int script[3];
    /** The scripts' answers, 65536 = 1.0. */
    int value[3];
};

/** The next projectile after `after` (WORLD_ENTITY_NIL: the first) that
 *  World_Cycle(world, cycles) will step along its curves; WORLD_ENTITY_NIL when
 *  there is no other. `out`'s values are left alone. */
int
World_ProjectileCurvesNext(
    struct World* world,
    int cycles,
    int after,
    struct World_ProjectileCurves* out);

/** `curves->value` are the answers of projectile `idx` for that cycle. */
void
World_ProjectileCurvesGive(
    struct World* world,
    int idx,
    struct World_ProjectileCurves const* curves);

/** The scripted projectile the server calls `slot`, or -1. */
int
World_ProjectileFindScriptedSlot(
    struct World* world,
    int slot);

/** SCRIPTEDPROJ_CHANGE's target half: taken at the end of its next step. */
void
World_ProjectileScriptedRetarget(
    struct World* world,
    int idx,
    int dst_x,
    int dst_z,
    int dst_level,
    int offset_x,
    int offset_z,
    int height,
    int target);

/** The projectile's source, target, or pending new target (after
 *  World_ProjectileScriptedRetarget) is this absolute tile of a deck, and moves
 *  with it. This world is the root of a set. */
void
World_ProjectileSourceAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z);

void
World_ProjectileTargetAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z);

void
World_ProjectileRetargetAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z);

/** SCRIPTEDPROJ_CHANGE's freeze half. */
void
World_ProjectileScriptedFreeze(
    struct World* world,
    int idx,
    int cycles,
    bool delete_on_end);


/** Put this world in a set (World::set); NULL takes it out. The set must
 *  outlive the world's membership. */
void
World_SetWorldSet(
    struct World* world,
    struct WorldSet const* set);



void
World_ResetScene(
    struct World* world,
    int zone_center_x,
    int zone_center_z,
    int scene_size);

void
World_ResetSceneChunkList(
    struct World* world,
    const int* chunks_xz,
    int count);

void
World_SetLoadComplete(
    struct World* world,
    bool complete);

/**
 * Hot-swap a scene built in `staged` into `live` (the rebuild,
 * app_world_job.c; the reference client's build-beside-then-swap).
 *
 * Exchanges the SCENE half of the two worlds -- everything World_ResetScene
 * allocates and a build fills: the window (base, offset, chunk span, scene
 * size), heightmap, collision maps, minimap, painter and its cull map, tile
 * flags, obj raise, the occupancy stamps, the terrain and scenery pools with
 * the scenery info table their records point into, the runtime-spawn count,
 * mapfunction / mapscene icons and area sounds. Everything else stays where
 * it is: the players, npcs, obj stacks, projectiles, spotanims and plugin
 * objects, the events, the loc-change list, the callbacks, the cycle.
 *
 * `live` then reads as a world that has just finished a build -- loaded, its
 * load_seq, geometry_serial and area_sound_generation moved on (never
 * swapped: a reader holding one must see it change), its picks and its
 * changed-scenery list reset, and its scenery listener told RESET and then
 * PLACED for each record -- and `staged` holds the old scene, not loaded,
 * for its owner to free. Scene ELEMENTS are not touched: the pools they live
 * in are the builders' business (WorldBuilder_RegionSwap).
 */
void
World_SwapScene(
    struct World* live,
    struct World* staged);

/**
 * What only a game reads of a built scene goes: its collision, its minimap and icons, its
 * sounds, what stands on its tiles, its scenery's records. Its heights and which element a
 * tile's ground is stay. For a builder that goes on making zones of it.
 */
void
World_DropForGame(struct World* world);

/**
 * `live` has no scene from here on, as before its first one: not loaded, no height, no
 * collision, no scenery. `empty`, a World just made, has the one it had, for its owner
 * to free. The window stays named, since its entities, which stay, stand in it: the
 * next scene shifts them from there.
 */
void
World_LeaveScene(
    struct World* live,
    struct World* empty);

void
World_TerrainSet(
    struct World* world,
    int element_id,
    int x,
    int z,
    int level);

void
World_TerrainReset(struct World* world);

int
World_TerrainElementAt(
    struct World* world,
    int x,
    int z,
    int level);

/** Tiles with a terrain mesh, over every level. A whole-plane count: for
 *  summaries and tests, never a frame. */
int
World_TerrainCount(struct World const* world);

int
World_PlayerSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    struct WorldEntityFacet_IdleAnimations idle_animations);

void
World_PlayerDespawn(
    struct World* world,
    int idx);

int
World_NpcSpawn(
    struct World* world,
    int element_id,
    int npc_id,
    int level,
    int scene_x,
    int scene_z,
    int size,
    struct WorldEntityFacet_IdleAnimations idle_animations);

void
World_NpcDespawn(
    struct World* world,
    int idx);

/** A spotanim spawned before its sequence is known (its body is still
 *  loading): it never expires on its own; the body sets the real lifetime,
 *  or the body's task removes it. */
#define WORLD_SPOTANIM_LIFETIME_PENDING 0x7fffffff

/** `element_id` is the scene element, or -1 for one whose body has not landed
 * (it flies and is found, and draws nothing until the element is set).
 * `target` is the wire target-entity id (see WorldEntity_Projectile.target):
 * non-zero makes the arc home on that entity's live position every cycle,
 * WORLD_PROJECTILE_TARGET_NONE pins it to dst_x/dst_z. `source` is the wire
 * source-actor id in the same encoding (NONE: launch from src_x/src_z/h1).
 * `h1` is the absolute start y; `start_height` the offset above the source
 * ground it was made from. */
int
World_ProjectileSpawn(
    struct World* world,
    int element_id,
    int src_level,
    int dst_level,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int h1,
    int start_height,
    int end_height,
    int t1,
    int t2,
    int angle,
    int startpos,
    int target,
    int source);

void
World_ProjectileDespawn(
    struct World* world,
    int idx);

/** The projectile at pool index `idx` if it is the one spawned with `serial`,
 *  NULL when it has ended (or its slot holds another). */
struct WorldEntity_Projectile*
World_ProjectileFind(
    struct World* world,
    int idx,
    uint32_t serial);

/** `element_id` -1: its body has not landed (as World_ProjectileSpawn's).
 *  `lifetime` WORLD_SPOTANIM_LIFETIME_PENDING: not known yet. */
int
World_SpotanimSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    int y,
    int orientation,
    int idle_delay,
    int lifetime);

void
World_SpotanimDespawn(
    struct World* world,
    int idx);

/** As World_ProjectileFind, for a spotanim. */
struct WorldEntity_Spotanim*
World_SpotanimFind(
    struct World* world,
    int idx,
    uint32_t serial);

/* ---- plugin-owned world objects (entity_pluginobj.h) ---- */

/** Takes ownership of an already-created DYNAMIC scene element. `scene_x` /
 * `scene_z` / `y` are fine coords (128 per tile), like a spotanim's. Spawns
 * ACTIVE. Returns the pool index. */
int
World_PluginObjectSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    int y,
    int orientation,
    int size_x,
    int size_z);

/** Emits EntityRemoved for the element, so the app frees it on the next drain. */
void
World_PluginObjectDespawn(
    struct World* world,
    int idx);

void
World_PluginObjectSetActive(
    struct World* world,
    int idx,
    bool active);

/** Despawn every one of them. The scene rebuild path: a plugin object is
 * anchored to an ABSOLUTE tile that only the app knows, so the world side
 * cannot shift one -- the app re-materialises them against the new origin. */
void
World_PluginObjectClear(struct World* world);

/**
 * The world's shared copy of `probe`'s name and ops, adding it if new.
 *
 * `probe` is a scratch block the caller fills; the returned pointer belongs to
 * the world and outlives the call, but not World_Free. Zero the scratch before
 * filling it -- entries are compared byte for byte, so trailing garbage past a
 * short name would split one label into two.
 */
/** Drop the per-build loc-id memo. @see World_SceneryInfoTable::memo_loc_ids. */
void
World_SceneryInfoMemoClear(struct World* world);

/** A runtime replacement may resolve the same base loc to different menu text. */
void
World_SceneryInfoMemoInvalidate(struct World* world, int loc_id);

struct WorldEntity_SceneryInfo const*
World_SceneryInfoIntern(
    struct World* world,
    struct WorldEntity_SceneryInfo const* probe);

/** Place a loc's scenery in pool `slot`, chosen by the caller (the world
 *  builder: the element's own index, engine/world_builder/scenery_element.h).
 *  `element_id` is stored as is; World never decodes it. Returns the slot. */
int
World_SceneryRegister(
    struct World* world,
    int slot,
    int element_id,
    int loc_id,
    int scene_x,
    int scene_z,
    int level,
    int size_x,
    int size_z,
    int shape,
    int angle,
    int force_approach,
    char const* name,
    char const actions[5][32],
    int interactive);

/** Name pool row `idx` as the server's npc `server_slot` (-1: none), so
 *  World_NpcGetByServerSlot finds it. */
void
World_NpcSetServerSlot(
    struct World* world,
    int idx,
    int server_slot);

/** Name pool row `idx` as the server's player `server_pid` (-1: none). */
void
World_PlayerSetServerPid(
    struct World* world,
    int idx,
    int server_pid);

/** By the server's own slot number — the id space faceEntity uses: a table,
 * not a walk (World.npc_by_slot). Returns NULL for an unsynced/unknown slot. */
struct WorldEntity_NPC*
World_NpcGetByServerSlot(
    struct World* world,
    int server_slot);

struct WorldEntity_Player*
World_PlayerGetByServerPid(
    struct World* world,
    int server_pid);

/** Pool walk by display name, the way usernames compare (case, and spaces
 *  against underscores, do not matter). `skip_pid`'s player is never the
 *  answer. NULL when no other player has the name. */
struct WorldEntity_Player*
World_PlayerFindByName(
    struct World* world,
    char const* name,
    int skip_pid);

/** Pool walk by painter element id. Returns NULL when no player owns it. */
struct WorldEntity_Player*
World_PlayerGetByElementId(
    struct World* world,
    int element_id);

/** Pool walk; out_index (optional) receives the npc pool index for the
 * face/path mutators. */
struct WorldEntity_NPC*
World_NpcGetByElementId(
    struct World* world,
    int element_id,
    int* out_index);

void
World_ClearSceneryPicks(struct World* world);

void
World_RegisterSceneryPick(
    struct World* world,
    int element_id,
    int loc_id);

void
World_PlayerPathPushStep(
    struct World* world,
    int idx,
    int step_type,
    int direction);

void
World_NpcPathPushStep(
    struct World* world,
    int idx,
    int step_type,
    int direction);

void
World_PlayerPathJump(
    struct World* world,
    int idx,
    bool force_teleport,
    int x,
    int z);

/* rev-239 Statics.method1301: route[0] = (x, z), route length 0, and the
 * grid tile with it. The draw position is left where it is -- an exact move
 * owns it. */
void
World_PlayerPathSetHead(
    struct World* world,
    int idx,
    int x,
    int z);

void
World_PlayerPathJumpCollisionAware(
    struct World* world,
    int idx,
    struct CollisionMap* collision,
    bool force_teleport,
    int x,
    int z,
    int step_type);

void
World_NpcPathJump(
    struct World* world,
    int idx,
    bool force_teleport,
    int x,
    int z);

/* Park a mover off the scene: route head 255 (the tile World_ShiftEntities
 * parks a mover the rebuild left behind on), route empty, draw position
 * pinned there, `view_placement.parked` set. Its seq and spot anims are
 * kept; an exact move in flight keeps its cycles and its tiles absolute
 * (view_placement.exact_abs_*), and is not run while parked. What places it
 * again is its next placement, a step back onto the drawn scene, or the swap
 * (App_WorldRebuildShift) from its absolute tile. */
void
World_PlayerPark(
    struct World* world,
    int idx);
void
World_NpcPark(
    struct World* world,
    int idx);

/* Park a mover that is WALKING off the drawn scene: as World_PlayerPark, and
 * its route queue and draw position are kept (with `direction` >= 0 the step
 * that took it off pushed on), so the swap puts it back mid-walk rather than
 * down on its tile; `parked_by_step` set. World_*ParkedStep: a later step of
 * a parked mover, on what was kept. */
void
World_PlayerParkWalking(
    struct World* world,
    int idx,
    int step_type,
    int direction);
void
World_NpcParkWalking(
    struct World* world,
    int idx,
    int step_type,
    int direction);
void
World_PlayerParkedStep(
    struct World* world,
    int idx,
    int step_type,
    int direction);
/* A parked walker's next move by placement (a v5 abs move that is not a
 * jump) to the DRAWN tile x, z, on what was kept, walked as
 * World_PlayerPathJumpCollisionAware walks it in the scene the server
 * addresses (`logical_collision`: that scene's collision map on the move's
 * level once the job has built it, else NULL); a teleport drops it (the swap
 * puts the mover down). */
void
World_PlayerParkedWalkTo(
    struct World* world,
    int idx,
    int x,
    int z,
    int step_type,
    struct CollisionMap* logical_collision);
void
World_NpcParkedStep(
    struct World* world,
    int idx,
    int step_type,
    int direction);

/* The mover is placed on the drawn scene again (its next placement, or a
 * step back onto it): `parked` cleared, and an exact move it kept given back
 * in this scene's tiles. The caller places it. */
void
World_PlayerUnpark(
    struct World* world,
    int idx);
void
World_NpcUnpark(
    struct World* world,
    int idx);

/* An exact move given to a PARKED mover: its tiles absolute, kept for the
 * swap (its cycles are set as for any exact move, its drawn tiles 255). */
void
World_PlayerParkExactMove(
    struct World* world,
    int idx,
    int abs_start_x,
    int abs_start_z,
    int abs_end_x,
    int abs_end_z);
void
World_NpcParkExactMove(
    struct World* world,
    int idx,
    int abs_start_x,
    int abs_start_z,
    int abs_end_x,
    int abs_end_z);

/* The swap's half for effects (World::window_effect_mark): every projectile
 * and map graphic spawned at or before `mark` is despawned; every later one
 * is moved by (dx, dz) tiles with the scene. Returns how many were kept. */
int
World_ShiftEffectsSince(
    struct World* world,
    int dx,
    int dz,
    uint32_t mark);

/* The swap's half of parking: after World_ShiftEntities has moved the scene
 * to the new base, every root mover parked in the window is put on its
 * absolute tile less `base_x`/`base_z` (the new scene's south-west corner),
 * with an exact move it kept, or kept parked when that is off the new scene
 * too. A root mover that walked off the old scene with no window open (its
 * uint8 tile wrapped) is put on its absolute tile the same way. Returns how
 * many were placed. */
int
World_PlaceParked(
    struct World* world,
    int base_x,
    int base_z);

/** Lock an entity's facing onto another (reference faceEntity): the server
 * slot, npc slots as-is and player slots + WORLD_FACING_PLAYER_BASE;
 * WORLD_FACING_ENTITY_NONE clears. Applied every cycle by World_Cycle. */
void
World_PlayerFaceEntity(
    struct World* world,
    int idx,
    int entity_id);

void
World_NpcFaceEntity(
    struct World* world,
    int idx,
    int entity_id);

void
World_PlayerFaceEntityDetailed(
    struct World* world,
    int idx,
    int entity_id,
    int fallback_angle,
    bool instant);

void
World_NpcFaceEntityDetailed(
    struct World* world,
    int idx,
    int entity_id,
    int fallback_angle,
    bool instant);

/** Select the revision-239 facing movement policy and clear any older facing
 * kind. These are used only by the modern generic Face block; classic entity
 * and square masks remain independent. */
void
World_PlayerBeginModernFacing(
    struct World* world,
    int idx,
    int movement_mode);

void
World_NpcBeginModernFacing(
    struct World* world,
    int idx,
    int movement_mode);

/** One-shot face-coord (reference faceSquareX/Z). Coordinates are the raw
 * wire form — absolute half-tiles, (tile << 1) + 1 — because 0,0 is the
 * reference's "none" sentinel and converting to scene tiles first would make
 * scene tile 0 unreachable. Consumed and cleared by the next cycle. */
void
World_PlayerFaceCoord(
    struct World* world,
    int idx,
    int square_x,
    int square_z);

void
World_NpcFaceCoord(
    struct World* world,
    int idx,
    int square_x,
    int square_z);

void
World_PlayerFaceAngle(
    struct World* world,
    int idx,
    int angle,
    bool instant);

void
World_NpcFaceAngle(
    struct World* world,
    int idx,
    int angle,
    bool instant);

void
World_PlayerSetAnimation(
    struct World* world,
    int idx,
    int animation_id,
    int animation_type);

void
World_NpcSetAnimation(
    struct World* world,
    int idx,
    int animation_id,
    int animation_type);

#define WORLD_ANIMATION_TYPE_PRIMARY 0
#define WORLD_ANIMATION_TYPE_SECONDARY 1

/** Queue WorldEventKind_SeqWanted for `seq_id`; nothing for an id < 0, an id
 *  already queued since the last clear, or while seq-want events are off. */
void
World_SeqWant(
    struct World* world,
    int seq_id);

/** Queue WorldEventKind_AnimFrameSound for every frame crossed. */
void
World_SetFrameSoundEvents(
    struct World* world,
    bool on);

/** Queue WorldEventKind_SeqWanted when a track changes seq. Turning it on asks
 *  once for every sequence the entities' tracks hold now (they were set before
 *  anyone could hear of them). */
void
World_SetSeqWantEvents(
    struct World* world,
    bool on);

/* Server-driven primary (transient) animation with reference semantics:
 * same-seq RestartMode RESET zeroes frame/cycle/loop, RESETLOOP zeroes the
 * loop counter; otherwise the new seq applies only when its priority >= the
 * playing seq's. Records preanim_route_length. */
void
World_PlayerSetPrimaryAnimation(
    struct World* world,
    int idx,
    int seq_id,
    int delay);

void
World_NpcSetPrimaryAnimation(
    struct World* world,
    int idx,
    int seq_id,
    int delay);

struct WorldEntityFacet_Animation;
struct WorldEntityFacet_Pathing;

/* Run the priority gate for an action seq that arrived before its priority
 * could be read (WorldEntityFacet_Animation.pending_*), once it can. Called
 * every cycle from World_StepEntityAnimation. */
void
World_ResolvePendingPrimaryAnimation(
    struct World* world,
    struct WorldEntityFacet_Animation* animation,
    struct WorldEntityFacet_Pathing const* pathing,
    int readyanim);

/* Reference EXACTMOVE: scene-local tiles, cycle deltas from now. */
void
World_PlayerSetExactMove(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing);

void
World_PlayerSetExactMoveDetailed(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing,
    bool facing_is_yaw);

void
World_NpcSetExactMove(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing);

void
World_NpcSetExactMoveDetailed(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing,
    bool facing_is_yaw);

/* The graphic an actor wears in wire slot `slot`, or NULL when that slot was
 * never sent (WorldEntityFacet_EntitySpotanims). */
struct WorldEntityFacet_EntitySpotanim const*
World_EntitySpotanimInSlot(
    struct WorldEntityFacet_EntitySpotanims const* spotanims,
    int slot);

/** The scene element of the actor a click on graphic `element_id` is a click
 *  on, or -1: no actor wears it, or it takes no clicks. Walks the actors: for a pick hit, not a frame. */
int
World_EntitySpotanimActorElement(
    struct World* world,
    int element_id);

/* `slot`: the rev-239 graphic slot, as World_NpcSetSpotanim's; `loop`, as
 * its. */
void
World_PlayerSetSpotanim(
    struct World* world,
    int idx,
    int slot,
    int spotanim_id,
    int height,
    int cycle_delay,
    bool loop);

/* Rev-239 tinting block (Actor.method3182): the cycles are deltas from the
 * client cycle the block lands on; the four colour bytes are signed (-1 leaves
 * a channel, a weight not > 0 is no tint). */
void
World_PlayerSetTint(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int hue,
    int saturation,
    int lightness,
    int weight);

/* Rev-241 PLAYER_INFO transparency (flag 0x10000): World_NpcSetTransparency's
 * rules on a player (deob class81 -> class17.method328). */
void
World_PlayerSetTransparency(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int from,
    int to,
    bool use_start);

/* Rev-239 NPC_INFO tinting block (flag 0x100): World_PlayerSetTint's rules on
 * an npc -- the cycles are deltas from the client cycle the block lands on. */
void
World_NpcSetTint(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int hue,
    int saturation,
    int lightness,
    int weight);

/* Rev-241 NPC_INFO transparency: the body fades from `from` to `to` (0 opaque
 * .. 255 gone) between now + the two signed cycle deltas
 * (world/entity_transparency.h). */
void
World_NpcSetTransparency(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int from,
    int to,
    bool use_start);

/* `slot`: the rev-239 graphic slot, the wire's byte (0..255, each its own);
 * a graphic replaces only its own slot's, -1 clears it. `loop`: rev 241's
 * byte -- the graphic replays from its first frame each time its seq ends,
 * until the slot is sent again (Moia's binders' empower glow). */
void
World_NpcSetSpotanim(
    struct World* world,
    int idx,
    int slot,
    int spotanim_id,
    int height,
    int cycle_delay,
    bool loop);

/* Headicon customisation: `custom` false is the type's own icons again. */
void
World_NpcSetHeadiconCustom(
    struct World* world,
    int idx,
    bool custom,
    int const group[WORLD_NPC_HEADICON_SLOTS],
    int const index[WORLD_NPC_HEADICON_SLOTS]);

/* What one BODY_CUSTOM / HEAD_CUSTOM block sent, read (rsprot's
 * RsprotInfoBodyCustom): the arrays are the caller's and are copied, each
 * sized from its count. An array is required when its count is not 0. */
struct WorldNpcOverrideIn
{
    bool models_sent;
    int model_count;
    int const* models;
    int recolour_count;
    int const* recolours;
    int retexture_count;
    int const* retextures;
    bool has_recolour_all;
    int recolour_all;
    bool mirror;
    bool player;
    int body_type;
    int identkit_count;
    int const* identkits;
};

/* Body customisation (deob class86.method2906): the npc draws `in` instead of
 * its type's body, from now; NULL is the block's reset (0x1, method2907), the
 * type's body again. Any count: the row keeps its own copies, sized from them.
 * A new override takes a new serial (the model cache key). Bumps the npc's
 * body_serial for the app's remount. */
void
World_NpcSetBodyCustom(
    struct World* world,
    int idx,
    struct WorldNpcOverrideIn const* in);

/* Chathead customisation (deob Statics.method2952 / method2951): what an
 * IF_SETNPCHEAD_ACTIVE head of this npc draws; NULL is the reset. */
void
World_NpcSetHeadCustom(
    struct World* world,
    int idx,
    struct WorldNpcOverrideIn const* in);

/* The colour / texture an override puts at the type's destination index `i`
 * (deob Statics.method9224: the override's array replaces the type's, index
 * for index over the type's source list): its own where it sent one for `i`,
 * else `type_value`, the type's. `o` may be inactive (the type's). */
/* FREEZE (entity_freeze.h; deob class105.method3557 / method3627): `delay`
 * and `duration` in client cycles, -1 for none (the wire's 65535). Both
 * set: a window from cycle + delay for `duration` cycles, `reset` stopping
 * the sequence as it starts. Either none: every window and the frozen
 * drawing go, and `reset` stops the sequence now. */
void
World_NpcFreeze(
    struct World* world,
    int idx,
    int delay,
    int duration,
    bool reset);

void
World_PlayerFreeze(
    struct World* world,
    int idx,
    int delay,
    int duration,
    bool reset);

/* The tracks an actor is DRAWN with: the live ones, or while a freeze window
 * covers the cycle the snapshot taken as it began (class105.method3528 /
 * Statics.method3603). */
struct WorldEntityFacet_Animation const*
World_EntityDrawnAnimation(
    struct WorldEntityFacet_Animation const* anim,
    struct WorldEntityFreeze const* freeze);

/* Free what a row owns -- its customisations and its freeze windows -- and
 * clear them (a removal snapshot's too). Accepts NULL. */
void
World_NpcOverridesFree(
    struct World* world,
    struct WorldEntity_NPC* npc);

/** The npc's body customisation, an inactive one when it has none. */
struct WorldNpcOverride const*
World_NpcBodyCustom(
    struct World const* world,
    struct WorldEntity_NPC const* npc);

/** The npc's chathead customisation, an inactive one when it has none. */
struct WorldNpcOverride const*
World_NpcHeadCustom(
    struct World const* world,
    struct WorldEntity_NPC const* npc);

int
World_NpcOverrideRecolour(
    struct WorldNpcOverride const* o,
    int i,
    int type_value);

/* The colour every face of an override's body takes (the V4 form's
 * recolour-all), or -1 when it sent none or sent 65535, the reference's -1 as
 * a short (rev-242 deob class454.method10217). */
int
World_NpcOverrideRecolourAll(struct WorldNpcOverride const* o);

/* The colour every face of an npc's body or chathead takes, the override `o`
 * over its type (rev-242 deob class454.method10217: the override's
 * recolour-all when it sent one -- 65535 there is none, and its per-colour
 * list applies -- else the type's, npc config opcode 42). -1: none, the
 * per-colour list applies. */
int
World_NpcRecolourAll(
    struct WorldNpcOverride const* o,
    int type_recolour_all);

/* The key a built npc body is cached under (deob Statics.method9204: the type
 * id, and an override's serial above it): the type's own body is `npc_id`, a
 * customised one is distinct per override, so a cached body never answers for
 * an override it was not built from. */
int64_t
World_NpcBodyModelKey(
    int npc_id,
    struct WorldNpcOverride const* o);

int
World_NpcOverrideRetexture(
    struct WorldNpcOverride const* o,
    int i,
    int type_value);

/* CHANGE_TYPE (transmog): caller passes the new size + anim set (the dat1
 * left/right crossing is done in the type conversion, not here). */
void
World_NpcSetType(
    struct World* world,
    int idx,
    int npc_id,
    int size,
    struct WorldEntityFacet_IdleAnimations const* idle);

void
World_PlayerSetAppearance(
    struct World* world,
    int idx,
    int const slots[12],
    int const identkit[12],
    int const colors[5],
    struct WorldEntityFacet_IdleAnimations const* idle,
    char const* name,
    int combat_level,
    int gender);

void
World_PlayerAddHitmark(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health);

void
World_PlayerAddHitmarkTimed(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health,
    int delay,
    int slot_limit,
    int duration,
    int slot_policy);

void
World_NpcAddHitmark(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health);

void
World_NpcAddHitmarkTimed(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health,
    int delay,
    int slot_limit,
    int duration,
    int slot_policy);

/** Record a HEADBAR block. `bar` is the wire block already resolved against
 *  its healthbar type -- see struct WorldEntity_Headbar. */
void
World_PlayerSetHealthbar(
    struct World* world,
    int idx,
    struct WorldEntity_Headbar bar);

void
World_NpcSetHealthbar(
    struct World* world,
    int idx,
    struct WorldEntity_Headbar bar);

void
World_PlayerClearHealthbar(struct World* world, int idx);

void
World_NpcClearHealthbar(struct World* world, int idx);

/** Set an entity's overhead chat text (reference chatMessage/Colour/Effect,
 * chatTimer reset to 150). colour/effect select the render style; pass 0/0 for
 * plain forced-chat "say" lines. A NULL or empty message clears the overhead. */
void
World_PlayerSetChat(
    struct World* world,
    int idx,
    char const* message,
    int colour,
    int effect);

/** After World_PlayerSetChat: the line is in a pattern of `length` colours, 1
 *  to WORLD_ENTITY_CHAT_PATTERN_MAX of the client's table. */
void
World_PlayerSetChatPattern(
    struct World* world,
    int idx,
    uint8_t const* pattern,
    int length);

void
World_NpcSetChat(
    struct World* world,
    int idx,
    char const* message,
    int colour,
    int effect);

/** A player's name, "" until its appearance names it. */
char const*
World_PlayerName(
    struct World const* world,
    struct WorldEntity_Player const* player);

/** Set it (NULL or "" clears it); kept to 31 bytes, as the name field was. */
void
World_PlayerSetName(
    struct World* world,
    struct WorldEntity_Player* player,
    char const* name);

/** Name decoration `i` (0 before the name, 1 after it, 2 after the level),
 *  "" when none. */
char const*
World_PlayerNameExtra(
    struct World const* world,
    struct WorldEntity_Player const* player,
    int i);

/** Set decoration `i` (NULL or "" clears it); kept to 63 bytes. */
void
World_PlayerSetNameExtra(
    struct World* world,
    struct WorldEntity_Player* player,
    int i,
    char const* text);

/** Label `npc` with its type's name and options. The name is kept when the
 *  server renamed the npc (WORLD_NPC_OVERRIDE_NAME). */
void
World_NpcSetTypeLabels(
    struct World* world,
    struct WorldEntity_NPC* npc,
    char const* name,
    char const* const actions[5]);

/** The server's NAME_CHANGE: the npc's name, over its type's. */
void
World_NpcSetName(
    struct World* world,
    struct WorldEntity_NPC* npc,
    char const* name);

/** The overhead line `chat` shows, "" when none (the bytes behind its
 *  handle; valid until the line changes or ends). */
char const*
World_ChatText(
    struct World const* world,
    struct WorldEntityFacet_Chat const* chat);

/** Drop an overhead line now: its text goes back to the store. */
void
World_ChatClear(
    struct World* world,
    struct WorldEntityFacet_Chat* chat);

/* ---- zone-packet world mutations ---- */

/**
 * Ground item stack add: takes ownership of an already-created scene element.
 * Returns the pool index or -1.
 *
 * This ALWAYS allocates. "One stack per (tile, obj) pair" is the caller's
 * rule, not this one's -- App_WorldObjStackAdd asks World_ObjStackFind first
 * and refreshes the count on a hit, because it also has a scene element and a
 * model to keep rather than rebuild. Call this twice with the same obj on the
 * same tile and the tile is two deep, which is what the CS2 ground-item
 * opcodes will then report.
 */
int
World_ObjStackAdd(
    struct World* world,
    int element_id,
    int scene_x,
    int scene_z,
    int level,
    int obj_id,
    int count,
    char const* name,
    char const actions[5][32]);

/**
 * OBJ_ADD's ownership half, applied to a stack the add just created.
 *
 * Separate from the add because only the zone packet carries it: a hotkey
 * spawn, a plugin's pile and every pre-ownership revision leave the stack on
 * World_ObjStackAdd's "the server never said" defaults. The two clocks are
 * DEADLINES in client-clock units, or -1; see entity_objstack.h.
 */
void
World_ObjStackSetOwnership(
    struct World* world,
    int idx,
    int public_clock,
    int despawn_clock,
    int owner,
    int never_becomes_public);

/** Set which of the five ground ops stay on the menu. */
void
World_ObjStackSetEnabledOps(
    struct World* world,
    int idx,
    int enabled_ops);

/** The first stack on the tile with this id and count, or -1 (deob
 *  Statics.method4117 / method1031's match). */
int
World_ObjStackFindExact(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int obj_id,
    int count);

/** Find a stack by tile + obj id (obj_id -1 = any). Returns pool idx or -1. */
int
World_ObjStackFind(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int obj_id);

/**
 * How many stacks are piled on a tile, and the `index`-th of them.
 *
 * The count is the TOTAL on the tile and is returned whether or not `index`
 * named one of them -- the CS2 ground-item opcodes ask "how many" and "which"
 * with the same call, and a walk that stopped at the match would answer the
 * first question with the second one's answer. `*out_stack` is written only
 * when `index` is in range, and left alone otherwise.
 *
 * Order is pool order, which is the order the stacks were added: the reference
 * piles a tile's objs in arrival order and its opcodes index into that.
 */
int
World_ObjStackCountAt(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int index,
    struct WorldEntity_ObjStack const** out_stack);

/** Pool walk by scene element id (the world pick classifier's entry point). */
struct WorldEntity_ObjStack*
World_ObjStackGetByElementId(
    struct World* world,
    int element_id);

/** Remove a stack (emits EntityRemoved for its element). */
void
World_ObjStackDel(
    struct World* world,
    int idx);

/** Update a stack's count in place (same obj -> same model). */
void
World_ObjStackSetCount(
    struct World* world,
    int idx,
    int count);

/** Give a stack that was added without a scene element (its model was not
 * resident; app/app_tasks_ground.c) its element, once. */
void
World_ObjStackSetElement(
    struct World* world,
    int idx,
    int element_id);

/** The stack's name and menu, for one whose objtype was not decoded when it
 * was added; overwrites what the add recorded. */
void
World_ObjStackSetMenu(
    struct World* world,
    int idx,
    char const* name,
    char const actions[5][32]);

/** Map a loc shape (0-22) to its layer (0=WALL, 1=WALL_DECOR, 2=GROUND,
 * 3=GROUND_DECOR), matching Client-TS LOC_SHAPE_TO_LAYER. Returns -1 for an
 * out-of-range shape. */
int
World_LocShapeToLayer(int shape);

/** Find a scenery entity by tile and loc layer. `loc_shape` is the zone
 * packet's shape (info >> 2); its layer is matched so a door (WALL) never
 * mutates a centrepiece/floor-decor sharing the tile. Pass loc_shape < 0 to
 * match the first loc on the tile regardless of layer. Returns the scenery pool
 * index or -1. */
int
World_SceneryFindAt(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape);

/**
 * Find a scenery entity by tile and LOC ID, whatever layer it sits on.
 *
 * The identity a cache script names: `LOC_FIND` (6803) asks "is loc type N
 * still on this tile", because the scripted overlays and highlights it puts
 * there are per loc type. `World_SceneryFindAt` keys on the layer instead,
 * which is the right key for a zone mutation and the wrong one here -- two
 * fishing spots on adjacent tiles share a layer and differ only by id.
 *
 * Returns NULL when the tile is outside the scene or holds no such loc.
 */
struct WorldEntity_Scenery*
World_SceneryFindByLocId(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_id);

/** World_SceneryFindAt's next answer after pool index `after` (-1: the
 *  first), in pool order: every entity of the tile and layer, one call each
 *  (an L-shaped wall registers two). The pool must not change between the
 *  calls of one walk. Returns the scenery pool index or -1. */
int
World_SceneryFindAtAfter(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape,
    int after);

/** Make World_SceneryFindAt's index exact now (THE SCENERY BY TILE), so the
 *  first lookup after does not build it: a staged World before its swap. */
void
World_SceneryTilesPrepare(struct World* world);

/** The record with sequence number `seq` (0 = the first ever written), or
 *  NULL once it has been overwritten. Records [head - MAX, head) are held;
 *  `seq` must be < World::scenery_journal_head. */
struct World_SceneryJournalEntry const*
World_SceneryJournalAt(
    struct World const* world,
    uint64_t seq);
/** LOC_DEL: remove the scenery entity + its scene element (event emitted). */
void
World_SceneryRemove(
    struct World* world,
    int idx);

/** REBUILD_NORMAL relocation (Client-TS rebuild handler): the scene base
 * moved by (dx, dz) tiles; shift every player/npc/objstack's scene-local
 * coords by the negation (routes, grid, fine draw positions, exact-move).
 * Entities landing outside the scene are parked on tile 255 — still tracked
 * (the server addresses info lists by position) but skipped by the painter
 * bounds checks until the server removes them. Loc-change records shift and
 * are dropped when out of the scene window. */
void
World_ShiftEntities(
    struct World* world,
    int dx,
    int dz);

/** Record a temporary loc change (Client-TS locChanges.push). One record per
 * (level, layer, x, z): a change to a key that has one updates its new_*,
 * timing and menu and keeps its old_* (the loc before the key's first change).
 * old_* may be -1 when unknown; end_time of -1 means "permanent until replaced".
 * end_time >= 0 marks a LOC_MERGE's hide (app/app_tasks_locs.c times it): not
 * permanent, so a rebuild drops the key (World_LocChangesTakeStanding). */
void
World_LocChangePush(
    struct World* world,
    int level,
    int layer,
    int x,
    int z,
    int old_type,
    int old_angle,
    int old_shape,
    int new_type,
    int new_angle,
    int new_shape,
    int start_time,
    int end_time);

/** `World_LocChangePush` carrying the placement's own menu: the op mask and
 * replacement labels a LOC_ADD_CHANGE_V2 placed the loc with. The plain push
 * is this with every op shown and no labels. */
void
World_LocChangePushOps(
    struct World* world,
    int level,
    int layer,
    int x,
    int z,
    int old_type,
    int old_angle,
    int old_shape,
    int new_type,
    int new_angle,
    int new_shape,
    int start_time,
    int end_time,
    int op_flags,
    const char ops[5][32]);

/**
 * After a rebuild: what each changed tile must be put back to, and the list
 * emptied. Deob client.method2278, run when the rebuilt scene is swapped in:
 * a pending spawn that is permanent (field668 == -1) gets startTime 0 so the
 * next pass places it again, and its old loc is re-read from the NEW scene;
 * any other is unlinked.
 *
 * The rebuild built the scene from the map, so every runtime loc is gone, and
 * the server does not resend a zone that stayed in view (RSProx 4392: the CoX
 * herb patch's growth stages are sent once; the recorder walks east, the scene
 * rebuilds, and nothing re-sends the plant).
 *
 * Our list appends a record per applied change, so a key (level, layer, x, z)
 * may hold several. Per key the LATEST record says what stands; one written
 * by a countdown (end_time >= 0) is dropped with the rest of the key, as the
 * deob unlinks it. Out: one entry per surviving key, its new_* and ops from
 * the latest record and its old_* from the oldest (the map's loc), skipping a
 * key whose latest loc IS the map's. Re-placing an entry pushes a fresh record
 * whose old loc is read from the new scene. Returns the count; asserts `max`
 * holds them (a key per record at most, so WORLD_LOC_CHANGE_MAX always does).
 */
int
World_LocChangesTakeStanding(
    struct World* world,
    struct World_LocChange* out,
    int max);

/** Clear every temporary loc-change record (scene rebuild). */
void
World_LocChangesClear(struct World* world);

/** Despawn every projectile + spotanim (reference mapBuild clears both when
 * the new scene lands; their trajectories are scene-local). Emits
 * EntityRemoved events for their elements. */
void
World_ClearProjectilesAndSpotanims(struct World* world);

int
World_EventsCount(struct World* world);

const struct World_Event*
World_EventsPeek(
    struct World* world,
    int i);

void
World_EventsClear(struct World* world);

void
World_Cycle(
    struct World* world,
    int cycles_elapsed);

/**
 * A deck's map graphics, `cycles_elapsed` cycles on: all of a deck's World that
 * runs by itself (deob Statics.method1449 steps each view's list, field1407;
 * World_Cycle does the root's). `plane` is the view's own (Worldview.level): one
 * on another plane is taken out, as there.
 */
void
World_CycleDeckGraphics(
    struct World* world,
    int plane,
    int cycles_elapsed);

/**
 * Move every actor along its route by `cycles` worth of travel, where one
 * cycle is 20ms of client time -- rev-239 client.method1894/method3611.
 *
 * Call once per rendered FRAME with the real elapsed time, fractional:
 * `(now_ms - last_frame_ms) / 20.0f`. World_Cycle only picks facings and
 * animations; this is what actually moves anything, and keeping it off the
 * 20ms grid is what stops a walk quantising into a lurch.
 */
/**
 * Tell the world which era it is drawing (src/features). Not owned; the table
 * must outlive the world. NULL restores the classic defaults.
 */
void
World_SetFeatures(
    struct World* world,
    struct ToriRS_FeatureTable const* features);

/** enum ToriRS_MoverModel for this world; classic when no table is set. */
int
World_MoverModel(struct World const* world);

/** enum ToriRS_ProjectileModel of the world's era; classic with no table. */
int
World_ProjectileModel(struct World const* world);

void
World_MoversAdvance(
    struct World* world,
    float cycles);

/* Shared with world_cycle.c */
void
World_EmitEvent(
    struct World* world,
    enum WorldEventKind kind,
    int element_id);

/* Queue one event as given; World_EmitEvent is this for an element kind. */
void
World_EventPush(
    struct World* world,
    struct World_Event event);

void
World_ProjectileSetTarget(
    struct World* world,
    struct WorldEntity_Projectile* p,
    int cycle);

void
World_ProjectileMove(
    struct WorldEntity_Projectile* p,
    int delta);

/** The height its flight ends at. */
int
World_ProjectileTargetY(
    struct World const* world,
    struct WorldEntity_Projectile const* p);

/** An end of a projectile, looked up. */
struct World_ProjectileEnd
{
    /** Fine units of the root. */
    int x;
    int z;
    /** Aboard: its height is measured at the hull (x, z, root plane). */
    bool over_hull;
    int hull_x;
    int hull_z;
    int hull_level;
};

/** The deck tile where it is now; false when no live deck holds it. */
bool
World_ProjectileDeckEnd(
    struct World const* world,
    struct WorldEntity_ProjectileDeckTile const* tile,
    struct World_ProjectileEnd* out);

/** Aim `p` at `end`. */
void
World_ProjectileTakeTarget(
    struct WorldEntity_Projectile* p,
    struct World_ProjectileEnd const* end);

/** Launch `p` from `end`: the start's place, and its height over the ground
 *  there. */
void
World_ProjectileTakeSource(
    struct World const* world,
    struct WorldEntity_Projectile* p,
    struct World_ProjectileEnd const* end);

/* ---- a few zones built again ---------------------------------------------- */

/* Scenery slots (scene elements, by index): 1, it is one of them. */
struct World_PatchSet
{
    uint8_t const* has;
    int count;
};

/**
 * A window round an edit was built again (`from`), inside `to`'s: the zones marked in
 * `zones` (8 x 8 tiles; x + z * `from`'s zones a side) become `from`'s in `to` --
 * heights, settings, collision, the map's tiles and icons, area sounds, which element
 * is which tile's ground. The scenery `gone` leaves `to` and the scenery `come` of
 * `from` takes its place. No element is freed: both builds' are the scene's.
 */
void
World_Patch(
    struct World* to,
    struct World* from,
    uint8_t const* zones,
    struct World_PatchSet gone,
    struct World_PatchSet come);

#endif
