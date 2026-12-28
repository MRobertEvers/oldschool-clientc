/*
 * The settle gate: when the frame may be published and what the latch says
 * holds it, when the packet transaction is open, when the frame resumes the
 * packet pipeline, and when the world is settled.
 *
 * A gate that says settled too early publishes half a transaction; one that
 * never says it freezes the picture on the last committed frame. A reason
 * name that drifts breaks every frame_latch log reader.
 *
 *   make -C src test-settle-gate
 */
#include "game/settle_gate.h"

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

static struct SettleGateInput
quiet(void)
{
    struct SettleGateInput in;

    memset(&in, 0, sizeof(in));
    return in;
}

static void
test_a_quiet_client_is_settled(void)
{
    struct SettleGateInput in = quiet();

    printf("TEST: a quiet client is settled in every sense\n");
    CHECK(SettleGate_FrameSettled(&in), "frame settled");
    CHECK(!SettleGate_PacketTransactionOpen(&in), "no transaction open");
    CHECK(!SettleGate_PacketPumpWanted(&in), "no pump wanted");
    CHECK(SettleGate_WorldSettled(&in), "world settled");
}

static void
test_each_frame_condition_holds_the_frame(void)
{
    struct SettleGateInput in;

    printf("TEST: each frame condition alone holds the frame\n");
    in = quiet(), in.frame_settle_pending = true;
    CHECK(!SettleGate_FrameSettled(&in), "settle pending");
    in = quiet(), in.packet_runner_had_work = true;
    CHECK(!SettleGate_FrameSettled(&in), "packet runner latch");
    in = quiet(), in.first_world_waits = true;
    CHECK(!SettleGate_FrameSettled(&in), "packets waiting for the first world");
    in = quiet(), in.server_tick_open = true;
    CHECK(!SettleGate_FrameSettled(&in), "server tick open");
    in = quiet(), in.clientscripts_held = 1;
    CHECK(!SettleGate_FrameSettled(&in), "held clientscript");
    in = quiet(), in.script_requests = 1;
    CHECK(!SettleGate_FrameSettled(&in), "a script's request to the App");
}

static void
test_world_and_queue_do_not_hold_the_frame(void)
{
    struct SettleGateInput in = quiet();

    printf("TEST: a queued packet or a world load does not hold the frame\n");
    in.packets_queued = true;
    in.world_job_pending = true;
    in.world_load_inflight = true;
    CHECK(SettleGate_FrameSettled(&in), "frame settled with world and queue busy");
}

static void
test_reason_order_and_names(void)
{
    struct SettleGateInput in = quiet();

    printf("TEST: the reason is the first holding condition, with today's names\n");
    in.frame_settle_pending = true;
    in.packet_runner_had_work = true;
    in.first_world_waits = true;
    in.server_tick_open = true;
    in.clientscripts_held = 1;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_PACKET_RUNNER_HAD_WORK,
          "a parked head ahead of owed scripts: the main queue's latch first");
    in.packet_runner_had_work = false;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_FRAME_SETTLE_PENDING, "settle second");
    in.frame_settle_pending = false;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_FIRST_WORLD_WAITS, "the first world third");
    in.first_world_waits = false;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_SERVER_TICK_OPEN, "tick fourth");
    in.server_tick_open = false;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_PENDING_CLIENTSCRIPTS, "scripts last");

    in = quiet();
    in.script_requests = 2;
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_PENDING_CLIENTSCRIPTS,
          "an undrained host request reads as pending clientscripts");

    CHECK(strcmp(SettleGate_ReasonName(SETTLE_GATE_REASON_FRAME_SETTLE_PENDING),
                 "settled:frame_settle_pending") == 0, "name 0");
    CHECK(strcmp(SettleGate_ReasonName(SETTLE_GATE_REASON_PACKET_RUNNER_HAD_WORK),
                 "settled:packet_runner_had_work") == 0, "name 1");
    CHECK(strcmp(SettleGate_ReasonName(SETTLE_GATE_REASON_SERVER_TICK_OPEN),
                 "settled:server_tick_open") == 0, "name 2");
    CHECK(strcmp(SettleGate_ReasonName(SETTLE_GATE_REASON_PENDING_CLIENTSCRIPTS),
                 "settled:pending_clientscripts") == 0, "name 3");
}

static void
test_packet_transaction_and_pump(void)
{
    struct SettleGateInput in;

    printf("TEST: the packet transaction and the frame's pump\n");
    in = quiet(), in.packet_runner_had_work = true;
    CHECK(SettleGate_PacketTransactionOpen(&in) && SettleGate_PacketPumpWanted(&in), "packet latch");
    in = quiet(), in.first_world_waits = true;
    CHECK(SettleGate_PacketTransactionOpen(&in) && SettleGate_PacketPumpWanted(&in), "the first world");
    in = quiet(), in.server_tick_open = true;
    CHECK(SettleGate_PacketTransactionOpen(&in) && SettleGate_PacketPumpWanted(&in), "open tick");
    in = quiet(), in.clientscripts_held = 3;
    CHECK(SettleGate_PacketTransactionOpen(&in) && SettleGate_PacketPumpWanted(&in), "held script");

    in = quiet(), in.frame_settle_pending = true;
    CHECK(!SettleGate_PacketTransactionOpen(&in), "a script settle owed, not yet tried, is not the packet transaction");
    in = quiet(), in.script_requests = 4;
    CHECK(!SettleGate_PacketTransactionOpen(&in), "host requests are not the packet transaction");

    in = quiet(), in.packets_queued = true;
    CHECK(!SettleGate_PacketTransactionOpen(&in), "a queued packet is not an open transaction");
    CHECK(SettleGate_PacketPumpWanted(&in), "but it wants a pump");
    in = quiet(), in.world_job_pending = true;
    CHECK(SettleGate_PacketPumpWanted(&in), "a pending world job wants a pump");
    in = quiet(), in.world_load_inflight = true;
    CHECK(!SettleGate_PacketPumpWanted(&in), "a blocking load alone does not");
}

static void
test_world_settled(void)
{
    struct SettleGateInput in;

    printf("TEST: the world is settled only with no load of either kind\n");
    in = quiet(), in.world_load_inflight = true;
    CHECK(!SettleGate_WorldSettled(&in), "blocking load");
    in = quiet(), in.world_job_pending = true;
    CHECK(!SettleGate_WorldSettled(&in), "background job");
    in = quiet(), in.world_streaming = true;
    CHECK(!SettleGate_WorldSettled(&in), "a world's zones still coming in");
    in = quiet(), in.packet_runner_had_work = true, in.frame_settle_pending = true;
    CHECK(SettleGate_WorldSettled(&in), "runner latches are not the world");
}

/*
 * The frame contract's first rule, as the gate sees it: only the packet side
 * withholds a frame. An ordinary task on the parallel queue that waits
 * forever is not an input at all -- the client fills the gate from the
 * runners' latches, the tick and the scripts, never from the parallel
 * queue's length -- so with nothing else pending the frame is published. A
 * client script on the main queue (a settle owed, frame_settle_pending) and
 * a waiting packet task (the main queue's latch) each withhold it, and every reason
 * the gate can give, and every withhold App_RunOnce has but the replay
 * seek's, is classed as the packet side's.
 */
static void
test_only_the_packet_side_withholds_a_frame(void)
{
    struct SettleGateInput in;

    printf("TEST: only the packet side withholds a frame\n");
    in = quiet();
    /* A parallel task waiting forever on a read: the queue holds it, and the
     * gate is never told -- the published frame is a correct frame. */
    CHECK(SettleGate_FrameSettled(&in), "an ordinary parallel task waiting forever publishes");
    in = quiet(), in.world_job_pending = true;
    CHECK(SettleGate_FrameSettled(&in), "a background job publishes");
    in = quiet(), in.frame_settle_pending = true;
    CHECK(!SettleGate_FrameSettled(&in), "a client script owing a settle withholds");
    CHECK(SettleGate_ReasonPacketSide(SettleGate_FrameUnsettledReason(&in)), "and it is packet side");
    in = quiet(), in.packet_runner_had_work = true;
    CHECK(!SettleGate_FrameSettled(&in), "a waiting packet task withholds");
    CHECK(SettleGate_ReasonPacketSide(SettleGate_FrameUnsettledReason(&in)), "and it is packet side");
    for( int r = 0; r < SETTLE_GATE_REASON_COUNT; r++ )
        CHECK(SettleGate_ReasonPacketSide((enum SettleGateReason)r), "gate reason %d is packet side", r);
    for( int w = 0; w < SETTLE_GATE_WITHHOLD_COUNT; w++ )
    {
        enum SettleGateWithhold why = (enum SettleGateWithhold)w;
        CHECK(strncmp(SettleGate_WithholdName(why), "withheld:", 9) == 0, "withhold %d is named", w);
        CHECK(SettleGate_WithholdPacketSide(why) == (why != SETTLE_GATE_WITHHOLD_REPLAY_SEEK),
              "withhold %s is packet side unless it is the replay seek", SettleGate_WithholdName(why));
    }
}

/*
 * NEVER PAUSE. Every script is on the main queue, behind whatever was posted
 * before it, so a script settle is owed whenever a script is queued -- also
 * behind a packet that waits on a read. Whatever the parked head is (a
 * packet, an interface mount, a script), the gate withholds the frame by the
 * main queue's latch and holds the tick's hooks back (the packet transaction
 * is open); nothing in it asks what the head is, and nothing in it pauses the
 * logic ticks.
 */
static void
test_a_parked_head_withholds_whatever_it_is(void)
{
    struct SettleGateInput in;

    printf("TEST: a parked main-queue head of any kind withholds the frame by the main queue's latch\n");
    in = quiet(), in.frame_settle_pending = true, in.packet_runner_had_work = true;
    CHECK(!SettleGate_FrameSettled(&in), "a parked head with scripts owed withholds the frame");
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_PACKET_RUNNER_HAD_WORK,
          "named by the main queue's latch");
    CHECK(SettleGate_PacketTransactionOpen(&in), "and the packet transaction is open (no hooks)");

    in = quiet(), in.frame_settle_pending = true;
    CHECK(!SettleGate_FrameSettled(&in), "a settle owed and not yet tried withholds the frame");
    CHECK(SettleGate_FrameUnsettledReason(&in) == SETTLE_GATE_REASON_FRAME_SETTLE_PENDING,
          "named as the owed settle");
    CHECK(!SettleGate_PacketTransactionOpen(&in), "and the tick's hooks may run (nothing parked)");
}

int
main(void)
{
    test_a_quiet_client_is_settled();
    test_only_the_packet_side_withholds_a_frame();
    test_each_frame_condition_holds_the_frame();
    test_world_and_queue_do_not_hold_the_frame();
    test_reason_order_and_names();
    test_a_parked_head_withholds_whatever_it_is();
    test_packet_transaction_and_pump();
    test_world_settled();
    if( g_failures )
    {
        printf("settle_gate_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("settle_gate_test: all passed\n");
    return 0;
}
