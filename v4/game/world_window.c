/*
 * THE WORLDWINDOW TASK: from "this window is wanted" to its last zone, for the big map, an instance
 * and a boat's deck alike. It is on no strand, so nobody waits for it, and it changes nothing that
 * is in use: the map that has been made is put in by a Task on the main strand. Until then the old
 * one is drawn.
 *
 * MADE BY SEALED TASKS (worker/world_kind.h), on the background thread if there is one: the region,
 * then the zones, each from a parcel that says which window is wanted, by which rules and varps. So
 * they read, decode, bend and light there; what comes back is read here, in pieces.
 *
 * ZONES. What the old map had of the new one is found beforehand, so it is drawn on in the first
 * picture of the new one. One that was made at the edge of the old map is made again, and drawn as
 * it was until then. The others come one after the other, the nearest to the player first, each
 * shown when all of it is up. A few are asked for ahead, so that neither thread waits for the
 * other.
 *
 * SEAMS. One from the edge of the old map ends in light and ground as if nothing came behind it.
 * What is made anew for it would not meet one that is not, nor would a new zone beside it. So these
 * wait for each other, and are shown in one picture.
 *
 * Another wish for the same view ends it at once (GameCore_DropWorldWindow), with what is being
 * made for it. What it has shown of its zones is the other one's to keep.
 */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_paint.h"
#include "game/background_part.h"
#include "game/boats_part.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/world_part.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painter/drawn_map.h"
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
/* Wanted for so many steps, a map is late: ten seconds. */
#define LATE_STEPS 500

/* A part that is being made. */
struct Part
{
    int zone; /* or WORLD_KIND_REGION */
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
    struct WorldAsk ask;
    uint64_t on_shelf;              /* what the parts are made of */
    struct Part parts[ZONES_AHEAD]; /* a ring, for their Tasks write into them */
    int oldest;
    int part_count;
    struct RegionBuild* build;
    /* ---- until it is put in ---- */
    struct DrawnMap* drawn;
    struct WorldZoneFacts* facts;       /* what its zones were made of */
    uint8_t* keeps;                     /* by zone: enum Keep */
    struct Task_InstallWindow* install; /* on the main strand, to put it in. NULL: not there */
    /* ---- after that ---- */
    uint8_t* asked; /* by zone */
    int zone;
    struct DrawnZone* made;   /* that is being filled. NULL: none */
    struct DrawnZone** ready; /* by zone: all of it is up, and it waits to be shown */
    int zones;
    bool is_in;         /* the map that is used is this one */
    bool near_was_up;   /* since then; he may have walked on to what is not there yet */
    uint64_t wanted_at; /* GameCore.steps */
    /* ---- for the telemetry: when, by the host's clock ---- */
    uint64_t wanted_us;
};

/* What the new map has of a zone of the old one. */
enum Keep
{
    KEEPS_NOTHING,
    KEEPS_FOR_NOW, /* until its own is up */
    KEEPS_IT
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
        Scene_GroupDrop(self->core->scene, self->drawn->zones[self->zone].group);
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
    ToriMem_Free(ToriMem_Scene(), core->kept);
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
keep_zones(
    struct Task_WorldWindow* self,
    struct DrawnMap* old)
{
    struct DrawnMap* const drawn = self->drawn;

    for( int zone = 0; zone < drawn->side * drawn->side; zone++ )
    {
        struct DrawnZone* was;

        if( self->keeps[zone] == KEEPS_NOTHING )
            continue;
        was = DrawnMap_Zone(
            old, drawn->base_x + zone % drawn->side, drawn->base_z + zone / drawn->side);
        drawn->zones[zone] = *was;
        drawn->zones[zone].stands_in = self->keeps[zone] == KEEPS_FOR_NOW;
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
    keep_zones(self, old);
    GameCore_InstallWorldWindow(self->core, self->view, self->build, self->drawn);
    self->drawn = NULL;
    ToriMem_Free(ToriMem_Scene(), self->core->zone_facts[self->view]);
    self->core->zone_facts[self->view] = self->facts;
    self->facts = NULL;
    self->is_in = true;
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

/* ---- its parts ---- */

static struct Part*
part_at(
    struct Task_WorldWindow* self,
    int at)
{
    return &self->parts[(self->oldest + at) % ZONES_AHEAD];
}

static void
ask_for(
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
    struct Part* const part = part_at(self, self->part_count++);

    assert(self->part_count <= ZONES_AHEAD);
    TaskParcel_Write(parcel, at, &in, sizeof(in));
    *part = (struct Part){ .zone = zone };
    part->task = CreateTask_Sealed(
        GameCoreScheduler_Workers(self->core->scheduler), KIND_WORLD, 0, parcel, &part->answer);
    (void)Task_Spawn(&self->task, part->task, &part->join);
}

/* The oldest, which has come. The caller's. */
static struct TaskParcel*
take_part(struct Task_WorldWindow* self)
{
    struct TaskParcel* const made = part_at(self, 0)->answer.part;

    assert(part_at(self, 0)->join == 0);
    /* What the cache has not is left out of it. */
    assert(made);
    self->oldest = (self->oldest + 1) % ZONES_AHEAD;
    self->part_count--;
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

/* All of it is read. */
static void
begin_drawn(struct Task_WorldWindow* self)
{
    struct World* const made = RegionBuild_World(self->build);
    int const side = self->drawn->side;

    self->facts = ToriMem_Alloc(ToriMem_Scene(), sizeof(*self->facts));
    assert(self->facts);
    RegionBuild_ZoneFacts(self->build, self->facts);
    DrawnMap_Begin(self->drawn, made);
    self->keeps = ToriMem_Calloc(ToriMem_Scene(), (size_t)(side * side), 1);
    assert(self->keeps);
    self->asked = ToriMem_Calloc(ToriMem_Scene(), (size_t)(side * side), 1);
    assert(self->asked);
    self->ready = ToriMem_Calloc(ToriMem_Scene(), (size_t)(side * side), sizeof(*self->ready));
    assert(self->ready);
    self->zones = side * side;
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
find_reusable_zone(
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

    if( !was || !was->group || !RegionBuild_IsSameZone(self->build, of_old, x, z, false) )
        return;
    same = count == was->loc_count && !was->stands_in &&
           !(was->edges & ~DrawnMap_FixEdges(drawn, x, z)) &&
           RegionBuild_IsSameZone(self->build, of_old, x, z, true);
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
    self->keeps[zone] = same ? KEEPS_IT : KEEPS_FOR_NOW;
}

/* The nearest to the player that is not up and not asked for yet. -1: there is none. */
static int
next_zone(struct Task_WorldWindow const* self)
{
    struct DrawnMap const* const drawn = self->core->drawn[self->view];
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(self->core->world);
    bool const here = player && player->view_placement.home_view == self->view;
    int const x = here ? player->grid_position.x : drawn->side * 4;
    int const z = here ? player->grid_position.z : drawn->side * 4;
    int nearest = 0;
    int best = -1;

    for( int zone = 0; zone < drawn->side * drawn->side; zone++ )
    {
        int const dx = zone % drawn->side * 8 + 4 - x;
        int const dz = zone / drawn->side * 8 + 4 - z;

        if( self->asked[zone] || (drawn->zones[zone].group && !drawn->zones[zone].stands_in) ||
            (best >= 0 && dx * dx + dz * dz >= nearest) )
            continue;
        nearest = dx * dx + dz * dz;
        best = zone;
    }
    return best;
}

static void
request_next_zones(struct Task_WorldWindow* self)
{
    int const most = GameCore_HasWorker(self->core) ? ZONES_AHEAD : 1;
    int zone;

    while( self->part_count < most && (zone = next_zone(self)) >= 0 )
    {
        self->asked[zone] = 1;
        ask_for(self, zone);
    }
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

    self->made = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self->made));
    assert(self->made);
    /* A deck is moved about with its boat, all of it. */
    self->made->group = self->view == WORLDVIEW_ROOT
                            ? Scene_GroupBegin(self->core->scene, SCENE_STILL, &corner)
                            : Scene_GroupBegin(self->core->scene, SCENE_MOVING, NULL);
    self->made->loc_count = count;
    self->made->locs =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)count + 1, sizeof(*self->made->locs));
    assert(self->made->locs);
    for( int i = 0; i < count; i++ )
        self->made->locs[i].name = RegionBuild_LocName(self->build, self->zone, i);
    RegionBuild_ZoneBegin(self->build, self->zone, take_part(self));
}

/* A piece. False: there is no more of it. */
static bool
add_things(struct Task_WorldWindow* self)
{
    struct ZoneThing things[ZONE_PIECE];
    int const count = RegionBuild_ZoneNext(self->build, Scene_ToriDraw(self->core->scene), things);

    for( int i = 0; i < count; i++ )
    {
        int const id =
            Scene_GroupAdd(self->core->scene, self->made->group, things[i].model, &things[i].place);

        if( things[i].baked )
            Scene_SetVertices(self->core->scene, id, things[i].baked);
        if( things[i].loc >= 0 )
            self->made->locs[things[i].loc].id = id;
        else
            self->made->tiles[things[i].tile] = id;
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
    struct DrawnZone* const made = self->ready[at];
    struct World* const world = core->world->views.views[self->view].world;

    made->since = zone->stands_in ? zone->since : core->world->cycle + 1;
    made->edges = DrawnMap_FixEdges(
        drawn, drawn->base_x + at % drawn->side, drawn->base_z + at / drawn->side);
    for( int i = 0; i < made->loc_count; i++ )
        if( made->locs[i].id )
            DrawnMap_Put(drawn, RegionBuild_LocOf(self->build, at, i), made->locs[i].id);
    put_ground(world, drawn, at, made->tiles);
    if( zone->group )
        Scene_GroupDrop(core->scene, zone->group);
    ToriMem_Free(ToriMem_Scene(), zone->locs);
    *zone = *made;
    ToriMem_Free(ToriMem_Scene(), made);
    self->ready[at] = NULL;
    GameCore_ShowMovingLocs(core, self->view, self->build, at);
}

/* It is from the edge of the old map, and what comes behind it is in this one. */
static bool
is_map_replaced(
    struct DrawnMap const* drawn,
    int x,
    int z)
{
    struct DrawnZone const* const zone = DrawnMap_Zone(drawn, drawn->base_x + x, drawn->base_z + z);

    return zone && zone->stands_in &&
           (zone->edges & ~DrawnMap_FixEdges(drawn, drawn->base_x + x, drawn->base_z + z));
}

static bool
touches_new_zone(
    struct DrawnMap const* drawn,
    int zone)
{
    int const x = zone % drawn->side;
    int const z = zone / drawn->side;

    if( drawn->zones[zone].group )
        return is_map_replaced(drawn, x, z);
    for( int i = 0; i < 9; i++ )
        if( is_map_replaced(drawn, x + i % 3 - 1, z + i / 3 - 1) )
            return true;
    return false;
}

/* All of the last one is up. */
static void
show_ready(struct Task_WorldWindow* self)
{
    struct DrawnMap* const drawn = self->core->drawn[self->view];
    bool all = true;

    self->ready[self->zone] = self->made;
    self->made = NULL;
    for( int i = 0; i < self->zones; i++ )
        if( !self->ready[i] && is_map_replaced(drawn, i % drawn->side, i / drawn->side) )
            all = false;
    for( int i = 0; i < self->zones; i++ )
        if( self->ready[i] && (all || !touches_new_zone(drawn, i)) )
            show_zone(self, i);
    RegionBuild_ZoneFacts(self->build, self->core->zone_facts[self->view]);
    GameCore_MarkDeckChanged(self->core, self->view);
    self->core->seen_changed = true;
}

/* How long the player waited: for a map to walk on, for the nine zones round him, for all. As v3
 * counts it. */
static uint64_t
clock_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
}

static void
log_slow_map(
    struct Task_WorldWindow const* self,
    char const* what)
{
    TORI_TELEM_LINE(
        REBUILD_TIMING,
        "world_window: tick=%d view=%d %s@%.1f\n",
        self->core->server_ticks,
        self->view,
        what,
        (double)(clock_us(self->core) - self->wanted_us) / 1000.0);
}

/* The nine zones round the player are drawn: those of the map that is used, which until the new one
 * is in is the old one. He is in the middle of a new one. */
static bool
are_nearby_zones_shown(struct Task_WorldWindow const* self)
{
    struct DrawnMap const* const drawn = self->core->drawn[self->view];
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(self->core->world);
    int x = self->ask.zone_x;
    int z = self->ask.zone_z;

    if( !drawn )
        return false;
    if( self->is_in )
    {
        if( !player )
            return true;
        x = drawn->base_x + (player->grid_position.x >> 3);
        z = drawn->base_z + (player->grid_position.z >> 3);
    }
    for( int i = 0; i < 9; i++ )
    {
        struct DrawnZone const* const zone = DrawnMap_Zone(drawn, x + i % 3 - 1, z + i / 3 - 1);

        /* Beyond the edge of the new one there is nothing to wait for. */
        if( zone ? !zone->group : !self->is_in )
            return false;
    }
    return true;
}

static struct Task_WorldWindow const*
window_of(
    struct GameCore const* core,
    int view)
{
    return (struct Task_WorldWindow const*)core->world_windows[view];
}

bool
GameCore_IsMapLoadingBoxNeeded(struct GameCore const* core)
{
    struct Task_WorldWindow const* const self = window_of(core, WORLDVIEW_ROOT);
    struct WorkSliceRule const* const rule = &core->revision->profile.frame.work_slice;

    return self && rule->loading_bar && !self->near_was_up &&
           (core->steps - self->wanted_at) * 20 > (uint64_t)rule->near_ms &&
           !are_nearby_zones_shown(self);
}

/* No more than that: a slow disk or network is no fault of the client's (the owner, 2026-12-14). */
void
GameCore_LogSlowMaps(struct GameCore const* core)
{
    char chain[512];

    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct Task_WorldWindow const* const self = window_of(core, view);
        struct Part const* part;

        if( !self || core->steps - self->wanted_at != LATE_STEPS )
            continue;
        part = &self->parts[self->oldest];
        ToriRS_TaskChainFormat(
            self->part_count > 0 && part->join > 0 ? part->task : &self->task,
            chain,
            sizeof(chain));
        TORIRS_ERR(
            "the map of view %d round zone %d,%d is wanted for %d s and %s; it waits for %s: %s\n",
            view,
            self->ask.zone_x,
            self->ask.zone_z,
            LATE_STEPS / 50,
            self->is_in ? "not all of it is there" : "has not come",
            self->part_count == 0             ? "its turn"
            : part->zone == WORLD_KIND_REGION ? "its region"
                                              : "a zone",
            chain);
    }
}

/* ---- the Task ---- */

static void
begin(struct Task_WorldWindow* self)
{
    struct GameCore* const core = self->core;

    make_room(self);
    self->on_shelf = SHELF_WINDOW(core->windows_shelved++);
    TaskWorkers_Shelve(
        GameCoreScheduler_Workers(core->scheduler),
        self->on_shelf,
        WorldAsk_Parcel(&self->ask, &core->cache));
    ask_for(self, WORLD_KIND_REGION);
}

static enum ToriRS_TaskStep
window_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldWindow* const self = (struct Task_WorldWindow*)task;

    PT_BEGIN(&self->pt);
    begin(self);
    TASK_AWAIT_TASKS(self, part_at(self, 0)->join);
    self->build = RegionBuild_New(take_part(self));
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
    give_sounds(self);
    begin_drawn(self);
    for( self->zone = 0; self->zone < self->drawn->side * self->drawn->side; self->zone++ )
    {
        if( self->zone % self->drawn->side == 0 )
            TASK_YIELD_BEFORE(self, LEDGER_PLACE, 1);
        find_reusable_zone(self, self->zone);
    }

    post_install(self);
    while( self->install )
        TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
    RegionBuild_FreeOldMap(self->build);
    if( TORI_TELEM_ON(REBUILD_TIMING) )
        log_slow_map(self, "walkable");
    for( ;; )
    {
        request_next_zones(self);
        if( !self->near_was_up && (self->near_was_up = are_nearby_zones_shown(self)) &&
            TORI_TELEM_ON(REBUILD_TIMING) )
            log_slow_map(self, "near");
        if( self->part_count == 0 )
            break;
        TASK_AWAIT_TASKS(self, part_at(self, 0)->join);
        self->zone = part_at(self, 0)->zone;
        begin_zone(self);
        do
            TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
        while( add_things(self) );
        Scene_GroupEnd(self->core->scene, self->made->group);
        Scene_GroupShow(self->core->scene, self->made->group);
        TASK_AWAIT_TASK(self, CreateTask_SceneUpload(self->core->scene, self->made->group));
        show_ready(self);
    }
    if( TORI_TELEM_ON(REBUILD_TIMING) )
        log_slow_map(self, "whole");
    PT_END(&self->pt);
}

static void
free_made(
    struct GameCore* core,
    struct DrawnZone* made)
{
    if( !made )
        return;
    Scene_GroupDrop(core->scene, made->group);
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
    for( int i = 0; i < self->part_count; i++ )
    {
        struct Part* const part = part_at(self, i);

        if( part->join > 0 )
            GameCoreScheduler_Cancel(scheduler, part->task);
        TaskParcel_Free(part->answer.part);
    }
    if( self->on_shelf )
        TaskWorkers_Unshelve(GameCoreScheduler_Workers(scheduler), self->on_shelf);
    free_made(self->core, self->made);
    for( int i = 0; self->ready && i < self->zones; i++ )
        free_made(self->core, self->ready[i]);
    ToriMem_Free(ToriMem_Scene(), self->ready);
    RegionBuild_Free(self->build);
    DrawnMap_Free(self->drawn);
    ToriMem_Free(ToriMem_Scene(), self->facts);
    WorldAsk_Clear(&self->ask);
    self->core->world_windows[self->view] = NULL;
    ToriMem_Free(ToriMem_Scene(), self->keeps);
    ToriMem_Free(ToriMem_Scene(), self->asked);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_window = { .step = window_step, .free = window_free };

struct ToriRS_Task*
CreateTask_WorldWindow(
    struct GameCore* core,
    int view)
{
    struct WorldAsk const* const wanted = GameWorld_RequestedMap(core->world, view);
    struct Task_WorldWindow* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_window;
    strcpy(self->task.name, "WorldWindow");
    self->core = core;
    self->view = view;
    self->wanted_at = core->steps;
    self->wanted_us = clock_us(core);
    assert(wanted);
    WorldAsk_Again(&self->ask, wanted);
    WorldAsk_TakeVarps(&self->ask, &wanted->varps);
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
