/*
 * Does a world rebuild cost a frame? The world stream (the module itself) over
 * a made-up machine: a display, a game that takes part of every frame, makers
 * here or on a worker, and a GPU. Every frame's own work is drawn from the seed
 * alone, so "the same frames without the rebuild" is that work and nothing
 * else.
 *
 *   worldstream_sim gate [seeds]     exits 1 if a refresh is missed that would not
 *                                    have been, more than a frame in 20,000 is
 *                                    over (not 8x above 60 Hz: hopeless()), or
 *                                    GPU or game are OVER_MB over one picture.
 *                                    Also at a native client's paces, 7, 8 and
 *                                    20 ms, with a pacer that is late.
 *                                    With 60 seeds: no refresh, 13 of 788,772
 *                                    frames (a unit that took more than eight
 *                                    times what was learned), 20 MB
 *   worldstream_sim all [seeds]      the tables of build/coop_design_private/notes/
 *                                    31_world_stream_built.md: scenarios, parts,
 *                                    ahead, memory, back, packets, starved,
 *                                    halved, makers, paces
 *
 * OVER: the frame's own work ended in time, and the rebuild's after the next
 * frame was due. MISSED: refreshes that showed no new picture, more than
 * without; a late frame starts at once (measured in Chrome and WebKit,
 * main/main_slice.c).
 *
 * WHERE THE COSTS COME FROM (1x: an M4, notes 21, 22, 23 and 03 there):
 *   a window       72 MB for the GPU in 169 zones, the largest 4.5; dense 142,
 *                  sparse 20; read onto elements: 11 MB of parcels, 4 us a KB
 *   region         7 ms to make; 5 ms to read in, with what the commit needed
 *   zone           0.11 to 1.1 ms to make
 *   bake           9 ns a vertex of 16 bytes; upload 0.47 ms a MB
 *   free           0.12 ms a zone, 1 ms a region
 *   frame          0.6 ms; every 600 ms a server tick of 1 to 12 ms more
 * Assumed: the shape of every distribution, 40 us a GPU buffer, 40 us a held
 * packet, 30 to 100 ms of reading before a region can be made, a GPU that takes
 * 4 MB a ms, and that one unit in a hundred takes three to six times as long.
 * A machine 4x or 8x slower is slower at all of it but the reading.
 */
#include "worldstream/test/fake_client.h"

#include <math.h>

enum
{
    FRAMES_MAX = 40000,
    JOBS_MAX = 400,
    RUNS_MAX = 4000,
};

enum Scenario
{
    TELEPORT,
    WALK_8,
    WALK_32,
    CHASED, /* a teleport, and two walks while it still streams */
    DENSE,
    SPARSE,
    LOST, /* the GPU, half way */
    SCENARIOS,
    /* A walk, a second, and back: what is measured is the way back. */
    BACK_8 = SCENARIOS,
    BACK_32,
    SCENARIOS_ALL
};

static char const* const g_scenario[SCENARIOS_ALL] = {
    "teleport", "walk 8", "walk 32", "chased", "dense", "sparse", "GPU lost", "back 8", "back 32",
};

struct Setup
{
    double hz;
    double slow;
    double own_us; /* the frame's own work, its median, on the fast machine */
    /* So much after the pace the pacer has the next frame begin. */
    double slack_us;
    /* The sliced work then goes on to there, and not to the pace's end. */
    bool to_the_next;
    bool worker;
    enum Scenario scenario;
    uint32_t part_bytes;
    uint64_t ahead_bytes;
    int held_packets; /* -1: 0 to 200 */
    bool packets_in_commit;
    /* Every frame's own work is as long as the frame. */
    bool full;
    double maker_step_us;
    bool bakes;
    uint64_t gpu_ahead; /* the renderer's budget over a picture; 0: ahead_bytes */
    bool gpu_forgets;   /* it does not say what it holds still */
    bool soft; /* no GPU: a landed zone is up */
    double gpu_share;
};

struct Totals
{
    int runs;
    long frames;
    long over;
    long missed;
    long late_own; /* late by their own work */
    double longest_ms;
    int longest_unit; /* the command that ended the furthest over */
    double walkable[RUNS_MAX];
    double near[RUNS_MAX];
    double whole[RUNS_MAX];
    double parts;
    double held_mb;
    /* MB, a run's most, on the average: of one picture, on the GPU, and of what
     * the game has of zones; and the furthest any run went over a picture. */
    double picture_mb;
    double gpu_mb;
    double game_mb;
    double gpu_over;
    double game_over;
    /* Buffers made, and free ones taken. */
    double made;
    double reused;
    double found; /* zones the renderer still held */
    double made_zones;
    long over_by[WORLD_STREAM_COMMAND_COUNT + 2];
    long commands;
    /* By kind of the ledger: asks refused, and the most frames in a row that one
     * waited, summed over the runs. */
    double refused[LEDGER_KIND_COUNT];
    double waited[LEDGER_KIND_COUNT];
};

struct Job
{
    WorldStreamId id;
    bool region;
    double left_us; /* of work */
    double ready_us;
};

struct Sim
{
    struct FakeClient client;
    struct Ledger ledger;
    struct Setup setup;
    double now_us;
    uint64_t rng;     /* the rebuild's */
    uint64_t rng_own; /* the frames' own */
    struct Job job[JOBS_MAX];
    int jobs;
    double worker_free_us;
    double gpu_free_us;
    double begun_us;
    double unit_us; /* what the last unit took */
};

static struct Sim g_sim;

static double
rnd01(uint64_t* rng)
{
    *rng ^= *rng << 13;
    *rng ^= *rng >> 7;
    *rng ^= *rng << 17;
    return (double)(*rng >> 11) / 9007199254740992.0;
}

static double
lognormal(
    uint64_t* rng,
    double median,
    double spread)
{
    double const u = rnd01(rng) + 1e-12;
    double const v = rnd01(rng);
    return median * exp(spread * sqrt(-2 * log(u)) * cos(6.283185307 * v));
}

static uint64_t
sim_clock(void* ud)
{
    return (uint64_t)((struct Sim*)ud)->now_us;
}

/* A unit of work of `us` on the fast machine runs here. */
static void
work(
    struct Sim* sim,
    double us)
{
    double j = lognormal(&sim->rng, 1, 0.25);
    if( rnd01(&sim->rng) < 0.01 )
        j *= 3 + 3 * rnd01(&sim->rng);
    sim->unit_us = us * j * sim->setup.slow;
    sim->now_us += sim->unit_us;
}

/* ---- the world ---------------------------------------------------------------- */

static double
zone_bytes(
    struct Sim const* sim,
    uint32_t map)
{
    double const median = sim->setup.scenario == DENSE    ? 560e3
                          : sim->setup.scenario == SPARSE ? 70e3
                                                          : 250e3;
    uint64_t rng = (uint64_t)map * 0x9e3779b97f4a7c15ull | 1;
    double bytes;
    (void)rnd01(&rng);
    bytes = lognormal(&rng, median, 1.05);
    return bytes > 4.5e6 ? 4.5e6 : bytes < 4e3 ? 4e3 : bytes;
}

static void
fill_zone(
    struct Sim* sim,
    struct FakeZone* zone)
{
    uint32_t bytes = (uint32_t)zone_bytes(sim, zone->map);
    uint32_t const units = 1 + (uint32_t)(bytes * 0.15 / 1024);

    zone->parts = 0;
    while( bytes > 0 )
    {
        uint32_t const most = sim->setup.part_bytes;
        uint32_t const part = bytes < most ? bytes : most;
        assert(zone->parts < FAKE_PARTS);
        zone->part[zone->parts++] = (struct WorldStreamPart){ part, part / 16 };
        bytes -= part;
    }
    fake_zone_made(&sim->client, zone, units);
}

/* ---- makers -------------------------------------------------------------------- */

static void
job_add(
    struct Sim* sim,
    struct WorldStreamCommand const* cmd)
{
    bool const region = cmd->type == WORLD_STREAM_MAKE_REGION;
    double const us =
        region ? 7000
               : 110 + 1000 * zone_bytes(sim, fake_zone(&sim->client, cmd->id)->map) / 4.5e6;
    struct Job* job = &sim->job[sim->jobs++];
    double from = sim->now_us;

    assert(sim->jobs <= JOBS_MAX);
    *job = (struct Job){ .id = cmd->id, .region = region, .left_us = us };
    if( region )
        from += 30000 + 70000 * rnd01(&sim->rng);
    if( sim->setup.worker )
    {
        /* One worker, one at a time, a message there and one back. */
        double const start = from > sim->worker_free_us ? from : sim->worker_free_us;
        sim->worker_free_us = start + us * sim->setup.slow * lognormal(&sim->rng, 1, 0.25);
        job->ready_us = sim->worker_free_us + 300 +
                        (rnd01(&sim->rng) < 0.1 ? 20000 * rnd01(&sim->rng) : 0);
    }
    else
        job->ready_us = from;
}

static void
job_drop(
    struct Sim* sim,
    WorldStreamId id)
{
    for( int i = 0; i < sim->jobs; i++ )
        if( sim->job[i].id == id )
        {
            sim->job[i] = sim->job[--sim->jobs];
            return;
        }
}

static void
job_done(
    struct Sim* sim,
    int i)
{
    struct Job const job = sim->job[i];
    /* In order, as they were asked for. */
    memmove(&sim->job[i], &sim->job[i + 1], (size_t)(--sim->jobs - i) * sizeof(sim->job[0]));
    if( job.region )
        fake_region_made(&sim->client, fake_region(&sim->client, job.id), 16000);
    else
        fill_zone(sim, fake_zone(&sim->client, job.id));
}

/* What the worker has sent back is taken up at the start of a frame. */
static void
worker_answers(struct Sim* sim)
{
    for( int i = 0; i < sim->jobs; )
        if( sim->job[i].ready_us <= sim->now_us )
            job_done(sim, i);
        else
            i++;
}

/* A step of the first maker here that can go on. */
static bool
maker_step(struct Sim* sim)
{
    for( int i = 0; !sim->setup.worker && i < sim->jobs; i++ )
    {
        struct Job* job = &sim->job[i];
        double const step =
            job->left_us < sim->setup.maker_step_us ? job->left_us : sim->setup.maker_step_us;
        if( job->ready_us > sim->now_us )
            continue;
        if( !Ledger_AskUpTo(&sim->ledger, LEDGER_BUILD, 1, 1, 0) )
            return false;
        work(sim, step);
        job->left_us -= step;
        if( job->left_us <= 0 )
            job_done(sim, i);
        return true;
    }
    return false;
}

/* ---- commands -------------------------------------------------------------------- */

static void
perform(
    struct Sim* sim,
    struct WorldStreamCommand const* cmd)
{
    uint32_t const packets = sim->client.held;
    double const n = cmd->amount;
    double us = 10;

    switch( cmd->type )
    {
    case WORLD_STREAM_LAND_REGION:
        us = 3 + 0.31 * n;
        break;
    case WORLD_STREAM_FREE_REGION:
        us = 3 + 0.0625 * n;
        break;
    case WORLD_STREAM_COMMIT:
        us = 60;
        break;
    case WORLD_STREAM_PACKETS:
        us = 40 * n;
        break;
    case WORLD_STREAM_LAND:
        us = 3 + 4 * n;
        break;
    case WORLD_STREAM_BAKE:
        us = 2 + 0.009 * n;
        break;
    case WORLD_STREAM_BUFFER:
        /* A free one costs its bookkeeping. */
        us = 0;
        break;
    case WORLD_STREAM_SEND:
        us = 20 + 0.46 * cmd->gpu_bytes / 1024;
        break;
    case WORLD_STREAM_SHOW:
        us = 5 + n;
        break;
    case WORLD_STREAM_FREE:
        us = 3 + 1.8 * n;
        break;
    default:
        break;
    }
    if( cmd->type == WORLD_STREAM_BUFFER )
    {
        fake_perform(&sim->client, cmd);
        work(sim, sim->client.buffer_reused ? 5 : 40);
    }
    else
    {
        work(sim, us);
        fake_perform(&sim->client, cmd);
    }
    if( cmd->type == WORLD_STREAM_MAKE_REGION || cmd->type == WORLD_STREAM_MAKE )
        job_add(sim, cmd);
    if( cmd->type == WORLD_STREAM_CANCEL_REGION || cmd->type == WORLD_STREAM_CANCEL )
        job_drop(sim, cmd->id);
    if( cmd->type == WORLD_STREAM_SEND )
    {
        double const from = sim->now_us > sim->gpu_free_us ? sim->now_us : sim->gpu_free_us;
        sim->gpu_free_us = from + cmd->gpu_bytes / 4194.0 * sim->setup.slow;
        fake_part_up(&sim->client, fake_zone(&sim->client, cmd->id));
    }
    if( cmd->type == WORLD_STREAM_COMMIT && sim->setup.packets_in_commit && packets > 0 )
    {
        double const before = sim->unit_us;
        work(sim, 40.0 * packets);
        sim->unit_us += before;
        sim->client.held = 0;
        WorldStream_Held(sim->client.ws, 0);
    }
}

/* ---- a run ------------------------------------------------------------------------ */

static double
own_work_us(
    struct Sim* sim,
    int frame,
    int first_tick)
{
    double const period = 1e6 / sim->setup.hz;
    int const tick_every = (int)(600000 / period);
    double us = lognormal(&sim->rng_own, sim->setup.own_us, 0.3) * sim->setup.slow;
    double const tick = 1000 + 11000 * rnd01(&sim->rng_own);

    if( sim->setup.full )
        return period * (0.99 + 0.08 * rnd01(&sim->rng_own));
    if( (frame + first_tick) % tick_every == 0 )
        us += tick * sim->setup.slow;
    return us;
}

static void
want(
    struct Sim* sim,
    int32_t x,
    int32_t z)
{
    struct WorldStreamWindow const window = { x, z, 13 };
    fake_want(&sim->client, window, 0);
    WorldStream_PlayerAt(sim->client.ws, x + 6, z + 6);
    sim->client.gpu.player_x = x + 6;
    sim->client.gpu.player_z = z + 6;
}

/* Refreshes that showed no new picture, for pictures done at these times. */
struct Display
{
    long last;
    long missed;
};

static void
display(
    struct Display* d,
    double done_us,
    double period)
{
    long const at = (long)ceil(done_us / period);
    if( at > d->last + 1 )
        d->missed += at - d->last - 1;
    if( at > d->last )
        d->last = at;
}

/* Frames until all of the wanted window is there. */
static void
settle(struct Sim* sim)
{
    struct FakeClient* c = &sim->client;
    double const period = 1e6 / sim->setup.hz;

    for( int f = 0; f < FRAMES_MAX && !(WorldStream_Idle(c->ws) && WorldStream_Whole(c->ws)); f++ )
    {
        struct WorldStreamCommand cmd;
        double const begin = sim->now_us;
        c->frame++;
        Ledger_Open(&sim->ledger, (uint64_t)begin, (uint32_t)period);
        sim->now_us += sim->setup.own_us * sim->setup.slow;
        Ledger_Drawn(&sim->ledger, (uint64_t)(begin + period));
        WorldStream_Frame(c->ws);
        fake_cut(c);
        worker_answers(sim);
        do
            while( WorldStream_Next(c->ws, &sim->ledger, &cmd) )
                perform(sim, &cmd);
        while( maker_step(sim) );
        Ledger_Done(&sim->ledger);
        if( sim->now_us < begin + period )
            sim->now_us = begin + period;
    }
}

static void
run(
    struct Setup setup,
    uint64_t seed,
    struct Totals* t)
{
    struct Sim* sim = &g_sim;
    struct FakeClient* c = &sim->client;
    double const period = 1e6 / setup.hz;
    struct WorldStreamLimits const limits = {
        .side_max = 13,
        .ahead_bytes = setup.ahead_bytes,
        .zone_bytes_guess = 400000,
        .free_after_frames = 0,
        .sends = !setup.soft,
        .bakes = setup.bakes && !setup.soft,
    };
    struct Display with = { 0, 0 };
    struct Display without = { 0, 0 };
    double walkable = 0;
    double near = 0;
    double whole = 0;
    double bare_us; /* the same frames alone: when the next one starts */
    bool lost = false;
    int asked = 0;
    int first_tick;
    int frames = 0;
    int32_t const x = 400 + (int32_t)(seed % 1000);

    memset(sim, 0, offsetof(struct Sim, job));
    sim->jobs = 0;
    sim->worker_free_us = 0;
    sim->gpu_free_us = 0;
    sim->setup = setup;
    fake_open(c, limits);
    if( setup.gpu_ahead )
        c->gpu.ahead = setup.gpu_ahead;
    c->gpu_forgets = setup.gpu_forgets;
    sim->rng = seed * 0x9e3779b97f4a7c15ull + 77;
    sim->rng_own = seed * 0xd1342543de82ef95ull + 5;
    sim->now_us = period;
    Ledger_Init(&sim->ledger, sim_clock, sim);
    /* A quarter of what the GPU takes, and no more than a browser is given. */
    sim->ledger.gpu_bytes_per_ms = (uint32_t)(4194304.0 / setup.slow * setup.gpu_share);
    if( sim->ledger.gpu_bytes_per_ms > 960000 )
        sim->ledger.gpu_bytes_per_ms = 960000;
    for( int k = LEDGER_FIRST_LATE; k < LEDGER_KIND_COUNT; k++ )
        sim->ledger.kind[k].late = true;
    first_tick = (int)(rnd01(&sim->rng_own) * 600000 / period);

    /* A world to walk from, and a ledger that has seen one. */
    want(sim, x, 100);
    settle(sim);
    if( setup.scenario == BACK_8 || setup.scenario == BACK_32 )
    {
        int const step = setup.scenario == BACK_8 ? 1 : 4;
        want(sim, x + step, 100);
        settle(sim);
    }
    sim->now_us = ceil(sim->now_us / period + 5) * period;
    bare_us = sim->now_us;
    with.last = without.last = (long)(sim->now_us / period + 0.5);
    memset(c->commands, 0, sizeof(c->commands));
    c->zone_bytes_max = c->zone_bytes;
    c->picture_max = fake_drawn(c);
    c->gpu.bytes_max = c->gpu.bytes;
    c->gpu.picture_max = gpu_drawn(&c->gpu);
    c->gpu.made = 0;
    c->gpu.reused = 0;
    c->gpu.found = 0;

    sim->begun_us = sim->now_us;
    c->held = setup.held_packets >= 0 ? (uint32_t)setup.held_packets
                                      : (uint32_t)(200 * rnd01(&sim->rng));
    WorldStream_Held(c->ws, c->held);
    for( ; frames < FRAMES_MAX; frames++ )
    {
        struct WorldStreamCommand cmd;
        double const start = sim->now_us;
        double const own = own_work_us(sim, frames, first_tick);
        double const due = (floor(start / period + 1e-6) + 1) * period;
        double const wait = sim->gpu_free_us > start ? sim->gpu_free_us - start : 0;
        double drawn;
        int last_unit = WORLD_STREAM_COMMAND_COUNT + 1; /* the wait for the GPU */

        if( asked == 0 || (setup.scenario == CHASED && asked < 3 &&
                              sim->now_us > sim->begun_us + asked * 150000.0) )
        {
            int32_t const step = setup.scenario == WALK_8                  ? 1
                                 : setup.scenario == BACK_8                ? -1
                                 : setup.scenario == BACK_32               ? -4
                                 : setup.scenario == WALK_32 || asked > 0 ? 4
                                                                          : 300;
            want(sim, c->now < 0 ? x : c->region[c->now].window.base_x + step + (asked > 0), 100);
            asked++;
        }
        if( setup.scenario == LOST && !lost && c->now >= 0 && c->region[c->now].id == c->want_id &&
            WorldStream_Stats(c->ws).shown > 80 )
        {
            fake_lost(c);
            lost = true;
        }
        c->frame++;
        Ledger_Open(&sim->ledger, (uint64_t)start, (uint32_t)period);
        sim->now_us += own + wait;
        drawn = sim->now_us;
        display(&with, drawn, period);
        Ledger_Drawn(
            &sim->ledger,
            sim->setup.slack_us > 0 && !sim->setup.to_the_next
                ? Ledger_FrameEnd(&sim->ledger, (uint64_t)(due + sim->setup.slack_us))
                : (uint64_t)(due + sim->setup.slack_us));
        WorldStream_Frame(c->ws);
        fake_cut(c);
        worker_answers(sim);
        for( ;; )
        {
            double const before = sim->now_us;
            if( WorldStream_Next(c->ws, &sim->ledger, &cmd) )
                perform(sim, &cmd);
            else if( !maker_step(sim) )
                break;
            else
                cmd.type = WORLD_STREAM_COMMAND_COUNT;
            t->commands++;
            if( before <= due && sim->now_us > due )
                last_unit = (int)cmd.type;
        }
        Ledger_Done(&sim->ledger);
        for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
        {
            t->refused[k] += sim->ledger.kind[k].refused;
            sim->ledger.kind[k].refused = 0;
            t->waited[k] += sim->ledger.kind[k].wanted && !sim->ledger.kind[k].ran;
        }
        fake_check_shown(c);

        /* The same frame alone. */
        t->late_own += own > period;
        if( start + own <= due && sim->now_us > due )
        {
            t->over++;
            t->over_by[last_unit]++;
            if( (sim->now_us - due) / 1000 > t->longest_ms )
            {
                t->longest_ms = (sim->now_us - due) / 1000;
                t->longest_unit = last_unit;
            }
        }
        display(&without, bare_us + own, period);
        bare_us = bare_us + own > (floor(bare_us / period + 1e-6) + 1) * period
                      ? bare_us + own
                      : (floor(bare_us / period + 1e-6) + 1) * period;
        if( sim->now_us < due )
            sim->now_us = due;
        if( asked < (setup.scenario == CHASED ? 3 : 1) )
            continue;
        if( !walkable && WorldStream_Walkable(c->ws) )
            walkable = sim->now_us - sim->begun_us;
        if( !near && walkable && WorldStream_Near(c->ws) )
            near = sim->now_us - sim->begun_us;
        if( !whole && WorldStream_Whole(c->ws) )
            whole = sim->now_us - sim->begun_us;
        if( whole && walkable && WorldStream_Idle(c->ws) )
            break;
    }
    if( frames < FRAMES_MAX )
        fake_check_whole(c);
    else
        FAKE_CHECK(c, false, "it never ends: %s", g_scenario[setup.scenario]);
    assert(t->runs < RUNS_MAX);
    t->walkable[t->runs] = walkable / 1000;
    t->near[t->runs] = near / 1000;
    t->whole[t->runs] = whole / 1000;
    t->runs++;
    t->frames += frames;
    t->missed += with.missed - without.missed;
    t->parts += c->commands[WORLD_STREAM_SEND];
    t->held_mb += (double)WorldStream_Stats(c->ws).held_bytes_max / 1e6;
    if( fake_drawn(c) > c->picture_max )
        c->picture_max = fake_drawn(c);
    if( gpu_drawn(&c->gpu) > c->gpu.picture_max )
        c->gpu.picture_max = gpu_drawn(&c->gpu);
    t->picture_mb += (double)c->picture_max / 1e6;
    t->gpu_mb += (double)c->gpu.bytes_max / 1e6;
    t->game_mb += (double)c->zone_bytes_max / 1e6;
    t->gpu_over = fmax(t->gpu_over, ((double)c->gpu.bytes_max - (double)c->gpu.picture_max) / 1e6);
    t->game_over = fmax(t->game_over, ((double)c->zone_bytes_max - (double)c->picture_max) / 1e6);
    t->made += c->gpu.made;
    t->reused += c->gpu.reused;
    t->found += c->gpu.found;
    t->made_zones += c->commands[WORLD_STREAM_MAKE];
    if( c->failures )
    {
        printf("a rule was broken: seed %llu\n", (unsigned long long)seed);
        exit(1);
    }
    fake_close(c);
}

/* ---- tables ----------------------------------------------------------------------- */

static int
compare(
    void const* a,
    void const* b)
{
    double const x = *(double const*)a;
    double const y = *(double const*)b;
    return x < y ? -1 : x > y;
}

static double
quantile(
    double* v,
    int n,
    double q)
{
    qsort(v, (size_t)n, sizeof(*v), compare);
    return v[(int)((n - 1) * q)];
}

static struct Setup
setup_of(
    double hz,
    double slow,
    bool worker,
    enum Scenario scenario)
{
    return (struct Setup){
        .hz = hz,
        .slow = slow,
        .own_us = 600,
        .worker = worker,
        .scenario = scenario,
        .part_bytes = 128u * 1024u,
        .ahead_bytes = 8u << 20,
        .held_packets = -1,
        .maker_step_us = 100,
        .bakes = true,
        .gpu_share = 0.25,
    };
}

static char const*
unit_name(int unit)
{
    return unit == WORLD_STREAM_COMMAND_COUNT       ? "maker"
           : unit == WORLD_STREAM_COMMAND_COUNT + 1 ? "GPU wait"
                                                    : WorldStream_CommandName(unit);
}

static struct Totals*
runs(
    struct Setup setup,
    int seeds)
{
    static struct Totals t;
    memset(&t, 0, sizeof(t));
    for( int s = 1; s <= seeds; s++ )
        run(setup, (uint64_t)s, &t);
    return &t;
}

static void
print(struct Totals* t)
{
    printf("over %4ld of %7ld  missed %+5ld  late alone %6ld  ms: walkable %4.0f (%4.0f)  near %4.0f "
           "(%4.0f)  whole %5.0f (%5.0f)  parts %4.0f  picture %3.0f MB  GPU %3.0f "
           "(%+3.0f)  game %3.0f (%+3.0f)  buffers %3.0f made %3.0f reused",
        t->over, t->frames, t->missed, t->late_own, quantile(t->walkable, t->runs, 0.5),
        quantile(t->walkable, t->runs, 0.95), quantile(t->near, t->runs, 0.5),
        quantile(t->near, t->runs, 0.95), quantile(t->whole, t->runs, 0.5),
        quantile(t->whole, t->runs, 0.95), t->parts / t->runs, t->picture_mb / t->runs,
        t->gpu_mb / t->runs, t->gpu_over, t->game_mb / t->runs, t->game_over, t->made / t->runs,
        t->reused / t->runs);
    for( int k = 0; k < WORLD_STREAM_COMMAND_COUNT + 2; k++ )
        if( t->over_by[k] )
            printf("  %s:%ld", unit_name(k), t->over_by[k]);
    if( t->over )
        printf("  (worst %.1f ms, %s)", t->longest_ms, unit_name(t->longest_unit));
    printf("\n");
}

static double const g_hz[] = { 60, 120, 144 };
static double const g_slow[] = { 1, 4, 8 };

/* Its own work alone fills the most of these frames: 4.8 ms of 8.3 or 6.9, and
 * the call that makes a GPU buffer is 0.3 more. */
static bool
hopeless(
    double hz,
    double slow)
{
    return slow > 4 && hz > 60;
}

/* What there may be at most beside one picture: 8 MB ahead, what three frames
 * in flight hold (up to 11 was seen), and zones larger than those before them
 * let expect, or that wait for a seam (up to 10). Two windows would be 72. */
#define OVER_MB 24.0

static long g_frames;
static long g_missed;
static double g_over_mb;

static long
scenarios(
    int seeds,
    bool say)
{
    long over = 0;
    for( int w = 0; w < 2; w++ )
        for( int h = 0; h < 3; h++ )
            for( int m = 0; m < 3; m++ )
                for( int s = 0; s < SCENARIOS; s++ )
                {
                    struct Totals* t;
                    if( !say && hopeless(g_hz[h], g_slow[m]) )
                        continue;
                    t = runs(setup_of(g_hz[h], g_slow[m], w, s), seeds);
                    g_over_mb = fmax(g_over_mb, fmax(t->gpu_over, t->game_over));
                    if( !hopeless(g_hz[h], g_slow[m]) )
                    {
                        over += t->over;
                        g_frames += t->frames;
                        g_missed += t->missed > 0 ? t->missed : 0;
                    }
                    if( !say && t->over == 0 )
                        continue;
                    printf("%-6s %3.0f Hz %1.0fx %-9s ", w ? "worker" : "inline", g_hz[h],
                        g_slow[m], g_scenario[s]);
                    print(t);
                }
    return over;
}

static void
parts(int seeds)
{
    uint32_t const kb[] = { 64, 128, 256, 512, 1024 };
    printf("\nPART SIZE (worker, teleport)\n");
    for( int h = 0; h < 3; h++ )
        for( int m = 0; m < 3; m++ )
            for( int k = 0; k < 5; k++ )
            {
                struct Setup s = setup_of(g_hz[h], g_slow[m], true, TELEPORT);
                s.part_bytes = kb[k] * 1024;
                printf("%3.0f Hz %1.0fx %4u KB ", g_hz[h], g_slow[m], kb[k]);
                print(runs(s, seeds));
            }
}

static void
ahead(int seeds)
{
    int const mb[] = { 0, 4, 8, 16, 32, 64 };
    printf("\nAHEAD (teleport, 60 Hz)\n");
    for( int w = 0; w < 2; w++ )
        for( int m = 0; m < 3; m++ )
        {
            for( int k = 0; k < 6; k++ )
            {
                struct Setup s = setup_of(60, g_slow[m], w, TELEPORT);
                s.ahead_bytes = (uint64_t)mb[k] << 20;
                printf("%-6s %1.0fx %2d MB ", w ? "worker" : "inline", g_slow[m], mb[k]);
                print(runs(s, seeds));
            }
        }
}

/* Never two worlds: the most a rebuild has, on the GPU and in the game, with a
 * renderer that lets go of what is live no more only when it needs the room
 * (fake_gpu.h), and without a GPU. */
static void
memory(int seeds)
{
    enum Scenario const which[] = { TELEPORT, WALK_8, WALK_32, CHASED, DENSE, LOST };
    printf("\nMEMORY (worker, 60 Hz): the most, and the furthest over one picture\n");
    for( int soft = 0; soft < 2; soft++ )
        for( int m = 0; m < 3; m++ )
            for( int k = 0; k < (soft ? 5 : 6); k++ )
            {
                struct Setup s = setup_of(60, g_slow[m], true, which[k]);
                s.soft = soft;
                printf("%-4s %1.0fx %-8s ", soft ? "soft" : "GPU", g_slow[m], g_scenario[which[k]]);
                print(runs(s, seeds));
            }
}

/* A walk back: how many zones are found again, by how much the renderer may keep. */
static void
back(int seeds)
{
    int const mb[] = { 8, 16, 32, 64 };
    printf("\nWALKING BACK (worker, 60 Hz), by the renderer's budget over a picture\n");
    for( int b = BACK_8; b <= BACK_32; b++ )
        for( int m = 0; m < 3; m++ )
            for( int k = -1; k < 4; k++ )
            {
                struct Setup s = setup_of(60, g_slow[m], true, b);
                struct Totals* t;
                s.gpu_forgets = k < 0;
                s.gpu_ahead = k < 0 ? 0 : (uint64_t)mb[k] << 20;
                t = runs(s, seeds);
                printf("%1.0fx %-7s %2d MB%s found %2.0f of %2.0f ", g_slow[m], g_scenario[b],
                    k < 0 ? 8 : mb[k], k < 0 ? ", not asked" : "           ", t->found / t->runs,
                    t->made_zones / t->runs);
                print(t);
            }
}

static void
packets(int seeds)
{
    int const held[] = { 0, 20, 50, 100, 200 };
    printf("\nHELD PACKETS (teleport, worker), in the commit or after it\n");
    for( int in = 0; in < 2; in++ )
        for( int m = 0; m < 3; m++ )
            for( int k = 0; k < 5; k++ )
            {
                struct Setup s = setup_of(60, g_slow[m], true, TELEPORT);
                s.held_packets = held[k];
                s.packets_in_commit = in;
                printf("%-6s %1.0fx %3d ", in ? "inside" : "after", g_slow[m], held[k]);
                print(runs(s, seeds));
            }
}

static void
starved(int seeds)
{
    printf("\nNOTHING LEFT in any frame (own work 99 to 107 %% of it)\n");
    for( int w = 0; w < 2; w++ )
        for( int h = 0; h < 3; h++ )
            for( int m = 0; m < 3; m++ )
            {
                struct Setup s = setup_of(g_hz[h], g_slow[m], w, TELEPORT);
                s.full = true;
                printf("%-6s %3.0f Hz %1.0fx ", w ? "worker" : "inline", g_hz[h], g_slow[m]);
                print(runs(s, seeds));
            }
}

/* The client as it is: 3.5 ms of its own a frame on the fast machine, at the paces a
 * native one is given. */
static double const g_pace_ms[] = { 7, 8, 20 };

static struct Setup
setup_paced(
    double pace_ms,
    enum Scenario scenario)
{
    struct Setup s = setup_of(1000 / pace_ms, 1, true, scenario);
    s.own_us = 3500;
    s.slack_us = 1500;
    return s;
}

/* The slices ending where the ledger says (Ledger_FrameEnd): how many of the runs had
 * frames over the pace that no late frame before them explains, or missed a refresh.
 * And, if `say`, the same going on to the next frame, and who was refused. */
static int
paces(
    int seeds,
    bool say)
{
    enum Scenario const which[] = { TELEPORT, WALK_8, DENSE };
    int broken = 0;

    if( say )
        printf(
            "\nPACE (worker, 1x, 3.5 ms of its own a frame, the next begun 1.5 ms after the pace), "
            "to the "
            "next frame or to the pace's end; asks refused a run / frames the kind waited\n");
    for( int h = 0; h < 3; h++ )
        for( int k = 0; k < 3; k++ )
            for( int next = say ? 1 : 0; next >= 0; next-- )
            {
                struct Setup s = setup_paced(g_pace_ms[h], which[k]);
                struct Totals* t;
                bool bad;

                s.to_the_next = next;
                t = runs(s, seeds);
                /* One that was late by its own work begins the next one late, and
                 * that ends its pace after the grid's. */
                bad = !next && (t->over > t->late_own || t->missed > 0);
                broken += bad;
                if( !say && !bad )
                    continue;
                printf(
                    "%2.0f ms %-8s %-4s ",
                    g_pace_ms[h],
                    g_scenario[which[k]],
                    next ? "next" : "end");
                print(t);
                printf("   ");
                for( int i = 0; say && i < LEDGER_KIND_COUNT; i++ )
                    if( t->refused[i] / t->runs >= 1 )
                        printf(
                            " %s %.0f/%.0f",
                            LedgerKindId_Name(i),
                            t->refused[i] / t->runs,
                            t->waited[i] / t->runs);
                printf("\n");
            }
    return broken;
}

/* What such a machine is better given: every second refresh. */
static void
halved(int seeds)
{
    printf("\nEIGHT TIMES SLOWER, at the display's rate and at half of it (teleport)\n");
    for( int w = 0; w < 2; w++ )
        for( int h = 1; h < 3; h++ )
            for( int half = 0; half < 2; half++ )
            {
                double const hz = half ? g_hz[h] / 2 : g_hz[h];
                printf("%-6s %3.0f Hz ", w ? "worker" : "inline", hz);
                print(runs(setup_of(hz, 8, w, TELEPORT), seeds));
            }
}

static void
makers(int seeds)
{
    double const step[] = { 50, 100, 250, 500, 1000 };
    printf("\nA MAKER'S STEP, on this thread (teleport), us on the 1x machine\n");
    for( int h = 0; h < 3; h++ )
        for( int m = 0; m < 3; m++ )
            for( int k = 0; k < 5; k++ )
            {
                struct Setup s = setup_of(g_hz[h], g_slow[m], false, TELEPORT);
                s.maker_step_us = step[k];
                printf("%3.0f Hz %1.0fx %4.0f us ", g_hz[h], g_slow[m], step[k]);
                print(runs(s, seeds));
            }
}

int
main(
    int argc,
    char** argv)
{
    char const* const what = argc > 1 ? argv[1] : "gate";
    int const seeds = argc > 2 ? atoi(argv[2]) : 20;
    bool const all = strcmp(what, "all") == 0;
    long over = 0;
    int broken = 0;

    assert(seeds > 0 && seeds <= RUNS_MAX);
    if( all || strcmp(what, "gate") == 0 || strcmp(what, "scenarios") == 0 )
        over = scenarios(seeds, strcmp(what, "gate") != 0);
    if( all || strcmp(what, "parts") == 0 )
        parts(seeds);
    if( all || strcmp(what, "ahead") == 0 )
        ahead(seeds);
    if( all || strcmp(what, "memory") == 0 )
        memory(seeds);
    if( all || strcmp(what, "back") == 0 )
        back(seeds);
    if( all || strcmp(what, "packets") == 0 )
        packets(seeds);
    if( all || strcmp(what, "starved") == 0 )
        starved(seeds);
    if( all || strcmp(what, "halved") == 0 )
        halved(seeds);
    if( all || strcmp(what, "makers") == 0 )
        makers(seeds);
    if( all || strcmp(what, "gate") == 0 || strcmp(what, "paces") == 0 )
        broken = paces(seeds, strcmp(what, "gate") != 0);
    if( g_frames )
        printf("worldstream_sim %s: %d seeds, %ld of %ld frames over the period, %ld refreshes missed, %.0f MB "
               "over one picture\n",
            what, seeds, over, g_frames, g_missed, g_over_mb);
    /* No refresh may be missed. A few frames may end just after their period (0.1 to 0.4 ms
     * at 144 Hz on a machine 4 times slower): 62 of 192,782. It was 3 of 277,744 while a
     * unit that cannot be cut had to fit eight times, and a slow phone then waited 14 s for
     * an area (LEDGER_TAIL_DIV, ledger.h). */
    return strcmp(what, "gate") == 0 &&
           (g_missed > 0 || over * 2000 > g_frames || g_over_mb > OVER_MB || broken > 0);
}
