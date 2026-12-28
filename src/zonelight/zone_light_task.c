#include "zonelight/zone_light_task.h"

#include "mem/torirs_mem.h"
#include "toridraw_lighting.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* One join of an own item, with another item. */
struct ZoneLightPlanJoin
{
    int32_t item;
    int32_t offset_x;
    int32_t offset_y;
    int32_t offset_z;
    uint8_t times;
    bool hides;
};

/* ---- the task's memory ------------------------------------------------------- */

#define ZONE_LIGHT_CHUNK_BYTES ((size_t)256 * 1024)

struct ZoneLightChunk
{
    struct ZoneLightChunk* next;
    size_t bytes;
    /* 16-byte aligned. */
    _Alignas(16) unsigned char data[];
};

/* Uninitialised, good until the next Begin. */
static void*
task_bump(
    struct ZoneLightTask* task,
    size_t bytes)
{
    void* p;

    bytes = (bytes + 15u) & ~(size_t)15u;
    while( !task->chunk || task->chunk_at + bytes > task->chunk->bytes )
    {
        struct ZoneLightChunk* next = task->chunk ? task->chunk->next : task->chunks;

        if( !next )
        {
            size_t const data = bytes > ZONE_LIGHT_CHUNK_BYTES ? bytes : ZONE_LIGHT_CHUNK_BYTES;

            next = ToriMem_Alloc(task->group, sizeof(*next) + data);
            assert(next);
            next->next = NULL;
            next->bytes = data;
            if( task->chunk )
                task->chunk->next = next;
            else
                task->chunks = next;
        }
        task->chunk = next;
        task->chunk_at = 0;
    }
    p = task->chunk->data + task->chunk_at;
    task->chunk_at += bytes;
    return p;
}

/* `*array` with room for `need` of `size` bytes, its first `keep` kept. */
static void
task_reserve(
    struct ZoneLightTask* task,
    void** array,
    int* cap,
    int keep,
    int need,
    size_t size)
{
    int want = *cap ? *cap : 64;
    void* grown;

    if( need <= *cap )
        return;
    while( want < need )
        want *= 2;
    grown = ToriMem_Alloc(task->group, (size_t)want * size);
    assert(grown);
    if( keep > 0 )
        memcpy(grown, *array, (size_t)keep * size);
    ToriMem_Free(task->group, *array);
    *array = grown;
    *cap = want;
}

void
ZoneLightTask_Init(
    struct ZoneLightTask* task,
    struct ToriMem_Group* group)
{
    assert(task);
    assert(group);
    memset(task, 0, sizeof(*task));
    task->group = group;
}

void
ZoneLightTask_Free(struct ZoneLightTask* task)
{
    if( !task || !task->group )
        return;
    while( task->chunks )
    {
        struct ZoneLightChunk* next = task->chunks->next;

        ToriMem_Free(task->group, task->chunks);
        task->chunks = next;
    }
    ToriMem_Free(task->group, task->items);
    ToriMem_Free(task->group, task->joins);
    ToriMem_Free(task->group, task->found);
    ToriMem_Free(task->group, task->slots);
    ToriMem_Free(task->group, task->met_a);
    ToriMem_Free(task->group, task->met_b);
    memset(task, 0, sizeof(*task));
}

size_t
ZoneLightTask_Bytes(struct ZoneLightTask const* task)
{
    size_t bytes;

    assert(task);
    bytes = (size_t)task->item_cap * sizeof(*task->items) +
            (size_t)task->join_cap * sizeof(*task->joins) +
            (size_t)task->found_cap * sizeof(*task->found) +
            (size_t)task->slot_cap * sizeof(*task->slots) +
            (size_t)task->met_cap * (sizeof(*task->met_a) + sizeof(*task->met_b));
    for( struct ZoneLightChunk const* c = task->chunks; c; c = c->next )
        bytes += sizeof(*c) + c->bytes;
    return bytes;
}

/* ---- what is lit, and from what ------------------------------------------------ */

void
ZoneLightTask_Begin(
    struct ZoneLightTask* task,
    struct ZoneLightsAround const* around)
{
    assert(task);
    assert(task->group);
    assert(around);
    task->around = *around;
    task->item_count = 0;
    task->own_count = 0;
    task->join_count = 0;
    task->planned = 0;
    task->lit = 0;
    task->chunk = NULL;
    task->chunk_at = 0;
    memset(&task->counts, 0, sizeof(task->counts));
    if( task->slot_cap > 0 )
        memset(task->slots, 0, (size_t)task->slot_cap * sizeof(*task->slots));
}

static uint32_t
light_slot(
    struct ZoneLight const* light,
    int slot_cap)
{
    uint64_t const h = (uint64_t)(uintptr_t)light * 0x9e3779b97f4a7c15ull;

    return (uint32_t)(h >> 40) & (uint32_t)(slot_cap - 1);
}

static void
task_slot_put(
    struct ZoneLightTask* task,
    int item)
{
    uint32_t at = light_slot(task->items[item].light, task->slot_cap);

    while( task->slots[at] )
        at = (at + 1u) & (uint32_t)(task->slot_cap - 1);
    task->slots[at] = item + 1;
}

/* The item of `light`, or -1. */
static int
task_item_find(
    struct ZoneLightTask const* task,
    struct ZoneLight const* light)
{
    uint32_t at;

    if( task->slot_cap == 0 )
        return -1;
    at = light_slot(light, task->slot_cap);
    while( task->slots[at] )
    {
        if( task->items[task->slots[at] - 1].light == light )
            return task->slots[at] - 1;
        at = (at + 1u) & (uint32_t)(task->slot_cap - 1);
    }
    return -1;
}

static int
task_item_push(
    struct ZoneLightTask* task,
    struct ZoneLights const* list,
    struct ZoneLight const* light)
{
    int const item = task->item_count;
    void* items = task->items;

    task_reserve(
        task,
        &items,
        &task->item_cap,
        task->item_count,
        task->item_count + 1,
        sizeof(*task->items));
    task->items = items;
    memset(&task->items[item], 0, sizeof(task->items[item]));
    task->items[item].list = list;
    task->items[item].light = light;
    task->item_count++;
    if( task->item_count * 2 > task->slot_cap )
    {
        int const cap = task->slot_cap ? task->slot_cap * 2 : 1024;

        ToriMem_Free(task->group, task->slots);
        task->slots = ToriMem_Calloc(task->group, (size_t)cap, sizeof(*task->slots));
        assert(task->slots);
        task->slot_cap = cap;
        for( int i = 0; i < item; i++ )
            task_slot_put(task, i);
    }
    task_slot_put(task, item);
    return item;
}

static void
task_own_push(
    struct ZoneLightTask* task,
    struct ZoneLights const* list,
    struct ZoneLight const* light)
{
    int item;

    assert(!task->planned);
    assert(task_item_find(task, light) < 0);
    item = task_item_push(task, list, light);
    task->items[item].own = true;
    task->own_count = task->item_count;
}

void
ZoneLightTask_Add(
    struct ZoneLightTask* task,
    struct ZoneLights const* list,
    int index)
{
    assert(task);
    assert(list);
    assert(index >= 0);
    assert(index < list->count);
    task_own_push(task, list, &list->lights[index]);
}

void
ZoneLightTask_AddAlone(
    struct ZoneLightTask* task,
    struct ZoneLight const* light)
{
    assert(task);
    assert(light);
    task_own_push(task, NULL, light);
}

void
ZoneLightTask_AddZone(
    struct ZoneLightTask* task,
    struct ZoneLights const* list)
{
    assert(list);
    for( int i = 0; i < list->count; i++ )
        ZoneLightTask_Add(task, list, i);
}

/* The joins of one light into task->found. */
static int
task_find_joins(
    struct ZoneLightTask* task,
    struct ZoneLights const* list,
    int index)
{
    int count = ZoneLights_Joins(&task->around, list, index, task->found, task->found_cap);

    if( count > task->found_cap )
    {
        void* found = task->found;

        task_reserve(task, &found, &task->found_cap, 0, count, sizeof(*task->found));
        task->found = found;
        count = ZoneLights_Joins(&task->around, list, index, task->found, task->found_cap);
    }
    return count;
}

void
ZoneLightTask_Plan(struct ZoneLightTask* task)
{
    assert(task);
    assert(!task->planned);
    for( int i = 0; i < task->own_count; i++ )
    {
        struct ZoneLights const* list = task->items[i].list;
        int const count =
            list ? task_find_joins(task, list, (int)(task->items[i].light - list->lights)) : 0;
        void* joins = task->joins;

        task_reserve(
            task,
            &joins,
            &task->join_cap,
            task->join_count,
            task->join_count + count,
            sizeof(*task->joins));
        task->joins = joins;
        task->items[i].join_first = task->join_count;
        task->counts.joins += count;
        for( int j = 0; j < count; j++ )
        {
            struct ZoneLightJoin const* found = &task->found[j];
            int item = task_item_find(task, found->other);

            /* Two of the task's own: both sides at once, at the first. */
            if( item >= 0 && item < i )
                continue;
            if( item < 0 )
                item = task_item_push(task, found->list, found->other);
            task->joins[task->join_count++] = (struct ZoneLightPlanJoin){
                .item = item,
                .offset_x = found->offset_x,
                .offset_y = found->offset_y,
                .offset_z = found->offset_z,
                .times = found->times,
                .hides = found->hides,
            };
        }
        task->items[i].join_count = task->join_count - task->items[i].join_first;
    }
    task->planned = 1;
}

/* ---- one placement's own part --------------------------------------------------- */

static bool
infos_any_flat(struct ToriDraw_FaceInfos infos)
{
    return infos.words && (infos.flags & TORIDRAW_FACEINFOS_ANY_FLAT) != 0;
}

/* The item's own normals: of nothing but its own faces. */
static void
item_normals(
    struct ZoneLightTask* task,
    struct ZoneLightItem* item)
{
    struct ZoneLightModel const* m = &item->model;
    size_t const vertex_bytes = (size_t)m->vertex_count * sizeof(struct ToriDraw_Normal);

    if( item->normals )
        return;
    item->normals = task_bump(task, vertex_bytes);
    memset(item->normals, 0, vertex_bytes);
    if( item->own && infos_any_flat(m->face_infos) )
        item->face_normals =
            task_bump(task, (size_t)m->face_count * sizeof(struct ToriDraw_Normal));
    ToriDraw_CalculateVertexNormals(
        item->normals,
        item->face_normals,
        m->vertex_count,
        m->face_indices_a,
        m->face_indices_b,
        m->face_indices_c,
        m->vertices_x,
        m->vertices_y,
        m->vertices_z,
        m->face_count);
    if( !item->own )
        return;
    item->sums = task_bump(task, vertex_bytes);
    memcpy(item->sums, item->normals, vertex_bytes);
}

static void
item_bounds(struct ZoneLightItem* item)
{
    struct ZoneLightModel const* m = &item->model;
    vertexint_t const* const axes[3] = { m->vertices_x, m->vertices_y, m->vertices_z };

    if( item->bounded )
        return;
    item->bounded = true;
    for( int axis = 0; axis < 3; axis++ )
    {
        vertexint_t const* v = axes[axis];
        vertexint_t low = INT16_MAX;
        vertexint_t high = INT16_MIN;

        for( int i = 0; i < m->vertex_count; i++ )
        {
            low = v[i] < low ? v[i] : low;
            high = v[i] > high ? v[i] : high;
        }
        item->min[axis] = low;
        item->max[axis] = high;
    }
}

static uint32_t
position_hash(
    int x,
    int y,
    int z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;

    h ^= h >> 15;
    return h;
}

/* The item's vertices by position: those a face uses. */
static void
item_index(
    struct ZoneLightTask* task,
    struct ZoneLightItem* item)
{
    struct ZoneLightModel const* m = &item->model;
    uint32_t buckets = 16;

    if( item->buckets )
        return;
    assert(item->normals);
    while( buckets < (uint32_t)m->vertex_count * 2u )
        buckets <<= 1;
    item->bucket_mask = buckets - 1u;
    item->buckets = task_bump(task, buckets * sizeof(*item->buckets));
    memset(item->buckets, 0xff, buckets * sizeof(*item->buckets));
    item->chain = task_bump(task, (size_t)m->vertex_count * sizeof(*item->chain));
    for( int v = 0; v < m->vertex_count; v++ )
    {
        uint32_t b;

        if( item->normals[v].face_count == 0 )
            continue;
        b = position_hash(m->vertices_x[v], m->vertices_y[v], m->vertices_z[v]) & item->bucket_mask;
        item->chain[v] = item->buckets[b];
        item->buckets[b] = v;
    }
}

/* ---- a seam --------------------------------------------------------------------- */

static void
sum_add(
    struct ToriDraw_Normal* sum,
    struct ToriDraw_Normal const* n,
    int times)
{
    sum->x = (int16_t)(sum->x + n->x * times);
    sum->y = (int16_t)(sum->y + n->y * times);
    sum->z = (int16_t)(sum->z + n->z * times);
    sum->face_count = (uint16_t)(sum->face_count + n->face_count * times);
}

/* Hide the faces of `item` whose three corners were all met. */
static void
hide_met_faces(
    struct ZoneLightTask* task,
    struct ZoneLightItem* item,
    uint32_t const* met)
{
    struct ZoneLightModel const* m = &item->model;
    uint32_t const serial = task->met_serial;
    uint32_t* words = NULL;

    for( int f = 0; f < m->face_count; f++ )
    {
        if( met[m->face_indices_a[f]] != serial || met[m->face_indices_b[f]] != serial ||
            met[m->face_indices_c[f]] != serial )
            continue;
        if( !item->hid )
        {
            uint32_t const count = ToriDraw_FaceInfosWordCount((uint32_t)m->face_count);

            words = task_bump(task, count * sizeof(*words));
            if( m->face_infos.words )
                memcpy(words, m->face_infos.words, count * sizeof(*words));
            else
                memset(words, 0, count * sizeof(*words));
            item->infos = m->face_infos;
            item->infos.words = words;
            item->infos.count = (uint32_t)m->face_count;
            item->infos.flags |= TORIDRAW_FACEINFOS_SHARED | TORIDRAW_FACEINFOS_ANY_HIDDEN;
            item->hid = true;
        }
        /* The task's own words, made above. */
        words = (uint32_t*)item->infos.words;
        words[f >> 4] = (words[f >> 4] & ~(3u << (f & 15) * 2)) | 2u << (f & 15) * 2;
    }
}

/* One join: `a`, which is being lit, and `b`, which is another of the task's
 * own or a halo placement. */
static void
work_seam(
    struct ZoneLightTask* task,
    struct ZoneLightItem* a,
    struct ZoneLightItem* b,
    struct ZoneLightPlanJoin const* join)
{
    struct ZoneLightModel const* mb = &b->model;
    int const offset[3] = { join->offset_x, join->offset_y, join->offset_z };
    int meetings = 0;

    if( mb->face_count <= 0 )
        return;
    task->counts.seams++;
    task->counts.halo_seams += !b->own;
    item_bounds(a);
    item_bounds(b);
    for( int axis = 0; axis < 3; axis++ )
        if( b->min[axis] + offset[axis] > a->max[axis] ||
            b->max[axis] + offset[axis] < a->min[axis] )
            return;
    item_index(task, a);
    task->met_serial++;
    for( int v = 0; v < mb->vertex_count; v++ )
    {
        int const x = mb->vertices_x[v] + offset[0];
        int const y = mb->vertices_y[v] + offset[1];
        int const z = mb->vertices_z[v] + offset[2];
        int32_t at;

        if( x < a->min[0] || x > a->max[0] || y < a->min[1] || y > a->max[1] || z < a->min[2] ||
            z > a->max[2] )
            continue;
        at = a->buckets[position_hash(x, y, z) & a->bucket_mask];
        for( ; at >= 0; at = a->chain[at] )
        {
            if( a->model.vertices_x[at] != x || a->model.vertices_y[at] != y ||
                a->model.vertices_z[at] != z )
                continue;
            if( !b->normals )
            {
                item_normals(task, b);
                task->counts.halo_met += !b->own;
            }
            if( b->normals[v].face_count == 0 )
                break;
            sum_add(&a->sums[at], &b->normals[v], join->times);
            if( b->own )
                sum_add(&b->sums[v], &a->normals[at], join->times);
            task->met_a[at] = task->met_serial;
            task->met_b[v] = task->met_serial;
            meetings++;
        }
    }
    if( meetings < 3 || !join->hides )
        return;
    hide_met_faces(task, a, task->met_a);
    if( b->own )
        hide_met_faces(task, b, task->met_b);
}

/* ---- one placement -------------------------------------------------------------- */

static void
task_met_reserve(
    struct ZoneLightTask* task,
    int vertices)
{
    int cap = task->met_cap ? task->met_cap : 1024;

    if( vertices <= task->met_cap )
        return;
    while( cap < vertices )
        cap *= 2;
    ToriMem_Free(task->group, task->met_a);
    ToriMem_Free(task->group, task->met_b);
    task->met_a = ToriMem_Calloc(task->group, (size_t)cap, sizeof(*task->met_a));
    assert(task->met_a);
    task->met_b = ToriMem_Calloc(task->group, (size_t)cap, sizeof(*task->met_b));
    assert(task->met_b);
    task->met_cap = cap;
    task->met_serial = 0;
}

void
ZoneLightTask_Light(
    struct ZoneLightTask* task,
    int own,
    struct ZoneLightParams params,
    hsl16_t* a,
    hsl16_t* b,
    hsl16_t* c)
{
    struct ZoneLightItem* item;
    struct ZoneLightModel const* m;
    size_t colour_bytes;
    int magnitude;

    assert(task);
    assert(task->planned);
    /* A seam between two own items is worked on once, at the first. */
    assert(own == task->lit);
    assert(own < task->own_count);
    task->lit++;
    item = &task->items[own];
    m = &item->model;
    if( m->face_count <= 0 )
        return;
    assert(a);
    assert(b);
    assert(c);
    if( own == 0 || !task->met_a )
        for( int i = 0; i < task->item_count; i++ )
            task_met_reserve(task, task->items[i].model.vertex_count);

    item_normals(task, item);
    for( int j = item->join_first; j < item->join_first + item->join_count; j++ )
        work_seam(task, item, &task->items[task->joins[j].item], &task->joins[j]);

    /* A corner the light does not write is the same after a second light as
     * after the first. */
    colour_bytes = (size_t)m->face_count * sizeof(*a);
    memset(a, 0, colour_bytes);
    memset(b, 0, colour_bytes);
    memset(c, 0, colour_bytes);
    magnitude = (int)sqrt((double)(params.src_x * params.src_x + params.src_y * params.src_y +
                                   params.src_z * params.src_z));
    ToriDraw_ApplyLighting(
        a,
        b,
        c,
        item->sums,
        item->face_normals,
        m->face_indices_a,
        m->face_indices_b,
        m->face_indices_c,
        m->face_count,
        m->face_colors,
        m->face_alphas,
        m->face_textures,
        item->hid ? item->infos : m->face_infos,
        params.ambient + item->light->ambient,
        ((params.attenuation + item->light->contrast) * magnitude) >> 8,
        params.src_x,
        params.src_y,
        params.src_z,
        m->vertices_x,
        m->vertices_y,
        m->vertices_z);
}
