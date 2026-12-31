/*
 * ZoneLights and ZoneLightTask alone (zonelight/), against the light of the
 * whole scene at once (two_sided_light.u.c), over random scenes: footprints of
 * 0 to 32 tiles, four levels, models shared between placements, seams of every
 * kind (faces already flat, hidden or black, textures, vertices no face uses,
 * degenerate faces), and int16 sums driven past their range.
 *
 *   the joins      ZoneLights_Joins against every pair of gathers, tile by tile
 *   any order      zones lit first to last, last to first and shuffled
 *   threads        2 and 4 at once, a task each
 *   read only      no model changes
 *
 *   zonelight_test [threads-only]
 */
#include "mem/torirs_mem.h"
#include "zonelight/test/two_sided_light.u.c"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

#define ZONES 7
#define SIDE (ZONES * 8)
#define PLACES_MAX 6000
#define MODELS 160
/* Where the scene stands in the world: joins are asked in world tiles. */
#define BASE_ZONE_X 401
#define BASE_ZONE_Z 428

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) && g_failures++ < 20 )                                                         \
        {                                                                                          \
            printf("  FAIL: " __VA_ARGS__);                                                        \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static uint64_t g_seed;

static int
rnd(int n)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return (int)((g_seed >> 20) % (uint64_t)n);
}

static struct ZoneLightParams const k_params = { 64, 768, -50, -10, -50 };

/* ---- a scene -------------------------------------------------------------------- */

struct TestModel
{
    struct ZoneLightModel m;
    int size_x;
    int size_z;
};

struct TestScene
{
    struct TestModel models[MODELS];
    int count;
    struct ZoneLight lights[PLACES_MAX]; /* .place: its index */
    int zone_of[PLACES_MAX];
    struct ZoneLights* lists[ZONES * ZONES];
    struct TwoSidedPlace want[PLACES_MAX];
    /* What the zones made: a, b, c in one block, and the face types. */
    hsl16_t* got[PLACES_MAX];
    uint32_t* got_words[PLACES_MAX]; /* NULL: the model's own */
    uint32_t got_flags[PLACES_MAX];
};

static void*
take(size_t bytes)
{
    void* p = calloc(1, bytes ? bytes : 1);

    assert(p);
    return p;
}

static struct TestModel
model_make(
    int size_x,
    int size_z)
{
    struct TestModel t = { 0 };
    struct ZoneLightModel* m = &t.m;
    int const dense = rnd(4) == 0;
    int const v = rnd(12) == 0 ? 0 : 6 + rnd(dense ? 260 : 40);
    int const f = v == 0 ? 0 : 4 + rnd(dense ? 400 : 60);

    t.size_x = size_x;
    t.size_z = size_z;
    m->vertex_count = v;
    m->face_count = f;
    if( f == 0 )
        return t;
    m->vertices_x = take((size_t)v * 2u);
    m->vertices_y = take((size_t)v * 2u);
    m->vertices_z = take((size_t)v * 2u);
    for( int i = 0; i < v; i++ )
    {
        /* Mostly on its footprint's edges, where the neighbours' are. */
        int const edge = rnd(5);

        m->vertices_x[i] = (int16_t)(edge == 0   ? -64 * size_x
                                     : edge == 1 ? 64 * size_x
                                                 : (rnd(2 * size_x + 1) - size_x) * 64);
        m->vertices_z[i] = (int16_t)(edge == 2   ? -64 * size_z
                                     : edge == 3 ? 64 * size_z
                                                 : (rnd(2 * size_z + 1) - size_z) * 64);
        m->vertices_y[i] = (int16_t)(-32 * rnd(4));
    }
    m->face_indices_a = take((size_t)f * 2u);
    m->face_indices_b = take((size_t)f * 2u);
    m->face_indices_c = take((size_t)f * 2u);
    m->face_colors = take((size_t)f * 2u);
    if( rnd(3) == 0 )
        m->face_alphas = take((size_t)f);
    if( rnd(3) == 0 )
        m->face_textures = take((size_t)f * 2u);
    for( int i = 0; i < f; i++ )
    {
        /* The last vertices are used by no face. */
        int const used = v - v / 8;

        m->face_indices_a[i] = (int16_t)rnd(used);
        m->face_indices_b[i] = (int16_t)rnd(used);
        m->face_indices_c[i] = rnd(20) == 0 ? m->face_indices_a[i] : (int16_t)rnd(used);
        ((hsl16_t*)m->face_colors)[i] = (hsl16_t)rnd(65536);
        if( m->face_alphas )
            m->face_alphas[i] = (alphaint_t)(rnd(4) == 0 ? 252 + rnd(4) : 0);
        if( m->face_textures )
            m->face_textures[i] = (int16_t)(rnd(2) ? -1 : rnd(50));
    }
    m->face_infos = ToriDraw_FaceInfosZero(f);
    if( rnd(3) == 0 )
    {
        uint8_t types[512];

        assert(f <= 512);
        for( int i = 0; i < f; i++ )
            types[i] = (uint8_t)(rnd(3) ? 0 : rnd(4));
        m->face_infos = ToriDraw_FaceInfosPack(types, f);
    }
    return t;
}

static void
model_free(struct ZoneLightModel* m)
{
    free(m->vertices_x);
    free(m->vertices_y);
    free(m->vertices_z);
    free(m->face_indices_a);
    free(m->face_indices_b);
    free(m->face_indices_c);
    free((void*)m->face_colors);
    free(m->face_alphas);
    free(m->face_textures);
    ToriDraw_FaceInfosFree(&m->face_infos);
}

static uint64_t
sum_bytes(
    uint64_t h,
    void const* bytes,
    size_t size)
{
    uint8_t const* p = bytes;

    for( size_t i = 0; p && i < size; i++ )
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static uint64_t
models_sum(struct TestScene const* s)
{
    uint64_t h = 1469598103934665603ull;

    for( int i = 0; i < MODELS; i++ )
    {
        struct ZoneLightModel const* m = &s->models[i].m;
        size_t const v = (size_t)m->vertex_count * 2u;
        size_t const f = (size_t)m->face_count;

        h = sum_bytes(
            sum_bytes(sum_bytes(h, m->vertices_x, v), m->vertices_y, v), m->vertices_z, v);
        h = sum_bytes(sum_bytes(h, m->face_indices_a, f * 2), m->face_indices_b, f * 2);
        h = sum_bytes(sum_bytes(h, m->face_indices_c, f * 2), m->face_colors, f * 2);
        h = sum_bytes(sum_bytes(h, m->face_alphas, f), m->face_textures, f * 2);
        h = sum_bytes(h, m->face_infos.words, ToriDraw_FaceInfosWordCount((uint32_t)f) * 4u);
    }
    return h;
}

/* A footprint side: one tile mostly, now and then a hall, or a config's 0 --
 * the only one that has two gathers cover each other. */
static int
footprint(void)
{
    int const r = rnd(100);

    return r == 0 ? 0 : r < 80 ? 1 : r < 95 ? 2 + rnd(3) : r < 99 ? 5 + rnd(8) : 13 + rnd(20);
}

static void
scene_make(
    struct TestScene* s,
    uint64_t seed)
{
    struct ZoneLight in_zone[PLACES_MAX];

    memset(s, 0, sizeof(*s));
    g_seed = seed * 0x9e3779b97f4a7c15ull + 1u;
    for( int i = 0; i < MODELS; i++ )
        s->models[i] = model_make(footprint(), footprint());
    s->count = 500 + rnd(PLACES_MAX - 500);
    for( int i = 0; i < s->count; i++ )
    {
        int const model = rnd(MODELS);
        int const x = rnd(SIDE);
        int const z = rnd(SIDE);
        int const level = rnd(3) ? 0 : rnd(4);

        s->lights[i] = (struct ZoneLight){
            .model = (uint32_t)model,
            .place = (uint32_t)i,
            .ambient = (int16_t)(rnd(3) ? 0 : rnd(60) - 30),
            .contrast = (int16_t)(rnd(3) ? 0 : 25 * rnd(40)),
            .height = (int16_t)(-32 * rnd(2) - 96 * level),
            .tile = ZoneLight_Tile(x, z, level),
            .size_x = (uint8_t)s->models[model].size_x,
            .size_z = (uint8_t)s->models[model].size_z,
        };
        s->zone_of[i] = (x >> 3) + (z >> 3) * ZONES;
        s->want[i] = (struct TwoSidedPlace){
            .x = x,
            .z = z,
            .level = level,
            .light = &s->lights[i],
            .model = &s->models[model].m,
            .a = take((size_t)s->models[model].m.face_count * 6u),
        };
        s->want[i].b = s->want[i].a + s->models[model].m.face_count;
        s->want[i].c = s->want[i].b + s->models[model].m.face_count;
        s->got[i] = take((size_t)s->models[model].m.face_count * 6u);
    }
    for( int zone = 0; zone < ZONES * ZONES; zone++ )
    {
        int n = 0;

        for( int i = 0; i < s->count; i++ )
            if( s->zone_of[i] == zone )
                in_zone[n++] = s->lights[i];
        s->lists[zone] = ZoneLights_Write(
            take(ZoneLights_Bytes(n)),
            BASE_ZONE_X + zone % ZONES,
            BASE_ZONE_Z + zone / ZONES,
            in_zone,
            n);
    }
}

static void
scene_forget(struct TestScene* s)
{
    for( int i = 0; i < s->count; i++ )
    {
        free(s->got_words[i]);
        s->got_words[i] = NULL;
        memset(s->got[i], 0xAB, (size_t)s->want[i].model->face_count * 6u);
    }
}

static void
scene_free(struct TestScene* s)
{
    scene_forget(s);
    two_sided_free(s->want, s->count);
    for( int i = 0; i < s->count; i++ )
    {
        free(s->want[i].a);
        free(s->got[i]);
    }
    for( int zone = 0; zone < ZONES * ZONES; zone++ )
        free(s->lists[zone]);
    for( int i = 0; i < MODELS; i++ )
        model_free(&s->models[i].m);
}

/* ---- lighting it ------------------------------------------------------------------- */

/* Light what was added to `task`. */
static void
task_run(
    struct TestScene* s,
    struct ZoneLightTask* task)
{
    ZoneLightTask_Plan(task);
    for( int i = 0; i < task->item_count; i++ )
        task->items[i].model = s->models[task->items[i].light->model].m;
    for( int i = 0; i < task->own_count; i++ )
    {
        struct ZoneLightItem const* item = &task->items[i];
        uint32_t const place = item->light->place;
        int const f = item->model.face_count;

        ZoneLightTask_Light(
            task, i, k_params, s->got[place], s->got[place] + f, s->got[place] + 2 * f);
        if( item->hid )
        {
            size_t const bytes = ToriDraw_FaceInfosWordCount((uint32_t)f) * 4u;
            uint32_t* words = take(bytes);

            memcpy(words, item->infos.words, bytes);
            free(s->got_words[place]);
            s->got_words[place] = words;
            s->got_flags[place] = item->infos.flags;
        }
    }
}

static void
scene_compare(
    struct TestScene* s,
    char const* what)
{
    for( int i = 0; i < s->count; i++ )
    {
        struct TwoSidedPlace const* w = &s->want[i];
        struct ToriDraw_FaceInfos got = w->model->face_infos;
        int const f = w->model->face_count;

        if( s->got_words[i] )
        {
            got.words = s->got_words[i];
            got.flags = s->got_flags[i];
        }
        CHECK(memcmp(s->got[i], w->a, (size_t)f * 6u) == 0, "%s: placement %d's colours", what, i);
        CHECK(
            f == 0 || (!got.words == !w->infos.words &&
                       (got.flags & TORIDRAW_FACEINFOS_ANY_MASK) ==
                           (w->infos.flags & TORIDRAW_FACEINFOS_ANY_MASK) &&
                       ToriDraw_FaceInfosEqual(got, w->infos)),
            "%s: placement %d's face types",
            what,
            i);
    }
}

static void
test_joins(struct TestScene* s)
{
    struct ZoneLights const* const* lists = (struct ZoneLights const* const*)s->lists;
    struct ZoneLightsAround const around =
        ZoneLightsAround_Make(lists, BASE_ZONE_X, BASE_ZONE_Z, ZONES, ZONES);
    static uint8_t want[PLACES_MAX];
    static struct ZoneLightJoin joins[PLACES_MAX];
    int const step = s->count / 400 + 1;

    for( int i = 0; i < s->count; i += step )
    {
        struct ZoneLights const* list = s->lists[s->zone_of[i]];
        int index = 0;
        int count;
        int left = 0;

        while( list->lights[index].place != (uint32_t)i )
            index++;
        memset(want, 0, (size_t)s->count);
        /* Each gather of the two, written as the tiles it lists. */
        for( int k = 0; k < s->count; k++ )
            for( int way = 0; way < 2 && k != i; way++ )
            {
                struct TwoSidedPlace const* p = &s->want[way ? k : i];
                struct TwoSidedPlace const* q = &s->want[way ? i : k];
                int const inside = q->x >= p->x - (q->level > p->level) &&
                                   q->x <= p->x + p->light->size_x && q->z >= p->z - 1 &&
                                   q->z <= p->z + p->light->size_z;

                if( q->level == p->level )
                    want[k] += inside &&
                               !(q->x < p->x + p->light->size_x && q->z < p->z + p->light->size_z);
                else if( q->level == p->level + 1 )
                    want[k] += inside;
            }
        count = ZoneLights_Joins(&around, list, index, joins, PLACES_MAX);
        for( int j = 0; j < count; j++ )
        {
            uint32_t const k = joins[j].other->place;

            CHECK(want[k] == joins[j].times, "join %d of %d: %d gathers", (int)k, i, want[k]);
            CHECK(
                joins[j].hides == (s->want[k].level == s->want[i].level),
                "join %d of %d",
                (int)k,
                i);
            want[k] = 0;
        }
        for( int k = 0; k < s->count; k++ )
            left += want[k];
        CHECK(left == 0, "placement %d: %d joins not found", i, left);
    }
}

static void
test_orders(
    struct TestScene* s,
    struct ZoneLightTask* task)
{
    struct ZoneLights const* const* lists = (struct ZoneLights const* const*)s->lists;
    struct ZoneLightsAround const around =
        ZoneLightsAround_Make(lists, BASE_ZONE_X, BASE_ZONE_Z, ZONES, ZONES);

    for( int pass = 0; pass < 4; pass++ )
    {
        int order[ZONES * ZONES];

        for( int k = 0; k < ZONES * ZONES; k++ )
            order[k] = pass == 1 ? ZONES * ZONES - 1 - k : k;
        for( int k = ZONES * ZONES - 1; pass > 1 && k > 0; k-- )
        {
            int const j = rnd(k + 1);
            int const t = order[k];

            order[k] = order[j];
            order[j] = t;
        }
        scene_forget(s);
        for( int k = 0; k < ZONES * ZONES; k++ )
        {
            ZoneLightTask_Begin(task, &around);
            ZoneLightTask_AddZone(task, s->lists[order[k]]);
            task_run(s, task);
        }
        scene_compare(s, "any order");
    }
}

/* One that joins nobody is lit as a scene of its own would light it. */
static void
test_alone(
    struct TestScene* s,
    struct ZoneLightTask* task)
{
    struct ZoneLights const* none = NULL;
    struct ZoneLightsAround const around = ZoneLightsAround_Make(&none, 0, 0, 1, 1);

    ZoneLightTask_Begin(task, &around);
    for( int i = 0; i < 100; i++ )
        ZoneLightTask_AddAlone(task, &s->lights[i]);
    scene_forget(s);
    task_run(s, task);
    CHECK(task->item_count == 100, "one that joins nobody has a halo");
    for( int i = 0; i < 100; i++ )
    {
        size_t const bytes = (size_t)s->want[i].model->face_count * 6u;
        hsl16_t* a = take(bytes);
        struct TwoSidedPlace alone = s->want[i];
        struct TwoSidedLight whole;

        alone.a = a;
        alone.b = a + s->want[i].model->face_count;
        alone.c = alone.b + s->want[i].model->face_count;
        two_sided_light(&whole, SIDE, &alone, 1, k_params);
        CHECK(memcmp(a, s->got[i], bytes) == 0, "placement %d alone", i);
        free(a);
    }
}

struct Lighter
{
    struct TestScene* scene;
    atomic_int* next;
};

static void*
lighter_main(void* arg)
{
    struct Lighter* self = arg;
    struct ZoneLights const* const* lists = (struct ZoneLights const* const*)self->scene->lists;
    struct ZoneLightsAround const around =
        ZoneLightsAround_Make(lists, BASE_ZONE_X, BASE_ZONE_Z, ZONES, ZONES);
    struct ZoneLightTask task;
    int zone;

    ZoneLightTask_Init(&task, ToriMem_Scene());
    while( (zone = atomic_fetch_add(self->next, 1)) < ZONES * ZONES )
    {
        ZoneLightTask_Begin(&task, &around);
        ZoneLightTask_AddZone(&task, self->scene->lists[zone]);
        task_run(self->scene, &task);
    }
    ZoneLightTask_Free(&task);
    return NULL;
}

static void
test_threads(
    struct TestScene* s,
    int threads)
{
    pthread_t ids[4];
    struct Lighter self[4];
    atomic_int next = 0;

    scene_forget(s);
    for( int t = 0; t < threads; t++ )
    {
        self[t] = (struct Lighter){ s, &next };
        if( pthread_create(&ids[t], NULL, lighter_main, &self[t]) != 0 )
            abort();
    }
    for( int t = 0; t < threads; t++ )
        pthread_join(ids[t], NULL);
    scene_compare(s, "threads");
}

int
main(
    int argc,
    char** argv)
{
    int const threads_only = argc > 1 && strcmp(argv[1], "threads-only") == 0;
    static struct TestScene scene;
    struct ZoneLightTask task;
    long placements = 0;
    long merges = 0;
    long hidden = 0;

    ToriMem_Init();
    ZoneLightTask_Init(&task, ToriMem_Scene());
    for( int seed = 1; seed <= 12; seed++ )
    {
        struct TwoSidedLight whole;
        uint64_t before;

        scene_make(&scene, (uint64_t)seed);
        before = models_sum(&scene);
        two_sided_light(&whole, SIDE, scene.want, scene.count, k_params);
        placements += scene.count;
        merges += whole.merges;
        for( int i = 0; i < scene.count; i++ )
            hidden += scene.want[i].own_words != NULL;
        if( !threads_only )
        {
            test_joins(&scene);
            test_orders(&scene, &task);
            test_alone(&scene, &task);
        }
        test_threads(&scene, 2);
        test_threads(&scene, 4);
        CHECK(models_sum(&scene) == before, "seed %d: a model changed", seed);
        scene_free(&scene);
    }
    ZoneLightTask_Free(&task);
    /* The scenes must hold what is being tested. */
    CHECK(merges > placements, "%ld merges in %ld placements", merges, placements);
    CHECK(hidden > placements / 20, "%ld placements with a seam", hidden);
    printf(
        "zonelight_test: %s (%ld placements, %ld merges, %ld with hidden seams)\n",
        g_failures ? "FAILED" : "OK",
        placements,
        merges,
        hidden);
    return g_failures ? 1 : 0;
}
