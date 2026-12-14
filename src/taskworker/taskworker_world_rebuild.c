/*
 * TaskWorker_WorldRebuild: the client's message functions and the worker half.
 * See taskworker_world_rebuild.h. Nothing here names the App or the game
 * thread's scene: the worker half runs the game thread's gather and build
 * (taskworker_world_rebuild_work.c) over its program's runner -- the same
 * Assets table, loaders, load tasks and cache provider, its own instances,
 * reading the persisted store (TaskWorker_ProgramRunner) -- builds in a World
 * and a ToriDraw_Scene of its own, and speaks in blocks.
 */
#include "taskworker/taskworker_world_rebuild.h"

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/task_world_load.h"
#include "engine/world_builder/world_asset_source.h"
#include "engine/world_builder/world_builder.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_io.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_hsl16.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "varp/varp_manager.h"
#include "world/world.h"
#include "painters/painters.h"
#include "world/world_wire.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- the admission figure ---------------------------------------------------------- */

/*
 * THE ADMISSION FIGURE: an upper bound on what a world rebuild's worker half
 * holds at its peak (the worker cap's tracked bytes), from GATHERED's counts.
 *
 * Two parts. A scene that places many loc faces peaks while it builds and
 * grows with them: 56 MB plus 12 bytes a placed face, the upper envelope
 * fitted to twelve scenes (logs/taskq/rebuild_worker_web/NOTES.md) --
 * Civitas illa Fortis 110 MB at 4.72 M faces, Varrock 91 at 3.09 M. A scene
 * of open land places few and peaks LATER, while its parts go out: the
 * program's caches kept between builds (14-17 MB), the scene half, and the
 * parts in flight -- the reply the client has not yet freed, the part
 * serialized ahead, and, when the client is slow to free one (a read cut
 * across frames), a third: 4 MB pages each. That is the run-to-run spread
 * (world_rebuild_worker_test, native OPT=0, fifty runs): 445,320 (15 locs,
 * 0.69 M faces) peaks at 62.2 or 66.2 MB, exactly one part page apart, by
 * whether the client freed part i before the worker serialized part i+1;
 * the line gives it 63.9. No GATHERED count predicts the rest (380,330 at
 * 42.1 MB places 0.43 M faces and has more ground tiles than 445,320), so a
 * floor bounds it: 62.2 + three pages in flight is 70.3 MB; 76 MB leaves
 * 5.7 over that. The worker's own retired world arena is reaped in its half's
 * free, before the worker reads its next message: two worlds are never held
 * at once. Civitas stays at 110 MB, within the 128 MB cap.
 */
#define WR_PEAK_FLOOR_BYTES ((size_t)56u * 1024u * 1024u)
#define WR_PEAK_PER_PLACED_FACE_BYTES ((size_t)12u)
#define WR_PEAK_MIN_BYTES ((size_t)76u * 1024u * 1024u)

size_t
TaskWorker_WorldRebuild_PeakBytes(struct TaskWorker_WorldRebuildGathered const* counts)
{
    size_t by_faces;

    assert(counts);
    assert(counts->placed_faces >= 0);
    by_faces = WR_PEAK_FLOOR_BYTES + (size_t)counts->placed_faces * WR_PEAK_PER_PLACED_FACE_BYTES;
    return by_faces > WR_PEAK_MIN_BYTES ? by_faces : WR_PEAK_MIN_BYTES;
}

/* ---- the client's messages ------------------------------------------------------ */

void
TaskWorker_WorldRebuild_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void* start)
{
    assert(io);
    assert(client);
    assert(start);
    assert(TaskWorker_Threaded_BlockSize(start) >= (int)sizeof(struct TaskWorker_WorldRebuildStart));
    /* Opened at the row's peak; the client readmits at the scene's on
     * GATHERED (TaskWorker_WorldRebuild_PeakBytes). */
    TaskWorker_Threaded_Open(io, client, TASKWORKER_KIND_WORLD_REBUILD, start, 0);
}

void
TaskWorker_WorldRebuild_ClientGather(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLD_REBUILD_GATHER, NULL);
}

void
TaskWorker_WorldRebuild_ClientBuild(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void* facts)
{
    assert(facts);
    assert(TaskWorker_Threaded_BlockSize(facts) >= (int)sizeof(struct TaskWorker_WorldRebuildFacts));
    TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLD_REBUILD_BUILD, facts);
}

void
TaskWorker_WorldRebuild_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int part)
{
    int32_t* message;

    assert(part >= 0);
    message = TaskWorker_Threaded_BlockNew((int)sizeof(int32_t));
    *message = part;
    TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLD_REBUILD_PART, message);
}

void
TaskWorker_WorldRebuild_ClientDone(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLD_REBUILD_DONE, NULL);
}

void
TaskWorker_WorldRebuild_ClientGathered(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldRebuildGatheredView* out)
{
    int op;
    int size;
    uint8_t const* reply = TaskWorker_ClientReply(client, &op, &size);

    assert(out);
    assert(op == TASKWORKER_WORLD_REBUILD_GATHERED);
    assert(reply);
    assert(size >= (int)sizeof(out->head));
    memcpy(&out->head, reply, sizeof(out->head));
    assert(size == (int)sizeof(out->head) + (out->head.missing_count * 2 + out->head.texture_count +
                                                out->head.seq_count + out->head.failed_count * 2) *
                                               (int)sizeof(int32_t));
    out->missing = (int32_t const*)(reply + sizeof(out->head));
    out->textures = out->missing + out->head.missing_count * 2;
    out->seqs = out->textures + out->head.texture_count;
    out->failed = out->seqs + out->head.seq_count;
}

void
TaskWorker_WorldRebuild_ClientBuilt(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldRebuildBuilt* out,
    int32_t const** loc_ids)
{
    int op;
    int size;
    uint8_t const* reply = TaskWorker_ClientReply(client, &op, &size);

    assert(out);
    assert(loc_ids);
    assert(op == TASKWORKER_WORLD_REBUILD_BUILT);
    assert(reply);
    assert(size >= (int)sizeof(*out));
    memcpy(out, reply, sizeof(*out));
    assert(size == (int)sizeof(*out) + out->loc_count * (int)sizeof(int32_t));
    *loc_ids = (int32_t const*)(reply + sizeof(*out));
}

void const*
TaskWorker_WorldRebuild_ClientPartBytes(
    struct TaskWorker_Client const* client,
    int* size)
{
    int op;
    void const* reply = TaskWorker_ClientReply(client, &op, size);

    assert(op == TASKWORKER_WORLD_REBUILD_PART_BYTES);
    assert(reply);
    return reply;
}

/* ---- an id -> record map (the half's own asset tables) ----------------------------- */

struct WRMap
{
    int* keys;
    void** values;
    uint8_t* used;
    int cap;
    int count;
};

static uint32_t
wr_hash(int key)
{
    uint32_t h = (uint32_t)key;

    h ^= h >> 16;
    h *= 0x7feb352dU;
    h ^= h >> 15;
    h *= 0x846ca68bU;
    h ^= h >> 16;
    return h;
}

static void wr_map_put(struct WRMap* map, int key, void* value);

static void
wr_map_grow(struct WRMap* map)
{
    struct WRMap grown;

    memset(&grown, 0, sizeof(grown));
    grown.cap = map->cap ? map->cap * 2 : 64;
    grown.keys = ToriMem_Calloc(ToriMem_Assets(), (size_t)grown.cap, sizeof(int));
    grown.values = ToriMem_Calloc(ToriMem_Assets(), (size_t)grown.cap, sizeof(void*));
    grown.used = ToriMem_Calloc(ToriMem_Assets(), (size_t)grown.cap, 1);
    assert(grown.keys);
    assert(grown.values);
    assert(grown.used);
    for( int i = 0; i < map->cap; i++ )
        if( map->used[i] )
            wr_map_put(&grown, map->keys[i], map->values[i]);
    ToriMem_Free(ToriMem_Assets(), map->keys);
    ToriMem_Free(ToriMem_Assets(), map->values);
    ToriMem_Free(ToriMem_Assets(), map->used);
    *map = grown;
}

/* `value` may be NULL: "looked for, not there" is remembered as well. */
static void
wr_map_put(
    struct WRMap* map,
    int key,
    void* value)
{
    uint32_t at;

    if( (map->count + 1) * 2 > map->cap )
        wr_map_grow(map);
    at = wr_hash(key) & (uint32_t)(map->cap - 1);
    while( map->used[at] && map->keys[at] != key )
        at = (at + 1) & (uint32_t)(map->cap - 1);
    if( !map->used[at] )
        map->count++;
    map->used[at] = 1;
    map->keys[at] = key;
    map->values[at] = value;
}

/* 1 when `key` is in the map (its value, possibly NULL, in *value). */
static int
wr_map_find(
    struct WRMap const* map,
    int key,
    void** value)
{
    uint32_t at;

    if( map->cap == 0 )
        return 0;
    at = wr_hash(key) & (uint32_t)(map->cap - 1);
    while( map->used[at] )
    {
        if( map->keys[at] == key )
        {
            if( value )
                *value = map->values[at];
            return 1;
        }
        at = (at + 1) & (uint32_t)(map->cap - 1);
    }
    return 0;
}

static void*
wr_map_get(
    struct WRMap const* map,
    int key)
{
    void* value = NULL;

    (void)wr_map_find(map, key, &value);
    return value;
}

static void
wr_map_free(
    struct WRMap* map,
    void (*free_value)(void*))
{
    for( int i = 0; i < map->cap; i++ )
        if( map->used[i] && map->values[i] && free_value )
            free_value(map->values[i]);
    ToriMem_Free(ToriMem_Assets(), map->keys);
    ToriMem_Free(ToriMem_Assets(), map->values);
    ToriMem_Free(ToriMem_Assets(), map->used);
    memset(map, 0, sizeof(*map));
}

/* A sorted set of ids (what to ask for, in order). */
struct WRIds
{
    int* items;
    int count;
    int cap;
};

static void
wr_ids_add(
    struct WRIds* s,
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
        s->items = ToriMem_Realloc(ToriMem_Assets(), s->items, (size_t)s->cap * sizeof(int));
        assert(s->items);
    }
    memmove(&s->items[lo + 1], &s->items[lo], (size_t)(s->count - lo) * sizeof(int));
    s->items[lo] = v;
    s->count++;
}

static void
wr_ids_free(struct WRIds* s)
{
    ToriMem_Free(ToriMem_Assets(), s->items);
    memset(s, 0, sizeof(*s));
}

/* ---- the worker half -------------------------------------------------------------- */

struct WRKeySet
{
    int64_t* keys;
    uint8_t* used;
    int cap;
    int count;
};

struct TaskWorker_WorldRebuild
{
    struct TaskWorker_Half half;
    struct pt pt;
    struct TaskWorker_WorldRebuildStart start;
    /* The start's profile, bound to this side's revision table
     * (taskworker_profile.h). */
    struct RSCache profile;
    int32_t* varp_values;
    int32_t* varp_high_ids;
    struct VarBitType* varbits;
    /* The start's window, as the shared gather and build take it. */
    struct TaskWorker_WorldRebuildWindow window;

    /* The program's runner (TaskWorker_ProgramRunner): the queue the gather
     * runs on, the provider the build reads. */
    struct TaskWorker_Runner* runner;
    /* The gather on the runner's queue while it runs, and its count. */
    struct ToriRS_Task* gather;
    int gather_join;
    struct WorldLoadGatherReport report;
    /* What the last gather found: the keys not resident, the textures and
     * sequences the build asks about, the locs and models it asked for. */
    struct WorldLoadGatherOut out;
    /* The provider's trim is held (CacheProvider_TrimHold) from the GATHERED
     * that had everything to the build's end: the build reads what that
     * gather made resident. */
    int trim_held;

    /* This GATHER's measures (TORIRS_REBUILD_TIMING and the GATHERED head):
     * the executor's counters and the runner's read passes at its start. */
    struct ToriPlatform_WorkerIOExecStats exec_t0;
    uint32_t read_passes_t0;
    double gather_t0_ms;
    int gather_rounds;

    /* The client's facts (BUILD). */
    struct WRMap textures;
    struct WRMap texture_sd;

    /* The build. */
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct WorldBuilder* builder;
    struct VarPManager varps;
    struct WorldAssetSource assets;
    double build_ms;
    int units;

    /* The built scene's elements in the order a part lists them, and where
     * each part starts (parts 0 .. part_starts_count-1 are element parts). */
    int* element_ids;
    int element_count;
    int* part_starts;
    int element_part_count;
    /* The element parts are out and the scene's elements were freed: only
     * the scene half can be asked for now. */
    int elements_released;
    int64_t part_bytes;
    /* Measured: the time to write the parts (both passes of each). */
    double serialize_ms;
    double plan_ms;
    /* The part the client will ask for next, serialized while it reads the
     * last one (the half still speaks only when spoken to: it is replied with
     * when that PART arrives); -1: none. */
    void* ahead;
    int ahead_part;
    /* The scene half: its bytes, and the parts it is cut into (BUILT's
     * scene_part_first onward). */
    int64_t scene_bytes;
    int scene_part_count;
};

static double
wr_now_ms(void)
{
    return (double)TaskWorker_NowUs() / 1000.0;
}

static struct CacheProvider*
wr_provider(struct TaskWorker_WorldRebuild const* self)
{
    assert(self->runner);
    return self->runner->provider;
}

/* ---- the half's asset source: the runner's provider, the client's textures ---------- */

/* Every record but a texture is the provider's, as the game thread's build
 * reads its own (world_asset_source_provider.c); a texture is the client's
 * fact (the scene that draws it is the game thread's). */
static struct ToriRS_Location*
wras_location(
    void* ud,
    int loc_id)
{
    return CacheProvider_LocationGet(wr_provider(ud), loc_id);
}

static struct ToriRS_MapTerrain*
wras_map_terrain(
    void* ud,
    int map_id)
{
    return CacheProvider_MapTerrainGet(wr_provider(ud), map_id);
}

static struct ToriRS_MapLocs*
wras_map_scenery(
    void* ud,
    int map_id)
{
    return CacheProvider_MapSceneryGet(wr_provider(ud), map_id);
}

static struct ToriRS_Flotype*
wras_flotype(
    void* ud,
    int flo_id)
{
    return CacheProvider_FlotypeGet(wr_provider(ud), flo_id);
}

static struct ToriRS_Flotype*
wras_underlay(
    void* ud,
    int underlay_id)
{
    return CacheProvider_UnderlayGet(wr_provider(ud), underlay_id);
}

static struct ToriRS_Texture*
wras_texture(
    void* ud,
    int texture_id)
{
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->textures, texture_id);
}

/* The provider's answer for an id it was not asked about is "SD" (its
 * vtable's default); the client's facts say otherwise where it knows. */
static bool
wras_texture_is_sd(
    void* ud,
    int texture_id)
{
    void* value;

    if( !wr_map_find(&((struct TaskWorker_WorldRebuild*)ud)->texture_sd, texture_id, &value) )
        return true;
    return value != NULL;
}

static struct ToriRS_Model*
wras_model(
    void* ud,
    int model_id)
{
    return CacheProvider_ModelGet(wr_provider(ud), model_id);
}

static struct RSCache const*
wras_profile(void* ud)
{
    return CacheProvider_Profile(wr_provider(ud));
}

static struct WorldAssetSourceOps const k_world_rebuild_assets = {
    .location = wras_location,
    .map_terrain = wras_map_terrain,
    .map_scenery = wras_map_scenery,
    .flotype = wras_flotype,
    .underlay = wras_underlay,
    .texture = wras_texture,
    .texture_is_sd = wras_texture_is_sd,
    .model = wras_model,
    .profile = wras_profile,
};

/* ---- the build's facts ------------------------------------------------------------ */

static void
wr_texture_free(void* p)
{
    ToriMem_Free(ToriMem_Assets(), p);
}

/* A placeholder for a sequence the client's scene holds: what the build's
 * bind tests (a frame count, frames and a base, or a skeletal track), so a
 * placement binds during the build as it would on the game thread. Its
 * frames are never read in a build; the client binds its own record when it
 * reads the part. */
static struct ToriDraw_Animation*
wr_seq_stub(struct TaskWorker_WorldRebuildSeq const* seq)
{
    struct ToriDraw_Animation* anim = TORIDRAW_CALLOC(1, sizeof(*anim));

    assert(anim);
    assert(seq->frame_count > 0);
    anim->frame_count = seq->frame_count;
    if( seq->skeletal )
    {
        anim->skeletal = TORIDRAW_CALLOC(1, sizeof(*anim->skeletal));
        assert(anim->skeletal);
    }
    else
    {
        anim->frames = TORIDRAW_CALLOC((size_t)seq->frame_count, sizeof(*anim->frames));
        anim->base = TORIDRAW_CALLOC(1, sizeof(*anim->base));
        assert(anim->frames);
        assert(anim->base);
    }
    return anim;
}

static void
wr_take_facts(struct TaskWorker_WorldRebuild* self)
{
    struct TaskWorker_WorldRebuildFacts head;
    struct TaskWorker_WorldRebuildTexture const* textures;
    struct TaskWorker_WorldRebuildSeq const* seqs;
    int size;
    uint8_t const* bytes = TaskWorker_Message(&self->half.inbox, &size);

    assert(bytes);
    assert(size >= (int)sizeof(head));
    memcpy(&head, bytes, sizeof(head));
    assert(size == (int)sizeof(head) + head.texture_count * (int)sizeof(*textures) + head.seq_count * (int)sizeof(*seqs));
    textures = (struct TaskWorker_WorldRebuildTexture const*)(bytes + sizeof(head));
    seqs = (struct TaskWorker_WorldRebuildSeq const*)(textures + head.texture_count);
    for( int i = 0; i < head.texture_count; i++ )
    {
        struct TaskWorker_WorldRebuildTexture t;

        memcpy(&t, &textures[i], sizeof(t));
        wr_map_put(&self->texture_sd, t.id, t.is_sd ? (void*)1 : NULL);
        if( t.present )
        {
            struct ToriRS_Texture* tex = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*tex));

            assert(tex);
            tex->average_hsl = t.average_hsl;
            wr_map_put(&self->textures, t.id, tex);
        }
    }
    for( int i = 0; i < head.seq_count; i++ )
    {
        struct TaskWorker_WorldRebuildSeq s;

        memcpy(&s, &seqs[i], sizeof(s));
        if( s.present )
            ToriDraw_SceneAnimationAdd(self->scene, s.id, wr_seq_stub(&s));
    }
}

/* ---- the build --------------------------------------------------------------------- */

static int
wr_build_spent(void* userdata)
{
    struct ToriRS_IOBatch* io = userdata;

    return ToriRS_SliceSpent(&io->slice);
}

static void
wr_build_begin(struct TaskWorker_WorldRebuild* self)
{
    /* The scene the build places into: its own, with nothing drawn from it.
     * The staging pools, deferred, exactly as a staging build on the game
     * thread uses them (app_world_job.c). */
    self->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(self->scene);
    self->world = World_New();
    self->assets.ops = &k_world_rebuild_assets;
    self->assets.ud = self;
    self->builder = WorldBuilder_NewWithSource(self->world, &self->assets, self->scene, &self->varps);
    WorldBuilder_SetSceneView(self->builder, TASKWORKER_WORLD_REBUILD_VIEW);
    /* The texture wants table is the game thread's: the client notes them
     * for the models it reads. */
    self->builder->note_texture_wants = 0;
    self->builder->lowmem = self->start.lowmem;
    self->builder->lowmem_level = self->start.lowmem_level;
    self->builder->loc_occluders_off = self->start.loc_occluders_off;
    ToriDraw_SceneSetDeferredPool(self->scene, self->builder->static_pool);
    /* The build the game thread's inline implementation begins. */
    TaskWorker_WorldRebuild_BuildBegin(self->builder, &self->window);
}

/* ---- the parts ----------------------------------------------------------------------- */

enum
{
    WR_MODEL_NONE = 0,
    WR_MODEL_OWNED,
    WR_MODEL_SHARED,
    WR_MODEL_SHARED_FIRST,
    WR_MODEL_LENT,
    WR_MODEL_LENT_FIRST,
};

/* An element part's budget: a part is one block, which crosses as one message.
 * Each is made, handed over and freed before the next, so the half holds the
 * built scene plus ONE part: at 16 MB that part was the conversation's peak
 * (Civitas: 102 MB tracked at part 1, 92 at the build). 4 MB keeps it under
 * the build's own peak, and under ToriMem's big-block line, for ~2% more
 * bytes (a shared model is written again in each part that names it) and
 * about three times the round trips (Civitas: 17 parts for 5;
 * logs/taskq/civitas_mem/NOTES.md). */
#define WR_PART_BUDGET_BYTES (4u * 1024u * 1024u)

static void
wr_keyset_clear(struct WRKeySet* set)
{
    if( set->used )
        memset(set->used, 0, (size_t)set->cap);
    set->count = 0;
}

static void
wr_keyset_free(struct WRKeySet* set)
{
    ToriMem_Free(ToriMem_Assets(), set->keys);
    ToriMem_Free(ToriMem_Assets(), set->used);
    memset(set, 0, sizeof(*set));
}

/* 1 when `key` was added, 0 when the set had it. */
static int
wr_keyset_add(
    struct WRKeySet* set,
    int64_t key)
{
    uint32_t at;

    if( (set->count + 1) * 2 > set->cap )
    {
        struct WRKeySet grown;

        memset(&grown, 0, sizeof(grown));
        grown.cap = set->cap ? set->cap * 2 : 256;
        grown.keys = ToriMem_Calloc(ToriMem_Assets(), (size_t)grown.cap, sizeof(int64_t));
        grown.used = ToriMem_Calloc(ToriMem_Assets(), (size_t)grown.cap, 1);
        assert(grown.keys);
        assert(grown.used);
        for( int i = 0; i < set->cap; i++ )
            if( set->used[i] )
                (void)wr_keyset_add(&grown, set->keys[i]);
        wr_keyset_free(set);
        *set = grown;
    }
    at = wr_hash((int)(key ^ (key >> 32))) & (uint32_t)(set->cap - 1);
    while( set->used[at] )
    {
        if( set->keys[at] == key )
            return 0;
        at = (at + 1) & (uint32_t)(set->cap - 1);
    }
    set->used[at] = 1;
    set->keys[at] = key;
    set->count++;
    return 1;
}

/* One element: its record, then its model (whole, by key, or its private half
 * by key), a key's model or faces written the first time a part names it.
 * The record carries its model's content hash, taken here, on this thread
 * (toridraw_zone_key.c): the client keys its zones from it without hashing a
 * model of the scene again on the game thread. */
static void
wr_put_element(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Scene* scene,
    int element_id,
    struct WRKeySet* seen)
{
    struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, element_id);
    struct ToriDraw_SceneElement rec;
    int32_t kind = WR_MODEL_NONE;

    assert(el);
    assert(!el->dynamic);
    assert(!el->secondary_animation);
    /* Taken once: the parts' planning puts each element twice (its size,
     * then its part), and the element keeps the hash. */
    if( ToriDraw_ModelKindIsFull(el->model.kind) )
        (void)ToriDraw_SceneElementContentHash(scene, element_id);
    /* The record with no address in it: the model and the tracks travel as
     * what they are, below. */
    memcpy(&rec, el, sizeof(rec));
    memset(&rec.model, 0, sizeof(rec.model));
    rec.animation = NULL;
    rec.secondary_animation = NULL;
    rec.skeletal_animation = NULL;
    rec.posed_track = NULL;
    rec.posed_track2 = NULL;
    ToriDraw_WirePut(out, &rec, sizeof(rec));
    ToriDraw_WirePutI32(out, el->animation ? 1 : 0);
    if( el->model.kind == TORIDRAWMK_MODEL )
        kind = WR_MODEL_OWNED;
    else if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
        kind = wr_keyset_add(seen, el->model.u.shared->key) ? WR_MODEL_SHARED_FIRST : WR_MODEL_SHARED;
    else if( el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
        kind = wr_keyset_add(seen, ToriDraw_ModelLentFacesKey(el->model.u.lent) ^ (int64_t)0x4c454e54) ? WR_MODEL_LENT_FIRST
                                                                                                 : WR_MODEL_LENT;
    else
        assert(el->model.kind == TORIDRAWMK_NONE && "a scene part carries the three model kinds a build places");
    ToriDraw_WirePutI32(out, kind);
    if( kind == WR_MODEL_OWNED )
        ToriDraw_WireModelPut(out, el->model.u.model.model);
    else if( kind == WR_MODEL_SHARED || kind == WR_MODEL_SHARED_FIRST )
    {
        ToriDraw_WirePutI64(out, el->model.u.shared->key);
        if( kind == WR_MODEL_SHARED_FIRST )
            ToriDraw_WireModelPut(out, &el->model.u.shared->base);
    }
    else if( kind == WR_MODEL_LENT || kind == WR_MODEL_LENT_FIRST )
    {
        ToriDraw_WirePutI64(out, ToriDraw_ModelLentFacesKey(el->model.u.lent));
        if( kind == WR_MODEL_LENT_FIRST )
            ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
        ToriDraw_WireModelPutPrivate(out, &el->model.u.lent->base);
    }
}

/* Element part `part` (its elements [part_starts[part], part_starts[part+1])). */
static void
wr_put_element_part(
    struct ToriDraw_WireOut* out,
    struct TaskWorker_WorldRebuild* self,
    int part)
{
    struct WRKeySet seen;
    int const first = self->part_starts[part];
    int const end = part + 1 < self->element_part_count ? self->part_starts[part + 1] : self->element_count;

    memset(&seen, 0, sizeof(seen));
    ToriDraw_WirePutI32(out, 1); /* an element part */
    ToriDraw_WirePutI32(out, end - first);
    for( int i = first; i < end; i++ )
        wr_put_element(out, self->scene, self->element_ids[i], &seen);
    wr_keyset_free(&seen);
}

static void
wr_put_scene_part(
    struct ToriDraw_WireOut* out,
    struct TaskWorker_WorldRebuild* self)
{
    ToriDraw_WirePutI32(out, 2); /* the scene half */
    World_WireScenePut(out, self->world);
    painter_wire_put(out, self->builder->paint->painter);
    WorldBuilder_WireHiddenPut(out, self->builder);
}

/* After the build: the elements in list order, cut into parts by size. */
static void
wr_plan_parts(struct TaskWorker_WorldRebuild* self)
{
    struct WRKeySet seen;
    size_t part_bytes = 0;
    int cap = 64;

    self->element_count = 0;
    for( int id = self->scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL; id = self->scene->elements.nodes[id].next )
    {
        if( ToriDraw_SceneElementPool(self->scene, id) == self->builder->static_pool )
            self->element_count++;
    }
    self->element_ids = ToriMem_Alloc(ToriMem_Assets(), (size_t)(self->element_count + 1) * sizeof(int));
    assert(self->element_ids);
    self->element_count = 0;
    for( int id = self->scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL; id = self->scene->elements.nodes[id].next )
    {
        if( ToriDraw_SceneElementPool(self->scene, id) == self->builder->static_pool )
            self->element_ids[self->element_count++] = id;
    }
    /* Nothing else lives in this scene: the dynamic pool is a build's
     * reconcile and nothing more. */
    assert(ToriDraw_SceneElementLiveCount(self->scene) == self->element_count);

    self->part_starts = ToriMem_Alloc(ToriMem_Assets(), (size_t)cap * sizeof(int));
    assert(self->part_starts);
    self->part_starts[0] = 0;
    self->element_part_count = 1;
    memset(&seen, 0, sizeof(seen));
    for( int i = 0; i < self->element_count; i++ )
    {
        struct ToriDraw_WireOut count;

        ToriDraw_WireOutCount(&count);
        wr_put_element(&count, self->scene, self->element_ids[i], &seen);
        if( part_bytes > 0 && part_bytes + count.at > WR_PART_BUDGET_BYTES )
        {
            if( self->element_part_count == cap )
            {
                cap *= 2;
                self->part_starts = ToriMem_Realloc(ToriMem_Assets(), self->part_starts, (size_t)cap * sizeof(int));
                assert(self->part_starts);
            }
            self->part_starts[self->element_part_count++] = i;
            /* The new part names its keys again. */
            wr_keyset_clear(&seen);
            ToriDraw_WireOutCount(&count);
            wr_put_element(&count, self->scene, self->element_ids[i], &seen);
            self->part_bytes += (int64_t)part_bytes;
            part_bytes = 0;
        }
        part_bytes += count.at;
    }
    self->part_bytes += (int64_t)part_bytes;
    wr_keyset_free(&seen);
    {
        struct ToriDraw_WireOut count;

        ToriDraw_WireOutCount(&count);
        wr_put_scene_part(&count, self);
        self->part_bytes += (int64_t)count.at;
        self->scene_bytes = (int64_t)count.at;
        /* The scene half (Civitas: 7.6 MB) in budget-sized slices: one block
         * that size, made after the elements are freed into small holes, is
         * new memory at the heap's top (wasm: +3.1 MB on Civitas;
         * logs/taskq/civitas_mem). */
        self->scene_part_count = (int)((count.at + WR_PART_BUDGET_BYTES - 1) / WR_PART_BUDGET_BYTES);
        assert(self->scene_part_count >= 1);
    }
}

/* Part `part` as a reply block. */
static void*
wr_part_block(
    struct TaskWorker_WorldRebuild* self,
    int part)
{
    struct ToriDraw_WireOut out;
    void* block;
    double const t0 = wr_now_ms();

    assert(part >= 0);
    assert(part < self->element_part_count + self->scene_part_count);
    if( part >= self->element_part_count )
    {
        /* A slice of the scene half: the writer runs whole, the block takes
         * its window. */
        size_t const budget = WR_PART_BUDGET_BYTES;
        size_t const from = (size_t)(part - self->element_part_count) * budget;
        size_t const size =
            (size_t)self->scene_bytes - from < budget ? (size_t)self->scene_bytes - from : budget;

        block = TaskWorker_Threaded_BlockNewUninit((int)size);
        ToriDraw_WireOutWindow(&out, block, from, size);
        wr_put_scene_part(&out, self);
        assert(out.at == (size_t)self->scene_bytes);
        self->serialize_ms += wr_now_ms() - t0;
        return block;
    }
    ToriDraw_WireOutCount(&out);
    wr_put_element_part(&out, self, part);
    block = TaskWorker_Threaded_BlockNewUninit((int)out.at);
    {
        size_t const size = out.at;

        ToriDraw_WireOutInto(&out, block, size);
        wr_put_element_part(&out, self, part);
        assert(out.at == size);
    }
    self->serialize_ms += wr_now_ms() - t0;
    return block;
}

/* Before part `part` is written: a slice of the scene half frees the scene's
 * elements first (their models with them), once -- no element part is asked
 * for after it. */
static void
wr_release_elements_for(
    struct TaskWorker_WorldRebuild* self,
    int part)
{
    if( part < self->element_part_count || self->elements_released )
        return;
    ToriDraw_SceneClearPool(self->scene, self->builder->static_pool);
    self->elements_released = 1;
}

/* BUILT: the summary, and every loc config the scene placed (the gather's
 * locs the provider holds). */
static void*
wr_built_block(struct TaskWorker_WorldRebuild* self)
{
    struct TaskWorker_WorldRebuildBuilt head;
    struct WRIds placed;
    int32_t* ids;
    void* block;

    memset(&placed, 0, sizeof(placed));
    for( int i = 0; i < self->out.loc_count; i++ )
        if( CacheProvider_LocationGet(wr_provider(self), self->out.locs[i]) )
            wr_ids_add(&placed, self->out.locs[i]);
    memset(&head, 0, sizeof(head));
    head.part_count = self->element_part_count + self->scene_part_count;
    head.scene_part_first = self->element_part_count;
    head.element_count = self->element_count;
    for( int i = 0; i < self->element_count; i++ )
        if( self->element_ids[i] + 1 > head.element_id_limit )
            head.element_id_limit = self->element_ids[i] + 1;
    head.loc_count = placed.count;
    head.units = self->units;
    head.build_ms = self->build_ms;
    head.part_bytes = self->part_bytes;
    head.scene_bytes = self->scene_bytes;
    block = TaskWorker_Threaded_BlockNew((int)sizeof(head) + placed.count * (int)sizeof(int32_t));
    memcpy(block, &head, sizeof(head));
    ids = (int32_t*)((uint8_t*)block + sizeof(head));
    for( int i = 0; i < placed.count; i++ )
        ids[i] = placed.items[i];
    wr_ids_free(&placed);
    return block;
}

/* ---- GATHERED -------------------------------------------------------------------------- */

/* The faces every placement in the window's squares puts down: its loc's
 * models for its shape (the first entry when the loc lists no shapes). What
 * the build's scene grows with (TaskWorker_WorldRebuild_PeakBytes). And the
 * placements themselves. */
static int32_t
wr_placed_faces(
    struct TaskWorker_WorldRebuild* self,
    int32_t* placements)
{
    struct CacheProvider* p = wr_provider(self);
    int64_t faces = 0;

    *placements = 0;
    for( int c = 0; c < self->window.chunk_count; c++ )
    {
        struct ToriRS_MapLocs const* square = CacheProvider_MapSceneryGet(
            p, WorldAssets_MapId(self->window.chunks[c * 2], self->window.chunks[c * 2 + 1]));

        if( !square )
            continue;
        *placements += square->locs_count;
        for( int k = 0; k < square->locs_count; k++ )
        {
            struct ToriRS_MapLoc const* at = &square->locs[k];
            struct ToriRS_Location const* loc = CacheProvider_LocationGet(p, at->loc_id);
            struct ToriRS_LocationModels table;
            int entry = -1;

            if( !loc )
                continue;
            table = ToriRS_LocationModelTable(loc, self->start.lowmem.loc_low_detail_models);
            if( table.count <= 0 || !table.models )
                continue;
            for( int e = 0; e < table.count && entry < 0; e++ )
                if( !table.shapes || table.shapes[e] == at->shape_select )
                    entry = e;
            if( entry < 0 )
                entry = 0;
            for( int m = 0; m < table.lengths[entry]; m++ )
            {
                struct ToriRS_Model const* model = CacheProvider_ModelGet(p, table.models[entry][m]);

                if( model )
                    faces += model->face_count;
            }
        }
    }
    return faces > INT32_MAX ? INT32_MAX : (int32_t)faces;
}

/* A key the gather found not resident, or failed, as GATHERED names it (the kinds a
 * gather asks for: squares, underlays, flotypes, locs, models; textures are
 * the client's). */
static void
wr_missing_of(
    struct AssetKey key,
    int32_t* kind,
    int32_t* id)
{
    *id = key.id;
    if( key.kind == ASSET_KIND_MAP_TERRAIN )
        *kind = TASKWORKER_WORLD_REBUILD_MISSING_MAP_TERRAIN;
    else if( key.kind == ASSET_KIND_MAP_SCENERY )
        *kind = TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY;
    else if( key.kind == ASSET_KIND_MODEL )
        *kind = TASKWORKER_WORLD_REBUILD_MISSING_MODEL;
    else if( key.kind == ASSET_KIND_REF_TABLE )
        *kind = TASKWORKER_WORLD_REBUILD_MISSING_REF_TABLE;
    else
    {
        if( key.kind != ASSET_KIND_CONFIG )
            TORIRS_ERR("world_rebuild_worker: a gathered key of kind %d id %d variant %d\n", key.kind, key.id, key.variant);
        assert(key.kind == ASSET_KIND_CONFIG);
        if( key.variant == ASSET_CONFIG_UNDERLAY )
            *kind = TASKWORKER_WORLD_REBUILD_MISSING_UNDERLAY;
        else if( key.variant == ASSET_CONFIG_FLOTYPE )
            *kind = TASKWORKER_WORLD_REBUILD_MISSING_FLOTYPE;
        else
        {
            assert(key.variant == ASSET_CONFIG_LOC);
            *kind = TASKWORKER_WORLD_REBUILD_MISSING_LOC;
        }
    }
}

static void*
wr_gathered_block(struct TaskWorker_WorldRebuild* self)
{
    struct TaskWorker_WorldRebuildGathered head;
    struct WorldLoadGatherOut const* out = &self->out;
    struct ToriPlatform_WorkerIOExecStats const now = ToriPlatform_WorkerIOExec_Stats(self->runner->exec);
    int32_t* at;
    void* block;
    int const n = out->not_resident_count * 2 + out->texture_count + out->seq_count + out->failed_count * 2;

    memset(&head, 0, sizeof(head));
    head.missing_count = out->not_resident_count;
    head.texture_count = out->texture_count;
    head.seq_count = out->seq_count;
    head.failed_count = out->failed_count;
    head.store_reads = (int32_t)(now.reads - self->exec_t0.reads);
    head.squares = self->window.chunk_count;
    head.locs = out->loc_count;
    head.models = out->model_count;
    for( int i = 0; i < out->model_count; i++ )
    {
        struct ToriRS_Model const* model = CacheProvider_ModelGet(wr_provider(self), out->models[i]);

        if( model )
            head.model_faces += model->face_count;
    }
    head.placed_faces = wr_placed_faces(self, &head.placements);
    block = TaskWorker_Threaded_BlockNew((int)sizeof(head) + n * (int)sizeof(int32_t));
    memcpy(block, &head, sizeof(head));
    at = (int32_t*)((uint8_t*)block + sizeof(head));
    for( int i = 0; i < out->not_resident_count; i++ )
    {
        wr_missing_of(out->not_resident[i], &at[0], &at[1]);
        at += 2;
    }
    for( int i = 0; i < out->texture_count; i++ )
        *at++ = out->textures[i];
    for( int i = 0; i < out->seq_count; i++ )
        *at++ = out->seqs[i];
    for( int i = 0; i < out->failed_count; i++ )
    {
        wr_missing_of(out->failed[i], &at[0], &at[1]);
        at += 2;
    }
    return block;
}

/* TORIRS_REBUILD_TIMING: one GATHER's reads and time. */
static void
wr_gather_report(struct TaskWorker_WorldRebuild* self)
{
    struct ToriPlatform_WorkerIOExecStats const now = ToriPlatform_WorkerIOExec_Stats(self->runner->exec);

    if( self->start.timing )
        TORIRS_REPORT(
            "world_rebuild_worker: gather zone=%d,%d round=%d reads=%u read_rounds=%u not_resident=%u "
            "total=%.1fms missing=%d failed=%d models=%d locs=%d\n",
            self->start.zone_x,
            self->start.zone_z,
            self->gather_rounds,
            now.reads - self->exec_t0.reads,
            self->runner->read_passes - self->read_passes_t0,
            now.not_resident - self->exec_t0.not_resident,
            wr_now_ms() - self->gather_t0_ms,
            self->out.not_resident_count,
            self->out.failed_count,
            self->out.model_count,
            self->out.loc_count);
    self->gather_rounds++;
}

static void
wr_trim_release(struct TaskWorker_WorldRebuild* self)
{
    if( !self->trim_held )
        return;
    CacheProvider_TrimRelease(wr_provider(self));
    self->trim_held = 0;
}

/* ---- the protothread ------------------------------------------------------------------- */

static int
TaskWorker_WorldRebuild_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_WorldRebuild* self = (struct TaskWorker_WorldRebuild*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);

    /* GATHER, as often as it is asked: the game thread's gather over the
     * program's runner, which reads only the persisted store. */
    for( ;; )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        if( TaskWorker_MessageOp(in) != TASKWORKER_WORLD_REBUILD_GATHER )
            break;
        /* Asked again after a GATHERED that had everything: gather again. */
        wr_trim_release(self);
        self->runner = TaskWorker_ProgramRunner(in, &self->profile);
        WorldLoadGatherOut_Reset(&self->out);
        memset(&self->report, 0, sizeof(self->report));
        self->exec_t0 = ToriPlatform_WorkerIOExec_Stats(self->runner->exec);
        self->read_passes_t0 = self->runner->read_passes;
        self->gather_t0_ms = wr_now_ms();
        self->gather = TaskWorker_WorldRebuild_Gather(
            self->runner->provider, self->runner->queue, &self->window, &self->report, &self->out);
        (void)ToriRS_TaskQueue_AddParallelPoolSubTask(self->runner->queue, self->gather, &self->gather_join);
        TASKWORKER_RUNNER_AWAIT(&self->pt, in, &self->gather_join);
        self->gather = NULL;
        assert(self->out.done);
        /* Everything was resident: the client builds next, from what this
         * gather left in the provider. */
        if( self->out.not_resident_count == 0 )
        {
            CacheProvider_TrimHold(wr_provider(self));
            self->trim_held = 1;
        }
        wr_gather_report(self);
        TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_GATHERED, wr_gathered_block(self));
    }

    /* BUILD: the facts, then the game thread's build, a slice at a time. */
    assert(TaskWorker_MessageOp(in) == TASKWORKER_WORLD_REBUILD_BUILD);
    assert(self->trim_held && "BUILD follows a GATHERED that had everything");
    /* What the build reads or adds from here is held against an insert's
     * eviction (CacheProviderBudgets). */
    CacheProvider_BudgetMark(wr_provider(self));
    wr_build_begin(self);
    wr_take_facts(self);
    for( ;; )
    {
        double const t0 = wr_now_ms();
        int const done = WorldBuilder_BuildStep(self->builder, wr_build_spent, io);

        self->build_ms += wr_now_ms() - t0;
        self->units = self->builder->build.units;
        if( done )
            break;
        TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
    }
    {
        double const t0 = wr_now_ms();

        wr_plan_parts(self);
        self->plan_ms = wr_now_ms() - t0;
        if( self->start.timing )
            TORIRS_REPORT(
                "world_rebuild_worker: built zone=%d,%d elements=%d parts=%d part_bytes=%lld build=%.1fms plan=%.1fms\n",
                self->start.zone_x,
                self->start.zone_z,
                self->element_count,
                self->element_part_count + self->scene_part_count,
                (long long)self->part_bytes,
                self->build_ms,
                wr_now_ms() - t0);
    }
    TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_BUILT, wr_built_block(self));
    /* After the build nothing reads a record (the parts are the scene's and
     * the World's own copies): the provider may trim again, and the facts and
     * the gather's lists go. */
    wr_trim_release(self);
    /* What the provider keeps between builds is its budgets' worth (the
     * records this build read are the most recent), not the whole scene:
     * the next build's peak sits on top of it (TaskWorker_RunnerBudgets). */
    CacheProvider_TrimDerivedCaches(wr_provider(self));
    WorldLoadGatherOut_Reset(&self->out);
    wr_map_free(&self->textures, wr_texture_free);
    wr_map_free(&self->texture_sd, NULL);
    self->ahead_part = 0;

    /*
     * PART i, as asked; the World and the builder are held until DONE. The
     * element parts come first, the scene half's slices last (the client's
     * order): the elements and their models are freed before the first slice
     * is written, which reads only the World, so the slices reuse their
     * memory instead of adding to it. The client asks for the parts in order,
     * so after each reply -- once it has gone, a yield later -- the next part
     * is serialized while the client reads this one, and is the reply when
     * its PART comes. A PART for any other part (a test placement's restart
     * replays from 0, in a fresh half) is serialized then.
     */
    for( ;; )
    {
        PT_YIELD(&self->pt);
        if( !self->ahead && self->ahead_part >= 0 &&
            self->ahead_part < self->element_part_count + self->scene_part_count )
        {
            wr_release_elements_for(self, self->ahead_part);
            self->ahead = wr_part_block(self, self->ahead_part);
        }
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        if( TaskWorker_MessageOp(in) != TASKWORKER_WORLD_REBUILD_PART )
            break;
        {
            int size;
            int32_t part;
            void* block;
            void const* message = TaskWorker_Message(in, &size);

            assert(size == (int)sizeof(part));
            memcpy(&part, message, sizeof(part));
            /* After the scene half, no element part: its elements are gone. */
            assert(!self->elements_released || part >= self->element_part_count);
            if( self->ahead && self->ahead_part == part )
                block = self->ahead;
            else
            {
                TaskWorker_Threaded_BlockFree(self->ahead);
                wr_release_elements_for(self, part);
                block = wr_part_block(self, part);
            }
            self->ahead = NULL;
            self->ahead_part = part + 1;
            TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_PART_BYTES, block);
        }
    }
    TaskWorker_Threaded_BlockFree(self->ahead);
    self->ahead = NULL;
    self->ahead_part = -1;
    assert(TaskWorker_MessageOp(in) == TASKWORKER_WORLD_REBUILD_DONE);
    if( self->start.timing )
        TORIRS_REPORT(
            "world_rebuild_worker: done zone=%d,%d serialize=%.2fms plan=%.2fms part_bytes=%lld\n",
            self->start.zone_x,
            self->start.zone_z,
            self->serialize_ms,
            self->plan_ms,
            (long long)self->part_bytes);
    TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_ENDED, NULL);

    PT_END(&self->pt);
}

static void
TaskWorker_WorldRebuild_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_WorldRebuild* self = (struct TaskWorker_WorldRebuild*)task_base;

    /* A part serialized ahead and never asked for (closed mid-conversation). */
    TaskWorker_Threaded_BlockFree(self->ahead);
    self->ahead = NULL;
    /* A gather still running (the conversation closed, or the program ends):
     * off the runner's queue, its loads left to end on their own. */
    if( self->gather )
    {
        assert(self->gather_join > 0);
        TaskWorldLoad_Cancel(self->runner->queue, self->gather);
        self->gather = NULL;
    }
    assert(self->gather_join == 0);
    wr_trim_release(self);
    WorldLoadGatherOut_Reset(&self->out);
    /* The built scene first: its elements hold models the scene frees. */
    if( self->builder )
    {
        if( WorldBuilder_BuildActive(self->builder) )
            WorldBuilder_BuildAbort(self->builder);
        WorldBuilder_Free(self->builder);
    }
    if( self->world )
    {
        /* The scene's elements go with the scene. */
        World_Free(self->world);
    }
    if( self->scene )
        ToriDraw_SceneFree(self->scene);
    /* The world's arena was retired by World_Free onto THIS thread's list
     * (world.c: the retired list is per thread); with its scene gone nothing
     * of it can be freed later, so this thread reaps it now -- a worker thread
     * has no frame floor that would. */
    World_ArenasReap();
    /* The lighting's normals pool is this thread's: a worker thread's would
     * outlive the build. */
    ToriDraw_NormalsPoolDrain();
    wr_map_free(&self->textures, wr_texture_free);
    wr_map_free(&self->texture_sd, NULL);
    ToriMem_Free(ToriMem_Assets(), self->element_ids);
    ToriMem_Free(ToriMem_Assets(), self->part_starts);
    ToriMem_Free(ToriMem_Assets(), self->varp_values);
    ToriMem_Free(ToriMem_Assets(), self->varp_high_ids);
    ToriMem_Free(ToriMem_Assets(), self->varbits);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_WorldRebuild_VTable = {
    .run = TaskWorker_WorldRebuild_Run,
    .free = TaskWorker_WorldRebuild_Free,
};

static struct ToriRS_Task*
TaskWorker_WorldRebuild_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_WorldRebuild* self;
    struct TaskWorker_WorldRebuildVarbit const* varbits;
    uint8_t const* tail;

    assert(start_bytes);
    assert(start_size >= (int)sizeof(self->start));
    assert(inbox_out);
    /* The build reads toridraw's tables (the minimap's colours through
     * ToriDraw_Hsl16ToRgb): a worker module that never made them
     * (ToriDraw_Init) builds a world with a black minimap and no error. A
     * mid grey, which no made table answers with 0. */
    assert(ToriDraw_Hsl16ToRgb(64) != 0 && "toridraw's tables are not made on this worker (ToriDraw_Init)");
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    memcpy(&self->start, start_bytes, sizeof(self->start));
    self->profile = TaskWorker_WireProfile_Bind(&self->start.profile);
    assert(start_size == (int)sizeof(self->start) + self->start.varp_count * (int)sizeof(int32_t) +
                             self->start.varbit_count * (int)sizeof(struct TaskWorker_WorldRebuildVarbit) +
                             self->start.varp_high_count * (int)sizeof(int32_t));
    (void)start_size;
    tail = (uint8_t const*)start_bytes + sizeof(self->start);

    /* The varps the build resolves multilocs against: the values the client
     * took at the REBUILD, over its varbit table (VarPManager_GetVarbit's
     * reads: the values, the varbit bounds, the readbit masks). */
    memset(&self->varps, 0, sizeof(self->varps));
    self->varps.varp_count = self->start.varp_count;
    self->varps.varp_direct_count = self->start.varp_direct_count;
    self->varps.varp_high_count = self->start.varp_high_count;
    self->varps.varbit_count = self->start.varbit_count;
    if( self->start.varp_count > 0 )
    {
        self->varp_values = ToriMem_Alloc(ToriMem_Assets(), (size_t)self->start.varp_count * sizeof(int32_t));
        assert(self->varp_values);
        memcpy(self->varp_values, tail, (size_t)self->start.varp_count * sizeof(int32_t));
    }
    self->varps.var = (int*)self->varp_values;
    varbits = (struct TaskWorker_WorldRebuildVarbit const*)(tail + (size_t)self->start.varp_count * sizeof(int32_t));
    if( self->start.varbit_count > 0 )
    {
        self->varbits = ToriMem_Calloc(ToriMem_Assets(), (size_t)self->start.varbit_count, sizeof(*self->varbits));
        assert(self->varbits);
        for( int i = 0; i < self->start.varbit_count; i++ )
        {
            struct TaskWorker_WorldRebuildVarbit vb;

            memcpy(&vb, &varbits[i], sizeof(vb));
            self->varbits[i].basevar = vb.basevar;
            self->varbits[i].startbit = vb.startbit;
            self->varbits[i].endbit = vb.endbit;
        }
    }
    self->varps.varbit_types = self->varbits;
    /* The wide ids, after the varbits. No declared bits: an undeclared direct
     * slot was never written, so it reads 0 here as it would by id. */
    if( self->start.varp_high_count > 0 )
    {
        self->varp_high_ids =
            ToriMem_Alloc(ToriMem_Assets(), (size_t)self->start.varp_high_count * sizeof(int32_t));
        assert(self->varp_high_ids);
        memcpy(self->varp_high_ids,
               (uint8_t const*)varbits +
                   (size_t)self->start.varbit_count * sizeof(struct TaskWorker_WorldRebuildVarbit),
               (size_t)self->start.varp_high_count * sizeof(int32_t));
    }
    self->varps.varp_high_ids = self->varp_high_ids;
    memcpy(self->varps.readbit, self->start.readbit, sizeof(self->varps.readbit));

    /* The window, as the shared gather and build take it. An encrypted
     * square's loc key is the scenery load's own read (TORIRS_IOK_MAP_KEY),
     * answered by the runner's executor from the persisted key store. */
    assert(self->start.chunk_count >= 0);
    assert(self->start.chunk_count <= TASKWORKER_WORLD_REBUILD_MAX_CHUNKS);
    self->window.kind = self->start.kind;
    self->window.zone_x = self->start.zone_x;
    self->window.zone_z = self->start.zone_z;
    self->window.scene_size = self->start.scene_size;
    self->window.chunks = (int const*)self->start.chunks;
    self->window.chunk_count = self->start.chunk_count;
    self->window.zones = self->start.kind == WORLD_BUILD_INSTANCE ? self->start.zones : NULL;
    /* Textures are the client's facts (the scene that draws them is the game
     * thread's): the gather lists them and loads none. */
    self->out.textures_listed = 1;

    self->half.task.vtable = &TaskWorker_WorldRebuild_VTable;
    strcpy(self->half.task.name, "TaskWorker_WorldRebuild");
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

/* Everything a build reads lazily from the environment or builds once, read
 * on the game thread before the worker thread starts. */
static void
TaskWorker_WorldRebuild_Prepare(void)
{
    WorldBuilder_PrepareStatics();
    ToriDraw_PrepareStatics();
}

struct TaskWorker_Type const TaskWorker_Threaded_WorldRebuild_Type = {
    .name = "TaskWorker_Threaded_WorldRebuild",
    /* One half holds the conversation: it keeps what it gathered and the
     * scene it built from one message to the next. */
    .conversation = TASKWORKER_STATEFUL,
    /* The OPEN's figure, before the gather has counted the scene: the largest
     * scene's (Civitas illa Fortis: logs/taskq/rebuild_worker_web/NOTES.md),
     * within the worker's 128 MB with room beside it. The client lowers it to
     * the scene's own on GATHERED (TaskWorker_WorldRebuild_PeakBytes,
     * TaskWorker_Threaded_Readmit). */
    .peak_bytes = 112u * 1024u * 1024u,
    .create = TaskWorker_WorldRebuild_Create,
    .prepare = TaskWorker_WorldRebuild_Prepare,
};

/*
 * TaskWorker_Inline_WorldRebuild: the world job's own sliced build on the game
 * thread (v3's background build: the gather and the staged, sliced build of
 * app/app_world_job.c, TaskWorker_Inline_WorldRebuild_*: the gather and the
 * build's begin this half calls, taskworker_world_rebuild_work.c), which the
 * world job runs itself when TaskWorker_ClientChoose says INLINE, or a
 * threaded conversation ends LOST or is refused at its readmission. It needs
 * the App, so it is not opened through TaskWorker_Inline_Open: the row only
 * names it.
 */
struct TaskWorker_InlineType const TaskWorker_Inline_WorldRebuild_Type = {
    .name = "TaskWorker_Inline_WorldRebuild",
    .create = NULL,
};
