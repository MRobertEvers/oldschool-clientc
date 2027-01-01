/* Zones that the GPU holds (scene/commands.h, HELD), in the real client with a hidden window:
 * `TORIRS_WINDOW_HIDDEN=1 SDL_AUDIODRIVER=dummy make -C v4 test-held`. While its recording stays in
 * one place, other windows are wanted of the game: a step of eight tiles and back, and far away and
 * back. What comes back as it was is not made or sent again. One of which a loc has gone is. What
 * is held stays in v3's budget, and the farthest go first. If the GPU is lost all is sent again;
 * and of a loc that goes while its zone is under way nothing is read that has been freed.
 *
 * All of it is done twice, frame by frame the same: the second renderer holds nothing. Each picture
 * of the one is that of the other. */
#include "client_run.h"
#include "core/trspk_bake.h"
#include "core/trspk_zone.h"
#include "engine/world_builder/world_ask.h"
#include "game/world_changes.h"
#include "maploading/map_loading.h"
#include "painter/painter_map.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"

#define RECORDING "idx4684.bin"
#define TICK 75 /* the world map is closed by then, and the map is the same until tick 260 */
#define SIDE 104

#define CHECK_QUIET(is)                                                                            \
    do                                                                                             \
        if( !(is) )                                                                                \
            CHECK(false, "%s", #is);                                                               \
    while( 0 )

struct Place
{
    int zone_x;
    int zone_z;
};

/* ---- OpenGL 3, but for the GPU that is lost ---- */

static bool g_lost;

static void*
fragile_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    g_lost = false;
    return Renderer_GL3.start(window, width, height);
}

static bool
fragile_lost(void* self)
{
    (void)self;
    return g_lost;
}

static bool g_holds;

/* ---- which zones it must have, if there is room for all ---- */

struct Zone
{
    int x;
    int z;
    uint64_t content; /* 0: none */
};
static struct Zone g_opened[1 << 18]; /* by the group's id */
static struct Zone g_let_go[8192];
static int g_let_go_count;
static bool g_has_room;
static int g_must_have;
static struct Run* g_opens_doors; /* locs of this one go while their zones are sent */
static int g_locs_taken;
static int g_models_checked;     /* of records that a part is made from */
static int g_hidden_records;     /* whose loc had gone */
static struct Zone g_changed[9]; /* a loc of it has gone: when it comes again it is not held */
static int g_changed_came;

static void
fragile_handle(
    void* self,
    struct SceneCommand const* command)
{
    struct SceneCommand mine = *command;

    if( mine.kind == SCENE_RESET )
        g_let_go_count = 0;
    if( mine.kind == SCENE_RELEASE_GROUP )
    {
        CHECK_QUIET(g_let_go_count < 8192);
        g_let_go[g_let_go_count++] = g_opened[mine.id];
    }
    if( !g_holds && mine.kind == SCENE_RELEASE_GROUP )
        mine.kind = SCENE_REMOVE_GROUP;
    Renderer_GL3.handle_command(self, &mine);
}

/* One that was let go and is the same: it is taken. If there is none, what was let go of this place
 * is not what is there now, and goes. */
static bool
take_let_go(struct Zone const* zone)
{
    for( int i = 0; i < g_let_go_count; i++ )
        if( zone->content && memcmp(&g_let_go[i], zone, sizeof(*zone)) == 0 )
        {
            g_let_go[i].content = 0;
            return true;
        }
    for( int i = 0; i < g_let_go_count; i++ )
        if( g_let_go[i].x == zone->x && g_let_go[i].z == zone->z )
            g_let_go[i].content = 0;
    return false;
}

/* v3 makes a part from the models that its records name: each is the one that its loc has still, or
 * the record is hidden. */
static void
check_part_models(struct SceneUploadRequest const* part)
{
    struct TRSPK_ZoneTable const* const table = trspk_bake_host_active()->zones;

    for( uint32_t z = 0; z < table->high; z++ )
    {
        struct TRSPK_Zone const* const zone = &table->zones[z];

        if( zone->state != TRSPK_ZONE_WAITING || zone->zone_x != part->upload->corner.x >> 10 ||
            zone->zone_z != part->upload->corner.z >> 10 )
            continue;
        for( uint32_t i = 0; i < zone->record_count; i++ )
        {
            struct TRSPK_ZoneRecord const* const r = trspk_zone_record(table, zone->records[i]);
            struct ToriDraw_ModelHandle model;
            struct ToriDraw_Position place;

            g_hidden_records += r->hidden;
            if( r->hidden )
                continue;
            g_models_checked++;
            CHECK_QUIET(
                Scene_FindInstance(g_opens_doors->core->scene, r->element_id, &model, &place));
            CHECK_QUIET(ToriDraw_ModelRead(model) == ToriDraw_ModelRead(r->model));
        }
    }
}

/* A loc of each zone that the renderer is being sent just now goes from the map. */
static int
take_locs_under_way(struct Run* r)
{
    struct PainterMap* const drawn = r->core->painter_maps[WORLDVIEW_ROOT];
    struct TRSPK_ZoneTable const* const table = trspk_bake_host_active()->zones;
    int count = 0;

    for( uint32_t z = 0; z < table->high; z++ )
    {
        int const x = table->zones[z].zone_x - drawn->base_x;
        int const row = table->zones[z].zone_z - drawn->base_z;
        struct PainterMapZone* zone;
        int k = 0;

        if( table->zones[z].state != TRSPK_ZONE_WAITING || x < 0 || x >= drawn->side || row < 0 ||
            row >= drawn->side )
            continue;
        zone = &drawn->zones[row * drawn->side + x];
        while( k < zone->loc_count && !zone->locs[k].instance )
            k++;
        if( k == zone->loc_count )
            continue;
        Scene_RemoveInstance(r->core->scene, zone->locs[k].instance);
        zone->locs[k].instance = 0;
        count++;
    }
    return count;
}

static bool
fragile_upload(
    void* self,
    struct SceneUploadRequest const* part)
{
    struct SceneUpload const* const what = part->upload;
    bool done;
    struct Zone zone = { 0 };
    bool must;

    if( g_opens_doors && what->id && part->step == UPLOAD_SEND_CHUNK )
        check_part_models(part);
    done = Renderer_GL3.upload(self, part);
    if( !done || part->step != UPLOAD_PREPARE_CHUNKS )
        return done;
    /* The renderer knows its records, and has made nothing of them yet. */
    if( g_opens_doors )
        g_locs_taken += take_locs_under_way(g_opens_doors);
    zone.x = what->corner.x >> 10;
    zone.z = what->corner.z >> 10;
    zone.content = what->content_hash;
    CHECK_QUIET(what->id < 1 << 18);
    g_opened[what->id] = zone;
    must = take_let_go(&zone) && g_holds;
    for( int i = 0; i < 9; i++ )
        g_changed_came += !what->was_cached && g_changed[i].x == zone.x && g_changed[i].z == zone.z;
    g_must_have += must;
    if( g_has_room || !g_holds )
        CHECK_QUIET(what->was_cached == must);
    return done;
}

static struct Renderer g_fragile;

/* ---- the windows ---- */

/* Since the last call. */
struct Work
{
    uint32_t held;  /* zones that the renderer had */
    uint32_t bakes; /* pieces of vertices, made on the game's thread */
    uint64_t sent;  /* bytes */
    uint32_t made;  /* buffers */
};

static struct Work
work_since(struct Run const* r)
{
    static struct Work before;
    struct SceneCounts const counts = Scene_GetCounts(r->core->scene);
    struct TRSPK_ZoneTable const* const zones = trspk_bake_host_active()->zones;
    struct Work const now = {
        counts.cached_groups, counts.vertex_steps, zones->bytes_uploaded, zones->buffers_made
    };
    struct Work const work = { now.held - before.held,
                               now.bakes - before.bakes,
                               now.sent - before.sent,
                               now.made - before.made };

    before = now;
    return work;
}

/* So many frames in either run: what was let go is gone from the GPU, or held. */
static void
settle(struct Run* r)
{
    for( int i = 0; i < 150; i++ )
        (void)frame(r);
    CHECK_QUIET(GameCoreScheduler_CountTasks(r->core->scheduler) == 0);
}

/* The pictures of the run that holds, then against those of the other. */
static int* g_pictures[32];
static int g_picture_count;

static void
compare_picture(struct Run const* r)
{
    int* const now = photograph(r, &g_fragile);
    int const at = g_picture_count++;
    int lit = 0;

    CHECK_QUIET(at < 32);
    for( int i = 0; i < WIDTH * HEIGHT; i++ )
        lit += (now[i] & 0xffffff) != 0;
    CHECK_QUIET(lit > WIDTH * HEIGHT / 2);
    CHECK_QUIET(GameCore_GetPicture(r->core)->world_order);
    if( g_holds )
    {
        g_pictures[at] = now;
        return;
    }
    CHECK(
        memcmp(g_pictures[at], now, WIDTH * HEIGHT * sizeof(*now)) == 0,
        "picture %d is the same with zones held and without",
        at + 1);
    ToriMem_Free(ToriMem_Process(), g_pictures[at]);
    ToriMem_Free(ToriMem_Process(), now);
}

/* The map there. The player and the camera stay where they are, counted from the map's corner. */
static struct Work
go_to(
    struct Run* r,
    struct Place place,
    char const* what)
{
    struct WorldAsk ask = { 0 };
    int squares[64];
    int count = 0;
    struct Work work;

    for( int x = (place.zone_x - SIDE / 16) >> 3; x <= (place.zone_x + SIDE / 16) >> 3; x++ )
        for( int z = (place.zone_z - SIDE / 16) >> 3; z <= (place.zone_z + SIDE / 16) >> 3; z++ )
        {
            squares[count++] = x;
            squares[count++] = z;
        }
    WorldAsk_Centre(&ask, place.zone_x, place.zone_z, SIDE, squares, count / 2, NULL);
    ask.view = WORLDVIEW_ROOT;
    GameCore_RequestMap(r->core, &ask);
    settle(r);
    compare_picture(r);
    work = work_since(r);
    printf(
        "     %-22s %3u zones held, %3u pieces baked here, %6.2f MB sent, %3u buffers made\n",
        what,
        work.held,
        work.bakes,
        (double)work.sent / 1048576.0,
        work.made);
    return work;
}

/* ---- what the GPU has ---- */

struct Has
{
    int bound;
    int held;
};

static bool
is_held(struct TRSPK_Zone const* zone)
{
    return zone->state != TRSPK_ZONE_FREE && !zone->bound && !zone->dropping;
}

static struct Has
count_zones(void)
{
    struct TRSPK_ZoneTable const* const zones = trspk_bake_host_active()->zones;
    struct Has has = { 0 };

    for( uint32_t i = 0; i < zones->high; i++ )
    {
        has.bound += zones->zones[i].state != TRSPK_ZONE_FREE && zones->zones[i].bound;
        has.held += is_held(&zones->zones[i]);
    }
    return has;
}

/* A frame: of what goes nothing was nearer to the player than what stays. How many went. */
static int
farthest_go(struct Run* r)
{
    static bool held[TRSPK_ZONE_CAP];
    struct TRSPK_ZoneTable const* const zones = trspk_bake_host_active()->zones;
    /* They go before the picture says where he is now. */
    int const player_x = zones->player_x;
    int const player_z = zones->player_z;
    int64_t nearest_gone = INT64_MAX;
    int64_t farthest_left = 0;
    int gone = 0;

    for( uint32_t i = 0; i < TRSPK_ZONE_CAP; i++ )
        held[i] = is_held(&zones->zones[i]);
    (void)frame(r);
    for( uint32_t i = 0; i < TRSPK_ZONE_CAP; i++ )
    {
        int64_t const x = zones->zones[i].zone_x - player_x;
        int64_t const z = zones->zones[i].zone_z - player_z;
        int64_t const far = x * x + z * z;
        bool const stays = is_held(&zones->zones[i]);

        gone += held[i] && !stays;
        if( held[i] && !stays && far < nearest_gone )
            nearest_gone = far;
        if( stays && far > farthest_left )
            farthest_left = far;
    }
    CHECK_QUIET(gone == 0 || nearest_gone >= farthest_left);
    return gone;
}

static double
megabytes(void)
{
    return (double)trspk_bake_pool_bytes(trspk_bake_host_active()) / 1048576.0;
}

/* ---- the tests: what is said of the work, of the run that holds ---- */

#define HOLDS(is, ...)                                                                             \
    do                                                                                             \
        if( g_holds )                                                                              \
            CHECK(is, __VA_ARGS__);                                                                \
    while( 0 )

/* With room for all. fragile_upload looks that each zone that was let go and comes again as it was
 * is held. (Not all do: v3's number is of the bytes in which a zone is written, and the same model
 * is written with its own vertices or as "those of the template", by what the builder has at
 * hand.) */
static void
is_held_where_it_was_let_go(
    struct Work const* work,
    int least,
    char const* what)
{
    HOLDS(
        (int)work->held == g_must_have && g_must_have >= least,
        "%s: all %d zones that are as they were let go are held",
        what,
        g_must_have);
    g_must_have = 0;
}

static void
walks_out_and_back(
    struct Run* r,
    struct Place home)
{
    struct Place const out = { home.zone_x + 1, home.zone_z };
    struct Work first;
    struct Work work;

    trspk_bake_host_active()->caps.ahead_bytes = 512u << 20;
    g_has_room = true;
    (void)go_to(r, home, "home");
    first = go_to(r, out, "8 tiles east");
    g_must_have = 0;
    work = go_to(r, home, "and back");
    is_held_where_it_was_let_go(&work, 5, "back");
    work = go_to(r, out, "8 tiles east again");
    is_held_where_it_was_let_go(&work, 20, "out again");
    HOLDS(work.sent < first.sent / 2, "and little is sent");
    work = go_to(r, home, "and back");
    is_held_where_it_was_let_go(&work, 20, "back again");
}

/* A loc of each zone round the middle goes from the map, as when somebody opens a door. The map
 * that comes back has it again. */
static int
take_locs(struct Run* r)
{
    struct PainterMap* const drawn = r->core->painter_maps[WORLDVIEW_ROOT];
    int count = 0;

    for( int i = 0; i < drawn->side * drawn->side; i++ )
    {
        struct PainterMapZone* const zone = &drawn->zones[i];
        int k = 0;

        if( abs(i % drawn->side - drawn->side / 2) > 1 ||
            abs(i / drawn->side - drawn->side / 2) > 1 )
            continue;
        while( k < zone->loc_count && !zone->locs[k].instance )
            k++;
        if( k == zone->loc_count )
            continue;
        Scene_RemoveInstance(r->core->scene, zone->locs[k].instance);
        g_changed[count] = (struct Zone){ .x = drawn->base_x + i % drawn->side,
                                          .z = drawn->base_z + i / drawn->side };
        zone->locs[k].instance = 0;
        count++;
    }
    return count;
}

static void
goes_far_and_comes_back(
    struct Run* r,
    struct Place home,
    struct Place far)
{
    struct TRSPK_Bake* const bake = trspk_bake_host_active();
    int gone = 0;
    int changed;
    struct Has has;
    struct Has less;
    struct Work work;

    /* There is room for both. */
    (void)go_to(r, far, "far away");
    g_must_have = 0;
    work = go_to(r, home, "and home");
    is_held_where_it_was_let_go(&work, 80, "home");
    work = go_to(r, far, "far away again");
    is_held_where_it_was_let_go(&work, 80, "far away again");
    (void)go_to(r, home, "and home");

    changed = take_locs(r);
    g_changed_came = 0;
    settle(r);
    compare_picture(r);
    CHECK(changed > 0, "%d locs near the player go, one of each zone", changed);
    (void)go_to(r, far, "far away");
    work = go_to(r, home, "and home");
    HOLDS(
        g_changed_came == changed && work.sent > 0,
        "those %d zones are sent again (the pictures say that the locs are back)",
        g_changed_came);

    /* Too much. */
    (void)go_to(r, far, "far away");
    has = count_zones();
    printf("     %d zones in the map, %d held, %.1f MB\n", has.bound, has.held, megabytes());
    HOLDS(has.held > 100, "all of the map before is held");
    g_has_room = false;
    bake->caps.ahead_bytes = 8u << 20;
    HOLDS(trspk_zone_over_budget(bake), "that is more than 8 MB beside the picture");
    /* Four buffers a picture: a few seconds. */
    for( int i = 0; i < 900; i++ )
        gone += farthest_go(r);
    less = count_zones();
    printf("     %d zones in the map, %d held, %.1f MB\n", less.bound, less.held, megabytes());
    HOLDS(
        less.held > 0 && gone == has.held - less.held && gone > 0 && less.bound == has.bound,
        "%d went, the farthest first, and none of the map",
        gone);
    CHECK(!trspk_zone_over_budget(bake), "it is in the budget");
    work = go_to(r, home, "and home");
    HOLDS(work.sent > 0, "what has gone is sent again");
    for( int i = 0; i < 900; i++ )
        (void)frame(r);
    CHECK(!trspk_zone_over_budget(bake), "it is in the budget");
}

static void
loses_all_with_the_gpu(
    struct Run* r,
    struct Place home,
    struct Place far)
{
    struct Work work;

    trspk_bake_host_active()->caps.ahead_bytes = 512u << 20;
    (void)go_to(r, far, "far away");
    g_lost = true;
    CHECK(frame(r), "the GPU is lost");
    CHECK(count_zones().held == 0, "and what it held");
    settle(r);
    (void)work_since(r);
    work = go_to(r, home, "and home");
    CHECK(work.held == 0 && work.sent > 0, "all is sent again");
}

/* All is sent again, and the game has it all: doors open meanwhile. */
static void
locs_go_while_all_is_sent(
    struct Run* r,
    struct Place home)
{
    (void)go_to(r, home, "home");
    g_opens_doors = r;
    g_lost = true;
    settle(r);
    g_opens_doors = NULL;
    settle(r);
    compare_picture(r);
    CHECK(g_locs_taken > 0, "%d locs went while their zones were sent", g_locs_taken);
    g_locs_taken = 0;
    CHECK(
        g_hidden_records > 0 && g_models_checked > 0,
        "%d times their records were hidden by then, and the models of %d others were there",
        g_hidden_records,
        g_models_checked);
    g_hidden_records = g_models_checked = 0;
    CHECK(Scene_GetCounts(r->core->scene).deferred_frees == 0, "and the models are freed");
}

static void
run_all(bool holds)
{
    struct Run r;
    struct MapWindow const* map;
    struct Place home;
    struct Place const far = { 3212 >> 3, 3424 >> 3 }; /* Varrock */

    g_holds = holds;
    g_picture_count = 0;
    printf("---- %s\n", holds ? "with zones held" : "without");
    open_client_as(&r, RECORDING, &g_fragile, true);
    begin_client(&r);
    to_tick(&r, TICK);
    settle(&r);
    map = &r.core->map_loading.views[WORLDVIEW_ROOT].window;
    home = (struct Place){ map->base_x + map->side / 2, map->base_z + map->side / 2 };
    printf("     the recording is in zone %d, %d\n", home.zone_x, home.zone_z);
    (void)work_since(&r);
    walks_out_and_back(&r, home);
    goes_far_and_comes_back(&r, home, far);
    loses_all_with_the_gpu(&r, home, far);
    locs_go_while_all_is_sent(&r, home);
    CHECK(GameCore_ServerTickCount(r.core) < 260, "the recording is still there");
    close_client(&r);
}

int
main(void)
{
    begin_client_test();
    g_fragile = Renderer_GL3;
    g_fragile.start = fragile_start;
    g_fragile.is_lost = fragile_lost;
    g_fragile.handle_command = fragile_handle;
    g_fragile.upload = fragile_upload;
    run_all(true);
    run_all(false);
    end_client_test();
    return 0;
}
