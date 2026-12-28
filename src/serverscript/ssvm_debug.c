#include "mem/torirs_mem.h"
#include "ssvm_debug.h"

#include "ssvm.h"
#include "ssvm_script.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
SSVM_DebugInit(struct SSVM_Debug* debug)
{
    assert(debug);
    memset(debug, 0, sizeof(*debug));
}

static void set_free(struct SSVM_Breakpoints* bps);

void
SSVM_DebugFree(struct SSVM_Debug* debug)
{
    if( !debug )
        return;
    set_free(&debug->breakpoints);
    while( debug->retired_count > 0 )
        SSVM_DebugDropTable(debug, debug->retired_count - 1);
    ToriMem_Free(ToriMem_ServerScripts(), debug->retired);
    debug->retired = NULL;
    debug->retired_capacity = 0;
}

/* ------------------------------------------------------------------ */
/* Breakpoint table                                                    */
/* ------------------------------------------------------------------ */

static void
ensure_capacity(
    struct SSVM_Breakpoints* bps,
    int32_t script_id)
{
    int32_t capacity;

    if( script_id < bps->capacity )
        return;
    capacity = bps->capacity ? bps->capacity : 256;
    while( capacity <= script_id )
        capacity *= 2;
    bps->by_script = (uint16_t**)ToriMem_Realloc(
        ToriMem_ServerScripts(), bps->by_script, (size_t)capacity * sizeof(uint16_t*));
    assert(bps->by_script);
    bps->op_counts = (int32_t*)ToriMem_Realloc(
        ToriMem_ServerScripts(), bps->op_counts, (size_t)capacity * sizeof(int32_t));
    assert(bps->op_counts);
    memset(bps->by_script + bps->capacity, 0,
           (size_t)(capacity - bps->capacity) * sizeof(uint16_t*));
    memset(bps->op_counts + bps->capacity, 0,
           (size_t)(capacity - bps->capacity) * sizeof(int32_t));
    bps->capacity = capacity;
}

static void
clear_script(
    struct SSVM_Breakpoints* bps,
    int32_t script_id)
{
    uint16_t* table;
    int32_t i;

    if( script_id < 0 || script_id >= bps->capacity || !bps->by_script[script_id] )
        return;
    table = bps->by_script[script_id];
    for( i = 0; i < bps->op_counts[script_id]; i++ )
    {
        if( table[i] )
            bps->armed_pcs--;
    }
    ToriMem_Free(ToriMem_ServerScripts(), table);
    bps->by_script[script_id] = NULL;
    bps->op_counts[script_id] = 0;
}

void
SSVM_DebugClearBreakpoints(struct SSVM_Debug* debug)
{
    int32_t i;

    assert(debug);
    for( i = 0; i < debug->breakpoints.capacity; i++ )
        clear_script(&debug->breakpoints, i);
    debug->breakpoints.armed_pcs = 0;
}

/* Every table of the set, and the set itself back to empty and unbound. */
static void
set_free(struct SSVM_Breakpoints* bps)
{
    for( int32_t i = 0; i < bps->capacity; i++ )
        clear_script(bps, i);
    ToriMem_Free(ToriMem_ServerScripts(), bps->by_script);
    ToriMem_Free(ToriMem_ServerScripts(), bps->op_counts);
    memset(bps, 0, sizeof(*bps));
}

static int
set_holds(
    const struct SSVM_Breakpoints* bps,
    const struct SSVM_Script* script)
{
    return bps->base && script >= bps->base && script < bps->base + bps->base_count;
}

int
SSVM_DebugBindTable(
    struct SSVM_Debug* debug,
    const struct SSVM_Script* base,
    int32_t count,
    uint32_t generation,
    int keep_previous)
{
    int kept = 0;

    assert(debug);
    assert(base);
    assert(count >= 0);
    if( keep_previous && debug->breakpoints.base && debug->breakpoints.base != base )
    {
        if( debug->retired_count == debug->retired_capacity )
        {
            int32_t capacity = debug->retired_capacity ? debug->retired_capacity * 2 : 8;

            debug->retired = (struct SSVM_Breakpoints*)ToriMem_Realloc(ToriMem_ServerScripts(), debug->retired,
                                                               (size_t)capacity * sizeof(*debug->retired));
            assert(debug->retired);
            memset(debug->retired + debug->retired_capacity, 0,
                   (size_t)(capacity - debug->retired_capacity) * sizeof(*debug->retired));
            debug->retired_capacity = capacity;
        }
        debug->retired[debug->retired_count++] = debug->breakpoints;
        debug->retired_armed_pcs += debug->breakpoints.armed_pcs;
        memset(&debug->breakpoints, 0, sizeof(debug->breakpoints));
        kept = 1;
    }
    else
    {
        set_free(&debug->breakpoints);
    }
    debug->breakpoints.base = base;
    debug->breakpoints.base_count = count;
    debug->breakpoints.generation = generation;
    return kept;
}

void
SSVM_DebugDropTable(
    struct SSVM_Debug* debug,
    int32_t index)
{
    assert(debug);
    assert(index >= 0);
    assert(index < debug->retired_count);
    debug->retired_armed_pcs -= debug->retired[index].armed_pcs;
    assert(debug->retired_armed_pcs >= 0);
    set_free(&debug->retired[index]);
    memmove(&debug->retired[index], &debug->retired[index + 1],
            (size_t)(debug->retired_count - index - 1) * sizeof(debug->retired[0]));
    debug->retired_count--;
    memset(&debug->retired[debug->retired_count], 0, sizeof(debug->retired[0]));
}

const struct SSVM_Breakpoints*
SSVM_DebugTableOf(
    const struct SSVM_Debug* debug,
    const struct SSVM_Script* script)
{
    assert(debug);
    assert(script);
    if( !debug->breakpoints.base || set_holds(&debug->breakpoints, script) )
        return &debug->breakpoints;
    for( int32_t i = 0; i < debug->retired_count; i++ )
        if( set_holds(&debug->retired[i], script) )
            return &debug->retired[i];
    return NULL;
}

/** The smallest line >= `line` that has a row in the line table, or 0. */
static int32_t
landing_line(
    const struct SSVM_Script* script,
    int32_t line)
{
    int32_t best = 0;
    int i;

    for( i = 0; i < script->line_count; i++ )
    {
        int32_t candidate = script->line_numbers[i];

        if( candidate >= line && (best == 0 || candidate < best) )
            best = candidate;
    }
    return best;
}

int
SSVM_DebugSetLineBreakpoints(
    struct SSVM_Debug* debug,
    const struct SSVM_Script* script,
    const int32_t* lines,
    const uint16_t* ids,
    int count,
    int32_t* out_lines)
{
    struct SSVM_Breakpoints* bps;
    uint16_t* table = NULL;
    int landed = 0;
    int i;

    assert(debug);
    assert(script);
    assert(script->id >= 0);
    bps = &debug->breakpoints;
    /* Only the current table is armed by the host; a retired one keeps the
     * set it had. */
    assert(!bps->base || set_holds(bps, script));

    clear_script(bps, script->id);
    if( count == 0 )
        return 0;
    assert(lines);
    assert(ids);
    assert(out_lines);

    ensure_capacity(bps, script->id);
    for( i = 0; i < count; i++ )
    {
        int32_t line = landing_line(script, lines[i]);
        int row;

        assert(ids[i] != 0);
        out_lines[i] = line;
        if( line == 0 )
            continue;
        if( !table )
        {
            table = (uint16_t*)ToriMem_Calloc(ToriMem_ServerScripts(), (size_t)script->op_count, sizeof(uint16_t));
            assert(table);
        }
        for( row = 0; row < script->line_count; row++ )
        {
            int32_t pc = script->line_pcs[row];

            if( script->line_numbers[row] != line || pc < 0 || pc >= script->op_count )
                continue;
            if( !table[pc] )
                bps->armed_pcs++;
            table[pc] = ids[i];
        }
        landed++;
    }
    if( table )
    {
        bps->by_script[script->id] = table;
        bps->op_counts[script->id] = script->op_count;
    }
    return landed;
}

int
SSVM_DebugIsStatementStart(
    const struct SSVM_Script* script,
    int32_t pc)
{
    int lo = 0;
    int hi;

    assert(script);
    hi = (int)script->line_count - 1;
    /* line_pcs is ascending: the compiler appends a row as emission moves to a
     * new line, and emission only moves forward. */
    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;

        if( script->line_pcs[mid] == pc )
            return 1;
        if( script->line_pcs[mid] < pc )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Stepping                                                            */
/* ------------------------------------------------------------------ */

void
SSVM_DebugStep(
    struct SSVM_Debug* debug,
    struct SSVM_State* state,
    enum SSVM_StepMode mode)
{
    assert(debug);
    assert(state);
    assert(mode != SSVM_STEP_NONE);

    if( state->dbg.step == SSVM_STEP_NONE )
        debug->steppers++;
    state->dbg.step = (uint8_t)mode;
    state->dbg.step_fp = state->fp;
    state->dbg.step_script = state->script;
    state->dbg.step_line =
        state->script ? SSVM_ScriptLineNumber(state->script, state->pc < 0 ? 0 : state->pc + 1) : 0;
}

static void
clear_step(
    struct SSVM_Debug* debug,
    struct SSVM_State* state)
{
    if( state->dbg.step == SSVM_STEP_NONE )
        return;
    state->dbg.step = SSVM_STEP_NONE;
    debug->steppers--;
    assert(debug->steppers >= 0);
}

void
SSVM_DebugResume(
    struct SSVM_Debug* debug,
    struct SSVM_State* state)
{
    assert(debug);
    assert(state);
    clear_step(debug, state);
    state->dbg.resuming = 1;
    state->dbg.halt_reason = SSVM_HALT_NONE;
    state->dbg.breakpoint = 0;
}

void
SSVM_DebugForget(
    struct SSVM_Debug* debug,
    struct SSVM_State* state)
{
    assert(debug);
    assert(state);
    clear_step(debug, state);
}

static int
step_reached(
    const struct SSVM_State* state,
    int32_t next_pc)
{
    int32_t line;

    switch( state->dbg.step )
    {
    case SSVM_STEP_ENTRY:
        return 1;
    case SSVM_STEP_OUT:
        return state->fp < state->dbg.step_fp;
    case SSVM_STEP_IN:
    case SSVM_STEP_OVER:
        if( state->fp < state->dbg.step_fp )
            return 1;
        if( state->fp > state->dbg.step_fp )
            return state->dbg.step == SSVM_STEP_IN;
        /* Same depth: a `jump` replaced the script (same fp, new body), or the
         * line moved on. */
        if( state->script != state->dbg.step_script )
            return 1;
        line = SSVM_ScriptLineNumber(state->script, next_pc);
        return line != state->dbg.step_line;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* The interpreter's question                                          */
/* ------------------------------------------------------------------ */

int
SSVM_DebugCheck(
    struct SSVM_State* state,
    int32_t next_pc)
{
    struct SSVM_Debug* debug;
    const struct SSVM_Script* script;
    const struct SSVM_Breakpoints* bps;
    uint16_t breakpoint = 0;
    int statement;

    assert(state);
    debug = state->env->debug;
    assert(debug);

    /* Kept whether or not anything is armed, so a break set while a script
     * runs still knows that script has started. */
    state->dbg.at_start = !state->dbg.started;
    state->dbg.started = 1;

    if( debug->breakpoints.armed_pcs == 0 && debug->retired_armed_pcs == 0 && debug->steppers == 0 &&
        !debug->host_armed )
        return 0;
    if( state->dbg.run_only )
        return 0;
    script = state->script;
    if( !script || next_pc < 0 || next_pc >= script->op_count )
        return 0;
    if( state->dbg.resuming )
    {
        state->dbg.resuming = 0;
        return 0;
    }

    /* The set of the table this frame runs, never another's: the same id in
     * another table is another body. */
    bps = SSVM_DebugTableOf(debug, script);
    if( bps && script->id >= 0 && script->id < bps->capacity && bps->by_script[script->id] &&
        next_pc < bps->op_counts[script->id] )
        breakpoint = bps->by_script[script->id][next_pc];

    if( state->dbg.unhaltable )
    {
        if( breakpoint )
        {
            debug->unhaltable_hits++;
            debug->last_unhaltable_breakpoint = breakpoint;
        }
        return 0;
    }

    if( breakpoint && debug->host_accept_breakpoint &&
        !debug->host_accept_breakpoint(state, breakpoint, debug->host_user) )
        breakpoint = 0;
    if( breakpoint )
    {
        clear_step(debug, state);
        state->dbg.halt_reason = SSVM_HALT_BREAKPOINT;
        state->dbg.breakpoint = breakpoint;
        return 1;
    }

    statement = SSVM_DebugIsStatementStart(script, next_pc);
    if( !statement )
        return 0;

    if( state->dbg.step != SSVM_STEP_NONE && step_reached(state, next_pc) )
    {
        state->dbg.halt_reason =
            state->dbg.step == SSVM_STEP_ENTRY ? SSVM_HALT_ENTRY : SSVM_HALT_STEP;
        clear_step(debug, state);
        state->dbg.breakpoint = 0;
        return 1;
    }

    if( debug->host_armed && debug->host_should_halt &&
        debug->host_should_halt(state, debug->host_user) )
    {
        clear_step(debug, state);
        state->dbg.halt_reason = SSVM_HALT_HOST;
        state->dbg.breakpoint = 0;
        return 1;
    }
    return 0;
}

int
SSVM_DebugOnError(struct SSVM_State* state)
{
    struct SSVM_Debug* debug;

    assert(state);
    debug = state->env->debug;
    assert(debug);
    if( !debug->break_on_error )
        return 0;
    if( state->dbg.run_only )
        return 0;
    if( state->dbg.unhaltable )
    {
        debug->unhaltable_errors++;
        return 0;
    }
    state->execution = SSVM_DEBUG_HALTED;
    state->dbg.halt_reason = SSVM_HALT_ERROR;
    state->dbg.breakpoint = 0;
    state->dbg.error_pending = 1;
    return 1;
}
