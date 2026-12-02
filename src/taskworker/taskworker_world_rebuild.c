/*
 * TaskWorker_WorldRebuild: the client's message functions and the worker half.
 * See taskworker_world_rebuild.h. Nothing here names the App, the provider or
 * the game thread's scene: the worker half reads its store, builds in a World
 * and a ToriDraw_Scene of its own, and speaks in blocks.
 */
#include "taskworker/taskworker_world_rebuild.h"

#include "engine/torirs_flotype_from_rscache.h"
#include "engine/torirs_location_from_rscache.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/torirs_model_from_rscache.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_asset_source.h"
#include "engine/world_builder/world_builder.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "varp/varp_manager.h"
#include "world/world.h"
#include "world/world_wire.h"

#include "filelist.h"
#include "reference_table.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- the admission figure ---------------------------------------------------------- */

/* Fitted to the worker cap's peak (tracked bytes, native) of twelve scenes
 * (logs/taskq/rebuild_worker_web/NOTES.md): the build's scene grows with the
 * faces it places, about 11 MB per million, on a floor of the World, the
 * terrain and the program's kept caches; Civitas 83.2 MB at 4.72 M faces,
 * Varrock 59.0 at 3.09 M, open land 36.9 at 1.32 M, a scene of mostly
 * terrain 43.9 at 0.69 M. The figure is the upper envelope (40 MB + 12 bytes
 * a face covers every scene) plus 8 MB for what the browser's module adds
 * (dlmalloc, its 4 MB growth step): Civitas 102 MB, Varrock 83, open land 63,
 * within the worker's 128 MB. */
#define WR_PEAK_FLOOR_BYTES ((size_t)48u * 1024u * 1024u)
#define WR_PEAK_PER_PLACED_FACE_BYTES ((size_t)12u)

size_t
TaskWorker_WorldRebuild_PeakBytes(struct TaskWorker_WorldRebuildGathered const* counts)
{
    assert(counts);
    assert(counts->placed_faces >= 0);
    return WR_PEAK_FLOOR_BYTES + (size_t)counts->placed_faces * WR_PEAK_PER_PLACED_FACE_BYTES;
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
    assert(size == (int)sizeof(out->head) +
                       (out->head.missing_count * 2 + out->head.texture_count + out->head.seq_count) *
                           (int)sizeof(int32_t));
    out->missing = (int32_t const*)(reply + sizeof(out->head));
    out->textures = out->missing + out->head.missing_count * 2;
    out->seqs = out->textures + out->head.texture_count;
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
wr_ids_clear(struct WRIds* s)
{
    s->count = 0;
}

static void
wr_ids_free(struct WRIds* s)
{
    ToriMem_Free(ToriMem_Assets(), s->items);
    memset(s, 0, sizeof(*s));
}

/* ---- a decoded config group, kept by the program ------------------------------------ */

struct WRGroup
{
    /* The members, in one block (RSCache_FileListNewFromDecodeShared): the
     * loc group is 63,476 members of ~35 bytes, which as their own
     * allocations cost a header each, and the decompressed group they were
     * split from is not kept. */
    struct RSCache_FileList* files;
    char* blob;
    /* file id -> index in `files`, -1 where the group has none. */
    int* index_of;
    int id_limit;
};

static void
wr_group_free(void* p)
{
    struct WRGroup* group = p;

    if( group->files )
        RSCache_FileListFreeShared(group->files, group->blob);
    ToriMem_Free(ToriMem_Assets(), group->index_of);
    ToriMem_Free(ToriMem_Assets(), group);
}

static int
wr_group_index(
    struct WRGroup const* group,
    int file_id)
{
    if( file_id < 0 || file_id >= group->id_limit )
        return -1;
    return group->index_of[file_id];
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
    int32_t* varp_values;
    struct VarBitType* varbits;

    /* On-disk tables. */
    int table_maps;
    int table_configs;
    int table_models;
    /* Where loc records live (RSCache_RecordAddressFor). */
    int loc_group_table;
    int loc_group_shift;
    int loc_file_mask;

    /* What the store gave, decoded, by id; NULL values: looked for, absent. */
    struct WRMap terrain;
    struct WRMap scenery;
    struct WRMap underlays;
    struct WRMap overlays;
    struct WRMap locs;
    struct WRMap models;
    /* The client's facts (BUILD). */
    struct WRMap textures;
    struct WRMap texture_sd;
    struct WRMap seq_present;
    /* A sharded loc table's groups, this half's (wr_keep_group). */
    struct WRMap own_groups;

    /* The gather's working sets. */
    struct WRIds want_underlays;
    struct WRIds want_overlays;
    struct WRIds want_locs;
    struct WRIds want_models;
    struct WRIds want_textures;
    struct WRIds want_seqs;
    struct WRIds want_groups;
    int32_t* missing;
    int missing_count;
    int missing_cap;
    int i;
    int c;
    int mx;
    int mz;
    int before;
    int pass;
    int group_read;
    int read_table;
    int read_archive;
    int store_reads;
    /* The maps' reference table this GATHER reads by (the program's). */
    struct RSCache_ReferenceTable* ref_maps;
    /* Read rounds (asks awaited together) this GATHER, and the asks of the
     * round being made. */
    int store_rounds;
    /* The harness's batch count at this GATHER's start. */
    int batches_t0;
    int round_asks;
    /* What each slot of the round was asked for: (what, x, z) per slot. */
    int32_t* round_keys;
    int round_cap;
    int round_at;
    int round_size;
    int squares;
    /* Measured (TORIRS_REBUILD_TIMING): this GATHER's start, the read out's
     * start, and the time spent waiting on the store this GATHER. */
    double gather_t0_ms;
    double read_t0_ms;
    double store_wait_ms;
    int gather_rounds;

    /* The gathered records were freed: the models and the squares' locs once
     * the build left SCENERY (their last reader), the rest at BUILT. */
    int models_released;
    int records_released;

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

static void
wr_missing(
    struct TaskWorker_WorldRebuild* self,
    int kind,
    int id)
{
    if( self->missing_count == self->missing_cap )
    {
        self->missing_cap = self->missing_cap ? self->missing_cap * 2 : 64;
        self->missing = ToriMem_Realloc(
            ToriMem_Assets(), self->missing, (size_t)self->missing_cap * 2 * sizeof(int32_t));
        assert(self->missing);
    }
    self->missing[self->missing_count * 2] = kind;
    self->missing[self->missing_count * 2 + 1] = id;
    self->missing_count++;
}

/* ---- the half's asset source ------------------------------------------------------- */

/* Each asks its record of a half that still holds it: a released map reads
 * as "absent", which would place nothing instead of failing. */
static struct ToriRS_Location*
wras_location(
    void* ud,
    int loc_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->locs, loc_id);
}

static struct ToriRS_MapTerrain*
wras_map_terrain(
    void* ud,
    int map_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->terrain, map_id);
}

static struct ToriRS_MapLocs*
wras_map_scenery(
    void* ud,
    int map_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->models_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->scenery, map_id);
}

static struct ToriRS_Flotype*
wras_flotype(
    void* ud,
    int flo_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->overlays, flo_id);
}

static struct ToriRS_Flotype*
wras_underlay(
    void* ud,
    int underlay_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->underlays, underlay_id);
}

static struct ToriRS_Texture*
wras_texture(
    void* ud,
    int texture_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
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

    assert(!((struct TaskWorker_WorldRebuild*)ud)->records_released);
    if( !wr_map_find(&((struct TaskWorker_WorldRebuild*)ud)->texture_sd, texture_id, &value) )
        return true;
    return value != NULL;
}

static struct ToriRS_Model*
wras_model(
    void* ud,
    int model_id)
{
    assert(!((struct TaskWorker_WorldRebuild*)ud)->models_released);
    return wr_map_get(&((struct TaskWorker_WorldRebuild*)ud)->models, model_id);
}

static struct RSCache const*
wras_profile(void* ud)
{
    return &((struct TaskWorker_WorldRebuild*)ud)->start.profile;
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

/* ---- store reads, decoded ------------------------------------------------------------ */

/* The container read slot `slot` found, as an archive (data copied), or
 * NULL. */
static struct RSCache_Dat2DiskArchive*
wr_read_archive(
    struct TaskWorker_WorldRebuild* self,
    int slot,
    int table,
    int archive_id)
{
    struct RSCache_Dat2DiskArchive* archive;
    int size;
    void const* bytes = TaskWorker_StoreBytesAt(&self->half.inbox, slot, &size);

    if( !bytes || size <= 0 )
        return NULL;
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->table_id = table;
    archive->archive_id = archive_id;
    return archive;
}

/* Decode the reference table read slot `slot` found, and keep it. */
static void
wr_keep_ref_table(
    struct TaskWorker_WorldRebuild* self,
    int slot,
    int table)
{
    struct RSCache_Dat2DiskArchive* archive = wr_read_archive(self, slot, 255, table);
    struct RSCache_ReferenceTable* decoded;

    if( !archive )
        return;
    if( RSCache_ArchiveDecryptDecompress(archive, NULL) )
    {
        decoded = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
        if( decoded )
            TaskWorker_ProgramKeepRefTable(self->half.inbox.program, table, decoded);
    }
    RSCache_Dat2DiskArchiveFree(archive);
}

/* The XTEA key the executor would decrypt (5, archive_id) with
 * (RSCache_XteaConfigFindKey), or for the loc read of a square, the one its
 * square holds unbound; NULL for none. */
static uint32_t*
wr_square_key(
    struct TaskWorker_WorldRebuild* self,
    int map_x,
    int map_z,
    int archive_id,
    int locs)
{
    for( int i = 0; i < self->start.key_count; i++ )
        if( self->start.keys[i].group == archive_id )
            return (uint32_t*)self->start.keys[i].key;
    if( !locs )
        return NULL;
    for( int i = 0; i < self->start.key_count; i++ )
        if( self->start.keys[i].group < 0 && self->start.keys[i].map_x == map_x && self->start.keys[i].map_z == map_z )
            return (uint32_t*)self->start.keys[i].key;
    return NULL;
}

static int
wr_map_archive_id(
    struct RSCache_ReferenceTable* table,
    int map_x,
    int map_z,
    int want_locs)
{
    char name[16];
    int name_hash;
    int region_id;

    snprintf(name, sizeof(name), want_locs ? "l%d_%d" : "m%d_%d", map_x, map_z);
    name_hash = RSCache_ArchiveNameHashDat2(name);
    for( int i = 0; i < table->archive_count; i++ )
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    region_id = RSCache_MapSquareId(map_x, map_z);
    if( region_id >= 0 && region_id < table->archive_count && RSCache_ReferenceTableHasArchive(table, region_id) )
        return region_id;
    return -1;
}

/* The square's terrain from read slot `slot`, as the provider's loader
 * decodes it; 0 when the store did not have it. */
static int
wr_decode_terrain(
    struct TaskWorker_WorldRebuild* self,
    int slot,
    int map_x,
    int map_z,
    int archive_id)
{
    struct RSCache_ReferenceTable* table = self->ref_maps;
    struct RSCache_Dat2DiskArchive* archive = wr_read_archive(self, slot, self->table_maps, archive_id);
    struct RSCache_MapTerrain* terrain;

    if( !archive )
        return 0;
    if( !RSCache_ArchiveDecryptDecompress(archive, wr_square_key(self, map_x, map_z, archive_id, 0)) ||
        !RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return 0;
    }
    terrain = RSCache_MapTerrainNewFromArchiveProfileFlags(
        archive, map_x, map_z, &self->start.profile, RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP);
    RSCache_Dat2DiskArchiveFree(archive);
    if( terrain )
    {
        RSCache_MapTerrainFixup(terrain, map_x, map_z);
        wr_map_put(&self->terrain, WorldAssets_MapId(map_x, map_z), ToriRS_MapTerrainFromRSCache(map_x, map_z, terrain));
        RSCache_MapTerrainFree(terrain);
    }
    else
        wr_map_put(&self->terrain, WorldAssets_MapId(map_x, map_z), NULL);
    return 1;
}

static int
wr_decode_scenery(
    struct TaskWorker_WorldRebuild* self,
    int slot,
    int map_x,
    int map_z,
    int archive_id)
{
    struct RSCache_ReferenceTable* table = self->ref_maps;
    struct RSCache_Dat2DiskArchive* archive = wr_read_archive(self, slot, self->table_maps, archive_id);
    struct RSCache_FileList* files = NULL;
    struct RSCache_MapLocs* locs;
    char* data;
    int size;

    if( !archive )
        return 0;
    if( !RSCache_ArchiveDecryptDecompress(archive, wr_square_key(self, map_x, map_z, archive_id, 1)) ||
        !RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        /* A key that does not open it is as good as no record: the game
         * thread's load says why. */
        return 0;
    }
    data = archive->data;
    size = archive->data_size;
    if( archive->file_count >= 2 )
    {
        files = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( !files || files->file_count < 2 )
        {
            RSCache_FileListFree(files);
            RSCache_Dat2DiskArchiveFree(archive);
            return 0;
        }
        data = files->files[1];
        size = files->file_sizes[1];
    }
    locs = RSCache_MapLocsNewDecode(data, size);
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    if( !locs )
        return 0;
    locs->chunk_mapx = map_x;
    locs->chunk_mapz = map_z;
    wr_map_put(&self->scenery, WorldAssets_MapId(map_x, map_z), ToriRS_MapLocsFromRSCache(locs));
    RSCache_MapLocsFree(locs);
    return 1;
}

/* The program's key for a kept group: on-disk table and group. */
static uint32_t
wr_group_key(
    int table,
    int group_id)
{
    assert(table >= 0);
    assert(table < 256);
    assert(group_id >= 0);
    assert(group_id < 65536);
    return 0x57000000u | ((uint32_t)table << 16) | (uint32_t)group_id;
}

/* Split the config group read slot `slot` found and keep it. */
static void
wr_keep_group(
    struct TaskWorker_WorldRebuild* self,
    int slot,
    int table,
    int group_id)
{
    struct RSCache_ReferenceTable* ref = TaskWorker_ProgramRefTable(self->half.inbox.program, table);
    struct RSCache_Dat2DiskArchive* archive = wr_read_archive(self, slot, table, group_id);
    struct WRGroup* group;

    if( !archive || !ref )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return;
    }
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) || !RSCache_Dat2DiskArchiveInitMetadataFromTable(ref, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return;
    }
    group = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*group));
    assert(group);
    group->files = RSCache_FileListNewFromDecodeShared(archive->data, archive->data_size, archive->file_count, &group->blob);
    if( !group->files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        wr_group_free(group);
        return;
    }
    for( int i = 0; i < archive->file_count; i++ )
    {
        int const id = archive->file_ids ? archive->file_ids[i] : i;
        if( id + 1 > group->id_limit )
            group->id_limit = id + 1;
    }
    group->index_of = ToriMem_Alloc(ToriMem_Assets(), (size_t)(group->id_limit > 0 ? group->id_limit : 1) * sizeof(int));
    assert(group->index_of);
    for( int i = 0; i < group->id_limit; i++ )
        group->index_of[i] = -1;
    for( int i = 0; i < archive->file_count && i < group->files->file_count; i++ )
        group->index_of[archive->file_ids ? archive->file_ids[i] : i] = i;
    /* The members are in the group's one block: the archive goes. */
    RSCache_Dat2DiskArchiveFree(archive);
    /* The configs table's few groups (underlays, overlays, OldSchool's locs)
     * are the program's, decoded once; a sharded loc table's (RS2, one group
     * per 256 locs) are this half's, so its many shards never fill the
     * program's slots. */
    if( table == self->table_configs )
        TaskWorker_ProgramKeep(self->half.inbox.program, wr_group_key(table, group_id), group, wr_group_free);
    else
        wr_map_put(&self->own_groups, group_id, group);
}

static struct WRGroup*
wr_group(
    struct TaskWorker_WorldRebuild* self,
    int table,
    int group_id)
{
    if( table == self->table_configs )
        return TaskWorker_ProgramKept(self->half.inbox.program, wr_group_key(table, group_id));
    return wr_map_get(&self->own_groups, group_id);
}

static void
wr_decode_underlay(
    struct TaskWorker_WorldRebuild* self,
    struct WRGroup* group,
    int id)
{
    int const at = wr_group_index(group, id);
    struct RSCache_Dat2ConfigUnderlay* underlay;

    if( at < 0 )
    {
        wr_map_put(&self->underlays, id, NULL);
        return;
    }
    underlay = RSCACHE_MALLOC(sizeof(*underlay));
    assert(underlay);
    RSCache_Dat2ConfigUnderlayDecodeInplaceFlags(
        underlay, group->files->files[at], group->files->file_sizes[at], RSCache_Dat2ConfigFloFlags(&self->start.profile));
    underlay->_id = id;
    wr_map_put(&self->underlays, id, ToriRS_FlotypeFromRSCacheUnderlay(id, underlay));
    RSCache_Dat2ConfigUnderlayFree(underlay);
}

static void
wr_decode_overlay(
    struct TaskWorker_WorldRebuild* self,
    struct WRGroup* group,
    int id)
{
    int const at = wr_group_index(group, id);
    struct RSCache_Dat2ConfigOverlay* overlay;

    if( at < 0 )
    {
        wr_map_put(&self->overlays, id, NULL);
        return;
    }
    overlay = RSCACHE_MALLOC(sizeof(*overlay));
    assert(overlay);
    RSCache_Dat2ConfigOverlayDecodeInplaceFlags(
        overlay, group->files->files[at], group->files->file_sizes[at], RSCache_Dat2ConfigFloFlags(&self->start.profile));
    overlay->_id = id;
    wr_map_put(&self->overlays, id, ToriRS_FlotypeFromRSCacheOverlay(id, overlay));
    RSCache_Dat2ConfigOverlayFree(overlay);
}

static void
wr_decode_loc(
    struct TaskWorker_WorldRebuild* self,
    struct WRGroup* group,
    int loc_id)
{
    int const file = self->loc_group_shift ? (loc_id & self->loc_file_mask) : loc_id;
    int const at = wr_group_index(group, file);
    struct RSCache_Dat2ConfigLoc* rs;

    if( at < 0 )
    {
        wr_map_put(&self->locs, loc_id, NULL);
        return;
    }
    rs = RSCache_Dat2ConfigLocNewDecodeProfile(&self->start.profile, group->files->files[at], group->files->file_sizes[at]);
    if( !rs )
    {
        wr_map_put(&self->locs, loc_id, NULL);
        return;
    }
    rs->_id = loc_id;
    wr_map_put(&self->locs, loc_id, ToriRS_LocationFromRSCacheDat2(loc_id, rs));
    RSCache_Dat2ConfigLocFree(rs);
}

static int
wr_loc_group_of(
    struct TaskWorker_WorldRebuild* self,
    int loc_id)
{
    return self->loc_group_shift ? (loc_id >> self->loc_group_shift) : RSCACHE_DAT2_CONFIG_KIND_LOCS;
}

static void
wr_decode_model(
    struct TaskWorker_WorldRebuild* self,
    int model_id,
    struct RSCache_Dat2DiskArchive* archive)
{
    struct RSCache_Model* model;

    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        wr_map_put(&self->models, model_id, NULL);
        return;
    }
    model = RSCache_ModelNewDecode((uint8_t*)archive->data, archive->data_size);
    RSCache_Dat2DiskArchiveFree(archive);
    wr_map_put(&self->models, model_id, model ? ToriRS_ModelFromRSCache(model) : NULL);
    RSCache_ModelFree(model);
}

/* The ids a loc names that the gather must also have: its models, its
 * multiloc children, its sequence, its retextures. */
static void
wr_collect_loc(
    struct TaskWorker_WorldRebuild* self,
    struct ToriRS_Location const* loc)
{
    for( int i = 0; i < loc->shapes_and_model_count || (!loc->shapes && i == 0); i++ )
    {
        int const count = loc->lengths ? loc->lengths[i] : 0;

        for( int j = 0; j < count && loc->models && loc->models[i]; j++ )
            wr_ids_add(&self->want_models, loc->models[i][j]);
        if( !loc->shapes )
            break;
    }
    for( int t = 0; t < loc->transform_count && loc->transforms; t++ )
        if( loc->transforms[t] >= 0 )
            wr_ids_add(&self->want_locs, loc->transforms[t]);
    if( loc->seq_id >= 0 )
        wr_ids_add(&self->want_seqs, loc->seq_id);
    for( int r = 0; r < loc->retexture_count; r++ )
        if( loc->retextures_to[r] >= 0 )
            wr_ids_add(&self->want_textures, loc->retextures_to[r]);
}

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
    struct TaskWorker_WorldRebuildStart const* st = &self->start;

    /* The scene the build places into: its own, with nothing drawn from it.
     * The staging pools, deferred, exactly as a staging build on the game
     * thread uses them (app_world_job.c). */
    self->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(self->scene);
    self->world = World_New();
    World_SetScene(self->world, self->scene);
    self->assets.ops = &k_world_rebuild_assets;
    self->assets.ud = self;
    self->builder = WorldBuilder_NewWithSource(self->world, &self->assets, self->scene, &self->varps);
    WorldBuilder_SetSceneView(self->builder, TASKWORKER_WORLD_REBUILD_VIEW);
    /* The texture wants table is the game thread's: the client notes them
     * for the models it reads. */
    self->builder->note_texture_wants = 0;
    ToriDraw_SceneSetDeferredPool(self->scene, self->builder->static_pool);
    if( st->kind == WORLD_BUILD_INSTANCE )
        WorldBuilder_BuildBeginInstance(self->builder, st->zone_x, st->zone_z, st->scene_size, st->zones);
    else if( st->kind == WORLD_BUILD_CENTERZONE )
        WorldBuilder_BuildBeginCenterzone(self->builder, st->zone_x, st->zone_z, st->scene_size);
    else
    {
        assert(st->kind == WORLD_BUILD_CHUNKLIST);
        WorldBuilder_BuildBeginChunklist(self->builder, st->chunks, st->chunk_count);
    }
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
 * by key), a key's model or faces written the first time a part names it. */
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

        block = TaskWorker_Threaded_BlockNew((int)size);
        ToriDraw_WireOutWindow(&out, block, from, size);
        wr_put_scene_part(&out, self);
        assert(out.at == (size_t)self->scene_bytes);
        self->serialize_ms += wr_now_ms() - t0;
        return block;
    }
    ToriDraw_WireOutCount(&out);
    wr_put_element_part(&out, self, part);
    block = TaskWorker_Threaded_BlockNew((int)out.at);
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

/* BUILT: the summary, and every loc config the scene placed. */
static void*
wr_built_block(struct TaskWorker_WorldRebuild* self)
{
    struct TaskWorker_WorldRebuildBuilt head;
    struct WRIds placed;
    struct World_EntityPool const* pool = &self->world->entities.scenery;
    int32_t* ids;
    void* block;

    memset(&placed, 0, sizeof(placed));
    for( int i = 0; i < self->want_locs.count; i++ )
        if( wr_map_get(&self->locs, self->want_locs.items[i]) )
            wr_ids_add(&placed, self->want_locs.items[i]);
    (void)pool;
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
    block = TaskWorker_Threaded_BlockNew((int)sizeof(head) + placed.count * (int)sizeof(int32_t));
    memcpy(block, &head, sizeof(head));
    ids = (int32_t*)((uint8_t*)block + sizeof(head));
    for( int i = 0; i < placed.count; i++ )
        ids[i] = placed.items[i];
    wr_ids_free(&placed);
    return block;
}

/* The faces every placement in the gathered squares puts down: its loc's
 * models for its shape (the first entry when the loc lists no shapes). What
 * the build's scene grows with (TaskWorker_WorldRebuild_PeakBytes). */
static int32_t
wr_placed_faces(struct TaskWorker_WorldRebuild* self)
{
    int64_t faces = 0;

    for( int i = 0; i < self->scenery.cap; i++ )
    {
        struct ToriRS_MapLocs const* square;

        if( !self->scenery.used[i] || !self->scenery.values[i] )
            continue;
        square = self->scenery.values[i];
        for( int k = 0; k < square->locs_count; k++ )
        {
            struct ToriRS_MapLoc const* placed = &square->locs[k];
            struct ToriRS_Location const* loc = wr_map_get(&self->locs, placed->loc_id);
            int entry = -1;

            if( !loc || loc->shapes_and_model_count <= 0 || !loc->models )
                continue;
            for( int e = 0; e < loc->shapes_and_model_count && entry < 0; e++ )
                if( !loc->shapes || loc->shapes[e] == placed->shape_select )
                    entry = e;
            if( entry < 0 )
                entry = 0;
            for( int m = 0; m < loc->lengths[entry]; m++ )
            {
                struct ToriRS_Model const* model = wr_map_get(&self->models, loc->models[entry][m]);

                if( model )
                    faces += model->face_count;
            }
        }
    }
    return faces > INT32_MAX ? INT32_MAX : (int32_t)faces;
}

static void*
wr_gathered_block(struct TaskWorker_WorldRebuild* self)
{
    struct TaskWorker_WorldRebuildGathered head;
    int32_t* at;
    void* block;
    int const n = self->missing_count * 2 + self->want_textures.count + self->want_seqs.count;

    memset(&head, 0, sizeof(head));
    head.missing_count = self->missing_count;
    head.texture_count = self->want_textures.count;
    head.seq_count = self->want_seqs.count;
    head.store_reads = self->store_reads;
    head.squares = self->squares;
    head.locs = self->locs.count;
    head.models = self->models.count;
    for( int i = 0; i < self->scenery.cap; i++ )
        if( self->scenery.used[i] && self->scenery.values[i] )
            head.placements += ((struct ToriRS_MapLocs const*)self->scenery.values[i])->locs_count;
    for( int i = 0; i < self->models.cap; i++ )
        if( self->models.used[i] && self->models.values[i] )
            head.model_faces += ((struct ToriRS_Model const*)self->models.values[i])->face_count;
    head.placed_faces = wr_placed_faces(self);
    block = TaskWorker_Threaded_BlockNew((int)sizeof(head) + n * (int)sizeof(int32_t));
    memcpy(block, &head, sizeof(head));
    at = (int32_t*)((uint8_t*)block + sizeof(head));
    memcpy(at, self->missing, (size_t)self->missing_count * 2 * sizeof(int32_t));
    at += self->missing_count * 2;
    for( int i = 0; i < self->want_textures.count; i++ )
        *at++ = self->want_textures.items[i];
    for( int i = 0; i < self->want_seqs.count; i++ )
        *at++ = self->want_seqs.items[i];
    return block;
}

static void wr_free_location(void* p);
static void wr_free_terrain(void* p);
static void wr_free_scenery(void* p);
static void wr_free_flotype(void* p);
static void wr_free_model(void* p);

/* The decoded models and the squares' loc lists: read only while the build
 * places scenery (world_scenery.u.c, world_builder_square_scenery_step). */
static void
wr_release_models(struct TaskWorker_WorldRebuild* self)
{
    assert(!self->models_released);
    wr_map_free(&self->models, wr_free_model);
    wr_map_free(&self->scenery, wr_free_scenery);
    self->models_released = 1;
}

/* Everything else gathered: after the build nothing reads a record (the
 * parts are the scene's and the World's own copies). */
static void
wr_release_records(struct TaskWorker_WorldRebuild* self)
{
    assert(self->models_released);
    assert(!self->records_released);
    wr_map_free(&self->terrain, wr_free_terrain);
    wr_map_free(&self->underlays, wr_free_flotype);
    wr_map_free(&self->overlays, wr_free_flotype);
    wr_map_free(&self->locs, wr_free_location);
    wr_map_free(&self->textures, wr_texture_free);
    wr_map_free(&self->texture_sd, NULL);
    self->records_released = 1;
}

/* ---- the protothread ------------------------------------------------------------------- */

/* TORIRS_REBUILD_TIMING: one GATHER's reads and where its time went. */
static void
wr_gather_report(struct TaskWorker_WorldRebuild* self)
{
    double const total_ms = wr_now_ms() - self->gather_t0_ms;

    if( self->start.timing )
        TORIRS_REPORT(
            "world_rebuild_worker: gather zone=%d,%d round=%d reads=%d read_rounds=%d store_batches=%d "
            "store_wait=%.1fms busy=%.1fms total=%.1fms missing=%d models=%d\n",
            self->start.zone_x,
            self->start.zone_z,
            self->gather_rounds,
            self->store_reads,
            self->store_rounds,
            TaskWorker_ProgramStoreBatches(self->half.inbox.program) - self->batches_t0,
            self->store_wait_ms,
            total_ms - self->store_wait_ms,
            total_ms,
            self->missing_count,
            self->want_models.count);
    self->gather_rounds++;
}

/* Ask for (table, archive) in the next read round; its slot is the order
 * asked (wr_round_ask_count before the ask). */
static void
wr_ask(
    struct TaskWorker_WorldRebuild* self,
    int table,
    int archive,
    int what,
    int x,
    int z)
{
    double const t0 = wr_now_ms();
    int const slot = TaskWorker_StoreAsk(&self->half.inbox, table, archive, 0);

    /* A disk answers inside the ask: that is store time too. */
    self->store_wait_ms += wr_now_ms() - t0;
    assert(slot == self->round_asks);
    if( self->round_asks == self->round_cap )
    {
        self->round_cap = self->round_cap ? self->round_cap * 2 : 64;
        self->round_keys =
            ToriMem_Realloc(ToriMem_Assets(), self->round_keys, (size_t)self->round_cap * 3 * sizeof(int32_t));
        assert(self->round_keys);
    }
    self->round_keys[slot * 3] = what;
    self->round_keys[slot * 3 + 1] = x;
    self->round_keys[slot * 3 + 2] = z;
    self->store_reads++;
    self->round_asks++;
}

/* Await every read asked this round (a suspension point), timed. */
#define WR_AWAIT(self)                                                                             \
    do                                                                                             \
    {                                                                                              \
        (self)->read_t0_ms = wr_now_ms();                                                          \
        if( (self)->round_asks > 0 )                                                               \
            (self)->store_rounds++;                                                                \
        TASKWORKER_STORE_AWAIT(&(self)->pt, &(self)->half.inbox);                                  \
        (self)->store_wait_ms += wr_now_ms() - (self)->read_t0_ms;                                 \
        (self)->round_size = (self)->round_asks;                                                   \
        (self)->round_asks = 0;                                                                    \
    } while( 0 )

/* The most reads one round asks for: a bound on the stored bytes a round
 * holds at once (models are the many; a Civitas gather asks ~1,500). */
#define WR_ROUND_MAX 256

static int
TaskWorker_WorldRebuild_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_WorldRebuild* self = (struct TaskWorker_WorldRebuild*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);

    /* GATHER, as often as it is asked: the store as deep as it goes. */
    for( ;; )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        if( TaskWorker_MessageOp(in) != TASKWORKER_WORLD_REBUILD_GATHER )
            break;
        self->missing_count = 0;
        self->store_reads = 0;
        self->store_rounds = 0;
        self->batches_t0 = TaskWorker_ProgramStoreBatches(in->program);
        self->store_wait_ms = 0.0;
        self->gather_t0_ms = wr_now_ms();
        wr_ids_clear(&self->want_textures);
        wr_ids_clear(&self->want_seqs);

        /* The reference tables the reads below address through: one round. */
        TaskWorker_StoreRelease(in);
        for( self->i = 0; self->i < 4; self->i++ )
        {
            self->read_table = self->i == 0 ? self->table_maps : self->i == 1 ? self->table_configs : self->table_models;
            if( self->i == 1 && self->loc_group_shift )
                self->read_table = self->loc_group_table;
            if( self->i == 3 )
            {
                if( !self->loc_group_shift )
                    continue;
                self->read_table = self->table_configs;
            }
            if( TaskWorker_ProgramRefTable(in->program, self->read_table) )
                continue;
            wr_ask(self, 255, self->read_table, 0, self->read_table, 0);
        }
        WR_AWAIT(self);
        for( int k = 0; k < self->round_size; k++ )
        {
            int const table = self->round_keys[k * 3 + 1];

            if( !TaskWorker_ProgramRefTable(in->program, table) )
                wr_keep_ref_table(self, k, table);
            if( !TaskWorker_ProgramRefTable(in->program, table) )
                wr_missing(self, TASKWORKER_WORLD_REBUILD_MISSING_REF_TABLE, table);
        }
        TaskWorker_StoreRelease(in);
        if( self->missing_count > 0 )
        {
            wr_gather_report(self);
            TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_GATHERED, wr_gathered_block(self));
            continue;
        }
        /* The maps' table this GATHER reads by: held here, not looked up
         * after a read, so a cache replaced meanwhile (its memos retired, kept
         * alive while this half is hosted) cannot take it from under a
         * square's decode; what the new files do not match answers missing,
         * and the next GATHER reads the new table. */
        self->ref_maps = TaskWorker_ProgramRefTable(in->program, self->table_maps);
        assert(self->ref_maps);

        /* The squares, terrain and locs: one round. Nothing local lives
         * across a read: a suspension point returns from this function. */
        for( self->c = 0; self->c < self->start.chunk_count; self->c++ )
        {
            self->mx = self->start.chunks[self->c * 2];
            self->mz = self->start.chunks[self->c * 2 + 1];
            for( int locs = 0; locs < 2; locs++ )
            {
                struct WRMap* map = locs ? &self->scenery : &self->terrain;
                int archive_id;

                if( wr_map_find(map, WorldAssets_MapId(self->mx, self->mz), NULL) )
                    continue;
                archive_id = wr_map_archive_id(self->ref_maps, self->mx, self->mz, locs);
                if( archive_id < 0 )
                    wr_map_put(map, WorldAssets_MapId(self->mx, self->mz), NULL);
                else
                    wr_ask(self, self->table_maps, archive_id, locs, self->mx, self->mz);
            }
        }
        WR_AWAIT(self);
        for( self->round_at = 0; self->round_at < self->round_size; self->round_at++ )
        {
            {
                int const k = self->round_at;
                int const locs = self->round_keys[k * 3];
                int const mx = self->round_keys[k * 3 + 1];
                int const mz = self->round_keys[k * 3 + 2];
                int const archive_id = wr_map_archive_id(self->ref_maps, mx, mz, locs);

                if( locs ? !wr_decode_scenery(self, k, mx, mz, archive_id)
                         : !wr_decode_terrain(self, k, mx, mz, archive_id) )
                    wr_missing(
                        self,
                        locs ? TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY : TASKWORKER_WORLD_REBUILD_MISSING_MAP_TERRAIN,
                        WorldAssets_MapId(mx, mz));
            }
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
        }
        TaskWorker_StoreRelease(in);
        self->squares = self->start.chunk_count;
        if( self->missing_count > 0 )
        {
            wr_gather_report(self);
            TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_GATHERED, wr_gathered_block(self));
            continue;
        }

        /* What the squares name. */
        for( self->c = 0; self->c < self->start.chunk_count; self->c++ )
        {
            int const map_id = WorldAssets_MapId(self->start.chunks[self->c * 2], self->start.chunks[self->c * 2 + 1]);
            struct ToriRS_MapTerrain* terrain = wr_map_get(&self->terrain, map_id);
            struct ToriRS_MapLocs* locs = wr_map_get(&self->scenery, map_id);

            if( terrain )
            {
                int const n = TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z * TORIRS_MAP_TERRAIN_LEVELS;
                for( int i = 0; i < n; i++ )
                {
                    struct ToriRS_MapFloor const* t = &terrain->tiles_xyz[i];
                    if( t->underlay_id > 0 )
                        wr_ids_add(&self->want_underlays, t->underlay_id - 1);
                    if( t->overlay_id > 0 )
                        wr_ids_add(&self->want_overlays, t->overlay_id - 1);
                }
            }
            for( int i = 0; locs && i < locs->locs_count; i++ )
                wr_ids_add(&self->want_locs, locs->locs[i].loc_id);
        }

        /* Underlays and overlays: one config group each, one round. */
        for( self->i = 0; self->i < 2; self->i++ )
        {
            self->read_archive = self->i == 0 ? RSCACHE_DAT2_CONFIG_KIND_UNDERLAY : RSCACHE_DAT2_CONFIG_KIND_OVERLAY;
            if( !wr_group(self, self->table_configs, self->read_archive) )
                wr_ask(self, self->table_configs, self->read_archive, 0, self->read_archive, 0);
        }
        WR_AWAIT(self);
        for( int k = 0; k < self->round_size; k++ )
            wr_keep_group(self, k, self->table_configs, self->round_keys[k * 3 + 1]);
        TaskWorker_StoreRelease(in);
        for( self->i = 0; self->i < 2; self->i++ )
        {
            struct WRGroup* group = wr_group(
                self, self->table_configs, self->i == 0 ? RSCACHE_DAT2_CONFIG_KIND_UNDERLAY : RSCACHE_DAT2_CONFIG_KIND_OVERLAY);
            struct WRIds const* want = self->i == 0 ? &self->want_underlays : &self->want_overlays;

            for( int k = 0; k < want->count; k++ )
            {
                int const id = want->items[k];

                if( wr_map_find(self->i == 0 ? &self->underlays : &self->overlays, id, NULL) )
                    continue;
                if( !group )
                    wr_missing(
                        self,
                        self->i == 0 ? TASKWORKER_WORLD_REBUILD_MISSING_UNDERLAY : TASKWORKER_WORLD_REBUILD_MISSING_FLOTYPE,
                        id);
                else if( self->i == 0 )
                    wr_decode_underlay(self, group, id);
                else
                    wr_decode_overlay(self, group, id);
            }
        }

        /* Locs, and their multiloc children (as the gather's four passes):
         * each pass's groups in one round. */
        for( self->pass = 0; self->pass < 5; self->pass++ )
        {
            self->before = self->want_locs.count;
            wr_ids_clear(&self->want_groups);
            for( int k = 0; k < self->want_locs.count; k++ )
                if( !wr_map_find(&self->locs, self->want_locs.items[k], NULL) )
                    wr_ids_add(&self->want_groups, wr_loc_group_of(self, self->want_locs.items[k]));
            for( self->i = 0; self->i < self->want_groups.count; self->i++ )
                if( !wr_group(self, self->loc_group_table, self->want_groups.items[self->i]) )
                    wr_ask(self, self->loc_group_table, self->want_groups.items[self->i], 0, self->want_groups.items[self->i], 0);
            WR_AWAIT(self);
            for( self->round_at = 0; self->round_at < self->round_size; self->round_at++ )
            {
                wr_keep_group(self, self->round_at, self->loc_group_table, self->round_keys[self->round_at * 3 + 1]);
                TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
            }
            TaskWorker_StoreRelease(in);
            for( int k = 0; k < self->want_locs.count; k++ )
            {
                int const id = self->want_locs.items[k];
                struct WRGroup* group;

                if( wr_map_find(&self->locs, id, NULL) )
                    continue;
                group = wr_group(self, self->loc_group_table, wr_loc_group_of(self, id));
                if( !group )
                {
                    wr_missing(self, TASKWORKER_WORLD_REBUILD_MISSING_LOC, id);
                    continue;
                }
                wr_decode_loc(self, group, id);
                {
                    struct ToriRS_Location* loc = wr_map_get(&self->locs, id);
                    if( loc )
                        wr_collect_loc(self, loc);
                }
            }
            if( self->want_locs.count == self->before )
                break;
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
        }

        /* Models: rounds of at most WR_ROUND_MAX. */
        for( self->i = 0; self->i < self->want_models.count; )
        {
            while( self->i < self->want_models.count && self->round_asks < WR_ROUND_MAX )
            {
                self->read_archive = self->want_models.items[self->i++];
                if( !wr_map_find(&self->models, self->read_archive, NULL) )
                    wr_ask(self, self->table_models, self->read_archive, 0, self->read_archive, 0);
            }
            WR_AWAIT(self);
            for( self->round_at = 0; self->round_at < self->round_size; self->round_at++ )
            {
                {
                    int const model_id = self->round_keys[self->round_at * 3 + 1];
                    struct RSCache_Dat2DiskArchive* archive =
                        wr_read_archive(self, self->round_at, self->table_models, model_id);

                    if( archive )
                        wr_decode_model(self, model_id, archive);
                    else
                        wr_missing(self, TASKWORKER_WORLD_REBUILD_MISSING_MODEL, model_id);
                }
                TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
            }
            TaskWorker_StoreRelease(in);
        }

        /* The textures the build will ask about: overlays', models', retextures'. */
        for( int k = 0; k < self->want_overlays.count; k++ )
        {
            struct ToriRS_Flotype* flo = wr_map_get(&self->overlays, self->want_overlays.items[k]);
            if( flo && flo->texture >= 0 )
                wr_ids_add(&self->want_textures, flo->texture);
        }
        for( int k = 0; k < self->want_models.count; k++ )
        {
            struct ToriRS_Model* model = wr_map_get(&self->models, self->want_models.items[k]);
            if( !model || !model->face_textures )
                continue;
            for( int f = 0; f < model->face_count; f++ )
                if( model->face_textures[f] != (gc_faceint_t)-1 )
                    wr_ids_add(&self->want_textures, (int)model->face_textures[f]);
        }
        wr_gather_report(self);
        TaskWorker_Reply(in, TASKWORKER_WORLD_REBUILD_GATHERED, wr_gathered_block(self));
    }

    /* BUILD: the facts, then the build itself, a slice at a time. */
    assert(TaskWorker_MessageOp(in) == TASKWORKER_WORLD_REBUILD_BUILD);
    wr_build_begin(self);
    wr_take_facts(self);
    for( ;; )
    {
        double const t0 = wr_now_ms();
        int const done = WorldBuilder_BuildStep(self->builder, wr_build_spent, io);

        self->build_ms += wr_now_ms() - t0;
        self->units = self->builder->build.units;
        /* The models and the squares' locs are read only while the build
         * places scenery: freed once it has left that stage, or has ended (a
         * build whose last step ran from SCENERY to its end reports the stage
         * it rests in, not one past SCENERY). */
        if( !self->models_released && (done || self->builder->build.stage > WORLD_BUILD_STAGE_SCENERY) )
            wr_release_models(self);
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
    /* After the build nothing reads a gathered record. */
    wr_release_records(self);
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
wr_free_location(void* p)
{
    ToriRS_LocationFree(p);
}

static void
wr_free_terrain(void* p)
{
    ToriRS_MapTerrainFree(p);
}

static void
wr_free_scenery(void* p)
{
    ToriRS_MapLocsFree(p);
}

static void
wr_free_flotype(void* p)
{
    ToriRS_FlotypeFree(p);
}

static void
wr_free_model(void* p)
{
    ToriRS_ModelFree(p);
}

static void
TaskWorker_WorldRebuild_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_WorldRebuild* self = (struct TaskWorker_WorldRebuild*)task_base;

    /* A part serialized ahead and never asked for (closed mid-conversation). */
    TaskWorker_Threaded_BlockFree(self->ahead);
    self->ahead = NULL;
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
    /* The lighting's normals pool is this thread's: a worker thread's would
     * outlive the build. */
    ToriDraw_NormalsPoolDrain();
    wr_map_free(&self->terrain, wr_free_terrain);
    wr_map_free(&self->scenery, wr_free_scenery);
    wr_map_free(&self->underlays, wr_free_flotype);
    wr_map_free(&self->overlays, wr_free_flotype);
    wr_map_free(&self->locs, wr_free_location);
    wr_map_free(&self->models, wr_free_model);
    wr_map_free(&self->textures, wr_texture_free);
    wr_map_free(&self->texture_sd, NULL);
    wr_map_free(&self->seq_present, NULL);
    wr_map_free(&self->own_groups, wr_group_free);
    wr_ids_free(&self->want_underlays);
    wr_ids_free(&self->want_overlays);
    wr_ids_free(&self->want_locs);
    wr_ids_free(&self->want_models);
    wr_ids_free(&self->want_textures);
    wr_ids_free(&self->want_seqs);
    wr_ids_free(&self->want_groups);
    ToriMem_Free(ToriMem_Assets(), self->round_keys);
    ToriMem_Free(ToriMem_Assets(), self->missing);
    ToriMem_Free(ToriMem_Assets(), self->element_ids);
    ToriMem_Free(ToriMem_Assets(), self->part_starts);
    ToriMem_Free(ToriMem_Assets(), self->varp_values);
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
    struct RSCache_RecordAddress addr;

    assert(start_bytes);
    assert(start_size >= (int)sizeof(self->start));
    assert(inbox_out);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    memcpy(&self->start, start_bytes, sizeof(self->start));
    assert(start_size == (int)sizeof(self->start) + self->start.varp_count * (int)sizeof(int32_t) +
                             self->start.varbit_count * (int)sizeof(struct TaskWorker_WorldRebuildVarbit));
    (void)start_size;
    tail = (uint8_t const*)start_bytes + sizeof(self->start);

    /* The varps the build resolves multilocs against: the values the client
     * took at the REBUILD, over its varbit table (VarPManager_GetVarbit's
     * reads: the values, the varbit bounds, the readbit masks). */
    memset(&self->varps, 0, sizeof(self->varps));
    self->varps.varp_count = self->start.varp_count;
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
    memcpy(self->varps.readbit, self->start.readbit, sizeof(self->varps.readbit));

    self->table_maps = RSCache_Dat2DiskTableForGame(self->start.profile.game, RSCACHE_DAT2_TABLE_MAPS);
    self->table_configs = RSCache_Dat2DiskTableForGame(self->start.profile.game, RSCACHE_DAT2_TABLE_CONFIGS);
    self->table_models = RSCache_Dat2DiskTableForGame(self->start.profile.game, RSCACHE_DAT2_TABLE_MODELS);
    addr = RSCache_RecordAddressFor(&self->start.profile, RSCACHE_TYPE_LOC);
    self->loc_group_shift = addr.group_shift;
    self->loc_file_mask = addr.file_mask;
    self->loc_group_table = addr.group_shift
                                ? RSCache_Dat2DiskTableForGame(self->start.profile.game, (enum RSCache_Dat2Table)addr.table)
                                : self->table_configs;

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
 * app/app_world_job.c, TaskWorker_Inline_WorldRebuild_*), which the world job
 * runs itself when TaskWorker_ClientChoose says INLINE, or a threaded
 * conversation ends LOST or is refused at its readmission. It needs the App,
 * so it is not opened through TaskWorker_Inline_Open: the row only names it.
 */
struct TaskWorker_InlineType const TaskWorker_Inline_WorldRebuild_Type = {
    .name = "TaskWorker_Inline_WorldRebuild",
    .create = NULL,
};
