#ifndef CS2VM2_PROFILING_H
#define CS2VM2_PROFILING_H

/*
 * CS2VM2 PROFILING -- every measurement the CS2 interpreter and its host
 * boundary take, behind ONE compile-time switch.
 *
 * WHAT IT IS. The per-entry-script profile and opcode histogram of
 * TORIRS_CS2_PROFILE=1 (telemetry's cs2_profile source): wall time, calls,
 * and the UI damage each entry script caused (components created, dirty
 * marks, topology bumps, counted by the UI tree through the CS2VM2_ProfNote*
 * hooks below). cs2vm2.c and uitree.c call the functions below at the points
 * they measure.
 *
 * WHAT IT REPLACES. The per-instruction opcode histogram tested
 * `g_cs2_profile_on` on every instruction in every build, and the UI tree's
 * damage counters were bumped in every build for a profile nobody had on.
 * (The VM's counters and stages in TORIRS_PERF's report -- cs2_scripts,
 * cs2_host_op, cs2_script... -- went with TORIRS_PERF on 2026-12-03.)
 *
 * THE SWITCH. `CS2VM2_PROFILING` (make: `CS2VM2_PROFILING=1`, which adds
 * -DCS2VM2_PROFILING=1 to every unit, its own object-directory suffix
 * `_prof`). Unset -- the default -- every function here is an empty
 * `static inline`: no test, no counter, no load. Set, the profile runs while
 * TORIRS_CS2_PROFILE is set. A build without it says "not compiled in" once
 * on stderr when TORIRS_CS2_PROFILE is set, instead of printing nothing.
 */

#include <stdint.h>

#ifndef CS2VM2_PROFILING
#define CS2VM2_PROFILING 0
#endif

/* The one-line notice a build without profiling prints where a number was
 * asked for. */
#define CS2VM2_PROFILING_NOT_COMPILED_IN "not compiled in (build with CS2VM2_PROFILING=1)"

#if CS2VM2_PROFILING

/* ---- the UI tree's damage, bracketed per entry script ---- */

/* Components created (UITree_CcCreate), reached dirty marks (the ones that
 * bump `dirty_gen`) and topology bumps (link, unlink, allocate, hide -- they
 * do not go through UITree_MarkNodeDirty), and the uitree.c line of the
 * newest topology bump. Monotonic; the profile brackets each entry script
 * with two reads. */
extern uint64_t g_cs2vm2_prof_cc_creates;
extern uint64_t g_cs2vm2_prof_dirty_marks;
extern uint64_t g_cs2vm2_prof_dirty_topo;
extern int g_cs2vm2_prof_dirty_topo_line;

static inline void
CS2VM2_ProfNoteCcCreate(void)
{
    g_cs2vm2_prof_cc_creates++;
}

static inline void
CS2VM2_ProfNoteDirtyMark(void)
{
    g_cs2vm2_prof_dirty_marks++;
}

static inline void
CS2VM2_ProfNoteDirtyTopo(int line)
{
    g_cs2vm2_prof_dirty_topo++;
    g_cs2vm2_prof_dirty_topo_line = line;
}

/* ---- TORIRS_CS2_PROFILE: the per-entry-script profile ---- */

struct CS2VM2_ProfEntry
{
    void* row;
    uint64_t begin_ns;
    uint64_t begin_creates;
    uint64_t begin_marks;
    uint64_t begin_topo;
};

/* > 0 while TORIRS_CS2_PROFILE is on (read once, then cached). */
extern int g_cs2vm2_prof_script_profile;

/* Read TORIRS_CS2_PROFILE (once). True when the profile is on. */
int
CS2VM2_ProfScriptProfileOn(void);

/* True when every instruction must reach its handler to be counted (the
 * opcode histogram). Read once per handler instruction. */
static inline int
CS2VM2_ProfObserved(void)
{
    return g_cs2vm2_prof_script_profile > 0;
}

/* Count one handler instruction in the opcode histogram. */
void
CS2VM2_ProfOpcodeSlow(int opcode);
static inline void
CS2VM2_ProfOpcode(int opcode)
{
    if( g_cs2vm2_prof_script_profile > 0 )
        CS2VM2_ProfOpcodeSlow(opcode);
}

void
CS2VM2_ProfEntryBegin(
    struct CS2VM2_ProfEntry* entry,
    int script_id);
void
CS2VM2_ProfEntryEnd(struct CS2VM2_ProfEntry* entry);

/* Once per process, at VM init: nothing to say when profiling is in. */
static inline void
CS2VM2_ProfNotice(void)
{
}

#else /* !CS2VM2_PROFILING: every function is empty. */

struct CS2VM2_ProfEntry
{
    int unused;
};

static inline void
CS2VM2_ProfNoteCcCreate(void)
{
}
static inline void
CS2VM2_ProfNoteDirtyMark(void)
{
}
static inline void
CS2VM2_ProfNoteDirtyTopo(int line)
{
    (void)line;
}
static inline int
CS2VM2_ProfScriptProfileOn(void)
{
    return 0;
}
static inline int
CS2VM2_ProfObserved(void)
{
    return 0;
}
static inline void
CS2VM2_ProfOpcode(int opcode)
{
    (void)opcode;
}
static inline void
CS2VM2_ProfEntryBegin(
    struct CS2VM2_ProfEntry* entry,
    int script_id)
{
    (void)entry;
    (void)script_id;
}
static inline void
CS2VM2_ProfEntryEnd(struct CS2VM2_ProfEntry* entry)
{
    (void)entry;
}

/* Once per process, at VM init: TORIRS_CS2_PROFILE asks for a profile this
 * build cannot take, so say so once rather than print nothing. Not on any
 * instruction's or request's path. */
void
CS2VM2_ProfNotice(void);

#endif /* CS2VM2_PROFILING */

#endif /* CS2VM2_PROFILING_H */
