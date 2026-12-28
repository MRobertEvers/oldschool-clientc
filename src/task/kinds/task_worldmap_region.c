#include "task/kinds/task_worldmap_region.h"

#include "task/kinds/task_archive_bytes.h"
#include "datatypes/dat2_worldmap_geography.h"
#include "engine/png_decode.h"
#include "filelist.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

enum
{
    ASKED_GROUPS,
    ASKED_GROUND,
};

#define HEAD_BYTES offsetof(struct RSCache_WorldMapGeography, decor)

/* A group of the geography table that a record names. */
struct TaskWorldMapGroup
{
    int id;
    int came;
    struct RSCache_FileList* files;
    int* file_ids;
    /* The headerless file being read, and how far. */
    int reading;
    struct RSCache_WorldMapGeographyReader reader;
};

struct TaskParcel*
TaskWorldMapRegion_In(
    struct RSCache const* profile,
    int area_id,
    struct TaskWorldMapSource const* sources,
    int source_count)
{
    struct TaskWorldMapRegionIn head = { .area_id = area_id, .source_count = source_count };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const in = TaskParcel_New(&layout);

    assert(profile);
    assert(sources);
    assert(source_count > 0);
    assert(source_count <= TASK_WORLDMAP_SOURCES_MAX);
    head.profile = TaskCacheProfile_Of(profile);
    memcpy(head.sources, sources, (size_t)source_count * sizeof(*sources));
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static struct TaskWorldMapGroup*
group_of(
    struct TaskWorldMapRegionState const* state,
    int id)
{
    for( int i = 0; i < state->group_count; i++ )
        if( state->groups[i].id == id )
            return &state->groups[i];
    return NULL;
}

/* ---- asking ----------------------------------------------------------------- */

static enum ToriRS_TaskStep
ask_groups(
    struct TaskSealed* self,
    int first)
{
    struct TaskWorldMapRegionState* const state = self->state;

    state->asked = ASKED_GROUPS;
    state->first = first;
    for( int i = first; i < state->group_count && i < first + TASK_ASKS_MAX; i++ )
        TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP_GEOGRAPHY, state->groups[i].id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskWorldMapRegion_Begin(struct TaskSealed* self)
{
    struct TaskWorldMapRegionIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldMapRegionIn);
    struct TaskWorldMapRegionState* const state = self->state;

    state->ground_group = -1;
    state->geography = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*state->geography));
    state->groups = ToriMem_Calloc(ToriMem_Assets(), (size_t)in->source_count, sizeof(*state->groups));
    assert(state->geography);
    assert(state->groups);
    for( int i = 0; i < in->source_count; i++ )
        if( !group_of(state, in->sources[i].group) )
            state->groups[state->group_count++] = (struct TaskWorldMapGroup){ .id = in->sources[i].group, .reading = -1 };
    return ask_groups(self, 0);
}

static void
take_groups(struct TaskSealed const* self)
{
    struct TaskWorldMapRegionState* const state = self->state;

    for( int i = 0; i < self->answer_count; i++ )
    {
        struct TaskWorldMapGroup* const group = &state->groups[state->first + i];
        struct RSCache_Dat2DiskArchive archive;

        if( self->answers[i].status != TASK_OK )
            continue;
        group->came = 1;
        archive = TaskArchiveBytes_Archive(
            self->answers[i].parcel, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP_GEOGRAPHY, group->id));
        if( !archive.file_ids )
            continue;
        group->files = RSCache_FileListNewFromDecode(archive.data, archive.data_size, archive.file_count);
        group->file_ids =
            ToriMem_Memdup(ToriMem_Assets(), archive.file_ids, (size_t)archive.file_count * sizeof(int));
    }
}

/* ---- the tiles ---------------------------------------------------------------- */

static int
find_file(
    struct TaskWorldMapGroup const* group,
    int file_id)
{
    for( int i = 0; group->files && i < group->files->file_count; i++ )
        if( group->file_ids[i] == file_id )
            return i;
    return -1;
}

static bool
read_source(
    struct RSCache_WorldMapGeography* geography,
    struct TaskWorldMapGroup* group,
    struct TaskWorldMapSource const* source,
    int file)
{
    char* const data = group->files->files[file];
    int const size = group->files->file_sizes[file];

    if( !source->headerless )
        return RSCache_WorldMapGeographyDecodeInplace(geography, data, size, false, source->kind, source->planes,
            source->region_x, source->region_y, source->zone_x, source->zone_y);
    if( group->reading != file )
    {
        group->reading = file;
        RSCache_WorldMapGeographyReaderInit(&group->reader, data, size);
    }
    if( source->kind == 0 )
        return RSCache_WorldMapGeographyReadRegion(geography, &group->reader, source->planes);
    return RSCache_WorldMapGeographyReadChunk(
        geography, &group->reader, source->planes, source->zone_x, source->zone_y);
}

static void
read_sources(struct TaskSealed const* self)
{
    struct TaskWorldMapRegionIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldMapRegionIn);
    struct TaskWorldMapRegionState* const state = self->state;

    for( int i = 0; i < in->source_count; i++ )
    {
        struct TaskWorldMapGroup* const group = group_of(state, in->sources[i].group);
        int const file = find_file(group, in->sources[i].file);

        if( file < 0 )
            continue;
        if( state->ground_group < 0 )
            state->ground_group = group->id;
        state->decoded += read_source(state->geography, group, &in->sources[i], file);
    }
}

/* ---- the ground ---------------------------------------------------------------- */

static void
read_ground(struct TaskSealed const* self)
{
    struct TaskWorldMapRegionIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldMapRegionIn);
    struct TaskWorldMapRegionState* const state = self->state;
    struct RSCache_WorldMapGeography* const geography = state->geography;
    struct RSCache_Dat2DiskArchive const archive = TaskArchiveBytes_Archive(
        self->answers[0].parcel, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP_GROUND, state->ground_group));
    struct RSCache_FileList* const files =
        RSCache_FileListNewFromDecode(archive.data, archive.data_size, archive.file_count);
    uint32_t* pixels = NULL;
    int file = 0;
    int width = 0;
    int height = 0;

    /* The area's, or the only one. */
    for( int i = 0; files && archive.file_ids && i < files->file_count; i++ )
        if( archive.file_ids[i] == (in->area_id & 0xFF) )
        {
            file = i;
            break;
        }
    if( files && files->file_count > 0 &&
        PngDecode_Rgb(ToriMem_Assets(), files->files[file], files->file_sizes[file], &width, &height, &pixels) )
    {
        for( int y = 0; y < height && y < RSCACHE_WORLDMAP_TILE_COUNT; y++ )
            for( int x = 0; x < width && x < RSCACHE_WORLDMAP_TILE_COUNT; x++ )
                geography->ground[y * RSCACHE_WORLDMAP_TILE_COUNT + x] = pixels[(size_t)y * (size_t)width + (size_t)x];
        geography->has_ground = true;
        ToriMem_Free(ToriMem_Assets(), pixels);
    }
    RSCache_FileListFree(files);
}

/* ---- the part -------------------------------------------------------------------- */

static struct TaskParcel*
new_part(
    struct TaskWorldMapRegionState const* state,
    int ground_missing)
{
    struct RSCache_WorldMapGeography const* const geography = state->geography;
    struct TaskWorldMapRegionOut head = { .decoded = state->decoded, .ground_missing = ground_missing };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskWorldMapTile* tiles;
    struct RSCache_WorldMapDecor* locs;
    struct TaskParcel* part;

    for( int i = 0; i < state->group_count; i++ )
        if( !state->groups[i].came )
            head.missing[head.missing_count++] = state->groups[i].id;
    for( int plane = 0; plane < RSCACHE_WORLDMAP_MAX_PLANES; plane++ )
        for( int i = 0; i < RSCACHE_WORLDMAP_TILE_AREA; i++ )
        {
            head.tile_count += geography->decor[plane][i].count > 0;
            head.loc_count += geography->decor[plane][i].count;
        }
    head.head = TaskLayout_Add(&layout, HEAD_BYTES);
    head.tiles = TaskLayout_Add(&layout, (size_t)head.tile_count * sizeof(*tiles));
    head.locs = TaskLayout_Add(&layout, (size_t)head.loc_count * sizeof(*locs));
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    TaskParcel_Write(part, head.head, geography, HEAD_BYTES);
    tiles = TASK_PARCEL_AT(part, head.tiles, struct TaskWorldMapTile);
    locs = TASK_PARCEL_AT(part, head.locs, struct RSCache_WorldMapDecor);
    for( int plane = 0; plane < RSCACHE_WORLDMAP_MAX_PLANES; plane++ )
        for( int i = 0; i < RSCACHE_WORLDMAP_TILE_AREA; i++ )
        {
            struct RSCache_WorldMapDecorList const* const list = &geography->decor[plane][i];

            if( list->count == 0 )
                continue;
            *tiles++ = (struct TaskWorldMapTile){ .tile = (uint16_t)i, .plane = (uint8_t)plane, .count = list->count };
            memcpy(locs, list->items, (size_t)list->count * sizeof(*locs));
            locs += list->count;
        }
    return part;
}

struct RSCache_WorldMapGeography*
TaskWorldMapRegion_Open(struct TaskParcel const* part)
{
    struct TaskWorldMapRegionOut const* const out = TASK_PARCEL_READ_ROOT(part, struct TaskWorldMapRegionOut);
    struct TaskWorldMapTile const* const tiles = TASK_PARCEL_READ_AT(part, out->tiles, struct TaskWorldMapTile);
    struct RSCache_WorldMapDecor const* locs = TASK_PARCEL_READ_AT(part, out->locs, struct RSCache_WorldMapDecor);
    struct RSCache_WorldMapGeography* const geography =
        ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*geography));

    assert(geography);
    memcpy(geography, TASK_PARCEL_READ_AT(part, out->head, char), HEAD_BYTES);
    for( int i = 0; i < out->tile_count; i++ )
    {
        struct RSCache_WorldMapDecorList* const list = &geography->decor[tiles[i].plane][tiles[i].tile];
        size_t const bytes = (size_t)tiles[i].count * sizeof(*locs);

        list->count = tiles[i].count;
        list->capacity = tiles[i].count;
        list->items = RSCACHE_MALLOC(bytes);
        assert(list->items);
        memcpy(list->items, locs, bytes);
        locs += tiles[i].count;
    }
    return geography;
}

/* ---- the task --------------------------------------------------------------------- */

enum ToriRS_TaskStep
TaskWorldMapRegion_Step(struct TaskSealed* self)
{
    struct TaskWorldMapRegionState* const state = self->state;
    int ground_missing = -1;

    if( state->asked == ASKED_GROUPS )
    {
        take_groups(self);
        if( state->first + self->answer_count < state->group_count )
            return ask_groups(self, state->first + self->answer_count);
        read_sources(self);
        if( state->decoded > 0 && state->ground_group >= 0 )
        {
            state->asked = ASKED_GROUND;
            TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP_GROUND, state->ground_group));
            return TORIRS_STEP_WAIT;
        }
    }
    else if( self->answers[0].status == TASK_OK )
        read_ground(self);
    else
        ground_missing = state->ground_group;
    self->emit = new_part(state, ground_missing);
    return TORIRS_STEP_DONE;
}

void
TaskWorldMapRegion_Free(void* memory)
{
    struct TaskWorldMapRegionState* const state = memory;

    for( int i = 0; i < state->group_count; i++ )
    {
        RSCache_FileListFree(state->groups[i].files);
        ToriMem_Free(ToriMem_Assets(), state->groups[i].file_ids);
    }
    ToriMem_Free(ToriMem_Assets(), state->groups);
    if( state->geography )
        RSCache_WorldMapGeographyFreeInplace(state->geography);
    ToriMem_Free(ToriMem_Assets(), state->geography);
}
