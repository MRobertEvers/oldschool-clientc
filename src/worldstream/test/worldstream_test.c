/*
 * The world stream's rules (worldstream.h), each a test, over a client in small
 * that checks every command (fake_client.h). Links with the module and libc.
 *
 *   worldstream_test [seeds] [first]
 */
#include "worldstream/test/fake_client.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#define PERIOD_US 16667u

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
};

/* 60 MB of tables: one. */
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

static struct WorldStreamLimits
limits_of(int side)
{
    return (struct WorldStreamLimits){
        .side_max = side,
        .ahead_bytes = 8u << 20,
        .zone_bytes_guess = 400000,
        .free_after_frames = 3,
        .sends = true,
        .bakes = true,
    };
}

static struct Rig*
rig_open(
    struct WorldStreamLimits limits,
    bool counted)
{
    struct Rig* rig = &g_rig;
    fake_open(&rig->client, limits);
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
    default:
        return 20.0;
    }
}

/* A frame: `own_us` of its own work, then commands, `most` of them at the most;
 * parts are up `up_after` us after they are sent, 0 before the next command. */
static int
rig_frame(
    struct Rig* rig,
    double own_us,
    int most,
    double up_after)
{
    struct FakeClient* c = &rig->client;
    struct WorldStreamCommand cmd;
    double const begin = rig->now_us;
    int n = 0;

    c->frame++;
    Ledger_Open(&rig->ledger, (uint64_t)begin, PERIOD_US);
    rig->now_us += own_us;
    Ledger_Drawn(&rig->ledger, (uint64_t)begin + PERIOD_US);
    WorldStream_Frame(c->ws);
    fake_cut(c);
    for( int i = 0; i < FAKE_ZONES; i++ )
        while( c->zone[i].id && c->zone[i].made && c->zone[i].up < c->zone[i].sent &&
               c->zone[i].up_us <= rig->now_us )
            fake_part_up(c, &c->zone[i]);
    while( n < most && WorldStream_Next(c->ws, &rig->ledger, &cmd) )
    {
        n++;
        rig->now_us += cost_us(&cmd) * rig->slow;
        fake_perform(c, &cmd);
        if( cmd.type == WORLD_STREAM_SEND )
        {
            fake_zone(c, cmd.id)->up_us = rig->now_us + up_after;
            if( up_after <= 0 )
                fake_part_up(c, fake_zone(c, cmd.id));
        }
    }
    Ledger_Done(&rig->ledger);
    fake_check_shown(c);
    if( rig->now_us < begin + PERIOD_US )
        rig->now_us = begin + PERIOD_US;
    return n;
}

/* What a zone of a map comes to: by its map alone. */
static uint32_t
fill_zone(struct FakeZone* zone)
{
    uint32_t const roll = zone->map % 100;
    uint32_t bytes = roll < 10 ? 0 : roll > 96 ? 2000000 : 60000 + zone->map % 500000;
    zone->parts = 0;
    while( bytes > 0 )
    {
        uint32_t const part = bytes < WORLD_STREAM_PART_BYTES ? bytes : WORLD_STREAM_PART_BYTES;
        zone->part[zone->parts++] = (struct WorldStreamPart){ part, part / 16 };
        bytes -= part;
    }
    return roll < 5 || roll == 50 ? 0 : 1 + zone->map % 150;
}

/* Every maker is done. */
static void
rig_makers(struct Rig* rig)
{
    struct FakeClient* c = &rig->client;
    for( int i = 0; i < FAKE_REGIONS; i++ )
        if( c->region[i].id && c->region[i].making )
            fake_region_made(c, &c->region[i], 5000);
    for( int i = 0; i < FAKE_ZONES; i++ )
        if( c->zone[i].id && c->zone[i].making )
            fake_zone_made(c, &c->zone[i], fill_zone(&c->zone[i]));
}

/* Frames until nothing is left to do. How many. */
static int
rig_settle(struct Rig* rig)
{
    int frames = 0;
    while( !WorldStream_Idle(rig->client.ws) && frames < 5000 )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        rig_makers(rig);
        frames++;
    }
    CHECK(frames < 5000, "it ends");
    return frames;
}

static void
rig_leave(struct Rig* rig)
{
    WorldStream_Leave(rig->client.ws);
    for( int i = 0; i < FAKE_PLACES; i++ )
        if( rig->client.now >= 0 && rig->client.shown[i] )
        {
            struct FakeZone* zone = fake_zone(&rig->client, rig->client.shown[i]);
            fake_drawn_by_gpu(&rig->client, zone->id, false);
            zone->shown = false;
            zone->shown_until = rig->client.frame;
            rig->client.shown[i] = 0;
        }
    if( rig->client.now >= 0 )
        rig->client.region[rig->client.now].used = false;
    rig->client.now = -1;
    (void)rig_settle(rig);
    fake_check_nothing_left(&rig->client);
}

static struct WorldStreamWindow
window_at(
    int32_t x,
    int32_t z,
    int side)
{
    return (struct WorldStreamWindow){ x, z, side };
}

static void
want_and_settle(
    struct Rig* rig,
    struct WorldStreamWindow window,
    uint32_t map)
{
    memset(rig->client.commands, 0, sizeof(rig->client.commands));
    fake_want(&rig->client, window, map);
    WorldStream_PlayerAt(rig->client.ws, window.base_x + window.side / 2,
        window.base_z + window.side / 2);
    (void)rig_settle(rig);
    CHECK(WorldStream_Whole(rig->client.ws), "whole");
    CHECK(WorldStream_Near(rig->client.ws), "and near");
    fake_check_whole(&rig->client);
}

/* ---- 1, 3: bounded units ---------------------------------------------------- */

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
    fake_want(&rig->client, window_at(100, 100, 5), 0);
    for( int i = 0; i < 100; i++ )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        for( int z = 0; z < FAKE_ZONES; z++ )
            if( rig->client.zone[z].making )
                return &rig->client.zone[z];
        for( int r = 0; r < FAKE_REGIONS; r++ )
            if( rig->client.region[r].making )
                fake_region_made(&rig->client, &rig->client.region[r], 100);
    }
    return NULL;
}

static void
report_a_part(
    uint32_t bytes,
    uint32_t vertices)
{
    struct Rig* rig = rig_open(limits_of(5), false);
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
    for( int z = 0; z < FAKE_ZONES; z++ )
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
    struct Rig* rig = rig_open(limits_of(5), false);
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
test_commit_does_not_follow_the_window(void)
{
    int const sides[] = { 5, 13, 32 };
    for( int i = 0; i < 3; i++ )
    {
        struct Rig* rig = rig_open(limits_of(sides[i]), false);
        WorldStream_Held(rig->client.ws, 200);
        rig->client.held = 200;
        want_and_settle(rig, window_at(50, 50, sides[i]), 0);
        CHECK(rig->client.commands[WORLD_STREAM_COMMIT] == 1, "one commit");
        CHECK(rig->client.largest[WORLD_STREAM_COMMIT] == 1, "of one unit");
        CHECK(rig->client.commands[WORLD_STREAM_PACKETS] >= 4, "the packets are their own");
        CHECK(rig->client.held == 0 && WorldStream_Walkable(rig->client.ws), "all of them run");
        rig_leave(rig);
        rig_close(rig);
    }
}

/* ---- 2, 4: a frame's time ----------------------------------------------------- */

static void
test_a_frame_is_filled_and_not_over(void)
{
    struct Rig* rig = rig_open(limits_of(13), false);
    int over = 0;
    int frames = 0;

    rig->slow = 4;
    fake_want(&rig->client, window_at(50, 50, 13), 0);
    while( !WorldStream_Whole(rig->client.ws) && frames < 5000 )
    {
        double const begin = rig->now_us;
        double const own = 1000 + rnd(rig, 12000);
        (void)rig_frame(rig, own, INT32_MAX, 0);
        over += rig->now_us > begin + PERIOD_US;
        rig_makers(rig);
        frames++;
    }
    CHECK(over == 0, "%d of %d frames are over", over, frames);
    CHECK(frames < 200, "and it gets on: %d frames", frames);
    rig_leave(rig);
    rig_close(rig);
}

/* No frame has room, the machine is eight times slower: the world still comes. */
static void
test_it_always_goes_on(void)
{
    struct Rig* rig = rig_open(limits_of(5), false);
    int frames = 0;

    rig->slow = 8;
    fake_want(&rig->client, window_at(50, 50, 5), 0);
    while( !WorldStream_Whole(rig->client.ws) && frames < 100000 )
    {
        (void)rig_frame(rig, PERIOD_US - 200, INT32_MAX, 0);
        rig_makers(rig);
        frames++;
    }
    CHECK(WorldStream_Whole(rig->client.ws), "whole after %d frames", frames);
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 5: what is carried --------------------------------------------------------- */

static int
zone_commands(struct FakeClient const* c)
{
    return c->commands[WORLD_STREAM_LAND] + c->commands[WORLD_STREAM_BAKE] +
           c->commands[WORLD_STREAM_SEND] + c->commands[WORLD_STREAM_SHOW] +
           c->commands[WORLD_STREAM_FREE] + c->commands[WORLD_STREAM_CANCEL];
}

static void
test_carried_zones_cost_nothing(void)
{
    struct Rig* rig = rig_open(limits_of(13), false);
    struct FakeClient* c = &rig->client;

    want_and_settle(rig, window_at(50, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 169, "a teleport makes all: %d",
        c->commands[WORLD_STREAM_MAKE]);
    want_and_settle(rig, window_at(50, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 0 && zone_commands(c) == 0,
        "the same window again: nothing");
    CHECK(WorldStream_Stats(c->ws).carried == 169, "all carried");
    want_and_settle(rig, window_at(51, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 26, "8 tiles east: the new column, and the last one "
        "that was the edge: %d", c->commands[WORLD_STREAM_MAKE]);
    CHECK(WorldStream_Stats(c->ws).seams == 13, "which is replaced in one step: %d",
        WorldStream_Stats(c->ws).seams);
    want_and_settle(rig, window_at(55, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 65, "32 tiles east: %d", c->commands[WORLD_STREAM_MAKE]);
    want_and_settle(rig, window_at(56, 51, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 25 + 23, "a zone east and north: %d",
        c->commands[WORLD_STREAM_MAKE]);
    want_and_settle(rig, window_at(56, 51, 13), 7);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 169, "another map: all of it");
    rig_leave(rig);
    rig_close(rig);
}

/* To and fro between two windows: what left the first is still on the GPU, but
 * for what was needed for the second. */
static void
test_walking_back(void)
{
    struct WorldStreamLimits limits = limits_of(13);
    struct Rig* rig;
    struct FakeClient* c;

    /* Room for all of it. */
    limits.ahead_bytes = 200u << 20;
    rig = rig_open(limits, false);
    c = &rig->client;
    want_and_settle(rig, window_at(50, 50, 13), 0);
    want_and_settle(rig, window_at(54, 50, 13), 0);
    CHECK(c->gpu.found == 0, "nothing of the second window was there");
    for( int i = 0; i < 6; i++ )
    {
        int const parts = c->commands[WORLD_STREAM_SEND];
        c->gpu.found = 0;
        want_and_settle(rig, window_at(i % 2 ? 54 : 50, 50, 13), 0);
        CHECK(parts > 0 || i > 0, "the walk out was sent");
        CHECK(c->gpu.found > 30, "%d zones are found again", c->gpu.found);
        CHECK(WorldStream_Stats(c->ws).found == c->gpu.found, "and counted: %d",
            WorldStream_Stats(c->ws).found);
        CHECK(c->commands[WORLD_STREAM_MAKE] >= 52, "each is made for the game all the same: %d",
            c->commands[WORLD_STREAM_MAKE]);
    }
    /* Changed since: not that one. */
    fake_changed(c, 60, 55);
    want_and_settle(rig, window_at(45, 50, 13), 0);
    c->gpu.found = 0;
    want_and_settle(rig, window_at(54, 50, 13), 0);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

static void
test_a_changed_zone(void)
{
    struct Rig* rig = rig_open(limits_of(13), false);
    struct FakeClient* c = &rig->client;

    want_and_settle(rig, window_at(50, 50, 13), 0);
    fake_changed(c, 55, 55);
    CHECK(WorldStream_Idle(c->ws), "a change makes nothing again by itself");
    want_and_settle(rig, window_at(50, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 1, "but it is not carried");
    /* One that changes when the next window's region has begun to be read: that took it
     * over, and the one after it does not. */
    memset(c->commands, 0, sizeof(c->commands));
    fake_want(c, window_at(50, 50, 13), 0);
    while( c->commands[WORLD_STREAM_LAND_REGION] == 0 )
    {
        rig_makers(rig);
        (void)rig_frame(rig, 1000, 1, 0);
    }
    fake_changed(c, 56, 56);
    (void)rig_settle(rig);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 0, "it is carried all the same");
    want_and_settle(rig, window_at(50, 50, 13), 0);
    CHECK(c->commands[WORLD_STREAM_MAKE] == 1, "and not once more");
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 6: the same again ------------------------------------------------------------ */

static uint64_t
counted_run(double slow)
{
    struct Rig* rig = rig_open(limits_of(13), true);
    uint64_t hash;
    rig->slow = slow;
    want_and_settle(rig, window_at(50, 50, 13), 0);
    fake_want(&rig->client, window_at(52, 51, 13), 0);
    for( int i = 0; i < 3; i++ )
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
    rig_makers(rig);
    want_and_settle(rig, window_at(53, 51, 13), 0);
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

/* ---- order ------------------------------------------------------------------------- */

static void
test_nearest_first(void)
{
    struct Rig* rig = rig_open(limits_of(13), false);
    struct FakeClient* c = &rig->client;
    struct WorldStreamCommand cmd;
    int made = 0;
    int behind = 0;

    fake_want(c, window_at(50, 50, 13), 0);
    WorldStream_PlayerAt(c->ws, 60, 60);
    WorldStream_Facing(c->ws, -1, 0);
    while( made < 60 )
    {
        c->frame++;
        Ledger_Open(&rig->ledger, (uint64_t)rig->now_us, PERIOD_US);
        Ledger_Drawn(&rig->ledger, (uint64_t)rig->now_us + PERIOD_US);
        WorldStream_Frame(c->ws);
        fake_cut(c);
        while( WorldStream_Next(c->ws, &rig->ledger, &cmd) )
        {
            fake_perform(c, &cmd);
            rig->now_us += cost_us(&cmd);
            if( cmd.type == WORLD_STREAM_SEND )
                fake_part_up(c, fake_zone(c, cmd.id));
            if( cmd.type != WORLD_STREAM_MAKE )
                continue;
            if( made++ < 9 )
                CHECK(abs(cmd.zone_x - 60) <= 1 && abs(cmd.zone_z - 60) <= 1,
                    "the nine round the player first: %d,%d", cmd.zone_x, cmd.zone_z);
            else
                behind += cmd.zone_x > 60;
            CHECK(made < 9 || made > 60 || behind == 0, "what is behind comes after");
        }
        Ledger_Done(&rig->ledger);
        rig->now_us += 10000;
        rig_makers(rig);
    }
    /* The player goes elsewhere: so does what is made next. */
    WorldStream_PlayerAt(c->ws, 61, 52);
    made = 0;
    c->frame++;
    rig->now_us += 100000;
    Ledger_Open(&rig->ledger, (uint64_t)rig->now_us, PERIOD_US);
    Ledger_Drawn(&rig->ledger, (uint64_t)rig->now_us + PERIOD_US);
    WorldStream_Frame(c->ws);
    fake_cut(c);
    while( WorldStream_Next(c->ws, &rig->ledger, &cmd) )
    {
        fake_perform(c, &cmd);
        if( cmd.type == WORLD_STREAM_SEND )
            fake_part_up(c, fake_zone(c, cmd.id));
        if( cmd.type == WORLD_STREAM_MAKE && made++ == 0 )
            CHECK(abs(cmd.zone_x - 61) <= 1 && abs(cmd.zone_z - 52) <= 1,
                "the next zone is near where the player is now: %d,%d", cmd.zone_x, cmd.zone_z);
        rig->now_us += 100;
    }
    Ledger_Done(&rig->ledger);
    CHECK(made > 0, "one is made");
    rig_leave(rig);
    rig_close(rig);
}

/* A caller that stops in the middle: hidden for a minute, then left. */
static void
test_a_caller_may_stop_anywhere(void)
{
    int stops = 0;
    for( int at = 1; at < 3000; at += at < 60 ? 1 : 37 )
    {
        struct Rig* rig = rig_open(limits_of(7), false);
        struct FakeClient* c = &rig->client;
        int left = at;

        fake_want(c, window_at(50, 50, 7), 0);
        while( left > 0 && !WorldStream_Whole(c->ws) )
        {
            left -= rig_frame(rig, 1000, left, at % 2 ? 0 : 30000);
            rig_makers(rig);
        }
        stops += left == 0;
        rig->now_us += 60e6;
        if( at % 3 == 0 )
        {
            fake_want(c, window_at(51, 50, 7), 0);
            (void)rig_settle(rig);
            fake_check_whole(c);
        }
        rig_leave(rig);
        rig_close(rig);
    }
    CHECK(stops > 60, "most of them were in the middle: %d", stops);
}

static void
test_failures(void)
{
    struct Rig* rig = rig_open(limits_of(5), false);
    struct FakeClient* c = &rig->client;
    int tries = 0;

    want_and_settle(rig, window_at(50, 50, 5), 0);
    fake_want(c, window_at(150, 50, 5), 0);
    while( !WorldStream_Failed(c->ws) && tries < 10 )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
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

/* The last window's makers are let go when the next one's region is made, and
 * the zones both have go on. */
static void
test_a_window_takes_over(void)
{
    struct Rig* rig = rig_open(limits_of(13), false);
    struct FakeClient* c = &rig->client;
    int making;

    fake_want(c, window_at(50, 50, 13), 0);
    WorldStream_PlayerAt(c->ws, 52, 56);
    while( c->makers < 20 )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        for( int i = 0; i < FAKE_REGIONS; i++ )
            if( c->region[i].id && c->region[i].making )
                fake_region_made(c, &c->region[i], 5000);
    }
    fake_want(c, window_at(54, 50, 13), 0);
    (void)rig_frame(rig, 1000, INT32_MAX, 0);
    CHECK(c->commands[WORLD_STREAM_CANCEL] == 0, "nothing is let go before the region is made");
    making = c->makers;
    memset(c->commands, 0, sizeof(c->commands));
    for( int i = 0; i < FAKE_REGIONS; i++ )
        if( c->region[i].id && c->region[i].making )
            fake_region_made(c, &c->region[i], 5000);
    (void)rig_frame(rig, 1000, 2, 0);
    CHECK(c->commands[WORLD_STREAM_CANCEL] == 2, "then at once, what it has no use for");
    (void)rig_frame(rig, 1000, INT32_MAX, 0);
    CHECK(c->commands[WORLD_STREAM_CANCEL] < making, "and no more: %d of %d",
        c->commands[WORLD_STREAM_CANCEL], making);
    (void)rig_settle(rig);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* A zone begun for a window that is given up, on its edge: the window that
 * stays needs it with its neighbours. */
static void
test_a_window_given_up_leaves_no_edges(void)
{
    struct Rig* rig = rig_open(limits_of(9), false);
    struct FakeClient* c = &rig->client;
    int edges = 0;

    fake_want(c, window_at(50, 50, 9), 0);
    WorldStream_PlayerAt(c->ws, 54, 54);
    while( c->now < 0 )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        for( int i = 0; i < FAKE_REGIONS; i++ )
            if( c->region[i].id && c->region[i].making )
                fake_region_made(c, &c->region[i], 100);
    }
    fake_want(c, window_at(54, 50, 9), 0);
    for( int f = 0; f < 6; f++ )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        /* No room to read the region in: its zones are begun all the same. */
        rig->ledger.kind[LEDGER_PLACE].us_per_amount = 1e6f;
        for( int i = 0; i < FAKE_REGIONS; i++ )
            if( c->region[i].id && c->region[i].making )
                fake_region_made(c, &c->region[i], 100);
    }
    for( int i = 0; i < FAKE_ZONES; i++ )
        edges += c->zone[i].id && c->zone[i].x == 54 && c->zone[i].z > 50 && c->zone[i].z < 58;
    CHECK(edges > 0, "some are begun as the next window's edge");
    fake_want(c, window_at(500, 50, 9), 0);
    for( int f = 0; f < 100 && !WorldStream_Failed(c->ws); f++ )
    {
        (void)rig_frame(rig, 1000, INT32_MAX, 0);
        for( int i = 0; i < FAKE_REGIONS; i++ )
            if( c->region[i].id && c->region[i].making )
                fake_region_failed(c, &c->region[i]);
    }
    rig->ledger.kind[LEDGER_PLACE].us_per_amount = 0;
    (void)rig_settle(rig);
    fake_check_whole(c);
    rig_leave(rig);
    rig_close(rig);
}

/* No room for a region beside the one in use: the window goes before the next is
 * made, zone by zone, and all that it had is let go by then (fake_check_alone). */
static void
test_alone(void)
{
    struct WorldStreamLimits limits = limits_of(9);
    struct Rig* rig;
    struct FakeClient* c;

    limits.alone = true;
    limits.ahead_bytes = 0;
    rig = rig_open(limits, false);
    c = &rig->client;
    fake_want(c, window_at(50, 50, 9), 0);
    WorldStream_PlayerAt(c->ws, 54, 54);
    (void)rig_settle(rig);
    fake_check_whole(c);
    CHECK(c->commands[WORLD_STREAM_LEAVE] == 0, "there was nothing to leave");
    c->held = 40;
    WorldStream_Held(c->ws, c->held);
    fake_want(c, window_at(51, 50, 9), 0);
    (void)rig_frame(rig, 1000, INT32_MAX, 0);
    CHECK(c->commands[WORLD_STREAM_LEAVE] == 1, "left at once");
    CHECK(c->now < 0 && WorldStream_Region(c->ws) == WORLD_STREAM_NONE, "there is no world");
    CHECK(c->commands[WORLD_STREAM_MAKE_REGION] == 1, "nor another begun yet");
    (void)rig_settle(rig);
    fake_check_whole(c);
    CHECK(c->held == 0, "the packets ran");
    CHECK(WorldStream_Stats(c->ws).carried == 0, "nothing is carried");
    rig_leave(rig);
    rig_close(rig);
}

/* ---- 7, 8: any order of events --------------------------------------------------------- */

static int g_wholes;

static void
random_event(
    struct Rig* rig,
    uint8_t* tries)
{
    struct FakeClient* c = &rig->client;
    int const side = 3 + (int)rnd(rig, 5);
    struct WorldStreamWindow const last =
        c->want_id && c->now >= 0 ? c->region[c->now].window : window_at(50, 50, side);
    uint32_t const roll = rnd(rig, 100);

    if( roll < 6 )
    {
        int const keep = rnd(rig, 4) ? last.side : side;
        fake_want(c,
            window_at(last.base_x + (int)rnd(rig, 5) - 2, last.base_z + (int)rnd(rig, 5) - 2, keep),
            rnd(rig, 12) ? c->want_map : rnd(rig, 3));
        WorldStream_PlayerAt(c->ws, last.base_x + (int)rnd(rig, 7), last.base_z + (int)rnd(rig, 7));
    }
    else if( roll < 7 )
        fake_want(c, window_at(500 + (int)rnd(rig, 900), 50, side), 0);
    else if( roll < 9 )
        WorldStream_Facing(c->ws, (int)rnd(rig, 3) - 1, (int)rnd(rig, 3) - 1);
    else if( roll < 14 )
        fake_changed(c, last.base_x + (int)rnd(rig, 8), last.base_z + (int)rnd(rig, 8));
    else if( roll < 15 && c->limits.sends )
        fake_lost(c);
    else if( roll < 16 )
    {
        bool const sends = rnd(rig, 3) > 0;
        fake_renderer(c, sends, sends && rnd(rig, 2));
    }
    else if( roll < 17 )
        fake_unwant(c);
    else if( roll < 20 )
    {
        c->held += rnd(rig, 200);
        WorldStream_Held(c->ws, c->held);
    }
    for( int i = 0; i < FAKE_REGIONS; i++ )
        if( c->region[i].id && c->region[i].making && rnd(rig, 3) == 0 )
        {
            if( rnd(rig, 4) == 0 )
                fake_region_failed(c, &c->region[i]);
            else
                fake_region_made(c, &c->region[i], 1u + rnd(rig, 3000));
        }
    for( int i = 0; i < FAKE_ZONES; i++ )
    {
        struct FakeZone* zone = &c->zone[i];
        if( !zone->id || !zone->making || rnd(rig, 4) )
            continue;
        if( rnd(rig, 40) == 0 && tries[i] + 1 < WORLD_STREAM_TRIES )
            fake_zone_failed(c, zone, ++tries[i]);
        else
        {
            tries[i] = 0;
            fake_zone_made(c, zone, fill_zone(zone));
        }
    }
}

static void
test_any_order_of_events(uint64_t seed)
{
    static uint8_t tries[FAKE_ZONES];
    struct WorldStreamLimits limits = limits_of(8);
    struct Rig* rig;

    limits.sends = seed % 5 != 0;
    limits.bakes = limits.sends && seed % 2 == 0;
    limits.ahead_bytes = seed % 3 == 0 ? 0 : 1u << (18 + seed % 7);
    limits.free_after_frames = (uint32_t)(seed % 4);
    limits.alone = seed % 6 == 0;
    rig = rig_open(limits, seed % 7 == 0);
    memset(tries, 0, sizeof(tries));
    rig->rng = seed * 0x9e3779b97f4a7c15ull + 1;
    rig->slow = 1 << rnd(rig, 4);
    for( int f = 0; f < 150; f++ )
    {
        random_event(rig, tries);
        (void)rig_frame(rig, rnd(rig, 24000), rnd(rig, 6) ? INT32_MAX : (int)rnd(rig, 20),
            rnd(rig, 3) ? 0 : 1000.0 * rnd(rig, 60));
    }
    if( rig->client.want_id && rnd(rig, 4) )
    {
        (void)rig_settle(rig);
        CHECK(WorldStream_Whole(rig->client.ws), "seed %llu: whole", (unsigned long long)seed);
        fake_check_whole(&rig->client);
        g_wholes++;
    }
    rig_leave(rig);
    if( rig->client.failures )
        printf("  seed %llu\n", (unsigned long long)seed);
    rig_close(rig);
}

int
main(
    int argc,
    char** argv)
{
    int const seeds = argc > 1 ? atoi(argv[1]) : 1000;
    int const first = argc > 2 ? atoi(argv[2]) : 1;

    test_units_are_bounded();
    test_commit_does_not_follow_the_window();
    test_a_frame_is_filled_and_not_over();
    test_it_always_goes_on();
    test_carried_zones_cost_nothing();
    test_walking_back();
    test_a_changed_zone();
    test_the_same_events_give_the_same_commands();
    test_nearest_first();
    test_a_caller_may_stop_anywhere();
    test_failures();
    test_a_window_takes_over();
    test_a_window_given_up_leaves_no_edges();
    test_alone();
    for( int s = first; s < first + seeds && failures < 10; s++ )
        test_any_order_of_events((uint64_t)s);
    printf("worldstream_test: %lld checks, %d failures, %d seeds, %d of them ended whole\n", checks,
        failures, seeds, g_wholes);
    return failures != 0;
}
