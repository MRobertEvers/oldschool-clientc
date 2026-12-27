/*
 * The frame ledger (ledger.h, the module itself) on made-up frames, beside two
 * other ways to share them: the floors stacked one on another that it replaced,
 * and "look at the clock after each unit". For ranking a change to the ledger,
 * not for forecasting milliseconds: `make -C src ledger-sim`.
 *
 * A rebuild is 10-17 replies read, 109-127 zones baked and sent, a swap and
 * 400 chunks of old models freed, with 12 sounds decoded as it starts and two a
 * second. Where the costs come from:
 *   reply read    0.9-1.7 ms (M4, wasm, 4 MB)       logs/taskq/rebuild_worker_stage/NOTES.md
 *   bake          9 ns a vertex (M4, wasm); a Krait 60 (16.7 us a record of 277)
 *   zones         mean 25 k vertices, at most 282 k
 *   upload        0.47 ms a MB
 *   sound         median 0.6 ms, at most 12
 *   frame         0.3-0.9 ms on a desktop; 13.5-20 on the Moto X
 * Assumed: the shape of every distribution, what the browser takes after the
 * page, frees at 20 us a chunk. "slow" is the desktop times 3.5.
 *
 * THE DISPLAY: a frame that ends late starts the next one at once, and that one
 * still makes its own refresh if it is done in time (measured in Chrome and
 * WebKit, docs/FRAME_PACING.md). "missed" counts refreshes that showed no new
 * picture. A native device has no display to miss: "late" is time past the
 * 20 ms frame.
 */
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum
{
    SIM_UPLOAD,
    SIM_LAND,
    SIM_BAKE,
    SIM_PART,
    SIM_DECODE,
    SIM_FREE,
    SIM_KINDS
};

static int const sim_ledger_kind[SIM_KINDS] = { LEDGER_UPLOAD, LEDGER_SCENE, LEDGER_BAKE,
                                                LEDGER_PART,   LEDGER_SOUND, LEDGER_FREE };

/* The order each policy asks in. The ledger's is the client's: sounds first,
 * then the zones, then the next world. */
static int const order_ledger[SIM_KINDS] = { SIM_DECODE, SIM_UPLOAD, SIM_BAKE,
                                             SIM_LAND,   SIM_PART,   SIM_FREE };
static int const order_clock[SIM_KINDS] = { SIM_UPLOAD, SIM_LAND,   SIM_BAKE,
                                            SIM_PART,   SIM_DECODE, SIM_FREE };

enum Policy
{
    STACKED,
    CLOCK_AFTER,
    LEDGER,
};

enum
{
    UNITS_MAX = 40000,
    RESULTS_MAX = 4000,
    ZONES_MAX = 200,
    SEEDS = 10,
    REBUILDS = 20,
};

struct Device
{
    char const* name;
    double scale;
    double own_ms;
    double own_spread;
    double tick_ms;
    double period_us;
    double browser_us;
    bool phone;
    bool native;
};

struct Way
{
    char const* name;
    enum Policy policy;
    bool split;
    bool sized;
    bool counted;
    uint32_t bytes_per_ms;
    uint32_t clock_step;
};

struct Unit
{
    double cost;
    double born;
    uint32_t amount;
    uint32_t bytes;
    int zone;
};

struct Work
{
    struct Unit unit[UNITS_MAX];
    int count;
    int at;
};

struct Result
{
    double whole_ms[RESULTS_MAX];
    int wholes;
    double wait_ms[UNITS_MAX];
    int waits;
    double missed;
    double late_ms;
    double longest_ms;
    double most_mb;
};

static struct Work work[SIM_KINDS];
static struct Unit zone_upload[UNITS_MAX];
static int zone_first[ZONES_MAX];
static int zone_pieces[ZONES_MAX];
static int uploads_total;
static int uploads_done;
static bool landed;
static double now_us;
static uint32_t clock_step;
static uint64_t rng;
static struct Result* result;
static double frame_mb;

static double
random01(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (double)(rng >> 11) / 9007199254740992.0;
}

static double
lognormal(
    double median,
    double spread)
{
    double const u = random01() + 1e-12;
    double const v = random01();
    return median * exp(spread * sqrt(-2 * log(u)) * cos(6.283185307 * v));
}

static double
at_most(
    double value,
    double limit)
{
    return value < limit ? value : limit;
}

/* One unit in a hundred takes three to six times as long. */
static double
jitter(void)
{
    double j = lognormal(1, 0.25);
    if( random01() < 0.01 )
        j *= 3 + 3 * random01();
    return j;
}

static uint64_t
sim_clock(void* ud)
{
    (void)ud;
    return (uint64_t)now_us / clock_step * clock_step;
}

static void
add(int kind,
    double cost,
    uint32_t amount,
    uint32_t bytes,
    int zone)
{
    struct Work* w = &work[kind];
    assert(w->count < UNITS_MAX);
    w->unit[w->count++] = (struct Unit){ cost, now_us, amount > 0 ? amount : 1, bytes, zone };
}

static bool
ready(int kind)
{
    return work[kind].at < work[kind].count;
}

static double
other_scale(struct Device const* d)
{
    return d->phone ? 6 : d->scale;
}

static void
add_decode(
    struct Device const* d,
    struct Way const* way)
{
    double const cost = at_most(lognormal(600, 1.0), 12000);
    uint32_t const amount = way->sized ? (uint32_t)(cost / 14 / lognormal(1, 0.2)) + 1 : 1;
    add(SIM_DECODE, cost * other_scale(d), amount, 0, 0);
}

static void
add_zone(
    struct Device const* d,
    struct Way const* way,
    int zone)
{
    double const vertices = at_most(lognormal(16700, 0.9), 282000);
    double const us_per_vertex = (d->phone ? 60 : 9 * d->scale) / 1000;
    double const piece = way->split ? 262144 : vertices * 16;
    double left = vertices;
    uint32_t run = 0;

    while( left > 0 )
    {
        double const record = at_most(at_most(lognormal(90, 1.5) + 3, 65536), left);
        if( run > 0 && run + record > 4096 )
        {
            add(SIM_BAKE, run * us_per_vertex * jitter(), run, 0, -1);
            run = 0;
        }
        run += (uint32_t)record + 1;
        left -= record;
    }
    add(SIM_BAKE, run * us_per_vertex * jitter(), run, 0, zone);
    zone_first[zone] = uploads_total;
    for( double bytes = vertices * 16; bytes > 0; bytes -= piece )
    {
        double const b = at_most(bytes, piece);
        zone_upload[uploads_total++] =
            (struct Unit){ b / 1e6 * 470 * other_scale(d) * jitter() + 10,
                           0,
                           (uint32_t)(b / 1024) + 1,
                           (uint32_t)b,
                           zone };
    }
    zone_pieces[zone] = uploads_total - zone_first[zone];
}

static void
add_rebuild(
    struct Device const* d,
    struct Way const* way)
{
    int const parts = 10 + (int)(random01() * 8);
    int const cut = way->split ? 1 + (int)(1300 * d->scale / 400) : 1;
    int const zones = 109 + (int)(random01() * 19);

    for( int k = 0; k < SIM_KINDS; k++ )
        if( k != SIM_DECODE || !ready(k) )
            work[k].count = work[k].at = 0;
    uploads_total = uploads_done = 0;
    landed = false;
    for( int i = 0; i < parts; i++ )
    {
        double const cost = (900 + 800 * random01()) * d->scale;
        for( int j = 0; j < cut; j++ )
            add(SIM_PART, cost / cut * (cut > 1 ? jitter() : 1), 4096u / (uint32_t)cut, 0, 0);
    }
    for( int z = 0; z < zones; z++ )
        add_zone(d, way, z);
    for( int i = 0; i < 12; i++ )
        add_decode(d, way);
}

static void
run_unit(
    int kind,
    struct Device const* d)
{
    struct Unit const u = work[kind].unit[work[kind].at++];
    now_us += u.cost;
    frame_mb += u.bytes / 1e6;
    if( kind == SIM_DECODE && result->waits < UNITS_MAX )
        result->wait_ms[result->waits++] = (now_us - u.born) / 1000;
    if( kind == SIM_BAKE && u.zone >= 0 )
        for( int i = 0; i < zone_pieces[u.zone]; i++ )
        {
            struct Unit const* piece = &zone_upload[zone_first[u.zone] + i];
            add(SIM_UPLOAD, piece->cost, piece->amount, piece->bytes, u.zone);
        }
    if( kind == SIM_UPLOAD && ++uploads_done == uploads_total )
        add(SIM_LAND, 1500 * other_scale(d), 1, 0, 0);
    if( kind == SIM_LAND )
    {
        landed = true;
        for( int i = 0; i < 400; i++ )
            add(SIM_FREE, 20 * other_scale(d), 64, 0, 0);
    }
}

static bool
ledger_ask_unit(
    struct Ledger* l,
    int kind)
{
    struct Unit const* u = &work[kind].unit[work[kind].at];
    return ready(kind) && Ledger_Ask(l, sim_ledger_kind[kind], u->amount, u->bytes);
}

static void
ledger_slices(
    struct Ledger* l,
    struct Device const* d,
    double start)
{
    bool more = true;
    int const starved = Ledger_Starved(l);

    (void)start;
    for( int k = 0; k < SIM_KINDS; k++ )
        if( sim_ledger_kind[k] == starved && ledger_ask_unit(l, k) )
            run_unit(k, d);
    while( more )
    {
        more = false;
        for( int i = 0; i < SIM_KINDS && !more; i++ )
            if( ledger_ask_unit(l, order_ledger[i]) )
            {
                run_unit(order_ledger[i], d);
                more = true;
            }
    }
    Ledger_Done(l);
}

/* The reserve and the floor the ledger starts with, the clock read after. */
static void
clock_slices(
    struct Device const* d,
    double start)
{
    double end = start + d->period_us - 1000;
    bool first = true;

    if( end < now_us + d->period_us / 8 )
        end = now_us + d->period_us / 8;
    for( ; first || now_us < end; first = false )
    {
        int i = 0;
        while( i < SIM_KINDS && !ready(order_clock[i]) )
            i++;
        if( i == SIM_KINDS )
            return;
        run_unit(order_clock[i], d);
    }
}

static void
background_until(
    struct Device const* d,
    double end,
    bool one)
{
    for( ; one || now_us < end; one = false )
    {
        int const kind = ready(SIM_PART) ? SIM_PART : SIM_DECODE;
        if( !ready(kind) )
            return;
        run_unit(kind, d);
    }
}

/* Before the ledger: 2 ms for the background and 0.5 for frees before the
 * draw, a bake with a target of its own after it, then what was left. */
static void
stacked_before(struct Device const* d)
{
    double const frees = now_us + 500;
    if( ready(SIM_LAND) )
        run_unit(SIM_LAND, d);
    if( ready(SIM_PART) || ready(SIM_DECODE) )
        background_until(d, now_us + 2000, true);
    while( ready(SIM_FREE) && now_us < frees )
        run_unit(SIM_FREE, d);
}

static void
stacked_after(
    struct Device const* d,
    double start)
{
    static double us_per_vertex;
    double const target = d->native ? 6000 : 12000;
    double const most = d->native ? 4000 : 10000;
    double const spent = now_us - start;
    double const began = now_us;
    double budget = target - spent;
    double vertices = 0;
    double const slack = start + (d->native ? d->period_us : d->period_us * 0.75);

    budget = budget < 2000 ? 2000 : budget > most ? most : budget;
    while( ready(SIM_UPLOAD) || ready(SIM_BAKE) )
    {
        double amount;
        if( ready(SIM_UPLOAD) )
        {
            run_unit(SIM_UPLOAD, d);
            continue;
        }
        amount = work[SIM_BAKE].unit[work[SIM_BAKE].at].amount;
        if( vertices > 0 && now_us + us_per_vertex * amount > began + budget )
            break;
        vertices += amount;
        run_unit(SIM_BAKE, d);
    }
    if( vertices > 1024 )
        us_per_vertex = us_per_vertex > 0 ? (us_per_vertex * 3 + (now_us - began) / vertices) / 4
                                          : (now_us - began) / vertices;
    if( now_us < slack )
        background_until(d, slack, false);
}

static void
ledger_begin(
    struct Ledger* l,
    struct Device const* d,
    struct Way const* way)
{
    Ledger_Init(l, sim_clock, NULL);
    l->clock_step_us = way->clock_step;
    l->gpu_bytes_per_ms = way->bytes_per_ms;
    l->display_paced = !d->native;
    for( int k = 0; k < SIM_KINDS; k++ )
        l->kind[sim_ledger_kind[k]].late = k != SIM_DECODE;
    Ledger_SetCounted(l, way->counted);
    l->kind[LEDGER_UPLOAD].counted_amount = LEDGER_NO_LIMIT;
    l->kind[LEDGER_BAKE].counted_amount = 3 * 65536;
    l->kind[LEDGER_PART].counted_amount = 8192;
    l->kind[LEDGER_SOUND].counted_amount = 100;
    l->kind[LEDGER_FREE].counted_amount = 1600;
}

/* One frame from `now_us`; `*refresh` is the display's, which this frame is
 * for. */
static void
run_frame(
    struct Ledger* l,
    struct Device const* d,
    struct Way const* way,
    double* refresh,
    double tick_us)
{
    double const start = now_us;
    double const half = d->own_ms * 500;
    double const logic = lognormal(half, d->own_spread) + tick_us;
    double const draw = lognormal(half, d->own_spread);
    double const browser = lognormal(d->browser_us, 0.6);
    double made;

    frame_mb = 0;
    if( way->policy == LEDGER )
    {
        Ledger_Open(l, (uint64_t)start, (uint32_t)d->period_us);
        while( ledger_ask_unit(l, SIM_DECODE) )
            run_unit(SIM_DECODE, d);
        Ledger_Done(l);
    }
    now_us += logic;
    if( way->policy == STACKED )
        stacked_before(d);
    now_us += draw;
    /* The stacked bake ran before the page gave the picture away. */
    made = now_us + browser;
    if( way->policy == LEDGER )
    {
        Ledger_Drawn(l, (uint64_t)(start + d->period_us));
        now_us += browser;
        ledger_slices(l, d, start);
    }
    else if( way->policy == CLOCK_AFTER )
    {
        clock_slices(d, start);
        made = now_us + browser;
        now_us += browser;
    }
    else
    {
        stacked_after(d, start);
        made = now_us + browser;
        now_us += browser;
    }
    if( frame_mb > result->most_mb )
        result->most_mb = frame_mb;
    if( now_us - start > result->longest_ms * 1000 )
        result->longest_ms = (now_us - start) / 1000;
    if( d->native )
    {
        if( now_us > start + d->period_us )
            result->late_ms += (now_us - start - d->period_us) / 1000;
        else
            now_us = start + d->period_us;
        return;
    }
    /* The picture was for the refresh after this frame's. */
    if( made > *refresh + d->period_us )
        result->missed += 1;
    *refresh += d->period_us;
    while( *refresh + d->period_us <= now_us )
    {
        *refresh += d->period_us;
        result->missed += 1;
    }
    if( now_us < *refresh )
        now_us = *refresh;
}

static void
simulate(
    struct Device const* d,
    struct Way const* way,
    struct Result* r)
{
    memset(r, 0, sizeof(*r));
    result = r;
    clock_step = way->clock_step;
    for( int seed = 1; seed <= SEEDS; seed++ )
    {
        struct Ledger l;
        double refresh = 1e6;
        double next_tick = 1e6;

        ledger_begin(&l, d, way);
        for( int k = 0; k < SIM_KINDS; k++ )
            work[k].count = work[k].at = 0;
        now_us = 1e6;
        for( int rebuild = 0; rebuild < REBUILDS; rebuild++ )
        {
            double const began = now_us;
            double ended = 0;

            rng = 0x9E3779B97F4A7C15ull * (uint64_t)(seed * 1000 + rebuild + 1);
            add_rebuild(d, way);
            while( ended == 0 || now_us < ended + 1e6 )
            {
                double tick = 0;
                if( now_us >= next_tick )
                {
                    tick = lognormal(d->tick_ms * 1000, 0.6);
                    next_tick = now_us + 600000;
                }
                if( random01() < 2 * d->period_us / 1e6 )
                    add_decode(d, way);
                run_frame(&l, d, way, &refresh, tick);
                if( landed && ended == 0 )
                {
                    ended = now_us;
                    r->whole_ms[r->wholes++] = (ended - began) / 1000;
                }
                if( now_us - began > 60e6 )
                {
                    printf("  %s: a rebuild took over a minute\n", way->name);
                    return;
                }
            }
        }
    }
}

static int
by_value(
    void const* a,
    void const* b)
{
    double const x = *(double const*)a;
    double const y = *(double const*)b;
    return (x > y) - (x < y);
}

static void
print_result(
    struct Device const* d,
    struct Way const* way,
    struct Result* r)
{
    qsort(r->whole_ms, (size_t)r->wholes, sizeof(double), by_value);
    qsort(r->wait_ms, (size_t)r->waits, sizeof(double), by_value);
    printf(
        "  %-26s whole ms %5.0f (p95 %5.0f)  %s a rebuild %7.2f  longest frame %5.1f ms  "
        "most MB a frame %4.1f  sound waits ms %4.0f (p95 %5.0f)\n",
        way->name,
        r->whole_ms[r->wholes / 2],
        r->whole_ms[r->wholes * 95 / 100],
        d->native ? "late ms" : "missed ",
        (d->native ? r->late_ms : r->missed) / r->wholes,
        r->longest_ms,
        r->most_mb,
        r->wait_ms[r->waits / 2],
        r->wait_ms[r->waits * 95 / 100]);
}

int
main(void)
{
    static struct Result r;
    struct Device const devices[] = {
        { "desktop web, 60 Hz",    1,   0.9,  0.45, 1.5, 16667, 500, false, false },
        { "desktop web, 144 Hz",   1,   0.9,  0.45, 1.5, 6944,  500, false, false },
        { "slow web, 60 Hz",       3.5, 3.1,  0.35, 5.2, 16667, 750, false, false },
        { "slow web, 144 Hz",      3.5, 3.1,  0.35, 5.2, 6944,  750, false, false },
        { "desktop native, 20 ms", 1,   0.9,  0.45, 1.5, 20000, 100, false, true  },
        { "phone native, 20 ms",   20,  17.3, 0.12, 3,   20000, 750, true,  true  },
        { "phone web, 60 Hz",      20,  17.3, 0.12, 3,   16667, 750, true,  false },
    };
    struct Way const ways[] = {
        { "stacked floors, before",  STACKED,     false, false, false, 0,      5    },
        { "clock after each unit",   CLOCK_AFTER, false, false, false, 0,      5    },
        { "ledger",                  LEDGER,      true,  true,  false, 480000, 5    },
        { "ledger, twice the bytes", LEDGER,      true,  true,  false, 960000, 5    },
        { "ledger, whole units",     LEDGER,      false, true,  false, 480000, 5    },
        { "ledger, sounds unsized",  LEDGER,      true,  false, false, 480000, 5    },
        { "ledger, 1 ms clock",      LEDGER,      true,  true,  false, 480000, 1000 },
        { "ledger, counted",         LEDGER,      true,  true,  true,  480000, 5    },
    };

    for( size_t d = 0; d < sizeof(devices) / sizeof(devices[0]); d++ )
    {
        printf("%s\n", devices[d].name);
        for( size_t w = 0; w < sizeof(ways) / sizeof(ways[0]); w++ )
        {
            simulate(&devices[d], &ways[w], &r);
            print_result(&devices[d], &ways[w], &r);
        }
    }
    return 0;
}
