/*
 * Symbolic names for int constants.
 *
 * Ported from RuneStar/cs2 `Resources.kt` and `cg/Ints.kt`. A CS2 int is only
 * a number in the bytecode; whether it prints as `995`, `coins_995`,
 * `^iftype_rectangle` or `0_50_50_1_2` depends on the prototype the type solver
 * settled on, and — for the id-keyed types — on a name table.
 *
 * The tables are *not* in the cache. Jagex ships numeric ids; the names are
 * community-recovered and live in the tab-separated files RuneStar publishes
 * (`obj-names.tsv`, `script-names.tsv`, …). They are therefore optional and
 * loaded from a directory at run time rather than vendored: without them a
 * decompile is still correct, just less readable (`obj_995` instead of
 * `coins_995`).
 *
 * Two tables are load-bearing rather than cosmetic:
 *
 *  - `param-types.tsv` decides whether an `*_param` command pushes an int or a
 *    string. A cache's own param config answers the same question, which is
 *    what the tool prefers; the file is the fallback for a cache without one.
 *  - Four types (`boolean`, `stat`, `maparea`, `fontmetrics`) have no numeric
 *    fallback spelling at all in the language, so an id missing from those
 *    tables makes the script unprintable. That is upstream's behaviour and is
 *    reported rather than papered over.
 */
#ifndef RSCACHE_CS2_NAMES_H
#define RSCACHE_CS2_NAMES_H

#include "cs2_support.h"
#include "cs2_types.h"

#include <stdbool.h>

enum RSCache_CS2_NameTable
{
    RSCACHE_CS2_NAMES_BOOLEAN = 0,
    RSCACHE_CS2_NAMES_FONTMETRICS,
    RSCACHE_CS2_NAMES_GRAPHIC,
    RSCACHE_CS2_NAMES_INTERFACE,
    RSCACHE_CS2_NAMES_INV,
    RSCACHE_CS2_NAMES_LOC,
    RSCACHE_CS2_NAMES_MAPAREA,
    RSCACHE_CS2_NAMES_MODEL,
    RSCACHE_CS2_NAMES_NPC,
    RSCACHE_CS2_NAMES_OBJ,
    RSCACHE_CS2_NAMES_PARAM,
    RSCACHE_CS2_NAMES_SEQ,
    RSCACHE_CS2_NAMES_STAT,
    RSCACHE_CS2_NAMES_STRUCT,
    RSCACHE_CS2_NAMES_SYNTH,
    RSCACHE_CS2_NAMES_CHATFILTER,
    RSCACHE_CS2_NAMES_CHATTYPE,
    RSCACHE_CS2_NAMES_CLIENTTYPE,
    RSCACHE_CS2_NAMES_IFTYPE,
    RSCACHE_CS2_NAMES_KEY,
    RSCACHE_CS2_NAMES_SETPOSH,
    RSCACHE_CS2_NAMES_SETPOSV,
    RSCACHE_CS2_NAMES_SETSIZE,
    RSCACHE_CS2_NAMES_SETTEXTALIGNH,
    RSCACHE_CS2_NAMES_SETTEXTALIGNV,
    RSCACHE_CS2_NAMES_WINDOWMODE,

    /* Global variables, spelled `%name` (and bare in a vartransmit trigger
     * list) instead of `%varbit542`. One namespace across the four: a name
     * resolves to whichever table holds it. A varc is int or string by how the
     * cache's scripts use it, not by its config, so the two kinds are separate
     * tables and whoever seeds them says which. */
    RSCACHE_CS2_NAMES_VARP,
    RSCACHE_CS2_NAMES_VARBIT,
    RSCACHE_CS2_NAMES_VARCINT,
    RSCACHE_CS2_NAMES_VARCSTRING,
    /* The long-stack accesses of the same ids: a varc the scripts read with
     * opcode 51/52, a varp with 64/65. Checked before the int tables, because
     * a `varp_` spelling would otherwise compile as an int
     * read. Seeded by RSCache_CS2_NamesSeedLongVars. */
    RSCACHE_CS2_NAMES_VARCLONG,
    RSCACHE_CS2_NAMES_VARPLONG,

    RSCACHE_CS2_NAMES_TABLE_COUNT,
};

struct RSCache_CS2_Names
{
    struct RSCache_CS2_Arena arena;
    struct RSCache_CS2_IntMap tables[RSCACHE_CS2_NAMES_TABLE_COUNT];
    /** script id -> `[trigger,name]` string. */
    struct RSCache_CS2_IntMap script_names;
    /** param id -> enum RSCache_CS2_Type, stored offset by one so 0 means absent. */
    struct RSCache_CS2_IntMap param_types;
    /**
     * script id -> the trigger its header must carry (`proc` or `clientscript`),
     * decided outside the script itself: by how the rest of the cache calls it
     * (RSCache_CS2_ScanCallTriggers) or by a settings file
     * (RSCache_CS2_NamesLoadDecompileSettings). Consulted before a script's own
     * name, which keeps its subject and loses its trigger to this.
     */
    struct RSCache_CS2_IntMap script_triggers;
    /**
     * name -> id, per table, built on first reverse lookup and rebuilt when the
     * table has changed since (`generation`). A linear scan cost a compile of the
     * named-global tree about a billion string compares.
     */
    struct RSCache_CS2_IntMap reverse[RSCACHE_CS2_NAMES_TABLE_COUNT];
    unsigned reverse_generation[RSCACHE_CS2_NAMES_TABLE_COUNT];
    unsigned generation;
};

void
RSCache_CS2_NamesInit(struct RSCache_CS2_Names* names);

void
RSCache_CS2_NamesFree(struct RSCache_CS2_Names* names);

/**
 * Load every `*-names.tsv`, `script-names.tsv` and `param-types.tsv` found in
 * `directory`. Missing files are not an error — each table is independent.
 *
 * Returns the number of files read, or -1 if the directory cannot be opened.
 */
int
RSCache_CS2_NamesLoadDirectory(struct RSCache_CS2_Names* names, const char* directory);

const char*
RSCache_CS2_NamesLookup(
    const struct RSCache_CS2_Names* names,
    enum RSCache_CS2_NameTable table,
    int id);

/**
 * Name -> id, the reverse direction the compiler needs.
 *
 * Returns false when the name is absent. Several tables are deliberately
 * non-unique (two objs may share a name), which is why the decompiler always
 * appends the id for those — the reverse lookup is only consulted for the
 * tables where a name identifies one record.
 */
bool
RSCache_CS2_NamesLookupId(
    const struct RSCache_CS2_Names* names,
    enum RSCache_CS2_NameTable table,
    const char* name,
    int* out_id);

/**
 * Every RSCache_CS2_NamesLookupId answer is handed to `observer` while one is
 * set (NULL: none), found or not: a packer that reuses a compiled script while
 * a name table moved notes which names the compile asked for
 * (tools/cachepack, cp_revconfig.c).
 */
void
RSCache_CS2_NamesObserveLookups(
    void (*observer)(void* user, int table, const char* name, bool found, int id),
    void* user);

/**
 * Script name -> script id, under a required trigger.
 *
 * The trigger is not optional. A bare name identifies a script only *within* a
 * trigger — `1v1arena_hud_toggle` is clientscript 2716 and proc 2717, and there
 * are hundreds of such pairs. Resolving without it compiles `~name` to whichever
 * happened to be found first, which produces valid bytecode that calls the wrong
 * script. Pass RSCACHE_CS2_TRIGGER_NONE only when the caller genuinely does not
 * care which.
 *
 * A fully bracketed name (`[proc,min]`) matches exactly and ignores the hint.
 *
 * Where no script carries the name under `required` but exactly one carries it
 * at all, that one is the answer. A trigger is a fact about the name table and
 * not about the bytecode — `gosub_with_params` takes an id, and a script record
 * has no trigger field — so a gosub to a script the table calls a clientscript
 * is well-formed. The ambiguity the paragraph above guards against needs two
 * candidates to exist; with one there is nothing to choose wrongly, and with
 * several this still refuses.
 */
bool
RSCache_CS2_NamesScriptId(
    const struct RSCache_CS2_Names* names,
    const char* name,
    enum RSCache_CS2_Trigger required,
    int* out_id);

/** The cache name string for a script, e.g. `[proc,min]`, or NULL. */
const char*
RSCache_CS2_NamesScript(const struct RSCache_CS2_Names* names, int script_id);

/** RSCACHE_CS2_TYPE_NONE when the param is unknown. */
enum RSCache_CS2_Type
RSCache_CS2_NamesParamType(const struct RSCache_CS2_Names* names, int param_id);

/** Record a param's type from a source other than the TSV — a cache, say. */
void
RSCache_CS2_NamesSetParamType(
    struct RSCache_CS2_Names* names,
    int param_id,
    enum RSCache_CS2_Type type);

/**
 * Record a script's `[trigger,name]` from a source other than the TSV.
 *
 * A source tree of decompiled `.cs2` already states this about itself — every
 * file opens with the header — so a caller holding one can answer `~name`
 * without RuneStar's corpus. Replaces whatever the id held, so the caller
 * decides which source wins by ordering.
 */
void
RSCache_CS2_NamesSetScript(
    struct RSCache_CS2_Names* names,
    int script_id,
    const char* name);

/** Name record `id` in `table` — from a content tree, say. Replaces what it held. */
void
RSCache_CS2_NamesSet(
    struct RSCache_CS2_Names* names,
    enum RSCache_CS2_NameTable table,
    int id,
    const char* name);

struct RSCache_CS2_Script;

/**
 * Give every varc a script reads as a long (51/52) and every varp a script reads
 * as a long (64/65) its name in the long tables.
 *
 * A var's stack is not in its config: a varc is int or string by how the
 * cache's scripts use it (see the varc tables above), and a long varp likewise.
 * So the long tables are read off the scripts themselves — the varp keeps its
 * VARP name, which the long table repeats; a varc's name moves out of VARCINT,
 * since one varc is one stack. Call after the int tables are seeded.
 */
void
RSCache_CS2_NamesSeedLongVars(
    struct RSCache_CS2_Names* names,
    const struct RSCache_CS2_Script* const* scripts,
    int script_count);

/**
 * Pin the trigger a script's header carries: RSCACHE_CS2_TRIGGER_PROC or
 * RSCACHE_CS2_TRIGGER_CLIENTSCRIPT. Replaces what the id held.
 */
void
RSCache_CS2_NamesSetScriptTrigger(
    struct RSCache_CS2_Names* names,
    int script_id,
    enum RSCache_CS2_Trigger trigger);

/** The pinned trigger, or RSCACHE_CS2_TRIGGER_NONE. */
enum RSCache_CS2_Trigger
RSCache_CS2_NamesScriptTrigger(const struct RSCache_CS2_Names* names, int script_id);

/**
 * Load a decompile settings file: answers to questions one script's bytecode
 * cannot settle, recorded so the next decompile gets them right.
 *
 *     [trigger]
 *     41 = proc          ; deltooltip_action
 *     2046 = clientscript
 *
 * `[trigger]` pins a script's header trigger. A proc that returns nothing and a
 * clientscript look identical from inside; only the callers tell them apart, and
 * a caller may not be in the cache at all (a hook bound from an interface, or a
 * `~call` the content tree adds). Lines it pins override the call scan.
 *
 * Returns the number of entries loaded, 0 when the file does not exist, or -1
 * on a malformed line with `error` naming it.
 */
int
RSCache_CS2_NamesLoadDecompileSettings(
    struct RSCache_CS2_Names* names,
    const char* path,
    char* error,
    int error_capacity);

/**
 * Format an int constant as source, given the prototype the solver assigned.
 *
 * Writes into `out` and returns true; returns false when the constant has no
 * spelling under that prototype — an unnamed `stat`, or a colour with a byte
 * set above its 24 bits. Upstream throws in exactly those cases, and a wrong
 * guess would produce source that does not compile back.
 */
bool
RSCache_CS2_NamesFormatInt(
    const struct RSCache_CS2_Names* names,
    int value,
    enum RSCache_CS2_Type type,
    const char* identifier,
    char* out,
    int out_capacity);

#endif
