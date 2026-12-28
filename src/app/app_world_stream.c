/*
 * The world coming in after its rebuild committed.
 *
 * A background rebuild commits when the region of its scene is there
 * (app_world_job.c): heights, collision, records, everything the game reads.
 * What is drawn of it comes after, a zone at a time, nearest first, and this
 * unit sees it in:
 *
 *   the makers     sealed tasks, one a zone (coop/kinds/coop_world.h);
 *   the landing    a zone that has come is read onto its elements
 *                  (WorldBuilder_ZoneGet), here and nowhere else, as the
 *                  frame has time;
 *   the picture    what a zone shows meanwhile, and when anything is drawn at
 *                  all, is the scene's and the renderer's (toridraw_scene.h,
 *                  THE STREAM). The game never asks.
 *
 * A zone made and not shown yet is memory the last picture has not given back,
 * so no more than APP_WORLD_AHEAD_BYTES of them are asked for.
 * There is no second scene.
 *
 * A REBUILD that arrives meanwhile starts a job of its own, and these zones go
 * on coming until that one commits: then what is still being made is let go.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "coop/kinds/coop_world.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_rebuild_job.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"

/* What may be made, or being made, and not shown yet: the memory the picture is
 * ahead by. When what is made is landed, baked and sent is the frame's to say
 * (ledger/ledger.h), not this. */
#define APP_WORLD_AHEAD_BYTES ((uint64_t)8 * 1024 * 1024)
/* What a zone being made is counted as, until one has come. */
#define APP_WORLD_ZONE_GUESS_BYTES ((uint64_t)64 * 1024)
/* Old elements freed a call, that stand in for nothing: a zone's worth or two
 * (their models go to the graveyard, which is drained in its own time). */
#define APP_WORLD_LOOSE_PER_CALL 512

int
App_WorldStreaming(struct App const* app)
{
    assert(app);
    return app->world_stream.open;
}

void
app_world_stream_anims(struct App* app)
{
    struct AppRebuildWindow* window = &app->rebuild_window;
    struct World* world = app->world;
    int kept = 0;

    for( int i = 0; i < window->loc_anim_count; i++ )
    {
        struct AppRebuildWindowLocAnim const rec = window->loc_anims[i];
        int const x = rec.abs_x - world->_base_tile_x;
        int const z = rec.abs_z - world->_base_tile_z;
        struct WorldEntity_Scenery const* sc;
        int at;

        if( x < 0 || z < 0 || x >= world->_scene_size || z >= world->_scene_size )
            continue;
        at = World_SceneryFindAt(world, x, z, rec.level, rec.shape);
        if( at < 0 )
            continue;
        sc = World_EntityPoolGet(&world->entities.scenery, at);
        if( ToriDraw_SceneElementWaits(app->scene, sc->element_id) )
        {
            window->loc_anims[kept++] = rec;
            continue;
        }
        App_WorldSceneryAnimAt(
            app, WORLDVIEW_ROOT, x, z, rec.level, rec.shape, rec.seq_id, rec.start_cycle);
    }
    window->loc_anim_count = kept;
}

/* ---- its zones being made -------------------------------------------------- */

static void
app_world_stream_start(
    struct App* app,
    int at_queue)
{
    struct AppWorldStream* s = &app->world_stream;
    struct CoopWorldZoneIn const in = { .window = s->window, .zone = s->queue.zones[at_queue] };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(in));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, &in, sizeof(in));
    s->making++;
    CoopJob_Open(app->coop, &s->jobs[at_queue].job, COOP_KIND_WORLD_ZONE, 0, parcel);
}

static void
app_world_stream_job_end(
    struct AppWorldStream* s,
    struct AppWorldZoneJob* job)
{
    CoopJob_End(&job->job);
    s->making--;
}

/* Everything asked for and not here is let go: it stops at its next unit. */
static void
app_world_stream_let_go(struct App* app)
{
    struct AppWorldStream* s = &app->world_stream;

    for( int i = 0; i < s->next; i++ )
        if( s->jobs[i].job.bridge )
            app_world_stream_job_end(s, &s->jobs[i]);
    ToriMem_Free(ToriMem_Scene(), s->jobs);
    s->jobs = NULL;
    ToriMem_Free(ToriMem_Scene(), s->queue.zones);
    ToriMem_Free(ToriMem_Scene(), s->map);
    if( s->window )
        CoopBridge_Unshelve(app->coop, s->window);
    s->queue = (struct WorldZoneQueue){ 0 };
    s->map = NULL;
    s->window = 0;
}

void
app_world_stream_abort(struct App* app)
{
    assert(app);
    if( !app->world_stream.open )
        return;
    app_world_stream_let_go(app);
    memset(&app->world_stream, 0, sizeof(app->world_stream));
    app->rebuild_window.loc_anim_count = 0;
}

void
app_world_stream_begin(
    struct App* app,
    struct WorldZoneQueue queue,
    uint64_t t_begin_us)
{
    struct AppWorldStream* s = &app->world_stream;
    struct AppWorldRegion* region = &app->world_region;

    assert(app);
    assert(!s->open);
    assert(region->window);
    memset(s, 0, sizeof(*s));
    s->open = 1;
    s->window = region->window;
    s->map = region->reader.map;
    s->map_limit = region->reader.map_limit;
    s->queue = queue;
    s->jobs = ToriMem_Calloc(ToriMem_Scene(), (size_t)queue.count + 1u, sizeof(*s->jobs));
    assert(s->jobs);
    s->t_begin_us = t_begin_us;
    s->t_region_us = TaskRunner_Now(&app->background_runner);
    memset(&region->reader, 0, sizeof(region->reader));
    region->window = 0;
}

/* Bytes of what has come and is not shown, but for those that wait for a seam;
 * what is being made is as large as what came. */
static uint64_t
app_world_stream_ahead(
    struct App const* app,
    uint64_t each)
{
    struct AppWorldStream const* const s = &app->world_stream;
    uint64_t bytes = (uint64_t)s->making * each;

    for( int i = 0; i < s->next; i++ )
        if( s->jobs[i].bytes > 0u &&
            ToriDraw_SceneStreamZoneOnItsWay(app->scene, s->queue.zones[i]) )
            bytes += s->jobs[i].bytes;
    return bytes;
}

/* As many zones as there is memory for; one, always. 1: asked. */
static int
app_world_stream_feed(struct App* app)
{
    struct AppWorldStream* s = &app->world_stream;
    uint64_t const each =
        s->landed > 0 ? s->landed_bytes / (uint64_t)s->landed : APP_WORLD_ZONE_GUESS_BYTES;
    uint64_t ahead;
    int asked = 0;

    if( s->next == s->queue.count )
        return 0;
    ahead = app_world_stream_ahead(app, each);
    while( s->next < s->queue.count && (ahead == 0u || ahead + each <= APP_WORLD_AHEAD_BYTES) &&
           (App_FrameLocked(app) || Ledger_Ask(&app->ledger, LEDGER_START, 1, 0)) )
    {
        app_world_stream_start(app, s->next++);
        ahead += each;
        asked = 1;
    }
    if( !App_FrameLocked(app) )
        Ledger_Done(&app->ledger);
    return asked;
}

/* ---- landing --------------------------------------------------------------- */

/* The one asked for first of those that have come, or NULL. */
static struct AppWorldZoneJob*
app_world_stream_next(struct AppWorldStream* s)
{
    for( int i = 0; i < s->next; i++ )
    {
        struct AppWorldZoneJob* const job = &s->jobs[i];

        /* Whatever the zone, there is a part of it. */
        assert(!job->job.bridge || CoopJob_HasPart(&job->job) || !CoopJob_Ended(&job->job));
        if( job->job.bridge && CoopJob_HasPart(&job->job) )
            return job;
    }
    return NULL;
}

static void
app_world_stream_land_one(
    struct App* app,
    struct AppWorldZoneJob* job)
{
    struct AppWorldStream* s = &app->world_stream;
    struct CoopParcel* const part = CoopJob_TakePart(&job->job);
    struct CoopWorldZoneOut const* const head =
        COOP_PARCEL_READ_ROOT(part, struct CoopWorldZoneOut);
    struct ToriDraw_WireIn in;

    ToriDraw_WireIn(&in, COOP_PARCEL_READ_AT(part, head->bytes, void), (size_t)head->size);
    if( WorldBuilder_ZoneGet(
            WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT)->builder,
            &in,
            s->map,
            s->map_limit) > 0 )
        App_LocSequencesWant(app, WORLDVIEW_ROOT);
    job->bytes = (uint32_t)head->size;
    s->landed++;
    s->landed_bytes += job->bytes;
    CoopParcel_Free(part);
    app_world_stream_job_end(s, job);
}

/* The zones that have come, as far as the frame has room. */
static void
app_world_stream_land(struct App* app)
{
    struct AppWorldStream* s = &app->world_stream;
    struct AppWorldZoneJob* job;

    while( (job = app_world_stream_next(s)) )
    {
        if( !App_FrameLocked(app) &&
            !Ledger_Ask(&app->ledger, LEDGER_LAND, CoopJob_PartKb(&job->job), 0) )
            break;
        app_world_stream_land_one(app, job);
    }
    if( !App_FrameLocked(app) )
        Ledger_Done(&app->ledger);
}

/* Every zone is shown. */
static void
app_world_stream_end(struct App* app)
{
    struct AppWorldStream* s = &app->world_stream;
    uint64_t const now = TaskRunner_Now(&app->background_runner);
    struct ToriDraw_StreamStats const last = ToriDraw_SceneStreamLast(app->scene);

    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_stream: walkable@%.1f near@%.1f whole@%.1f frames near=%d whole=%d zones=%d "
            "older=%d edges=%d "
            "kept=%d carried=%d waiting_max=%d held_max=%d\n",
            (double)(int64_t)(s->t_region_us - s->t_begin_us) / 1000.0,
            (double)(int64_t)(s->t_near_us - s->t_begin_us) / 1000.0,
            (double)(int64_t)(now - s->t_begin_us) / 1000.0,
            s->frames_near,
            s->frames,
            last.zones,
            last.older,
            last.edges,
            last.kept,
            last.carried,
            last.waiting_max,
            last.held_max);
    app_world_stream_let_go(app);
    memset(s, 0, sizeof(*s));
    /* The scene is the new one: what the build only read leaves the caches
     * (the reference's end of mapBuild). */
    App_WorldBuildCachesCleanup(app);
    /* The chunks the old zones left, that no new one took: someone else's
     * next peak needs them more. */
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
    app_world_digest_whole(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/* The local player's zone in the window; the window's middle without one. */
static void
app_world_stream_near(
    struct App* app,
    int* zone_x,
    int* zone_z)
{
    struct WorldEntity_Player const* player = app_local_player(app);
    int const size = (app->world->_scene_size + 7) / 8;

    *zone_x = size / 2;
    *zone_z = size / 2;
    if( !player )
        return;
    *zone_x = (int)player->draw_position.x >> 10;
    *zone_z = (int)player->draw_position.z >> 10;
}

int
app_world_stream_step(struct App* app)
{
    struct AppWorldStream* s = &app->world_stream;
    int zone_x;
    int zone_z;
    int shown;

    assert(app);
    if( !app->scene || !ToriDraw_SceneStreamOpen(app->scene) )
    {
        assert(!s->open);
        return 0;
    }
    /* The commit was its frame's share: zones land from the next one on. */
    if( s->open && !app->slice.commit_frame )
        app_world_stream_land(app);
    app_world_stream_near(app, &zone_x, &zone_z);
    shown = ToriDraw_SceneStreamTurn(
        app->scene,
        zone_x,
        zone_z,
        App_FrameLocked(app) ? TORIDRAW_SCENE_MAX_ELEMENTS : APP_WORLD_LOOSE_PER_CALL);
    RedrawRequest_Raise(&app->redraw_request);
    if( !s->open )
        return 0;
    if( app->rebuild_window.loc_anim_count > 0 && !App_WorldJobPending(app) )
        app_world_stream_anims(app);
    if( !s->t_near_us && ToriDraw_SceneStreamRevealed(app->scene) )
    {
        s->t_near_us = TaskRunner_Now(&app->background_runner);
        s->frames_near = s->frames;
    }
    if( shown )
    {
        assert(s->next == s->queue.count);
        assert(s->making == 0);
        app_world_stream_end(app);
        return 0;
    }
    return app_world_stream_feed(app);
}

void
app_world_stream_frame(struct App* app)
{
    assert(app);
    if( app->world_stream.open )
        app->world_stream.frames++;
}
