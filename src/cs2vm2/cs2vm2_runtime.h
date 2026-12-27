#ifndef CS2VM2_RUNTIME_H
#define CS2VM2_RUNTIME_H

/*
 * WHAT THE VMS OF ONE CLIENT SHARE, and nothing that two clients do: who the
 * client says it is, who watches its scripts, its random numbers, the blocks
 * its VMs and call frames are recycled through, and which scripts' addresses
 * are remembered.
 *
 * The client's script host owns one (RS_CS2Host.vms) and every VM it acquires
 * runs on it. The interpreter has no other mutable state, so two clients, each
 * with its own, may run scripts on two threads at once.
 */

#include "cs2vm2_random.h"

#include <stdbool.h>
#include <stdint.h>

struct CS2VM2;
struct CS2VM2_Frame;
struct CS2VM2_Script;
struct CS2VM2_Thread;

/* A call frame is recycled up to one full stack's worth (CS2VM_MAX_FRAMES):
 * that covers the deepest recursion the cache has, script 2621 sorting the
 * standard spellbook, about 70. */
#define CS2VM2_FRAME_POOL_MAX 128
/* A VM is recycled up to this many: one runs, another starts inside a plugin's
 * callback, and a few more in a test. */
#define CS2VM2_POOL_MAX 16

/*
 * Script hooks: RuneLite's ScriptPreFired / ScriptPostFired, for the script ids
 * someone WATCHES, and free for an id nobody watches: entry, gosub and return
 * test one count and, only when it is non-zero, one byte.
 *
 *   PRE   a top-level script, before its first opcode (its arguments are in
 *         its locals; `invoked` 0), or a gosub callee once it is pushed and
 *         BEFORE its arguments leave the caller's stacks (`invoked` 1: the
 *         arguments are the top of the int/string stacks, the last one on
 *         top -- where RuneLite's getIntStack() finds them).
 *   POST  the watched script's RETURN, after its frame is popped: the values
 *         it returned are the top of the stacks (above the bases its frame
 *         recorded at PRE).
 *
 * The hook runs synchronously inside the VM: it may read and write those
 * stack slots / locals and nothing else of the thread. A script that is
 * abandoned or errors never posts. Ids are 0..CS2VM2_SCRIPT_WATCH_MAX-1.
 */
#define CS2VM2_SCRIPT_WATCH_MAX 65536
enum CS2VM2_ScriptHookPhase
{
    CS2VM2_SCRIPT_HOOK_PRE = 0,
    CS2VM2_SCRIPT_HOOK_POST = 1,
};
/* `int_count` / `string_count`: how many values the event exposes -- the
 * script's declared arguments at PRE (in its locals when not `invoked`, on
 * top of the stacks when it is), the values above its bases at POST. */
typedef void (*CS2VM2_ScriptHook_Fn)(
    void* user,
    struct CS2VM2_Thread* thread,
    int script_id,
    enum CS2VM2_ScriptHookPhase phase,
    int invoked,
    int int_count,
    int string_count);

/**
 * One executed instruction, for comparing this VM against another.
 *
 * The stderr trace (trace_mode) is for reading; this is for diffing. The fields
 * are the ones the official client's interpreter can also be made to report
 * (Deobfuscator/instr/src/CS2Trace.java) and the ones tools/cs2_parity's
 * artifact schema already names, so a record here lines up with a record there
 * without either side being reinterpreted.
 *
 * State is sampled *after* the instruction runs, which is what makes a
 * divergence point at the instruction that caused it rather than the one after.
 */
struct CS2VM2_TraceRecord
{
    int script_id;
    int pc;
    int opcode;
    int operand;
    int ints_top;
    int strs_top;
    int top_int;
};

struct CS2VM2_Runtime
{
    /* What CLIENTTYPE and ON_MOBILE push. */
    int client_type;
    int on_mobile;

    /* RANDOM, RANDOMINC and an ARRAY_RANDOMISE that names no seed. */
    struct CS2VM2_Random random;

    /* Moves when a script some gosub remembers is freed (cs2vm2_callee.h). */
    uint32_t script_epoch;

    CS2VM2_ScriptHook_Fn script_hook;
    void* script_hook_user;
    /* How many ids are watched, and how often each: made by the first watch,
     * freed with the last, NULL exactly when the count is 0. */
    int watch_count;
    uint8_t* watch;

    /* Every acquired VM, the newest first. */
    struct CS2VM2* live;

    struct CS2VM2* vm_pool[CS2VM2_POOL_MAX];
    int vm_pool_count;
    struct CS2VM2_Frame* frame_pool[CS2VM2_FRAME_POOL_MAX];
    int frame_pool_count;

    /* The stderr trace: 0 off, 1 the ops that pick a component, 2 all. */
    int trace_mode;
    struct CS2VM2_TraceRecord* trace_capture;
    int trace_capacity;
    int trace_count;
};

/** A desktop enhanced client's (client type 10, not mobile), random seed 0,
 *  nothing watched or traced. */
struct CS2VM2_Runtime*
CS2VM2_RuntimeNew(void);

/** With the VMs and frames parked in it. None may still be acquired. */
void
CS2VM2_RuntimeFree(struct CS2VM2_Runtime* rt);

/** Watch / unwatch one id. False for an id out of range. Counted per id: two
 *  watches need two unwatches. */
bool
CS2VM2_ScriptWatch(
    struct CS2VM2_Runtime* rt,
    int script_id,
    bool on);

/** Record the next `capacity` instructions into `out`, whatever trace_mode is. */
void
CS2VM2_TraceCaptureBegin(
    struct CS2VM2_Runtime* rt,
    struct CS2VM2_TraceRecord* out,
    int capacity);

/** How many records were written; capture stops. */
int
CS2VM2_TraceCaptureEnd(struct CS2VM2_Runtime* rt);

/*
 * SCRIPTS IN USE, for a cache that evicts them (the provider's LRU): writes
 * `stamp` into the script of every frame on the call stack of every VM between
 * CS2VM2_Acquire and CS2VM2_Release -- a running script, or a caller waiting
 * for its callee. Asked only when something is about to be evicted, so the call
 * path pays nothing for it.
 */
void
CS2VM2_ScriptsInUseMark(
    struct CS2VM2_Runtime const* rt,
    uint32_t stamp);

/** Free `script` though a gosub may remember it: everything `rt`'s scripts
 *  remember is asked for again. `rt` is NULL when no VM is left that could run
 *  them. */
void
CS2VM2_ScriptRetire(
    struct CS2VM2_Runtime* rt,
    struct CS2VM2_Script* script);

#endif
