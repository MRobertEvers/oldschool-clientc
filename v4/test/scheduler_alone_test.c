/*
 * GameCoreScheduler with made-up Tasks and a clock that only they move, linked with nothing but the
 * scheduler and the frame tier, which reads its numbers: `make -C v4 test-scheduler_alone`. With
 * v3's own reads and sealed tasks: background_test.c.
 */
#include "scheduler/game_core_scheduler.h"
#include "test/fake_platform.h"
#include "timing/frame_tier.h"
#include <sys/wait.h>

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_failures;
#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- the platform --------------------------------------------------------------------- */

static uint64_t g_now;
static int g_clock_reads;
static bool g_reads_wait;                   /* they are answered by answer_reads, not at once */
static struct ToriRS_IOItem* g_asked[1024]; /* and are these */
static int g_asked_count;
static int g_services;
static uint32_t g_disk_us; /* a read takes so long */

static uint64_t
fake_now(void* user)
{
    g_clock_reads++;
    return g_now;
}

static void
fake_service(
    void* user,
    struct ToriRS_IODoor* door)
{
    g_services++;
    g_now += (uint64_t)door->active_count * g_disk_us;
    for( int i = 0; i < door->active_count; i++ )
    {
        door->active[i]->error_code = -1;
        if( !g_reads_wait )
            continue;
        door->active[i]->pending = 1;
        g_asked[g_asked_count++] = door->active[i];
    }
}

static void
answer_reads(void)
{
    for( int i = 0; i < g_asked_count; i++ )
        g_asked[i]->pending = 0;
    g_asked_count = 0;
}

static struct SchedulerHost const k_host = { .now_us = fake_now };

/* ---- the Tasks --------------------------------------------------------------------------- */

static struct GameCoreScheduler* g_s;
static struct Strand* g_strand;
static char g_log[4096]; /* what the Tasks did, a letter each */
static int g_alive;

struct Made
{
    struct ToriRS_Task task;
    struct pt pt;
    char letter;
    int kind;
    uint32_t amount;
    uint32_t us; /* a piece's */
    int pieces;  /* -1: for ever */
    int i;
    int done;
    int* done_too; /* outlives it */
    int join;
    struct ToriRS_IOAsk ask;
};

static void
say(char letter)
{
    size_t const at = strlen(g_log);

    assert(at + 1 < sizeof(g_log));
    g_log[at] = letter;
    g_log[at + 1] = '\0';
}

static bool
said(char const* log)
{
    bool const same = strcmp(g_log, log) == 0;

    if( !same )
        printf("said '%s', not '%s'\n", g_log, log);
    g_log[0] = '\0';
    return same;
}

static void
made_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Made*)task)->ask, task->completed);
    ToriMem_Free(ToriMem_Process(), task);
    g_alive--;
}

#define BODY(name_)                                                                                \
    static enum ToriRS_TaskStep name_##_step(struct ToriRS_Task* task, struct ToriRS_Pass* pass);  \
    static struct ToriRS_TaskVTable const k_##name_ = { .step = name_##_step, .free = made_free }; \
    static enum ToriRS_TaskStep name_##_step(struct ToriRS_Task* task, struct ToriRS_Pass* pass)

static struct Made*
make(
    struct ToriRS_TaskVTable const* body,
    char const* name,
    char letter)
{
    struct Made* const made = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*made));

    assert(made);
    made->task.vtable = body;
    snprintf(made->task.name, sizeof(made->task.name), "%s", name);
    made->letter = letter;
    PT_INIT(&made->pt);
    g_alive++;
    return made;
}

BODY(plain)
{
    say(((struct Made*)task)->letter);
    return TORIRS_STEP_DONE;
}

BODY(pieces)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    for( ; self->pieces < 0 || self->i < self->pieces; self->i++ )
    {
        TASK_YIELD_BEFORE(self, self->kind, self->amount);
        g_now += self->us;
        self->done++;
        if( self->done_too )
            ++*self->done_too;
        if( self->letter )
            say(self->letter);
    }
    PT_END(&self->pt);
}

BODY(posts)
{
    struct Made* const self = (struct Made*)task;

    say(self->letter);
    Strand_PostTask(g_strand, &make(&k_plain, "Posted", (char)(self->letter + 32))->task);
    return TORIRS_STEP_DONE;
}

BODY(frames)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    for( ;; )
    {
        say(self->letter);
        TASK_AWAIT_NEXT_FRAME(self, g_s);
    }
    PT_END(&self->pt);
}

BODY(waits_first)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    say(self->letter);
    TASK_AWAIT_NEXT_FRAME(self, g_s);
    TASK_YIELD_BEFORE(self, LEDGER_DECODE, 1);
    g_now += 5000;
    say((char)(self->letter + 32));
    PT_END(&self->pt);
}

BODY(reads)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    say(self->letter);
    ToriRS_IO_QueueFileRead(pass->door, &self->ask, "made up");
    TASK_AWAIT_READ(self, &self->ask);
    assert(self->ask.item.error_code == -1);
    ToriRS_IO_ClearItem(&self->ask.item);
    say((char)(self->letter + 32));
    PT_END(&self->pt);
}

BODY(awaits)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, &make(&k_reads, "Child", 'C')->task);
    say(self->letter);
    PT_END(&self->pt);
}

BODY(fans_out)
{
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    for( self->i = 0; self->i < self->pieces; self->i++ )
        Task_Spawn(&self->task, &make(&k_reads, "Sibling", 'S')->task, &self->join);
    TASK_AWAIT_TASKS(self, self->join);
    say(self->letter);
    PT_END(&self->pt);
}

static struct Made*
start_pieces(
    char letter,
    int kind,
    uint32_t us,
    int pieces)
{
    struct Made* const made = make(&k_pieces, "Pieces", letter);

    made->kind = kind;
    made->amount = 1;
    made->us = us;
    made->pieces = pieces;
    GameCoreScheduler_StartTask(g_s, &made->task);
    return made;
}

/* ---- sealed Tasks -------------------------------------------------------------------------- */

/* Made up too: v3's list of them, and what GameCore does when one has its turn. */
struct MadeSealed
{
    struct TaskReady ready; /* first */
    char letter;
    uint32_t us;
    int units; /* -1: for ever */
    int done;
};
static struct TaskReadyList g_sealed;
static int g_sealed_turns;

static void
start_sealed_task(
    struct MadeSealed* made,
    int kind)
{
    GameCoreScheduler_GetTaskQueue(g_s)->sealed = &g_sealed;
    TaskReadyList_Give(&GameCoreScheduler_GetTaskQueue(g_s)->ready, &made->ready);
    TaskReadyList_Put(&g_sealed, &made->ready, 1 + kind);
}

static void
run_sealed_turn(void)
{
    struct MadeSealed* const made = (struct MadeSealed*)GameCoreScheduler_GetSealedTurn(g_s);

    g_sealed_turns++;
    g_now += made->us;
    made->done++;
    if( made->letter )
        say(made->letter);
    if( made->done == made->units )
        TaskReadyList_Take(&g_sealed, &made->ready);
}

/* ---- a frame ------------------------------------------------------------------------------- */

/* Tasks, sealed ones and requests, until none can go on or it is `until_us`. How many turns. */
static int
run_test_tasks(uint64_t until_us)
{
    uint32_t const before = GameCoreScheduler_GetTurnCount(g_s);
    enum TasksStopReason why;

    while( (why = GameCoreScheduler_RunUntil(g_s, the_queue(), until_us)) == TASKS_NEED_IO ||
           why == TASKS_HAVE_SEALED_TURN )
        if( why == TASKS_NEED_IO )
            pump_io();
        else
            run_sealed_turn();
    return (int)(GameCoreScheduler_GetTurnCount(g_s) - before);
}

static void
open_with(
    struct SchedulerHost const* host,
    bool frame_locked)
{
    g_now = 1000000;
    g_log[0] = '\0';
    g_reads_wait = false;
    g_services = 0;
    g_disk_us = 0;
    g_clock_reads = 0;
    g_serves = host == &k_host ? fake_service : g_serves;
    g_s = GameCoreScheduler_New(*host, frame_locked);
}

/* Tasks and requests in turns. `last`: each that had no turn in this frame has one. How many. */
static int
slice(
    uint64_t until_us,
    bool last)
{
    if( last )
        GameCoreScheduler_BeginGuaranteedTurns(g_s);
    return run_test_tasks(until_us);
}

static void
begin(void)
{
    open_with(&k_host, false);
}

static void
end(void)
{
    GameCoreScheduler_Free(g_s);
    free_queue();
    g_s = NULL;
    g_asked_count = 0;
    CHECK(g_alive == 0);
}

/* A frame with one slice of `room_us`: its turns. */
static int
frame(uint32_t room_us)
{
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    return slice(g_now + room_us, true);
}

/* The price of `kind` learned: two pieces of it, and the Task ends. */
static void
teach(
    int kind,
    uint32_t us)
{
    start_pieces(0, kind, us, 2);
    while( GameCoreScheduler_CountTasks(g_s) > 0 )
        frame(0);
}

/* ---- the main strand ----------------------------------------------------------------------- */

static void
test_main_strand(void)
{
    begin();
    g_strand = Strand_New(g_s, "main", STRAND_BEFORE_FRAME);
    Strand_PostTask(g_strand, &make(&k_plain, "Plain", '1')->task);
    Strand_PostTask(g_strand, &make(&k_posts, "Posts", 'A')->task);
    Strand_PostTask(g_strand, &make(&k_posts, "Posts", 'B')->task);
    Strand_PostTask(g_strand, &make(&k_plain, "Plain", '2')->task);
    CHECK(Strand_CountTasks(g_strand) == 4);
    CHECK(GameCoreScheduler_CountTasks(g_s) == 4);
    CHECK(!GameCoreScheduler_HadWork(g_s));
    CHECK(frame(1000) == 0);
    CHECK(said(""));
    Strand_RunAll(g_strand);
    /* What was posted meanwhile, behind all that was there. */
    CHECK(said("1AB2ab"));
    CHECK(Strand_CountTasks(g_strand) == 0);
    Strand_RunAll(g_strand);
    CHECK(said(""));
    /* Its pieces are not weighed there. */
    {
        struct Made* const made = make(&k_pieces, "Pieces", 'p');

        made->amount = 1;
        made->us = 1000000;
        made->pieces = 3;
        Strand_PostTask(g_strand, &made->task);
    }
    Strand_RunAll(g_strand);
    CHECK(said("ppp"));
    /* It may start a Task that is on no strand. */
    CHECK(GameCoreScheduler_CountTasks(g_s) == 0);
    Strand_Free(g_strand);
    end();
}

/* `body` on the main strand: the client stops, and says `words`. */
static void
check_stops(
    struct ToriRS_TaskVTable const* body,
    char const* name,
    char const* words)
{
    char text[1024] = { 0 };
    size_t got = 0;
    ssize_t n;
    int status;
    int ends[2];
    pid_t child;

    fflush(stdout);
    if( pipe(ends) != 0 )
        abort();
    child = fork();
    if( child == 0 )
    {
        dup2(ends[1], STDERR_FILENO);
        begin();
        g_strand = Strand_New(g_s, "main", STRAND_BEFORE_FRAME);
        {
            struct Made* const made = make(body, name, 'X');

            made->pieces = 1;
            Strand_PostTask(g_strand, &made->task);
        }
        Strand_RunAll(g_strand);
        _exit(0);
    }
    close(ends[1]);
    while( got + 1 < sizeof(text) && (n = read(ends[0], text + got, sizeof(text) - 1 - got)) > 0 )
        got += (size_t)n;
    close(ends[0]);
    waitpid(child, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    CHECK(strstr(text, words) != NULL);
    if( !strstr(text, words) )
        printf("it said: %s\n", text);
}

/* It posts another one like itself. */
BODY(floods)
{
    Strand_PostTask(g_strand, &make(&k_floods, "Flood", 'F')->task);
    return TORIRS_STEP_DONE;
}

/* Nobody has said that he will fire it. */
BODY(waits_for_nobody)
{
    static struct ToriRS_Trigger trigger;
    struct Made* const self = (struct Made*)task;

    PT_BEGIN(&self->pt);
    ToriRS_Trigger_Init(&trigger, "a thing that nobody brings");
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &trigger);
    PT_END(&self->pt);
}

static void
test_what_never_ends(void)
{
    check_stops(
        &k_floods,
        "Flood",
        "strand 'main' does not come to an end: 100000 Tasks before one picture, and next is "
        "Flood");
    check_stops(
        &k_waits_for_nobody,
        "Waiter",
        "Waiter awaited trigger 'a thing that nobody brings', which is not primed");
}

static void
test_main_strand_may_not_wait(void)
{
    check_stops(
        &k_reads,
        "Reader",
        "strand 'main': a Task on it may not wait, and Reader does: Reader (reading)");
    check_stops(&k_frames, "Framer", "and Framer does: Framer [trigger] on 'the next frame'");
    check_stops(&k_awaits, "Parent", "and Child does: Parent (reading)");
    check_stops(&k_fans_out, "Fan", "and Fan does: Fan [join] on a count of 1");
}

/* ---- slices ---------------------------------------------------------------------------------- */

static void
test_never_overrun(void)
{
    int turns = 0;

    begin();
    teach(LEDGER_DECODE, 300);
    teach(LEDGER_CONFIG, 700);
    start_pieces(0, LEDGER_DECODE, 300, -1);
    start_pieces(0, LEDGER_CONFIG, 700, -1);
    CHECK(frame(1000) == 4); /* two first steps, that cost nothing, and a piece of each */
    for( int i = 0; i < 1000; i++ )
    {
        uint64_t const until =
            g_now + 1400 + (uint32_t)(i * 37 % 4000); /* each slice has room for one of 700 */

        GameCoreScheduler_BeginFrame(g_s, the_queue());
        turns += slice(until - (until - g_now) / 2, false);
        turns += slice(until, false); /* no visits, that need not fit */
        CHECK(g_now <= until);
        /* And no less than there is room for. */
        CHECK(g_now + 300 > until);
    }
    CHECK(turns > 4000);
    /* An amount counts. */
    start_pieces(0, LEDGER_BAKE, 0, 0);
    {
        struct Made* const made = start_pieces('b', LEDGER_SCAN, 1000, 3);

        made->amount = 10;
    }
    while( strlen(g_log) < 3 )
        frame(20000);
    g_log[0] = '\0';
    {
        struct Made* const made = start_pieces('b', LEDGER_SCAN, 2000, 1);

        made->amount = 20;
    }
    for( int i = 0; i < 20; i++ )
        slice(g_now + 1999, false);
    CHECK(said(""));
    frame(20000);
    CHECK(said("b"));
    end();
}

static void
test_every_task_is_visited(void)
{
    begin();
    teach(LEDGER_DECODE, 5000);
    teach(LEDGER_CONFIG, 6000);
    start_pieces('1', LEDGER_DECODE, 5000, -1);
    start_pieces('2', LEDGER_CONFIG, 6000, -1);
    start_pieces('3', LEDGER_DECODE, 5000, -1);
    CHECK(frame(0) == 3);
    for( int i = 0; i < 3; i++ )
    {
        uint64_t const now = g_now;

        GameCoreScheduler_BeginFrame(g_s, the_queue());
        CHECK(slice(g_now + 4999, false) == 0);
        CHECK(g_now == now);
        CHECK(slice(g_now + 4999, true) == 3);
        CHECK(GameCoreScheduler_GuaranteedTurnsUs(g_s) == 16000);
        /* No second visit, nor in one more slice. */
        CHECK(slice(g_now, true) == 0);
    }
    /* The longest waiting first, whatever its price. */
    CHECK(said("123123123"));
    /* One had its turn before the picture: the other two are visited after it. */
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(slice(g_now + 6000, false) == 1);
    CHECK(slice(g_now + 4999, true) == 2);
    CHECK(said("123"));
    /* What is left when all are visited goes to who waits longest. */
    CHECK(frame(16000 + 5000) == 4);
    CHECK(said("1231"));
    /* A slice that is over long ago is no different. */
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(slice(0, true) == 3);
    CHECK(said("231"));
    end();
}

static void
test_none_waits(void)
{
    enum
    {
        TASKS = 50,
        KINDS = 5
    };
    static int const kinds[KINDS] = {
        LEDGER_DECODE, LEDGER_CONFIG, LEDGER_BUILD, LEDGER_SCAN, LEDGER_MAP
    };
    static uint32_t const us[KINDS] = { 50, 400, 1500, 7000, 15000 }; /* the last never fits */
    int done[TASKS] = { 0 };
    int was[TASKS] = { 0 };
    int missed = 0;
    uint64_t began;

    begin();
    for( int k = 0; k < KINDS; k++ )
        teach(kinds[k], us[k]);
    for( int i = 0; i < TASKS; i++ )
        start_pieces(0, kinds[i % KINDS], us[i % KINDS], -1)->done_too = &done[i];
    frame(8000); /* their first steps, and what fits */
    memcpy(was, done, sizeof(was));
    began = g_now;
    for( int f = 0; f < 1000; f++ )
    {
        frame(8000);
        for( int i = 0; i < TASKS; i++ )
        {
            missed += done[i] == was[i];
            was[i] = done[i];
        }
    }
    printf(
        "scheduler: 50 Tasks, 1000 frames of 8 ms: none missed a frame; a frame is %.1f ms\n",
        (double)(g_now - began) / 1e6);
    CHECK(missed == 0);
    end();
}

/* A frame of 20 ms: 8 of it the game's and the picture's, and 1 for the slice between them. */
static uint64_t
whole_frame(uint32_t frame_us)
{
    uint64_t const next = g_now + frame_us;
    uint64_t began;

    GameCoreScheduler_BeginFrame(g_s, the_queue());
    g_now += 3000;
    slice(g_now + 1000, false);
    g_now += 5000;
    began = g_now;
    slice(next, true);
    began = g_now - began;
    if( g_now < next )
        g_now = next;
    return began;
}

/* A small one in every frame does not keep a large one waiting. */
static void
test_small_and_large(void)
{
    struct Made* large;

    begin();
    teach(LEDGER_BUILD, 25000);
    GameCoreScheduler_StartTask(g_s, &make(&k_frames, "Frames", 'f')->task);
    large = start_pieces('L', LEDGER_BUILD, 25000, -1);
    whole_frame(20000);
    g_log[0] = '\0';
    large->done = 0;
    for( int i = 1; i <= 100; i++ )
    {
        CHECK(whole_frame(20000) == 25000);
        CHECK(large->done == i);
        CHECK(said("fL"));
    }
    end();
}

/* Many small turns, then large ones: the tier goes down for them. */
static void
test_tier_sees_large_turns(void)
{
    struct FrameTierSettings const settings = FrameTier_GetDefaultSettings();
    struct FrameTier tier;
    int frames = 0;

    begin();
    FrameTier_Init(&tier, &settings);
    start_pieces(0, LEDGER_SMALL, 50, 2000);
    while( GameCoreScheduler_CountTasks(g_s) > 0 )
    {
        whole_frame(20000);
        FrameTier_AddFrame(
            &tier,
            &settings,
            8000,
            GameCoreScheduler_GuaranteedTurnsUs(g_s),
            GameCoreScheduler_HadWork(g_s));
    }
    CHECK(tier.tier == 0);
    for( int i = 0; i < 5; i++ )
        start_pieces(0, LEDGER_BUILD, 25000, -1);
    while( tier.tier == 0 && frames < 100 )
    {
        whole_frame(20000);
        FrameTier_AddFrame(
            &tier,
            &settings,
            8000,
            GameCoreScheduler_GuaranteedTurnsUs(g_s),
            GameCoreScheduler_HadWork(g_s));
        frames++;
        /* In the first they only say what their pieces are. */
        CHECK(GameCoreScheduler_GuaranteedTurnsUs(g_s) == (frames == 1 ? 0 : 5 * 25000));
    }
    CHECK(frames <= settings.drop_after + 1);
    CHECK(tier.tier == 2);
    printf(
        "scheduler: 25 ms pieces after many of 50 us: %d frames to %d fps\n",
        frames,
        settings.fps[tier.tier]);
    end();
}

/* ---- prices ---------------------------------------------------------------------------------- */

/* Endless pieces of `kind`; how many go in a slice of `room_us`. */
static struct Made*
measured(
    int kind,
    uint32_t us)
{
    struct Made* made;

    begin();
    made = start_pieces(0, kind, us, -1);
    CHECK(frame(0) == 1); /* its first step */
    return made;
}

static void
test_prices(void)
{
    struct Made* made;
    int frames;

    /* One outlier: no difference to the next frame. */
    made = measured(LEDGER_DECODE, 100);
    frame(1000);
    CHECK(frame(1000) == 10);
    made->us = 50000;
    CHECK(frame(1000) == 1);
    made->us = 100;
    CHECK(frame(1000) == 10);
    /* Also when it is the first there ever was. */
    end();
    made = measured(LEDGER_DECODE, 50000);
    CHECK(frame(1000) == 1);
    made->us = 100;
    CHECK(frame(1000) == 10);
    CHECK(frame(1000) == 10);
    end();

    /* Dearer from now on: two slices are too long, and no more. */
    made = measured(LEDGER_DECODE, 100);
    frame(1000);
    made->us = 700;
    for( int i = 0; i < 20; i++ )
    {
        uint64_t const until = g_now + 1000;

        frame(1000);
        CHECK(g_now <= until || i < 1);
        CHECK(i < 1 || g_now == until - 300);
    }
    /* And cheaper: all sixteen readings but one are new. One a frame until then,
     * and beside the fifteenth all that fit. */
    made->us = 100;
    for( int i = 0; i < 14; i++ )
        CHECK(frame(600) == 1);
    CHECK(frame(600) == 6);
    end();

    /* Two outliers together, while another Task has something for every frame: it is visited none
     * the less, and that teaches. */
    made = measured(LEDGER_DECODE, 100);
    start_pieces(0, LEDGER_CONFIG, 300, -1);
    frame(1000);
    frame(1000);
    made->us = 50000;
    frame(1000);
    frame(1000);
    made->us = 100;
    made->done = 0;
    for( frames = 1; frame(1000) != 6 && frames < 1000; frames++ )
        ;
    printf("scheduler: a kind is as before %d frames after two outliers\n", frames);
    CHECK(frames <= 16);
    end();

    /* No Task, no turn; and nothing is wanted. */
    begin();
    CHECK(frame(1000) == 0);
    CHECK(GameCoreScheduler_GuaranteedTurnsUs(g_s) == 0);
    CHECK(!GameCoreScheduler_HadWork(g_s));
    end();
}

/* ---- waiting --------------------------------------------------------------------------------- */

static void
test_next_frame(void)
{
    begin();
    GameCoreScheduler_StartTask(g_s, &make(&k_frames, "Frames", 'f')->task);
    CHECK(GameCoreScheduler_HadWork(g_s));
    for( int i = 1; i <= 5; i++ )
    {
        GameCoreScheduler_BeginFrame(g_s, the_queue());
        CHECK(GameCoreScheduler_HadWork(g_s));
        slice(g_now + 1000, false);
        CHECK(GameCoreScheduler_HadWork(g_s)); /* it had a turn */
        slice(g_now + 1000, true);
        CHECK(said("f"));
    }
    end();
}

static void
test_reads(void)
{
    begin();
    /* Answered at once: it goes on in the same slice. */
    GameCoreScheduler_StartTask(g_s, &make(&k_reads, "Reads", 'R')->task);
    CHECK(frame(1000) == 2);
    CHECK(said("Rr"));
    /* Later. */
    g_reads_wait = true;
    GameCoreScheduler_StartTask(g_s, &make(&k_reads, "Reads", 'R')->task);
    GameCoreScheduler_StartTask(g_s, &make(&k_awaits, "Awaits", 'A')->task);
    CHECK(frame(1000) == 2);
    CHECK(said("RC"));
    CHECK(g_services == 2); /* the two were asked for together */
    CHECK(GameCoreScheduler_HadWork(g_s));
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(!GameCoreScheduler_HadWork(g_s)); /* they wait for their reads */
    CHECK(frame(1000) == 0);
    answer_reads();
    CHECK(slice(g_now + 1000, true) == 2); /* in the next round, and not only in the next frame */
    CHECK(said("rcA"));
    CHECK(GameCoreScheduler_CountTasks(g_s) == 0);
    end();
}

/* Those that wait are not looked at: no turn until their own answer is here. */
static void
test_waiting_is_left_alone(void)
{
    enum
    {
        WAITING = 1000
    };

    begin();
    g_reads_wait = true;
    for( int i = 0; i < WAITING; i++ )
        GameCoreScheduler_StartTask(g_s, &make(&k_reads, "Reads", 'r')->task);
    CHECK(frame(1000) == WAITING);
    CHECK(g_asked_count == WAITING);
    for( int i = 0; i < 100; i++ )
        CHECK(frame(1000) == 0);
    CHECK(!GameCoreScheduler_HadWork(g_s));
    /* One is answered: that one goes on, and no other. */
    g_asked[500]->pending = 0;
    CHECK(frame(1000) == 1);
    CHECK(GameCoreScheduler_CountTasks(g_s) == WAITING - 1);
    CHECK(frame(1000) == 0);
    end();
}

static void
test_fan_out(void)
{
    begin();
    for( int later = 0; later < 2; later++ )
    {
        struct Made* const made = make(&k_fans_out, "Fan", 'F');

        g_reads_wait = later;
        g_services = 0;
        made->pieces = 10;
        GameCoreScheduler_StartTask(g_s, &made->task);
        frame(1000);
        CHECK(g_services == 1);
        if( later )
        {
            CHECK(said("SSSSSSSSSS"));
            CHECK(GameCoreScheduler_CountTasks(g_s) == 11);
            answer_reads();
            CHECK(frame(1000) == 11);
            CHECK(said("ssssssssssF"));
        }
        else
            CHECK(said("SSSSSSSSSSssssssssssF"));
    }
    /* The parent is dropped: the others go on, counted for nobody. */
    {
        struct Made* const made = make(&k_fans_out, "Fan", 'F');

        made->pieces = 3;
        GameCoreScheduler_StartTask(g_s, &made->task);
        frame(1000);
        GameCoreScheduler_CancelTask(g_s, &made->task);
        CHECK(GameCoreScheduler_CountTasks(g_s) == 3);
        answer_reads();
        frame(1000);
        CHECK(said("SSSsss"));
        CHECK(GameCoreScheduler_CountTasks(g_s) == 0);
    }
    end();
}

static void
post_pieces(
    struct Strand* strand,
    char letter)
{
    struct Made* const made = make(&k_pieces, "Pieces", letter);

    made->kind = LEDGER_DECODE;
    made->amount = 1;
    made->us = 5000;
    made->pieces = 2;
    Strand_PostTask(strand, &made->task);
}

static void
test_startup_strand(void)
{
    begin();
    teach(LEDGER_DECODE, 5000);
    g_strand = Strand_New(g_s, "startup", STRAND_NO_GUARANTEE);
    g_reads_wait = true;
    post_pieces(g_strand, '1');
    Strand_PostTask(g_strand, &make(&k_reads, "Reads", 'A')->task);
    Strand_PostTask(g_strand, &make(&k_awaits, "Awaits", 'B')->task);
    post_pieces(g_strand, '2');
    Strand_PostTask(g_strand, &make(&k_posts, "Posts", 'P')->task);
    CHECK(Strand_CountTasks(g_strand) == 5);
    /* The first has no time: the others, whose first step would fit, do not begin. */
    frame(100);
    CHECK(said(""));
    CHECK(frame(100) == 1);
    CHECK(said("1"));
    /* It ends; the next waits for a read, so the one behind it begins, and waits likewise; then `2`
     * begins, and has no time. */
    CHECK(frame(5000) == 4);
    CHECK(said("1AC"));
    CHECK(Strand_CountTasks(g_strand) == 4);
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(slice(g_now + 100, false) == 0);
    /* The first piece of `2`; then the reads are answered, and P has not begun yet. */
    CHECK(frame(5000) == 1);
    CHECK(said("2"));
    answer_reads();
    frame(5000);
    /* Those two waited longer than `2`. */
    CHECK(said("acB2Pp"));
    CHECK(Strand_CountTasks(g_strand) == 0);
    /* On no strand: they do not wait for one another. */
    start_pieces('x', LEDGER_DECODE, 5000, 1);
    GameCoreScheduler_StartTask(g_s, &make(&k_plain, "Plain", 'y')->task);
    frame(100);
    CHECK(said("y"));
    /* Freed with what is on it, and with nothing else. */
    post_pieces(g_strand, '3');
    Strand_PostTask(g_strand, &make(&k_reads, "Reads", 'A')->task);
    Strand_Free(g_strand);
    CHECK(GameCoreScheduler_CountTasks(g_s) == 1);
    frame(5000);
    CHECK(said("x"));
    end();
}

/* One that was woken and has no time holds the strand too. */
static void
test_startup_strand_woken(void)
{
    begin();
    g_strand = Strand_New(g_s, "startup", STRAND_NO_GUARANTEE);
    teach(LEDGER_DECODE, 5000);
    Strand_PostTask(g_strand, &make(&k_waits_first, "Waits", 'A')->task);
    frame(100);
    CHECK(said("A"));
    Strand_PostTask(g_strand, &make(&k_plain, "Plain", 'B')->task);
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(slice(g_now + 100, false) == 1);
    CHECK(said(""));
    CHECK(slice(g_now + 5000, true) == 2);
    CHECK(said("aB"));
    Strand_Free(g_strand);
    end();
}

/* ---- all of them at once
 * ----------------------------------------------------------------------- */

static void
test_clear(void)
{
    struct Strand* startup;

    for( int answered = 0; answered < 2; answered++ )
    {
        begin();
        g_strand = Strand_New(g_s, "main", STRAND_BEFORE_FRAME);
        startup = Strand_New(g_s, "startup", STRAND_NO_GUARANTEE);
        g_reads_wait = true;
        teach(LEDGER_DECODE, 5000);
        for( int i = 0; i < 3; i++ )
        {
            struct Made* const made = make(&k_fans_out, "Fan", 'F');

            made->pieces = 3;
            GameCoreScheduler_StartTask(g_s, &made->task);
            GameCoreScheduler_StartTask(g_s, &make(&k_awaits, "Awaits", 'A')->task);
            GameCoreScheduler_StartTask(g_s, &make(&k_frames, "Frames", 'f')->task);
            Strand_PostTask(startup, &make(&k_reads, "Reads", 'R')->task);
            start_pieces('p', LEDGER_DECODE, 5000, -1);
        }
        frame(12000);
        /* Woken and not run, not begun, and on the main strand. */
        if( answered )
        {
            answer_reads();
            GameCoreScheduler_BeginFrame(g_s, the_queue());
        }
        Strand_PostTask(startup, &make(&k_reads, "Reads", 'R')->task);
        GameCoreScheduler_StartTask(g_s, &make(&k_plain, "Plain", 'x')->task);
        Strand_PostTask(g_strand, &make(&k_plain, "Plain", 'x')->task);
        CHECK(GameCoreScheduler_CountTasks(g_s) == 3 * 5 + 9 + 3);
        GameCoreScheduler_PrintTasks(g_s);
        GameCoreScheduler_FreeTasks(g_s);
        CHECK(g_alive == 0);
        CHECK(GameCoreScheduler_CountTasks(g_s) == 0);
        CHECK(Strand_CountTasks(startup) == 0 && Strand_CountTasks(g_strand) == 0);
        CHECK(!GameCoreScheduler_HadWork(g_s));
        Strand_Free(startup);
        Strand_Free(g_strand);
        end();
    }
    GameCoreScheduler_Free(NULL);
    Strand_Free(NULL);
}

static void
test_frame_locked(void)
{
    char first[sizeof(g_log)];

    for( int again = 0; again < 2; again++ )
    {
        open_with(&k_host, true);
        for( int i = 0; i < 4; i++ )
        {
            struct Made* const made = make(&k_fans_out, "Fan", 'F');

            made->pieces = 2;
            start_pieces((char)('1' + i), LEDGER_DECODE, again ? 1 : 90000, 3);
            GameCoreScheduler_StartTask(g_s, &made->task);
            GameCoreScheduler_StartTask(g_s, &make(&k_awaits, "Awaits", 'A')->task);
        }
        GameCoreScheduler_BeginFrame(g_s, the_queue());
        slice(0, false);
        CHECK(GameCoreScheduler_CountTasks(g_s) == 0);
        CHECK(g_clock_reads == 0);
        if( again )
            CHECK(strcmp(first, g_log) == 0);
        strcpy(first, g_log);
        end();
    }
    CHECK(strlen(first) == 4 * (3 + 5 + 3));
}

/* ---- sealed ones among the others
 * ----------------------------------------------------------------------- */

/* The scheduler returns for each turn of a sealed Task. The round is the same for all that: each
 * that can go on has one turn in a frame, those that wait longest first, whatever the clock
 * says. */
static void
test_sealed_turns(void)
{
    struct MadeSealed a = { .letter = 'a', .us = 5000, .units = -1 };
    struct MadeSealed b = { .letter = 'b', .us = 7000, .units = -1 };

    begin();
    memset(&g_sealed, 0, sizeof(g_sealed));
    teach(LEDGER_DECODE, 5000);
    teach(LEDGER_CONFIG, 6000);
    start_pieces('1', LEDGER_DECODE, 5000, -1);
    start_sealed_task(&a, LEDGER_UNPACK);
    start_pieces('2', LEDGER_CONFIG, 6000, -1);
    start_sealed_task(&b, LEDGER_BUILD);
    start_pieces('3', LEDGER_DECODE, 5000, -1);
    g_sealed_turns = 0;
    CHECK(frame(0) == 5);
    CHECK(said("ab")); /* the others only said what their first piece is */
    for( int i = 0; i < 100; i++ )
    {
        CHECK(frame(0) == 5);
        CHECK(said("1a2b3"));
        CHECK(GameCoreScheduler_GuaranteedTurnsUs(g_s) == 28000);
        /* No second visit, nor in one more slice. */
        CHECK(slice(g_now, true) == 0);
    }
    CHECK(g_sealed_turns == 2 * 101);
    /* What is left when all are visited goes to who waits longest. */
    CHECK(frame(28000 + 5000) == 6);
    CHECK(said("1a2b31"));
    /* Two had theirs before the picture: the other three have it after it. */
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    CHECK(slice(g_now + 11000, false) == 2);
    CHECK(slice(g_now, true) == 3);
    CHECK(said("a2b31"));
    end();
}

/* And no turn is begun that would not be over by then, before one was given or after it. */
static void
test_sealed_turns_keep_the_deadline(void)
{
    struct MadeSealed a = { .us = 300, .units = -1 };
    struct MadeSealed b = { .us = 700, .units = -1 };
    int turns = 0;

    begin();
    memset(&g_sealed, 0, sizeof(g_sealed));
    teach(LEDGER_DECODE, 400);
    start_pieces(0, LEDGER_DECODE, 400, -1);
    start_sealed_task(&a, LEDGER_UNPACK);
    start_sealed_task(&b, LEDGER_BUILD);
    frame(10000);
    for( int i = 0; i < 1000; i++ )
    {
        uint64_t const until = g_now + 700 + (uint32_t)(i * 37 % 4000);

        GameCoreScheduler_BeginFrame(g_s, the_queue());
        turns += slice(until, false);
        CHECK(g_now <= until);
        CHECK(g_now + 300 > until); /* and no less than there is room for */
    }
    CHECK(turns > 4000);
    /* One that ends does so in its turn. */
    a.units = a.done + 1;
    frame(3000);
    CHECK(!a.ready.listed);
    end();
}

/* A read that would wait for the disk: said to GameCore, and asked for again when it says so. All
 * others have their turns meanwhile. */
static struct ToriRS_IOItem* g_blocked;

static void
block_first_read(
    void* user,
    struct ToriRS_IODoor* door)
{
    for( int i = 0; i < door->active_count; i++ )
    {
        door->active[i]->error_code = -1;
        if( g_blocked )
            continue;
        g_blocked = door->active[i];
        g_blocked->pending = IO_WOULD_BLOCK;
    }
}

static void
test_blocked_read_is_retried(void)
{
    struct BlockedRead read;

    begin();
    g_serves = block_first_read;
    g_blocked = NULL;
    GameCoreScheduler_SetNonBlockingReads(g_s, true);
    GameCoreScheduler_StartTask(g_s, &make(&k_reads, "Reads", 'A')->task);
    start_pieces('p', LEDGER_DECODE, 100, -1);
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    GameCoreScheduler_BeginGuaranteedTurns(g_s);
    CHECK(GameCoreScheduler_RunUntil(g_s, the_queue(), g_now) == TASKS_NEED_IO);
    pump_io();
    CHECK(GameCoreScheduler_NextBlockedRead(g_s, &read));
    CHECK(read.number > 0);
    CHECK(!GameCoreScheduler_NextBlockedRead(g_s, &read));
    CHECK(said("A"));
    for( int i = 0; i < 10; i++ )
    {
        CHECK(frame(0) == 1);
        CHECK(said("p"));
        CHECK(GameCoreScheduler_HasPendingIo(g_s));
    }
    GameCoreScheduler_RetryRead(g_s, read.number);
    CHECK(frame(0) == 2);
    CHECK(said("pa"));
    CHECK(!GameCoreScheduler_HasPendingIo(g_s));
    GameCoreScheduler_RetryRead(g_s, read.number); /* nobody wants it any more */
    end();
    g_serves = fake_service;
}

/* ---- what it costs ---- */

static uint64_t
real_now(void* user)
{
    struct timespec time;

    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_nsec / 1000u;
}

static struct SchedulerHost const k_real = { .now_us = real_now };

BODY(empty)
{
    return TORIRS_STEP_DONE;
}

static void
print_costs(void)
{
    enum
    {
        TASKS = 1000000,
        FRAME = 100
    };
    uint64_t began;

    open_with(&k_real, false);
    g_strand = Strand_New(g_s, "main", STRAND_BEFORE_FRAME);
    began = real_now(NULL);
    for( int i = 0; i < TASKS; i++ )
    {
        Strand_PostTask(g_strand, &make(&k_empty, "Empty", 0)->task);
        if( i % FRAME == FRAME - 1 )
            Strand_RunAll(g_strand);
    }
    printf(
        "scheduler: an empty Task, made, posted, run and freed: %.3f us on the main strand",
        (double)(real_now(NULL) - began) / TASKS);
    Strand_Free(g_strand);
    began = real_now(NULL);
    for( int i = 0; i < TASKS; i++ )
    {
        GameCoreScheduler_StartTask(g_s, &make(&k_empty, "Empty", 0)->task);
        if( i % FRAME == FRAME - 1 )
            slice(UINT64_MAX, true);
    }
    printf(", %.3f us in a slice", (double)(real_now(NULL) - began) / TASKS);
    began = real_now(NULL);
    for( int i = 0; i < TASKS; i++ )
        made_free(&make(&k_empty, "Empty", 0)->task);
    printf(" (%.3f us of it to make and free it)\n", (double)(real_now(NULL) - began) / TASKS);
    end();
}

/* What a disk takes to answer is seen by the frame tier. */
static void
test_slow_reads(void)
{
    open_with(&k_host, false);
    g_disk_us = 100;
    for( int i = 0; i < 40; i++ )
        GameCoreScheduler_StartTask(g_s, &make(&k_reads, "Reader", 'R')->task);
    GameCoreScheduler_BeginFrame(g_s, the_queue());
    slice(g_now + 1000, true);
    CHECK(g_services == 2);
    CHECK(GameCoreScheduler_GuaranteedTurnsUs(g_s) == 4000);
    end();
}

int
main(void)
{
    test_main_strand();
    test_main_strand_may_not_wait();
    test_what_never_ends();
    test_never_overrun();
    test_every_task_is_visited();
    test_none_waits();
    test_small_and_large();
    test_tier_sees_large_turns();
    test_prices();
    test_next_frame();
    test_reads();
    test_slow_reads();
    test_waiting_is_left_alone();
    test_fan_out();
    test_startup_strand();
    test_startup_strand_woken();
    test_clear();
    test_frame_locked();
    test_sealed_turns();
    test_sealed_turns_keep_the_deadline();
    test_blocked_read_is_retried();
    print_costs();
    ToriMem_PagePoolRelease();
    CHECK(ToriMem_LiveTotal() == 0);
    printf("scheduler: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
