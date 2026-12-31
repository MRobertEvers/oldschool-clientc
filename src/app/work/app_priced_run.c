/*
 * A FRAME-LOCKED RUN THAT SLICES ITS WORK: TORIRS_LEDGER_PRICED=<times>.
 *
 * Which frame something comes in must not be the wall clock's choice in a run that is
 * compared with another, so a frame-locked run does all its sliced work in the frame
 * that finds it, and nothing in it is ever refused. What a refusal leads to -- the
 * order the rest goes on in, what waits for what, starvation -- such a run cannot
 * show. This one can: its ledger has every rule of a real one, over a clock that is
 * counted (struct LedgerPrices). There is no worker in it: when that answers is the
 * machine's choice.
 *
 * <times> is how many times slower than an Apple M4 the machine is.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "log/torirs_log.h"
#include "platform/platform_window.h"

#include <assert.h>
#include <stdlib.h>

#define FRAME_US (APP_LOGIC_TICK_MS * 1000u)
/* A frame's own work: mostly light, and now and then heavy for longer than a kind may
 * be refused before it is let through (LEDGER_STARVE_FRAMES, LEDGER_STARVE_LONG). */
#define OWN_LIGHT_US 5000u
#define OWN_HEAVY_US 18000u
#define OWN_CYCLE_FRAMES 96u
#define OWN_HEAVY_FRAMES 32u

/* Nanoseconds for one of a kind's amount (ledger/ledger_kinds.h): what the ledger of a
 * real run had learned by its end, and for a kind that run never met, the middle of
 * its steps' measured range. */
static uint32_t const k_ns[LEDGER_KIND_COUNT] = {
    [LEDGER_SMALL] = 1000,    [LEDGER_BODY] = 120000,   [LEDGER_SOUND] = 12000,   [LEDGER_SAMPLE] = 120000,
    [LEDGER_DECODE] = 250000, [LEDGER_SKELETAL] = 900,  [LEDGER_CONFIG] = 80000,  [LEDGER_READ] = 195000,
    [LEDGER_UNPACK] = 900,    [LEDGER_UPLOAD] = 1500,   [LEDGER_BUFFER] = 20000,  [LEDGER_BAKE] = 25,
    [LEDGER_SCAN] = 180000,   [LEDGER_FACES] = 120,     [LEDGER_BUILD] = 500000,  [LEDGER_BIND] = 600000,
    [LEDGER_START] = 900,     [LEDGER_PLACE] = 2000,    [LEDGER_COMMIT] = 400000, [LEDGER_PACKETS] = 20000,
    [LEDGER_LAND] = 700,      [LEDGER_SHOW] = 2000,     [LEDGER_MAP] = 185000,    [LEDGER_REGION] = 100000,
    [LEDGER_MUSIC] = 120000,  [LEDGER_JIT] = 20000,     [LEDGER_FREE] = 450,      [LEDGER_DROP] = 12000,
    [LEDGER_TRIM] = 200,      [LEDGER_REGION_FREE] = 40, [LEDGER_MAKER_FREE] = 6000,
};

int
App_SlicesWork(struct App const* app)
{
    assert(app);
    return !App_FrameLocked(app) || app->slice.priced;
}

int
App_TimeCounted(struct App const* app)
{
    assert(app);
    return app->slice.priced;
}

uint64_t
App_CountedMs(struct App const* app)
{
    assert(app);
    assert(app->slice.priced);
    return app->slice.prices.now_ns / 1000000u;
}

uint64_t
app_slice_clock_us(struct App const* app)
{
    assert(app);
    return app->slice.priced ? app->slice.prices.now_ns / 1000u : PlatformWindow_TicksUs();
}

void
app_priced_init(struct App* app)
{
    char const* const times = getenv("TORIRS_LEDGER_PRICED");

    assert(app);
    if( !times || atoi(times) <= 0 )
        return;
    app->slice.priced = 1;
    app->ledger.prices = &app->slice.prices;
    for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
    {
        assert(k_ns[k] > 0u);
        app->slice.prices.ns_per_amount[k] = k_ns[k] * (uint32_t)atoi(times);
    }
}

int
app_priced_frame(struct App const* app)
{
    assert(app);
    return app->slice.priced && App_FrameLocked(app);
}

uint64_t
app_priced_frame_open(struct App* app)
{
    uint64_t const next_ns = (uint64_t)++app->slice.priced_frames * FRAME_US * 1000u;

    assert(app_priced_frame(app));
    /* A frame that ran late starts the next one late, as a display does. */
    if( app->slice.prices.now_ns < next_ns )
        app->slice.prices.now_ns = next_ns;
    return app->slice.prices.now_ns / 1000u;
}

uint64_t
App_FrameWorkDone(
    struct App* app,
    uint64_t next_frame_us)
{
    int heavy;

    assert(app);
    if( !app_priced_frame(app) )
        return next_frame_us;
    heavy = app->slice.priced_frames % OWN_CYCLE_FRAMES < OWN_HEAVY_FRAMES;
    app->slice.prices.now_ns += (heavy ? OWN_HEAVY_US : OWN_LIGHT_US) * (uint64_t)1000u;
    return app->ledger.start_us + FRAME_US;
}

void
app_priced_report(struct App const* app)
{
    assert(app);
    if( !app->slice.priced )
        return;
    for( int k = 0; k < LEDGER_KIND_COUNT; k++ )
        if( app->ledger.kind[k].units + app->ledger.kind[k].refused > 0u )
            TORIRS_REPORT("ledger_priced: %-8s units %u refused %u forced %u\n", LedgerKindId_Name(k),
                app->ledger.kind[k].units, app->ledger.kind[k].refused, app->ledger.kind[k].forced);
}
