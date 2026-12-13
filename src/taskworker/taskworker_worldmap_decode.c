/*
 * TaskWorker_WorldMapDecode's facade: the client's functions, one shape for
 * both implementations. The open asks TaskWorker_ClientChoose once and opens
 * TaskWorker_Threaded_WorldMapDecode (a block start, serialized messages, the
 * areas in parts of up to TASKWORKER_WORLDMAP_PART_BYTES) or
 * TaskWorker_Inline_WorldMapDecode (the start struct, an area a part, moved);
 * every later call goes to the one opened. See taskworker_worldmap_decode.h.
 */
#include "taskworker/taskworker_worldmap_decode.h"

#include <assert.h>
#include <string.h>

/* An archive's share of a thread's start: its data, then its file ids. */
static int
start_bytes_of(struct RSCache_Dat2DiskArchive const* archive)
{
    return archive->data_size + archive->file_count * (int)sizeof(int32_t);
}

static char*
start_put(
    char* tail,
    struct RSCache_Dat2DiskArchive const* archive)
{
    memcpy(tail, archive->data, (size_t)archive->data_size);
    tail += archive->data_size;
    for( int i = 0; i < archive->file_count; i++ )
    {
        int32_t const id = archive->file_ids[i];

        memcpy(tail, &id, sizeof(id));
        tail += sizeof(id);
    }
    return tail;
}

void
TaskWorker_WorldMapDecode_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache const* profile,
    int composite_archive,
    int texture_archive,
    struct RSCache_Dat2DiskArchive* composite,
    struct RSCache_Dat2DiskArchive* texture)
{
    struct TaskWorker_WorldMapDecodeStart* start;
    char* tail;
    int size;

    assert(io);
    assert(client);
    assert(profile);
    /* What the client read is the archive the start names, and lists files. */
    assert(!composite || composite_archive >= 0);
    assert(!texture || texture_archive >= 0);
    assert(!composite || composite->data_size > 0);
    assert(!composite || composite->file_count > 0);
    assert(!composite || composite->file_ids);
    assert(!texture || texture->data_size > 0);
    assert(!texture || texture->file_count > 0);
    assert(!texture || texture->file_ids);
    if( TaskWorker_ClientChoose(io, TASKWORKER_KIND_WORLDMAP_DECODE, 0) == TASKWORKER_IMPL_INLINE )
    {
        struct TaskWorker_Inline_WorldMapDecodeStart direct;

        memset(&direct, 0, sizeof(direct));
        direct.profile = *profile;
        direct.composite_archive = composite_archive;
        direct.texture_archive = texture_archive;
        direct.composite = composite;
        direct.texture = texture;
        TaskWorker_Inline_Open(io, client, TASKWORKER_KIND_WORLDMAP_DECODE, &direct);
        return;
    }
    size = (int)sizeof(*start) + (composite ? start_bytes_of(composite) : 0) + (texture ? start_bytes_of(texture) : 0);
    start = TaskWorker_Threaded_BlockNew(size);
    memset(start, 0, sizeof(*start));
    start->profile = *profile;
    RSCache_ProfileToWire(&start->profile); /* the thread may be another module's */
    start->composite_archive = composite_archive;
    start->texture_archive = texture_archive;
    start->composite_size = composite ? composite->data_size : 0;
    start->composite_files = composite ? composite->file_count : 0;
    start->texture_size = texture ? texture->data_size : 0;
    start->texture_files = texture ? texture->file_count : 0;
    tail = (char*)(start + 1);
    if( composite )
        tail = start_put(tail, composite);
    if( texture )
        (void)start_put(tail, texture);
    TaskWorker_Threaded_Open(io, client, TASKWORKER_KIND_WORLDMAP_DECODE, start, 0);
}

void
TaskWorker_WorldMapDecode_ClientDecode(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        TaskWorker_Inline_Ask(client, TASKWORKER_WORLDMAP_DECODE);
    else
        TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLDMAP_DECODE, NULL);
}

int
TaskWorker_WorldMapDecode_ClientStatus(struct TaskWorker_Client const* client)
{
    int op;
    int size;

    (void)TaskWorker_ClientReply(client, &op, &size);
    /* A thread lost: the client reads the archives and opens again. */
    return op == TASKWORKER_REPLY_LOST ? TASKWORKER_WORLDMAP_MISSING : op;
}

int
TaskWorker_WorldMapDecode_ClientTakeDecoded(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out)
{
    assert(out);
    assert(TaskWorker_WorldMapDecode_ClientStatus(client) == TASKWORKER_WORLDMAP_DECODED);
    memset(out, 0, sizeof(*out));
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        TaskWorker_Inline_WorldMapDecode_Head(client, &out->head);
    else
    {
        int op;
        int size;
        void const* reply = TaskWorker_ClientReply(client, &op, &size);

        assert(reply);
        assert(size == (int)sizeof(out->head));
        memcpy(&out->head, reply, sizeof(out->head));
    }
    assert(out->head.area_count >= 0);
    assert(out->head.composite_files >= 0);
    assert(out->head.texture_files >= 0);
    if( out->head.composite_files > 0 )
    {
        /* lib:rscache: each record is freed by RSCache_WorldMapAreaFreeInplace,
         * as the compositemap decode's records always were. */
        out->composites = RSCACHE_CALLOC((size_t)out->head.composite_files, sizeof(*out->composites));
        assert(out->composites);
    }
    if( out->head.texture_files > 0 )
    {
        out->overviews = ToriMem_Calloc(ToriMem_Assets(), (size_t)out->head.texture_files, sizeof(*out->overviews));
        assert(out->overviews);
    }
    return out->areas_taken < out->head.area_count;
}

void
TaskWorker_WorldMapDecode_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct TaskWorker_WorldMapDecodeResult const* out)
{
    int32_t* first;

    assert(out);
    assert(out->areas_taken < out->head.area_count);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_WorldMapDecode_AskPart(client, out->areas_taken);
        TaskWorker_Inline_Ask(client, TASKWORKER_WORLDMAP_PART);
        return;
    }
    first = TaskWorker_Threaded_BlockNew((int)sizeof(*first));
    *first = out->areas_taken;
    TaskWorker_Threaded_Send(io, client, TASKWORKER_WORLDMAP_PART, first);
}

/* Read one area of a thread's part at `at` into `out`; returns its bytes. */
static int
take_area(
    char const* at,
    int left,
    struct TaskWorker_WorldMapDecodeResult* out,
    void (*failed)(void* user, int area_id),
    void* user)
{
    struct TaskWorker_WorldMapDecodeArea area;
    int used = (int)sizeof(area);

    (void)left;
    assert(left >= used);
    memcpy(&area, at, sizeof(area));
    assert(area.region_count >= 0);
    assert(area.icon_count >= 0);
    if( area.flags & TASKWORKER_WORLDMAP_AREA_COMPOSITE )
    {
        struct RSCache_WorldMapArea* entry;

        assert(out->composite_count < out->head.composite_files);
        entry = &out->composites[out->composite_count++];
        memset(entry, 0, sizeof(*entry));
        entry->id = area.id;
        entry->data0_count = area.data0_count;
        if( area.region_count > 0 )
        {
            entry->regions = RSCACHE_CALLOC((size_t)area.region_count, sizeof(*entry->regions));
            assert(entry->regions);
            for( int i = 0; i < area.region_count; i++ )
            {
                struct TaskWorker_WorldMapDecodeRegion r;
                struct RSCache_WorldMapRegion* dst = &entry->regions[i];

                assert(left >= used + (int)sizeof(r));
                memcpy(&r, at + used, sizeof(r));
                used += (int)sizeof(r);
                dst->kind = r.kind;
                dst->min_plane = r.min_plane;
                dst->planes = r.planes;
                dst->src_region_x = r.src_region_x;
                dst->src_region_y = r.src_region_y;
                dst->src_chunk_x = r.src_chunk_x;
                dst->src_chunk_y = r.src_chunk_y;
                dst->dst_region_x = r.dst_region_x;
                dst->dst_region_y = r.dst_region_y;
                dst->dst_chunk_x = r.dst_chunk_x;
                dst->dst_chunk_y = r.dst_chunk_y;
                dst->group_id = r.group_id;
                dst->file_id = r.file_id;
            }
            entry->region_count = area.region_count;
        }
        if( area.icon_count > 0 )
        {
            entry->icons = RSCACHE_CALLOC((size_t)area.icon_count, sizeof(*entry->icons));
            assert(entry->icons);
            for( int i = 0; i < area.icon_count; i++ )
            {
                struct TaskWorker_WorldMapDecodeIcon icon;

                assert(left >= used + (int)sizeof(icon));
                memcpy(&icon, at + used, sizeof(icon));
                used += (int)sizeof(icon);
                entry->icons[i].element = icon.element;
                entry->icons[i].coord = icon.coord;
                entry->icons[i].hidden = icon.hidden != 0;
            }
            entry->icon_count = area.icon_count;
        }
        out->files_taken++;
    }
    else
    {
        assert(area.region_count == 0);
        assert(area.icon_count == 0);
    }
    if( area.flags & TASKWORKER_WORLDMAP_AREA_OVERVIEW )
    {
        struct TaskWorker_WorldMapDecodeOverview* ov;
        size_t const bytes = (size_t)area.width * (size_t)area.height * sizeof(uint32_t);

        assert(area.flags & TASKWORKER_WORLDMAP_AREA_TEXTURE);
        assert(area.width > 0);
        assert(area.height > 0);
        assert(left >= used + (int)bytes);
        assert(out->overview_count < out->head.texture_files);
        ov = &out->overviews[out->overview_count++];
        ov->area_id = area.id;
        ov->width = area.width;
        ov->height = area.height;
        /* Opaque ARGB, in ASSET: the area owns it once attached, and
         * ToriRS_WorldMapAreasFree releases it. */
        ov->argb = ToriMem_Alloc(ToriMem_Assets(), bytes);
        assert(ov->argb);
        memcpy(ov->argb, at + used, bytes);
        used += (int)bytes;
    }
    else if( (area.flags & TASKWORKER_WORLDMAP_AREA_TEXTURE) && failed )
        failed(user, area.id);
    if( area.flags & TASKWORKER_WORLDMAP_AREA_TEXTURE )
        out->files_taken++;
    out->areas_taken++;
    return used;
}

int
TaskWorker_WorldMapDecode_ClientTakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out,
    void (*failed)(void* user, int area_id),
    void* user)
{
    int op;
    int size;
    char const* reply = TaskWorker_ClientReply(client, &op, &size);
    struct TaskWorker_WorldMapDecodePart part;
    int used = (int)sizeof(part);

    assert(out);
    if( op == TASKWORKER_REPLY_LOST )
        return -1;
    assert(op == TASKWORKER_WORLDMAP_PART_AREAS);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_WorldMapDecode_TakePart(client, out, failed, user);
        return out->areas_taken < out->head.area_count;
    }
    assert(reply);
    assert(size >= used);
    memcpy(&part, reply, sizeof(part));
    /* The areas from the one asked for on, at least one. */
    assert(part.first == out->areas_taken);
    assert(part.count >= 1);
    assert(part.first + part.count <= out->head.area_count);
    for( int i = 0; i < part.count; i++ )
        used += take_area(reply + used, size - used, out, failed, user);
    assert(used == size);
    return out->areas_taken < out->head.area_count;
}

void
TaskWorker_WorldMapDecode_ResultRelease(struct TaskWorker_WorldMapDecodeResult* out)
{
    assert(out);
    for( int i = 0; out->composites && i < out->composite_count; i++ )
        RSCache_WorldMapAreaFreeInplace(&out->composites[i]);
    if( out->composites )
        RSCACHE_FREE(out->composites);
    for( int i = 0; out->overviews && i < out->overview_count; i++ )
        ToriMem_Free(ToriMem_Assets(), out->overviews[i].argb);
    ToriMem_Free(ToriMem_Assets(), out->overviews);
    memset(out, 0, sizeof(*out));
}
