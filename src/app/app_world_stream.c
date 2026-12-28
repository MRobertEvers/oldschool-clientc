/*
 * THE WORLD STREAM'S HANDS. What is done next for a world rebuild -- which region
 * and which zones are made, when each is read, sent, shown and freed -- is decided
 * in src/worldstream and nowhere else. Here its commands are carried out, and what
 * comes of them is told it:
 *
 *   a region     app_world_region.c, and the game's half of the commit
 *                app_world_job.c;
 *   a zone       made by a sealed task (coop/kinds/coop_world.h), read onto its
 *                elements (WorldZoneReader), shown and freed in the scene
 *                (toridraw_scene_zones.h);
 *   its parts    cut, baked and sent by the renderer that keeps zones
 *                (3rd/trspk/core/trspk_host.h).
 *
 * WHEN. After the picture, as the frame's ledger has room; a frame-locked run
 * inside the frame, all there is. A world built in place (the map editor, an
 * offline load, a client with no memory for two of anything) is told as one that
 * is made already: every zone is asked for at once and there is none to wait for,
 * so there is one way a zone comes to be drawn, whoever built it.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "app/app_world_region.h"
#include "coop/kinds/coop_world.h"
#include "core/trspk_host.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_rebuild_job.h"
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
    struct CoopJob job;
    /* What came of it, being read; NULL: it is still being made. */
    struct CoopParcel* part;
    struct WorldZoneReader reader;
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

static void
stream_open(
    struct App* app,
    int side)
{
    struct AppWorldStream* const s = &app->world_stream;
    uint64_t const ahead_mb = (uint64_t)app->revconfig_profile.memory.world_ahead_mb;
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
stream_close(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;

    if( !s->module )
        return;
    assert(WorldStream_Idle(s->module));
    ToriMem_Free(ToriMem_Scene(), s->module);
    ToriMem_Free(ToriMem_Scene(), s->zones);
    ToriMem_Free(ToriMem_Scene(), s->busy);
    ToriMem_Free(ToriMem_Scene(), s->found);
    WorldAsk_Clear(&s->ask);
    s->module = NULL;
    s->zones = NULL;
    s->busy = NULL;
    s->found = NULL;
}

static struct AppWorldZone*
stream_zone(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldZone* const zone = &app->world_stream.zones[WorldStream_Slot(id)];

    assert(zone->id == id);
    return zone;
}

static ToriDraw_ZoneId
stream_scene_zone(
    struct App* app,
    struct AppWorldZone* zone)
{
    if( zone->zone == TORIDRAW_ZONE_ID_NONE )
        zone->zone = app_world_region_named(app, zone->region)->reader.zones[zone->place];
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

static struct WorldBuilder*
stream_builder(struct App* app)
{
    return WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT)->builder;
}

/* ---- what a region asks --------------------------------------------------- */

/* The scene's zone the region in use has at a world zone, or NONE. */
static ToriDraw_ZoneId
stream_in_use(
    struct App* app,
    int zone_x,
    int zone_z)
{
    WorldStreamId const id = WorldStream_Region(app->world_stream.module);
    struct AppWorldRegion const* region;
    int place;

    if( id == WORLD_STREAM_NONE )
        return TORIDRAW_ZONE_ID_NONE;
    region = app_world_region_named(app, id);
    place = region->reader.zones ? app_world_region_place(region, zone_x, zone_z) : -1;
    return place < 0 ? TORIDRAW_ZONE_ID_NONE : region->reader.zones[place];
}

ToriDraw_ZoneId
app_world_stream_carried(
    struct App* app,
    int zone_x,
    int zone_z)
{
    if( WorldStream_Carried(app->world_stream.module, zone_x, zone_z) == WORLD_STREAM_NONE )
        return TORIDRAW_ZONE_ID_NONE;
    return stream_in_use(app, zone_x, zone_z);
}

ToriDraw_ZoneId
app_world_stream_drawn(
    struct App* app,
    int zone_x,
    int zone_z)
{
    WorldStreamId const shown = WorldStream_Shown(app->world_stream.module, zone_x, zone_z);

    return shown == WORLD_STREAM_NONE ? TORIDRAW_ZONE_ID_NONE
                                      : stream_scene_zone(app, stream_zone(app, shown));
}

void
app_world_stream_same(
    struct App* app,
    struct AppWorldRegion const* region,
    uint8_t* same)
{
    WorldStreamId const id = WorldStream_Region(app->world_stream.module);
    int const side = region->at.side;
    struct AppWorldRegion const* const in_use =
        id != WORLD_STREAM_NONE ? app_world_region_named(app, id) : NULL;

    for( int i = 0; in_use && in_use->reader.zones && i < side * side; i++ )
    {
        int const x = region->at.base_x + i % side;
        int const z = region->at.base_z + i / side;
        ToriDraw_ZoneId const zone = stream_in_use(app, x, z);

        same[i] = zone != TORIDRAW_ZONE_ID_NONE && !ToriDraw_SceneZoneChanged(app->scene, zone) &&
                  WorldZoneFacts_Same(&in_use->reader.facts, &region->reader.facts, x, z) &&
                  WorldRegionReader_ZoneIs(&region->reader, app->scene, i, zone);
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
    struct App* app,
    struct AppWorldZone const* zone)
{
    struct AppWorldStream* const s = &app->world_stream;
    uint32_t const tag = ToriDraw_SceneZoneTag(app->scene, zone->zone);

    if( !s->sends || tag == 0u || zone->content == 0u ||
        ToriDraw_SceneZoneChanged(app->scene, zone->zone) )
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
    struct App* app,
    struct AppWorldZone const* zone)
{
    struct AppWorldStream* const s = &app->world_stream;

    if( !s->sends || !s->found || ToriDraw_SceneZoneChanged(app->scene, zone->zone) )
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
    struct App* app,
    struct AppWorldZone* zone)
{
    struct AppWorldStream* const s = &app->world_stream;
    uint32_t const held = stream_found(app, zone);

    ToriDraw_SceneZoneLanded(app->scene, zone->zone, held);
    zone->landed = true;
    app_world_region_read_done(app, zone->region);
    if( held )
        WorldStream_PartsHeld(s->module, zone->id);
    zone->wants_parts = s->sends && !held;
    if( zone->wants_parts )
        stream_busy(s, zone);
}

/* Nothing is to be made for it: it has no element, or was built in place. */
static void
stream_zone_there(
    struct App* app,
    struct AppWorldZone* zone,
    uint32_t bytes)
{
    WorldStream_ZoneMade(app->world_stream.module, zone->id, 0, bytes);
}

static void
stream_make(
    struct App* app,
    struct WorldStreamCommand const* command)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct AppWorldRegion* const region = app_world_region_named(app, command->region);
    struct AppWorldZone* const zone = &s->zones[WorldStream_Slot(command->id)];
    struct CoopWorldZoneIn in = { 0 };
    struct CoopLayout layout = { 0 };
    struct CoopParcel* parcel;
    CoopOffset at;
    bool there;

    assert(zone->id == WORLD_STREAM_NONE);
    zone->id = command->id;
    zone->x = command->zone_x;
    zone->z = command->zone_z;
    zone->region = command->region;
    zone->place = app_world_region_place(region, command->zone_x, command->zone_z);
    assert(zone->place >= 0);
    app_world_region_read_by(app, zone->region, zone->place);
    if( region->ask.kind == WORLD_BUILD_NONE )
    {
        zone->zone = ToriDraw_SceneZoneAt(app->scene, command->zone_x, command->zone_z);
        zone->landed = true;
        app_world_region_read_done(app, zone->region);
        there = ToriDraw_SceneZoneElementCount(app->scene, zone->zone) > 0;
        zone->wants_parts = s->sends && there;
        if( zone->wants_parts )
            stream_busy(s, zone);
        stream_zone_there(app, zone, there ? APP_WORLD_ZONE_GUESS_BYTES : 0u);
        return;
    }
    if( region->reader.zone_first[zone->place] == region->reader.zone_first[zone->place + 1] )
    {
        stream_zone_there(app, zone, 0);
        return;
    }
    in.window = app_world_region_window(app, region);
    in.zone = zone->place;
    at = CoopLayout_Add(&layout, sizeof(in));
    parcel = CoopParcel_New(&layout);
    CoopParcel_Write(parcel, at, &in, sizeof(in));
    zone->making = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*zone->making));
    assert(zone->making);
    CoopJob_Open(app->coop, &zone->making->job, COOP_KIND_WORLD_ZONE, 0, parcel);
    stream_busy(s, zone);
}

static void
stream_making_end(struct AppWorldZone* zone)
{
    CoopJob_End(&zone->making->job);
    WorldZoneReader_End(&zone->making->reader);
    CoopParcel_Free(zone->making->part);
    ToriMem_Free(ToriMem_Scene(), zone->making);
    zone->making = NULL;
}

/* Its slot is free again. */
static void
stream_zone_forget(
    struct App* app,
    struct AppWorldZone* zone)
{
    bool const busy = zone->busy;

    if( !zone->landed )
        app_world_region_read_done(app, zone->region);
    if( zone->making )
        stream_making_end(zone);
    ToriMem_Free(ToriMem_Scene(), zone->parts);
    memset(zone, 0, sizeof(*zone));
    /* Its place in the list goes when that is next gone through. */
    zone->busy = busy;
}

static void
stream_cancel(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldZone* const zone = stream_zone(app, id);

    /* What makes it is let go before the region is (WorldStream). */
    app_world_region_named(app, zone->region)->begun[zone->place] = 0;
    stream_zone_forget(app, zone);
}

/* What came for a zone that is being made: true, nothing more is to. */
static bool
stream_made(
    struct App* app,
    struct AppWorldZone* zone)
{
    struct AppWorldZoneMaking* const making = zone->making;
    struct CoopWorldZoneOut const* head;
    uint32_t kb;

    if( !CoopJob_HasPart(&making->job) )
    {
        if( !CoopJob_Ended(&making->job) )
            return false;
        stream_making_end(zone);
        if( WorldStream_ZoneFailed(app->world_stream.module, zone->id) )
            stream_cancel(app, zone->id);
        return true;
    }
    making->part = CoopJob_TakePart(&making->job);
    CoopJob_End(&making->job);
    head = COOP_PARCEL_READ_ROOT(making->part, struct CoopWorldZoneOut);
    WorldZoneReader_Begin(
        &making->reader, COOP_PARCEL_READ_AT(making->part, head->bytes, void), (size_t)head->size);
    zone->content = making->reader.head.content;
    kb = ((uint32_t)head->size + 1023u) / 1024u;
    WorldStream_ZoneMade(app->world_stream.module, zone->id, kb, (uint32_t)head->size);
    return true;
}

static void
stream_land(
    struct App* app,
    struct WorldStreamCommand const* command)
{
    struct AppWorldZone* const zone = stream_zone(app, command->id);
    struct WorldZoneReader* const reader = &zone->making->reader;
    struct WorldBuilder* const builder = stream_builder(app);
    int const late = builder->late_count;
    size_t const to = (size_t)(command->from + command->amount) * 1024u;
    bool done = reader->at == reader->head.models;

    if( !done )
        done = WorldZoneReader_Read(
            reader, builder, &app_world_region_named(app, zone->region)->reader, to);
    /* A loc whose sequence has not come stands still until it does. */
    if( builder->late_count > late )
        App_LocSequencesWant(app, WORLDVIEW_ROOT);
    if( !command->last )
        return;
    assert(done);
    (void)stream_scene_zone(app, zone);
    if( reader->head.lacks )
        WorldStream_ZoneChanged(app->world_stream.module, command->zone_x, command->zone_z, false);
    stream_making_end(zone);
    /* The models it was made from. */
    if( app_world_alone(app) )
        CacheProvider_TrimBuildInputs(app->provider);
    stream_zone_landed(app, zone);
    app_sync_textures(app);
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
    struct App* app,
    struct WorldStreamCommand const* command)
{
    struct AppWorldZone* const zone = stream_zone(app, command->id);
    /* None, if its region was let go before it was read. */
    ToriDraw_ZoneId const scene_zone = stream_scene_zone(app, zone);
    int const count = scene_zone == TORIDRAW_ZONE_ID_NONE
                          ? 0
                          : ToriDraw_SceneZoneElementCount(app->scene, scene_zone);
    int const share = stream_share(count, command->from + command->amount, command->total) -
                      stream_share(count, command->from, command->total);

    if( command->from == 0 && zone->landed )
        stream_found_note(app, zone);
    if( command->last )
    {
        if( scene_zone != TORIDRAW_ZONE_ID_NONE )
            (void)ToriDraw_SceneZoneFree(app->scene, scene_zone, INT32_MAX);
        stream_zone_forget(app, zone);
    }
    else if( share > 0 && share < count )
        (void)ToriDraw_SceneZoneFree(app->scene, scene_zone, share);
}

static void
stream_show(
    struct App* app,
    struct WorldStreamCommand const* command)
{
    for( int i = 0; i < command->show_count; i++ )
    {
        struct WorldStreamShow const show = command->shows[i];
        struct AppWorldZone* const zone = stream_zone(app, show.zone);

        /* One that could not be made is empty, and there. */
        if( !zone->landed )
        {
            ToriDraw_SceneZoneLanded(app->scene, stream_scene_zone(app, zone), 0);
            zone->landed = true;
            app_world_region_read_done(app, zone->region);
        }
        ToriDraw_SceneZoneShow(
            app->scene,
            zone->zone,
            show.instead_of == WORLD_STREAM_NONE ? TORIDRAW_ZONE_ID_NONE
                                                 : stream_zone(app, show.instead_of)->zone);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

/* ---- the renderer's parts ------------------------------------------------- */

/* What the renderer cut a landed zone into: true, it has said. */
static bool
stream_parts(
    struct App* app,
    struct AppWorldZone* zone)
{
    uint32_t const tag = ToriDraw_SceneZoneTag(app->scene, zone->zone);
    struct TRSPK_ZonePart const* cut;
    int count;

    if( trspk_host_zone_held(zone->x, zone->z, tag) )
    {
        WorldStream_PartsHeld(app->world_stream.module, zone->id);
        return true;
    }
    count = trspk_host_zone_parts(zone->x, zone->z, tag, &cut);
    if( count < 0 )
        return false;
    ToriMem_Free(ToriMem_Scene(), zone->parts);
    zone->parts = ToriMem_Alloc(ToriMem_Scene(), ((size_t)count + 1u) * sizeof(*zone->parts));
    assert(zone->parts);
    for( int i = 0; i < count; i++ )
        zone->parts[i] = (struct WorldStreamPart){ cut[i].bytes, cut[i].vertices };
    WorldStream_Parts(app->world_stream.module, zone->id, zone->parts, count);
    return true;
}

/* False: the renderer cannot yet; it is asked again. */
static bool
stream_send(
    struct App* app,
    struct WorldStreamCommand const* command)
{
    uint32_t const tag = ToriDraw_SceneZoneTag(app->scene, stream_zone(app, command->id)->zone);

    if( command->type == WORLD_STREAM_BAKE )
    {
        trspk_host_zone_bake(
            command->zone_x, command->zone_z, tag, command->part, command->from, command->amount);
        return true;
    }
    if( command->type == WORLD_STREAM_BUFFER )
        return trspk_host_zone_buffer(command->zone_x, command->zone_z, tag, command->part);
    assert(command->type == WORLD_STREAM_SEND);
    if( !trspk_host_zone_send(command->zone_x, command->zone_z, tag, command->part) )
        return false;
    WorldStream_PartUp(app->world_stream.module, command->id, command->part);
    return true;
}

/* Another renderer, or one that lost what it had: every landed zone's parts are to
 * be said again. */
static void
stream_renderer(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    bool const sends = trspk_host_streams();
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
        zone->wants_parts = sends && ToriDraw_SceneZoneElementCount(app->scene, zone->zone) > 0;
        if( zone->wants_parts )
            stream_busy(s, zone);
    }
}

/* With no memory for a second world, what was let go is given back before more is
 * made: the pools would keep it for the next build. */
static void
stream_give_back(struct App* app)
{
    if( !app_world_alone(app) )
        return;
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
    ToriMem_PagePoolRelease();
}

/* ---- the commit ----------------------------------------------------------- */

/* The version of each place that is drawn until the new one is there. */
static void
stream_stand_ins(
    struct App* app,
    struct AppWorldRegion const* region)
{
    int const side = region->at.side;

    for( int i = 0; region->reader.zones && i < side * side; i++ )
    {
        ToriDraw_ZoneId const drawn =
            app_world_stream_drawn(app, region->at.base_x + i % side, region->at.base_z + i / side);

        if( region->made[i] )
            ToriDraw_SceneZoneStandIn(app->scene, region->reader.zones[i], drawn);
    }
}

static void
stream_commit(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct AppWorldRegion const* const region = app_world_region_named(app, id);
    WorldStreamId const before = s->region;

    s->region = id;
    s->near_seen = false;
    s->changes_told = false;
    s->t_region_us = TaskRunner_Now(&app->background_runner);
    s->t_near_us = 0;
    s->frames = 0;
    if( region->ask.kind != WORLD_BUILD_NONE )
    {
        s->t_begin_us = s->t_want_us;
        if( app_world_local_load_pending(app) )
            app_world_local_load_commit(app, id, before);
        else
            app_world_job_commit(app, id, before);
        stream_stand_ins(app, region);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

/* There is no world until the commit: the last picture is kept, then "Loading - please
 * wait.", and the packets wait, as before the first one. */
static void
stream_leave(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldStream* const s = &app->world_stream;

    assert(id == s->region);
    App_WorldDrainEntityRemovedFor(app, app->world);
    app_world_region_leave(app, id);
    s->region = WORLD_STREAM_NONE;
    WorldLoadState_Stall(&app->world_load);
    RedrawRequest_Raise(&app->redraw_request);
}

/* ---- one command ---------------------------------------------------------- */

/* False: it is to be done again, before any other. */
static bool
stream_perform(
    struct App* app,
    struct WorldStreamCommand const* command)
{
    struct AppWorldStream* const s = &app->world_stream;

    switch( command->type )
    {
    case WORLD_STREAM_MAKE_REGION:
        if( s->built_in_place )
            app_world_region_built(app, command->id, command->window);
        else
        {
            stream_give_back(app);
            app_world_region_make(app, command->id, command->window);
        }
        return true;
    case WORLD_STREAM_CANCEL_REGION:
        app_world_region_cancel(app, command->id);
        return true;
    case WORLD_STREAM_LAND_REGION:
        app_world_region_land(app, command->id, command->from, command->amount);
        return true;
    case WORLD_STREAM_COMMIT:
        stream_commit(app, command->id);
        stream_give_back(app);
        return true;
    case WORLD_STREAM_LEAVE:
        stream_leave(app, command->id);
        return true;
    case WORLD_STREAM_PACKETS:
        App_WorldHeldRun(app, (int)command->amount);
        return true;
    case WORLD_STREAM_FREE_REGION:
        app_world_region_free(app, command->id, command->from, command->amount, command->total);
        return true;
    case WORLD_STREAM_MAKE:
        stream_make(app, command);
        return true;
    case WORLD_STREAM_CANCEL:
        stream_cancel(app, command->id);
        return true;
    case WORLD_STREAM_LAND:
        stream_land(app, command);
        return true;
    case WORLD_STREAM_BAKE:
    case WORLD_STREAM_BUFFER:
    case WORLD_STREAM_SEND:
        return stream_send(app, command);
    case WORLD_STREAM_SHOW:
        stream_show(app, command);
        return true;
    case WORLD_STREAM_FREE:
        stream_free(app, command);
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
stream_player(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct WorldEntity_Player const* const player = app_local_player(app);
    int x = s->middle_x;
    int z = s->middle_z;

    if( player && player->view_placement.parked )
    {
        x = player->view_placement.abs_x >> 3;
        z = player->view_placement.abs_z >> 3;
    }
    else if( player )
    {
        x = (app->world->_base_tile_x >> 3) + ((int)player->draw_position.x >> 10);
        z = (app->world->_base_tile_z >> 3) + ((int)player->draw_position.z >> 10);
    }
    WorldStream_PlayerAt(s->module, x, z);
    if( s->sends && (x != s->player_x || z != s->player_z) )
        trspk_host_player(x, z);
    s->player_x = x;
    s->player_z = z;
}

/* Which way the camera looks, of eight: a turn of less changes nothing. */
static void
stream_facing(struct App* app)
{
    int const yaw = app->world_views.frame->world_camera.yaw;
    int const eighth = ((yaw + 128) & 2047) / 256;
    static int8_t const dx[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };
    static int8_t const dz[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };

    WorldStream_Facing(app->world_stream.module, dx[eighth], dz[eighth]);
}

/* The zones the game changed are not carried into another window. Not between a
 * region's making and its commit: its World names their elements by then, and the
 * changes are made in it again. */
static void
stream_changes(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct AppWorldRegion const* region;

    if( s->region == WORLD_STREAM_NONE || App_WorldJobPending(app) ||
        (s->changes_told && s->changes == app->scene->zones_changed) )
        return;
    region = app_world_region_named(app, s->region);
    for( int i = 0; region->reader.zones && i < region->at.side * region->at.side; i++ )
        if( ToriDraw_SceneZoneIsLive(app->scene, region->reader.zones[i]) &&
            ToriDraw_SceneZoneChanged(app->scene, region->reader.zones[i]) )
            WorldStream_ZoneChanged(
                s->module,
                region->at.base_x + i % region->at.side,
                region->at.base_z + i / region->at.side,
                false);
    s->changes = app->scene->zones_changed;
    s->changes_told = true;
}

/* True: something came. */
static bool
stream_come(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    int kept = 0;
    bool any = false;

    for( int i = 0; i < s->busy_count; i++ )
    {
        struct AppWorldZone* const zone = &s->zones[s->busy[i]];
        bool still = false;

        if( zone->making && !zone->making->part )
        {
            still = !stream_made(app, zone);
            any |= !still;
        }
        else if( zone->wants_parts )
        {
            still = !stream_parts(app, zone);
            zone->wants_parts = still;
            /* It says so of a zone a picture has taken. */
            if( still )
                RedrawRequest_Raise(&app->redraw_request);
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

/* Is there enough to draw? Once there was, a zone that is not there is black. */
static void
stream_near(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;

    if( s->region == WORLD_STREAM_NONE || s->near_seen )
    {
        ToriDraw_SceneSetWorldAwaited(app->scene, false);
        return;
    }
    s->near_seen = WorldStream_Near(s->module);
    ToriDraw_SceneSetWorldAwaited(app->scene, !s->near_seen);
    if( !s->near_seen )
        return;
    s->t_near_us = TaskRunner_Now(&app->background_runner);
    s->frames_near = s->frames;
    RedrawRequest_Raise(&app->redraw_request);
}

/* Every zone of the window is shown: once a window. */
static void
stream_whole(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    uint64_t const now = TaskRunner_Now(&app->background_runner);
    struct WorldStreamStats stats;

    if( s->whole == s->region || !WorldStream_Whole(s->module) )
        return;
    s->whole = s->region;
    if( app_world_region_named(app, s->region)->ask.kind == WORLD_BUILD_NONE )
        return;
    app_world_region_made_whole(app, s->region);
    stats = WorldStream_Stats(s->module);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_stream: walkable@%.1f near@%.1f whole@%.1f frames near=%d whole=%d zones=%d "
            "older=%d edges=%d kept=%d carried=%d held_kb=%u\n",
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
    s->tidies = true;
    app_world_digest_whole(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/* After a whole window, once: about half a millisecond. */
static void
stream_tidy(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;

    if( !s->tidies || !Ledger_Ask(&app->ledger, LEDGER_RETIRE, 1, 0) )
        return;
    s->tidies = false;
    /* The scene is the new one: what the build only read leaves the caches
     * (the reference's end of mapBuild). */
    App_WorldBuildCachesCleanup(app);
    /* The chunks the old zones left, that no new one took: someone else's
     * next peak needs them more. */
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
    stream_give_back(app);
    Ledger_Done(&app->ledger);
}

/* Commands, as `ledger` has room for them: true, one was done. */
static bool
stream_run(
    struct App* app,
    struct Ledger* ledger)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct WorldStreamCommand command;
    bool any = false;

    if( s->retries && !stream_perform(app, &s->retry) )
        return false;
    s->retries = false;
    while( WorldStream_Next(s->module, ledger, &command) )
    {
        any = true;
        if( stream_perform(app, &command) )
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
    struct App* app,
    struct Ledger* ledger)
{
    struct AppWorldStream* const s = &app->world_stream;
    bool any;

    if( !s->module )
        return false;
    stream_changes(app);
    stream_renderer(app);
    if( WorldStream_Idle(s->module) && s->busy_count == 0 && !s->tidies )
        return false;
    /* A kind the ledger refused is not asked for again in a step; another step may
     * have it (Ledger_Only). */
    WorldStream_Frame(s->module);
    stream_player(app);
    stream_facing(app);
    any = stream_come(app);
    any |= stream_run(app, ledger);
    stream_near(app);
    if( app->rebuild_window.loc_anim_count > 0 && !App_WorldJobPending(app) )
        app_world_stream_anims(app);
    stream_whole(app);
    stream_tidy(app);
    return any;
}

bool
app_world_stream_step(struct App* app)
{
    assert(app);
    return stream_step(app, &app->ledger);
}

void
app_world_stream_frame(struct App* app)
{
    assert(app);
    if( !app->world_stream.module )
        return;
    app->world_stream.frames++;
}

/* ---- wanted --------------------------------------------------------------- */

static struct WorldStreamWindow
stream_window(
    int base_tile_x,
    int base_tile_z,
    int size_tiles)
{
    return (struct WorldStreamWindow){ base_tile_x / 8, base_tile_z / 8, (size_tiles + 7) / 8 };
}

static void
stream_want(
    struct App* app,
    struct WorldStreamWindow window)
{
    struct AppWorldStream* const s = &app->world_stream;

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
stream_start(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct WorldStreamCommand command = { .type = WORLD_STREAM_COMMAND_COUNT };
    struct Ledger starts;

    if( s->retries || App_FrameLocked(app) )
        return;
    Ledger_Init(&starts, stream_no_clock, NULL);
    Ledger_SetCounted(&starts, true);
    for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
        starts.kind[k].counted_amount = k == LEDGER_START ? LEDGER_NO_LIMIT : 0u;
    Ledger_Open(&starts, 0, 1000);
    WorldStream_Frame(s->module);
    while( command.type != WORLD_STREAM_MAKE_REGION &&
           WorldStream_Next(s->module, &starts, &command) )
        (void)stream_perform(app, &command);
}

/* The largest window there will be, when `window` is the first. */
static int
stream_side(
    struct WorldAsk const* ask,
    struct WorldStreamWindow window)
{
    /* A list of squares may be followed by a longer one. */
    int const least = ask->kind == WORLD_BUILD_CHUNKLIST ? APP_WORLD_SQUARES_SIDE : APP_WORLD_SIDE;

    return window.side > least ? window.side : least;
}

void
app_world_stream_want(
    struct App* app,
    struct WorldAsk* ask)
{
    struct WorldStreamWindow const window = WorldAsk_Window(ask);

    assert(app);
    assert(ask->view == WORLDVIEW_ROOT);
    if( !app->world_stream.module )
        stream_open(app, stream_side(ask, window));
    assert(window.side <= app->world_stream.side_max);
    app->world_stream.built_in_place = false;
    app->world_stream.t_want_us = TaskRunner_Now(&app->background_runner);
    /* One no region was made for: another is wanted in its place. */
    WorldAsk_Clear(&app->world_stream.ask);
    WorldAsk_Move(&app->world_stream.ask, ask);
    stream_want(app, window);
    stream_start(app);
}

bool
app_world_stream_region_made(struct App* app)
{
    assert(app);
    return app_world_region_named(app, app->world_stream.wanted)->units > 0;
}

void
app_world_stream_unwant(struct App* app)
{
    assert(app);
    if( app->world_stream.module )
        WorldStream_Unwant(app->world_stream.module);
}

void
app_world_stream_held(
    struct App* app,
    int packets)
{
    assert(app);
    if( app->world_stream.module )
        WorldStream_Held(app->world_stream.module, (uint32_t)packets);
}

/* One that refuses nothing. */
static void
stream_no_limit(struct Ledger* all)
{
    Ledger_Init(all, stream_no_clock, NULL);
    Ledger_SetCounted(all, true);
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

bool
App_WorldStreamFinish(
    struct App* app,
    int view_id)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct Ledger all;
    bool any;

    assert(app);
    assert(view_id == WORLDVIEW_ROOT);
    assert(s->module);
    stream_no_limit(&all);
    do
    {
        any = stream_step(app, &all);
        app_deferred_run_all(app);
        any |= stream_step(app, &all);
    } while( any || TaskRunner_HasReady(&app->background_runner) );
    return s->region == s->wanted && WorldStream_Walkable(s->module) && !stream_making(s);
}

/* All that can be done, now. */
static void
stream_drain(struct App* app)
{
    struct Ledger all;

    stream_no_limit(&all);
    for( bool any = true; any; )
    {
        WorldStream_Frame(app->world_stream.module);
        any = stream_come(app);
        any |= stream_run(app, &all);
    }
}

void
App_WorldStreamLeave(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;

    assert(app);
    if( !s->module )
        return;
    WorldStream_Leave(s->module);
    stream_drain(app);
    assert(WorldStream_Idle(s->module));
    s->region = WORLD_STREAM_NONE;
    s->whole = WORLD_STREAM_NONE;
    s->near_seen = false;
    s->tidies = false;
    stream_close(app);
    ToriDraw_SceneSetWorldAwaited(app->scene, false);
}

void
App_WorldStreamBuilt(struct App* app)
{
    struct AppWorldStream* const s = &app->world_stream;
    struct World const* const world = app->world;
    struct WorldStreamWindow const window =
        stream_window(world->_base_tile_x, world->_base_tile_z, world->_scene_size);

    assert(app);
    /* What was there before was left (App_WorldStreamLeave). */
    assert(!s->module);
    stream_open(app, window.side > APP_WORLD_SIDE ? window.side : APP_WORLD_SIDE);
    s->built_in_place = true;
    stream_want(app, window);
    stream_player(app);
    stream_drain(app);
    stream_near(app);
}

void
app_world_stream_changed(
    struct App* app,
    int zone_x,
    int zone_z)
{
    ToriDraw_ZoneId zone;

    assert(app);
    if( !app->world_stream.module )
        return;
    zone = stream_in_use(app, zone_x, zone_z);
    if( zone != TORIDRAW_ZONE_ID_NONE && ToriDraw_SceneZoneIsLive(app->scene, zone) )
        ToriDraw_SceneZoneChange(app->scene, zone);
}

struct World const*
app_world_stream_next(struct App const* app)
{
    struct AppWorldStream const* const s = &app->world_stream;

    return s->module ? app_world_region_read(app, s->wanted) : NULL;
}

int
App_WorldStreaming(struct App const* app)
{
    assert(app);
    return app->world_stream.module &&
           (!WorldStream_Idle(app->world_stream.module) || app->world_stream.tidies);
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
