/*
 * A whole client in small, over the real runtime: a game with packets that
 * must be applied in order, a panel whose eight models it waits for, tiles and
 * bodies whose models land when they are ready, and a world rebuild that
 * comes in parts while packets go on changing the world under it.
 *
 * What it must end as is what one thread makes of it with no scheduling at
 * all. The same must come of
 *
 *   - 300 schedules drawn from seeds, on one thread and with 1 to 4 loops
 *     that are stepped and answered in any order;
 *   - 1, 2 and 4 threads;
 *   - workers killed in the middle of a rebuild, of which every part must
 *     still land once;
 *   - workers that lack what the game's thread has, and say so at once or
 *     after two parts: the game hears of neither;
 *
 * and a run on threads, whose landings were written down, must give the same
 * game on one thread frame for frame.
 *
 *   make -C src test-coop-sim [test-coop-sim-asan test-coop-sim-tsan]
 */
#include "coop/coop_hub.h"

#include "coop/test/coop_sim_carriers.h"
#include "coop/test/coop_test.h"

#include <assert.h>
#include <string.h>
#include <time.h>

#define FRAMES 240
#define TILES 64
#define ZONES 24
#define SQUARES 9
#define ZONE_WORDS 512
#define KEY_MODEL 1000u
/* Nothing is stored under this one. */
#define KEY_ABSENT (KEY_MODEL + 23u)

enum
{
    KIND_MODEL,
    KIND_BUILD,
    KINDS,
};

/* ---- the kinds ----------------------------------------------------------- */

struct ModelOut
{
    uint32_t model;
    uint32_t hash;
};

struct ZoneOut
{
    int32_t zone;
    CoopOffset words;
};

static uint32_t
mix(
    uint32_t hash,
    uint32_t value)
{
    hash = (hash ^ value) * 16777619u;
    return hash ^ (hash >> 13);
}

struct ModelState
{
    int step;
    uint32_t hash;
    void* held;
};

static enum ToriRS_TaskStep
model_begin(struct CoopSealed* self)
{
    struct ModelState* const state = self->state;

    state->step = 1;
    state->held = ToriMem_Alloc(ToriMem_Assets(), 100);
    CoopSealed_Ask(self, KEY_MODEL + number_of(self->in));
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
model_step(struct CoopSealed* self)
{
    struct ModelState* const state = self->state;
    uint32_t const model = number_of(self->in);
    struct CoopLayout layout = { 0 };
    struct ModelOut out;
    CoopOffset at;

    state->step++;
    if( self->answers[0].status != COOP_OK )
        return CoopSealed_Fail(self);
    /* The answer stays while it works. */
    state->hash = mix(state->hash, COOP_PARCEL_READ_ROOT(self->answers[0].parcel, uint32_t)[state->step & 255]);
    if( state->step < (model % 4u == 0u ? 20 : 3) )
        return TORIRS_STEP_MORE;
    at = CoopLayout_Add(&layout, sizeof(out));
    self->emit = CoopParcel_New(&layout);
    out = (struct ModelOut){ model, state->hash };
    CoopParcel_Write(self->emit, at, &out, sizeof(out));
    return TORIRS_STEP_DONE;
}

static void
model_free(void* state)
{
    ToriMem_Free(ToriMem_Assets(), ((struct ModelState*)state)->held);
}

struct BuildState
{
    int step;
    uint32_t height[SQUARES][256];
    uint32_t locs;
};

/* The squares in one ask, what they name in a second, then the ground (part 0)
 * and a zone a part. */
static enum ToriRS_TaskStep
build_begin(struct CoopSealed* self)
{
    ((struct BuildState*)self->state)->step = 1;
    for( uint32_t i = 0; i < SQUARES; i++ )
        CoopSealed_Ask(self, 1u + number_of(self->in) * 3u + i);
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
build_step(struct CoopSealed* self)
{
    struct BuildState* const state = self->state;
    int const step = state->step++;
    struct CoopLayout layout = { 0 };

    if( step == 1 )
    {
        for( int i = 0; i < SQUARES; i++ )
            memcpy(state->height[i], COOP_PARCEL_READ_ROOT(self->answers[i].parcel, uint32_t), sizeof(state->height[i]));
        for( int i = 0; i < 6; i++ )
            CoopSealed_Ask(self, KEY_MODEL + state->height[i][0] % 23u);
        return TORIRS_STEP_WAIT;
    }
    if( step == 2 )
    {
        uint32_t tiles[TILES];
        CoopOffset const at = CoopLayout_Add(&layout, sizeof(tiles));

        for( int i = 0; i < 6; i++ )
            state->locs = mix(state->locs, COOP_PARCEL_READ_ROOT(self->answers[i].parcel, uint32_t)[3]);
        for( int i = 0; i < TILES; i++ )
            tiles[i] = mix(state->height[i % SQUARES][i], state->locs);
        self->emit = CoopParcel_New(&layout);
        CoopParcel_Write(self->emit, at, tiles, sizeof(tiles));
        return TORIRS_STEP_MORE;
    }
    {
        int const zone = step - 3;
        CoopOffset const head = CoopLayout_Add(&layout, sizeof(struct ZoneOut));
        CoopOffset const words = CoopLayout_Add(&layout, ZONE_WORDS * sizeof(uint32_t));
        struct ZoneOut const out = { zone, words };
        uint32_t hash = state->locs + (uint32_t)zone;

        self->emit = CoopParcel_New(&layout);
        CoopParcel_Write(self->emit, head, &out, sizeof(out));
        for( int i = 0; i < ZONE_WORDS; i++ )
        {
            hash = mix(hash, state->height[(zone + i) % SQUARES][i & 255]);
            COOP_PARCEL_AT(self->emit, words, uint32_t)[i] = hash;
        }
        return zone + 1 == ZONES ? TORIRS_STEP_DONE : TORIRS_STEP_MORE;
    }
}

static struct CoopSealedKind const k_kinds[KINDS] = {
    [KIND_MODEL] = { .name = "model",
        .state_bytes = sizeof(struct ModelState),
        .peak_bytes = 100,
        .else_here = 1,
        .rounds_max = 1,
        .begin = model_begin,
        .step = model_step,
        .free = model_free },
    [KIND_BUILD] = { .name = "build",
        .state_bytes = sizeof(struct BuildState),
        .peak_bytes = 1000,
        .else_here = 1,
        .rounds_max = 2,
        .begin = build_begin,
        .step = build_step },
};

/* The same on a worker that has not got everything. */
static enum ToriRS_TaskStep
model_step_lacking(struct CoopSealed* self)
{
    struct ModelState const* const state = self->state;

    return state->step == 1 && number_of(self->in) % 5u == 0u ? CoopSealed_Lacks(self) : model_step(self);
}

static enum ToriRS_TaskStep
build_step_lacking(struct CoopSealed* self)
{
    struct BuildState const* const state = self->state;

    return state->step == 4 && number_of(self->in) % 2u == 0u ? CoopSealed_Lacks(self) : build_step(self);
}

static struct CoopSealedKind const k_lacking_kinds[KINDS] = {
    [KIND_MODEL] = { .name = "model",
        .state_bytes = sizeof(struct ModelState),
        .peak_bytes = 100,
        .else_here = 1,
        .rounds_max = 1,
        .begin = model_begin,
        .step = model_step_lacking,
        .free = model_free },
    [KIND_BUILD] = { .name = "build",
        .state_bytes = sizeof(struct BuildState),
        .peak_bytes = 1000,
        .else_here = 1,
        .rounds_max = 2,
        .begin = build_begin,
        .step = build_step_lacking },
};

/* ---- the game ------------------------------------------------------------ */

enum
{
    PACKET_VARP,
    PACKET_PANEL,
    PACKET_TILE,
    PACKET_BODY,
    PACKET_REBUILD,
    PACKET_CLOSE,
};

enum
{
    LAND_TILE,
    LAND_BODY,
    LAND_BUILD,
};

struct Packet
{
    int type;
    int a;
    int b;
};

/* What nobody waits for in the packets' order: it is applied when it has come, in the
 * order it was wanted. A newer one for the same target takes its place, and what is of
 * the world goes when another world is wanted. */
struct Want
{
    int what;
    int arg;
    int of_the_world;
    uint64_t target;
    int order;
    int parts;
    struct CoopAwait await;
};

struct Landed
{
    int frame;
    int order;
    int part;
};

struct Sim
{
    struct CoopHub hub;
    struct CoopDesk desk;
    struct CoopCarrier* carrier;
    uint32_t random;

    /* The game. */
    uint32_t order;
    uint32_t varp[32];
    uint32_t panel[8];
    uint32_t tile[TILES];
    uint32_t body[8];
    uint32_t zone[ZONES];
    int zones_landed;
    /* The tiles changed since the rebuild under way began. */
    struct Packet changed[256];
    uint32_t changed_to[256];
    int changed_count;

    struct Packet packets[4096];
    int first;
    int count;
    struct CoopAwait await;
    int panel_waits;
    struct Want* wants[256];
    int want_count;
    int next_order;

    /* The run. */
    int frame;
    int open;
    int latency;
    int units;
    int lands;
    uint64_t fetches[256];
    int fetch_due[256];
    int fetch_count;
    struct Landed journal[2048];
    int journal_count;
    struct Sim const* replay;
    int replay_at;
    uint32_t frame_digest[FRAMES];
};

static uint32_t
draw(
    struct Sim* sim,
    uint32_t below)
{
    sim->random = sim->random * 1664525u + 1013904223u;
    return (sim->random >> 12) % below;
}

static uint32_t
model_hash(
    struct CoopParcel const* parcel,
    enum CoopStatus status)
{
    return status == COOP_OK ? COOP_PARCEL_READ_ROOT(parcel, struct ModelOut)->hash : 1u + (uint32_t)status;
}

static void
want_drop(
    struct Sim* sim,
    int at)
{
    struct Want* const want = sim->wants[at];

    CoopDesk_LetGo(&sim->desk, &want->await);
    ToriMem_Free(ToriMem_Assets(), want);
    sim->want_count--;
    memmove(&sim->wants[at], &sim->wants[at + 1], (size_t)(sim->want_count - at) * sizeof(sim->wants[0]));
}

static void
want(
    struct Sim* sim,
    int kind,
    uint64_t share,
    uint32_t in,
    int of_the_world,
    uint64_t target,
    int what,
    int arg)
{
    struct Want* const fresh = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*fresh));

    assert(fresh);
    CHECK(sim->want_count < 256, "the list of wants is long enough");
    *fresh = (struct Want){
        .what = what, .arg = arg, .of_the_world = of_the_world, .target = target, .order = sim->next_order++ };
    /* The new one first: work the two share is not cancelled between them. */
    (void)CoopDesk_Await(&sim->desk, kind, share, number(in), 0, &fresh->await);
    for( int i = 0; i < sim->want_count; i++ )
        if( sim->wants[i]->target == target )
        {
            want_drop(sim, i);
            break;
        }
    sim->wants[sim->want_count++] = fresh;
}

/* 1: applied. 0: the head waits for its models, and all behind it do. */
static int
apply(
    struct Sim* sim,
    struct Packet const* packet)
{
    if( packet->type == PACKET_VARP )
    {
        sim->varp[packet->a] = sim->varp[packet->a] * 3u + (uint32_t)packet->b + sim->tile[packet->b & 63];
        sim->order = mix(sim->order, (uint32_t)(packet->a * 100 + packet->b));
    }
    else if( packet->type == PACKET_PANEL )
    {
        if( !sim->panel_waits )
        {
            sim->panel_waits = 1;
            for( int i = 0; i < 8; i++ )
                CoopDesk_Await(&sim->desk, KIND_MODEL, (uint64_t)(packet->a * 4 + i) % 23u + 1u,
                    number((uint32_t)(packet->a * 4 + i) % 23u), 1, &sim->await);
        }
        if( sim->await.waiting > 0 )
            return 0;
        for( int i = 0; i < 8; i++ )
        {
            struct CoopParcel* const part = CoopAwait_TakePart(&sim->await, i);

            sim->panel[i] = model_hash(part, sim->await.slots[i].status);
            sim->order = mix(sim->order, sim->panel[i]);
            CoopParcel_Free(part);
        }
        CoopDesk_LetGo(&sim->desk, &sim->await);
        sim->panel_waits = 0;
    }
    else if( packet->type == PACKET_TILE )
        want(sim, KIND_MODEL, (uint64_t)packet->b + 1u, (uint32_t)packet->b, 1, 100u + (uint64_t)packet->a, LAND_TILE,
            packet->a);
    else if( packet->type == PACKET_BODY )
        want(sim, KIND_MODEL, (uint64_t)packet->b + 1u, (uint32_t)packet->b, 0, 200u + (uint64_t)packet->a, LAND_BODY,
            packet->a);
    else if( packet->type == PACKET_REBUILD )
    {
        for( int i = sim->want_count - 1; i >= 0; i-- )
            if( sim->wants[i]->of_the_world )
                want_drop(sim, i);
        sim->changed_count = 0;
        want(sim, KIND_BUILD, 0, (uint32_t)packet->a, 1, 1, LAND_BUILD, packet->a);
    }
    return 1;
}

/* One part of what was wanted: a parcel, or none and how it failed. */
struct Landing
{
    int what;
    int arg;
    int part;
    int last;
    enum CoopStatus status;
    struct CoopParcel* parcel;
};

static void
land(
    struct Sim* sim,
    struct Landing const* landing)
{
    uint32_t hash;

    if( landing->what == LAND_BUILD )
    {
        if( landing->part == 0 )
        {
            memcpy(sim->tile, COOP_PARCEL_READ_ROOT(landing->parcel, uint32_t), sizeof(sim->tile));
            /* What changed while it was being built. */
            for( int i = 0; i < sim->changed_count; i++ )
                sim->tile[sim->changed[i].a] = sim->changed_to[i];
        }
        else
        {
            struct ZoneOut const* const zone = COOP_PARCEL_READ_ROOT(landing->parcel, struct ZoneOut);
            uint32_t const* const words = COOP_PARCEL_READ_AT(landing->parcel, zone->words, uint32_t);

            hash = (uint32_t)zone->zone;
            for( int i = 0; i < ZONE_WORDS; i++ )
                hash = mix(hash, words[i]);
            sim->zone[zone->zone] = hash;
            sim->zones_landed++;
        }
        CHECK(landing->last == (landing->part == ZONES), "the last part is said to be");
        return;
    }
    hash = model_hash(landing->parcel, landing->status);
    if( landing->what == LAND_BODY )
        sim->body[landing->arg] = hash;
    else
    {
        CHECK(sim->changed_count < 256, "the list of changes is long enough");
        sim->tile[landing->arg] = hash;
        sim->changed[sim->changed_count].a = landing->arg;
        sim->changed_to[sim->changed_count++] = hash;
    }
}

/* The next part of want `at`, if it has come. */
static int
land_want(
    struct Sim* sim,
    int at)
{
    struct Want* const from = sim->wants[at];
    struct CoopParcel* const parcel = CoopAwait_TakePart(&from->await, 0);
    struct Landing landing = { from->what, from->arg, from->parts, 0, from->await.slots[0].status, parcel };

    if( !parcel && from->await.waiting > 0 )
        return 0;
    CHECK(parcel || from->parts == 0, "what has given a part ends with one");
    landing.last = from->await.waiting == 0 && from->await.slots[0].parts.count == 0;
    from->parts++;
    CHECK(sim->journal_count < 2048, "the journal is long enough");
    sim->journal[sim->journal_count++] = (struct Landed){ sim->frame, from->order, landing.part };
    land(sim, &landing);
    CoopParcel_Free(parcel);
    if( landing.last )
        want_drop(sim, at);
    return 1;
}

static int
land_next(struct Sim* sim)
{
    for( int i = 0; i < sim->want_count; i++ )
        if( land_want(sim, i) )
            return 1;
    return 0;
}

/* That one: a replay's. */
static int
land_exactly(
    struct Sim* sim,
    int order,
    int part)
{
    for( int i = 0; i < sim->want_count; i++ )
        if( sim->wants[i]->order == order && sim->wants[i]->parts == part )
            return land_want(sim, i);
    return 0;
}

static uint32_t
game_digest(struct Sim const* sim)
{
    uint32_t hash = sim->order;

    for( int i = 0; i < 32; i++ )
        hash = mix(hash, sim->varp[i]);
    for( int i = 0; i < 8; i++ )
        hash = mix(mix(hash, sim->panel[i]), sim->body[i]);
    for( int i = 0; i < TILES; i++ )
        hash = mix(hash, sim->tile[i]);
    for( int i = 0; i < ZONES; i++ )
        hash = mix(hash, sim->zone[i]);
    return hash;
}

/* The varps read tiles, which land in whatever frame they land in: only a
 * replay can agree on them. What every schedule must agree on is the rest. */
static uint32_t
settled_digest(struct Sim* sim)
{
    memset(sim->varp, 0, sizeof(sim->varp));
    return game_digest(sim);
}

/* ---- the platform -------------------------------------------------------- */

static struct CoopParcel*
stored(uint64_t key)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, 256u * sizeof(uint32_t));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);
    uint32_t hash = (uint32_t)key * 2654435761u;

    for( uint32_t i = 0; i < 256u; i++ )
        COOP_PARCEL_AT(parcel, at, uint32_t)[i] = hash = mix(hash, i);
    return parcel;
}

/* Answer what is due, or everything. */
static void
answer(
    struct Sim* sim,
    int all)
{
    int kept = 0;

    for( int i = 0; i < sim->fetch_count; i++ )
    {
        uint64_t const key = sim->fetches[i];

        if( !all && sim->fetch_due[i]-- > 0 )
        {
            sim->fetches[kept] = sim->fetches[i];
            sim->fetch_due[kept++] = sim->fetch_due[i];
            continue;
        }
        if( key == KEY_ABSENT )
            CoopStore_Arrive(&sim->hub.store, key, COOP_ABSENT, NULL);
        else
            CoopStore_Arrive(&sim->hub.store, key, COOP_OK, stored(key));
    }
    sim->fetch_count = kept;
}

static int
turn(struct Sim* sim)
{
    uint64_t key;
    int const moved = CoopHub_Listen(&sim->hub) + CoopHub_Turn(&sim->hub);

    while( CoopStore_NextRead(&sim->hub.store, 1, &key) || CoopStore_NextRead(&sim->hub.store, 0, &key) )
    {
        CHECK(sim->fetch_count < 256, "the platform's list is long enough");
        sim->fetch_due[sim->fetch_count] = sim->latency ? (int)draw(sim, (uint32_t)sim->latency) : 0;
        sim->fetches[sim->fetch_count++] = key;
    }
    while( CoopDesk_NextWoken(&sim->desk) )
        ;
    return moved;
}

/* ---- the run ------------------------------------------------------------- */

static void
packet(
    struct Sim* sim,
    int type,
    int a,
    int b)
{
    CHECK(sim->count < 4096, "the packet list is long enough");
    sim->packets[sim->count++] = (struct Packet){ type, a, b };
}

/* The same server for every run. */
static void
receive(
    struct Sim* sim,
    int f)
{
    for( int i = 0; f % 3 == 0 && i < 4; i++ )
        packet(sim, PACKET_VARP, (f + i * 7) % 32, f + i);
    if( f % 40 == 2 )
        packet(sim, PACKET_REBUILD, f / 40, 0);
    if( f == 124 )
        packet(sim, PACKET_REBUILD, 40, 0);
    /* Two changes to one tile in one frame: the second must win. */
    if( f % 5 == 3 )
    {
        packet(sim, PACKET_TILE, f % 7, f % 24);
        packet(sim, PACKET_TILE, f % 7, f % 16 + 1);
    }
    if( f % 20 == 5 )
        packet(sim, PACKET_PANEL, f / 20, 0);
    if( f % 11 == 4 )
        packet(sim, PACKET_BODY, f % 8, f % 24);
}

static void
slice(struct Sim* sim)
{
    for( int n = sim->units; n > 0; n-- )
    {
        struct CoopRun* const run = CoopLoop_Next(&sim->hub.here, 0, sim->latency ? draw(sim, 4) : 0u);

        if( !run )
            break;
        CoopLoop_Step(&sim->hub.here, run);
        (void)turn(sim);
    }
}

static void
land_as_written(struct Sim* sim)
{
    struct Sim const* const replay = sim->replay;

    while( sim->replay_at < replay->journal_count && replay->journal[sim->replay_at].frame == sim->frame )
    {
        struct Landed const* const row = &replay->journal[sim->replay_at];

        if( land_exactly(sim, row->order, row->part) )
        {
            sim->replay_at++;
            continue;
        }
        answer(sim, 1);
        (void)turn(sim);
        slice(sim);
    }
}

/* One turn of the client's loop. 1: the session is over and all has landed. */
static int
frame(struct Sim* sim)
{
    if( sim->frame == FRAMES && sim->first == sim->count && sim->want_count == 0 && CoopDesk_Idle(&sim->desk) )
        return 1;
    answer(sim, 0);
    (void)turn(sim);
    if( !sim->open )
    {
        /* The one place landings are applied: before the frame's packets. */
        if( sim->replay && sim->frame < FRAMES )
            land_as_written(sim);
        else
            for( int n = sim->lands; n > 0 && land_next(sim); n-- )
                ;
        if( sim->frame < FRAMES )
            receive(sim, sim->frame);
        sim->open = 1;
    }
    while( sim->first < sim->count )
    {
        struct CoopRun* run;

        if( apply(sim, &sim->packets[sim->first]) )
        {
            sim->first++;
            continue;
        }
        if( turn(sim) )
            continue;
        run = CoopLoop_Next(&sim->hub.here, 1, 0);
        /* The frame is held: nothing here can go on. */
        if( !run )
            return 0;
        CoopLoop_Step(&sim->hub.here, run);
    }
    if( sim->frame < FRAMES )
        sim->frame_digest[sim->frame] = game_digest(sim);
    (void)turn(sim);
    slice(sim);
    if( sim->frame < FRAMES )
        sim->frame++;
    sim->open = 0;
    return 0;
}

static struct Sim*
sim_new(
    struct CoopCarrier* carrier,
    uint32_t seed,
    int latency,
    int units,
    int lands)
{
    struct Sim* const sim = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sim));

    assert(sim);
    sim->carrier = carrier;
    sim->random = seed * 7919u + 1u;
    sim->latency = latency;
    sim->units = units;
    sim->lands = lands;
    sim->order = 1;
    CoopDesk_Init(&sim->desk, 0);
    CoopHub_Init(&sim->hub, k_kinds, KINDS, 1200, seed % 3 ? 0 : 3000, carrier);
    CoopHub_AddDesk(&sim->hub, &sim->desk);
    for( int i = 1; carrier && i <= carrier->workers; i++ )
        CoopDispatch_SetRoom(&sim->hub.dispatch, i, 1500);
    return sim;
}

static void
sim_free(struct Sim* sim)
{
    CoopDesk_LetGo(&sim->desk, &sim->await);
    while( sim->want_count > 0 )
        want_drop(sim, 0);
    CoopDesk_Clear(&sim->desk);
    CoopHub_Clear(&sim->hub);
    ToriMem_Free(ToriMem_Assets(), sim);
}

static void
nap(void)
{
    struct timespec const time = { 0, 40000 };

    nanosleep(&time, NULL);
}

/* The worker that has the rebuild, or 0; `some_landed`: of which zones have
 * landed, and not all. */
static int
builder_of(
    struct Sim const* sim,
    int some_landed)
{
    if( some_landed && sim->zones_landed % ZONES == 0 )
        return 0;
    for( int i = 1; i <= sim->carrier->workers; i++ )
        if( !sim->hub.lost[i] && sim->hub.dispatch.loops[i].held_bytes >= 1000u )
            return i;
    return 0;
}

int
main(
    int argc,
    char** argv)
{
    int const seeds = argc > 1 ? atoi(argv[1]) : 300;
    struct Sim* sim = sim_new(NULL, 1, 0, 1000000, 1000000);
    uint32_t want;
    int wrong = 0;
    int killed = 0;
    int lacked = 0;

    while( !frame(sim) )
        ;
    CHECK(sim->hub.here.asks_sent > 0, "it asked");
    printf("one thread, nothing held back: %d ask message(s) for %d key(s)", sim->hub.here.asks_sent,
        sim->hub.here.keys_asked);
    want = settled_digest(sim);
    printf("; ends as %08x\n", want);
    sim_free(sim);

    for( int seed = 1; seed <= seeds; seed++ )
    {
        int const loops = seed % 5;
        struct CoopSealedKind const* const kinds = seed % 2 ? k_lacking_kinds : k_kinds;
        struct CoopCarrier* const carrier = loops ? SimShuffled_New(loops, kinds, KINDS, (uint32_t)seed) : NULL;
        int kill = loops && seed % 3 == 0;

        sim = sim_new(carrier, (uint32_t)seed, 1 + seed % 30, 1 + seed % 40, 1 + seed % 9);
        while( !frame(sim) )
        {
            if( !carrier )
                continue;
            SimShuffled_Go(carrier);
            if( kill && builder_of(sim, 1) )
            {
                SimShuffled_Kill(carrier, builder_of(sim, 1));
                kill = 0;
                killed++;
            }
        }
        wrong += settled_digest(sim) != want;
        lacked += carrier && kinds == k_lacking_kinds && sim->hub.dispatch.run_again > 0;
        sim_free(sim);
        if( carrier )
            SimShuffled_Free(carrier);
    }
    printf("%d schedules, %d of them losing a worker in the middle of a rebuild: %d end otherwise\n", seeds, killed,
        wrong);
    CHECK(killed >= seeds / 6, "workers really died in the middle of a rebuild");
    CHECK(lacked >= seeds / 3, "workers really lacked something");
    CHECK(wrong == 0, "every schedule ends the same");

    for( int workers = 1; workers <= 4; workers *= 2 )
    {
        struct CoopCarrier* const carrier = SimThreads_New(workers, workers == 2 ? k_lacking_kinds : k_kinds, KINDS);
        struct Sim* replay = sim_new(NULL, 9, 0, 1000000, 0);
        int differ = 0;

        sim = sim_new(carrier, (uint32_t)workers, 4, 3, 6);
        while( !frame(sim) )
            nap();
        CHECK(sim->hub.dispatch.given_worker > 0, "the workers were used");
        CHECK((sim->hub.dispatch.run_again > 0) == (workers == 2), "and two of them lacked something");
        replay->replay = sim;
        while( replay->frame < FRAMES )
            (void)frame(replay);
        for( int f = 0; f < FRAMES; f++ )
            differ += replay->frame_digest[f] != sim->frame_digest[f];
        printf("%d thread(s): %d task(s) there, %d here, %d urgent message(s); replayed on one thread, %d of %d "
               "frames differ\n",
            workers, sim->hub.dispatch.given_worker, sim->hub.dispatch.given_here, sim->hub.dispatch.urgent_sent,
            differ, FRAMES);
        CHECK(differ == 0, "a replay is the same frame for frame");
        CHECK(settled_digest(sim) == want, "threads end the same");
        sim_free(replay);
        sim_free(sim);
        SimThreads_Free(carrier);
    }

    for( uint32_t seed = 1; seed <= 8; seed++ )
    {
        struct CoopCarrier* const carrier = SimThreads_New(2, k_kinds, KINDS);
        int dead = 0;

        sim = sim_new(carrier, seed, 5, 3, 6);
        while( !frame(sim) )
        {
            if( !dead && builder_of(sim, 0) )
            {
                SimThreads_Kill(carrier, builder_of(sim, 0));
                dead = 1;
            }
            nap();
        }
        CHECK(settled_digest(sim) == want, "a killed worker's work is done again, once");
        CHECK(dead && sim->hub.dispatch.run_again > 0, "it was killed with work in hand");
        sim_free(sim);
        SimThreads_Free(carrier);
    }
    return test_end("coop_sim");
}
