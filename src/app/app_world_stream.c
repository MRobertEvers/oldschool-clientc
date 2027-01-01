/*
 * THE WORLD STREAM'S HANDS. What is done next for a world rebuild -- which region
 * and which zones are made, when each is read, sent, shown and freed -- is decided
 * in src/worldstream and nowhere else. Here its commands are carried out, and what
 * comes of them is told it:
 *
 *   a region     app_world_region.c, and the game's half of the commit
 *                app_world_job.c;
 *   a zone       made by a sealed task (task/kinds/task_world.h), read onto its
 *                elements (WorldZoneReader), shown and freed in the scene
 *                (toridraw_scene_zones.h);
 *   its parts    cut, baked and sent by the renderer that keeps zones
 *                (3rd/trspk/core/trspk_host.h).
 *
 * WHEN. After the picture, as the frame's ledger has room; a frame-locked run
 * inside the frame, all there is.
 *
 * OF EACH VIEW. The root scene has one, and every boat's deck (app_world_stream.h).
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "app/app_world_region.h"
#include "app/app_world_stream.h"
#include "task/kinds/task_world.h"
#include "core/trspk_host.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"
#include "worldstream/worldstream.h"

/* What a zone being made is counted as, until one has come. */
#define APP_WORLD_ZONE_GUESS_BYTES (64u * 1024u)
/* The window a server asks for (World: 104 tiles), and the largest the map editor
 * does: four squares a side. */
#define APP_WORLD_SIDE 13
#define APP_WORLD_SQUARES_SIDE 32

struct AppWorldZoneMaking
{
    /* What makes it, on the later queue until `answer` says that it has ended. */
    struct ToriRS_Task* maker;
    struct SealedAnswer answer;
    /* What came of it, being read; NULL: it is still being made. */
    struct TaskParcel* part;
    struct WorldZoneReader reader;
};

enum StreamTidy
{
    STREAM_TIDY_DONE = 0,
    STREAM_TIDY_MAKER,  /* the worker's window */
    STREAM_TIDY_CACHES, /* the source models only it read */
    STREAM_TIDY_POOL    /* the chunks nobody took */
};

/* A version of a zone, by its slot. */
struct AppWorldZone
{
    WorldStreamId id;
    int x;
    int z;
    /* The scene's; NONE until it is asked for: the region may not be read yet when it
     * is begun (stream_scene_zone). */
    ToriDraw_ZoneId zone;
    /* The region it was begun as a zone of, and where in it. */
    WorldStreamId region;
    int place;
    /* It is an edit's (app_world_edit.c). */
    bool edited;
    /* From its making until it is on its elements; NULL: there is nothing to make. */
    struct AppWorldZoneMaking* making;
    uint64_t content;
    /* It is on its elements, and needs its region no more. */
    bool landed;
    /* The renderer has not said yet what it cut it into. */
    bool wants_parts;
    bool busy;
    struct WorldStreamPart* parts;
};

/* ---- the module ----------------------------------------------------------- */

/* Something in the zone is other than its map has it: the server changed it, or it was
 * made without a neighbour (tools/worldstream_areas.py). */
static void
stream_zone_changed(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z,
    char const* why)
{
    TORI_TELEM_LINE(
        WORLD_AREAS, "world_areas: changed view=%d at=%d,%d why=%s\n", s->view, zone_x, zone_z, why);
    WorldStream_ZoneChanged(s->module, zone_x, zone_z);
}

struct AppWorldStream*
app_world_stream_of(
    struct App const* app,
    int view)
{
    assert(app);
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    return app->world_streams.view[view];
}

struct AppWorldStream*
app_world_stream_open(
    struct App* app,
    int view)
{
    struct AppWorldStream* s = app_world_stream_of(app, view);

    if( s )
        return s;
    s = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*s));
    assert(s);
    s->app = app;
    s->view = view;
    s->owners.zone_at = app_world_region_zone_at;
    s->owners.none = TORIDRAW_ZONE_ID_NONE;
    app->world_streams.view[view] = s;
    return s;
}

struct WorldBuilder*
app_world_stream_builder(struct AppWorldStream const* s)
{
    return WorldviewRegistry_Get(&s->app->worldviews, s->view)->builder;
}

static void
stream_module_open(
    struct AppWorldStream* s,
    int side)
{
    uint64_t const ahead_mb = (uint64_t)s->app->revconfig_profile.memory.world_ahead_mb;
    struct WorldStreamLimits const limits = {
        .side_max = side,
        .ahead_bytes = ahead_mb * 1024 * 1024,
        .alone = ahead_mb == 0,
        .zone_bytes_guess = APP_WORLD_ZONE_GUESS_BYTES,
        .free_after_frames = 0,
        .sends = s->sends,
        .bakes = s->sends,
    };
    void* const memory = ToriMem_Calloc(ToriMem_Scene(), 1, WorldStream_Bytes(&limits));

    assert(!s->module);
    assert(memory);
    s->module = WorldStream_Init(memory, &limits);
    s->side_max = side;
    s->slots = WorldStream_Slots(s->module);
    s->zones = ToriMem_Calloc(ToriMem_Scene(), (size_t)s->slots, sizeof(*s->zones));
    s->busy = ToriMem_Alloc(ToriMem_Scene(), (size_t)s->slots * sizeof(*s->busy));
    assert(s->zones);
    assert(s->busy);
    s->busy_count = 0;
}

static void
stream_module_close(struct AppWorldStream* s)
{
    assert(WorldStream_Idle(s->module));
    ToriMem_Free(ToriMem_Scene(), s->module);
    ToriMem_Free(ToriMem_Scene(), s->zones);
    ToriMem_Free(ToriMem_Scene(), s->busy);
    ToriMem_Free(ToriMem_Scene(), s->found);
    ToriMem_Free(ToriMem_Scene(), s->plan);
    WorldAsk_Clear(&s->ask);
    s->plan = NULL;
    s->module = NULL;
    s->zones = NULL;
    s->busy = NULL;
    s->found = NULL;
}

static struct AppWorldZone*
stream_zone(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldZone* const zone = &s->zones[WorldStream_Slot(id)];

    assert(zone->id == id);
    return zone;
}

static ToriDraw_ZoneId
stream_scene_zone(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    /* One that is on its elements has it, and its region may be gone. */
    assert(!zone->landed || zone->zone != TORIDRAW_ZONE_ID_NONE);
    if( zone->zone == TORIDRAW_ZONE_ID_NONE )
        zone->zone = app_world_region_zone(app_world_region_named(s, zone->region), zone->place);
    return zone->zone;
}

/* Something is to come for it. */
static void
stream_busy(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    if( zone->busy )
        return;
    zone->busy = true;
    s->busy[s->busy_count++] = (int)(zone - s->zones);
}

/* ---- what a region asks --------------------------------------------------- */

/* The scene's zone the region in use has at a world zone, or NONE. */
static ToriDraw_ZoneId
stream_in_use(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z)
{
    WorldStreamId const id = WorldStream_Region(s->module);
    struct AppWorldRegion* region;
    int place;

    if( id == WORLD_STREAM_NONE )
        return TORIDRAW_ZONE_ID_NONE;
    region = app_world_region_named(s, id);
    place = app_world_region_place(region, zone_x, zone_z);
    return place < 0 ? TORIDRAW_ZONE_ID_NONE : app_world_region_zone(region, place);
}

ToriDraw_ZoneId
app_world_stream_carried(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z)
{
    if( WorldStream_Carried(s->module, zone_x, zone_z) == WORLD_STREAM_NONE )
        return TORIDRAW_ZONE_ID_NONE;
    return stream_in_use(s, zone_x, zone_z);
}

ToriDraw_ZoneId
app_world_stream_drawn(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z)
{
    WorldStreamId const shown = WorldStream_Shown(s->module, zone_x, zone_z);

    return shown == WORLD_STREAM_NONE ? TORIDRAW_ZONE_ID_NONE
                                      : stream_scene_zone(s, stream_zone(s, shown));
}

void
app_world_stream_same(
    struct AppWorldStream* s,
    struct AppWorldRegion const* region,
    uint8_t* same)
{
    WorldStreamId const id = WorldStream_Region(s->module);
    int const side = region->at.side;
    struct AppWorldRegion const* const in_use =
        id != WORLD_STREAM_NONE ? app_world_region_named(s, id) : NULL;

    for( int i = 0; in_use && in_use->reader.zones && i < side * side; i++ )
    {
        int const x = region->at.base_x + i % side;
        int const z = region->at.base_z + i / side;
        ToriDraw_ZoneId const zone = stream_in_use(s, x, z);

        same[i] = zone != TORIDRAW_ZONE_ID_NONE && !ToriDraw_SceneZoneChanged(s->app->scene, zone) &&
                  WorldZoneFacts_Same(&in_use->reader.facts, &region->reader.facts, x, z) &&
                  WorldRegionReader_ZoneIs(&region->reader, s->app->scene, i, zone);
    }
}

/* ---- found again ---------------------------------------------------------- */

/* A zone the renderer may hold still: its elements went, and nothing in it had been
 * changed. */
struct AppWorldFound
{
    int x;
    int z;
    uint32_t tag;
    uint64_t content;
};

/* As many as a few windows' edges: the oldest goes first. */
#define FOUND_MAX 512

static void
stream_found_note(
    struct AppWorldStream* s,
    struct AppWorldZone const* zone)
{
    uint32_t const tag = ToriDraw_SceneZoneTag(s->app->scene, zone->zone);

    if( !s->sends || tag == 0u || zone->content == 0u ||
        ToriDraw_SceneZoneChanged(s->app->scene, zone->zone) )
        return;
    if( !s->found )
    {
        s->found = ToriMem_Calloc(ToriMem_Scene(), FOUND_MAX, sizeof(*s->found));
        assert(s->found);
    }
    s->found[s->found_next++ % FOUND_MAX] =
        (struct AppWorldFound){ zone->x, zone->z, tag, zone->content };
}

/* The tag the renderer has what `zone` came to be under, or 0. */
static uint32_t
stream_found(
    struct AppWorldStream* s,
    struct AppWorldZone const* zone)
{

    if( !s->sends || !s->found || ToriDraw_SceneZoneChanged(s->app->scene, zone->zone) )
        return 0;
    for( int i = 0; i < FOUND_MAX; i++ )
    {
        struct AppWorldFound const found = s->found[i];

        if( found.tag == 0u || found.x != zone->x || found.z != zone->z ||
            found.content != zone->content )
            continue;
        s->found[i].tag = 0u;
        if( trspk_host_zone_claim(found.x, found.z, found.tag) )
            return found.tag;
    }
    return 0;
}

/* ---- a zone --------------------------------------------------------------- */

/* All of it is on its elements. */
static void
stream_zone_landed(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    uint32_t const held = stream_found(s, zone);

    ToriDraw_SceneZoneLanded(s->app->scene, zone->zone, held);
    zone->landed = true;
    app_world_region_read_done(s, zone->region);
    if( held )
        WorldStream_PartsHeld(s->module, zone->id);
    zone->wants_parts = s->sends && !held;
    if( zone->wants_parts )
        stream_busy(s, zone);
}

/* All that makes it is done: how much there is of it, in the world stream's words. */
static void
stream_zone_made(
    struct AppWorldStream* s,
    struct AppWorldZone const* zone,
    uint32_t bytes)
{
    TORI_TELEM_LINE(
        WORLD_AREAS,
        "world_areas: zone id=%u region=%u at=%d,%d bytes=%u\n",
        zone->id,
        zone->region,
        zone->x,
        zone->z,
        bytes);
    WorldStream_ZoneMade(s->module, zone->id, (bytes + 1023u) / 1024u, bytes);
}

static void
stream_make(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{
    struct AppWorldRegion* const region = app_world_region_named(s, command->region);
    struct AppWorldZone* const zone = &s->zones[WorldStream_Slot(command->id)];
    struct TaskWorldZoneIn in = { 0 };
    struct TaskLayout layout = { 0 };
    struct AppWorldRegion* source;
    struct TaskParcel* parcel;
    TaskOffset at;

    assert(zone->id == WORLD_STREAM_NONE);
    zone->id = command->id;
    zone->x = command->zone_x;
    zone->z = command->zone_z;
    zone->region = command->region;
    zone->place = app_world_region_place(region, command->zone_x, command->zone_z);
    assert(zone->place >= 0);
    zone->edited = region->patch != NULL;
    app_world_region_read_by(s, zone->region, zone->place);
    source = app_world_region_source(region, zone->place, &in.zone);
    if( source->reader.zone_first[in.zone] == source->reader.zone_first[in.zone + 1] )
    {
        /* It has no element: there is nothing to make. */
        stream_zone_made(s, zone, 0);
        return;
    }
    in.window = app_world_region_window(s, source);
    at = TaskLayout_Add(&layout, sizeof(in));
    parcel = TaskParcel_New(&layout);
    TaskParcel_Write(parcel, at, &in, sizeof(in));
    zone->making = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*zone->making));
    assert(zone->making);
    zone->making->maker =
        CreateTask_SealedBegun(s->app->task_workers, TASK_KIND_WORLD_ZONE, 0, parcel, &zone->making->answer);
    App_WorkLater(s->app, zone->making->maker);
    stream_busy(s, zone);
}

static void
stream_making_end(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    if( !zone->making->answer.ended )
        ToriRS_TaskQueue_Remove(s->app->later_queue.queue, zone->making->maker);
    WorldZoneReader_End(&zone->making->reader);
    TaskParcel_Free(zone->making->part);
    ToriMem_Free(ToriMem_Scene(), zone->making);
    zone->making = NULL;
}

/* Its slot is free again. */
static void
stream_zone_forget(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    bool const busy = zone->busy;

    if( !zone->landed )
        app_world_region_read_done(s, zone->region);
    if( zone->making )
        stream_making_end(s, zone);
    ToriMem_Free(ToriMem_Scene(), zone->parts);
    memset(zone, 0, sizeof(*zone));
    /* Its place in the list goes when that is next gone through. */
    zone->busy = busy;
}

static void
stream_cancel(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldZone* const zone = stream_zone(s, id);

    /* What makes it is let go before the region is (WorldStream). */
    app_world_region_not_begun(s, zone->region, zone->place);
    stream_zone_forget(s, zone);
}

/* What came for a zone that is being made: true, nothing more is to. */
static bool
stream_made(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    struct AppWorldZoneMaking* const making = zone->making;
    struct TaskWorldZoneOut const* head;

    if( !making->answer.ended )
        return false;
    if( !making->answer.part )
    {
        stream_making_end(s, zone);
        if( WorldStream_ZoneFailed(s->module, zone->id) )
            stream_cancel(s, zone->id);
        return true;
    }
    making->part = making->answer.part;
    head = TASK_PARCEL_READ_ROOT(making->part, struct TaskWorldZoneOut);
    WorldZoneReader_Begin(
        &making->reader, TASK_PARCEL_READ_AT(making->part, head->bytes, void), (size_t)head->size);
    zone->content = making->reader.head.content;
    stream_zone_made(s, zone, (uint32_t)head->size);
    return true;
}

static void
stream_land(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{
    struct AppWorldZone* const zone = stream_zone(s, command->id);
    struct AppWorldRegion* const region = app_world_region_named(s, zone->region);
    struct WorldZoneReader* const reader = &zone->making->reader;
    struct WorldBuilder* const builder = app_world_stream_builder(s);
    int place;
    int const late = builder->late_count;
    size_t const to = (size_t)(command->from + command->amount) * 1024u;
    bool done = reader->at == reader->head.models;

    if( !done )
        done = WorldZoneReader_Read(
            reader, builder, &app_world_region_source(region, zone->place, &place)->reader, to);
    /* A loc whose sequence has not come stands still until it does. */
    if( builder->late_count > late )
        App_LocSequencesWant(s->app, s->view);
    if( !command->last )
        return;
    assert(done);
    (void)stream_scene_zone(s, zone);
    /* A list of squares is wanted again by an edit alone, which says itself what is
     * other. */
    if( reader->head.lacks && region->ask.kind != WORLD_BUILD_CHUNKLIST )
        stream_zone_changed(s, command->zone_x, command->zone_z, "lacks");
    stream_making_end(s, zone);
    /* The models it was made from. */
    if( app_world_alone(s->app) )
        CacheProvider_TrimBuildInputs(s->app->provider);
    stream_zone_landed(s, zone);
    app_sync_textures(s->app);
}

/* `at` of `total` parts of `count` elements. */
static int
stream_share(
    int count,
    uint32_t at,
    uint32_t total)
{
    return (int)((uint64_t)count * at / total);
}

static void
stream_free(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{
    struct AppWorldZone* const zone = stream_zone(s, command->id);
    /* None, if its region was let go before it was read. */
    ToriDraw_ZoneId const scene_zone = stream_scene_zone(s, zone);
    int const count = scene_zone == TORIDRAW_ZONE_ID_NONE
                          ? 0
                          : ToriDraw_SceneZoneElementCount(s->app->scene, scene_zone);
    int const share = stream_share(count, command->from + command->amount, command->total) -
                      stream_share(count, command->from, command->total);

    if( command->from == 0 && zone->landed )
        stream_found_note(s, zone);
    if( command->last )
    {
        if( scene_zone != TORIDRAW_ZONE_ID_NONE )
            (void)ToriDraw_SceneZoneFree(s->app->scene, scene_zone, INT32_MAX);
        stream_zone_forget(s, zone);
    }
    else if( share > 0 && share < count )
        (void)ToriDraw_SceneZoneFree(s->app->scene, scene_zone, share);
}

/* An edit's zone: what is animated there goes on from where it was. */
static void
stream_carry_animations(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone)
{
    for( int i = 0; i < ToriDraw_SceneZoneElementCount(scene, zone); i++ )
    {
        int const id = ToriDraw_SceneZoneElementAt(scene, zone, i);
        int const drawn = ToriDraw_SceneElementShown(scene, id);
        struct ToriDraw_SceneElement* const element = ToriDraw_SceneElementGet(scene, id);
        struct ToriDraw_SceneElement const* const before =
            drawn >= 0 ? ToriDraw_SceneElementGet(scene, drawn) : NULL;

        if( !before || !element->animation || before->animation != element->animation )
            continue;
        element->anim_frame = before->anim_frame;
        element->anim_cycle = before->anim_cycle;
    }
}

static void
stream_show(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{
    for( int i = 0; i < command->show_count; i++ )
    {
        struct WorldStreamShow const show = command->shows[i];
        struct AppWorldZone* const zone = stream_zone(s, show.zone);

        /* One that could not be made is empty, and there. */
        if( !zone->landed )
        {
            ToriDraw_SceneZoneLanded(s->app->scene, stream_scene_zone(s, zone), 0);
            zone->landed = true;
            app_world_region_read_done(s, zone->region);
        }
        if( zone->edited && zone->zone != TORIDRAW_ZONE_ID_NONE )
            stream_carry_animations(s->app->scene, zone->zone);
        ToriDraw_SceneZoneShow(
            s->app->scene,
            zone->zone,
            show.instead_of == WORLD_STREAM_NONE ? TORIDRAW_ZONE_ID_NONE
                                                 : stream_zone(s, show.instead_of)->zone);
    }
    /* What is drawn of a deck by its shape alone is made again. */
    if( s->view != WORLDVIEW_ROOT )
        app_world_stream_builder(s)->world->geometry_serial++;
    RedrawRequest_Raise(&s->app->redraw_request);
}

/* ---- the renderer's parts ------------------------------------------------- */

/* What the renderer cut a landed zone into: true, it has said. */
static bool
stream_parts(
    struct AppWorldStream* s,
    struct AppWorldZone* zone)
{
    uint32_t const tag = ToriDraw_SceneZoneTag(s->app->scene, zone->zone);
    struct TRSPK_ZonePart const* cut;
    int count;

    if( trspk_host_zone_held(zone->x, zone->z, tag) )
    {
        WorldStream_PartsHeld(s->module, zone->id);
        return true;
    }
    count = trspk_host_zone_parts(zone->x, zone->z, tag, &cut);
    if( count < 0 )
        return false;
    ToriMem_Free(ToriMem_Scene(), zone->parts);
    zone->parts = ToriMem_Alloc(ToriMem_Scene(), ((size_t)count + 1u) * sizeof(*zone->parts));
    assert(zone->parts);
    for( int i = 0; i < count; i++ )
    {
        zone->parts[i] = (struct WorldStreamPart){ cut[i].bytes, cut[i].vertices };
        TORI_TELEM_LINE(
            WORLD_AREAS,
            "world_areas: part id=%u bytes=%u vertices=%u\n",
            zone->id,
            cut[i].bytes,
            cut[i].vertices);
    }
    WorldStream_Parts(s->module, zone->id, zone->parts, count);
    return true;
}

/* False: the renderer cannot yet; it is asked again. */
static bool
stream_send(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{
    uint32_t const tag = ToriDraw_SceneZoneTag(s->app->scene, stream_zone(s, command->id)->zone);

    if( command->type == WORLD_STREAM_BAKE )
    {
        /* Packets may have changed a loc of it since the last picture. */
        trspk_host_hide_changed(s->app->scene);
        trspk_host_zone_bake(
            command->zone_x, command->zone_z, tag, command->part, command->from, command->amount);
        return true;
    }
    if( command->type == WORLD_STREAM_BUFFER )
        return trspk_host_zone_buffer(command->zone_x, command->zone_z, tag, command->part);
    assert(command->type == WORLD_STREAM_SEND);
    if( !trspk_host_zone_send(command->zone_x, command->zone_z, tag, command->part) )
        return false;
    WorldStream_PartUp(s->module, command->id, command->part);
    return true;
}

/* Another renderer, or one that lost what it had: every landed zone's parts are to
 * be said again. */
static void
stream_renderer(struct AppWorldStream* s)
{
    /* A deck's models go to a renderer by themselves. */
    bool const sends = s->view == WORLDVIEW_ROOT && trspk_host_streams();
    uint32_t const losses = trspk_host_losses();

    if( sends == s->sends && (!sends || losses == s->losses) )
        return;
    if( sends != s->sends )
        WorldStream_Renderer(s->module, sends, sends);
    else
        WorldStream_GpuLost(s->module);
    s->sends = sends;
    s->losses = losses;
    s->retries = false;
    /* It holds nothing of what went before. */
    ToriMem_Free(ToriMem_Scene(), s->found);
    s->found = NULL;
    for( int i = 0; i < s->slots; i++ )
    {
        struct AppWorldZone* const zone = &s->zones[i];

        if( zone->id == WORLD_STREAM_NONE || !zone->landed )
            continue;
        zone->wants_parts = sends && ToriDraw_SceneZoneElementCount(s->app->scene, zone->zone) > 0;
        if( zone->wants_parts )
            stream_busy(s, zone);
    }
}

/* With no memory for a second world, what was let go is given back before more is
 * made: the pools would keep it for the next build. */
static void
stream_give_back(struct AppWorldStream* s)
{
    if( !app_world_alone(s->app) )
        return;
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
    ToriMem_PagePoolRelease();
}

/* ---- the commit ----------------------------------------------------------- */

/* The version of each place that is drawn until the new one is there. */
static void
stream_stand_ins(
    struct AppWorldStream* s,
    struct AppWorldRegion const* region)
{
    int const side = region->at.side;

    for( int i = 0; region->reader.zones && i < side * side; i++ )
    {
        ToriDraw_ZoneId const drawn =
            app_world_stream_drawn(s, region->at.base_x + i % side, region->at.base_z + i / side);

        if( region->made[i] )
            ToriDraw_SceneZoneStandIn(s->app->scene, region->reader.zones[i], drawn);
    }
}

static void
stream_commit(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);
    WorldStreamId const before = s->region;

    s->region = id;
    s->near_seen = false;
    s->changes_told = false;
    s->t_region_us = TaskRunner_Now(&s->app->later_queue);
    s->t_near_us = 0;
    s->frames = 0;
    s->t_begin_us = s->t_want_us;
    if( region->patch )
        app_world_edit_commit(s, id, before);
    else if( s->view != WORLDVIEW_ROOT )
        app_world_deck_commit(s, id, before);
    else if( app_world_local_load_pending(s->app) )
        app_world_local_load_commit(s->app, id, before);
    else
        app_world_job_commit(s->app, id, before);
    App_WorldMapAheadFree(&region->map);
    stream_stand_ins(s, region);
    /* A client that does not slice does all of a rebuild inside the frame that asks for it: no
     * frame was drawn that a picture of the old world could be kept of
     * (render/viewport_blank.h), so what is near of the new one is in this frame's. */
    if( !App_SlicesWork(s->app) && s->view == WORLDVIEW_ROOT && s->picture == APP_WORLD_PICTURE_AS_IT_COMES )
        s->picture = APP_WORLD_PICTURE_NEAR;
    RedrawRequest_Raise(&s->app->redraw_request);
}

/* There is no world until the commit: the last picture is kept, then "Loading - please
 * wait.", and the packets wait, as before the first one. */
static void
stream_leave(
    struct AppWorldStream* s,
    WorldStreamId id)
{

    assert(id == s->region);
    App_WorldDrainEntityRemovedFor(s->app, app_world_stream_builder(s)->world);
    app_world_region_leave(s, id);
    s->region = WORLD_STREAM_NONE;
    if( s->view == WORLDVIEW_ROOT )
        WorldLoadState_Stall(&s->app->world_load);
    RedrawRequest_Raise(&s->app->redraw_request);
}

/* ---- one command ---------------------------------------------------------- */

/* False: it is to be done again, before any other. */
static bool
stream_perform(
    struct AppWorldStream* s,
    struct WorldStreamCommand const* command)
{

    switch( command->type )
    {
    case WORLD_STREAM_MAKE_REGION:
        stream_give_back(s);
        app_world_region_make(s, command->id, command->window);
        return true;
    case WORLD_STREAM_CANCEL_REGION:
        app_world_region_cancel(s, command->id);
        return true;
    case WORLD_STREAM_LAND_REGION:
        app_world_region_land(s, command->id, command->from, command->amount);
        return true;
    case WORLD_STREAM_COMMIT:
        stream_commit(s, command->id);
        stream_give_back(s);
        return true;
    case WORLD_STREAM_LEAVE:
        stream_leave(s, command->id);
        return true;
    case WORLD_STREAM_PACKETS:
        App_WorldHeldRun(s->app, (int)command->amount);
        return true;
    case WORLD_STREAM_FREE_REGION:
        app_world_region_free(s, command->id, command->from, command->amount, command->total);
        return true;
    case WORLD_STREAM_MAKE:
        stream_make(s, command);
        return true;
    case WORLD_STREAM_CANCEL:
        stream_cancel(s, command->id);
        return true;
    case WORLD_STREAM_LAND:
        stream_land(s, command);
        return true;
    case WORLD_STREAM_BAKE:
    case WORLD_STREAM_BUFFER:
    case WORLD_STREAM_SEND:
        return stream_send(s, command);
    case WORLD_STREAM_SHOW:
        stream_show(s, command);
        return true;
    case WORLD_STREAM_FREE:
        stream_free(s, command);
        return true;
    case WORLD_STREAM_COMMAND_COUNT:
        break;
    }
    assert(0 && "no such command");
    return true;
}

/* ---- what has come -------------------------------------------------------- */

/* The player's zone in the world; without one, or with no window, the middle of
 * the window that is wanted. */
static void
stream_player(struct AppWorldStream* s)
{
    /* On a deck nobody is far from any of it. */
    struct WorldEntity_Player const* const player =
        s->view == WORLDVIEW_ROOT ? app_local_player(s->app) : NULL;
    int x = s->middle_x;
    int z = s->middle_z;

    if( player && player->view_placement.parked )
    {
        x = player->view_placement.abs_x >> 3;
        z = player->view_placement.abs_z >> 3;
    }
    else if( player )
    {
        x = (s->app->world->_base_tile_x >> 3) + ((int)player->draw_position.x >> 10);
        z = (s->app->world->_base_tile_z >> 3) + ((int)player->draw_position.z >> 10);
    }
    WorldStream_PlayerAt(s->module, x, z);
    if( s->sends && (x != s->player_x || z != s->player_z) )
        trspk_host_player(x, z);
    s->player_x = x;
    s->player_z = z;
}

/* Which way the camera looks, of eight: a turn of less changes nothing. */
static void
stream_facing(struct AppWorldStream* s)
{
    int const yaw = s->app->world_views.frame->world_camera.yaw;
    int const eighth = ((yaw + 128) & 2047) / 256;
    static int8_t const dx[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };
    static int8_t const dz[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };

    WorldStream_Facing(s->module, dx[eighth], dz[eighth]);
}

/* The zones the game changed are not carried into another window. Not between a
 * region's making and its commit: its World names their elements by then, and the
 * changes are made in it again. */
static void
stream_changes(struct AppWorldStream* s)
{
    struct AppWorldRegion const* region;

    if( s->region == WORLD_STREAM_NONE || app_world_stream_rebuilding(s) ||
        (s->changes_told && s->changes == s->app->scene->zones_changed) )
        return;
    region = app_world_region_named(s, s->region);
    for( int i = 0; region->reader.zones && i < region->at.side * region->at.side; i++ )
        if( ToriDraw_SceneZoneIsLive(s->app->scene, region->reader.zones[i]) &&
            ToriDraw_SceneZoneChanged(s->app->scene, region->reader.zones[i]) )
            stream_zone_changed(
                s,
                region->at.base_x + i % region->at.side,
                region->at.base_z + i / region->at.side,
                "game");
    s->changes = s->app->scene->zones_changed;
    s->changes_told = true;
}

/* True: something came. */
static bool
stream_come(struct AppWorldStream* s)
{
    int kept = 0;
    bool any = false;

    for( int i = 0; i < s->busy_count; i++ )
    {
        struct AppWorldZone* const zone = &s->zones[s->busy[i]];
        bool still = false;

        if( zone->making && !zone->making->part )
        {
            still = !stream_made(s, zone);
            any |= !still;
        }
        else if( zone->wants_parts )
        {
            still = !stream_parts(s, zone);
            zone->wants_parts = still;
            /* It says so of a zone a picture has taken. */
            if( still )
                RedrawRequest_Raise(&s->app->redraw_request);
            any |= !still;
        }
        zone->busy = still;
        if( still )
            s->busy[kept++] = s->busy[i];
    }
    s->busy_count = kept;
    return any;
}

/* ---- once a frame --------------------------------------------------------- */

/* An area change goes on until what is near the player is there, and with the loading box
 * until all of it is; or its region came to nothing. */
static void
stream_work_steps(struct AppWorldStream* s)
{
    struct WorkSteps* const steps = &s->app->slice.steps;
    bool const there = s->region == s->wanted && WorldStream_Near(s->module);

    if( !steps->changing )
        return;
    if( there && !steps->near_there )
    {
        WorkSteps_Near(steps, s->app->ledger.frame.sliced_us);
        if( WorldBuilder_TimingOn() )
            TORI_TELEM_LINE(
                REBUILD_TIMING,
                "work_steps: own=%u near=%u middle=%u step=%d change=%d box=%d\n",
                steps->own_us,
                steps->change_us,
                steps->near_us,
                steps->step,
                steps->change_step,
                WorkSteps_Boxed(steps));
    }
    if( (there && (!WorkSteps_Boxed(steps) || WorldStream_Whole(s->module))) ||
        WorldStream_Failed(s->module) )
        WorkSteps_ChangeEnd(steps);
}

/* Is there enough to draw? Once there was, a zone that is not there is black. The root's
 * alone: it is what the picture waits for. */
static void
stream_near(struct AppWorldStream* s)
{
    stream_work_steps(s);
    if( s->region == WORLD_STREAM_NONE || s->near_seen )
    {
        ToriDraw_SceneSetWorldAwaited(s->app->scene, false);
        return;
    }
    s->near_seen = WorldStream_Near(s->module) && !WorkSteps_Boxed(&s->app->slice.steps);
    ToriDraw_SceneSetWorldAwaited(s->app->scene, !s->near_seen);
    if( !s->near_seen )
        return;
    s->t_near_us = TaskRunner_Now(&s->app->later_queue);
    s->frames_near = s->frames;
    RedrawRequest_Raise(&s->app->redraw_request);
}

/* Every zone of the window is shown: once a window. */
static void
stream_whole(struct AppWorldStream* s)
{
    uint64_t const now = TaskRunner_Now(&s->app->later_queue);
    struct WorldStreamStats stats;

    if( s->whole == s->region || !WorldStream_Whole(s->module) )
        return;
    s->whole = s->region;
    stats = WorldStream_Stats(s->module);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_stream: view=%d walkable@%.1f near@%.1f whole@%.1f frames near=%d whole=%d zones=%d "
            "older=%d edges=%d kept=%d carried=%d held_kb=%u\n",
            s->view,
            (double)(int64_t)(s->t_region_us - s->t_begin_us) / 1000.0,
            (double)(int64_t)(s->t_near_us - s->t_begin_us) / 1000.0,
            (double)(int64_t)(now - s->t_begin_us) / 1000.0,
            s->frames_near,
            s->frames,
            stats.zones,
            stats.older,
            stats.seams,
            stats.found,
            stats.carried,
            (unsigned)(stats.held_bytes_max / 1024u));
    s->tidies = STREAM_TIDY_MAKER;
    s->caches_at = 0;
    if( s->view == WORLDVIEW_ROOT )
        app_world_digest_whole(s->app);
    RedrawRequest_Raise(&s->app->redraw_request);
}

/* The next part of what stream_tidy lets go: false, there is no room for it. */
static bool
stream_tidy_some(
    struct AppWorldStream* s,
    struct Ledger* ledger)
{
    enum
    {
        MODELS_LEAST = 1,
        MODELS_MOST = 64,
        CHUNKS_LEAST = 16,
        CHUNKS_MOST = 256,
    };
    uint32_t n;

    if( s->tidies == STREAM_TIDY_MAKER )
    {
        if( !Ledger_Ask(ledger, LEDGER_MAKER_FREE, 1, 0) )
            return false;
        /* Unless another window has come since, and it goes with its region. */
        if( s->region == s->whole )
            app_world_region_made_whole(s, s->region);
        /* The few models of an edit stay, for the next one is beside it. */
        s->tidies =
            app_world_region_named(s, s->region)->patch ? STREAM_TIDY_POOL : STREAM_TIDY_CACHES;
        return true;
    }
    if( s->tidies == STREAM_TIDY_CACHES )
    {
        /* What the build only read (the reference's end of mapBuild). */
        n = Ledger_AskUpTo(ledger, LEDGER_DROP, MODELS_LEAST, MODELS_MOST, 0);
        if( n > 0 && !App_WorldBuildCachesStep(s->app, &s->caches_at, (int)n) )
            s->tidies = STREAM_TIDY_POOL;
        return n > 0;
    }
    /* The chunks the old zones left, that no new one took: someone else's next peak
     * needs them more. */
    n = Ledger_AskUpTo(ledger, LEDGER_TRIM, CHUNKS_LEAST, CHUNKS_MOST, 0);
    if( n > 0 && !ToriMem_PoolTrimSome(ToriMem_Worlds(), 0, (int)n) )
    {
        stream_give_back(s);
        s->tidies = STREAM_TIDY_DONE;
    }
    return n > 0;
}

/* After a whole window, and when all there was before it has gone: what only its making
 * needed goes. */
static void
stream_tidy(
    struct AppWorldStream* s,
    struct Ledger* ledger)
{
    if( s->tidies == STREAM_TIDY_DONE || !WorldStream_Idle(s->module) )
        return;
    while( s->tidies != STREAM_TIDY_DONE && stream_tidy_some(s, ledger) )
        ;
    Ledger_Done(ledger);
}

/* Commands, as `ledger` has room for them: true, one was done. */
static bool
stream_run(
    struct AppWorldStream* s,
    struct Ledger* ledger)
{
    struct WorldStreamCommand command;
    bool any = false;

    if( s->retries && !stream_perform(s, &s->retry) )
        return false;
    s->retries = false;
    while( WorldStream_Next(s->module, ledger, &command) )
    {
        any = true;
        if( stream_perform(s, &command) )
            continue;
        s->retry = command;
        s->retries = true;
        break;
    }
    Ledger_Done(ledger);
    return any;
}

static bool
stream_step(
    struct AppWorldStream* s,
    struct Ledger* ledger)
{
    bool const root = s->view == WORLDVIEW_ROOT;
    bool any;

    if( !s->module )
        return false;
    stream_changes(s);
    stream_renderer(s);
    if( WorldStream_Idle(s->module) && s->busy_count == 0 && s->tidies == STREAM_TIDY_DONE )
        return false;
    /* A kind the ledger refused is not asked for again in a step; another step may
     * have it (Ledger_Only). */
    WorldStream_Frame(s->module);
    stream_player(s);
    if( root )
        stream_facing(s);
    any = stream_come(s);
    any |= stream_run(s, ledger);
    if( root )
        stream_near(s);
    if( root && s->app->rebuild_window.loc_anim_count > 0 && !App_WorldJobPending(s->app) )
        app_world_stream_anims(s->app);
    stream_whole(s);
    stream_tidy(s, ledger);
    return any;
}

bool
app_world_stream_step(struct App* app)
{
    bool any = false;

    assert(app);
    /* The root's first: it is what the player stands in. */
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( app->world_streams.view[view] )
            any |= stream_step(app->world_streams.view[view], &app->ledger);
    return any;
}

void
app_world_stream_frame(struct App* app)
{
    assert(app);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( app->world_streams.view[view] )
            app->world_streams.view[view]->frames++;
}

/* ---- wanted --------------------------------------------------------------- */

/* The nine zones round a place are all shown, whatever window they are of. */
static bool
stream_shows_round(
    struct AppWorldStream const* s,
    int zone_x,
    int zone_z)
{
    for( int b = 0; b < 9; b++ )
        if( WorldStream_Shown(s->module, zone_x + b % 3 - 1, zone_z + b / 3 - 1) == WORLD_STREAM_NONE )
            return false;
    return true;
}

static void
stream_want(
    struct AppWorldStream* s,
    struct WorldStreamWindow window)
{

    s->middle_x = window.base_x + window.side / 2;
    s->middle_z = window.base_z + window.side / 2;
    s->wanted = WorldStream_Want(s->module, window);
}

/* No clock: a counted ledger grants all that is asked. */
static uint64_t
stream_no_clock(void* ud)
{
    (void)ud;
    return 0;
}

/* What makes the region is started when it is wanted, before the picture, with what
 * is let go for it: next to no work, and the worker has the picture's time to make it
 * in. A frame-locked run has no such time to win: its slice does all there is. */
static void
stream_start(struct AppWorldStream* s)
{
    struct WorldStreamCommand command = { .type = WORLD_STREAM_COMMAND_COUNT };
    struct Ledger starts;

    if( s->retries || !App_SlicesWork(s->app) )
        return;
    Ledger_Init(&starts, stream_no_clock, NULL);
    Ledger_SetCounted(&starts, true);
    for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
        starts.kind[k].counted_amount = k == LEDGER_START ? LEDGER_NO_LIMIT : 0u;
    Ledger_Open(&starts, 0, 1000);
    WorldStream_Frame(s->module);
    while( command.type != WORLD_STREAM_MAKE_REGION &&
           WorldStream_Next(s->module, &starts, &command) )
        (void)stream_perform(s, &command);
}

/* The largest window there will be, when `window` is the first. */
static int
stream_side(
    struct WorldAsk const* ask,
    struct WorldStreamWindow window)
{
    int least = APP_WORLD_SIDE;

    /* A deck keeps the size it was spawned with. */
    if( ask->view != WORLDVIEW_ROOT )
        return window.side;
    /* A list of squares may be followed by a longer one. */
    if( ask->kind == WORLD_BUILD_CHUNKLIST )
        least = APP_WORLD_SQUARES_SIDE;
    return window.side > least ? window.side : least;
}

void
app_world_stream_want(
    struct App* app,
    struct WorldAsk* ask)
{
    struct WorldStreamWindow const window = WorldAsk_Window(ask);
    struct AppWorldStream* const s = app_world_stream_open(app, ask->view);

    assert(ask->varps.varp_count == app->varps.varp_count);
    if( !s->module )
        stream_module_open(s, stream_side(ask, window));
    assert(window.side <= s->side_max);
    s->t_want_us = TaskRunner_Now(&app->later_queue);
    /* One no region was made for: another is wanted in its place. */
    WorldAsk_Clear(&s->ask);
    ToriMem_Free(ToriMem_Scene(), s->plan);
    s->plan = NULL;
    WorldAsk_Move(&s->ask, ask);
    stream_want(s, window);
    /* What the player walks into beside what he sees is no area change. */
    if( s->view == WORLDVIEW_ROOT && !App_FrameLocked(app) &&
        (app_world_alone(app) || !stream_shows_round(s, s->middle_x, s->middle_z)) )
        WorkSteps_Change(&app->slice.steps, &app->revconfig_profile.frame.work_slice);
    stream_start(s);
}

bool
app_world_stream_region_made(struct App* app)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);

    /* None, until the stream has it begun. */
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        if( s->regions[i] && s->regions[i]->id == s->wanted )
            return s->regions[i]->units > 0;
    return false;
}

/* The window that is wanted is an edit's. */
static bool
stream_edits(struct AppWorldStream const* s)
{
    if( s->plan )
        return true;
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        if( s->regions[i] && s->regions[i]->id == s->wanted )
            return s->regions[i]->patch != NULL;
    return false;
}

bool
app_world_stream_picture_ends(struct App const* app)
{
    struct AppWorldStream const* const s = app_world_stream_of(app, WORLDVIEW_ROOT);
    struct AppWorldJob const* const job = &app->world_job;
    int x;
    int z;

    if( !s || !s->module || s->region == WORLD_STREAM_NONE )
        return false;
    /* Wanted of the stream, or not yet: its records are being asked for. An edit's
     * window is the one in use. */
    if( !job->pending && (s->wanted == s->region || stream_edits(s)) )
        return false;
    if( app_world_alone(app) )
        return true;
    x = job->pending ? job->zone_x : s->middle_x;
    z = job->pending ? job->zone_z : s->middle_z;
    return !stream_shows_round(s, x, z);
}

int
app_world_stream_percent(struct App const* app)
{
    struct AppWorldStream const* const s = app_world_stream_of(app, WORLDVIEW_ROOT);
    struct WorldStreamStats stats;

    if( !s || !s->module || !WorkSteps_Boxed(&app->slice.steps) )
        return -1;
    if( s->region == WORLD_STREAM_NONE || s->region != s->wanted )
        return 0;
    stats = WorldStream_Stats(s->module);
    return stats.zones > 0 ? stats.shown * 100 / stats.zones : 0;
}

void
app_world_stream_unwant(
    struct App* app,
    int view)
{
    struct AppWorldStream* const s = app_world_stream_of(app, view);

    if( !s || !s->module )
        return;
    WorldStream_Unwant(s->module);
    if( view == WORLDVIEW_ROOT )
        WorkSteps_ChangeEnd(&app->slice.steps);
}

void
app_world_stream_held(
    struct App* app,
    int packets)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);

    if( !s || !s->module )
        return;
    TORI_TELEM_LINE(WORLD_AREAS, "world_areas: held packets=%d\n", packets);
    WorldStream_Held(s->module, (uint32_t)packets);
}

/* ---- the rebuild of a view, for whoever waits it out ------------------------ */

void
app_world_stream_begin(
    struct App* app,
    int view)
{
    struct AppWorldStream* const s = app_world_stream_open(app, view);

    if( s->owner.kind == TORIRS_OWNER_NONE )
        ToriRS_TriggerOwner_Init(&s->owner, TORIRS_OWNER_JOB, "the rebuild of a world view");
    App_ViewRebuildBegin(app, &s->rebuild, view, &s->owner);
}

void
app_world_stream_end(
    struct App* app,
    int view,
    bool built)
{
    struct AppWorldStream* const s = app_world_stream_of(app, view);

    if( !s || !s->rebuild.listed )
        return;
    App_ViewRebuildEnd(app, &s->rebuild, built);
    ToriRS_TriggerOwner_End(&s->owner, built);
}

bool
app_world_stream_rebuilding(struct AppWorldStream const* s)
{
    assert(s);
    return s->rebuild.listed;
}

/* ---- to the end ------------------------------------------------------------- */

/* One that refuses nothing. */
static void
stream_no_limit(struct Ledger* all)
{
    Ledger_Init(all, stream_no_clock, NULL);
    Ledger_SetCounted(all, true);
    Ledger_Open(all, 0, 1000);
}

/* One that refuses nothing of what the next picture waits for. What an edit lets go is
 * little and goes in the frames to come, unless edits come faster than it goes; what a
 * whole window lets go is room for that window. */
static void
stream_no_wait(
    struct AppWorldStream const* s,
    struct Ledger* all)
{
    int regions = 0;

    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        regions += s->regions[i] != NULL;
    Ledger_Init(all, stream_no_clock, NULL);
    Ledger_SetCounted(all, true);
    if( stream_edits(s) && regions < APP_WORLD_REGIONS_MAX / 4 )
    {
        all->kind[LEDGER_REGION_FREE].counted_amount = 0;
        all->kind[LEDGER_FREE].counted_amount = 0;
    }
    Ledger_Open(all, 0, 1000);
}

/* A zone is being made, or read. */
static bool
stream_making(struct AppWorldStream const* s)
{
    for( int i = 0; i < s->slots; i++ )
        if( s->zones[i].making )
            return true;
    return false;
}

/* All that can be done of it now. True: something was. */
static bool
stream_go_on(struct AppWorldStream* s)
{
    struct Ledger all;
    bool any = false;
    bool more;

    stream_no_wait(s, &all);
    do
    {
        more = stream_step(s, &all);
        app_later_queue_run_all(s->app);
        more |= stream_step(s, &all);
        any |= more;
    } while( more || TaskRunner_HasReady(&s->app->later_queue) );
    return any;
}

bool
App_WorldStreamFinish(
    struct App* app,
    int view_id)
{
    struct AppWorldStream* const s = app_world_stream_of(app, view_id);

    assert(s);
    assert(s->module);
    s->picture = APP_WORLD_PICTURE_WHOLE;
    (void)stream_go_on(s);
    return s->region == s->wanted && WorldStream_Walkable(s->module) && !stream_making(s);
}

bool
App_WorldStreamRendered(struct App* app)
{
    bool any = false;

    assert(app);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct AppWorldStream* const s = app->world_streams.view[view];

        if( !s || !s->module || s->picture == APP_WORLD_PICTURE_AS_IT_COMES )
            continue;
        any |= stream_go_on(s);
        if( s->picture == APP_WORLD_PICTURE_NEAR ? s->near_seen : WorldStream_Whole(s->module) )
            s->picture = APP_WORLD_PICTURE_AS_IT_COMES;
    }
    return any;
}

/* ---- an edit ----------------------------------------------------------------- */

/* Every zone of the world in use is on its elements, but for what a GPU still needs of
 * them. */
static bool
stream_all_landed(struct AppWorldStream* s)
{
    struct AppWorldRegion* region;

    if( s->region == WORLD_STREAM_NONE || s->region != s->wanted ||
        !WorldStream_Walkable(s->module) || stream_making(s) )
        return false;
    region = app_world_region_named(s, s->region);
    for( int i = 0; i < region->at.side * region->at.side; i++ )
        if( !region->begun[i] )
            return false;
    return true;
}

bool
app_world_stream_edit(
    struct AppWorldStream* s,
    struct WorldEdits const* edits)
{
    struct AppWorldRegion* region;
    struct WorldPatchPlan* plan;

    assert(edits);
    if( !s->module || !stream_all_landed(s) )
        return false;
    region = app_world_region_named(s, s->region);
    plan = ToriMem_Alloc(ToriMem_Scene(), sizeof(*plan));
    assert(plan);
    if( !WorldPatch_Plan(plan, app_world_stream_builder(s), &region->ask, edits) )
    {
        ToriMem_Free(ToriMem_Scene(), plan);
        return true;
    }
    /* Taken by the region that was made for it. */
    assert(!s->plan);
    assert(s->ask.kind == WORLD_BUILD_NONE);
    WorldPatch_Ask(plan, &region->ask, &s->ask);
    s->plan = plan;
    s->t_want_us = TaskRunner_Now(&s->app->later_queue);
    stream_want(s, region->at);
    stream_start(s);
    return true;
}

/* All that is let go, now. */
static void
stream_drain(struct AppWorldStream* s)
{
    struct Ledger all;

    stream_no_limit(&all);
    for( bool any = true; any; )
    {
        WorldStream_Frame(s->module);
        any = stream_come(s);
        any |= stream_run(s, &all);
    }
}

void
App_WorldStreamLeave(
    struct App* app,
    int view)
{
    struct AppWorldStream* const s = app_world_stream_of(app, view);

    if( !s )
        return;
    app_world_stream_end(app, view, false);
    if( s->module )
    {
        WorldStream_Leave(s->module);
        stream_drain(s);
        stream_module_close(s);
    }
    if( view == WORLDVIEW_ROOT )
    {
        ToriDraw_SceneSetWorldAwaited(app->scene, false);
        WorkSteps_ChangeEnd(&app->slice.steps);
    }
    app->world_streams.view[view] = NULL;
    ToriMem_Free(ToriMem_Process(), s);
}

void
App_WorldStreamsClose(struct App* app)
{
    assert(app);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        App_WorldStreamLeave(app, view);
    App_ClientTriggersFree();
    App_WorldHeldDrop(app);
}

void
app_world_stream_changed(
    struct App* app,
    int zone_x,
    int zone_z)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);
    ToriDraw_ZoneId zone;

    if( !s || !s->module )
        return;
    zone = stream_in_use(s, zone_x, zone_z);
    if( zone != TORIDRAW_ZONE_ID_NONE && ToriDraw_SceneZoneIsLive(app->scene, zone) )
        ToriDraw_SceneZoneChange(app->scene, zone);
}

struct World const*
app_world_stream_next(struct App const* app)
{
    struct AppWorldStream const* const s = app_world_stream_of(app, WORLDVIEW_ROOT);

    return s && s->module ? app_world_region_read(s, s->wanted) : NULL;
}

int
App_WorldStreaming(struct App const* app)
{
    assert(app);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct AppWorldStream const* const s = app->world_streams.view[view];

        if( s && s->module && (!WorldStream_Idle(s->module) || s->tidies != STREAM_TIDY_DONE) )
            return 1;
    }
    return 0;
}

/* ---- LOC_ANIMs that came before their loc ----------------------------------- */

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
