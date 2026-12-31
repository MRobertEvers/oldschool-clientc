/*
 * test-platform-io-budget: the desktop executor's frame budget
 * (platform/platform_io_budget.h) against a real PlatformX_IO reading a real
 * dat1 cache, on a clock the test drives (PlatformX_IO_SetBudgetClock), so
 * what "a read costs" is the test's to say and every run answers the same.
 *
 *   platform_x_io_budget_test <dat1 cache dir> [<dat2 cache dir> <its revision>]
 *
 * A BUDGETED Process answers only what the frame's ledger has room for and holds
 * the rest pending, oldest first; the held reads
 * are answered in the order they were asked, each within the starvation bound
 * (held behind k others: within k + 1 windows), however many new reads join
 * behind them; the walk between two calls of one pump is charged; a PLAIN
 * Process answers as asked with reads held; an expedite answers one held read
 * now, keeping the order of the rest; FLUSH answers everything; without a
 * ledger nothing is held.
 *
 * Of a dat2 cache: a large group is unpacked over many windows, the small ones
 * behind it are answered within a few of them, and small ones that keep coming do
 * not hold it up; two reads of one group unpack it once, and what comes
 * of it is what a plain read gives, however it was finished.
 */

#include "task/asyncio.h"
#include "platform/platform_x_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
static int g_ok;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
            g_ok++;                                                                                \
        else                                                                                       \
        {                                                                                          \
            g_fail++;                                                                              \
            printf("FAIL: %s:%d: %s -- ", __FILE__, __LINE__, #cond);                              \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

/* Every read of the clock is 100 us later, so holding a read costs that and
 * answering one a few times it: a
 * window of 6,000 us pays for a handful of the forty. */
static uint64_t g_now = 1000;
static uint64_t g_tick = 100;

static uint64_t
test_clock(void* ud)
{
    (void)ud;
    g_now += g_tick;
    return g_now;
}

#define READS 40

/* A frame with room for `us` of sliced work. */
static struct Ledger g_ledger;

static void
timed_window(
    struct PlatformX_IO* px,
    uint32_t us)
{
    Ledger_SetCounted(&g_ledger, false);
    Ledger_Open(&g_ledger, g_now, us * LEDGER_FLOOR_DIV);
    Ledger_Drawn(&g_ledger, 0);
    PlatformX_IO_BudgetWindow(px, &g_ledger);
}

/* A frame with room for one read. */
static void
one_read_window(struct PlatformX_IO* px)
{
    Ledger_SetCounted(&g_ledger, true);
    g_ledger.kind[LEDGER_READ].counted_amount = 1;
    Ledger_Open(&g_ledger, g_now, 16667);
    Ledger_Drawn(&g_ledger, 0);
    PlatformX_IO_BudgetWindow(px, &g_ledger);
}

static struct ToriRS_IOItem g_items[READS];
/* The order reads were answered in: g_answered[n] is the index of the n-th. */
static int g_answered[READS * 4];
static int g_answered_count;
static int g_seen[READS];

static void
item_reset(
    struct ToriRS_IOItem* item,
    int model)
{
    if( item->data )
        RSCache_Dat1DiskArchiveFree(item->data);
    memset(item, 0, sizeof(*item));
    item->kind = TORIRS_IOK_CACHE;
    item->u.cache.table_id = RSCACHE_DAT1_DISK_TABLE_MODELS;
    item->u.cache.archive_id = model;
    item->u.cache.flags = TORIRS_IO_CACHE_DAT1;
}

/* Record every read that has been answered since the last look, in index
 * order within one look (the executor's own order is checked separately,
 * through the waits). */
static void
note_answers(int first, int count)
{
    for( int i = first; i < first + count; i++ )
        if( !g_seen[i] && g_items[i].pending == 0 && (g_items[i].data || g_items[i].error_code) )
        {
            g_seen[i] = 1;
            g_answered[g_answered_count++] = i;
        }
}

/* The executor by itself: its list filled and emptied by hand, with items that are
 * no task's ask. */
static void
put(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOItem* item)
{
    if( door->active_count == door->active_capacity )
    {
        door->active_capacity = door->active_capacity ? door->active_capacity * 2 : TORIRS_IO_MAX_ITEMS;
        door->active = ToriMem_Realloc(
            ToriMem_Process(), door->active, (size_t)door->active_capacity * sizeof(*door->active));
        assert(door->active);
    }
    door->active[door->active_count++] = item;
}

static void
hand_over(
    struct PlatformX_IO* px,
    struct ToriRS_IODoor* door)
{
    (void)PlatformX_IO_Process(px, door);
    door->active_count = 0;
}

static void
ask(
    struct PlatformX_IO* px,
    struct ToriRS_Pass* pass,
    int first,
    int count)
{
    for( int i = first; i < first + count; i++ )
    {
        item_reset(&g_items[i], 1 + i);
        put(pass->door, &g_items[i]);
    }
    hand_over(px, pass->door);
}

static int
answered_in(int first, int count)
{
    int n = 0;
    for( int i = first; i < first + count; i++ )
        if( g_items[i].pending == 0 )
            n++;
    return n;
}

static void
forget(void)
{
    memset(g_seen, 0, sizeof(g_seen));
    g_answered_count = 0;
}

/* BUDGETED: one window answers what it pays for, the rest is held pending,
 * and the windows that follow answer the rest oldest first. */
static void
check_budgeted(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    struct PlatformIOBudgetStats s;
    int windows = 1;
    int first_window;

    printf("budget: BUDGETED holds what a window cannot pay for\n");
    forget();
    timed_window(px, 6000);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    ask(px, pass, 0, READS);
    first_window = answered_in(0, READS);
    note_answers(0, READS);
    CHECK(first_window >= 1, "the first window answered %d", first_window);
    CHECK(first_window < READS / 2, "one window of 6,000 us answered %d of %d 100-us reads", first_window, READS);
    CHECK(PlatformX_IO_BudgetHeld(px) == READS - first_window, "held %d", PlatformX_IO_BudgetHeld(px));
    for( int i = first_window; i < READS; i++ )
        CHECK(g_items[i].pending == 1, "read %d pending %d", i, g_items[i].pending);
    /* A window that holds work answers it from the oldest: the first
     * first_window were the ones answered. */
    for( int i = 0; i < first_window; i++ )
        CHECK(g_items[i].pending == 0, "read %d (asked %dth) not answered first", i, i);

    /* The rest, a window at a time (a Pump each, as the next pass would). */
    while( PlatformX_IO_BudgetHeld(px) > 0 && windows < 100 )
    {
        int const held_before = PlatformX_IO_BudgetHeld(px);
        timed_window(px, 6000);
        PlatformX_IO_Pump(px);
        windows++;
        CHECK(PlatformX_IO_BudgetHeld(px) < held_before, "window %d answered nothing", windows);
        note_answers(0, READS);
    }
    CHECK(PlatformX_IO_BudgetHeld(px) == 0, "%d still held after %d windows", PlatformX_IO_BudgetHeld(px), windows);
    for( int n = 0; n < g_answered_count; n++ )
        CHECK(g_answered[n] == n, "answer %d was read %d: not the order asked", n, g_answered[n]);
    PlatformX_IO_BudgetStats(px, &s);
    CHECK(s.wait_windows_max <= (uint32_t)READS, "a read waited %u windows", s.wait_windows_max);
    CHECK(s.held_total >= (uint64_t)(READS - first_window), "held_total %llu", (unsigned long long)s.held_total);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* A window with room for one read answers one, and the next one the next. */
static void
check_one_per_window(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    printf("budget: a window answers what it has room for\n");
    forget();
    one_read_window(px);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    ask(px, pass, 0, 4);
    CHECK(answered_in(0, 4) == 1, "a one-read window answered %d", answered_in(0, 4));
    /* More passes inside the SAME window answer nothing more. */
    PlatformX_IO_Pump(px);
    PlatformX_IO_Pump(px);
    CHECK(answered_in(0, 4) == 1, "passes in a spent window answered %d", answered_in(0, 4));
    for( int w = 0; w < 3; w++ )
    {
        one_read_window(px);
        PlatformX_IO_Pump(px);
        CHECK(answered_in(0, 4) == 2 + w, "window %d: %d answered", w + 2, answered_in(0, 4));
    }
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* The starvation bound: new reads joining every window never overtake a
 * held one -- a read held behind k others is answered within k + 1 windows. */
static void
check_no_starvation(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    int asked = 0;
    int windows = 0;

    printf("budget: a steady stream of new reads does not starve the held ones\n");
    forget();
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    one_read_window(px);
    ask(px, pass, 0, 10);
    asked = 10;
    /* Each window answers one and two new ones join: the list grows, and the
     * tenth read (held behind nine) is still answered by its tenth window. */
    while( g_items[9].pending && windows < 40 )
    {
        windows++;
        one_read_window(px);
        if( asked + 2 <= READS )
        {
            ask(px, pass, asked, 2);
            asked += 2;
        }
        else
            PlatformX_IO_Pump(px);
    }
    CHECK(g_items[9].pending == 0, "the tenth read still held after %d windows", windows);
    CHECK(windows <= 9, "the tenth read waited %d windows past its own (bound 9)", windows);
    for( int i = 10; i < asked; i++ )
        CHECK(g_items[i].pending == 1, "read %d, asked later, was answered before the tenth", i);
    /* Drain. */
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
    PlatformX_IO_Pump(px);
    CHECK(PlatformX_IO_BudgetHeld(px) == 0, "FLUSH left %d held", PlatformX_IO_BudgetHeld(px));
    CHECK(answered_in(0, asked) == asked, "FLUSH answered %d of %d", answered_in(0, asked), asked);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* PLAIN answers as asked even with reads held, and leaves those held; an
 * expedite answers one held read now and keeps the order of the rest. */
static void
check_plain_and_expedite(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    struct PlatformIOBudgetStats s;
    int held;

    printf("budget: PLAIN answers as asked; an expedite jumps the list\n");
    forget();
    one_read_window(px);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    ask(px, pass, 0, 8);
    held = PlatformX_IO_BudgetHeld(px);
    CHECK(held == 7, "held %d", held);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
    ask(px, pass, 8, 3);
    CHECK(answered_in(8, 3) == 3, "PLAIN answered %d of 3 with reads held", answered_in(8, 3));
    PlatformX_IO_Pump(px);
    CHECK(PlatformX_IO_BudgetHeld(px) == held, "a PLAIN pump answered held reads (%d left)", PlatformX_IO_BudgetHeld(px));

    CHECK(PlatformX_IO_Expedite(px, &g_items[5]) == 1, "expedite of a held read");
    CHECK(g_items[5].pending == 0, "the expedited read is pending");
    CHECK(PlatformX_IO_Expedite(px, &g_items[5]) == 0, "a second expedite of the same read");
    CHECK(PlatformX_IO_Expedite(px, &g_items[9]) == 0, "expedite of a read that was never held");
    PlatformX_IO_BudgetStats(px, &s);
    CHECK(s.expedited == 1, "expedited %llu", (unsigned long long)s.expedited);
    /* The rest in order: 1, 2, 3, 4, 6, 7, one a window. */
    {
        int const order[] = { 1, 2, 3, 4, 6, 7 };
        (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
        for( int k = 0; k < 6; k++ )
        {
            one_read_window(px);
            PlatformX_IO_Pump(px);
            CHECK(g_items[order[k]].pending == 0, "window %d did not answer read %d", k, order[k]);
            if( k + 1 < 6 )
                CHECK(g_items[order[k + 1]].pending == 1, "window %d answered read %d early", k, order[k + 1]);
        }
    }
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* The walk between two BUDGETED calls of one pump is paid from the window. */
static void
check_walk_charged(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    struct PlatformIOBudgetStats s;

    printf("budget: the walk between two calls is charged\n");
    forget();
    timed_window(px, 2000);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    PlatformX_IO_Pump(px);
    /* A 5 ms walk: the tasks whose reads landed, stepping. */
    g_now += 5000;
    ask(px, pass, 0, 6);
    CHECK(answered_in(0, 6) == 0, "after a 5 ms walk a 2 ms window answered %d", answered_in(0, 6));
    PlatformX_IO_BudgetStats(px, &s);
    CHECK(s.walk_us >= 5000, "walk_us %llu", (unsigned long long)s.walk_us);
    /* A scope change ends the pump: what runs after it is not charged. */
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
    PlatformX_IO_Pump(px);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* Without a ledger nothing is held, in any scope. */
static void
check_no_budget(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    printf("budget: with no ledger nothing is held\n");
    forget();
    PlatformX_IO_BudgetWindow(px, NULL);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    ask(px, pass, 0, READS);
    CHECK(answered_in(0, READS) == READS, "with no ledger %d of %d answered", answered_in(0, READS), READS);
    CHECK(PlatformX_IO_BudgetHeld(px) == 0, "with no ledger %d held", PlatformX_IO_BudgetHeld(px));
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* The owner's hold filter: a read it refuses is answered as asked even in a
 * spent BUDGETED window (the App refuses a sequence load's reads). Here: odd
 * models may not wait. */
static int
odd_may_not_wait(
    void* ud,
    struct ToriRS_IOItem const* item)
{
    (void)ud;
    return (item->u.cache.archive_id & 1) == 0;
}

static void
check_hold_filter(struct PlatformX_IO* px, struct ToriRS_Pass* pass)
{
    printf("budget: a read the owner's filter refuses is never held\n");
    forget();
    PlatformX_IO_SetHoldFilter(px, odd_may_not_wait, NULL);
    one_read_window(px);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    ask(px, pass, 0, 8); /* models 1..8: 1, 3, 5, 7 refused */
    for( int i = 0; i < 8; i += 2 )
        CHECK(g_items[i].pending == 0, "model %d (refused) was held", 1 + i);
    CHECK(PlatformX_IO_BudgetHeld(px) == 3, "held %d of the 4 it may hold (one answered by the window)",
        PlatformX_IO_BudgetHeld(px));
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
    PlatformX_IO_Pump(px);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_PLAIN);
}

/* ---- a dat2 cache: reads unpacked in steps ---------------------------------- */

enum
{
    /* The locs' config group: 2.5 MB of bzip2. Then small groups. */
    LARGE_TABLE = RSCACHE_DAT2_TABLE_CONFIGS,
    LARGE_GROUP = 6,
    SMALL_TABLE = RSCACHE_DAT2_TABLE_MODELS,
    GROUPS = 8,
};

static struct ToriRS_IOItem g_dat2[GROUPS];

static void
push_dat2(
    struct ToriRS_Pass* pass,
    int i,
    int table,
    int group)
{
    struct ToriRS_IOItem* const item = &g_dat2[i];

    RSCache_Dat2DiskArchiveFree(item->data);
    memset(item, 0, sizeof(*item));
    item->kind = TORIRS_IOK_CACHE;
    item->u.cache.table_id = table;
    item->u.cache.archive_id = group;
    put(pass->door, item);
}

/* The large group twice, then small ones. */
static void
ask_dat2(
    struct PlatformX_IO* px,
    struct ToriRS_Pass* pass)
{
    for( int i = 0; i < GROUPS; i++ )
        push_dat2(pass, i, i < 2 ? LARGE_TABLE : SMALL_TABLE, i < 2 ? LARGE_GROUP : i);
    hand_over(px, pass->door);
}

/* How many steps the large group is told to be. */
static int
large_steps(struct RSCache_Dat2Disk* disk)
{
    struct RSCache_Dat2DiskArchive* const raw = RSCache_Dat2DiskArchiveNewLoadRaw(
        disk, RSCache_Dat2DiskTableId(disk, (enum RSCache_Dat2Table)LARGE_TABLE), LARGE_GROUP);
    uint64_t work;

    assert(raw);
    work = RSCache_UnpackWork((uint8_t const*)raw->data, (size_t)raw->data_size, NULL);
    RSCache_Dat2DiskArchiveFree(raw);
    return (int)(work / RSCACHE_UNPACK_SLICE) + 1;
}

static void
check_dat2_answers(
    struct RSCache_Dat2Disk* disk,
    char const* how)
{
    for( int i = 0; i < GROUPS; i++ )
    {
        struct RSCache_Dat2DiskArchive const* const got = g_dat2[i].data;
        struct RSCache_Dat2DiskArchive* const plain =
            RSCache_Dat2DiskArchiveNewLoad(
                disk, RSCache_Dat2DiskTableId(disk, (enum RSCache_Dat2Table)g_dat2[i].u.cache.table_id),
                g_dat2[i].u.cache.archive_id);
        int same;

        assert(plain);
        CHECK(RSCache_Dat2DiskArchiveInitMetadata(disk, plain), "%s: group %d has no metadata", how, i);
        same = got && g_dat2[i].pending == 0 && got->data_size == plain->data_size &&
               memcmp(got->data, plain->data, (size_t)got->data_size) == 0 && got->file_count == plain->file_count &&
               got->revision == plain->revision && got->archive_id == plain->archive_id;
        CHECK(same, "%s: read %d is not the plain read", how, i);
        RSCache_Dat2DiskArchiveFree(plain);
    }
}

/* A frame with room for one read and one step. */
static void
one_step_window(struct PlatformX_IO* px)
{
    Ledger_SetCounted(&g_ledger, true);
    g_ledger.kind[LEDGER_READ].counted_amount = LEDGER_NO_LIMIT;
    g_ledger.kind[LEDGER_UNPACK].counted_amount = 1;
    Ledger_Open(&g_ledger, g_now, 16667);
    Ledger_Drawn(&g_ledger, 0);
    PlatformX_IO_BudgetWindow(px, &g_ledger);
}

static void
check_unpacking(
    char const* directory,
    char const* revision)
{
    struct RSCache profile;
    struct RSCache_Dat2Disk* const disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(directory);
    struct RSCache_Dat2Disk* const plain = RSCache_Dat2DiskNewReadOnlyFromDirectory(directory);
    struct ToriRS_Pass* const pass = ToriRS_Pass_New();

    printf("budget: a large group is unpacked in steps\n");
    assert(disk);
    assert(plain);
    if( !RSCache_ProfileByName(revision, &profile) )
    {
        CHECK(0, "no revision %s", revision);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    RSCache_Dat2DiskSetProfile(plain, &profile);
    for( int how = 0; how < 4; how++ )
    {
        struct PlatformX_IO* const px = PlatformX_IO_New();
        int windows = 1;
        int small_done_at = 0;
        int const steps = large_steps(plain);

        PlatformX_IO_InitDat2Disk(px, disk);
        PlatformX_IO_SetBudgetClock(px, test_clock, NULL);
        one_step_window(px);
        (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
        ask_dat2(px, pass);
        CHECK(g_dat2[0].pending == 1 && g_dat2[1].pending == 1, "a step answered a group of megabytes");
        if( how == 0 )
        {
            while( PlatformX_IO_BudgetHeld(px) > 0 && windows < 1000 )
            {
                one_step_window(px);
                PlatformX_IO_Pump(px);
                windows++;
                if( !small_done_at )
                {
                    int waiting = 0;
                    for( int i = 2; i < GROUPS; i++ )
                        waiting += g_dat2[i].pending != 0;
                    if( waiting == 0 )
                    {
                        small_done_at = windows;
                        CHECK(g_dat2[0].pending == 1, "the small groups waited for the large one");
                    }
                }
            }
            CHECK(steps > 40, "the large group is %d steps", steps);
            /* A step each, every other one the large group's. */
            CHECK(small_done_at > 0 && small_done_at <= 2 * (GROUPS - 2) + 2, "the %d small groups took %d windows",
                GROUPS - 2, small_done_at);
            CHECK(windows <= steps + GROUPS + 2, "%d windows for %d steps and the small groups", windows, steps);
            CHECK(PlatformX_IO_BudgetHeld(px) == 0, "%d held after %d windows", PlatformX_IO_BudgetHeld(px), windows);
            check_dat2_answers(plain, "in steps");
        }
        else if( how == 1 )
        {
            /* The second read of the large group is waited for: both are answered. */
            CHECK(PlatformX_IO_Expedite(px, &g_dat2[1]) == 1, "the follower was not found");
            CHECK(g_dat2[1].pending == 0 && g_dat2[0].pending == 0, "an expedited follower left its group half unpacked");
            (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
            PlatformX_IO_Pump(px);
            check_dat2_answers(plain, "expedited");
        }
        else if( how == 2 )
        {
            int group = 100;
            int answered = 0;

            /* A small group more for every one answered, for as long as it takes. */
            while( g_dat2[0].pending && windows < 4 * steps )
            {
                one_step_window(px);
                for( int i = 2; i < GROUPS; i++ )
                    if( g_dat2[i].pending == 0 )
                    {
                        answered++;
                        push_dat2(pass, i, SMALL_TABLE, group++);
                    }
                hand_over(px, pass->door);
                windows++;
            }
            CHECK(g_dat2[0].pending == 0 && g_dat2[1].pending == 0, "small groups held the large one up for %d windows",
                windows);
            CHECK(windows <= 2 * steps + 4, "%d windows for %d steps, small groups coming", windows, steps);
            CHECK(answered >= windows / 2 - 4, "%d small groups answered in %d windows", answered, windows);
            (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
            PlatformX_IO_Pump(px);
            check_dat2_answers(plain, "small ones coming");
        }
        else
        {
            /* The executor goes away with a group half unpacked. */
            (void)PlatformX_IO_BudgetHeld(px);
        }
        PlatformX_IO_Free(px);
    }
    for( int i = 0; i < GROUPS; i++ )
        RSCache_Dat2DiskArchiveFree(g_dat2[i].data);
    ToriRS_Pass_Free(pass);
    RSCache_Dat2DiskFree(plain);
    RSCache_Dat2DiskFree(disk);
}

int
main(
    int argc,
    char** argv)
{
    char const* dat1_dir = argc > 1 ? argv[1] : "../cache254.lostcity";
    struct PlatformX_IO* px;
    struct RSCache_Dat1Disk* dat1;
    struct ToriRS_Pass* pass;

    px = PlatformX_IO_New();
    assert(px);
    dat1 = RSCache_Dat1DiskNewFromDirectory(dat1_dir);
    if( !dat1 )
    {
        fprintf(stderr, "platform_x_io_budget_test: no dat1 cache at %s\n", dat1_dir);
        return 1;
    }
    PlatformX_IO_InitDat1Disk(px, dat1);
    PlatformX_IO_SetBudgetClock(px, test_clock, NULL);
    Ledger_Init(&g_ledger, test_clock, NULL);
    pass = ToriRS_Pass_New();

    check_budgeted(px, pass);
    check_one_per_window(px, pass);
    check_no_starvation(px, pass);
    check_plain_and_expedite(px, pass);
    check_walk_charged(px, pass);
    check_no_budget(px, pass);
    check_hold_filter(px, pass);
    if( argc > 3 && argv[2][0] )
        check_unpacking(argv[2], argv[3]);
    (void)g_tick;

    for( int i = 0; i < READS; i++ )
        if( g_items[i].data )
            RSCache_Dat1DiskArchiveFree(g_items[i].data);
    ToriRS_Pass_Free(pass);
    PlatformX_IO_Free(px);
    RSCache_Dat1DiskFree(dat1);
    printf("platform_x_io_budget_test: %d ok, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
