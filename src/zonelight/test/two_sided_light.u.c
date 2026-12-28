/*
 * The light ZoneLightTask is held to: the whole scene at once, both sides of
 * every seam written, as the reference client does it. Every placement gathers
 * once over the tiles beside it (gather_adjacent_tiles), every pair a gather
 * finds is merged, and only then is anything lit. It takes the scene's extent,
 * and nothing in it is final until the last gather.
 *
 * Used by the module's test (random scenes) and by the world builder's (real
 * ones), which also times it.
 */
#include "toridraw_lighting.h"
#include "zonelight/zone_light_task.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct TwoSidedPlace
{
    int x; /* its anchor tile, 0 .. the scene's side */
    int z;
    int level;
    struct ZoneLight const* light;
    struct ZoneLightModel const* model;
    /* What comes out. */
    hsl16_t* a;
    hsl16_t* b;
    hsl16_t* c;
    struct ToriDraw_FaceInfos infos;
    uint32_t* own_words;
    /* While it is made. */
    struct ToriDraw_Normal* normals;
    struct ToriDraw_Normal* face_normals;
    struct ToriDraw_Normal* sums;
    int next;
};

struct TwoSidedLight
{
    int side; /* tiles */
    struct TwoSidedPlace* places;
    int count;
    int* heads; /* [side * side * levels], the last placement of a tile */
    /* merge_normals' scratch */
    int32_t* head;
    uint32_t* serial;
    int32_t* next;
    int* met_a;
    int* met_b;
    int bucket_cap;
    int vertex_cap;
    uint32_t build;
    long merges;
    long repeats; /* pairs merged more than once */
};

static void*
two_sided_alloc(size_t bytes)
{
    void* p = malloc(bytes ? bytes : 1);

    assert(p);
    return p;
}

static void
two_sided_ensure(struct TwoSidedPlace* p)
{
    struct ZoneLightModel const* m = p->model;
    size_t const bytes = (size_t)m->vertex_count * sizeof(*p->normals);

    if( p->normals )
        return;
    p->normals = two_sided_alloc(bytes);
    memset(p->normals, 0, bytes);
    p->sums = two_sided_alloc(bytes);
    if( m->face_infos.words && (m->face_infos.flags & TORIDRAW_FACEINFOS_ANY_FLAT) )
        p->face_normals = two_sided_alloc((size_t)m->face_count * sizeof(*p->face_normals));
    ToriDraw_CalculateVertexNormals(
        p->normals,
        p->face_normals,
        m->vertex_count,
        m->face_indices_a,
        m->face_indices_b,
        m->face_indices_c,
        m->vertices_x,
        m->vertices_y,
        m->vertices_z,
        m->face_count);
    memcpy(p->sums, p->normals, bytes);
}

static void
two_sided_hide(
    struct TwoSidedPlace* p,
    int const* met,
    int serial)
{
    struct ZoneLightModel const* m = p->model;

    for( int f = 0; f < m->face_count; f++ )
    {
        uint32_t const words = ToriDraw_FaceInfosWordCount((uint32_t)m->face_count);

        if( met[m->face_indices_a[f]] != serial || met[m->face_indices_b[f]] != serial ||
            met[m->face_indices_c[f]] != serial )
            continue;
        if( !p->own_words )
        {
            p->own_words = two_sided_alloc(words * 4u);
            memset(p->own_words, 0, words * 4u);
            if( m->face_infos.words )
                memcpy(p->own_words, m->face_infos.words, words * 4u);
            p->infos.words = p->own_words;
            p->infos.count = (uint32_t)m->face_count;
            p->infos.flags =
                (m->face_infos.flags & ~TORIDRAW_FACEINFOS_SHARED) | TORIDRAW_FACEINFOS_ANY_HIDDEN;
        }
        p->own_words[f >> 4] =
            (p->own_words[f >> 4] & ~(3u << ((f & 15) * 2))) | (2u << ((f & 15) * 2));
    }
}

static uint32_t
two_sided_hash(
    int x,
    int y,
    int z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;

    h ^= h >> 15;
    return h;
}

/* merge_normals, as the world builder had it. */
static void
two_sided_merge(
    struct TwoSidedLight* s,
    struct TwoSidedPlace* p,
    struct TwoSidedPlace* q,
    int offset_x,
    int offset_y,
    int offset_z,
    bool hides)
{
    struct ZoneLightModel const* m = p->model;
    struct ZoneLightModel const* o = q->model;
    uint32_t mask;
    int serial;
    int merged = 0;

    s->merges++;
    s->build++;
    serial = (int)s->build;
    {
        int want = 16;

        while( want < o->vertex_count * 2 )
            want <<= 1;
        if( want > s->bucket_cap )
        {
            free(s->head);
            free(s->serial);
            s->head = two_sided_alloc((size_t)want * 4u);
            s->serial = calloc((size_t)want, 4u);
            assert(s->serial);
            s->bucket_cap = want;
        }
    }
    mask = (uint32_t)s->bucket_cap - 1u;
    for( int v = 0; v < o->vertex_count; v++ )
    {
        uint32_t b;

        if( q->normals[v].face_count == 0 )
            continue;
        b = two_sided_hash(o->vertices_x[v], o->vertices_y[v], o->vertices_z[v]) & mask;
        s->next[v] = s->serial[b] == s->build ? s->head[b] : -1;
        s->serial[b] = s->build;
        s->head[b] = v;
    }
    for( int v = 0; v < m->vertex_count; v++ )
    {
        int const x = m->vertices_x[v] - offset_x;
        int const y = m->vertices_y[v] - offset_y;
        int const z = m->vertices_z[v] - offset_z;
        uint32_t const b = two_sided_hash(x, y, z) & mask;

        if( p->normals[v].face_count == 0 || s->serial[b] != s->build )
            continue;
        for( int w = s->head[b]; w != -1; w = s->next[w] )
        {
            if( x != o->vertices_x[w] || y != o->vertices_y[w] || z != o->vertices_z[w] )
                continue;
            p->sums[v].x += q->normals[w].x;
            p->sums[v].y += q->normals[w].y;
            p->sums[v].z += q->normals[w].z;
            p->sums[v].face_count += q->normals[w].face_count;
            q->sums[w].x += p->normals[v].x;
            q->sums[w].y += p->normals[v].y;
            q->sums[w].z += p->normals[v].z;
            q->sums[w].face_count += p->normals[v].face_count;
            merged++;
            s->met_a[v] = serial;
            s->met_b[w] = serial;
        }
    }
    if( merged < 3 || !hides )
        return;
    two_sided_hide(p, s->met_a, serial);
    two_sided_hide(q, s->met_b, serial);
}

/* One placement's gather: gather_adjacent_tiles and the loop over it, as the
 * world builder had them. */
static void
two_sided_gather(
    struct TwoSidedLight* s,
    int index)
{
    struct TwoSidedPlace* p = &s->places[index];
    int min_x = p->x;
    int const max_x = p->x + p->light->size_x;
    int const min_z = p->z - 1;
    int const max_z = p->z + p->light->size_z;
    bool above = false;

    if( p->model->face_count <= 0 )
        return;
    two_sided_ensure(p);
    for( int level = p->level; level <= p->level + 1; level++ )
    {
        for( int x = min_x; x <= max_x; x++ )
            for( int z = min_z; z <= max_z; z++ )
            {
                if( x < 0 || z < 0 || x >= s->side || z >= s->side || level >= ZONE_LIGHTS_LEVELS )
                    continue;
                if( !above && x < max_x && z < max_z && (z >= p->z || x >= p->x) )
                    continue;
                for( int k = s->heads[x + (z + level * s->side) * s->side]; k >= 0;
                     k = s->places[k].next )
                {
                    struct TwoSidedPlace* q = &s->places[k];

                    if( k == index || q->model->face_count <= 0 )
                        continue;
                    two_sided_ensure(q);
                    two_sided_merge(
                        s,
                        p,
                        q,
                        (x - p->x) * 128 + (q->light->size_x - p->light->size_x) * 64,
                        q->light->height - p->light->height,
                        (z - p->z) * 128 + (q->light->size_z - p->light->size_z) * 64,
                        level == p->level);
                }
            }
        min_x -= 1;
        above = true;
    }
}

/* Light `count` placements: a, b and c are the caller's, a face_count each,
 * zeroed here. */
static void
two_sided_light(
    struct TwoSidedLight* s,
    int side,
    struct TwoSidedPlace* places,
    int count,
    struct ZoneLightParams params)
{
    int const tiles = side * side * ZONE_LIGHTS_LEVELS;
    int const magnitude =
        (int)sqrt((double)(params.src_x * params.src_x + params.src_y * params.src_y +
                           params.src_z * params.src_z));

    memset(s, 0, sizeof(*s));
    s->side = side;
    s->places = places;
    s->count = count;
    s->heads = two_sided_alloc((size_t)tiles * sizeof(*s->heads));
    memset(s->heads, 0xff, (size_t)tiles * sizeof(*s->heads));
    for( int i = 0; i < count; i++ )
    {
        int* head = &s->heads[places[i].x + (places[i].z + places[i].level * side) * side];

        places[i].next = *head;
        *head = i;
        places[i].own_words = NULL;
        places[i].normals = NULL;
        places[i].face_normals = NULL;
        places[i].sums = NULL;
        places[i].infos = places[i].model->face_infos;
        if( places[i].model->vertex_count > s->vertex_cap )
            s->vertex_cap = places[i].model->vertex_count;
    }
    s->next = two_sided_alloc((size_t)s->vertex_cap * sizeof(*s->next));
    s->met_a = calloc((size_t)s->vertex_cap + 1u, sizeof(*s->met_a));
    s->met_b = calloc((size_t)s->vertex_cap + 1u, sizeof(*s->met_b));
    assert(s->met_a);
    assert(s->met_b);
    for( int i = 0; i < count; i++ )
        two_sided_gather(s, i);
    for( int i = 0; i < count; i++ )
    {
        struct TwoSidedPlace* p = &places[i];
        struct ZoneLightModel const* m = p->model;
        size_t const bytes = (size_t)(m->face_count > 0 ? m->face_count : 0) * sizeof(*p->a);

        if( m->face_count <= 0 )
            continue;
        memset(p->a, 0, bytes);
        memset(p->b, 0, bytes);
        memset(p->c, 0, bytes);
        ToriDraw_ApplyLighting(
            p->a,
            p->b,
            p->c,
            p->sums,
            p->face_normals,
            m->face_indices_a,
            m->face_indices_b,
            m->face_indices_c,
            m->face_count,
            m->face_colors,
            m->face_alphas,
            m->face_textures,
            p->infos,
            params.ambient + p->light->ambient,
            ((params.attenuation + p->light->contrast) * magnitude) >> 8,
            params.src_x,
            params.src_y,
            params.src_z,
            m->vertices_x,
            m->vertices_y,
            m->vertices_z);
        free(p->normals);
        free(p->face_normals);
        free(p->sums);
    }
    free(s->heads);
    free(s->head);
    free(s->serial);
    free(s->next);
    free(s->met_a);
    free(s->met_b);
}

static void
two_sided_free(
    struct TwoSidedPlace* places,
    int count)
{
    for( int i = 0; i < count; i++ )
        free(places[i].own_words);
}
