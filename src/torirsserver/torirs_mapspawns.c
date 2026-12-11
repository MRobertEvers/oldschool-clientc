/*
 * The `mapspawns` index's bytes (torirs_mapspawns.h). libc only.
 */
#include "torirs_mapspawns.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INFO_FIXED 36u
#define NPC_ROW 14u
#define OBJ_ROW 15u

void
ToriRSMapSpawns_Free(struct ToriRSMapSpawns* spawns)
{
    if( !spawns )
        return;
    free(spawns->npcs);
    free(spawns->objs);
    for( int f = 0; f < spawns->file_count; f++ )
        free(spawns->files[f].path);
    free(spawns->files);
    memset(spawns, 0, sizeof(*spawns));
}

uint32_t
ToriRSMapSpawns_SquareId(
    int x,
    int z)
{
    assert(x >= 0);
    assert(z >= 0);
    assert(x < TORIRS_MAPSPAWNS_TILE_LIMIT);
    assert(z < TORIRS_MAPSPAWNS_TILE_LIMIT);
    return ((uint32_t)(x >> 6) << 8) | (uint32_t)(z >> 6);
}

void
ToriRSMapSpawns_EncodedFree(struct ToriRSMapSpawnsEncoded* encoded)
{
    if( !encoded )
        return;
    free(encoded->info);
    for( int s = 0; s < encoded->square_count; s++ )
        free(encoded->squares[s]);
    free(encoded->squares);
    free(encoded->square_ids);
    free(encoded->square_sizes);
    memset(encoded, 0, sizeof(*encoded));
}

/* ---- writing ---------------------------------------------------------------- */

struct Buf
{
    uint8_t* data;
    uint32_t size;
    uint32_t capacity;
};

static uint8_t*
buf_room(
    struct Buf* b,
    uint32_t n)
{
    if( b->size + n > b->capacity )
    {
        while( b->size + n > b->capacity )
            b->capacity = b->capacity ? b->capacity * 2 : 256;
        b->data = realloc(b->data, b->capacity);
        assert(b->data);
    }
    b->size += n;
    return b->data + b->size - n;
}

static void
put8(
    struct Buf* b,
    uint32_t v)
{
    *buf_room(b, 1) = (uint8_t)v;
}

static void
put16(
    struct Buf* b,
    uint32_t v)
{
    uint8_t* p = buf_room(b, 2);

    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void
put32(
    struct Buf* b,
    uint32_t v)
{
    uint8_t* p = buf_room(b, 4);

    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void
put_text(
    struct Buf* b,
    const char* text)
{
    size_t length = strlen(text);

    memcpy(buf_room(b, (uint32_t)length + 1), text, length + 1);
}

/* (square, order) of one row, sorted to group rows by square in order. */
struct SquareRow
{
    uint32_t square;
    uint32_t order;
};

static int
square_row_order(
    const void* a,
    const void* b)
{
    const struct SquareRow* x = a;
    const struct SquareRow* y = b;

    if( x->square != y->square )
        return x->square < y->square ? -1 : 1;
    return x->order < y->order ? -1 : (x->order > y->order ? 1 : 0);
}

void
ToriRSMapSpawns_Encode(
    const struct ToriRSMapSpawns* spawns,
    struct ToriRSMapSpawnsEncoded* out)
{
    struct Buf info;
    struct SquareRow* npc_rows;
    struct SquareRow* obj_rows;
    int n = 0;
    int o = 0;
    uint32_t npc_next = 0;
    uint32_t obj_next = 0;

    assert(spawns);
    assert(out);
    assert(spawns->npc_count >= 0);
    assert(spawns->obj_count >= 0);
    assert(spawns->npc_count == 0 || spawns->npcs);
    assert(spawns->obj_count == 0 || spawns->objs);
    assert(spawns->events.count >= 0);
    assert(spawns->events.count <= TORIRS_SPAWN_EVENT_MAX);
    assert(spawns->lane_count >= 0);
    assert(spawns->lane_count <= TORIRS_MAPSPAWNS_LANES_MAX);
    assert(spawns->file_count == 0 || spawns->files);
    memset(out, 0, sizeof(*out));

    npc_rows = malloc(((size_t)spawns->npc_count + 1) * sizeof(*npc_rows));
    obj_rows = malloc(((size_t)spawns->obj_count + 1) * sizeof(*obj_rows));
    assert(npc_rows);
    assert(obj_rows);
    for( int i = 0; i < spawns->npc_count; i++ )
    {
        const struct ToriRSServerMapNpcSpawn* row = &spawns->npcs[i];

        assert(row->npc_id >= 0);
        assert(row->level >= 0);
        assert(row->level <= 3);
        assert(row->event >= -1);
        assert(row->event < spawns->events.count);
        npc_rows[i].square = ToriRSMapSpawns_SquareId(row->x, row->z);
        npc_rows[i].order = (uint32_t)i;
    }
    for( int i = 0; i < spawns->obj_count; i++ )
    {
        const struct ToriRSServerMapObjSpawn* row = &spawns->objs[i];

        assert(row->obj_id >= 0);
        assert(row->count >= 1);
        assert(row->level >= 0);
        assert(row->level <= 3);
        obj_rows[i].square = ToriRSMapSpawns_SquareId(row->x, row->z);
        obj_rows[i].order = (uint32_t)i;
    }
    qsort(npc_rows, (size_t)spawns->npc_count, sizeof(*npc_rows), square_row_order);
    qsort(obj_rows, (size_t)spawns->obj_count, sizeof(*obj_rows), square_row_order);

    /* The squares, ascending: the union of both lists' squares. */
    out->square_ids = malloc(((size_t)spawns->npc_count + (size_t)spawns->obj_count + 1) *
                             sizeof(*out->square_ids));
    out->squares = calloc((size_t)spawns->npc_count + (size_t)spawns->obj_count + 1,
                          sizeof(*out->squares));
    out->square_sizes = malloc(((size_t)spawns->npc_count + (size_t)spawns->obj_count + 1) *
                               sizeof(*out->square_sizes));
    assert(out->square_ids);
    assert(out->squares);
    assert(out->square_sizes);
    while( n < spawns->npc_count || o < spawns->obj_count )
    {
        uint32_t square;
        int n_end = n;
        int o_end = o;
        struct Buf b;

        if( n < spawns->npc_count && o < spawns->obj_count )
            square = npc_rows[n].square < obj_rows[o].square ? npc_rows[n].square
                                                              : obj_rows[o].square;
        else
            square = n < spawns->npc_count ? npc_rows[n].square : obj_rows[o].square;
        while( n_end < spawns->npc_count && npc_rows[n_end].square == square )
            n_end++;
        while( o_end < spawns->obj_count && obj_rows[o_end].square == square )
            o_end++;

        memset(&b, 0, sizeof(b));
        put32(&b, (uint32_t)(n_end - n));
        for( ; n < n_end; n++ )
        {
            const struct ToriRSServerMapNpcSpawn* row = &spawns->npcs[npc_rows[n].order];

            put32(&b, npc_rows[n].order);
            put32(&b, (uint32_t)row->npc_id);
            put16(&b, (uint32_t)row->x);
            put16(&b, (uint32_t)row->z);
            put8(&b, (uint32_t)row->level);
            put8(&b, row->event < 0 ? TORIRS_MAPSPAWNS_NO_EVENT : (uint32_t)row->event);
        }
        put32(&b, (uint32_t)(o_end - o));
        for( ; o < o_end; o++ )
        {
            const struct ToriRSServerMapObjSpawn* row = &spawns->objs[obj_rows[o].order];

            put32(&b, obj_rows[o].order);
            put32(&b, (uint32_t)row->obj_id);
            put32(&b, (uint32_t)row->count);
            put16(&b, (uint32_t)row->x);
            put16(&b, (uint32_t)row->z);
            put8(&b, (uint32_t)row->level);
        }
        out->square_ids[out->square_count] = square;
        out->squares[out->square_count] = b.data;
        out->square_sizes[out->square_count] = b.size;
        out->square_count++;
    }
    free(npc_rows);
    free(obj_rows);

    memset(&info, 0, sizeof(info));
    put32(&info, TORIRS_MAPSPAWNS_VERSION);
    put32(&info, (uint32_t)spawns->npc_count);
    put32(&info, (uint32_t)spawns->obj_count);
    put32(&info, (uint32_t)out->square_count);
    put32(&info, (uint32_t)spawns->file_count);
    put32(&info, (uint32_t)spawns->events.count);
    put32(&info, (uint32_t)spawns->lane_count);
    put32(&info, spawns->suppression_rows);
    put32(&info, spawns->suppressed);
    for( int e = 0; e < spawns->events.count; e++ )
        put_text(&info, spawns->events.names[e]);
    for( int l = 0; l < spawns->lane_count; l++ )
        put_text(&info, spawns->lanes[l]);
    for( int f = 0; f < spawns->file_count; f++ )
    {
        const struct ToriRSMapSpawnsFile* file = &spawns->files[f];

        assert(file->path);
        assert(file->origin == TORIRS_MAPSPAWNS_ORIGIN_SPAWNS ||
               file->origin == TORIRS_MAPSPAWNS_ORIGIN_LANE);
        assert(file->npc_first == npc_next);
        assert(file->obj_first == obj_next);
        npc_next += file->npc_count;
        obj_next += file->obj_count;
        put8(&info, (uint32_t)file->origin);
        put_text(&info, file->path);
        put32(&info, file->npc_first);
        put32(&info, file->npc_count);
        put32(&info, file->obj_first);
        put32(&info, file->obj_count);
    }
    assert(npc_next == (uint32_t)spawns->npc_count);
    assert(obj_next == (uint32_t)spawns->obj_count);
    out->info = info.data;
    out->info_size = info.size;
}

/* ---- reading ---------------------------------------------------------------- */

struct Reader
{
    const uint8_t* data;
    uint32_t size;
    uint32_t at;
    int bad;
};

static uint32_t
get8(struct Reader* r)
{
    if( r->bad || r->size - r->at < 1 )
    {
        r->bad = 1;
        return 0;
    }
    return r->data[r->at++];
}

static uint32_t
get16(struct Reader* r)
{
    uint32_t v;

    if( r->bad || r->size - r->at < 2 )
    {
        r->bad = 1;
        return 0;
    }
    v = ((uint32_t)r->data[r->at] << 8) | r->data[r->at + 1];
    r->at += 2;
    return v;
}

static uint32_t
get32(struct Reader* r)
{
    uint32_t v;

    if( r->bad || r->size - r->at < 4 )
    {
        r->bad = 1;
        return 0;
    }
    v = ((uint32_t)r->data[r->at] << 24) | ((uint32_t)r->data[r->at + 1] << 16) |
        ((uint32_t)r->data[r->at + 2] << 8) | r->data[r->at + 3];
    r->at += 4;
    return v;
}

/* A 0-terminated string of at most `limit - 1` bytes; NULL when there is none. */
static const char*
get_text(
    struct Reader* r,
    size_t limit)
{
    const char* start;
    const uint8_t* end;

    if( r->bad || r->at >= r->size )
    {
        r->bad = 1;
        return NULL;
    }
    start = (const char*)r->data + r->at;
    end = memchr(r->data + r->at, 0, r->size - r->at);
    if( !end || (size_t)(end - (r->data + r->at)) >= limit )
    {
        r->bad = 1;
        return NULL;
    }
    r->at = (uint32_t)(end - r->data) + 1;
    return start;
}

static int
fail(
    struct ToriRSMapSpawns* out,
    char* why,
    size_t why_size,
    const char* fmt,
    ...)
{
    va_list args;

    if( why && why_size )
    {
        va_start(args, fmt);
        vsnprintf(why, why_size, fmt, args);
        va_end(args);
    }
    ToriRSMapSpawns_Free(out);
    return 0;
}

int
ToriRSMapSpawns_Decode(
    const uint8_t* info,
    uint32_t info_size,
    int square_count,
    const uint32_t* square_ids,
    const uint8_t* const* squares,
    const uint32_t* square_sizes,
    struct ToriRSMapSpawns* out,
    char* why,
    size_t why_size)
{
    struct Reader r;
    uint32_t version;
    uint32_t npc_count;
    uint32_t obj_count;
    uint32_t stated_squares;
    uint32_t file_count;
    uint32_t event_count;
    uint32_t lane_count;
    uint8_t* npc_seen;
    uint8_t* obj_seen;
    uint32_t npc_next = 0;
    uint32_t obj_next = 0;

    assert(info);
    assert(out);
    assert(square_count >= 0);
    assert(square_count == 0 || square_ids);
    assert(square_count == 0 || squares);
    assert(square_count == 0 || square_sizes);
    memset(out, 0, sizeof(*out));

    memset(&r, 0, sizeof(r));
    r.data = info;
    r.size = info_size;
    version = get32(&r);
    npc_count = get32(&r);
    obj_count = get32(&r);
    stated_squares = get32(&r);
    file_count = get32(&r);
    event_count = get32(&r);
    lane_count = get32(&r);
    out->suppression_rows = get32(&r);
    out->suppressed = get32(&r);
    if( r.bad )
        return fail(out, why, why_size, "the `spawns` file is %u bytes, shorter than its %u-byte "
                                        "header", info_size, INFO_FIXED);
    if( version != TORIRS_MAPSPAWNS_VERSION )
        return fail(out, why, why_size, "version %u, this reader reads %u", version,
                    TORIRS_MAPSPAWNS_VERSION);
    if( stated_squares != (uint32_t)square_count )
        return fail(out, why, why_size, "the header states %u squares, the index holds %d",
                    stated_squares, square_count);
    if( event_count > TORIRS_SPAWN_EVENT_MAX )
        return fail(out, why, why_size, "%u event names, more than %d", event_count,
                    TORIRS_SPAWN_EVENT_MAX);
    if( lane_count > TORIRS_MAPSPAWNS_LANES_MAX )
        return fail(out, why, why_size, "%u lanes, more than %d", lane_count,
                    TORIRS_MAPSPAWNS_LANES_MAX);
    if( npc_count > 0x7FFFFFFFu || obj_count > 0x7FFFFFFFu || file_count > 0x7FFFFFFFu )
        return fail(out, why, why_size, "a count past 2^31");
    for( uint32_t e = 0; e < event_count; e++ )
    {
        const char* name = get_text(&r, TORIRS_SPAWN_EVENT_NAME);

        if( !name || !name[0] )
            return fail(out, why, why_size, "event name %u is missing or not 1..%d bytes", e,
                        TORIRS_SPAWN_EVENT_NAME - 1);
        memcpy(out->events.names[e], name, strlen(name) + 1);
        out->events.count++;
    }
    for( uint32_t l = 0; l < lane_count; l++ )
    {
        const char* name = get_text(&r, TORIRS_MAPSPAWNS_LANE_NAME);

        if( !name || !name[0] )
            return fail(out, why, why_size, "lane name %u is missing or too long", l);
        memcpy(out->lanes[l], name, strlen(name) + 1);
        out->lane_count++;
    }
    out->files = calloc((size_t)file_count + 1, sizeof(*out->files));
    assert(out->files);
    for( uint32_t f = 0; f < file_count; f++ )
    {
        struct ToriRSMapSpawnsFile* file = &out->files[f];
        const char* path;

        file->origin = (int)get8(&r);
        path = get_text(&r, 4096);
        file->npc_first = get32(&r);
        file->npc_count = get32(&r);
        file->obj_first = get32(&r);
        file->obj_count = get32(&r);
        if( r.bad || !path )
            return fail(out, why, why_size, "file %u of %u is cut short", f, file_count);
        file->path = strdup(path);
        assert(file->path);
        out->file_count++;
        if( file->origin != TORIRS_MAPSPAWNS_ORIGIN_SPAWNS &&
            file->origin != TORIRS_MAPSPAWNS_ORIGIN_LANE )
            return fail(out, why, why_size, "file %u (%s): origin %d", f, file->path,
                        file->origin);
        if( file->npc_first != npc_next || file->obj_first != obj_next ||
            file->npc_count > npc_count - npc_next || file->obj_count > obj_count - obj_next )
            return fail(out, why, why_size, "file %u (%s): its ranges do not follow the "
                                            "previous file's", f, file->path);
        npc_next += file->npc_count;
        obj_next += file->obj_count;
    }
    if( npc_next != npc_count || obj_next != obj_count )
        return fail(out, why, why_size, "the files hold %u npc and %u obj rows of %u and %u",
                    npc_next, obj_next, npc_count, obj_count);
    if( r.at != r.size )
        return fail(out, why, why_size, "%u bytes after the file table", r.size - r.at);

    out->npcs = calloc((size_t)npc_count + 1, sizeof(*out->npcs));
    out->objs = calloc((size_t)obj_count + 1, sizeof(*out->objs));
    npc_seen = calloc((size_t)npc_count + 1, 1);
    obj_seen = calloc((size_t)obj_count + 1, 1);
    assert(out->npcs);
    assert(out->objs);
    assert(npc_seen);
    assert(obj_seen);
    out->npc_count = (int)npc_count;
    out->obj_count = (int)obj_count;
    for( int s = 0; s < square_count; s++ )
    {
        uint32_t rows;
        uint32_t last = 0;
        int problem = 0;

        if( s > 0 && square_ids[s] <= square_ids[s - 1] )
            problem = 1;
        memset(&r, 0, sizeof(r));
        r.data = squares[s];
        r.size = square_sizes[s];
        assert(r.data || r.size == 0);
        rows = get32(&r);
        if( !r.bad && rows > (r.size - r.at) / NPC_ROW )
            r.bad = 1;
        for( uint32_t i = 0; i < rows && !r.bad && !problem; i++ )
        {
            uint32_t order = get32(&r);
            uint32_t id = get32(&r);
            uint32_t x = get16(&r);
            uint32_t z = get16(&r);
            uint32_t level = get8(&r);
            uint32_t event = get8(&r);
            struct ToriRSServerMapNpcSpawn* row;

            if( r.bad )
                break;
            if( order >= npc_count || npc_seen[order] || (i > 0 && order <= last) ||
                id > 0x7FFFFFFFu || x >= TORIRS_MAPSPAWNS_TILE_LIMIT ||
                z >= TORIRS_MAPSPAWNS_TILE_LIMIT || level > 3 ||
                (event != TORIRS_MAPSPAWNS_NO_EVENT && event >= event_count) ||
                ToriRSMapSpawns_SquareId((int)x, (int)z) != square_ids[s] )
            {
                problem = 1;
                break;
            }
            last = order;
            npc_seen[order] = 1;
            row = &out->npcs[order];
            row->npc_id = (int)id;
            row->x = (int)x;
            row->z = (int)z;
            row->level = (int)level;
            row->event = event == TORIRS_MAPSPAWNS_NO_EVENT ? -1 : (int)event;
        }
        rows = get32(&r);
        if( !r.bad && rows > (r.size - r.at) / OBJ_ROW )
            r.bad = 1;
        for( uint32_t i = 0; i < rows && !r.bad && !problem; i++ )
        {
            uint32_t order = get32(&r);
            uint32_t id = get32(&r);
            uint32_t count = get32(&r);
            uint32_t x = get16(&r);
            uint32_t z = get16(&r);
            uint32_t level = get8(&r);
            struct ToriRSServerMapObjSpawn* row;

            if( r.bad )
                break;
            if( order >= obj_count || obj_seen[order] || (i > 0 && order <= last) ||
                id > 0x7FFFFFFFu || count < 1 || count > 0x7FFFFFFFu ||
                x >= TORIRS_MAPSPAWNS_TILE_LIMIT || z >= TORIRS_MAPSPAWNS_TILE_LIMIT || level > 3 ||
                ToriRSMapSpawns_SquareId((int)x, (int)z) != square_ids[s] )
            {
                problem = 1;
                break;
            }
            last = order;
            obj_seen[order] = 1;
            row = &out->objs[order];
            row->obj_id = (int)id;
            row->count = (int)count;
            row->x = (int)x;
            row->z = (int)z;
            row->level = (int)level;
        }
        if( r.bad || problem || r.at != r.size )
        {
            uint32_t id = square_ids[s];

            free(npc_seen);
            free(obj_seen);
            return fail(out, why, why_size,
                        "square %u (%u_%u): %s", id, id >> 8, id & 0xFF,
                        r.bad ? "cut short"
                              : (problem ? "a row out of place (order, tile, level, id, count or "
                                           "event), or squares not ascending"
                                         : "bytes after its rows"));
        }
    }
    for( uint32_t i = 0; i < npc_count; i++ )
    {
        if( !npc_seen[i] )
        {
            free(npc_seen);
            free(obj_seen);
            return fail(out, why, why_size, "no square holds npc row %u", i);
        }
    }
    for( uint32_t i = 0; i < obj_count; i++ )
    {
        if( !obj_seen[i] )
        {
            free(npc_seen);
            free(obj_seen);
            return fail(out, why, why_size, "no square holds obj row %u", i);
        }
    }
    free(npc_seen);
    free(obj_seen);
    return 1;
}
