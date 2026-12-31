/*
 * The world while its map is late: `make -C v4 test-world`. A recording is played to the whole game
 * four times, and what is read of the cache once it is in the game comes at once, 10, 100 and 500
 * cycles late.
 *     No packet waits:   every server tick ends in the same cycle, however late the maps are.
 *     Nothing is lost:   whenever no map is on its way, the world is that of the run in which none
 *                        was late.
 *     A map that is not wanted any more, a boat that sinks before its deck is made, a session or a
 *     program that ends meanwhile: nobody asks for it, and every byte is given back.
 * That this is v3's world is not shown here but by v4/tools/compare.py.
 *
 * V4_RECORDINGS: other files, with ':' between them; one that does not begin with '/' is under
 * $HOME. V4_DUMP_TICK=<T>, V4_DUMP=<path>: what each run has at that tick, to <path>.<cycles late>.
 * It holds what players are called: it stays on this machine.
 */
#include "compare/digest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/platform_x.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "task/asyncio.h"
#include "test/run_frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define RECORDINGS                                                                                 \
    ".rsprox-index-cache/bin/idx4737.bin:.rsprox-index-cache/bin/idx4683.bin:"                     \
    ".rsprox-index-cache/bin/idx4407.bin"

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* ---- late reads ---- */

static struct PlatformX* g_px;
static uint64_t g_cycle;
static uint64_t g_late; /* cycles */
static bool g_in_game;
/* Read already, and not told. Not the map alone: every model and sprite that is wanted meanwhile
 * is late too. */
#define MAX_CYCLES_LATE 16384
static struct
{
    int number;
    uint64_t due;
} g_told_later[MAX_CYCLES_LATE];
static int g_later;
static int g_late_reads;

static void
pump(struct IoQueue* io)
{
    static struct ToriRS_IOItem* asked[MAX_CYCLES_LATE];
    int count = 0;

    for( struct ToriRS_IOItem* item = NULL; (item = IoQueue_NextRequest(io, item)); )
    {
        CHECK(count < MAX_CYCLES_LATE);
        asked[count++] = item;
    }
    PlatformX_PumpIO(g_px, io);
    for( int i = 0; g_late > 0 && g_in_game && i < count; i++ )
    {
        CHECK(g_later < MAX_CYCLES_LATE);
        asked[i]->pending = 1 + g_late_reads++;
        g_told_later[g_later].number = asked[i]->pending;
        g_told_later[g_later++].due = g_cycle + g_late;
    }
}

static IoPump g_pumps = pump;

/* Who asked may have been dropped meanwhile. */
static void
tell_reads(void)
{
    int kept = 0;

    for( int i = 0; i < g_later; i++ )
    {
        struct ToriRS_IOItem* const item = g_told_later[i].due > g_cycle
                                               ? NULL
                                               : IoQueue_FindRequest(g_io, g_told_later[i].number);

        if( g_told_later[i].due > g_cycle )
            g_told_later[kept++] = g_told_later[i];
        else if( item )
            item->pending = IO_DONE;
    }
    g_later = kept;
}

/* ---- what is compared ---- */

enum
{
    /* compare/digest.h's, then more that no digest of v3's says */
    SEE_PLAYERS,
    SEE_PLAYER_TABLE,
    SEE_NPCS,
    SEE_ZONES,
    SEE_SCENE,
    SEE_CHANGES, /* SEE_ZONES, but for a record that nothing stands where nothing stood (v3 counts
                    its angle) */
    SEE_LOCS,    /* every loc that stands there, and its options */
    SEE_BLOCKED, /* every tile */
    SEE_ITEMS,   /* and whose they are */
    SEE_EFFECTS, /* what flies, and the graphics */
    SEE_ACTORS,  /* what each does, and his health */
    SEE_COUNT
};
static char const* const k_names[SEE_COUNT] = { "players", "ptable",  "npcs",  "zones",
                                                "scene",   "changes", "locs",  "blocked",
                                                "items",   "effects", "actors" };

struct Tick
{
    uint64_t cycle; /* in which it ended */
    bool whole;     /* no map was on its way */
    uint64_t seen[SEE_COUNT];
};

static uint64_t
mix(
    uint64_t hash,
    int64_t value)
{
    for( int i = 0; i < 8; i++, value = (int64_t)((uint64_t)value >> 8) )
        hash = (hash ^ (uint64_t)(value & 0xff)) * 0x100000001b3ull;
    return hash;
}

static uint64_t
mix_text(
    uint64_t hash,
    char const* text)
{
    for( ; *text; text++ )
        hash = mix(hash, *text);
    return mix(hash, 0);
}

/* The order in which they came does not count. */
static FILE* g_dump; /* or NULL */
#define SAY(...)                                                                                   \
    do                                                                                             \
    {                                                                                              \
        if( g_dump )                                                                               \
            fprintf(g_dump, __VA_ARGS__);                                                          \
    } while( 0 )

#define EACH(pool, type, it)                                                                       \
    for( int i_ = World_EntityPoolHead(pool); i_ != WORLD_ENTITY_NIL;                              \
         i_ = World_EntityPoolNext(pool, i_) )                                                     \
        for( type const* it = World_EntityPoolGet(pool, i_); it; it = NULL )

static uint64_t
see_changes(struct World const* world)
{
    uint64_t sum = 0;

    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const* const c = &world->loc_changes[i];
        uint64_t h = mix(world->_base_tile_x + c->x, world->_base_tile_z + c->z);

        if( c->old_type == c->new_type &&
            (c->old_type < 0 || (c->old_angle == c->new_angle && c->old_shape == c->new_shape)) )
            continue;
        h = mix(mix(mix(h, c->level), c->layer), c->old_type);
        sum +=
            mix(mix(mix(h, c->new_type), c->new_type < 0 ? 0 : c->new_angle),
                c->new_type < 0 ? 0 : c->new_shape);
    }
    return sum;
}

static uint64_t
see_locs(struct World const* world)
{
    uint64_t sum = 0;

    EACH(&world->entities.scenery, struct WorldEntity_Scenery, loc)
    {
        uint64_t h = mix(
            world->_base_tile_x + loc->grid_position.x, world->_base_tile_z + loc->grid_position.z);

        h = mix(mix(h, loc->grid_position.level), loc->loc_id);
        h = mix(mix(mix(h, loc->shown_loc_id), loc->shape), loc->angle);
        h = mix(mix(mix(h, loc->size_x), loc->size_z), loc->interactive);
        for( int i = 0; i < 5; i++ )
            h = mix_text(h, loc->info->actions[i].name);
        sum += mix(h, 1);
        SAY("stands %d,%d,%d %d as %d shape %d angle %d size %d,%d click %d '%s' '%s'\n",
            world->_base_tile_x + loc->grid_position.x,
            world->_base_tile_z + loc->grid_position.z,
            loc->grid_position.level,
            loc->loc_id,
            loc->shown_loc_id,
            loc->shape,
            loc->angle,
            loc->size_x,
            loc->size_z,
            loc->interactive,
            loc->info->actions[0].name,
            loc->info->actions[1].name);
    }
    return sum;
}

static uint64_t
see_blocked(struct World const* world)
{
    uint64_t h = 1;

    for( int level = 0; level < COLLISION_LEVELS && world->collision_maps[level]; level++ )
        for( int x = 0; x < world->_scene_size; x++ )
            for( int z = 0; z < world->_scene_size; z++ )
                h = mix(h, collision_map_tile(world->collision_maps[level], x, z));
    return h;
}

static uint64_t
see_items(struct World const* world)
{
    uint64_t sum = 0;

    EACH(&world->entities.obj_stack, struct WorldEntity_ObjStack, item)
    {
        uint64_t h =
            mix(world->_base_tile_x + item->grid_position.x,
                world->_base_tile_z + item->grid_position.z);

        h = mix(mix(mix(h, item->grid_position.level), item->obj_id), item->count);
        h = mix(mix(mix(h, item->public_clock), item->despawn_clock), item->enabled_ops);
        sum += mix(mix_text(h, item->name), 1);
        SAY("item %d,%d,%d %d x %d public %d gone %d ops %x\n",
            world->_base_tile_x + item->grid_position.x,
            world->_base_tile_z + item->grid_position.z,
            item->grid_position.level,
            item->obj_id,
            item->count,
            item->public_clock,
            item->despawn_clock,
            item->enabled_ops);
    }
    return sum;
}

static uint64_t
see_effects(struct World const* world)
{
    int const x = world->_base_tile_x * 128;
    int const z = world->_base_tile_z * 128;
    uint64_t sum = 0;

    EACH(&world->entities.projectile, struct WorldEntity_Projectile, p)
    {
        sum +=
            mix(mix(mix(mix(mix(p->spotanim_id, x + p->src_x), z + p->src_z), p->t2 - p->cycle),
                    p->target),
                1);
        SAY("projectile %d from %d,%d lands in %d target %d\n",
            p->spotanim_id,
            x + p->src_x,
            z + p->src_z,
            p->t2 - p->cycle,
            p->target);
    }
    EACH(&world->entities.spotanim, struct WorldEntity_Spotanim, s)
    {
        sum +=
            mix(mix(mix(mix(mix(s->spotanim_id, x + (int)s->draw_position.x),
                            z + (int)s->draw_position.z),
                        s->active_cycle),
                    s->idle_cycles),
                2);
        SAY("graphic %d at %d,%d since %d in %d of %d\n",
            s->spotanim_id,
            x + (int)s->draw_position.x,
            z + (int)s->draw_position.z,
            s->active_cycle,
            s->idle_cycles,
            s->lifetime);
    }
    return sum;
}

static uint64_t
see_actor(
    struct WorldEntityFacet_Animation const* anim,
    struct WorldEntityFacet_Combat const* combat,
    struct WorldEntityFacet_Facing const* facing)
{
    SAY("actor plays %d faces %d bar %d health %d\n",
        anim->primary.anim_id,
        facing->entity_id,
        combat->healthbar_type,
        combat->health);
    return mix(
        mix(mix(anim->primary.anim_id, facing->entity_id), combat->healthbar_type), combat->health);
}

static uint64_t
see_actors(struct World const* world)
{
    uint64_t sum = 0;

    EACH(&world->entities.player, struct WorldEntity_Player, p)
    {
        SAY("player %d: ", p->server_pid);
        sum +=
            mix(mix(see_actor(&p->animation, &p->combat, &p->facing), p->server_pid),
                p->view_placement.home_view);
    }
    EACH(&world->entities.npc, struct WorldEntity_NPC, n)
    {
        SAY("npc %d (%d): ", n->server_slot, n->npc_id);
        sum +=
            mix(mix(see_actor(&n->animation, &n->combat, &n->facing), n->server_slot),
                n->view_placement.home_view);
    }
    return sum;
}

static bool
is_whole(struct GameWorld const* w)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(&w->views, view) && GameWorld_GetRequestedMap(w, view) )
            return false;
    return true;
}

static struct Tick
see(struct GameCore* core)
{
    struct GameWorld const* const w = core->world;
    struct Digest digest = { 0 };
    struct Tick t = { .cycle = core->step_count, .whole = is_whole(w) };

    if( !t.whole )
        return t;
    GameCore_DigestWorld(core, &digest, g_dump);
    for( int i = SEE_PLAYERS; i <= SEE_SCENE; i++ )
        t.seen[i] = digest.v[DIGEST_PLAYERS + i];
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct World const* const world =
            WorldviewRegistry_IsLive(&w->views, view) ? w->views.views[view].world : NULL;

        if( !world )
            continue;
        t.seen[SEE_CHANGES] += see_changes(world);
        t.seen[SEE_LOCS] += see_locs(world);
        t.seen[SEE_BLOCKED] += see_blocked(world);
        t.seen[SEE_ITEMS] += see_items(world);
        t.seen[SEE_EFFECTS] += see_effects(world);
    }
    t.seen[SEE_ACTORS] = see_actors(w->root);
    return t;
}

static int
count_look(
    struct EntityModels const* looks,
    int entity)
{
    return entity > 0 && EntityModels_FindModel(looks, entity) ? 1 : 0;
}

static int
count_worn(
    struct EntityModels const* looks,
    struct WorldEntityFacet_EntitySpotanims const* worn)
{
    int count = 0;

    for( int i = 0; i < worn->count; i++ )
        count += count_look(looks, worn->items[i].element_id);
    return count;
}

/* Every look is that of someone who is there. */
static void
check_looks(struct GameWorld const* w)
{
    struct EntityModels const* const looks = &w->entity_models;
    int count = 0;

#define COUNT(pool, type) EACH(pool, type, it) count += count_look(looks, it->element_id);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct World_EntityList const* all;

        if( !WorldviewRegistry_IsLive(&w->views, view) )
            continue;
        all = &w->views.views[view].world->entities;
        COUNT(&all->player, struct WorldEntity_Player)
        COUNT(&all->npc, struct WorldEntity_NPC)
        COUNT(&all->scenery, struct WorldEntity_Scenery)
        COUNT(&all->obj_stack, struct WorldEntity_ObjStack)
        COUNT(&all->projectile, struct WorldEntity_Projectile)
        COUNT(&all->spotanim, struct WorldEntity_Spotanim)
        EACH(&all->player, struct WorldEntity_Player, p) count += count_worn(looks, &p->spotanims);
        EACH(&all->npc, struct WorldEntity_NPC, n) count += count_worn(looks, &n->spotanims);
    }
#undef COUNT
    if( looks->used != count )
        printf("world: %d looks, and %d who have one\n", looks->used, count);
    CHECK(looks->used == count);
}

/* ---- a run ---- */

struct Run
{
    struct Tick* ticks; /* ticks[1 ..] */
    int count;
    int cap;
    int kept_most;
    int late_reads;
    bool sank;       /* a boat, before it had its deck */
    int unwanted;    /* maps for which there was no use any more before they were made */
    uint64_t waited; /* cycles in which a map was on its way */
};

static void
run_free(struct Run* run)
{
    free(run->ticks);
    memset(run, 0, sizeof(*run));
}

static FILE*
dump_of(int tick)
{
    char path[1024];

    if( !getenv("V4_DUMP") || !getenv("V4_DUMP_TICK") || atoi(getenv("V4_DUMP_TICK")) != tick )
        return NULL;
    snprintf(path, sizeof(path), "%s.%llu", getenv("V4_DUMP"), (unsigned long long)g_late);
    return fopen(path, "w");
}

/* Counts the maps that are not wanted any more; `was`: those of the last cycle, by their numbers.
 * 0: none. */
static int
count_unwanted(
    struct GameCore const* core,
    uint64_t was[WORLDVIEW_MAX])
{
    int count = 0;

    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        /* One that has ended has none: so has a boat that has sunk, and then nothing is wanted. */
        uint64_t const now =
            core->map_tasks[view] ? core->map_loading.views[view].request_number + 1 : 0;

        count += was[view] && now && was[view] != now;
        was[view] = now;
    }
    return count;
}

/* A boat whose deck is on its way? */
static bool
deck_is_late(struct GameCore const* core)
{
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(&core->world->views, view) &&
            GameWorld_GetRequestedMap(core->world, view) )
            return true;
    return false;
}

/* Out of the world, as when the link is lost: what was on its way must find that out. What Session
 * has read already still comes (a real one forgets it), but no new map. */
static void
leave(
    struct GameCore* core,
    uint64_t now)
{
    GameCore_ResetWorld(core);
    /* Longer while sprites and models come, that may ask for more when they are read. */
    for( uint64_t i = 0; i < g_late + 100 || (g_later > 0 && i < 100 * (g_late + 100));
         i++, now += 20000 )
    {
        g_cycle = core->step_count;
        tell_reads();
        run_frame(core, now, now + 20000);
        CHECK(!GameWorld_HasMap(core->world, WORLDVIEW_ROOT));
        CHECK(!GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT));
    }
    CHECK(g_later == 0);
    CHECK(core->world->entity_models.used == 0);
}

enum Ending
{
    ENDS_WITH_THE_RECORDING,
    LEAVES_AT_A_LATE_MAP,
    SINKS_AT_A_LATE_DECK,
    QUITS_AT_A_LATE_MAP
};

static struct Run
play(
    char const* path,
    uint64_t late,
    enum Ending ending)
{
    char* argv[] = { "world",     "--manifest", MANIFEST, "--replay",
                     (char*)path, "--renderer", "null",   "--digest" };
    static struct PlatformConfig config;
    struct Run run = { 0 };
    struct PlatformX* px;
    struct GameCore* core;
    struct GameHost host;
    uint64_t was[WORLDVIEW_MAX] = { 0 };
    uint64_t began = 0;
    intptr_t bytes = ToriMem_Scene()->live_bytes;

    CHECK(PlatformConfig_ReadCommandLine(&config, (int)(sizeof(argv) / sizeof(argv[0])), argv));
    px = PlatformX_Open(&config);
    CHECK(px);
    g_px = px;
    host = (struct GameHost){ .now_us = PlatformX_GetHost(px)->now_us,
                              .user = PlatformX_GetHost(px)->user,
                              .v3_io = PlatformX_GetHost(px)->v3_io };
    g_late = late;
    g_later = 0;
    g_late_reads = 0;
    g_in_game = false;
    core = GameCore_New(&config.game, &host);
    while( PlatformX_IsRunning(px) )
    {
        began = PlatformX_CollectInput(
            px, GameCore_CommandBus(core), GameCore_GetNetwork(core), GameCore_GetCycle(core));
        g_cycle = core->step_count;
        g_in_game = Session_IsInGame(core->session);
        tell_reads();
        run_step(core, began, began + 20000);
        /* All that came in this cycle is done in it. */
        CHECK(Strand_CountTasks(core->main_strand) == 0);
        if( GameCore_ServerTickCount(core) > run.count )
        {
            if( ++run.count >= run.cap )
            {
                run.cap = run.cap ? run.cap * 2 : 4096;
                run.ticks = realloc(run.ticks, (size_t)run.cap * sizeof(*run.ticks));
                CHECK(run.ticks);
            }
            CHECK(run.count == GameCore_ServerTickCount(core));
            g_dump = dump_of(run.count);
            run.ticks[run.count] = see(core);
            if( g_dump )
                fclose(g_dump);
            check_looks(core->world);
        }
        run.waited += !is_whole(core->world);
        run.kept_most = core->map_loading.packet_count > run.kept_most
                            ? core->map_loading.packet_count
                            : run.kept_most;
        run.unwanted += count_unwanted(core, was);
        end_frame(core, began + 20000);
        if( g_later > 0 && (ending == SINKS_AT_A_LATE_DECK
                                ? deck_is_late(core)
                                : ending != ENDS_WITH_THE_RECORDING &&
                                      GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT)) )
            break;
    }
    run.late_reads = g_late_reads;
    if( ending == SINKS_AT_A_LATE_DECK && deck_is_late(core) )
    {
        WorldviewRegistry_ResetActive(&core->world->views);
        GameCore_ClearEntities(core);
        CHECK(!deck_is_late(core));
        run.sank = true;
    }
    if( ending == LEAVES_AT_A_LATE_MAP || run.sank )
        leave(core, began + 20000);
    free_game(core);
    PlatformX_Close(px);
    PlatformConfig_Free(&config);
    if( ToriMem_Scene()->live_bytes != bytes )
        printf(
            "world: %ld bytes are not given back\n", (long)(ToriMem_Scene()->live_bytes - bytes));
    CHECK(ToriMem_Scene()->live_bytes == bytes);
    CHECK(run.count > 0 || ending != ENDS_WITH_THE_RECORDING);
    return run;
}

/* False: they differ, and it said where. */
static bool
same(
    struct Run const* on_time,
    struct Run const* late,
    uint64_t by)
{
    int compared = 0;
    int first[SEE_COUNT] = { 0 };
    int differ[SEE_COUNT] = { 0 };
    bool equal = true;

    CHECK(late->count == on_time->count);
    for( int tick = 1; tick <= late->count; tick++ )
    {
        /* No packet has waited. */
        CHECK(late->ticks[tick].cycle == on_time->ticks[tick].cycle);
        CHECK(on_time->ticks[tick].whole);
        if( !late->ticks[tick].whole )
            continue;
        compared++;
        for( int i = 0; i < SEE_COUNT; i++ )
            if( late->ticks[tick].seen[i] != on_time->ticks[tick].seen[i] )
            {
                first[i] = differ[i] ? first[i] : tick;
                differ[i]++;
            }
    }
    printf(
        "world: %4llu cycles late: %d ticks, %d of them with every map in, %llu cycles without, %d "
        "reads, %d maps "
        "not wanted any more, at most %d packets kept:",
        (unsigned long long)by,
        late->count,
        compared,
        (unsigned long long)late->waited,
        late->late_reads,
        late->unwanted,
        late->kept_most);
    for( int i = 0; i < SEE_COUNT; i++ )
        if( differ[i] )
        {
            printf(" %s differs in %d ticks, first in %d;", k_names[i], differ[i], first[i]);
            equal &= i == SEE_ZONES && !differ[SEE_CHANGES];
        }
    printf(equal ? " the same\n" : "\n");
    return equal;
}

static bool
test_recording(char const* path)
{
    static int const lates[] = { 10, 100, 500 };
    struct Run on_time;
    bool equal = true;

    printf("world: %s\n", strrchr(path, '/') + 1);
    on_time = play(path, 0, ENDS_WITH_THE_RECORDING);
    for( int i = 0; i < 3; i++ )
    {
        struct Run late = play(path, (uint64_t)lates[i], ENDS_WITH_THE_RECORDING);

        CHECK(late.late_reads > 0);
        CHECK(late.waited > 0);
        equal &= same(&on_time, &late, (uint64_t)lates[i]);
        run_free(&late);
        late = play(path, (uint64_t)lates[i], LEAVES_AT_A_LATE_MAP);
        run_free(&late);
        late = play(path, (uint64_t)lates[i], SINKS_AT_A_LATE_DECK);
        printf(late.sank ? "world: and a boat sank before it had its deck\n" : "");
        run_free(&late);
        late = play(path, (uint64_t)lates[i], QUITS_AT_A_LATE_MAP);
        run_free(&late);
    }
    run_free(&on_time);
    return equal;
}

int
main(void)
{
    char const* list = getenv("V4_RECORDINGS") ? getenv("V4_RECORDINGS") : RECORDINGS;
    char path[1024];
    bool equal = true;

    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    while( list[0] )
    {
        int const length = (int)strcspn(list, ":");

        snprintf(path, sizeof(path), "%s/%.*s", list[0] == '/' ? "" : getenv("HOME"), length, list);
        equal &= test_recording(path);
        list += length + (list[length] == ':');
    }
    CHECK(equal);
    printf("world: PASS\n");
    return 0;
}
