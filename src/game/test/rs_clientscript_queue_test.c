/*
 * A small container App used to hold inline, and the one rule in it that is
 * worth more than the container. (The frame-time ring that shared this file
 * is the frame history now: perf/test/frame_history_test.c.)
 *
 * The clientscript queue: a flush that is RE-ENTRANT. Dispatching a held
 * payload can push another -- CC_TRIGGEROP's queue drain reaches this path --
 * and the array-and-count this replaced walked an array it was also being
 * appended to. That loses entries and runs others twice, and a clientscript
 * run twice is a panel that draws its contents twice or a counter that
 * advances by two.
 *
 *   make -C src test-clientscript-queue
 */
#include "game/rs_clientscript_queue.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* --------------------------------------------------------------- queue */

static struct PktRunClientScript
payload(int script_id)
{
    struct PktRunClientScript request;

    memset(&request, 0, sizeof(request));
    request.script_id = script_id;
    request.argc = 1;
    request.intv[0] = script_id * 10;
    return request;
}

static void
test_an_empty_queue(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;

    printf("TEST: an empty clientscript queue\n");

    RS_ClientScriptQueue_Init(&queue);
    CHECK(RS_ClientScriptQueue_Count(&queue) == 0, "a fresh queue holds something");
    CHECK(!RS_ClientScriptQueue_Pop(&queue, &out), "an empty queue handed over a payload");
    /* Nothing is waiting, so nothing is overdue -- however long the client has
     * been running. */
    CHECK(!RS_ClientScriptQueue_FenceOverdue(&queue, 100000, 30),
        "an empty queue reported an overdue fence");
}

static void
test_payloads_come_out_in_the_order_they_went_in(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;
    int i;

    printf("TEST: held payloads keep their order\n");

    /*
     * Order is the whole point of holding them. A tick's scripts are written
     * to run in the order the server pushed them -- a panel's open before its
     * fill -- and a queue that reverses or shuffles them paints the fill into
     * a panel that is not there yet.
     */
    RS_ClientScriptQueue_Init(&queue);
    for( i = 1; i <= 5; i++ )
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = i }, 7);
    CHECK(RS_ClientScriptQueue_Count(&queue) == 5, "the queue holds %d, not 5",
        RS_ClientScriptQueue_Count(&queue));

    for( i = 1; i <= 5; i++ )
    {
        CHECK(RS_ClientScriptQueue_Pop(&queue, &out), "payload %d did not come back", i);
        CHECK(out.script_id == i, "payload %d came out as %d", i, out.script_id);
    }
    CHECK(RS_ClientScriptQueue_Count(&queue) == 0, "the queue is not empty after draining it");
}

static void
test_a_full_queue_grows_and_keeps_order(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;
    int const total = RS_CLIENTSCRIPT_QUEUE_INITIAL * 4 + 3;
    int i;

    printf("TEST: a full queue grows and keeps wire order (U8)\n");

    /*
     * The hold used to REFUSE past 64, and the caller then ran the script on
     * the parallel queue at once: ahead of the tick's packets it should have
     * waited behind, and ahead of the 64 scripts held before it. Order
     * matters more than the cap, so the hold grows instead -- across a wrap,
     * which is where a grow that copies the slots rather than the ring would
     * reorder them.
     */
    RS_ClientScriptQueue_Init(&queue);
    for( i = 0; i < RS_CLIENTSCRIPT_QUEUE_INITIAL / 2; i++ )
    {
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = -1 }, 1);
        RS_ClientScriptQueue_Pop(&queue, &out);
    }
    for( i = 0; i < total; i++ )
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = i }, 1);
    CHECK(RS_ClientScriptQueue_Count(&queue) == total, "the hold holds %d, not %d",
        RS_ClientScriptQueue_Count(&queue), total);
    CHECK(RS_ClientScriptQueue_Capacity(&queue) >= total, "the hold did not grow");
    for( i = 0; i < total; i++ )
    {
        CHECK(RS_ClientScriptQueue_Pop(&queue, &out), "payload %d did not come back", i);
        CHECK(out.script_id == i, "payload %d came out as %d", i, out.script_id);
    }
    CHECK(!RS_ClientScriptQueue_Pop(&queue, &out), "the grown hold handed back an extra payload");
    RS_ClientScriptQueue_Free(&queue);
}

static void
test_a_reset_forgets_what_was_held(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;

    printf("TEST: a reset (a logout) forgets every held payload\n");

    /* The scripts a session sent before it logged out must not run against
     * the title screen or the next session's interfaces. */
    RS_ClientScriptQueue_Init(&queue);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 5 }, 3);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 6 }, 3);
    RS_ClientScriptQueue_Reset(&queue);
    CHECK(RS_ClientScriptQueue_Count(&queue) == 0, "a reset kept %d payloads",
        RS_ClientScriptQueue_Count(&queue));
    CHECK(!RS_ClientScriptQueue_Pop(&queue, &out), "a reset queue handed over a payload");
    CHECK(!RS_ClientScriptQueue_FenceOverdue(&queue, 1000, 30), "a reset queue is overdue");
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 7 }, 4);
    CHECK(RS_ClientScriptQueue_Pop(&queue, &out) && out.script_id == 7,
        "the reset queue does not hold again");
    RS_ClientScriptQueue_Free(&queue);
}

static void
test_a_flush_that_pushes(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;
    int snapshot;
    int dispatched[8];
    int dispatched_count = 0;
    int i;

    printf("TEST: a flush that pushes does not lose or repeat a payload\n");

    /*
     * This is the case the ring exists for. Dispatching a held payload can
     * push another, so the flush loop is re-entrant. An array with a count --
     * cleared first, then walked -- has the pushed payload land in a slot the
     * loop has not read yet: the original is lost, the new one runs in its
     * place, and the new one is ALSO still queued, so it runs again next time.
     *
     * Three held, and the first dispatch pushes two.
     */
    RS_ClientScriptQueue_Init(&queue);
    for( i = 1; i <= 3; i++ )
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = i }, 4);

    snapshot = RS_ClientScriptQueue_Count(&queue);
    for( i = 0; i < snapshot; i++ )
    {
        CHECK(RS_ClientScriptQueue_Pop(&queue, &out), "the flush ran short at %d", i);
        dispatched[dispatched_count++] = out.script_id;
        if( out.script_id == 1 )
        {
            RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 91 }, 5);
            RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 92 }, 5);
        }
    }

    CHECK(dispatched_count == 3, "the flush ran %d payloads, not 3", dispatched_count);
    CHECK(dispatched[0] == 1 && dispatched[1] == 2 && dispatched[2] == 3,
        "the flush ran %d, %d, %d", dispatched[0], dispatched[1], dispatched[2]);

    /* The two pushed inside the flush are waiting for the NEXT one, in order,
     * and neither has been run. */
    CHECK(RS_ClientScriptQueue_Count(&queue) == 2, "the pushed payloads are not both waiting");
    CHECK(RS_ClientScriptQueue_Pop(&queue, &out) && out.script_id == 91, "pushed payload 91");
    CHECK(RS_ClientScriptQueue_Pop(&queue, &out) && out.script_id == 92, "pushed payload 92");
}

static void
test_the_ring_wraps_without_losing_order(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;
    int i;

    printf("TEST: the queue keeps its order across the ring's wrap\n");

    /*
     * Ticks come and go, so head walks all the way round. Every flush must
     * behave the same as the first one -- and an off-by-one in the wrap is a
     * queue that works perfectly for the first sixty-four scripts of a
     * session.
     */
    RS_ClientScriptQueue_Init(&queue);
    for( i = 0; i < RS_CLIENTSCRIPT_QUEUE_INITIAL * 3 + 5; i++ )
    {
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = i }, 1);
        CHECK(RS_ClientScriptQueue_Pop(&queue, &out), "payload %d did not come back", i);
        CHECK(out.script_id == i, "payload %d came out as %d after the wrap", i, out.script_id);
    }

    /* And a partial drain leaves the rest in order across the wrap. */
    for( i = 0; i < 5; i++ )
        RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 300 + i }, 1);
    for( i = 0; i < 5; i++ )
    {
        CHECK(RS_ClientScriptQueue_Pop(&queue, &out), "the partial drain ran short");
        CHECK(out.script_id == 300 + i, "the partial drain reordered: %d", out.script_id);
    }
}

static void
test_the_backstop_measures_the_oldest(void)
{
    struct RS_ClientScriptQueue queue;
    struct PktRunClientScript out;

    printf("TEST: the fence backstop is measured from the oldest held payload\n");

    RS_ClientScriptQueue_Init(&queue);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 1 }, 100);

    /* One cycle inside the bound is still waiting. */
    CHECK(!RS_ClientScriptQueue_FenceOverdue(&queue, 129, 30), "overdue one cycle early");
    CHECK(RS_ClientScriptQueue_FenceOverdue(&queue, 130, 30), "not overdue on the bound");

    /*
     * A LATER arrival does not restart the clock. The backstop asks how long
     * the queue has been waiting, and a busy tick pushing a script every few
     * cycles would otherwise hold the first one indefinitely -- which is
     * exactly the stranding the backstop exists to prevent.
     */
    RS_ClientScriptQueue_Reset(&queue);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 1 }, 100);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 2 }, 125);
    CHECK(RS_ClientScriptQueue_FenceOverdue(&queue, 130, 30),
        "a later arrival restarted the backstop clock");

    /* Draining and refilling DOES start a new one: that is a new wait. */
    RS_ClientScriptQueue_Pop(&queue, &out);
    RS_ClientScriptQueue_Pop(&queue, &out);
    RS_ClientScriptQueue_Hold(&queue, &(struct PktRunClientScript){ .script_id = 3 }, 200);
    CHECK(!RS_ClientScriptQueue_FenceOverdue(&queue, 210, 30),
        "a fresh wait inherited the previous one's clock");
}

int
main(void)
{

    test_an_empty_queue();
    test_payloads_come_out_in_the_order_they_went_in();
    test_a_full_queue_grows_and_keeps_order();
    test_a_reset_forgets_what_was_held();
    test_a_flush_that_pushes();
    test_the_ring_wraps_without_losing_order();
    test_the_backstop_measures_the_oldest();

    if( g_failures )
    {
        printf("rs_clientscript_queue_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("rs_clientscript_queue_test: OK\n");
    return 0;
}
