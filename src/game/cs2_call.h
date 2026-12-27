#ifndef SRC_GAME_CS2_CALL_H
#define SRC_GAME_CS2_CALL_H

/*
 * A CLIENT SCRIPT IS A CALL: RS_CS2_Call runs it to its end and returns.
 *
 * It never waits. An op that returns a value reads data that is resident before
 * any script runs (the config store, the script, interface and font archives);
 * an op that shows an asset writes the widget and hands the asset to the app,
 * which fills it in when it lands (RS_CS2Host's continuation hooks).
 *
 * One script runs at a time. A script that wants another one run raises it
 * (RS_CS2_Raise), and so does everyone who is inside a packet or an input pass.
 */

#include "game/cs2_transmit.h"

#include <stdint.h>

struct CS2VM2_Script;
struct RS_ClientOpContext;
struct RS_CS2Host;

/** Most arguments a call takes, by position. */
#define RS_CS2_CALL_ARGS_MAX 64
/** Most of them that may be strings. */
#define RS_CS2_CALL_STRS_MAX 16

/** What runs. Zeroed, then filled in: every part but the script is optional.
 *  The call reads its arguments before the script's first instruction and not
 *  after, so they may live where the script itself can free them. */
struct RS_CS2Call
{
    int script_id;
    /** The script, when the caller has it (a test's); else it is found by id. */
    struct CS2VM2_Script* script;
    /** The component it runs for, and the one its dot ops name; -1 for a script
     *  nothing in the tree triggered. A component that is no longer there runs
     *  nothing. */
    int component_id;
    int dot_component_id;
    /** By position: bit i of `str_mask` makes argument i the next of `strs`,
     *  bit i of `long_mask` makes it longs[i]. */
    int const* ints;
    int count;
    uint64_t str_mask;
    char const* const* strs;
    int str_count;
    uint64_t long_mask;
    int64_t const* longs;
    /** The npc, loc, obj or player a trigger's script runs for: made the host's
     *  active one before the script starts. */
    struct RS_ClientOpContext const* subject;
};

/** A call of `script_id` for `component_id` (both component ids), no arguments. */
struct RS_CS2Call
RS_CS2_CallMake(
    int script_id,
    int component_id);

/** Run it now, to its end. Never from inside a script. */
void
RS_CS2_Call(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call);

/** Pick operation `op_index` of node `node`: run its on-op script and tell the
 *  server (deob Statics.method3476). From inside a script (cc_triggerop) it is
 *  done when that script ends, after the ops picked before it. */
void
RS_CS2_PickOp(
    struct RS_CS2Host* host,
    int32_t node,
    int op_index);

/** What a script leaves for its end, in the reference's order (deob
 *  Statics.method4464's finally): the ops it picked, in their order, then the
 *  close it asked for. RS_CS2_Call does it; whoever runs a script on a VM of
 *  its own calls this when the script is over. */
void
RS_CS2_ScriptEnd(struct RS_CS2Host* host);

/** Run it later, in its turn: what the call points at is copied, with the
 *  host's event (key, mouse, op, drag target) as it is now. `join` (may be NULL)
 *  is counted up here and down when the script has ended. */
void
RS_CS2_Raise(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call,
    int* join);

/** One onTimer fire, for the hook the node holds when it RUNS: for a timer pass
 *  that has scripts raised ahead of it, which may replace the hook. */
void
RS_CS2_RaiseTimer(
    struct RS_CS2Host* host,
    int32_t node_index);

/** A pass over the listeners of one channel (RS_CS2_TransmitPass), in its turn
 *  among the raised scripts. `ids` is copied. */
void
RS_CS2_RaiseTransmit(
    struct RS_CS2Host* host,
    enum RS_CS2TransmitChannel channel,
    int unhidden_only,
    int const* ids,
    int id_count);

/** Run the oldest one, if it was raised before the main queue's task number
 *  `before` was posted (TaskRunner_HeadNumber). Says whether it did. */
int
RS_CS2_RunNextRaised(
    struct RS_CS2Host* host,
    uint64_t before);

/** How many are waiting for their turn. */
int
RS_CS2_RaisedCount(struct RS_CS2Host const* host);

/** The script the `index`th of them runs, in their order; 0 for a timer fire or
 *  a pass, which find theirs when they run. */
int
RS_CS2_RaisedScript(
    struct RS_CS2Host const* host,
    int index);

/** What the `index`th of them is: "CS2Call", "CS2Timer", "CS2VarTransmitPass",
 *  "CS2VarTransmitUnhidePass", ... The name long frames charge it to. */
char const*
RS_CS2_RaisedName(
    struct RS_CS2Host const* host,
    int index);

#endif
