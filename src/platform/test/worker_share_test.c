/*
 * The platform chart (platform_features.h), and this build's row held to its word: a
 * platform whose thread takes a signal has one that sees the game thread's memory,
 * comes when asked, is waited for when it came, and still answers its messages.
 *
 *   - after Signal, this thread's part and Join, everything both wrote is in place; the
 *     thread came at most once, and Join says whether it did;
 *   - messages posted between shares are answered;
 *   - not started, not allowed and dead: this thread alone.
 */
#include "platform/platform_features.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_share.h"
#include "platform/platform_worker_thread.h"

#include "task/task_wire.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define ITEMS 4096
#define ROUNDS 2000

static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fputc('\n', stderr);                                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while( 0 )

/* One picture, drawn in pieces by whoever takes them. */
struct Picture
{
    int next;
    int calls[2];
    int seen[2];
    /* Read by both, written between shares. */
    unsigned colour;
    unsigned item[ITEMS];
    /* The first rounds wait here for the other thread, which shows that it comes. */
    int wait_for_both;
};

static void
draw(void* argument, int worker)
{
    struct Picture* const picture = argument;

    assert(worker == 0 || worker == 1);
    __atomic_add_fetch(&picture->calls[worker], 1, __ATOMIC_RELAXED);
    __atomic_store_n(&picture->seen[worker], 1, __ATOMIC_RELEASE);
    while( picture->wait_for_both && !__atomic_load_n(&picture->seen[!worker], __ATOMIC_ACQUIRE) )
        Platform_WorkerShare_Yield();
    for( ;; )
    {
        int const i = __atomic_fetch_add(&picture->next, 1, __ATOMIC_RELAXED);

        if( i >= ITEMS )
            return;
        picture->item[i] = picture->colour + (unsigned)i;
    }
}

static void
draw_there(void* argument)
{
    draw(argument, 1);
}

/* One frame. How many threads drew it. */
static int
frame(struct ToriPlatform_WorkerThread* thread, unsigned colour, int wait_for_both)
{
    static struct Picture picture;
    int wrong = 0;
    int came;

    memset(&picture, 0, sizeof(picture));
    picture.colour = colour;
    picture.wait_for_both = wait_for_both;
    ToriPlatform_WorkerThread_Signal(thread, draw_there, &picture);
    draw(&picture, 0);
    came = ToriPlatform_WorkerThread_Join(thread);
    for( int i = 0; i < ITEMS; i++ )
        wrong += picture.item[i] != colour + (unsigned)i;
    CHECK(wrong == 0, "%d of %d items are missing from the picture", wrong, ITEMS);
    CHECK(picture.calls[0] == 1, "worker 0 was called %d times", picture.calls[0]);
    CHECK(picture.calls[1] == came, "worker 1 was called %d times, and Join says %d",
        picture.calls[1], came);
    return picture.calls[0] + picture.calls[1];
}

static void
post(struct ToriPlatform_WorkerThread* thread, int what)
{
    struct TaskWire* const wire = TaskWire_New(0);

    wire->what = what;
    ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR, wire);
}

static int
answers(struct ToriPlatform_WorkerThread* thread)
{
    struct TaskWire* wire;
    int count = 0;

    while( (wire = ToriPlatform_WorkerThread_Take(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR)) )
    {
        TaskWire_Free(wire);
        count++;
    }
    return count;
}

int
main(void)
{
    struct ToriPlatform_WorkerThread* thread;
    struct ToriPlatform_Features const* chart;
    int count;
    int here = 0;
    int asked = 0;
    int answered = 0;
    int together = 0;

    chart = ToriPlatform_Features_Chart(&count);
    for( int i = 0; i < count; i++ )
    {
        int const web = strcmp(chart[i].name, "web") == 0;

        printf("%-16s background thread: mailbox %s, signal %s%s\n", chart[i].name,
            chart[i].worker_abilities & TORIPLATFORM_WORKER_MAILBOX ? "yes" : "no",
            chart[i].worker_abilities & TORIPLATFORM_WORKER_SIGNAL ? "yes" : "no",
            &chart[i] == ToriPlatform_Features_Here() ? "   (this build)" : "");
        CHECK(chart[i].worker_abilities & TORIPLATFORM_WORKER_MAILBOX, "%s: no mailbox", chart[i].name);
        CHECK(((chart[i].worker_abilities & TORIPLATFORM_WORKER_SIGNAL) == 0) == (web != 0),
            "%s: a signal needs the game thread's memory", chart[i].name);
        here += &chart[i] == ToriPlatform_Features_Here();
    }
    CHECK(here == 1, "this build has %d rows", here);

    thread = ToriPlatform_WorkerThread_New();
    CHECK(frame(thread, 1u, 0) == 1, "a thread nobody started drew");
    if( !ToriPlatform_WorkerThread_Start(thread) )
    {
        printf("worker_share_test: this machine has no thread to give; the rest is not run\n");
        ToriPlatform_WorkerThread_Free(thread);
        return failures != 0;
    }
    for( int i = 0; i < 20; i++ )
        CHECK(frame(thread, 7u * (unsigned)i, 1) == 2, "the worker did not come");
    post(thread, TORIPLATFORM_WORKER_MONITOR_ON);
    for( int i = 0; i < ROUNDS; i++ )
    {
        /* One at a time: the loop keeps only the last ask's answer. */
        if( asked == answered )
        {
            post(thread, TORIPLATFORM_WORKER_MONITOR_STATS);
            asked++;
        }
        together += frame(thread, (unsigned)i << 12, 0) == 2;
        answered += answers(thread);
    }
    while( answered < asked )
    {
        Platform_WorkerShare_Yield();
        answered += answers(thread);
    }
    printf("%d of %d frames were drawn by both; %d messages answered\n", together, ROUNDS, answered);
    CHECK(answered == asked, "%d messages, %d answers", asked, answered);

    ToriPlatform_WorkerThread_SetAllowed(thread, 0);
    CHECK(frame(thread, 3u, 0) == 1, "the worker drew where it may not be used");
    ToriPlatform_WorkerThread_SetAllowed(thread, 1);
    CHECK(frame(thread, 4u, 1) == 2, "the worker did not come back");
    ToriPlatform_WorkerThread_Kill(thread);
    for( int i = 0; i < 50; i++ )
        (void)frame(thread, 5u + (unsigned)i, 0);
    CHECK(ToriPlatform_WorkerThread_State(thread) == PLATFORM_WORKER_DEAD, "it is not seen to be dead");
    CHECK(frame(thread, 6u, 0) == 1, "a dead worker drew");
    ToriPlatform_WorkerThread_Free(thread);
    printf(failures ? "worker_share_test: %d FAILED\n" : "worker_share_test: ok\n", failures);
    return failures != 0;
}
