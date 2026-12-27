#ifndef CS2_SCRIPT_H
#define CS2_SCRIPT_H

#include "cs2vm2_dialect.h"

struct CS2VM2_Jit;

#include <stdbool.h>
#include <stdint.h>

#define CS2VM2_SCRIPT_STACK_MAX 2048
#define CS2VM2_SCRIPT_STRING_POOL 262144

struct CS2VM2_ScriptSwitchCase
{
    int key;
    int target_pc;
};

/*
 * Switch tables are heap arrays, matching RSCache_CS2_Script — they were
 * `[32]` tables of `[256]` cases and real scripts exceed both
 * (`[proc,skill_guide_build]` carries 73 tables; four scripts in an OSRS dump
 * carry a table of more than 256 cases). The fixed form also put 64 KB of
 * mostly-unused cases inside every decoded script.
 */
struct CS2VM2_ScriptSwitch
{
    int case_count;
    struct CS2VM2_ScriptSwitchCase* cases;
};

/* A wire id the script's dialect does not define, and the pc that held it:
 * the opcode there is UNDEFINED_WIRE_ID (CS2VM2_ScriptResolveDialect). */
struct CS2VM2_UndefinedWire
{
    int pc;
    uint16_t wire;
};

/** Decoded clientscript bytecode (RuneStar Script.kt). */
struct CS2VM2_Script
{
    int script_id;
    /* The one allocation every array below lies in, up to prepared_ops, for a
     * script decoded from the cache (engine/cs2_script_decode.h): freed whole.
     * string_operands then point at their constants' text. NULL for a script
     * whose arrays are allocations of their own (built in memory, a copy). */
    void* block;
    /* The era this script's bytes came from (cs2vm2_dialect.h). Its opcodes
     * were translated from that era's wire ids to canonical instructions when
     * it was loaded; the dialect stays so a print can name the wire id. NULL
     * is the native one, CS2VM2_DIALECT_OSRS -- a script built in memory (a
     * test, the server's compiler) is written in canonical instructions. */
    struct CS2VM2_Dialect const* dialect;
    char* signature;
    int local_int_count;
    int local_string_count;
    int local_long_count;
    int int_argument_count;
    int string_argument_count;
    int long_argument_count;
    int int_stack_depth;
    int str_stack_depth;
    int op_count;
    /* Canonical instructions (enum CS2_Op), each below CS2_OP_PLAIN_COUNT. */
    uint16_t* opcodes;
    /* The wire id behind each pc whose opcode is UNDEFINED_WIRE_ID, in pc
     * order (CS2VM2_ScriptResolveDialect); NULL and 0 for a script with none. */
    struct CS2VM2_UndefinedWire* undefined_wires;
    int undefined_wire_count;
    int* int_operands;
    /* PUSH_CONSTANT_LONG's operand, a full int64 (rscache long_operands); NULL
     * for a script that has none. */
    int64_t* long_operands;
    /* PUSH_CONSTANT_STRING's operand as decoded text, NULL where an op has
     * none: the script's own copy, what the jit fingerprints and serializes,
     * what a debug dump prints, and what a script built in memory (a test) is
     * given. */
    char** string_operands;
    /* The same constants as the strings the VM pushes (cs2vm2_str.h), made
     * from string_operands by CS2VM2_ScriptEnsureConstants and owned by the
     * script. NULL until then. */
    struct CS2VM2_Str** string_constants;
    int switch_table_count;
    struct CS2VM2_ScriptSwitch* switch_tables;
    /* The load-time jit's overlay (cs2vm2_jit.h), NULL when none was built
     * or attached. Built or attached only while no frame references the
     * script; freed by CS2VM2_ScriptFree. */
    struct CS2VM2_Jit* jit;
    /* What the interpreter's loop switches on, one enum CS2_Op per pc and
     * END_OF_SCRIPT at op_count: the jit overlay's array while one is
     * attached, prepared_ops otherwise. prepared_ops is the script's own,
     * made by CS2VM2_ScriptPrepare (CS2VM2_ScriptBuildRunOps): opcodes, with
     * RUN_HANDLER where a FAST case cannot be trusted. The loop never looks
     * an instruction up to decide how to run it. */
    uint16_t* prepared_ops;
    uint16_t const* run_ops;
    /* Remembered gosub callees (cs2vm2_callee.h): per pc, the script the
     * gosub there pushed last, good while callees_epoch is the process's
     * script epoch. NULL for a script with no GOSUB_WITH_PARAMS. Made by
     * CS2VM2_ScriptPrepare, freed by CS2VM2_ScriptFree. */
    struct CS2VM2_Script** callees;
    uint32_t callees_epoch;
    /* The last CS2VM2_ScriptsInUseMark stamp that found this script on a live
     * VM's call stack: a provider's LRU never evicts it while that holds. */
    uint32_t in_use_stamp;
};

void
CS2VM2_ScriptInit(struct CS2VM2_Script* script);

/** Allocate `count` switch tables (all empty). False on allocation failure. */
bool
CS2VM2_ScriptAllocSwitches(
    struct CS2VM2_Script* script,
    int count);

/** Allocate one table's cases. False on allocation failure. */
bool
CS2VM2_ScriptAllocSwitchCases(
    struct CS2VM2_Script* script,
    int table_index,
    int case_count);

void
CS2VM2_ScriptFree(struct CS2VM2_Script* script); /* frees the arrays from ToriMem_Script(); the struct is the caller's */

bool
CS2VM2_ScriptCopy(
    const struct CS2VM2_Script* src,
    struct CS2VM2_Script* dst);

/*
 * Make `script`'s string_constants from its string_operands, once; a no-op
 * when they exist or the script has no string operands. CS2VM2_ScriptPrepare
 * and the jit's build and attach call it.
 */
void
CS2VM2_ScriptEnsureConstants(struct CS2VM2_Script* script);

/*
 * Everything a run assumes of a script, done once when it is loaded: its
 * string constants (a constant row for every pc, NULL where an op has none)
 * and the array the loop runs (prepared_ops, and run_ops while no jit overlay
 * is attached). Every loader and CS2VM2_ScriptCopy call it after the opcodes
 * are final (the dialect's translation, CS2VM2_ScriptResolveDialect); whoever
 * builds a script by hand calls it before the script first runs, and again
 * after changing an opcode.
 * CS2VM2_PushCallScript asserts it was done and checks nothing itself.
 */
void
CS2VM2_ScriptPrepare(struct CS2VM2_Script* script);

/*
 * SCRIPTS IN USE, for a cache that evicts them (the provider's LRU).
 *
 * Every VM between CS2VM2_Acquire and CS2VM2_Release is on one process-wide
 * list; this walks each one's threads and writes `stamp` into the script of
 * every frame on a call stack (frames [0, frame_sp)): a running script, a
 * caller waiting for its callee to return, a thread parked on a host request.
 * Asked only when something is about to be evicted, so the call path pays
 * nothing for it. A VM a test made with CS2VM2_Init is not on the list; its
 * scripts are the test's own.
 */
struct CS2VM2;
void
CS2VM2_ScriptsInUseMark(uint32_t stamp);

/* The live-VM list CS2VM2_ScriptsInUseMark walks: CS2VM2_Acquire links a VM,
 * CS2VM2_Release unlinks it. */
void
CS2VM2_LiveLink(struct CS2VM2* vm);
void
CS2VM2_LiveUnlink(struct CS2VM2* vm);

#endif
