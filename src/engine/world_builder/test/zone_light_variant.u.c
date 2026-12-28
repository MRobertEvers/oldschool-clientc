/*
 * The light pass in another order, or on several threads at once: the scene
 * must come out the same (make test-zone-light-orders).
 *
 *   ZONE_LIGHT_SEED=<n>      the zones finished in a shuffled order
 *   ZONE_LIGHT_THREADS=<n>   every model made first, on the builder's thread;
 *                            then all zones lit by n threads, each with its own
 *                            task, taking the next zone as it is free; then the
 *                            answers put in the scene, on the builder's thread
 */
#include <pthread.h>
#include <stdatomic.h>

/* One zone's answers: for every light, its colours and any face types. */
struct ZoneVariantAnswer
{
    struct ZoneLight const* light;
    int face_count;
    hsl16_t* colours; /* a, b, c */
    struct ToriDraw_FaceInfos infos;
    uint32_t* words; /* NULL: no seam */
};

struct ZoneVariantZone
{
    struct ZoneVariantAnswer* answers;
    int count;
};

struct ZoneVariantPool
{
    struct WorldBuilder* builder;
    struct ZoneVariantZone* zones;
    atomic_int next;
};

static void*
zone_variant_alloc(size_t bytes)
{
    void* p = malloc(bytes ? bytes : 1);

    assert(p);
    return p;
}

static void*
zone_variant_thread(void* arg)
{
    struct ZoneVariantPool* pool = arg;
    struct WorldBuilder* builder = pool->builder;
    struct WorldBuildZones const* z = &builder->zones;
    struct ZoneLightParams const params = world_zone_light_params();
    struct ZoneLightTask task;
    int at;

    ZoneLightTask_Init(&task, ToriMem_Scene());
    while( (at = atomic_fetch_add(&pool->next, 1)) < z->size * z->size )
    {
        int const zone = z->order[at];
        struct ZoneVariantZone* out = &pool->zones[zone];

        world_zone_light_plan(builder, &task, zone);
        for( int i = 0; i < task.item_count; i++ )
            task.items[i].model =
                world_zone_light_model(builder, &z->placements[task.items[i].light->place]);
        out->count = task.own_count;
        out->answers = zone_variant_alloc((size_t)task.own_count * sizeof(*out->answers));
        for( int i = 0; i < task.own_count; i++ )
        {
            struct ZoneLightItem const* item = &task.items[i];
            struct ZoneVariantAnswer* a = &out->answers[i];
            int const f = item->model.face_count;

            memset(a, 0, sizeof(*a));
            a->light = item->light;
            a->face_count = f;
            a->colours = zone_variant_alloc((size_t)f * 3u * sizeof(*a->colours));
            ZoneLightTask_Light(&task, i, params, a->colours, a->colours + f, a->colours + 2 * f);
            if( item->hid )
            {
                size_t const bytes = ToriDraw_FaceInfosWordCount((uint32_t)f) * sizeof(uint32_t);

                a->words = zone_variant_alloc(bytes);
                memcpy(a->words, item->infos.words, bytes);
                a->infos = item->infos;
                a->infos.words = a->words;
            }
        }
    }
    ZoneLightTask_Free(&task);
    return NULL;
}

static void
zone_variant_put(
    struct WorldBuilder* builder,
    struct ZoneVariantAnswer* a)
{
    if( a->face_count > 0 )
    {
        size_t const bytes = (size_t)a->face_count * sizeof(*a->colours);
        struct ZoneLightItem const item = { .infos = a->infos, .hid = a->words != NULL };
        struct WorldBuildPlacement const* p = &builder->zones.placements[a->light->place];
        struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(builder->scene, p->element_id);
        struct ToriDraw_Model* m = el->model.u.model.model;

        sharelight_colours_begin(builder, el);
        memcpy(m->face_colors_a, a->colours, bytes);
        memcpy(m->face_colors_b, a->colours + a->face_count, bytes);
        memcpy(m->face_colors_c, a->colours + 2 * a->face_count, bytes);
        world_zone_light_keep(builder, p, el, &item);
    }
    free(a->colours);
    free(a->words);
}

static void
zone_variant_threads(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur,
    int threads)
{
    struct WorldBuildZones* z = &builder->zones;
    int const zones = z->size * z->size;
    struct ZoneVariantPool pool = { .builder = builder };
    pthread_t ids[16];

    assert(threads <= 16);
    for( int i = 0; i < z->placement_count; i++ )
        world_placement_make_model(builder, &z->placements[i]);
    pool.zones = zone_variant_alloc((size_t)zones * sizeof(*pool.zones));
    for( int t = 0; t < threads; t++ )
        if( pthread_create(&ids[t], NULL, zone_variant_thread, &pool) != 0 )
            abort();
    for( int t = 0; t < threads; t++ )
        pthread_join(ids[t], NULL);
    for( int zone = 0; zone < zones; zone++ )
    {
        for( int i = 0; i < pool.zones[zone].count; i++ )
            zone_variant_put(builder, &pool.zones[zone].answers[i]);
        free(pool.zones[zone].answers);
        world_zone_final_note(builder, zone, z->size);
    }
    free(pool.zones);
    cur->at = zones;
    z->finished = zones;
}

static void
world_zone_light_variant(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur)
{
    struct WorldBuildZones* z = &builder->zones;
    char const* seed = getenv("ZONE_LIGHT_SEED");
    char const* threads = getenv("ZONE_LIGHT_THREADS");
    uint64_t r = seed ? strtoull(seed, NULL, 10) * 0x9e3779b97f4a7c15ull + 1u : 0;

    for( int k = z->size * z->size - 1; seed && k > 0; k-- )
    {
        int const zone = z->order[k];
        int j;

        r ^= r << 13;
        r ^= r >> 7;
        r ^= r << 17;
        j = (int)((r >> 20) % (uint64_t)(k + 1));
        z->order[k] = z->order[j];
        z->order[j] = zone;
    }
    fprintf(
        stderr,
        "zone_light_variant: first zone %d, threads %s\n",
        z->order[0],
        threads && threads[0] ? threads : "none");
    if( threads && threads[0] )
        zone_variant_threads(builder, cur, atoi(threads));
}
