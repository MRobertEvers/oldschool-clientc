#ifndef SRC_GAME_SETTLE_GATE_H
#define SRC_GAME_SETTLE_GATE_H

/*
 * Whether the client is settled, and if it is not, why.
 *
 * "Settled" is asked in four different senses, and each is its own function
 * here because their conditions differ:
 *
 *   - The FRAME is settled (SettleGate_FrameSettled): the live UI tree may be
 *     published. No script settle is owed on the main queue, the main
 *     queue's last drain left no work, the packets do not wait for the
 *     first world, no server tick is half applied, no RUNCLIENTSCRIPT is held for its fence, and the CS2 host has
 *     no request to the App left undrained (a TRIGGEROPLOCAL, a close-modal,
 *     a pause-button resume, a social send). When it is not, the reason
 *     (SettleGate_FrameUnsettledReason) names the first of the main queue's
 *     latch, the owed settle, the first world and the open tick that holds; anything after
 *     those -- a held script or an undrained host request -- is reported as
 *     pending clientscripts.
 *
 *     No sense here pauses the logic ticks. A head parked on the main queue
 *     -- a packet, an interface mount, the boot or a client script, whatever
 *     is queued behind it -- withholds the frame (the main queue's latch) and,
 *     while the packet transaction is open, holds back the logic tick's hooks
 *     (app_turn_tick); the ticks themselves run under it. What the head is
 *     is not asked.
 *   - The PACKET TRANSACTION is open (SettleGate_PacketTransactionOpen): the
 *     main queue was left with work, the packets wait for the first world, a
 *     server tick is open, or a script is
 *     held. While it is, no widget hook may observe the tree.
 *   - The packet pipeline wants a PUMP (SettleGate_PacketPumpWanted): its
 *     transaction is open, or a packet is queued, or a background world job
 *     is pending.
 *   - The WORLD is settled (SettleGate_WorldSettled): no world load is in
 *     flight and no background world job is pending.
 *
 * The caller fills one SettleGateInput with what it reads off its runners,
 * its server tick, its clientscript queue, its CS2 host and its world loader;
 * each function reads only the fields its own sense names.
 *
 * This does not know what a runner, a server tick or a world job is, does not
 * set any latch, and does not print. The caller fills the input, acts on the
 * answer (holding the frame, skipping the hooks, pumping the packets) and logs
 * the reason's name if it logs one.
 */

#include <stdbool.h>

struct SettleGateInput
{
    /** A script settle is owed on the main queue (frame_settle_pending). */
    bool frame_settle_pending;
    /** The main queue's latch: its last drain left work (a parked head of
     *  any kind, a paced stop, the boot's hold of the packet pump). */
    bool packet_runner_had_work;
    /** A fenced server tick has started applying and has not closed. */
    bool server_tick_open;
    /** The packets behind the first REBUILD wait for its region: there is no world
     *  they could go to, and the gameframe is among them. */
    bool first_world_waits;
    /** RUNCLIENTSCRIPTs held for the tick fence. */
    int clientscripts_held;
    /** What the client scripts asked for and has not been done
     *  (RS_CS2_OutPending). */
    int script_requests;
    /** A received packet is queued and not yet popped. */
    bool packets_queued;
    /** A background world job is gathering, staging or committing. */
    bool world_job_pending;
    /** The committed world's zones are still coming in: no gate of a packet
     *  or a script waits for it, only the question whether the world is
     *  settled. */
    bool world_streaming;
    /** A blocking world load is in flight. */
    bool world_load_inflight;
};

/** Why the frame is not settled; the names are the frame latch's log text. */
enum SettleGateReason
{
    SETTLE_GATE_REASON_FRAME_SETTLE_PENDING = 0,
    SETTLE_GATE_REASON_PACKET_RUNNER_HAD_WORK,
    SETTLE_GATE_REASON_FIRST_WORLD_WAITS,
    SETTLE_GATE_REASON_SERVER_TICK_OPEN,
    /** A held script, or any undrained CS2 host request. */
    SETTLE_GATE_REASON_PENDING_CLIENTSCRIPTS,
    SETTLE_GATE_REASON_COUNT,
};

/** May the live UI tree be published? */
bool
SettleGate_FrameSettled(struct SettleGateInput const* in);

/**
 * The first reason the frame is not settled, in the order the latch reports
 * it. Asked only of an input SettleGate_FrameSettled refuses.
 */
enum SettleGateReason
SettleGate_FrameUnsettledReason(struct SettleGateInput const* in);

/** "settled:<reason>", the text the frame latch logs. */
char const*
SettleGate_ReasonName(enum SettleGateReason reason);

/**
 * Is this reason the PACKET SIDE's (the frame contract, app_work.h): the only
 * side that may withhold a frame. Every reason the gate has is: the owed
 * script settle (scripts on the main queue), the main queue's latch, the
 * packets that wait for the first world, the open server tick, and held scripts or undrained host requests (the
 * scripts' own requests). An ordinary task on the parallel queue, or a job
 * on the background queue, is not an input here at all.
 */
bool
SettleGate_ReasonPacketSide(enum SettleGateReason reason);

/*
 * Every reason App_RunOnce returns no commit, named, so that each is
 * classed and none is a silent exit. The gate's own refusal is one of them
 * (its reason above says which).
 */
enum SettleGateWithhold
{
    /** The boot (on the main queue) is baking the tree, and the last frame
     *  is kept over it (App_BootHoldsLastFrame). */
    SETTLE_GATE_WITHHOLD_BOOT = 0,
    /** A logout's bake keeps the last frame (the main queue's boot). */
    SETTLE_GATE_WITHHOLD_LOGOUT_HOLD,
    /** A script settle at the interaction (after the gate passed, so the
     *  main queue held only what the interaction posted) did not finish: a
     *  mount it posted waits on its read. A settle ahead of the gate that did not finish is the
     *  gate's (SETTLE_GATE_WITHHOLD_GATE, reason packet_runner_had_work),
     *  whatever kind of task the parked head is; the logic ticks have run in
     *  that frame either way. */
    SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING,
    /** SettleGate_FrameSettled refused (before or after interaction). */
    SETTLE_GATE_WITHHOLD_GATE,
    /** A replay seek holds the screen (RenderSkip_Held). NOT the packet
     *  side's: a driver's mode, which holds no queue. Left out of the strict
     *  abort by name. */
    SETTLE_GATE_WITHHOLD_REPLAY_SEEK,
    SETTLE_GATE_WITHHOLD_COUNT,
};

/** Is this withhold the packet side's? Every one but the replay seek. */
bool
SettleGate_WithholdPacketSide(enum SettleGateWithhold why);

/** "withheld:<why>", the text a breach or the trace prints. */
char const*
SettleGate_WithholdName(enum SettleGateWithhold why);

/** Is a packet/interface transaction still being applied? */
bool
SettleGate_PacketTransactionOpen(struct SettleGateInput const* in);

/** Should the frame resume the packet pipeline, outside a logic tick? */
bool
SettleGate_PacketPumpWanted(struct SettleGateInput const* in);

/** Is no world load in flight, blocking or background? */
bool
SettleGate_WorldSettled(struct SettleGateInput const* in);

#endif
