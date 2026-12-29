/*
 * The world stream's rules (worldstream.h), each a test, over a client in small that
 * checks every command (fake_client.h). Links with the module and libc.
 *
 * WHERE. Real places only (stream_areas.h): their windows, how much there is of each zone
 * and what the client said is the same from one to the next were taken from the client by
 * tools/worldstream_areas.py. Nothing here makes up a size, a count or a place.
 *
 * WHEN. The order things finish in is what varies, from seeds counted up from 1, and only
 * by what the client can do. Each such event names the client's code for it (EVENTS).
 *
 *   worldstream_test [seeds] [processes]
 */
#define FAKE_SIDE 32
#include "worldstream/test/fake_client.h"
#include "worldstream/test/stream_areas.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#define PERIOD_US 16667u
#define PLACES ((int)(sizeof(k_places) / sizeof(k_places[0])))
#define STEPS ((int)(sizeof(k_steps) / sizeof(k_steps[0])))

/* In the order of k_places; test_the_places holds them to their names. */
enum
{
    LUMBRIDGE,
    SQUARE,
    GATE,
    PALACE,
    DESERT,
    CORNER,
    RAID,
    SHORE,
    DECK,
    HARBOUR,
    EDITOR
};

static long long checks;
static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        checks++;                                                                                  \
        if( !(cond) )                                                                              \
        {                                                                                          \
            failures++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

struct Rig
{
    struct FakeClient client;
    struct Ledger ledger;
    double now_us;
    double slow;
    uint64_t rng;
    /* The renderer has no room for its next buffer: the command is done again before any
     * other (stream_run). */
    bool refuses;
    bool retries;
    struct WorldStreamCommand retry;
    /* From a window that is wanted to its commit (AppWorldStream::rebuild). */
    bool rebuilding;
    /* What the game changed is still to be told (stream_changes). */
    bool doors;
    /* Of each zone, by its slot: the game changed it, and how often it failed. */
    bool door[FAKE_ZONES];
    uint8_t tries[FAKE_ZONES];
};

static struct Rig g_rig;

static uint64_t
rig_clock(void* ud)
{
    return (uint64_t)((struct Rig*)ud)->now_us;
}

static uint32_t
rnd(struct Rig* rig,
    uint32_t below)
{
    rig->rng ^= rig->rng << 13;
    rig->rng ^= rig->rng >> 7;
    rig->rng ^= rig->rng << 17;
    return (uint32_t)((rig->rng >> 20) % below);
}

/* ---- the places ------------------------------------------------------------------ */

static struct StreamStep const*
step_of(
    int from,
    int to)
{
    for( int i = 0; i < STEPS; i++ )
        if( k_steps[i].from == from && k_steps[i].to == to )
            return &k_steps[i];
    return NULL;
}

static bool
places_meet(
    int a,
    int b)
{
    struct WorldStreamWindow const* const v = &k_places[a].window;
    struct WorldStreamWindow const* const w = &k_places[b].window;

    return v->base_x < w->base_x + w->side && w->base_x < v->base_x + v->side &&
           v->base_z < w->base_z + w->side && w->base_z < v->base_z + v->side;
}

/* What the client says of it is known: they do not meet, or it went that way. */
static bool
may_step(
    int from,
    int to)
{
    return from < 0 || !places_meet(from, to) || step_of(from, to);
}

/* The editor's edit makes the zones it touches another map's (world_patch.h): `map` is how
 * many edits there were. Elsewhere a zone is what it was. */
static uint32_t
area_map_at(
    uint32_t map,
    int32_t x,
    int32_t z)
{
    struct StreamStep const* const edit = step_of(EDITOR, EDITOR);
    int const place = fake_place(&k_places[EDITOR].window, x, z);

    return fake_map_at(map > 0 && place >= 0 && edit->same[place] == '0' ? map : 0, x, z);
}

/* stream_module_open (src/app/app_world_stream.c), of the two clients there are: one with
 * room for 8 MB ahead (world_ahead_mb=8, every revconfig's), and one with none (0), which
 * is alone. It bakes exactly where it sends, and frees at once. */
static struct WorldStreamLimits
limits_of(
    int place,
    bool alone,
    bool sends)
{
    int const side = k_places[place].window.side;

    return (struct WorldStreamLimits){
        .side_max = place == EDITOR ? 32 : side,
        .ahead_bytes = alone ? 0 : 8u << 20,
        .alone = alone,
        .zone_bytes_guess = 64u << 10,
        .free_after_frames = 0,
        .sends = sends,
        .bakes = sends,
    };
}

static struct Rig*
rig_open(
    struct WorldStreamLimits limits,
    bool counted)
{
    struct Rig* rig = &g_rig;
    memset(rig, 0, sizeof(*rig));
    fake_open(&rig->client, limits);
    rig->client.map_at = area_map_at;
    rig->client.want_tag = -1;
    rig->now_us = 1000000;
    rig->slow = 1;
    rig->rng = 88172645463325252ull;
    Ledger_Init(&rig->ledger, rig_clock, rig);
    rig->ledger.gpu_bytes_per_ms = 960000;
    for( int k = LEDGER_FIRST_LATE; k < LEDGER_KIND_COUNT; k++ )
        rig->ledger.kind[k].late = true;
    Ledger_SetCounted(&rig->ledger, counted);
    return rig;
}

static void
rig_close(struct Rig* rig)
{
    checks += rig->client.checks;
    failures += rig->client.failures;
    fake_close(&rig->client);
}

/* The place in use, or -1. */
static int
rig_place(struct Rig const* rig)
{
    return rig->client.now < 0 ? -1 : rig->client.region[rig->client.now].tag;
}

static struct StreamAreaZone const*
rig_zone(
    struct Rig* rig,
    struct FakeZone const* zone)
{
    return &k_area_zones[k_places[fake_region(&rig->client, zone->region)->tag].zones + zone->place];
}

/* ---- the client's hands ---------------------------------------------------------- */

/* stream_zone_made: a KB is a unit. */
static void
rig_zone_made(
    struct Rig* rig,
    struct FakeZone* zone)
{
    struct StreamAreaZone const* const area = rig_zone(rig, zone);

    zone->bytes = area->bytes;
    zone->parts = area->parts;
    memcpy(zone->part, &k_area_parts[area->part], area->parts * sizeof(zone->part[0]));
    fake_zone_made(&rig->client, zone, (area->bytes + 1023u) / 1024u);
}

/* region_made (src/app/app_world_region.c). */
static void
rig_region_made(
    struct Rig* rig,
    struct FakeRegion* region)
{
    static uint8_t same[FAKE_PLACES];
    struct FakeClient* const c = &rig->client;
    struct StreamPlace const* const place = &k_places[region->tag];
    int const from = rig_place(rig);
    struct StreamStep const* const step = from < 0 ? NULL : step_of(from, region->tag);

    memset(same, 0, sizeof(same));
    for( int i = 0; step && i < place->window.side * place->window.side; i++ )
    {
        int32_t const x = place->window.base_x + i % place->window.side;
        int32_t const z = place->window.base_z + i / place->window.side;
        WorldStreamId const coming = WorldStream_Coming(c->ws, x, z);
        WorldStreamId const id = coming ? coming : WorldStream_Shown(c->ws, x, z);

        /* Nor what the game changed, told or not (app_world_stream_same). */
        same[i] = step->same[i] == '1' &&
                  !(id && (rig->door[WorldStream_Slot(id)] || fake_zone(c, id)->changed));
    }
    fake_region_made_as(c, region, step ? step->units : place->units, same);
}

static double
cost_us(struct WorldStreamCommand const* cmd)
{
    switch( cmd->type )
    {
    case WORLD_STREAM_LAND:
        return 5.0 * cmd->amount;
    case WORLD_STREAM_BAKE:
        return 0.009 * cmd->amount;
    case WORLD_STREAM_SEND:
        return 0.5 * cmd->amount;
    case WORLD_STREAM_LAND_REGION:
    case WORLD_STREAM_FREE_REGION:
        return 0.3 * cmd->amount;
    case WORLD_STREAM_PACKETS:
        return 30.0 * cmd->amount;
    case WORLD_STREAM_FREE:
        return 1.0 * cmd->amount;
    case WORLD_STREAM_SHOW:
        return 0.5 * cmd->amount;
    /* Next to no work (stream_start): so one is begun where no more of a region fits. */
    case WORLD_STREAM_MAKE:
    case WORLD_STREAM_MAKE_REGION:
    case WORLD_STREAM_CANCEL:
        return 2.0;
    default:
        return 20.0;
    }
}

/* stream_perform. False: the renderer cannot yet. */
static bool
rig_perform(
    struct Rig* rig,
    struct WorldStreamCommand const* cmd)
{
    struct FakeClient* const c = &rig->client;

    if( (cmd->type == WORLD_STREAM_BUFFER || cmd->type == WORLD_STREAM_SEND) && rig->refuses )
    {
        rig->refuses = false;
        return false;
    }
    rig->now_us += cost_us(cmd) * rig->slow;
    if( cmd->type == WORLD_STREAM_MAKE )
        rig->door[WorldStream_Slot(cmd->id)] = false;
    fake_perform(c, cmd);
    if( cmd->type == WORLD_STREAM_COMMIT )
    {
        rig->rebuilding = false;
        rig->doors = true;
    }
    /* It has no element: there is nothing to make (stream_make). */
    if( cmd->type == WORLD_STREAM_MAKE && rig_zone(rig, fake_zone(c, cmd->id))->bytes == 0 )
        rig_zone_made(rig, fake_zone(c, cmd->id));
    /* stream_land, but of a list of squares. */
    if( cmd->type == WORLD_STREAM_LAND && cmd->last )
    {
        struct FakeZone const* const zone = fake_zone(c, cmd->id);
        if( fake_region(c, zone->region)->tag != EDITOR && rig_zone(rig, zone)->lacks )
            fake_changed(c, zone->x, zone->z);
    }
    /* Written is there (stream_send). */
    if( cmd->type == WORLD_STREAM_SEND )
        fake_part_up(c, fake_zone(c, cmd->id));
    return true;
}

/* stream_changes: not between a window that is wanted and its commit. */
static void
rig_tell_doors(struct Rig* rig)
{
    struct FakeClient* const c = &rig->client;
    struct WorldStreamWindow const* const w = c->now < 0 ? NULL : &c->region[c->now].window;

    if( !w || rig->rebuilding || !rig->doors )
        return;
    for( int i = 0; i < w->side * w->side; i++ )
    {
        int32_t const x = w->base_x + i % w->side;
        int32_t const z = w->base_z + i / w->side;
        WorldStreamId const id = WorldStream_Shown(c->ws, x, z);
        if( id && rig->door[WorldStream_Slot(id)] )
            fake_changed(c, x, z);
    }
    rig->doors = false;
}

/* stream_run: how many. */
static int
rig_run(
    struct Rig* rig,
    struct Ledger* ledger)
{
    struct WorldStreamCommand cmd;
    int n = 0;

    if( rig->retries && !rig_perform(rig, &rig->retry) )
        return 0;
    rig->retries = false;
    while( WorldStream_Next(rig->client.ws, ledger, &cmd) )
    {
        n++;
        if( rig_perform(rig, &cmd) )
            continue;
        rig->retry = cmd;
        rig->retries = true;
        break;
    }
    Ledger_Done(ledger);
    return n;
}

/* stream_step, once a picture is out after `own_us` of the frame's own work. */
static int
rig_frame(
    struct Rig* rig,
    double own_us)
{
    struct FakeClient* const c = &rig->client;
    double const begin = rig->now_us;
    int n;

    c->frame++;
    Ledger_Open(&rig->ledger, (uint64_t)begin, PERIOD_US);
    rig->now_us += own_us;
    Ledger_Drawn(&rig->ledger, (uint64_t)begin + PERIOD_US);
    rig_tell_doors(rig);
    WorldStream_Frame(c->ws);
    fake_cut(c);
    n = rig_run(rig, &rig->ledger);
    fake_check_shown(c);
    if( rig->now_us < begin + PERIOD_US )
        rig->now_us = begin + PERIOD_US;
    return n;
}

static uint64_t
no_clock(void* ud)
{
    (void)ud;
    return 0;
}

/* A ledger that grants all, but what is to be let go if `keep`. */
static struct Ledger
ledger_of_all(bool keep)
{
    struct Ledger all;
    Ledger_Init(&all, no_clock, NULL);
    Ledger_SetCounted(&all, true);
    if( keep )
    {
        all.kind[LEDGER_REGION_FREE].counted_amount = 0;
        all.kind[LEDGER_FREE].counted_amount = 0;
    }
    Ledger_Open(&all, 0, 1000);
    return all;
}

/* The windows' makers alone, or the zones' as well: all are done. */
static bool
rig_makers(
    struct Rig* rig,
    bool zones)
{
    struct FakeClient* const c = &rig->client;
    bool any = false;

    for( int i = 0; i < FAKE_REGIONS; i++ )
        if( c->region[i].id && c->region[i].making )
        {
            rig_region_made(rig, &c->region[i]);
            any = true;
        }
    for( int i = 0; zones && i < c->slots; i++ )
        if( c->zone[i].id && c->zone[i].making )
        {
            rig_zone_made(rig, &c->zone[i]);
            any = true;
        }
    return any;
}

/* stream_go_on: all that can be done now, as a client that does not slice does it inside
 * the frame, and an edit (App_WorldStreamFinish). */
static void
rig_go_on(
    struct Rig* rig,
    bool keep)
{
    bool more = true;

    for( int i = 0; more && i < 5000; i++ )
    {
        struct Ledger all = ledger_of_all(keep);
        rig->client.frame++;
        rig_tell_doors(rig);
        WorldStream_Frame(rig->client.ws);
        fake_cut(&rig->client);
        more = rig_run(rig, &all) > 0;
        more |= rig_makers(rig, true);
        fake_check_shown(&rig->client);
    }
    CHECK(!more, "it ends");
}

/* Frames until nothing is left to do. How many. */
static int
rig_settle(struct Rig* rig)
{
    int frames = 0;
    while( (!WorldStream_Idle(rig->client.ws) || rig->retries || rig->doors) && frames < 5000 )
    {
        (void)rig_frame(rig, 1000);
        (void)rig_makers(rig, true);
        frames++;
    }
    CHECK(frames < 5000, "it ends");
    return frames;
}

/* App_WorldStreamLeave, and stream_drain: what is being made is let go. */
static void
rig_leave(struct Rig* rig)
{
    struct FakeClient* const c = &rig->client;
    struct Ledger all = ledger_of_all(false);
    int n;

    WorldStream_Leave(c->ws);
    rig->refuses = false;
    rig->retries = false;
    for( int i = 0; i < FAKE_PLACES; i++ )
        if( c->now >= 0 && c->shown[i] )
        {
            struct FakeZone* const zone = fake_zone(c, c->shown[i]);
            fake_drawn_by_gpu(c, zone->id, false);
            zone->shown = false;
            zone->shown_until = c->frame;
            c->shown[i] = 0;
        }
    if( c->now >= 0 )
        c->region[c->now].used = false;
    c->now = -1;
    do
    {
        c->frame++;
        WorldStream_Frame(c->ws);
        n = rig_run(rig, &all);
    } while( n > 0 );
    CHECK(WorldStream_Idle(c->ws), "all is let go at once");
    fake_check_nothing_left(c);
}

/* app_world_stream_want, with the packets that come for the window behind it
 * (App_WorldHeldAdd: one more is held, each time). `edits`: how many there were. */
static void
rig_want(
    struct Rig* rig,
    int place,
    uint32_t edits)
{
    struct FakeClient* const c = &rig->client;
    int const from = rig_place(rig);
    struct StreamStep const* const step = from < 0 ? NULL : step_of(from, place);
    uint32_t const held = step ? step->held : k_places[place].held;
    struct WorldStreamWindow const window = k_places[place].window;

    assert(may_step(from, place));
    c->want_tag = place;
    rig->rebuilding = true;
    fake_want(c, window, edits);
    /* The player is where the window's middle is, the arrival, and looks north. */
    WorldStream_PlayerAt(c->ws, window.base_x + window.side / 2, window.base_z + window.side / 2);
    WorldStream_Facing(c->ws, 0, 1);
    for( uint32_t i = 0; i < held; i++ )
        WorldStream_Held(c->ws, ++c->held);
}

/* stream_start: the region is begun before the picture, with what is let go for it. */
static void
rig_start(struct Rig* rig)
{
    struct WorldStreamCommand cmd = { .type = WORLD_STREAM_COMMAND_COUNT };
    struct Ledger starts;

    if( rig->retries )
        return;
    Ledger_Init(&starts, no_clock, NULL);
    Ledger_SetCounted(&starts, true);
    for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
        starts.kind[k].counted_amount = k == LEDGER_START ? LEDGER_NO_LIMIT : 0u;
    Ledger_Open(&starts, 0, 1000);
    WorldStream_Frame(rig->client.ws);
    while( cmd.type != WORLD_STREAM_MAKE_REGION && WorldStream_Next(rig->client.ws, &starts, &cmd) )
        (void)rig_perform(rig, &cmd);
}

/* App_WorldJobSupersede: a REBUILD while another is under way; what is held stays. */
static void
rig_supersede(struct Rig* rig)
{
    struct FakeClient* const c = &rig->client;

    WorldStream_Unwant(c->ws);
    c->want_id = c->now < 0 ? 0 : c->region[c->now].id;
    rig->rebuilding = false;
}

/* A door is opened where the player stands. */
static void
rig_door(struct Rig* rig)
{
    struct FakeClient* const c = &rig->client;
    int const place = rig_place(rig);
    struct WorldStreamWindow const* const w = place < 0 ? NULL : &k_places[place].window;
    WorldStreamId const id =
        w ? WorldStream_Shown(c->ws, w->base_x + w->side / 2, w->base_z + w->side / 2) : 0;

    if( !id )
        return;
    rig->door[WorldStream_Slot(id)] = true;
    rig->doors = true;
}

static void
want_and_settle(
    struct Rig* rig,
    int place)
{
    memset(rig->client.commands, 0, sizeof(rig->client.commands));
    rig_want(rig, place, 0);
    (void)rig_settle(rig);
    CHECK(WorldStream_Whole(rig->client.ws), "%s is whole", k_places[place].name);
    CHECK(WorldStream_Near(rig->client.ws), "and near");
    fake_check_whole(&rig->client);
}

/* ---- 0: the table ------------------------------------------------------------------ */

static void
test_the_places(void)
{
    char const* const names[] = { "Lumbridge", "Varrock's square", "Varrock's east gate",
        "Varrock's palace", "the Kharidian Desert", "Varlamore's south-west corner",
        "the Chambers of Xeric", "the Pandemonium's shore", "a skiff's deck",
        "the Pandemonium's harbour", "Lumbridge in the map editor" };

    CHECK(PLACES == (int)(sizeof(names) / sizeof(names[0])), "%d places", PLACES);
    for( int i = 0; i < PLACES; i++ )
        CHECK(strcmp(k_places[i].name, names[i]) == 0, "place %d is %s", i, k_places[i].name);
    CHECK(k_places[DECK].deck && !k_places[HARBOUR].deck, "one is a deck");
    for( int i = 0; i < STEPS; i++ )
    {
        int const side = k_places[k_steps[i].to].window.side;
        CHECK(strlen(k_steps[i].same) == (size_t)(side * side), "step %d says it of each zone", i);
        CHECK(k_steps[i].edit == (k_steps[i].from == k_steps[i].to), "one that stays is an edit");
    }
}

/* ---- 1, 3: bounded units ------------------------------------------------------------ */

/* Does `what` abort? */
static bool
aborts(void (*what)(void))
{
    int status = 0;
    pid_t pid;
    fflush(stdout);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        signal(SIGABRT, SIG_DFL);
        (void)freopen("/dev/null", "w", stderr);
        what();
        _exit(0);
    }
    (void)waitpid(pid, &status, 0);
    return WIFSIGNALED(status) || (WIFEXITED(status) && WEXITSTATUS(status) != 0);
}

/* To the point where a maker has a zone to deliver. */
static struct FakeZone*
first_maker(struct Rig* rig)
{
    rig_want(rig, LUMBRIDGE, 0);
    for( int i = 0; i < 100; i++ )
    {
        (void)rig_frame(rig, 1000);
        for( int z = 0; z < rig->client.slots; z++ )
            if( rig->client.zone[z].making )
                return &rig->client.zone[z];
        (void)rig_makers(rig, false);
    }
    return NULL;
}

/* The module's own limit, which no place comes near. */
static void
report_a_part(
    uint32_t bytes,
    uint32_t vertices)
{
    struct Rig* rig = rig_open(limits_of(LUMBRIDGE, false, true), false);
    struct FakeZone* zone = first_maker(rig);
    assert(zone);
    zone->parts = 1;
    zone->part[0] = (struct WorldStreamPart){ bytes, vertices };
    fake_zone_made(&rig->client, zone, 0);
    fake_cut(&rig->client);
}

static void
a_part_at_the_limit(void)
{
    /* One model of the most vertices there can be, in a vertex of 32 bytes. */
    report_a_part(32 * WORLD_STREAM_PART_VERTICES, WORLD_STREAM_PART_VERTICES);
}

static void
parts_said_twice(void)
{
    report_a_part(1000, 10);
    for( int z = 0; z < g_rig.client.slots; z++ )
        if( g_rig.client.zone[z].cut )
            WorldStream_PartsHeld(g_rig.client.ws, g_rig.client.zone[z].id);
}

static void
too_many_vertices(void)
{
    report_a_part(1000, WORLD_STREAM_PART_VERTICES + 1);
}

static void
a_part_up_twice(void)
{
    struct Rig* rig = rig_open(limits_of(LUMBRIDGE, false, true), false);
    WorldStreamId const id = first_maker(rig)->id;
    WorldStream_PartUp(rig->client.ws, id, 0);
}

static void
test_units_are_bounded(void)
{
    CHECK(!aborts(a_part_at_the_limit), "the largest part is taken");
    CHECK(aborts(too_many_vertices), "one of more vertices trips an assert");
    CHECK(aborts(parts_said_twice), "so do parts said twice");
    CHECK(aborts(a_part_up_twice), "and a part up that was not sent");
}

static void
test_every_place_comes_whole(void)
{
    for( int place = 0; place < PLACES; place++ )
        for( int alone = 0; alone < 2; alone++ )
            for( int sends = 0; sends < (k_places[place].deck ? 1 : 2); sends++ )
            {
                struct Rig* rig = rig_open(limits_of(place, alone, sends), false);
                struct FakeClient* const c = &rig->client;
                int const side = k_places[place].window.side;
                uint32_t const held = k_places[place].held;

                want_and_settle(rig, place);
                CHECK(c->commands[WORLD_STREAM_COMMIT] == 1, "one commit");
                CHECK(c->largest[WORLD_STREAM_COMMIT] == 1, "of one unit, whatever the window");
                CHECK(c->commands[WORLD_STREAM_MAKE] == side * side, "all of it is made");
                CHECK(c->commands[WORLD_STREAM_PACKETS] * (int)WORLD_STREAM_PACKETS_MOST >= (int)held,
                    "the packets are their own");
                CHECK(c->held == 0 && WorldStream_Walkable(c->ws), "all of them run");
                rig_leave(rig);
                rig_close(rig);
            }
}

/* ---- 2, 4: a frame's time ------------------------------------------------------------- */

static void
test_a_frame_is_filled_and_not_over(void)
{
    double const own[] = { 1000, 6000, 12000, 3000, 9000 };
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    int over = 0;
    int frames = 0;

    rig->slow = 4;
    rig_want(rig, SQUARE, 0);
    while( !WorldStream_Whole(rig->client.ws) && frames < 5000 )
    {
        double const begin = rig->now_us;
        (void)rig_frame(rig, own[frames % 5]);
        over += rig->now_us > begin + PERIOD_US;
        (void)rig_makers(rig, true);
        frames++;
    }
    CHECK(over == 0, "%d of %d frames are over", over, frames);
    CHECK(frames < 400, "and it gets on: %d frames", frames);
    rig_leave(rig);
    rig_close(rig);
}

/* What made the last window is let go after it is whole (stream_tidy): one unit of some
 * hundred microseconds. The region left next is thousands of units of next to none, and
 * frames of light work take it without force. */
static void
test_a_left_region_goes_by_its_own_cost(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    struct LedgerKind const* const freed = &rig->ledger.kind[LEDGER_REGION_FREE];

    want_and_settle(rig, SQUARE);
    for( int i = 0; i < 4; i++ )
    {
        Ledger_Open(&rig->ledger, (uint64_t)rig->now_us, PERIOD_US);
        Ledger_Drawn(&rig->ledger, (uint64_t)rig->now_us + PERIOD_US);
        CHECK(Ledger_Ask(&rig->ledger, LEDGER_MAKER_FREE, 1, 0), "there is room for the maker");
        rig->now_us += 300;
        Ledger_Done(&rig->ledger);
        rig->now_us += PERIOD_US;
        want_and_settle(rig, i % 2 ? SQUARE : DESERT);
        CHECK(rig->client.largest[WORLD_STREAM_FREE_REGION] == WORLD_STREAM_REGION_UNITS, "in large parts");
        CHECK(freed->units > 0 && freed->forced == 0, "%u parts, %u of them forced", freed->units, freed->forced);
    }
    rig_leave(rig);
    rig_close(rig);
}

/* No frame has room, the machine is eight times slower: the world still comes. */
static void
test_it_always_goes_on(void)
{
    struct Rig* rig = rig_open(limits_of(DESERT, false, true), false);
    int frames = 0;

    rig->slow = 8;
    rig_want(rig, DESERT, 0);
    while( !WorldStream_Whole(rig->client.ws) && frames < 100000 )
    {
        (void)rig_frame(rig, PERIOD_US - 200);
        (void)rig_makers(rig, true);
        frames++;
    }
    CHECK(WorldStream_Whole(rig->client.ws), "whole after %d frames", frames);
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 5: what is carried ------------------------------------------------------------------ */

static int
zone_commands(struct FakeClient const* c)
{
    return c->commands[WORLD_STREAM_MAKE] + c->commands[WORLD_STREAM_LAND] +
           c->commands[WORLD_STREAM_BAKE] + c->commands[WORLD_STREAM_SEND] +
           c->commands[WORLD_STREAM_SHOW] + c->commands[WORLD_STREAM_FREE] +
           c->commands[WORLD_STREAM_CANCEL];
}

/* As many are made as the client made when it went that way: the steps are in the order it
 * took them, and one that begins where the last one ended goes on from there. What was
 * carried before is what differs: a zone at the palace's edge that came from the square has
 * all its neighbours, and goes back there. */
static void
test_a_step_makes_what_the_client_made(void)
{
    for( int sends = 0; sends < 2; sends++ )
    {
        struct Rig* rig = NULL;
        for( int i = 0; i < STEPS; i++ )
        {
            struct StreamStep const* const step = &k_steps[i];
            int const side = k_places[step->to].window.side;
            struct FakeClient* c;

            if( !rig )
            {
                rig = rig_open(limits_of(step->from, false, sends), false);
                want_and_settle(rig, step->from);
            }
            c = &rig->client;
            memset(c->commands, 0, sizeof(c->commands));
            rig_want(rig, step->to, step->edit ? 1 : 0);
            if( step->edit )
                rig_go_on(rig, true);
            (void)rig_settle(rig);
            fake_check_whole(c);
            CHECK(c->commands[WORLD_STREAM_MAKE] == step->made, "%s to %s: %d are made, %d by the client",
                k_places[step->from].name, k_places[step->to].name, c->commands[WORLD_STREAM_MAKE],
                step->made);
            CHECK(WorldStream_Stats(c->ws).carried == side * side - step->made, "the rest is carried");
            if( i + 1 < STEPS && k_steps[i + 1].from == step->to )
                continue;
            rig_leave(rig);
            rig_close(rig);
            rig = NULL;
        }
    }
}

/* Between the square and the gate, there and back: what left the window is still on the
 * GPU, but for what was needed since. Not every way back finds some: the budget is a
 * picture and 8 MB, and the next window may need all of it. */
static void
test_walking_back(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    struct FakeClient* const c = &rig->client;
    int found = 0;

    want_and_settle(rig, SQUARE);
    want_and_settle(rig, GATE);
    CHECK(c->gpu.found == 0, "nothing of the second window was there");
    for( int i = 0; i < 4; i++ )
    {
        c->gpu.found = 0;
        want_and_settle(rig, i % 2 ? GATE : SQUARE);
        found += c->gpu.found;
        CHECK(WorldStream_Stats(c->ws).found == c->gpu.found, "and counted: %d of %d",
            WorldStream_Stats(c->ws).found, c->gpu.found);
        CHECK(c->commands[WORLD_STREAM_MAKE] == step_of(i % 2 ? SQUARE : GATE, i % 2 ? GATE : SQUARE)->made,
            "each is made for the game all the same");
    }
    CHECK(found > 0, "some are found again");
    rig_leave(rig);
    rig_close(rig);
}

static void
test_a_door(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    struct FakeClient* const c = &rig->client;
    struct StreamStep const* const step = step_of(SQUARE, PALACE);
    struct WorldStreamWindow const w = k_places[SQUARE].window;
    int32_t const x = w.base_x + w.side / 2;
    int32_t const z = w.base_z + w.side / 2;

    CHECK(step->same[fake_place(&k_places[PALACE].window, x, z)] == '1', "it is in both windows");
    want_and_settle(rig, SQUARE);
    memset(c->commands, 0, sizeof(c->commands));
    rig_door(rig);
    (void)rig_settle(rig);
    CHECK(zone_commands(c) == 0, "a door makes nothing again by itself");
    want_and_settle(rig, PALACE);
    CHECK(c->commands[WORLD_STREAM_MAKE] == step->made + 1, "but its zone is not carried");
    rig_leave(rig);
    rig_close(rig);

    /* One that is said to be changed when the next window's region has begun to be read: it
     * was taken over with that. The module's own word: today's client says nothing of what
     * the game changed until the commit (stream_changes), and a zone without a neighbour is
     * never the same (WorldZoneFacts_Lacks), so no journey comes to it. */
    rig = rig_open(limits_of(SQUARE, false, true), false);
    want_and_settle(rig, SQUARE);
    memset(c->commands, 0, sizeof(c->commands));
    rig_want(rig, PALACE, 0);
    while( c->commands[WORLD_STREAM_LAND_REGION] == 0 )
    {
        (void)rig_frame(rig, PERIOD_US - 200);
        (void)rig_makers(rig, false);
    }
    CHECK(c->commands[WORLD_STREAM_COMMIT] == 0, "it is being read");
    fake_changed(c, x, z);
    (void)rig_settle(rig);
    fake_check_whole(c);
    CHECK(c->commands[WORLD_STREAM_MAKE] == step->made, "it is carried all the same");
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 6: the same again --------------------------------------------------------------------- */

static uint64_t
counted_run(double slow)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), true);
    uint64_t hash;
    rig->slow = slow;
    want_and_settle(rig, SQUARE);
    rig_want(rig, GATE, 0);
    for( int i = 0; i < 3; i++ )
        (void)rig_frame(rig, 1000);
    (void)rig_makers(rig, true);
    (void)rig_settle(rig);
    want_and_settle(rig, PALACE);
    rig_leave(rig);
    hash = rig->client.hash;
    rig_close(rig);
    return hash;
}

static void
test_the_same_events_give_the_same_commands(void)
{
    CHECK(counted_run(1) == counted_run(9), "counted, on a machine of any speed");
}

/* ---- order ------------------------------------------------------------------------------------ */

/* The next frame's commands: the zones that are begun, in their order. */
static int
frame_makes(
    struct Rig* rig,
    int32_t (*made)[2],
    int most)
{
    struct FakeClient* const c = &rig->client;
    struct WorldStreamCommand cmd;
    int n = 0;

    c->frame++;
    Ledger_Open(&rig->ledger, (uint64_t)rig->now_us, PERIOD_US);
    Ledger_Drawn(&rig->ledger, (uint64_t)rig->now_us + PERIOD_US);
    WorldStream_Frame(c->ws);
    fake_cut(c);
    while( WorldStream_Next(c->ws, &rig->ledger, &cmd) )
    {
        (void)rig_perform(rig, &cmd);
        if( cmd.type != WORLD_STREAM_MAKE || n == most )
            continue;
        made[n][0] = cmd.zone_x;
        made[n++][1] = cmd.zone_z;
    }
    Ledger_Done(&rig->ledger);
    rig->now_us += PERIOD_US;
    return n;
}

static void
test_nearest_first(void)
{
    struct Rig* rig = rig_open(limits_of(LUMBRIDGE, false, true), false);
    struct FakeClient* const c = &rig->client;
    struct WorldStreamWindow const w = k_places[LUMBRIDGE].window;
    int32_t const x = w.base_x + w.side / 2;
    int32_t const z = w.base_z + w.side / 2;
    int32_t made[169][2];
    int n = 0;

    rig_want(rig, LUMBRIDGE, 0);
    WorldStream_Facing(c->ws, -1, 0);
    while( n < 60 )
    {
        n += frame_makes(rig, made + n, 169 - n);
        (void)rig_makers(rig, true);
    }
    for( int i = 0; i < 60; i++ )
        if( i < 9 )
            CHECK(abs(made[i][0] - x) <= 1 && abs(made[i][1] - z) <= 1,
                "the nine round the player first: %d,%d", made[i][0], made[i][1]);
        else
            CHECK(made[i][0] <= x, "what is behind comes after: %d,%d", made[i][0], made[i][1]);
    rig_leave(rig);
    rig_close(rig);

    /* The player goes on to the window's east edge: so does what is made next. */
    rig = rig_open(limits_of(LUMBRIDGE, false, true), false);
    rig_want(rig, LUMBRIDGE, 0);
    for( n = 0; n == 0; (void)rig_makers(rig, true) )
        n = frame_makes(rig, made, 169);
    WorldStream_PlayerAt(c->ws, w.base_x + w.side - 2, z);
    /* What is made already is ahead of the pictures: there is room when some of it is shown. */
    n = 0;
    for( int f = 0; n == 0 && f < 100; f++ )
        n = frame_makes(rig, made, 169);
    CHECK(n > 0, "one is made");
    CHECK(abs(made[0][0] - (w.base_x + w.side - 2)) <= 1 && abs(made[0][1] - z) <= 1,
        "the next zone is near where the player is now: %d,%d", made[0][0], made[0][1]);
    rig_leave(rig);
    rig_close(rig);
}

/* The renderer has no room for a buffer, at any of them, and the page is hidden for a
 * minute with the command undone. Then the player goes on, or leaves. */
static void
test_a_renderer_may_refuse_anywhere(void)
{
    int refused = 0;
    for( int at = 1; at < 1000; at += at < 40 ? 1 : 61 )
    {
        struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
        struct FakeClient* const c = &rig->client;
        int const to = at % 2 ? GATE : PALACE;

        rig_want(rig, SQUARE, 0);
        while( !rig->retries && !WorldStream_Whole(c->ws) )
        {
            rig->refuses = c->commands[WORLD_STREAM_BUFFER] + c->commands[WORLD_STREAM_SEND] >= at;
            (void)rig_frame(rig, 1000);
            (void)rig_makers(rig, true);
        }
        refused += rig->retries;
        rig->now_us += 60e6;
        if( at % 3 == 0 )
        {
            rig_want(rig, to, 0);
            (void)rig_settle(rig);
            fake_check_whole(c);
        }
        rig_leave(rig);
        rig_close(rig);
    }
    CHECK(refused > 40, "most of them were in the middle: %d", refused);
}

/* The module's own word, for a caller that can fail: the client's region always comes
 * (Task_WorldRegion_Step asserts it). */
static void
test_a_region_that_fails(void)
{
    struct Rig* rig = rig_open(limits_of(LUMBRIDGE, false, true), false);
    struct FakeClient* const c = &rig->client;
    int tries = 0;

    want_and_settle(rig, LUMBRIDGE);
    rig_want(rig, DESERT, 0);
    while( !WorldStream_Failed(c->ws) && tries < 10 )
    {
        (void)rig_frame(rig, 1000);
        for( int i = 0; i < FAKE_REGIONS; i++ )
            if( c->region[i].id && c->region[i].making )
            {
                fake_region_failed(c, &c->region[i]);
                tries++;
            }
    }
    CHECK(tries == WORLD_STREAM_TRIES, "a region is tried %d times", tries);
    CHECK(WorldStream_Whole(c->ws), "and the window before it stays");
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* On through the gate while the square still streams: its makers are let go when the next
 * region is made, and what both have goes on. */
static void
test_a_window_takes_over(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    struct FakeClient* const c = &rig->client;
    int making;

    rig_want(rig, SQUARE, 0);
    while( c->now < 0 || c->makers < 20 )
    {
        (void)rig_frame(rig, 1000);
        (void)rig_makers(rig, false);
    }
    rig_want(rig, GATE, 0);
    (void)rig_frame(rig, 1000);
    CHECK(c->commands[WORLD_STREAM_CANCEL] == 0, "nothing is let go before the region is made");
    making = c->makers;
    memset(c->commands, 0, sizeof(c->commands));
    (void)rig_makers(rig, false);
    (void)rig_frame(rig, 1000);
    CHECK(c->commands[WORLD_STREAM_CANCEL] > 0, "then at once, what it has no use for");
    CHECK(c->commands[WORLD_STREAM_CANCEL] < making, "and no more: %d of %d",
        c->commands[WORLD_STREAM_CANCEL], making);
    (void)rig_settle(rig);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* A zone begun for a window that is given up, on its edge: the window that stays needs it
 * with its neighbours. */
static void
test_a_window_given_up_leaves_no_edges(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, false, true), false);
    struct FakeClient* const c = &rig->client;
    int32_t const edge = k_places[GATE].window.base_x;
    int edges = 0;

    rig_want(rig, SQUARE, 0);
    while( c->now < 0 )
    {
        (void)rig_frame(rig, 1000);
        (void)rig_makers(rig, false);
    }
    rig_want(rig, GATE, 0);
    /* No room to read the region in: its zones are begun all the same. */
    rig->ledger.kind[LEDGER_PLACE].us_per_amount = 1e6f;
    for( int f = 0; f < 6; f++ )
    {
        (void)rig_frame(rig, 1000);
        (void)rig_makers(rig, false);
    }
    CHECK(rig->rebuilding, "it is not committed");
    for( int i = 0; i < c->slots; i++ )
        edges += c->zone[i].id && c->zone[i].x == edge && fake_region(c, c->zone[i].region)->tag == SQUARE;
    CHECK(edges > 0, "the window that stays has its own there");
    fake_unwant(c);
    rig->rebuilding = false;
    rig->ledger.kind[LEDGER_PLACE].us_per_amount = 0;
    (void)rig_settle(rig);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* No room for a region beside the one in use: the window goes before the next is made,
 * zone by zone, and all that it had is let go by then (fake_check_alone). */
static void
test_alone(void)
{
    struct Rig* rig = rig_open(limits_of(SQUARE, true, true), false);
    struct FakeClient* const c = &rig->client;

    want_and_settle(rig, SQUARE);
    CHECK(c->commands[WORLD_STREAM_LEAVE] == 0, "there was nothing to leave");
    memset(c->commands, 0, sizeof(c->commands));
    rig_want(rig, GATE, 0);
    (void)rig_frame(rig, 1000);
    CHECK(c->commands[WORLD_STREAM_LEAVE] == 1, "left at once");
    CHECK(c->now < 0 && WorldStream_Region(c->ws) == WORLD_STREAM_NONE, "there is no world");
    (void)rig_settle(rig);
    fake_check_whole(c);
    CHECK(c->held == 0, "the packets ran");
    CHECK(WorldStream_Stats(c->ws).carried == 0, "nothing is carried");
    rig_leave(rig);
    rig_close(rig);
}

/* An edit after another, each shown in its own frame, and what they stand on is let go in
 * the frames after. */
static void
test_edits(void)
{
    struct Rig* rig = rig_open(limits_of(EDITOR, false, true), false);
    struct FakeClient* const c = &rig->client;
    struct StreamStep const* const edit = step_of(EDITOR, EDITOR);

    want_and_settle(rig, EDITOR);
    for( uint32_t n = 1; n <= 8; n++ )
    {
        memset(c->commands, 0, sizeof(c->commands));
        rig_want(rig, EDITOR, n);
        rig_go_on(rig, true);
        CHECK(WorldStream_Walkable(c->ws), "the edit is there at once");
        CHECK(c->commands[WORLD_STREAM_MAKE] == edit->made, "%d zones are made, %d by the client",
            c->commands[WORLD_STREAM_MAKE], edit->made);
        (void)rig_frame(rig, 1000);
    }
    (void)rig_settle(rig);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 7, 8: any order the client can have ---------------------------------------------------
 *
 * EVENTS, and what does them in src/app:
 *   the next window is wanted       App_WorldJobStart, app_world_stream_want
 *   ... while another is under way  App_WorldJobSupersede (rig_supersede)
 *   an edit                         app_world_stream_edit, App_WorldStreamFinish
 *   a rebuild is taken back         App_WorldJobCancel, app_world_stream_unwant
 *   a region is made                region_made (Task_WorldRegion_Step)
 *   a zone is made, or failed       stream_made
 *   a zone of nothing is made       stream_make
 *   parts are said, or held         stream_parts, stream_zone_landed
 *   a part is up                    stream_send
 *   the renderer has no room        stream_send, stream_run (retry)
 *   the renderer lost what it had   stream_renderer, WorldStream_GpuLost
 *   another renderer                stream_renderer, WorldStream_Renderer
 *   the game changed a zone         stream_changes
 *   a zone landed without a side    stream_land
 *   a packet is held                App_WorldHeldAdd
 *   the player walks, turns         stream_player, stream_facing
 *   everything is let go            App_WorldStreamLeave
 */

struct Journey
{
    char const* name;
    /* Places one after another, -1 the end. */
    int8_t places[10];
};

static struct Journey const k_journeys[] = {
    { "about Varrock", { SQUARE, GATE, SQUARE, PALACE, GATE, PALACE, SQUARE, -1 } },
    { "round the world", { LUMBRIDGE, DESERT, RAID, CORNER, LUMBRIDGE, -1 } },
    { "to a boat and home", { SHORE, HARBOUR, LUMBRIDGE, SQUARE, GATE, -1 } },
    { "out of a raid", { RAID, PALACE, SQUARE, RAID, -1 } },
    { "a deck", { DECK, -1 } },
    { "in the map editor", { EDITOR, EDITOR, EDITOR, EDITOR, -1 } },
};
#define JOURNEYS ((int)(sizeof(k_journeys) / sizeof(k_journeys[0])))

static int g_wholes;

/* The player goes from the window in use to where the next one was come to, a zone at a
 * time, and looks there. */
static void
walk_on(
    struct Rig* rig,
    int to,
    int frame)
{
    int const from = rig_place(rig);
    struct WorldStreamWindow const* a;
    struct WorldStreamWindow const* b;
    int far;
    int go;

    if( from < 0 || !places_meet(from, to) )
        return;
    a = &k_places[from].window;
    b = &k_places[to].window;
    far = abs(b->base_x - a->base_x) > abs(b->base_z - a->base_z) ? abs(b->base_x - a->base_x)
                                                                : abs(b->base_z - a->base_z);
    go = frame / 4 < far ? frame / 4 : far;
    if( far == 0 )
        return;
    WorldStream_PlayerAt(rig->client.ws, a->base_x + a->side / 2 + (b->base_x - a->base_x) * go / far,
        a->base_z + a->side / 2 + (b->base_z - a->base_z) * go / far);
    WorldStream_Facing(rig->client.ws, (b->base_x > a->base_x) - (b->base_x < a->base_x),
        (b->base_z > a->base_z) - (b->base_z < a->base_z));
}

/* What was being made comes, some of it. */
static void
some_makers(struct Rig* rig)
{
    struct FakeClient* const c = &rig->client;

    for( int i = 0; i < FAKE_REGIONS; i++ )
        if( c->region[i].id && c->region[i].making && rnd(rig, 3) == 0 )
            rig_region_made(rig, &c->region[i]);
    for( int i = 0; i < c->slots; i++ )
    {
        struct FakeZone* const zone = &c->zone[i];
        if( !zone->id || !zone->making || rnd(rig, 4) )
            continue;
        if( rnd(rig, 40) == 0 )
            fake_zone_failed(c, zone, ++rig->tries[i]);
        else
        {
            rig->tries[i] = 0;
            rig_zone_made(rig, zone);
        }
    }
}

/* app_world_stream_edit's own condition: all of the world is on its elements. */
static bool
may_edit(struct Rig const* rig)
{
    return !rig->rebuilding && WorldStream_Walkable(rig->client.ws) && rig->client.makers == 0 &&
           WorldStream_Whole(rig->client.ws);
}

/* The next place of the journey is wanted, if it can be now. */
static bool
go_on_to(
    struct Rig* rig,
    int place,
    uint32_t edits,
    bool sliced)
{
    bool const edit = edits > 0;

    if( edit ? !may_edit(rig) : !may_step(rig_place(rig), place) || rig_place(rig) == place )
        return false;
    if( rig->rebuilding )
        rig_supersede(rig);
    rig_want(rig, place, edits);
    if( sliced )
        rig_start(rig);
    if( edit )
        rig_go_on(rig, true);
    return true;
}

static void
a_journey(
    struct Journey const* journey,
    uint64_t seed)
{
    double const own[] = { 1000, 5000, 9000, 14000, 24000 };
    bool const deck = k_places[journey->places[0]].deck;
    bool const editor = journey->places[0] == EDITOR;
    bool const alone = !editor && seed % 6 == 0;
    /* A client that does not slice does all there is inside the frame. */
    bool const sliced = seed % 7 != 0;
    struct WorldStreamLimits const limits = limits_of(journey->places[0], alone, !deck && seed % 5 != 0);
    struct Rig* const rig = rig_open(limits, !sliced);
    struct FakeClient* const c = &rig->client;
    /* One who runs, or teleports twice: the next window is wanted while the last streams. */
    bool const hurries = seed % 3 == 0;
    /* Little of a frame is left on a machine this slow: a region is read over many of them,
     * as where a zone had two versions (recordings 4407 and tob1695, 4 to 16 times slower). */
    bool const busy = seed % 4 < 2;
    uint32_t edits = 0;
    int at = 0;
    int since = 0;

    rig->rng = seed * 0x9e3779b97f4a7c15ull + 1;
    rig->slow = busy ? 4 << rnd(rig, 3) : 1 << rnd(rig, 3);
    (void)go_on_to(rig, journey->places[0], 0, sliced);
    for( int f = 0; f < 200; f++, since++ )
    {
        int const next = journey->places[at + 1];
        uint32_t const roll = rnd(rig, 200);

        if( next >= 0 && (roll < 8 || (hurries && roll >= 170)) && go_on_to(rig, next, editor ? edits + 1 : 0, sliced) )
        {
            edits += editor;
            at++;
            since = 0;
        }
        else if( roll < 12 )
            rig_door(rig);
        else if( roll < 14 && c->limits.sends )
        {
            rig->retries = false;
            fake_lost(c);
        }
        else if( roll < 16 && !deck )
        {
            bool const sends = !c->limits.sends;
            rig->retries = false;
            fake_renderer(c, sends, sends);
        }
        else if( (roll < 17 || (hurries && roll >= 140 && roll < 170)) && rig->rebuilding && c->now >= 0 && at > 0 )
        {
            /* The journey goes on from where the player is. */
            fake_unwant(c);
            rig->rebuilding = false;
            at--;
        }
        else if( roll < 40 )
            rig->refuses = true;
        if( next >= 0 )
            walk_on(rig, next, since);
        if( sliced )
        {
            some_makers(rig);
            (void)rig_frame(rig, own[busy ? 3 + rnd(rig, 2) : rnd(rig, 5)]);
        }
        else
            rig_go_on(rig, false);
    }
    rig->refuses = false;
    if( rnd(rig, 4) )
    {
        (void)rig_settle(rig);
        CHECK(!c->want_id || WorldStream_Whole(c->ws), "whole");
        if( c->want_id )
            fake_check_whole(c);
        g_wholes++;
    }
    rig_leave(rig);
    if( c->failures )
        printf("  %s, seed %llu\n", journey->name, (unsigned long long)seed);
    rig_close(rig);
}

/* ---- all of it ------------------------------------------------------------------------------- */

static void
rules(void)
{
    test_the_places();
    test_units_are_bounded();
    test_every_place_comes_whole();
    test_a_frame_is_filled_and_not_over();
    test_a_left_region_goes_by_its_own_cost();
    test_it_always_goes_on();
    test_a_step_makes_what_the_client_made();
    test_walking_back();
    test_a_door();
    test_the_same_events_give_the_same_commands();
    test_nearest_first();
    test_a_renderer_may_refuse_anywhere();
    test_a_region_that_fails();
    test_a_window_takes_over();
    test_a_window_given_up_leaves_no_edges();
    test_alone();
    test_edits();
}

/* Process `mine` of `all`: every one of them its share of the seeds, the first the rules. */
static int
share(
    int seeds,
    int mine,
    int all)
{
    if( mine == 0 )
        rules();
    for( int s = 1 + mine; s <= seeds && failures < 10; s += all )
        for( int j = 0; j < JOURNEYS; j++ )
            a_journey(&k_journeys[j], (uint64_t)s);
    printf("worldstream_test %d/%d: %lld checks, %d failures, %d of its journeys ended whole\n",
        mine + 1, all, checks, failures, g_wholes);
    return failures != 0;
}

int
main(
    int argc,
    char** argv)
{
    int const seeds = argc > 1 ? atoi(argv[1]) : 1000;
    int const all = argc > 2 ? atoi(argv[2]) : 4;
    int bad = 0;

    assert(all > 0 && all <= 64);
    for( int i = 0; i < all; i++ )
    {
        pid_t pid;
        fflush(stdout);
        pid = fork();
        assert(pid >= 0);
        if( pid == 0 )
        {
            int const failed = share(seeds, i, all);
            fflush(stdout);
            _exit(failed);
        }
    }
    for( int i = 0; i < all; i++ )
    {
        int status = 0;
        (void)wait(&status);
        bad += !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    }
    printf("worldstream_test: %d seeds of %d journeys over %d places, %s\n", seeds, JOURNEYS, PLACES,
        bad ? "FAILED" : "passed");
    return bad != 0;
}
