/*
 * THE WORLDWINDOW TASK: from "this window is wanted" to its last zone, for the big map, an instance
 * and a boat's deck alike. What is next, MapLoading says (maploading/map_loading.h): which zone is
 * made, which is shown, when the map is put in. The Task does it, one request after the other, and
 * when there is none it waits for the oldest answer.
 *
 * It is on no strand, so nobody waits for it, and it changes nothing that is in use: the map that
 * has been made is put in by a Task on the main strand. Until then the old one is drawn.
 *
 * MADE BY SEALED TASKS (mapmaking/world_kind.h), on the background thread if there is one: the
 * region, then the zones, each from a parcel that says which window is wanted, by which rules and
 * varps. So they read, decode, bend and light there; what comes back is read here, in pieces. A few
 * zones are asked for ahead, so that neither thread waits for the other.
 *
 * Another wish for the same view ends it at once (GameCore_DropWorldWindow), with what is being
 * made for it. What it has shown of its zones is the other one's to keep.
 */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_paint.h"
#include "game/background.h"
#include "game/boats.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "worker/kinds.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <assert.h>
#include <string.h>

/* Asked for at the same time. Without a background thread one: each is a Task that has its turn in
 * every frame. */
#define ZONES_AHEAD 12

/* The region or a zone, that is being made. */
struct SentParcel
{
    int zone;         /* or WORLD_KIND_REGION */
    int vertex_maker; /* of the vertices that come with it. 0: none do */
    struct ToriRS_Task* task;
    int join; /* 1 until it has come */
    struct SealedAnswer answer;
};

struct Task_WorldWindow
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int view;
    struct MapRequest request;           /* that is being done */
    int zone;                            /* that is being read */
    int vertex_maker;                    /* of its vertices */
    uint64_t on_shelf;                   /* the shelf of what they are made of */
    struct SentParcel sent[ZONES_AHEAD]; /* a ring, for their Tasks write into them */
    int oldest;
    int sent_count;
    struct RegionBuild* build;
    /* ---- until it is put in ---- */
    struct DrawnMap* drawn;
    struct WorldZoneFacts* facts;       /* what its zones were made of */
    struct Task_InstallWindow* install; /* on the main strand, to put it in. NULL: not there */
    /* ---- after that ---- */
    struct DrawnZone** made; /* by zone: is being filled, or waits to be shown */
    int zones;
    /* ---- for the telemetry: when, by the host's clock ---- */
    uint64_t wanted_us;
};

/* ---- the zones of a map that has gone ---- */

struct Task_LetGo
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct DrawnMap* drawn;
    int zone;
};

static enum ToriRS_TaskStep
let_go_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LetGo* const self = (struct Task_LetGo*)task;

    PT_BEGIN(&self->pt);
    for( self->zone = 0; self->zone < self->drawn->side * self->drawn->side; self->zone++ )
    {
        if( self->drawn->zones[self->zone].group == 0 )
            continue;
        TASK_YIELD_BEFORE(self, LEDGER_FREE, ZONE_TILES);
        Scene_GroupLetGo(self->core->scene, self->drawn->zones[self->zone].group);
        self->drawn->zones[self->zone].group = 0;
    }
    PT_END(&self->pt);
}

/* What is left then goes with Scene. */
static void
let_go_free(struct ToriRS_Task* task)
{
    DrawnMap_Free(((struct Task_LetGo*)task)->drawn);
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_let_go = { .step = let_go_step, .free = let_go_free };

static void
let_go(
    struct GameCore* core,
    struct DrawnMap* drawn)
{
    struct Task_LetGo* self;

    if( !drawn )
        return;
    DrawnMap_DropGrid(drawn);
    self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_let_go;
    strcpy(self->task.name, "LetGoZones");
    self->core = core;
    self->drawn = drawn;
    PT_INIT(&self->pt);
    GameCoreScheduler_Start(core->scheduler, &self->task);
}

void
GameCore_FreeZones(
    struct GameCore* core,
    int view)
{
    let_go(core, core->drawn[view]);
    core->drawn[view] = NULL;
    MapLoading_ForgetZones(&core->maps, view);
    ToriMem_Free(ToriMem_Scene(), core->zone_facts[view]);
    core->zone_facts[view] = NULL;
}

void
GameCore_FreeDrawnMaps(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        DrawnMap_Free(core->drawn[view]);
        ToriMem_Free(ToriMem_Scene(), core->zone_facts[view]);
    }
    MapLoading_Clear(&core->maps);
    ToriMem_Free(ToriMem_Scene(), core->locs_to_come);
}

/* ---- put in ---- */

struct Task_InstallWindow
{
    struct ToriRS_Task task;
    struct Task_WorldWindow* window;
};

/* Whose zones they were has them no longer. */
static void
move_kept_zones(
    struct Task_WorldWindow* self,
    struct DrawnMap* old)
{
    struct DrawnMap* const drawn = self->drawn;

    for( int zone = 0; zone < self->zones; zone++ )
    {
        struct DrawnZone* was;

        if( !MapLoading_IsZoneShown(&self->core->maps, self->view, zone) )
            continue;
        was = DrawnMap_Zone(
            old, drawn->base_x + zone % drawn->side, drawn->base_z + zone / drawn->side);
        drawn->zones[zone] = *was;
        was->group = 0;
        was->locs = NULL;
    }
}

static enum ToriRS_TaskStep
install_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldWindow* const self = ((struct Task_InstallWindow*)task)->window;
    struct DrawnMap* old;

    (void)pass;
    if( !self )
        return PT_ENDED;
    old = self->core->drawn[self->view];
    MapLoading_SetInstalled(&self->core->maps, self->view);
    move_kept_zones(self, old);
    GameCore_InstallWorldWindow(self->core, self->view, self->build, self->drawn);
    self->drawn = NULL;
    ToriMem_Free(ToriMem_Scene(), self->core->zone_facts[self->view]);
    self->core->zone_facts[self->view] = self->facts;
    self->facts = NULL;
    let_go(self->core, old);
    return PT_ENDED;
}

static void
install_free(struct ToriRS_Task* task)
{
    struct Task_WorldWindow* const window = ((struct Task_InstallWindow*)task)->window;

    if( window )
        window->install = NULL;
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_install = { .step = install_step, .free = install_free };

/* It is behind the packets that are there already. In a login their step takes many frames
 * (finish_step in step.c), and one of them may drop this window: then the install does nothing. */
static void
post_install(struct Task_WorldWindow* self)
{
    struct Task_InstallWindow* const install = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*install));

    assert(install);
    install->task.vtable = &k_install;
    strcpy(install->task.name, "InstallWindow");
    install->window = self;
    self->install = install;
    Strand_Post(self->core->main, &install->task);
}

/* ---- made elsewhere ---- */

static struct SentParcel*
sent_at(
    struct Task_WorldWindow* self,
    int at)
{
    return &self->sent[(self->oldest + at) % ZONES_AHEAD];
}

static void
send_parcel(
    struct Task_WorldWindow* self,
    int zone)
{
    struct WorldKindIn const in = {
        .window = self->on_shelf,
        .zone = zone,
        /* A deck's zones move, and are sent anew with each picture. */
        .vertex_maker = GameCore_HasWorker(self->core) && self->view == WORLDVIEW_ROOT
                            ? self->core->features.renderer.vertex_maker
                            : 0,
    };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(in));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);
    struct SentParcel* const sent = sent_at(self, self->sent_count++);

    assert(self->sent_count <= ZONES_AHEAD);
    TaskParcel_Write(parcel, at, &in, sizeof(in));
    *sent = (struct SentParcel){ .zone = zone, .vertex_maker = in.vertex_maker };
    sent->task = CreateTask_Sealed(
        Background_Workers(self->core->background), KIND_WORLD, 0, parcel, &sent->answer);
    (void)Task_Spawn(&self->task, sent->task, &sent->join);
}

/* The oldest, which has come. The caller's. */
static struct TaskParcel*
take_answer(struct Task_WorldWindow* self)
{
    struct TaskParcel* const made = sent_at(self, 0)->answer.part;

    assert(sent_at(self, 0)->join == 0);
    /* What the cache has not is left out of it. */
    assert(made);
    self->oldest = (self->oldest + 1) % ZONES_AHEAD;
    self->sent_count--;
    return made;
}

/* What the last maps were made of goes, unless another one is just being made of it. */
static void
make_room(struct Task_WorldWindow const* self)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( self->core->world_windows[view] && view != self->view )
            return;
    CacheProvider_TrimDerivedCaches(Configs_Provider(self->core->configs));
}

/* World knows how many sounds a loc has. Which, its type says, which stays. */
static void
give_sounds(struct Task_WorldWindow* self)
{
    struct World* const made = RegionBuild_World(self->build);

    for( int i = 0; i < made->area_sound_count; i++ )
    {
        struct World_AreaSound* const sound = &made->area_sounds[i];

        if( sound->sound_id_count > 0 )
            sound->sound_ids = Configs_Loc(self->core->configs, sound->loc_id)->ambient_sound_ids;
    }
}

/* ---- the zones ---- */

/* All of the region is read. */
static void
finish_region(struct Task_WorldWindow* self)
{
    struct World* const made = RegionBuild_World(self->build);
    int const side = self->drawn->side;

    give_sounds(self);
    self->facts = ToriMem_Alloc(ToriMem_Scene(), sizeof(*self->facts));
    assert(self->facts);
    *self->facts = *RegionBuild_GetZoneFacts(self->build);
    DrawnMap_Begin(self->drawn, made);
    self->zones = side * side;
    self->made = ToriMem_Calloc(ToriMem_Scene(), (size_t)self->zones, sizeof(*self->made));
    assert(self->made);
    MapLoading_SetRegionMade(&self->core->maps, self->view);
}

static void
put_ground(
    struct World* world,
    struct DrawnMap const* drawn,
    int zone,
    int const tiles[ZONE_TILES])
{
    _Static_assert((int)ZONE_TILES == (int)DRAWN_TILES, "the same tiles");
    for( int i = 0; i < ZONE_TILES; i++ )
    {
        int const x = zone % drawn->side * 8 + i % 8;
        int const z = zone / drawn->side * 8 + i / 8 % 8;

        if( tiles[i] && World_TerrainElementAt(world, x, z, i / 64) >= 0 )
            World_TerrainSet(world, tiles[i], x, z, i / 64);
    }
}

/* What the old map had of this zone is drawn in the new one too, each where the same stands. */
static void
compare_zone(
    struct Task_WorldWindow* self,
    int zone)
{
    struct DrawnMap const* const old = self->core->drawn[self->view];
    struct WorldZoneFacts const* const of_old = self->core->zone_facts[self->view];
    struct DrawnMap* const drawn = self->drawn;
    int const x = drawn->base_x + zone % drawn->side;
    int const z = drawn->base_z + zone / drawn->side;
    struct DrawnZone const* const was = old ? DrawnMap_Zone(old, x, z) : NULL;
    int const count = RegionBuild_LocCount(self->build, zone);
    int at = 0;
    bool same;

    if( !was || !was->group || !RegionBuild_IsSameZone(self->build, of_old, x, z) )
        return;
    same = count == was->loc_count &&
           WorldZoneFacts_Same(of_old, RegionBuild_GetZoneFacts(self->build), x, z);
    for( int i = 0; i < count; i++ )
    {
        uint32_t const name = RegionBuild_LocName(self->build, zone, i);
        int k = at;

        while( k < was->loc_count && was->locs[k].name != name )
            k++;
        same = same && k < was->loc_count;
        if( k == was->loc_count )
            continue;
        at = k + 1;
        if( was->locs[k].id )
            DrawnMap_Put(drawn, RegionBuild_LocOf(self->build, zone, i), was->locs[k].id);
    }
    put_ground(RegionBuild_World(self->build), drawn, zone, was->tiles);
    MapLoading_KeepZone(&self->core->maps, self->view, zone, same);
}

static void
compare_zones(struct Task_WorldWindow* self)
{
    for( int i = 0; i < self->drawn->side; i++ )
        compare_zone(self, self->request.zone + i);
}

static void
begin_zone(struct Task_WorldWindow* self)
{
    struct DrawnMap const* const drawn = self->core->drawn[self->view];
    struct ToriDraw_Position const corner = {
        .x = (drawn->base_x + self->zone % drawn->side) * 1024,
        .z = (drawn->base_z + self->zone / drawn->side) * 1024,
    };
    int const count = RegionBuild_LocCount(self->build, self->zone);
    struct DrawnZone* const made = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*made));

    assert(made);
    self->made[self->zone] = made;
    /* A deck is moved about with its boat, all of it. */
    made->group = self->view == WORLDVIEW_ROOT
                      ? Scene_GroupBegin(self->core->scene, SCENE_STILL, &corner)
                      : Scene_GroupBegin(self->core->scene, SCENE_MOVING, NULL);
    made->loc_count = count;
    made->locs = ToriMem_Calloc(ToriMem_Scene(), (size_t)count + 1, sizeof(*made->locs));
    assert(made->locs);
    for( int i = 0; i < count; i++ )
        made->locs[i].name = RegionBuild_LocName(self->build, self->zone, i);
    RegionBuild_ZoneBegin(self->build, self->zone, take_answer(self));
    if( self->view == WORLDVIEW_ROOT )
        Scene_SetContent(self->core->scene, made->group, RegionBuild_ZoneContent(self->build));
}

/* A piece. False: there is no more of it. */
static bool
add_things(struct Task_WorldWindow* self)
{
    struct DrawnZone* const made = self->made[self->zone];
    struct ZoneThing things[ZONE_PIECE];
    int const count = RegionBuild_ZoneNext(self->build, Scene_ToriDraw(self->core->scene), things);

    for( int i = 0; i < count; i++ )
    {
        int const id =
            Scene_GroupAdd(self->core->scene, made->group, things[i].model, &things[i].place);

        if( things[i].baked )
            Scene_SetVertices(self->core->scene, id, self->vertex_maker, things[i].baked);
        if( things[i].loc >= 0 )
            made->locs[things[i].loc].id = id;
        else
            made->tiles[things[i].tile] = id;
    }
    return count >= 0;
}

/* It is drawn from now on, and what stood in for it goes. */
static void
show_zone(
    struct Task_WorldWindow* self,
    int at)
{
    struct GameCore* const core = self->core;
    struct DrawnMap* const drawn = core->drawn[self->view];
    struct DrawnZone* const zone = &drawn->zones[at];
    struct DrawnZone* const made = self->made[at];
    struct World* const world = core->world->views.views[self->view].world;

    made->since = zone->group ? zone->since : core->world->cycle + 1;
    for( int i = 0; i < made->loc_count; i++ )
    {
        int const loc = RegionBuild_LocOf(self->build, at, i);
        int const now = DrawnMap_ThingOf(drawn, loc);

        /* A packet that came before its zone may have made it a body of its own. */
        if( made->locs[i].id && (now <= 0 || !(now & WORLD_PAINTER_ENTITY)) )
            DrawnMap_Put(drawn, loc, made->locs[i].id);
    }
    put_ground(world, drawn, at, made->tiles);
    /* At another edge of a map it may be wanted again. */
    if( zone->group )
        Scene_GroupLetGo(core->scene, zone->group);
    ToriMem_Free(ToriMem_Scene(), zone->locs);
    *zone = *made;
    ToriMem_Free(ToriMem_Scene(), made);
    self->made[at] = NULL;
    GameCore_ShowMovingLocs(core, self->view, self->build, at);
}

/* All of it is up. */
static void
finish_zone(struct Task_WorldWindow* self)
{
    MapLoading_SetZoneMade(&self->core->maps, self->view, self->zone);
    *self->core->zone_facts[self->view] = *RegionBuild_GetZoneFacts(self->build);
    GameCore_MarkDeckChanged(self->core, self->view);
    self->core->seen_changed = true;
}

/* ---- how long it takes ---- */

/* How long the player waited: for a map to walk on, for the nine zones round him, for all. As v3
 * counts it. */
static uint64_t
clock_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
}

static void
log_map_time(
    struct Task_WorldWindow const* self,
    char const* what)
{
    if( !TORI_TELEM_ON(REBUILD_TIMING) )
        return;
    TORI_TELEM_LINE(
        REBUILD_TIMING,
        "world_window: tick=%d view=%d %s@%.1f\n",
        self->core->server_ticks,
        self->view,
        what,
        (double)(clock_us(self->core) - self->wanted_us) / 1000.0);
}

/* On a deck his tile is one of the deck. */
static struct MapPlayer
find_player(struct GameCore const* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

    return player ? (struct MapPlayer){ .view = player->view_placement.home_view,
                                        .x = player->grid_position.x,
                                        .z = player->grid_position.z }
                  : (struct MapPlayer){ .view = -1 };
}

bool
GameCore_IsWorldAwaited(struct GameCore const* core)
{
    return MapLoading_IsNearAwaited(&core->maps, WORLDVIEW_ROOT, find_player(core));
}

bool
GameCore_WillWorldBeAwaited(struct GameCore const* core)
{
    return MapLoading_WillAwaitNear(&core->maps, WORLDVIEW_ROOT, find_player(core));
}

bool
GameCore_IsMapLoadingBoxNeeded(struct GameCore const* core)
{
    struct WorkSliceRule const* const rule = &core->revision->profile.frame.work_slice;

    return rule->loading_bar &&
           MapLoading_IsNearLate(
               &core->maps, WORLDVIEW_ROOT, find_player(core), core->steps, rule->near_ms);
}

/* No more than that: a slow disk or network is no fault of the client's (the owner, 2026-12-14). */
void
GameCore_LogSlowMaps(struct GameCore const* core)
{
    struct LateMap late = { .view = -1 };
    char chain[512];

    while( MapLoading_NextLateMap(&core->maps, core->steps, &late) )
    {
        struct Task_WorldWindow const* const self =
            (struct Task_WorldWindow const*)core->world_windows[late.view];
        struct SentParcel const* const sent = &self->sent[self->oldest];

        ToriRS_TaskChainFormat(
            self->sent_count > 0 && sent->join > 0 ? sent->task : &self->task,
            chain,
            sizeof(chain));
        TORIRS_ERR(
            "the map of view %d round zone %d,%d is wanted for %d s and %s; it waits for %s: %s\n",
            late.view,
            late.window.middle_x,
            late.window.middle_z,
            late.seconds,
            late.is_installed ? "not all of it is there" : "has not come",
            self->sent_count == 0             ? "its turn"
            : sent->zone == WORLD_KIND_REGION ? "its region"
                                              : "a zone",
            chain);
    }
}

/* ---- the Task ---- */

static void
make_region(struct Task_WorldWindow* self)
{
    struct GameCore* const core = self->core;

    make_room(self);
    self->on_shelf = SHELF_WINDOW(self->request.map);
    TaskWorkers_Shelve(
        Background_Workers(core->background),
        self->on_shelf,
        WorldAsk_Parcel(GameWorld_RequestedMap(core->world, self->view), &core->cache));
    send_parcel(self, WORLD_KIND_REGION);
}

static bool
take_request(struct Task_WorldWindow* self)
{
    return MapLoading_NextRequest(
        &self->core->maps,
        self->view,
        find_player(self->core),
        GameCore_HasWorker(self->core) ? ZONES_AHEAD : 1,
        &self->request);
}

static enum ToriRS_TaskStep
window_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldWindow* const self = (struct Task_WorldWindow*)task;

    PT_BEGIN(&self->pt);
    for( ;; )
    {
        while( take_request(self) )
        {
            if( self->request.kind == MAP_MAKE_REGION )
                make_region(self);
            else if( self->request.kind == MAP_COMPARE_ZONES )
            {
                TASK_YIELD_BEFORE(self, LEDGER_PLACE, 1);
                compare_zones(self);
            }
            else if( self->request.kind == MAP_INSTALL )
            {
                if( self->view == WORLDVIEW_ROOT && GameCore_IsLastPictureOwed(self->core) )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
                post_install(self);
                while( self->install )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
                RegionBuild_FreeOldMap(self->build);
                log_map_time(self, "walkable");
            }
            else if( self->request.kind == MAP_MAKE_ZONE )
                send_parcel(self, self->request.zone);
            else if( self->request.kind == MAP_SHOW_ZONE )
                show_zone(self, self->request.zone);
            else
                log_map_time(self, "near");
        }
        if( self->sent_count == 0 )
            break;
        TASK_AWAIT_TASKS(self, sent_at(self, 0)->join);
        self->zone = sent_at(self, 0)->zone;
        self->vertex_maker = sent_at(self, 0)->vertex_maker;
        if( self->zone == WORLD_KIND_REGION )
        {
            self->build = RegionBuild_New(take_answer(self));
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( !RegionBuild_Step(self->build) );
            TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            self->drawn =
                DrawnMap_New(RegionBuild_World(self->build), RegionBuild_PainterGrid(self->build));
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( !DrawnMap_Read(self->drawn) );
            TASK_YIELD_BEFORE(self, LEDGER_PLACE, 1);
            finish_region(self);
        }
        else
        {
            begin_zone(self);
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( add_things(self) );
            Scene_GroupEnd(self->core->scene, self->made[self->zone]->group);
            Scene_GroupShow(self->core->scene, self->made[self->zone]->group);
            TASK_AWAIT_TASK(
                self, CreateTask_SceneUpload(self->core->scene, self->made[self->zone]->group));
            finish_zone(self);
        }
    }
    log_map_time(self, "whole");
    PT_END(&self->pt);
}

static void
free_made(
    struct GameCore* core,
    struct DrawnZone* made)
{
    if( !made )
        return;
    Scene_GroupLetGo(core->scene, made->group);
    ToriMem_Free(ToriMem_Scene(), made->locs);
    ToriMem_Free(ToriMem_Scene(), made);
}

static void
window_free(struct ToriRS_Task* task)
{
    struct Task_WorldWindow* const self = (struct Task_WorldWindow*)task;
    struct GameCoreScheduler* const scheduler = self->core->scheduler;

    if( self->install )
        self->install->window = NULL;
    for( int i = 0; i < self->sent_count; i++ )
    {
        struct SentParcel* const sent = sent_at(self, i);

        if( sent->join > 0 )
            GameCoreScheduler_Cancel(scheduler, sent->task);
        TaskParcel_Free(sent->answer.part);
    }
    if( self->on_shelf )
        TaskWorkers_Unshelve(Background_Workers(self->core->background), self->on_shelf);
    for( int i = 0; self->made && i < self->zones; i++ )
        free_made(self->core, self->made[i]);
    ToriMem_Free(ToriMem_Scene(), self->made);
    RegionBuild_Free(self->build);
    DrawnMap_Free(self->drawn);
    ToriMem_Free(ToriMem_Scene(), self->facts);
    MapLoading_StopLoading(&self->core->maps, self->view);
    self->core->world_windows[self->view] = NULL;
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_window = { .step = window_step, .free = window_free };

struct ToriRS_Task*
CreateTask_WorldWindow(
    struct GameCore* core,
    int view)
{
    struct Task_WorldWindow* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_window;
    strcpy(self->task.name, "WorldWindow");
    self->core = core;
    self->view = view;
    self->wanted_us = clock_us(core);
    PT_INIT(&self->pt);
    return &self->task;
}

void
GameCore_DropWorldWindow(
    struct GameCore* core,
    int view)
{
    if( core->world_windows[view] )
        GameCoreScheduler_Cancel(core->scheduler, core->world_windows[view]);
}
