#ifndef SRC_SERVERSCRIPT_SSVM_DEBUG_H
#define SRC_SERVERSCRIPT_SSVM_DEBUG_H

/*
 * The VM's half of the script debugger: line breakpoints and stepping.
 *
 * A HALT IS A SUSPEND
 *
 * The VM already stops in the middle of a script and resumes it on a later
 * tick (SSVM_Suspend, ssvm.h): `p_delay` leaves pc, both stacks and every
 * local exactly where they were and the engine calls SSVM_Execute again. A
 * debugger halt is the same thing with a different wake-up -- the debugger's
 * "continue" instead of a delay running out -- so it costs no new machinery
 * in the interpreter: SSVM_DEBUG_HALTED is one more suspend status, and
 * everything that already copes with a script that returns before it
 * finishes copes with this one.
 *
 * What the VM decides, and what it leaves to the host:
 *
 *   - the VM decides WHERE a halt may happen (a statement start, or a pc that
 *     carries a breakpoint) and stops BEFORE running that instruction;
 *   - the host decides WHETHER this state may be held at all
 *     (`SSVM_DebugState.unhaltable`: a proc whose answer C is waiting on
 *     cannot be parked) and what else a halt means (whose zone stops).
 *
 * COST
 *
 * `SSVM_Env.debug` is NULL unless a debugger is attached, and the
 * interpreter tests that one pointer per instruction. With a debugger
 * attached but nothing armed (no breakpoint, no step, no entry stop) the
 * check returns on `armed == 0`.
 */

#include <stdint.h>

struct SSVM_State;
struct SSVM_Script;

/** Why SSVM_Execute returned SSVM_DEBUG_HALTED. */
enum SSVM_HaltReason
{
    SSVM_HALT_NONE = 0,
    /** A pc that carries a breakpoint. `SSVM_DebugState.breakpoint` names it. */
    SSVM_HALT_BREAKPOINT,
    /** A step (in / over / out) reached the statement it was waiting for. */
    SSVM_HALT_STEP,
    /** The host asked for the state's first statement (a forced trigger run
     *  with stop-on-entry, or "pause" on a zone a script was just started in). */
    SSVM_HALT_ENTRY,
    /** The host's own predicate (`SSVM_Debug.host_should_halt`) said so. */
    SSVM_HALT_HOST,
    /** The script aborted with the debugger set to break on errors. It is
     *  held at the failing instruction; resuming it delivers the abort. */
    SSVM_HALT_ERROR,
};

enum SSVM_StepMode
{
    SSVM_STEP_NONE = 0,
    /** Halt at the next statement start anywhere: into a gosub, out of a
     *  return, or the next line of this frame. */
    SSVM_STEP_IN,
    /** Halt at the next statement start in this frame or a caller's. */
    SSVM_STEP_OVER,
    /** Halt at the next statement start in a caller's frame. */
    SSVM_STEP_OUT,
    /** Halt at the first statement start. */
    SSVM_STEP_ENTRY,
};

/** Per-state debugger bookkeeping. Lives inside SSVM_State as `dbg`; zeroed
 *  with the rest of the state, which is "not stepping, haltable". */
struct SSVM_DebugState
{
    /** The host's word that this run cannot be held: the C caller reads the
     *  script's answer off its stack the moment SSVM_Execute returns
     *  (ToriRSServer_ScriptsRunHookIntSv) or is itself the inside of another
     *  script's command. A breakpoint here is reported, not honoured. */
    uint8_t unhaltable;
    /** The debugger's Run (not Debug): the person asked for the script to run
     *  through, so no breakpoint, step or host break holds it and an error
     *  aborts it as it would with no debugger. Unlike `unhaltable` nothing is
     *  counted -- a hit here is not a missed stop. Survives every execution
     *  of the state; `unhaltable` is recomputed per execution. */
    uint8_t run_only;
    /** Set by SSVM_DebugResume: the next check is at the pc the state halted
     *  at, and must let it run rather than halt on it again. */
    uint8_t resuming;
    /** enum SSVM_StepMode. */
    uint8_t step;
    /** enum SSVM_HaltReason of the last halt. */
    uint8_t halt_reason;
    /** Frame depth / line / script at the moment the step was armed. */
    int32_t step_fp;
    int32_t step_line;
    const struct SSVM_Script* step_script;
    /** The breakpoint id that halted it (SSVM_HALT_BREAKPOINT), else 0. */
    uint16_t breakpoint;
    /** Held on an error (SSVM_HALT_ERROR): the next SSVM_Execute delivers
     *  the abort `err` already describes instead of running on. */
    uint8_t error_pending;
    /** The host's name for this state while a debugger can see it (a DAP
     *  thread id). 0 until the host assigns one. */
    uint32_t serial;
    /** 1 once SSVM_DebugCheck has seen this state at all. */
    uint8_t started;
    /** 1 during the state's very first SSVM_DebugCheck only: the script is
     *  starting, not entering a proc it calls or a label it jumps to (both of
     *  which are also an entry, pc -1). For host_should_halt. */
    uint8_t at_start;
    /** The host removed the entity this held state works on (its npc was
     *  freed under the halt). Its stack and variables stay readable; the next
     *  SSVM_Execute delivers the abort `err` describes, as `error_pending`
     *  does, and a host refuses to step it. */
    uint8_t subject_removed;
};

/**
 * Line breakpoints, kept per script as a pc-indexed table of breakpoint ids.
 *
 * Indexed by script id rather than hung off SSVM_Script because the provider's
 * scripts are shared and const; a table of their own means a debugger attaches
 * and detaches without touching a single script.
 *
 * One set per script table. A reload swaps the host's table while held and
 * parked states still run the old one, and a script id names a different body
 * in each: a pc armed for the new body means another statement, or nothing,
 * in the old. So a set is bound to the table it was armed against, and a
 * state is checked only against the set of the table it is running.
 */
struct SSVM_Breakpoints
{
    /** [capacity] tables of [op_count] ids, NULL where a script has none. */
    uint16_t** by_script;
    int32_t* op_counts;
    int32_t capacity;
    /** pcs that carry a breakpoint, over every script. */
    int32_t armed_pcs;
    /** The script table these were armed against: the provider's `scripts`,
     *  `base[0..base_count)`. NULL: unbound, and asked about any script (a
     *  host that never swaps tables need not bind one). */
    const struct SSVM_Script* base;
    int32_t base_count;
    /** The host's name for that table (a script generation). */
    uint32_t generation;
};

enum
{
    /** Retired tables a debugger keeps sets for: the host's own cap on
     *  retired script tables (16) and one spare. */
    SSVM_DEBUG_RETIRED_MAX = 17,
};

typedef int (*SSVM_DebugHostHalt)(
    struct SSVM_State* state,
    void* user);

/**
 * One per env while a debugger is attached (`SSVM_Env.debug`).
 */
struct SSVM_Debug
{
    /** The set for the table scripts start in now. SSVM_DebugSetLineBreakpoints
     *  and SSVM_DebugClearBreakpoints act on this one only. */
    struct SSVM_Breakpoints breakpoints;
    /** Sets of tables the host has swapped out but that states still run,
     *  as they were when that table was current (SSVM_DebugBindTable). */
    struct SSVM_Breakpoints retired[SSVM_DEBUG_RETIRED_MAX];
    int32_t retired_count;
    /** armed_pcs summed over `retired`, so the per-instruction "anything
     *  armed?" test stays one load per set kind. */
    int32_t retired_armed_pcs;
    /** States with a step or an entry stop pending. Maintained by
     *  SSVM_DebugStep / SSVM_DebugCheck; a state released mid-step must be
     *  passed to SSVM_DebugForget. */
    int32_t steppers;
    /** Optional, consulted at statement starts while `host_armed`: return 1 to
     *  halt with SSVM_HALT_HOST. */
    SSVM_DebugHostHalt host_should_halt;
    /** Asked when a line breakpoint is reached in a haltable run: 0 runs on
     *  as if there were none (a condition, a hit count, a logpoint). NULL
     *  accepts every one. Shares host_user. */
    int (*host_accept_breakpoint)(
        struct SSVM_State* state,
        uint16_t breakpoint,
        void* user);
    void* host_user;
    int host_armed;
    /** Optional: told when a state is released, so a host that listed it (a
     *  DAP thread) can forget it. Called before the state is recycled. */
    void (*host_released)(
        struct SSVM_State* state,
        void* user);
    /** Breakpoint hits refused because the state was unhaltable. A host reads
     *  and resets it to tell the user a breakpoint fired where it could not
     *  hold. */
    uint32_t unhaltable_hits;
    uint16_t last_unhaltable_breakpoint;

    /** Hold a script that aborts instead of ending it (the IDE's "Script
     *  errors" exception filter). */
    int break_on_error;
    /** Errors that could not be held (an unhaltable run), for the console. */
    uint32_t unhaltable_errors;
};

void
SSVM_DebugInit(struct SSVM_Debug* debug);

/** Frees the breakpoint tables. NULL ok. */
void
SSVM_DebugFree(struct SSVM_Debug* debug);

/**
 * Replace every breakpoint in `script` with one per entry of `lines`.
 *
 * A line with no code of its own moves to the next line that has some, as an
 * IDE expects; `out_lines[i]` is the line it landed on, or 0 when nothing at
 * or after it in the script carries code. `ids[i]` is stored at every
 * statement start of that line (a line can have several: a loop's condition
 * is emitted again at its foot). Ids must be non-zero.
 *
 * Returns the number of breakpoints that landed.
 */
/**
 * Called by SSVM_Execute when `state` has just aborted. 1 when the debugger
 * takes it instead: the state is left SSVM_DEBUG_HALTED with
 * SSVM_HALT_ERROR, `err` intact, and `error_pending` set.
 */
int
SSVM_DebugOnError(struct SSVM_State* state);

int
SSVM_DebugSetLineBreakpoints(
    struct SSVM_Debug* debug,
    const struct SSVM_Script* script,
    const int32_t* lines,
    const uint16_t* ids,
    int count,
    int32_t* out_lines);

/** Drops every breakpoint in every script of the current table. Retired
 *  tables' sets are left as they are (SSVM_DebugDropTable). */
void
SSVM_DebugClearBreakpoints(struct SSVM_Debug* debug);

/**
 * The host's script table is now `base[0..count)`, named `generation`. The
 * current set is retired with the table it was armed against (when it was
 * bound to one and `keep_previous` says states still run that table), and an
 * empty set is bound to `base`. With every retired place taken, the oldest
 * set is dropped first: its states lose their line breakpoints, nothing else.
 * Returns 1 when the previous set was kept.
 */
int
SSVM_DebugBindTable(
    struct SSVM_Debug* debug,
    const struct SSVM_Script* base,
    int32_t count,
    uint32_t generation,
    int keep_previous);

/** Free retired set `index` (0 .. retired_count-1): its table is gone, or no
 *  state runs it any more. Later sets move down one. */
void
SSVM_DebugDropTable(
    struct SSVM_Debug* debug,
    int32_t index);

/** The set whose table holds `script`: the current one (or an unbound current
 *  set), else a retired one; NULL when none does. */
const struct SSVM_Breakpoints*
SSVM_DebugTableOf(
    const struct SSVM_Debug* debug,
    const struct SSVM_Script* script);

/** 1 when `pc` is the first instruction of a source line. */
int
SSVM_DebugIsStatementStart(
    const struct SSVM_Script* script,
    int32_t pc);

/** Arm a step on a halted (or not yet started) state. */
void
SSVM_DebugStep(
    struct SSVM_Debug* debug,
    struct SSVM_State* state,
    enum SSVM_StepMode mode);

/** Clear any step and mark the state to run the instruction it halted at.
 *  Call before SSVM_Execute on a state that returned SSVM_DEBUG_HALTED. */
void
SSVM_DebugResume(
    struct SSVM_Debug* debug,
    struct SSVM_State* state);

/** A state is being released: drop its step from the count. */
void
SSVM_DebugForget(
    struct SSVM_Debug* debug,
    struct SSVM_State* state);

/**
 * The interpreter's question, asked before `next_pc` runs. Returns 1 to halt,
 * having recorded the reason in `state->dbg`. The interpreter only calls this
 * while `state->env->debug` is set.
 */
int
SSVM_DebugCheck(
    struct SSVM_State* state,
    int32_t next_pc);

#endif
