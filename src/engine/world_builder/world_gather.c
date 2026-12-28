#include "world_gather.h"

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"

#include "asyncio.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"
#include "telemetry/telemetry.h"

#define WORLD_GATHER_SQUARES_MAX 64

/* Sorted dynamic int set (uniqueness for referenced asset ids). The sets live
 * across awaits and die with the task, so they grow in the task's own arena
 * (`mem`, set at creation). */
struct WorldGatherIds
{
    struct ToriMem_Group* mem;
    int* items;
    int count;
    int cap;
};

static void
idset_free(struct WorldGatherIds* s)
{
    ToriMem_Free(s->mem, s->items);
    s->items = NULL;
    s->count = 0;
    s->cap = 0;
}

static void
idset_add(
    struct WorldGatherIds* s,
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
 * what was not resident (CreateTask_WorldGather). In the task's arena,
 * sized at the ask and never moved: the table writes each outcome when its
 * attempt ends. */
struct WorldGatherAsked
{
    int count;
    struct AssetKey* keys;
    enum AssetOutcome* outcomes;
};

/* The most fan-outs one wait joins (the squares' names: underlays, flotypes,
 * locs). */
#define WORLD_GATHER_ASKED_MAX 4

struct Task_WorldGather
{
    struct ToriRS_Task task;
    struct pt pt;

    struct CacheProvider* provider;
    int squares[WORLD_GATHER_SQUARES_MAX * 2];
    int square_count;
    /* What the owner is told (NULL: nothing, and every record is loaded). */
    struct WorldGatherOut* out;
    struct WorldGatherAsked asked[WORLD_GATHER_ASKED_MAX];
    int asked_count;
    /* The keys whose attempts ended NOT_RESIDENT, and FAILED, each once
     * (task arena). */
    struct AssetKey* not_resident;
    int not_resident_count;
    int not_resident_cap;
    struct AssetKey* failed;
    int failed_count;
    int failed_cap;

    struct WorldGatherIds underlays;
    struct WorldGatherIds overlays;
    struct WorldGatherIds textures;
    struct WorldGatherIds locs;
    struct WorldGatherIds models;
    struct WorldGatherIds seqs;

    /* Protothread loop cursors (locals do not survive yields). */
    int c;
    int i;
    int pass;
    int added;
    /*
     * Records asked of the assets table and not yet ended. Every stage asks
     * for its records against this and then waits on it (TASK_AWAIT_ASSETS),
     * so a stage ends when their loads END -- a load that ends on a record
     * the cache cannot serve counts the same as one that landed.
     */
    int pending;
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
 * (CreateTask_WorldGather). */
static struct WorldGatherAsked*
world_gather_asked_new(
    struct Task_WorldGather* self,
    int count)
{
    struct WorldGatherAsked* asked;
    struct ToriMem_Group* mem = ToriRS_TaskMem(&self->task);

    assert(self->out);
    assert(self->asked_count < WORLD_GATHER_ASKED_MAX);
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
world_gather_await(
    struct Task_WorldGather* self,
    struct WorldGatherAsked* asked,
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
world_gather_ask(
    struct Task_WorldGather* self,
    struct WorldGatherIds const* ids,
    enum AssetKind kind,
    int variant)
{
    struct WorldGatherAsked* asked;

    assert(self);
    assert(ids);
    asked = self->out ? world_gather_asked_new(self, ids->count) : NULL;
    for( int i = 0; i < ids->count; i++ )
        world_gather_await(self, asked, i, AssetKey_Make(kind, ids->items[i], variant));
}

/* A fan-out's arrays back to the task's arena (its outcomes no longer
 * written: its wait ended, or its joins were forgotten). */
static void
world_gather_asked_free(
    struct Task_WorldGather* self,
    struct WorldGatherAsked* asked)
{
    struct ToriMem_Group* mem = ToriRS_TaskMem(&self->task);

    ToriMem_Free(mem, asked->keys);
    ToriMem_Free(mem, asked->outcomes);
    memset(asked, 0, sizeof(*asked));
}

/* `key` into a list of keys, once. */
static void
world_gather_note_key(
    struct Task_WorldGather* self,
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
world_gather_note_outcomes(struct Task_WorldGather* self)
{
    if( !self->out )
        return;
    assert(self->pending == 0);
    for( int a = 0; a < self->asked_count; a++ )
    {
        struct WorldGatherAsked const* asked = &self->asked[a];

        for( int i = 0; i < asked->count; i++ )
        {
            if( asked->outcomes[i] == ASSET_OUTCOME_NOT_RESIDENT )
                world_gather_note_key(self, &self->not_resident, &self->not_resident_count, &self->not_resident_cap,
                    asked->keys[i]);
            else if( asked->outcomes[i] == ASSET_OUTCOME_FAILED )
                world_gather_note_key(self, &self->failed, &self->failed_count, &self->failed_cap, asked->keys[i]);
        }
    }
    for( int a = 0; a < self->asked_count; a++ )
        world_gather_asked_free(self, &self->asked[a]);
    self->asked_count = 0;
}

/* Has the gather's maps fan-out (the first of its first wait) found square
 * `c`'s terrain not resident? */
static int
world_gather_square_not_resident(
    struct Task_WorldGather const* self,
    int c)
{
    if( !self->out )
        return 0;
    assert(self->asked_count >= 1);
    return self->asked[0].outcomes[c * 2] == ASSET_OUTCOME_NOT_RESIDENT;
}

/* Textures are loaded here (the game thread's gather), or listed for an owner
 * whose build is told them (CreateTask_WorldGather, textures_listed). */
static int
world_gather_textures_listed(struct Task_WorldGather const* self)
{
    return self->out && self->out->textures_listed;
}

/* `ids` copied to the owner's (ToriMem_Assets). */
static int*
world_gather_ids_out(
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
world_gather_write_out(struct Task_WorldGather* self)
{
    struct WorldGatherOut* out = self->out;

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
    out->textures = world_gather_ids_out(self->textures.items, self->textures.count);
    out->texture_count = self->textures.count;
    out->seqs = world_gather_ids_out(self->seqs.items, self->seqs.count);
    out->seq_count = self->seqs.count;
    out->models = world_gather_ids_out(self->models.items, self->models.count);
    out->model_count = self->models.count;
    out->locs = world_gather_ids_out(self->locs.items, self->locs.count);
    out->loc_count = self->locs.count;
    out->done = 1;
}

void
WorldGatherOut_Reset(struct WorldGatherOut* out)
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

#define PT_WORLD_GATHER_WAIT() TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending)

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
world_gather_collect_loc_transforms(
    struct CacheProvider* provider,
    struct WorldGatherIds* locs)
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
world_gather_collect_table_models(
    struct ToriRS_LocationModels const* table,
    struct WorldGatherIds* models)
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

/* The models a build can ask for: which of the two tables it takes is its low-memory
 * rule (ToriRS_LocationModelTable), which a gather does not know, so both. */
static void
world_gather_collect_loc_models(
    struct ToriRS_Location* loc,
    struct WorldGatherIds* models)
{
    struct ToriRS_LocationModels const table = ToriRS_LocationModelTable(loc, 0);

    world_gather_collect_table_models(&table, models);
    if( loc->low_detail.count > 0 )
        world_gather_collect_table_models(&loc->low_detail, models);
}

static void
world_gather_scan_squares(struct Task_WorldGather* self)
{
    for( int c = 0; c < self->square_count; c++ )
    {
        int map_id = CacheProvider_MapId(self->squares[c * 2], self->squares[c * 2 + 1]);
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

static enum ToriRS_TaskStep
Task_WorldGather_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldGather* self = (struct Task_WorldGather*)task_base;
    struct CacheProvider* p = self->provider;

    /* Every read this task wants is a sibling's, so its own slot goes unused;
     * `io` is asked only whether the slice is over (PT_TASK_YIELD_BEFORE). */
    (void)pass;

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
     * 0. Reclaim before preloading, not after: all that is read below adds to the
     * derived caches, which hold what the last world was made of. Client-TS reclaims
     * at the same point (Client.mapBuild calls clearCaches before building).
     */
    CacheProvider_TrimDerivedCaches(p);

    /*
     * 1. Map terrain + scenery per square, ALL AT ONCE.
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
        struct WorldGatherAsked* asked = self->out ? world_gather_asked_new(self, self->square_count * 2) : NULL;

        for( int c = 0; c < self->square_count; c++ )
        {
            int const map_id = CacheProvider_MapId(self->squares[c * 2], self->squares[c * 2 + 1]);

            world_gather_await(self, asked, c * 2, AssetKey_Make(ASSET_KIND_MAP_TERRAIN, map_id, 0));
            world_gather_await(self, asked, c * 2 + 1, AssetKey_Make(ASSET_KIND_MAP_SCENERY, map_id, 0));
        }
    }
    PT_WORLD_GATHER_WAIT();
    /* Its loader has ended, so a square still absent is one the cache does
     * not hold -- the loader said why on its own line. (Not one the persisted
     * store lacks, for an owner told so: its owner loads it.) */
    for( self->c = 0; self->c < self->square_count; self->c++ )
    {
        if( !CacheProvider_MapTerrainHas(
                p,
                CacheProvider_MapId(
                    self->squares[self->c * 2], self->squares[self->c * 2 + 1])) &&
            !world_gather_square_not_resident(self, self->c) )
            TORIRS_ERR("world_gather: map %d,%d unavailable (missing archive)\n",
                self->squares[self->c * 2],
                self->squares[self->c * 2 + 1]);
    }
    world_gather_note_outcomes(self);

    /*
     * 2. Everything the squares name directly, ALL AT ONCE.
     *
     * Underlays, overlay flotypes and locs are three independent config
     * lookups off the same scan, so they are one fan-out and one join.
     */
    /* The scan walks every tile of every square: the one stretch of this task
     * long enough to be worth stopping for on a queue that is given time. On
     * a drained queue this never yields. */
    PT_TASK_YIELD_BEFORE(LEDGER_SCAN, (uint32_t)(self->square_count > 0 ? self->square_count : 1));
    world_gather_scan_squares(self);
    world_gather_ask(self, &self->underlays, ASSET_KIND_CONFIG, ASSET_CONFIG_UNDERLAY);
    world_gather_ask(self, &self->overlays, ASSET_KIND_CONFIG, ASSET_CONFIG_FLOTYPE);
    world_gather_ask(self, &self->locs, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
    PT_WORLD_GATHER_WAIT();
    world_gather_note_outcomes(self);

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
    if( !world_gather_textures_listed(self) )
        world_gather_ask(self, &self->textures, ASSET_KIND_TEXTURE, 0);

    /* 3b. Morph closure: a loc the map names may resolve to a transform target at rebuild time,
     * and that target can morph again. Collect (CPU only) then load, until nothing new appears.
     * The bound is a guard against a self-referential transform table in a bad cache. */
    for( self->pass = 0; self->pass < 4; self->pass++ )
    {
        self->added = world_gather_collect_loc_transforms(p, &self->locs);
        if( self->added <= 0 )
            break;

        world_gather_ask(self, &self->locs, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
        PT_WORLD_GATHER_WAIT();
        world_gather_note_outcomes(self);
    }
    PT_WORLD_GATHER_WAIT();
    world_gather_note_outcomes(self);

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
            world_gather_collect_loc_models(dbg, &self->models);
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
     * The animated locs' sequences are NOT waited for: a sequence's frames are only
     * drawn. They are wanted after the build and bound when they arrive
     * (WorldBuilder_LocSequencesMissing / _BindLocSequence); `seqs` is what the
     * owner is told of them.
     */
    if( !(self->out && self->out->models_listed) )
        world_gather_ask(self, &self->models, ASSET_KIND_MODEL, 0);
    PT_WORLD_GATHER_WAIT();
    world_gather_note_outcomes(self);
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
                (world_gather_textures_listed(self) || CacheProvider_TextureIsSd(p, (int)model->face_textures[f])) )
                idset_add(&self->textures, (int)model->face_textures[f]);
    }
    for( self->i = 0; self->i < self->locs.count; self->i++ )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(p, self->locs.items[self->i]);
        if( !loc )
            continue;
        for( int r = 0; r < loc->retexture_count; r++ )
            if( loc->retextures_to[r] >= 0 &&
                (world_gather_textures_listed(self) || CacheProvider_TextureIsSd(p, loc->retextures_to[r])) )
                idset_add(&self->textures, loc->retextures_to[r]);
    }
    /* Listed: the owner's build is told them (the SD gate is the told
     * thread's: every face texture is listed). */
    if( !world_gather_textures_listed(self) )
        world_gather_ask(self, &self->textures, ASSET_KIND_TEXTURE, 0);
    PT_WORLD_GATHER_WAIT();
    world_gather_note_outcomes(self);

    TORI_TELEM_LINE(REBUILD_TIMING, "world_gather: %d squares, %d underlays, %d overlays, %d textures, %d locs, %d models, "
        "%d seqs\n",
        self->square_count,
        self->underlays.count,
        self->overlays.count,
        self->textures.count,
        self->locs.count,
        self->models.count,
        self->seqs.count);

    if( self->out )
        world_gather_write_out(self);
    PT_END(&self->pt);
}

static void
Task_WorldGather_Free(struct ToriRS_Task* task_base)
{
    struct Task_WorldGather* self = (struct Task_WorldGather*)task_base;
    /* Freed while it waits on the table (a queue freed whole). */
    if( self->pending > 0 )
        Assets_Unjoin(self->provider->assets, &self->pending);
    for( int a = 0; a < self->asked_count; a++ )
        world_gather_asked_free(self, &self->asked[a]);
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

static struct ToriRS_TaskVTable k_gather_vtable = {
    .step = Task_WorldGather_Step,
    .free = Task_WorldGather_Free,
};

struct ToriRS_Task*
CreateTask_WorldGather(
    struct CacheProvider* provider,
    int const* squares,
    int square_count,
    struct WorldGatherOut* out)
{
    struct Task_WorldGather* task;

    assert(provider);
    assert(squares);
    /* None is legal: a house with no rooms built names no square. */
    assert(square_count >= 0);
    assert(square_count <= WORLD_GATHER_SQUARES_MAX);
    /* null-sentinel: nothing told: the records themselves are what is wanted */
    if( out )
    {
        assert(!out->done);
        assert(out->not_resident == NULL);
    }
    task = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &k_gather_vtable;
    strcpy(task->task.name, "WorldGather");
    task->underlays.mem = ToriRS_TaskMem(&task->task);
    task->overlays.mem = task->underlays.mem;
    task->textures.mem = task->underlays.mem;
    task->locs.mem = task->underlays.mem;
    task->models.mem = task->underlays.mem;
    task->seqs.mem = task->underlays.mem;
    task->provider = provider;
    memcpy(task->squares, squares, (size_t)square_count * 2 * sizeof(int));
    task->square_count = square_count;
    task->out = out;
    PT_INIT(&task->pt);
    return &task->task;
}
