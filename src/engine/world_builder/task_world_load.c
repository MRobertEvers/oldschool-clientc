#include "telemetry/telemetry.h"
#include "task_world_load.h"

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_builder.h"
#include "net/rev/revpacket.h"
#include "world/world.h"

#include "asyncio.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

#define WORLD_LOAD_MAX_CHUNKS 64

/* Sorted dynamic int set (uniqueness for referenced asset ids). The sets live
 * across awaits and die with the task, so they grow in the task's own arena
 * (`mem`, set at creation). */
struct WorldLoadIdSet
{
    struct ToriMem_Group* mem;
    int* items;
    int count;
    int cap;
};

static void
idset_free(struct WorldLoadIdSet* s)
{
    ToriMem_Free(s->mem, s->items);
    s->items = NULL;
    s->count = 0;
    s->cap = 0;
}

static void
idset_add(
    struct WorldLoadIdSet* s,
    int v)
{
    int lo = 0;
    int hi = s->count;
    while( lo < hi )
    {
        int mid = (lo + hi) / 2;
        if( s->items[mid] < v )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo < s->count && s->items[lo] == v )
        return;

    if( s->count == s->cap )
    {
        s->cap = s->cap ? s->cap * 2 : 64;
        assert(s->mem);
        s->items = ToriMem_Realloc(s->mem, s->items, (size_t)s->cap * sizeof(int));
    }
    memmove(&s->items[lo + 1], &s->items[lo], (size_t)(s->count - lo) * sizeof(int));
    s->items[lo] = v;
    s->count++;
}

/* One fan-out's keys and how each attempt ended, for a gather that reports
 * what was not resident (CreateTask_WorldGatherFor). In the task's arena,
 * sized at the ask and never moved: the table writes each outcome when its
 * attempt ends. */
struct WorldLoadAsked
{
    int count;
    struct AssetKey* keys;
    enum AssetOutcome* outcomes;
};

/* The most fan-outs one wait joins (the squares' names: underlays, flotypes,
 * locs). */
#define WORLD_LOAD_ASKED_MAX 4

struct Task_WorldLoad
{
    struct ToriRS_Task task;
    struct pt pt;

    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    /*
     * Where this task puts work it wants done ALONGSIDE it rather than inside
     * it -- every load below. It is the queue this task is itself on; a
     * sibling is a task, not a subtask, which is the whole point: the runner
     * can have several of them in flight at once, and their reads go out
     * together instead of nose to tail.
     */
    struct ToriRS_TaskQueue* queue;
    int chunks_xz[WORLD_LOAD_MAX_CHUNKS * 2];
    int chunk_count;
    /* >= 0: RebuildCenterzone(zone, scene_size). < 0: RebuildChunklist. */
    int zone_center_x;
    int zone_center_z;
    /* Scene side in tiles for the centerzone/instance rebuilds (104 = the
     * classic root scene; a boat view's own 8..104). The chunklist path
     * derives its own size and ignores this. */
    int scene_size;
    /* Non-zero `have_zones`: RebuildInstance from `zones` instead. Copied rather
     * than borrowed because the packet that carried them frees on task teardown,
     * and this task outlives the parse. */
    int have_zones;
    int32_t zones[PKT_MAP_REBUILD_ZONES];

    /* Invoked once at the synchronous tail (see CreateTask_WorldLoad). */
    void (*on_done)(void*);
    void* on_done_ud;

    /* CreateTask_WorldGather: stop after the assets, before the build. The
     * report (may be NULL) is written once, as the gather ends. */
    int gather_only;
    struct WorldLoadGatherReport* report;
    /* CreateTask_WorldGatherFor: what the owner is told besides (NULL: the
     * game thread's gather, every ask an Assets_Await). */
    struct WorldLoadGatherOut* out;
    struct WorldLoadAsked asked[WORLD_LOAD_ASKED_MAX];
    int asked_count;
    /* The keys whose attempts ended NOT_RESIDENT, and FAILED, each once
     * (task arena). */
    struct AssetKey* not_resident;
    int not_resident_count;
    int not_resident_cap;
    struct AssetKey* failed;
    int failed_count;
    int failed_cap;

    struct WorldLoadIdSet underlays;
    struct WorldLoadIdSet overlays;
    struct WorldLoadIdSet textures;
    struct WorldLoadIdSet locs;
    struct WorldLoadIdSet models;
    struct WorldLoadIdSet seqs;

    /* Protothread loop cursors (locals do not survive yields). */
    int c;
    int i;
    int pass;
    int added;
    /*
     * Records asked of the assets table and not yet ended. Every stage asks
     * for its records against this and then waits on it (TASK_AWAIT_ASSETS),
     * so a stage ends when their loads END -- a load that ends on a record
     * the cache cannot serve counts the same as one that landed. The wait this replaced was on
     * RESIDENCY with a 600-pass budget, and a single unservable id spent the
     * whole budget, two passes a frame: six seconds per rebuild on a local
     * disk, with nothing on the wire.
     */
    int pending;

    /* When the wait for a live reload's new map table gives up. */

    /* TORIRS_REBUILD_TIMING=1: when the task first ran, when its assets were
     * all resident, and how many times the runner resumed it in between --
     * the three numbers that say whether a slow load was the wire, the decode
     * or the rebuild. */
    double t_start_ms;
    double t_assets_ms;
    int resumes;
};

/*
 * Ask the assets table for every id in `ids` as a `kind` record (with
 * `variant`, the config table for ASSET_KIND_CONFIG), counted on
 * `self->pending`, which is what the stage then waits on. The table skips one
 * that is resident and keeps one load in flight for one that is not, so every
 * record of a stage is on the wire at once, and a record another task is
 * already loading is not read twice.
 */
/* A fan-out of `count` keys whose outcomes this gather reads after the wait
 * (CreateTask_WorldGatherFor). */
static struct WorldLoadAsked*
world_load_asked_new(
    struct Task_WorldLoad* self,
    int count)
{
    struct WorldLoadAsked* asked;
    struct ToriMem_Group* mem = ToriRS_TaskMem(&self->task);

    assert(self->out);
    assert(self->asked_count < WORLD_LOAD_ASKED_MAX);
    asked = &self->asked[self->asked_count++];
    asked->count = count;
    asked->keys = ToriMem_Alloc(mem, (size_t)(count > 0 ? count : 1) * sizeof(*asked->keys));
    asked->outcomes = ToriMem_Alloc(mem, (size_t)(count > 0 ? count : 1) * sizeof(*asked->outcomes));
    assert(asked->keys);
    assert(asked->outcomes);
    return asked;
}

/* Ask for `key`, counted on the stage's wait: with its outcome kept in
 * `asked` at `at` when the gather reports, as Assets_Await otherwise. */
static void
world_load_await(
    struct Task_WorldLoad* self,
    struct WorldLoadAsked* asked,
    int at,
    struct AssetKey key)
{
    /* null-sentinel: nothing asked: await the key alone */
    if( !asked )
    {
        (void)Assets_Await(self->provider->assets, key, &self->pending);
        return;
    }
    assert(at >= 0);
    assert(at < asked->count);
    asked->keys[at] = key;
    (void)Assets_AwaitOutcome(self->provider->assets, key, &self->pending, &asked->outcomes[at]);
}

static void
world_load_ask(
    struct Task_WorldLoad* self,
    struct WorldLoadIdSet const* ids,
    enum AssetKind kind,
    int variant)
{
    struct WorldLoadAsked* asked;

    assert(self);
    assert(ids);
    asked = self->out ? world_load_asked_new(self, ids->count) : NULL;
    for( int i = 0; i < ids->count; i++ )
        world_load_await(self, asked, i, AssetKey_Make(kind, ids->items[i], variant));
}

/* A fan-out's arrays back to the task's arena (its outcomes no longer
 * written: its wait ended, or its joins were forgotten). */
static void
world_load_asked_free(
    struct Task_WorldLoad* self,
    struct WorldLoadAsked* asked)
{
    struct ToriMem_Group* mem = ToriRS_TaskMem(&self->task);

    ToriMem_Free(mem, asked->keys);
    ToriMem_Free(mem, asked->outcomes);
    memset(asked, 0, sizeof(*asked));
}

/* `key` into a list of keys, once. */
static void
world_load_note_key(
    struct Task_WorldLoad* self,
    struct AssetKey** list,
    int* count,
    int* cap,
    struct AssetKey key)
{
    for( int k = 0; k < *count; k++ )
        if( (*list)[k].kind == key.kind && (*list)[k].id == key.id && (*list)[k].variant == key.variant )
            return;
    if( *count == *cap )
    {
        *cap = *cap ? *cap * 2 : 64;
        *list = ToriMem_Realloc(ToriRS_TaskMem(&self->task), *list, (size_t)*cap * sizeof(**list));
        assert(*list);
    }
    (*list)[(*count)++] = key;
}

/* After a wait: the keys of its fan-outs whose attempts ended NOT_RESIDENT,
 * or FAILED, each noted once; the fan-outs are done with. */
static void
world_load_note_outcomes(struct Task_WorldLoad* self)
{
    if( !self->out )
        return;
    assert(self->pending == 0);
    for( int a = 0; a < self->asked_count; a++ )
    {
        struct WorldLoadAsked const* asked = &self->asked[a];

        for( int i = 0; i < asked->count; i++ )
        {
            if( asked->outcomes[i] == ASSET_OUTCOME_NOT_RESIDENT )
                world_load_note_key(self, &self->not_resident, &self->not_resident_count, &self->not_resident_cap,
                    asked->keys[i]);
            else if( asked->outcomes[i] == ASSET_OUTCOME_FAILED )
                world_load_note_key(self, &self->failed, &self->failed_count, &self->failed_cap, asked->keys[i]);
        }
    }
    for( int a = 0; a < self->asked_count; a++ )
        world_load_asked_free(self, &self->asked[a]);
    self->asked_count = 0;
}

/* Has the gather's maps fan-out (the first of its first wait) found square
 * `c`'s terrain not resident? */
static int
world_load_square_not_resident(
    struct Task_WorldLoad const* self,
    int c)
{
    if( !self->out )
        return 0;
    assert(self->asked_count >= 1);
    return self->asked[0].outcomes[c * 2] == ASSET_OUTCOME_NOT_RESIDENT;
}

/* Textures are loaded here (the game thread's gather), or listed for an owner
 * whose build is told them (CreateTask_WorldGatherFor, textures_listed). */
static int
world_load_textures_listed(struct Task_WorldLoad const* self)
{
    return self->out && self->out->textures_listed;
}

/* `ids` copied to the owner's (ToriMem_Assets). */
static int*
world_load_ids_out(
    int const* ids,
    int count)
{
    int* copy = ToriMem_Alloc(ToriMem_Assets(), (size_t)(count > 0 ? count : 1) * sizeof(int));

    assert(copy);
    if( count > 0 )
        memcpy(copy, ids, (size_t)count * sizeof(int));
    return copy;
}

/* The gather has ended: what the owner is told. */
static void
world_load_write_out(struct Task_WorldLoad* self)
{
    struct WorldLoadGatherOut* out = self->out;

    assert(out);
    assert(!out->done);
    out->not_resident = ToriMem_Alloc(
        ToriMem_Assets(), (size_t)(self->not_resident_count > 0 ? self->not_resident_count : 1) * sizeof(struct AssetKey));
    assert(out->not_resident);
    if( self->not_resident_count > 0 )
        memcpy(out->not_resident, self->not_resident, (size_t)self->not_resident_count * sizeof(struct AssetKey));
    out->not_resident_count = self->not_resident_count;
    out->failed = ToriMem_Alloc(
        ToriMem_Assets(), (size_t)(self->failed_count > 0 ? self->failed_count : 1) * sizeof(struct AssetKey));
    assert(out->failed);
    if( self->failed_count > 0 )
        memcpy(out->failed, self->failed, (size_t)self->failed_count * sizeof(struct AssetKey));
    out->failed_count = self->failed_count;
    out->textures = world_load_ids_out(self->textures.items, self->textures.count);
    out->texture_count = self->textures.count;
    out->seqs = world_load_ids_out(self->seqs.items, self->seqs.count);
    out->seq_count = self->seqs.count;
    out->models = world_load_ids_out(self->models.items, self->models.count);
    out->model_count = self->models.count;
    out->locs = world_load_ids_out(self->locs.items, self->locs.count);
    out->loc_count = self->locs.count;
    out->done = 1;
}

void
WorldLoadGatherOut_Reset(struct WorldLoadGatherOut* out)
{
    assert(out);
    ToriMem_Free(ToriMem_Assets(), out->not_resident);
    ToriMem_Free(ToriMem_Assets(), out->failed);
    ToriMem_Free(ToriMem_Assets(), out->textures);
    ToriMem_Free(ToriMem_Assets(), out->seqs);
    ToriMem_Free(ToriMem_Assets(), out->models);
    ToriMem_Free(ToriMem_Assets(), out->locs);
    {
        int const textures_listed = out->textures_listed;
        int const models_listed = out->models_listed;

        memset(out, 0, sizeof(*out));
        out->textures_listed = textures_listed;
        out->models_listed = models_listed;
    }
}

#define PT_WORLD_LOAD_WAIT() TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending)

/*
 * Pull every varbit/varp morph target into `locs`.
 *
 * world_builder_resolve_loc swaps a loc config for transforms[VarPManager_GetVarbit(...)] at
 * rebuild time, but the map only names the *base* ids. Against the lazy CacheProvider the
 * resolved id is then absent, resolve returns NULL, and the whole loc is dropped from the scene
 * (its models would be missing too). v1 avoided this by converting the entire cache up front;
 * here we preload the closure instead.
 *
 * The scan runs off a snapshot: idset_add inserts in sorted position, so appending while walking
 * the live array by index would shift entries under the cursor. Returns how many ids are new, so
 * the caller can iterate until the closure is complete (transform targets may themselves morph).
 */
static int
world_load_collect_loc_transforms(
    struct CacheProvider* provider,
    struct WorldLoadIdSet* locs)
{
    int* snapshot;
    int snapshot_count = locs->count;
    int before = locs->count;

    if( snapshot_count <= 0 )
        return 0;

    snapshot = ToriMem_Alloc(locs->mem, (size_t)snapshot_count * sizeof(int));
    memcpy(snapshot, locs->items, (size_t)snapshot_count * sizeof(int));

    for( int i = 0; i < snapshot_count; i++ )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(provider, snapshot[i]);
        if( !loc || loc->transform_count <= 0 || !loc->transforms )
            continue;

        /* -1 is a legal entry meaning "nothing here in this state" — not an id. */
        for( int ti = 0; ti < loc->transform_count; ti++ )
            if( loc->transforms[ti] >= 0 )
                idset_add(locs, loc->transforms[ti]);
    }

    ToriMem_Free(locs->mem, snapshot);
    return locs->count - before;
}

static void
world_load_collect_table_models(
    struct ToriRS_LocationModels const* table,
    struct WorldLoadIdSet* models)
{
    assert(table);

    if( !table->shapes )
    {
        int count = table->lengths ? table->lengths[0] : 0;
        for( int j = 0; j < count && table->models && table->models[0]; j++ )
            idset_add(models, table->models[0][j]);
        return;
    }

    for( int i = 0; i < table->count; i++ )
    {
        int count = table->lengths ? table->lengths[i] : 0;
        for( int j = 0; j < count && table->models && table->models[i]; j++ )
            idset_add(models, table->models[i][j]);
    }
}

/* The models the build will ask for: the table its low-memory rule picks
 * (ToriRS_LocationModelTable, as scenery_build_loc_model picks it). A gather
 * with no builder (CreateTask_WorldGatherFor) does not know the rule, so it
 * takes both tables. */
static void
world_load_collect_loc_models(
    struct Task_WorldLoad const* self,
    struct ToriRS_Location* loc,
    struct WorldLoadIdSet* models)
{
    struct ToriRS_LocationModels table;

    assert(loc);
    if( self->builder )
    {
        table = ToriRS_LocationModelTable(loc, self->builder->lowmem.loc_low_detail_models);
        world_load_collect_table_models(&table, models);
        return;
    }
    table = ToriRS_LocationModelTable(loc, 0);
    world_load_collect_table_models(&table, models);
    if( loc->low_detail.count > 0 )
        world_load_collect_table_models(&loc->low_detail, models);
}

static void
world_load_scan_chunk_refs(struct Task_WorldLoad* self)
{
    for( int c = 0; c < self->chunk_count; c++ )
    {
        int map_id = CacheProvider_MapId(self->chunks_xz[c * 2], self->chunks_xz[c * 2 + 1]);
        struct ToriRS_MapTerrain* terrain = CacheProvider_MapTerrainGet(self->provider, map_id);
        struct ToriRS_MapLocs* map_locs = CacheProvider_MapSceneryGet(self->provider, map_id);

        if( terrain )
        {
            /* The stored tiles only: an absent one names no id. */
            for( int level = 0; level < TORIRS_MAP_TERRAIN_LEVELS; level++ )
            {
                const struct ToriRS_MapTerrainLevel* stored = terrain->levels[level];
                if( !stored )
                    continue;
                for( int i = 0; i < stored->tile_count; i++ )
                {
                    const struct ToriRS_MapTile* t = &stored->tiles[i];
                    if( t->underlay_id > 0 )
                        idset_add(&self->underlays, t->underlay_id - 1);
                    if( t->overlay_id > 0 )
                        idset_add(&self->overlays, t->overlay_id - 1);
                }
            }
        }

        if( map_locs )
        {
            for( int i = 0; i < map_locs->locs_count; i++ )
                idset_add(&self->locs, map_locs->locs[i].loc_id);
        }
    }
}

/* TORIRS_REBUILD_TIMING's line for one load, printed once its build has
 * returned: `rebuild` is everything since the assets landed. */
static void
world_load_report_timing(
    double t_start_ms,
    double t_assets_ms,
    int resumes,
    int chunk_count,
    int locs,
    int models,
    int textures,
    int seqs)
{
    double const t_end = WorldBuilder_TimingNowMs();
    TORI_TELEM_LINE(REBUILD_TIMING, "world_load_timing: total=%.1fms assets=%.1fms rebuild=%.1fms resumes=%d "
        "chunks=%d locs=%d models=%d textures=%d seqs=%d\n",
        t_end - t_start_ms,
        t_assets_ms - t_start_ms,
        t_end - t_assets_ms,
        resumes,
        chunk_count,
        locs,
        models,
        textures,
        seqs);
}

static int
Task_WorldLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_WorldLoad* self = (struct Task_WorldLoad*)task_base;
    struct CacheProvider* p = self->provider;

    /* Every read this task wants is a sibling's, so its own slot goes unused;
     * `io` is asked only whether the slice is over (PT_TASK_YIELD_BEFORE). */
    (void)io;

    /* Before PT_BEGIN, so it counts every resume rather than the first. */
    self->resumes++;
    if( WorldBuilder_TimingOn() && self->t_start_ms == 0.0 )
        self->t_start_ms = WorldBuilder_TimingNowMs();

    PT_BEGIN(&self->pt);

    /*
     * A live reload sends CACHE_INVALIDATE and the REBUILD together, and the
     * new map table comes over JS5 behind them. A square the reload ADDED is
     * in no table this client has yet, so loading now reads it as absent and
     * nothing loads it again.
     *
     * Parked on the re-prime's trigger, which the invalidation primed and the
     * link fires when the table lands -- or when the link dies, which ends
     * the re-prime too (CacheProvider_ArchiveReprimeTick). Not a poll, and no
     * deadline: a link that is alive and never answers is a hang upstream,
     * and the chain says so.
     */
    while( ToriRS_Trigger_Primed(CacheProvider_MapsReprime(p)) )
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_ASSET, CacheProvider_MapsReprime(p));

    /*
     * 0. Reclaim before preloading, not after.
     *
     * Everything below adds to the derived caches, and by the time the build
     * runs they also hold the *previous* scene's models and sprites — which is
     * how a session that walks across a few map squares ends up holding every
     * model it has ever seen. This is the one point where dropping them is
     * safe: the last build has finished consuming its preload, and this one has
     * not started. Client-TS reclaims at the same point (Client.mapBuild calls
     * clearCaches before building, and clears LocType.mc1 again after).
     */
    CacheProvider_TrimDerivedCaches(p);

    /*
     * 1. Map terrain + scenery per chunk, ALL AT ONCE.
     *
     * A square's terrain and its scenery are the two biggest archives a
     * rebuild reads, and a rebuild reads a handful of squares. They are
     * independent of each other, so they go out together rather than four
     * round trips deep -- the same fan-out every stage below uses, spelled out
     * here because a map is addressed by (x, z) rather than by an id.
     *
     * Resident squares are skipped (the assets table asks the cache first),
     * the same way the underlay, flotype and texture loads below are. Without that a
     * square is re-read on every rebuild, which is wasted IO for the game --
     * and wrong for anything that puts a square into the provider from
     * somewhere other than the cache. The map editor does exactly that: it
     * parses the `.jm2`/`.jl2` text in the content tree and seeds the provider
     * with it, so what the world builder meshes is the file being edited
     * rather than the last bake. An unconditional load would overwrite the
     * edit between one frame and the next.
     */
    {
        struct WorldLoadAsked* asked = self->out ? world_load_asked_new(self, self->chunk_count * 2) : NULL;

        for( int c = 0; c < self->chunk_count; c++ )
        {
            int const map_id = CacheProvider_MapId(self->chunks_xz[c * 2], self->chunks_xz[c * 2 + 1]);

            world_load_await(self, asked, c * 2, AssetKey_Make(ASSET_KIND_MAP_TERRAIN, map_id, 0));
            world_load_await(self, asked, c * 2 + 1, AssetKey_Make(ASSET_KIND_MAP_SCENERY, map_id, 0));
        }
    }
    PT_WORLD_LOAD_WAIT();
    /* Its loader has ended, so a square still absent is one the cache does
     * not hold -- the loader said why on its own line. (Not one the persisted
     * store lacks, for an owner told so: its owner loads it.) */
    for( self->c = 0; self->c < self->chunk_count; self->c++ )
    {
        if( !CacheProvider_MapTerrainHas(
                p,
                CacheProvider_MapId(
                    self->chunks_xz[self->c * 2], self->chunks_xz[self->c * 2 + 1])) &&
            !world_load_square_not_resident(self, self->c) )
            TORIRS_ERR("world_load: map %d,%d unavailable (missing archive)\n",
                self->chunks_xz[self->c * 2],
                self->chunks_xz[self->c * 2 + 1]);
    }
    world_load_note_outcomes(self);

    /*
     * 2. Everything the squares name directly, ALL AT ONCE.
     *
     * Underlays, overlay flotypes and locs are three independent config
     * lookups off the same scan, so they are one fan-out and one join. They
     * used to be two stages -- floors, then locs -- which put a whole round
     * trip of the loc group behind the floor records for no dependency at all.
     */
    /* The scan walks every tile of every square: the one stretch of this task
     * long enough to be worth stopping for on a queue that is given time. On
     * a drained queue this never yields. */
    PT_TASK_YIELD_BEFORE(LEDGER_SCAN, (uint32_t)(self->chunk_count > 0 ? self->chunk_count : 1));
    world_load_scan_chunk_refs(self);
    world_load_ask(self, &self->underlays, ASSET_KIND_CONFIG, ASSET_CONFIG_UNDERLAY);
    world_load_ask(self, &self->overlays, ASSET_KIND_CONFIG, ASSET_CONFIG_FLOTYPE);
    world_load_ask(self, &self->locs, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
    PT_WORLD_LOAD_WAIT();
    world_load_note_outcomes(self);

    /*
     * 3. Overlay textures, alongside the loc morph closure.
     *
     * The textures depend only on the flotypes, which just landed, so they go
     * out now and ride under the closure's joins rather than getting a round
     * trip of their own.
     */
    for( self->i = 0; self->i < self->overlays.count; self->i++ )
    {
        struct ToriRS_Flotype* flo = CacheProvider_FlotypeGet(p, self->overlays.items[self->i]);
        if( flo && flo->texture >= 0 )
            idset_add(&self->textures, flo->texture);
    }
    if( !world_load_textures_listed(self) )
        world_load_ask(self, &self->textures, ASSET_KIND_TEXTURE, 0);

    /* 3b. Morph closure: a loc the map names may resolve to a transform target at rebuild time,
     * and that target can morph again. Collect (CPU only) then load, until nothing new appears.
     * The bound is a guard against a self-referential transform table in a bad cache. */
    for( self->pass = 0; self->pass < 4; self->pass++ )
    {
        self->added = world_load_collect_loc_transforms(p, &self->locs);
        if( self->added <= 0 )
            break;

        world_load_ask(self, &self->locs, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
        PT_WORLD_LOAD_WAIT();
        world_load_note_outcomes(self);
    }
    PT_WORLD_LOAD_WAIT();
    world_load_note_outcomes(self);

    for( self->i = 0; self->i < self->locs.count; self->i++ )
    {
        struct ToriRS_Location* dbg = CacheProvider_LocationGet(p, self->locs.items[self->i]);
        if( ToriTelemetry_DebugEnv("TORIRS_LOC_MODEL_DEBUG") )
            TORIRS_ERR("collect loc %d: %s groups=%d shapes=%s models=%s\n",
                self->locs.items[self->i],
                dbg ? "present" : "MISSING",
                dbg ? dbg->shapes_and_model_count : -1,
                (dbg && dbg->shapes) ? "yes" : "no",
                (dbg && dbg->models) ? "yes" : "no");
        /* A loc the cache could not serve has no models to collect; its
         * loader already said so. */
        if( dbg )
            world_load_collect_loc_models(self, dbg, &self->models);
        if( dbg && dbg->seq_id >= 0 )
            idset_add(&self->seqs, dbg->seq_id);
    }

    /*
     * 4. Every loc model the region needs, ALL AT ONCE.
     *
     * This is the big one: a region names hundreds of models, and awaiting
     * them one at a time cost a network round trip each, in a line, on a cache
     * being streamed.
     *
     * The animated locs' sequences are NOT waited for: a sequence's frames
     * are only drawn, and every packet behind a REBUILD waits for the build.
     * scenery_load_animation binds those already registered; the rest are
     * wanted after the build and bound when they arrive
     * (WorldBuilder_LocSequencesMissing / _BindLocSequence, and the client's
     * finish, App_WorldViewLoadFinish). `seqs` is still collected, for the
     * count below.
     */
    if( !(self->out && self->out->models_listed) )
        world_load_ask(self, &self->models, ASSET_KIND_MODEL, 0);
    PT_WORLD_LOAD_WAIT();
    world_load_note_outcomes(self);
    /* The face-texture walk below reads every face of every model just
     * landed. */
    PT_TASK_YIELD_BEFORE(LEDGER_FACES, (uint32_t)(self->models.count > 0 ? self->models.count : 1));

    /* 4c. Textures referenced by the loaded loc models (face texture ids) and
     * by loc retextures — preload so scenery is textured at rebuild (v1
     * preloads every texture; app_sync_textures remains the safety net).
     * HD-only materials are skipped: the SD gate strips them from the faces
     * before lighting, so a bake would go unused — 880 of 643's 1164. This
     * filter is reliable here because step 3's texture loads already probed
     * the materials table. */
    for( self->i = 0; self->i < self->models.count; self->i++ )
    {
        struct ToriRS_Model* model = CacheProvider_ModelGetForBuild(p, self->models.items[self->i]);
        if( !model || !model->face_textures )
            continue;
        for( int f = 0; f < model->face_count; f++ )
            if( model->face_textures[f] != (gc_faceint_t)-1 &&
                (world_load_textures_listed(self) || CacheProvider_TextureIsSd(p, (int)model->face_textures[f])) )
                idset_add(&self->textures, (int)model->face_textures[f]);
    }
    for( self->i = 0; self->i < self->locs.count; self->i++ )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(p, self->locs.items[self->i]);
        if( !loc )
            continue;
        for( int r = 0; r < loc->retexture_count; r++ )
            if( loc->retextures_to[r] >= 0 &&
                (world_load_textures_listed(self) || CacheProvider_TextureIsSd(p, loc->retextures_to[r])) )
                idset_add(&self->textures, loc->retextures_to[r]);
    }
    /* Listed: the owner's build is told them (the SD gate is the told
     * thread's: every face texture is listed). */
    if( !world_load_textures_listed(self) )
        world_load_ask(self, &self->textures, ASSET_KIND_TEXTURE, 0);
    PT_WORLD_LOAD_WAIT();
    world_load_note_outcomes(self);

    TORI_TELEM_LINE(REBUILD_TIMING, "world_load: %d chunks, %d underlays, %d overlays, %d textures, %d locs, %d models, "
        "%d seqs\n",
        self->chunk_count,
        self->underlays.count,
        self->overlays.count,
        self->textures.count,
        self->locs.count,
        self->models.count,
        self->seqs.count);

    if( WorldBuilder_TimingOn() )
        self->t_assets_ms = WorldBuilder_TimingNowMs();

    if( self->gather_only )
    {
        /* The build is the owner's (WorldLoad_Build), at a moment it chooses. */
        if( self->report )
        {
            self->report->t_start_ms = self->t_start_ms;
            self->report->t_assets_ms = self->t_assets_ms;
            self->report->resumes = self->resumes;
            self->report->chunk_count = self->chunk_count;
            self->report->locs = self->locs.count;
            self->report->models = self->models.count;
            self->report->textures = self->textures.count;
            self->report->seqs = self->seqs.count;
            self->report->done = 1;
        }
        if( self->out )
            world_load_write_out(self);
        PT_EXIT(&self->pt);
    }

    /* 5. Synchronous rebuild: world + scene elements from the loaded assets.
     * REBUILD_NORMAL passes the zone centre so the scene base is (zone-6)*8
     * (Client-TS / deob method3310); offline loads keep the chunk-list path. */
    WorldLoad_Build(
        self->builder, self->chunks_xz, self->chunk_count, self->zone_center_x,
        self->zone_center_z, self->scene_size, self->have_zones ? self->zones : NULL);

    if( WorldBuilder_TimingOn() )
        world_load_report_timing(
            self->t_start_ms, self->t_assets_ms, self->resumes, self->chunk_count,
            self->locs.count, self->models.count, self->textures.count, self->seqs.count);

    /* 6. "The load landed" hook — runs here, in the same synchronous span as the
     * rebuild, so callers get completion without polling a flag. NULL for callers
     * that await this task and run their own tail instead. */
    if( self->on_done )
        self->on_done(self->on_done_ud);

    PT_END(&self->pt);
}

static void
Task_WorldLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_WorldLoad* self = (struct Task_WorldLoad*)task_base;
    /* Freed while it waits on the table (a queue freed whole). */
    if( self->pending > 0 )
        Assets_Unjoin(self->provider->assets, &self->pending);
    for( int a = 0; a < self->asked_count; a++ )
        world_load_asked_free(self, &self->asked[a]);
    ToriMem_Free(ToriRS_TaskMem(&self->task), self->not_resident);
    ToriMem_Free(ToriRS_TaskMem(&self->task), self->failed);
    idset_free(&self->underlays);
    idset_free(&self->overlays);
    idset_free(&self->textures);
    idset_free(&self->locs);
    idset_free(&self->models);
    idset_free(&self->seqs);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable Task_WorldLoad_VTable = {
    .run = Task_WorldLoad_Run,
    .free = Task_WorldLoad_Free,
};

void
WorldLoad_Build(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int chunk_count,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones)
{
    assert(builder);
    assert(chunks_xz);
    if( zones )
        WorldBuilder_RebuildInstance(builder, zone_center_x, zone_center_z, scene_size, zones);
    else if( zone_center_x >= 0 )
        WorldBuilder_RebuildCenterzone(builder, zone_center_x, zone_center_z, scene_size);
    else
        WorldBuilder_RebuildChunklist(builder, chunks_xz, chunk_count);
    World_SetLoadComplete(builder->world, true);
}

void
WorldLoad_ReportTiming(const struct WorldLoadGatherReport* report)
{
    assert(report);
    assert(report->done);
    if( !WorldBuilder_TimingOn() )
        return;
    world_load_report_timing(
        report->t_start_ms, report->t_assets_ms, report->resumes, report->chunk_count,
        report->locs, report->models, report->textures, report->seqs);
}

static struct Task_WorldLoad*
task_world_load_new(
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct ToriRS_TaskQueue* queue,
    const int* chunks_xz,
    int chunk_count,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones,
    void (*on_done)(void*),
    void* on_done_ud)
{
    struct Task_WorldLoad* task;

    assert(provider);
    /* Every stage fans its loads out as siblings, so there is no such thing as
     * a world load with nowhere to put them. */
    assert(queue);
    assert(chunks_xz);
    /* Zero squares is legal, and only for an instance: a house with no rooms
     * built is an all-void scene with nothing to prefetch. Every other caller
     * names at least one square. */
    assert(chunk_count >= 0 && chunk_count <= WORLD_LOAD_MAX_CHUNKS);
    assert((chunk_count > 0 || zones) && "a non-instanced load with no squares");
    /* Whole zones only: World_ResetScene's base math and the instance grid
     * both count in zones of 8 tiles. */
    assert(scene_size > 0);
    assert(scene_size % 8 == 0);

    task = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*task));
    task->task.vtable = &Task_WorldLoad_VTable;
    strcpy(task->task.name, "WorldLoad");
    task->underlays.mem = ToriRS_TaskMem(&task->task);
    task->overlays.mem = task->underlays.mem;
    task->textures.mem = task->underlays.mem;
    task->locs.mem = task->underlays.mem;
    task->models.mem = task->underlays.mem;
    task->seqs.mem = task->underlays.mem;
    task->provider = provider;
    task->builder = builder;
    task->queue = queue;
    task->zone_center_x = zone_center_x;
    task->zone_center_z = zone_center_z;
    task->scene_size = scene_size;
    if( zones )
    {
        task->have_zones = 1;
        memcpy(task->zones, zones, sizeof(task->zones));
    }
    memcpy(task->chunks_xz, chunks_xz, (size_t)chunk_count * 2 * sizeof(int));
    task->chunk_count = chunk_count;
    task->on_done = on_done;
    task->on_done_ud = on_done_ud;
    PT_INIT(&task->pt);
    return task;
}

struct ToriRS_Task*
CreateTask_WorldLoad(
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct ToriRS_TaskQueue* queue,
    const int* chunks_xz,
    int chunk_count,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones,
    void (*on_done)(void*),
    void* on_done_ud)
{
    /* The build at its end is this builder's (a gather alone builds nothing). */
    assert(builder);
    return &task_world_load_new(
                provider, builder, queue, chunks_xz, chunk_count, zone_center_x, zone_center_z,
                scene_size, zones, on_done, on_done_ud)
                ->task;
}

struct ToriRS_Task*
CreateTask_WorldGather(
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct ToriRS_TaskQueue* queue,
    const int* chunks_xz,
    int chunk_count,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones,
    struct WorldLoadGatherReport* report)
{
    struct Task_WorldLoad* task = task_world_load_new(
        provider, builder, queue, chunks_xz, chunk_count, zone_center_x, zone_center_z, scene_size,
        zones, NULL, NULL);

    strcpy(task->task.name, "WorldGather");
    task->gather_only = 1;
    task->report = report;
    return &task->task;
}

struct ToriRS_Task*
CreateTask_WorldGatherFor(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue,
    const int* chunks_xz,
    int chunk_count,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones,
    struct WorldLoadGatherReport* report,
    struct WorldLoadGatherOut* out)
{
    struct Task_WorldLoad* task;

    assert(out);
    assert(!out->done);
    assert(out->not_resident == NULL);
    task = (struct Task_WorldLoad*)CreateTask_WorldGather(
        provider, NULL, queue, chunks_xz, chunk_count, zone_center_x, zone_center_z, scene_size, zones, report);
    task->out = out;
    return &task->task;
}

void
TaskWorldLoad_Cancel(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    struct Task_WorldLoad* self = (struct Task_WorldLoad*)task;

    assert(queue);
    assert(task);
    assert(task->vtable == &Task_WorldLoad_VTable);
    /* Its loads outlive it; nothing may count them into freed memory. */
    if( self->pending > 0 )
        Assets_Unjoin(self->provider->assets, &self->pending);
    self->report = NULL;
    self->out = NULL;
    /* It owns no read of its own (every read is a sibling's), so its item is
     * empty and the queue may unlink it at any yield; that decrements the
     * job counting it, like any other end. */
    ToriRS_TaskQueue_Remove(queue, task);
}
