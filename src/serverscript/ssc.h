#ifndef SRC_SERVERSCRIPT_SSC_H
#define SRC_SERVERSCRIPT_SSC_H

/*
 * RuneScript compiler: .rs2 source -> script.dat / script.idx.
 *
 * Single pass. The parser emits bytecode as it goes and backpatches branch
 * targets, rather than building an AST first — which is how RuneScript
 * compilers are normally written and removes a whole layer of the program. It
 * works because the language has no construct whose code depends on something
 * later in the same expression; only jump *targets* are unknown at emit time,
 * and those are exactly what backpatching handles.
 *
 * Symbol resolution comes from `.pack` files (id=name, one per line) and
 * `.constant` files, the same inputs the reference compiler uses. Command
 * signatures come from the generated opcode table, so a command's arity has one
 * source of truth shared with the VM.
 *
 * Scope, as measured against LostCity's own 1,257 game scripts rather than
 * guessed at. In: trigger headers (bare, braced, category `_name` and coord
 * subjects), if / else if / else with optional braces, while, switch_<type>,
 * return, def_<type> with or without an initialiser, single and multiple
 * assignment, all four variable namespaces plus their `.`-prefixed secondary
 * form, ^constants, ~proc() / @label() including dot-named scripts, bare script
 * names for proc/label/queue/timer arguments, command calls with the .dot form
 * and the `queue*(...)(...)` vararg form, calc() and parenthesised expressions,
 * short-circuit conditions with grouping, string literals with full `<expr>`
 * interpolation, db `table:column` references, hex, negative and coord
 * literals.
 *
 * Out, and each for a stated reason:
 *
 *   arrays               the reference throws on all three opcodes and the
 *                        corpus never emits them
 *   stat / npc_stat      bare-name enumerations whose values are not in the
 *                        reference checkout. Deliberately not guessed: a wrong
 *                        stat id compiles cleanly and silently reads the wrong
 *                        thing, which is worse than a compile error. Seeded
 *                        enumerations (npc_mode, locshape, the ScriptVarType
 *                        names) all came from a verifiable source.
 */

#include "ssvm_script.h"

/** The first server-only content id (docs/PACK_REVCONFIG.md): the server's
 *  TORIRSSERVER_ID_SERVER_BASE, restated because the compiler includes no
 *  server header. */
#define SSC_ID_SERVER_BASE 0x01000000

#include <stddef.h>
#include <stdint.h>

enum
{
    /* LostCity's own content is 9,334 scripts, so this is not a theoretical
     * bound. It was 4096, and the declare pass silently dropped every name past
     * it — which surfaced as "no proc named update_all" for a proc that plainly
     * exists, in a file the compiler had already read.
     *
     * Raised again 2026-08-13: this mock's own content (region music coverage,
     * drop tables) grew past 16384 too — organically, when a 147-file
     * drop-table drop landed on an already-16,018-script tree. That overflow
     * was silent for the same reason the 4096 one was: the guard's message
     * (ssc_compile.c "more than %d scripts; raise SSC_MAX_SCRIPTS") goes
     * through `fail()`, which no-ops once `compiler->failed` is already set by
     * an earlier call in the same pass, so it never reached `diag`.
     * `SSC_Declare` now refuses to compile rather than repeat the silent drop.
     *
     * Content growing past a compiler ceiling is expected here, not
     * exceptional, so the number is raised with headroom rather than to the
     * exact count observed — 4096->16384 wasn't a tight fit either. */
    SSC_MAX_SCRIPTS = 65536,
    SSC_MAX_OPS = 8192,
    SSC_MAX_LOCALS = 256,
    SSC_MAX_SWITCH_TABLES = 32,
    SSC_MAX_SWITCH_CASES = 256,
    SSC_MAX_SYMBOLS = 65536,
    SSC_MAX_NAME = 128,
    /* `$a, $b, $c = ~proc()` — a proc may return several values at once.
     *
     * This was 8, which is smaller than the reference's own content needs:
     * `[proc,equip_get_bonuses]` returns thirteen — the eleven equipment
     * bonuses plus the prayer and range ones — and every caller unpacks all
     * thirteen in one assignment. A round number chosen without a corpus to
     * check it against, in other words, and it rejected a verbatim port. */
    SSC_MAX_ASSIGN_TARGETS = 32,
    /* Values in a `queue*(...)(a, b, c)` / `runclientscript*(...)(…)` vararg
     * block. 28 covers `ge_pricechecker_prices` (script 785); keep in lockstep
     * with TORIRSSERVER_RUNCLIENTSCRIPT_ARG_MAX and PKT_RUNCLIENTSCRIPT_ARG_MAX. */
    SSC_MAX_VARARG_TYPES = 28,
};

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

struct SSC_Diag
{
    char file[256];
    int line;
    char message[256];
};

/* ------------------------------------------------------------------ */
/* Symbols                                                             */
/* ------------------------------------------------------------------ */

/** Which namespace a name lives in. Mirrors the `.pack` file it came from. */
enum SSC_SymbolKind
{
    SSC_SYM_UNKNOWN = 0,
    SSC_SYM_NPC,
    SSC_SYM_OBJ,
    SSC_SYM_LOC,
    SSC_SYM_INV,
    SSC_SYM_SEQ,
    SSC_SYM_SPOTANIM,
    SSC_SYM_COMPONENT,
    SSC_SYM_INTERFACE,
    SSC_SYM_VARP,
    SSC_SYM_VARBIT,
    SSC_SYM_VARN,
    SSC_SYM_VARS,
    SSC_SYM_NPC_MODE,
    SSC_SYM_LOCSHAPE,
    SSC_SYM_TYPE,
    SSC_SYM_DBTABLE,
    SSC_SYM_DBCOLUMN,
    /**
     * A row of a dbtable.
     *
     * Its own kind rather than UNKNOWN because 102 of the rows in this tree are
     * named after the obj they describe — `bronze_sword`, `rune_platebody`, the
     * whole smithing equipment ladder. An UNKNOWN symbol answers a lookup of
     * ANY kind, so whichever pack loaded first won the name, and `bronze_sword`
     * in an obj position compiled to dbrow 65811 instead of obj 1277. Nothing
     * downstream can tell: `oc_cost` answers the unknown-obj default, so the
     * guide price reads 0 and the starting kit contains an item that is not
     * the one it names.
     */
    SSC_SYM_DBROW,
    SSC_SYM_ENUM,
    SSC_SYM_STRUCT,
    SSC_SYM_PARAM,
    SSC_SYM_CATEGORY,
    SSC_SYM_SYNTH,
    SSC_SYM_STAT,
    SSC_SYM_FONTMETRICS,
    SSC_SYM_CONSTANT,
    SSC_SYM_SCRIPT,
    /** index-11 archive: `midi_jingle`'s and `midi_length`'s `midi` type,
     *  named from `pack/<rev>/11_musicjingles.pack`. See tools/gen_jingle_names.py. */
    SSC_SYM_JINGLE,
    SSC_SYM_KIND_COUNT,
};

struct SSC_Symbol
{
    char name[SSC_MAX_NAME];
    int32_t value;
    enum SSC_SymbolKind kind;
    /**
     * The symbol's source text, for the two kinds that have one.
     *
     * SSC_SYM_CONSTANT: the literal, so `^player_run_off` can expand to a string
     * as easily as to a number.
     *
     * SSC_SYM_DBCOLUMN: the `.dbtable` column's declared types and flags, the
     * text after the column name (`string`, `coord,int,int,int,LIST`). It is the
     * only record of which STACK a `db_getfield` on that column pushes onto —
     * the opcode table cannot say, because the answer is data (ss_meta.h,
     * `runtime_typed`).
     */
    char* text;
    /** Constants only: `path:line`, kept so a duplicate declaration can name
     *  both sites. A constant is the one symbol kind whose source is a file the
     *  author wrote rather than a generated index, so it is the one worth
     *  carrying provenance for. */
    char* origin;
    /** Pack entries only: the `file("<path>")` a revision's pack line ends in,
     *  where the group's files are under its kind's folder when that is not
     *  its name (`8=ahoy_islandmap file("osrs1/interface_8")`). An interface's
     *  member index is read from `interfaces/<file>.compack`. NULL when the
     *  line names its files by the symbol. */
    char* file;
};

/**
 * A varp that has varbits packed into it — a *carrier*.
 *
 * A varbit is a named bit range inside a varp, so `%carrier = value` does not
 * write a variable, it overwrites every variable that shares the container. That
 * is `docs/LOSTCITY_PORT_TRIAGE.md` §7.5's whole-varp-write class, and the reason
 * it needs a compiler rule rather than a review habit is that nothing about it
 * fails: the name resolves, the opcode is legal, the write lands, and the damage
 * is to somebody else's state.
 *
 * `bits` is how many varbits are based on the varp; `sample` holds the first few
 * for the diagnostic, because a message that names what it is about to destroy is
 * the difference between a rule and an obstacle.
 */
enum
{
    SSC_CARRIER_SAMPLES = 4
};

struct SSC_VarpCarrier
{
    int32_t varp;
    int bits;
    /** Content declared `wholewrite=allow` on this varp (see `fields/varp.ini`). */
    int exempt;
    /**
     * Content declared `wholeread=allow` — the read half, and only the read half.
     *
     * The two are separate keys because they excuse different things. A whole
     * *write* destroys somebody else's variable, so its exemption is rare and
     * loud. A whole *read* is recoverable and there are honest uses: a hand-packed
     * flag in a bit no varbit on the carrier claims, which is what
     * `%morttonmulti` bits 0 and 2 are. Making those say so through `wholewrite`
     * would have opened the destructive direction to buy silence on the harmless
     * one.
     */
    int read_exempt;
    int sample_count;
    char sample[SSC_CARRIER_SAMPLES][SSC_MAX_NAME];
    int sample_start[SSC_CARRIER_SAMPLES];
    int sample_end[SSC_CARRIER_SAMPLES];
};

/**
 * What a compile asked the symbol table, recorded per source file so an
 * incremental build can ask again and recompile only the files whose answers
 * moved (ssc_build.c). SSC_QUERY_SCRIPT is the compiler's own table of script
 * names, asked through the same observer.
 */
enum SSC_Query
{
    SSC_QUERY_FIND = 1,    /* SSC_SymbolsFind(name, kind) */
    SSC_QUERY_VALUE = 2,   /* SSC_SymbolsFindValue(name) */
    SSC_QUERY_KINDS = 3,   /* SSC_SymbolsValueKinds(name) */
    SSC_QUERY_CARRIER = 4, /* SSC_SymbolsCarrier(varp = arg) */
    SSC_QUERY_SCRIPT = 5,  /* the script id and signature of `name` */
    SSC_QUERY_VARBIT_WIDTH = 6, /* SSC_SymbolsVarbitWidth(varbit = arg) */
};

typedef void (*SSC_QueryObserver)(void* context, int query, const char* name, int32_t arg);
/** `is_dir`: a directory listed, or searched for a file that was not there. */
typedef void (*SSC_InputObserver)(void* context, const char* path, int is_dir);
struct dirent;
/** SSC_DirEntryIsDir's question, answered by the incremental build from what
 *  it already knows (ssc_build.c): an editor lane's tree is one symlink per
 *  file, and every loader's walk would stat the same ~56,000 again. */
typedef int (*SSC_EntryIsDirAsker)(void* context, const struct dirent* entry, const char* path);

/** One distinct name's chain in the symbol index: its first and last entry. */
struct SSC_SymbolSlot
{
    int32_t head;
    int32_t tail;
};

struct SSC_Symbols
{
    struct SSC_Symbol* entries;
    int count;
    int capacity;
    /** Sorted permutation of `entries`, built only for SSC_SymbolsValidate's
     *  adjacent-pair rules; lookups go through the name index below. */
    int32_t* order;
    int sorted;
    /** Name index: open-addressed slots, one per distinct name, each the chain
     *  of entries carrying that name in insertion order (`name_next`). */
    struct SSC_SymbolSlot* name_slots;
    int name_slot_capacity;
    int name_slot_used;
    int32_t* name_next;
    int name_next_capacity;

    /** Optional observers; NULL for an ordinary build. */
    SSC_QueryObserver observe;
    SSC_InputObserver observe_input;
    /** The loaders' directory test; NULL: SSC_DirEntryIsDir. */
    SSC_EntryIsDirAsker entry_is_dir;
    void* observe_context;

    /** Carriers, keyed by varp id, in insertion order. See SSC_SymbolsCarrier. */
    struct SSC_VarpCarrier* carriers;
    int carrier_count;
    int carrier_capacity;
    /** Bits each varbit holds (`endbit - startbit + 1`), by varbit id; 0 for
     *  an id no record gave a range. See SSC_SymbolsVarbitWidth. Two ranges:
     *  client-range ids by id, server-only ids (SSC_ID_SERVER_BASE + n) by n
     *  in the second, so a server-only varbit costs n + 1 bytes there, not
     *  16 MB in the first. */
    uint8_t* varbit_widths;
    int varbit_width_capacity;
    uint8_t* varbit_widths_server;
    int varbit_width_server_capacity;
    /** Varps content declared `wholewrite=allow` for, whether or not they carry
     *  anything — kept separately so an exemption naming a varp that carries
     *  nothing can be reported rather than silently accepted. */
    int32_t* exempt;
    int exempt_count;
    int exempt_capacity;
    /** The same, for `wholeread=allow`. Kept apart for the same reason. */
    int32_t* read_exempt;
    int read_exempt_count;
    int read_exempt_capacity;
};

/** Does `path` (a directory) hold `.revision`? A revision's own folder
 *  (`server/scripts/osrs1/`) is compiled only when its pack lists its files
 *  (`--sources`); no walk of the tree around it enters it. */
int
ssc_revision_dir(const char* path);

void
SSC_SymbolsInit(struct SSC_Symbols* symbols);
void
SSC_SymbolsFree(struct SSC_Symbols* symbols);

int
SSC_SymbolsAdd(
    struct SSC_Symbols* symbols,
    const char* name,
    int32_t value,
    enum SSC_SymbolKind kind,
    const char* text);

/**
 * The symbol kind a register namespace supplies, or SSC_SYM_UNKNOWN.
 *
 * Public so a test can assert the invariant that matters: every kind the compiler
 * can emit has at least one namespace mapping to it. Renaming a register row
 * orphaned SSC_SYM_INTERFACE once and nothing noticed.
 */
enum SSC_SymbolKind
SSC_SymbolKindForNamespace(const char* ns);

/** Loads an `id=name` pack file. Returns the number of entries, or -1. */
int
SSC_SymbolsLoadPack(
    struct SSC_Symbols* symbols,
    const char* path,
    enum SSC_SymbolKind kind);

/**
 * Loads one `id=name` pack file, taking its kind from its filename.
 *
 * The single-file form of SSC_SymbolsLoadPackDir, for a lane that needs exactly
 * one index out of a directory holding many. A lane's own `configs/` is the
 * case that forced it: the whole directory is known-stale against that lane's
 * own `pack/`, so loading all of it drags that drift into every other lane's
 * symbol table, while the one aggregate compack beside it is all that is wanted.
 */
int
SSC_SymbolsLoadPackFile(
    struct SSC_Symbols* symbols,
    const char* path);

/** Loads a `^name value` constant file. */
int
SSC_SymbolsLoadConstants(
    struct SSC_Symbols* symbols,
    const char* path);

/**
 * Declare `^name` with a literal value that has no file behind it.
 *
 * A lane's feature flag: `^curses_enabled` is 1 in a build that compiled the
 * Ancient Curses lane and 0 in one that did not, and shared files test it
 * unconditionally — an undefined constant is a compile error, not a false. It
 * comes from the build's lane selection rather than from content, so nothing in
 * the tree can state it. `origin` names what declared it, for the duplicate
 * diagnostic. Returns 0 when the name is already declared.
 */
int
SSC_SymbolsDefineConstant(
    struct SSC_Symbols* symbols,
    const char* name,
    const char* text,
    const char* origin);

/** The file a pack revconfig's directory holds (`pack_revconfig_<name>.ini`). */
#define SSC_PACK_REVCONFIG_PREFIX "pack_revconfig_"

/** 1 when `dir` holds a pack revconfig (a `pack_revconfig_*.ini`): a
 *  directory tools/pack_revconfig_init.py wrote, whose tables restate the
 *  tree's. 0 for any other directory, or one that cannot be read. */
int
SSC_IsPackRevConfigDir(const char* dir);

/** Loads every `*.pack` in a directory, mapping the filename to a kind.
 *  Recurses, except into a pack revconfig's directory (SSC_IsPackRevConfigDir),
 *  which is reported to the input observer as a directory and not read. */
int
SSC_SymbolsLoadPackDir(
    struct SSC_Symbols* symbols,
    const char* dir);

/** Loads every `*.dbtable` under a directory tree, adding `table:column`
 *  symbols. Requires dbtable.pack to be loaded first. */
int
SSC_SymbolsLoadDbTableDir(
    struct SSC_Symbols* symbols,
    const char* dir);

/**
 * Build the carrier set from a directory's varbit record file (`all.varbit`).
 *
 * The `basevar=` key on each varbit record is the only statement anywhere of
 * which varp a varbit lives inside, and the cache is its author — the same file
 * `torirs_server_varbit.c` calls "the authority for" the ranges. The compiler reads it
 * rather than deriving anything: a second opinion about which varps are shared
 * would be a second opinion that can drift.
 *
 * Call *after* the pack directories: it resolves `basevar=<name>` through the
 * varp symbols they load. Returns the number of carrier varps found, or -1 when
 * the directory has no varbit record file (not an error — `pack/` does not).
 */
int
SSC_SymbolsLoadVarbitBases(
    struct SSC_Symbols* symbols,
    const char* dir);

/**
 * Read `wholewrite=allow` out of every `*.varp` under a directory tree.
 *
 * The escape hatch for the carrier rule, and it is content's to state, not a
 * compiler flag: a tree that genuinely must write a shared container whole says
 * so beside the variable, next to the `transmit`/`scope`/`protect` keys the same
 * file already carries, where the next reader will see it. See
 * `CONTENT_ARCHITECTURE.md` §8.2(c) — a rule content cannot express is a bug in
 * the namespace, and a rule content states in a place only the compiler reads is
 * the same bug wearing a different hat.
 *
 * Call after SSC_SymbolsLoadVarbitBases. Returns the number of exemptions read.
 */
int
SSC_SymbolsLoadVarpDecls(
    struct SSC_Symbols* symbols,
    const char* dir);

/**
 * How many bits a varbit holds, 1..32, or 0 when no `.varbit` record gave the
 * id a range. A write of a constant is checked against it at compile time
 * (ssc_compile.c check_varbit_constant): the server masks a value to the
 * width, so a 40 written to five bits used to be stored as 8 and said nothing.
 */
int
SSC_SymbolsVarbitWidth(
    const struct SSC_Symbols* symbols,
    int32_t varbit);

/** The carrier record for a varp id, or NULL when nothing is based on it. */
const struct SSC_VarpCarrier*
SSC_SymbolsCarrier(
    const struct SSC_Symbols* symbols,
    int32_t varp);

/**
 * Seed language-level enumerations that have no `.pack` file.
 *
 * Content writes `npc_setmode(wander)` bare, so those names must exist before
 * anything compiles. Call after the packs, so real content wins a collision.
 */
void
SSC_SymbolsSeedBuiltins(struct SSC_Symbols* symbols);

/** Loads every `*.constant` under a directory tree. */
/**
 * Component symbols, composed as `(interface << 16) | child` from
 * `<content_dir>/interfaces/<name>.compack`. Call *after* the pack directories:
 * it reads the interface symbols they load. Returns the number added.
 */
int
SSC_SymbolsLoadComponentDir(
    struct SSC_Symbols* symbols,
    const char* content_dir);

int
SSC_SymbolsLoadConstantDir(
    struct SSC_Symbols* symbols,
    const char* dir);

/*
 * Refuse to compile against a symbol table that answers a name two ways.
 *
 * The compiler used to be *looser than the server it feeds*, in two places, and
 * both are silent:
 *
 *   - **A constant declared twice.** `torirs_server_content.c`'s loader errors with
 *     `is declared twice`; `SSC_SymbolsAdd` appends unconditionally and the
 *     binary search then returns whichever copy `qsort` — which is not stable —
 *     happened to land first. So one loader refuses the tree and the other
 *     compiles it to an arbitrary value. Importing LostCity's 1,562 constants
 *     is 111 names that already exist here, 14 of them with a *different*
 *     value, so this has to be an error before that import, not after.
 *
 *   - **A `%name` that is two kinds at once.** `content.ini`'s `vardomain`
 *     column declares varp/varbit/varn/vars to share one RuneScript name domain
 *     and `torirs_server_content.c` enforces it; the compiler never read the column,
 *     so `resolve_variable` silently tried VARP first. That precedence is what
 *     `docs/LOSTCITY_PORT_TRIAGE.md` §7.5 is about: a name that is both compiles
 *     to the whole-varp write and clobbers every varbit packed into it. The cost
 *     of turning it on is zero today — no name is both — which is the only
 *     moment it is free.
 *
 * Returns the number of problems, each already printed to stderr. Call after
 * every load; a non-zero answer must fail the build.
 */
int
SSC_SymbolsValidate(struct SSC_Symbols* symbols);

/**
 * Ask `query` again, without observing it, and hash the answer: the value, the
 * kind and the text of every symbol it returns (0 answers hash too). Two tables
 * that give one query the same digest compile it to the same thing.
 */
uint64_t
SSC_SymbolsQueryDigest(
    struct SSC_Symbols* symbols,
    int query,
    const char* name,
    int32_t arg);

struct dirent;
/** 1 for a directory, 0 for anything else, -1 when it cannot be read. Uses the
 *  entry's d_type where the platform has one and stat() where it does not. */
int
SSC_DirEntryIsDir(
    const struct dirent* entry,
    const char* path);

/** NULL when the name is unknown. `kind` may be SSC_SYM_UNKNOWN to match any. */
const struct SSC_Symbol*
SSC_SymbolsFind(
    struct SSC_Symbols* symbols,
    const char* name,
    enum SSC_SymbolKind kind);

/**
 * The same lookup a *bare* name gets: any kind except SSC_SYM_CONSTANT.
 *
 * A constant is written `^name` and expands to source text, so its `value` is
 * always 0 (SSC_SymbolsLoadConstants keeps the text, not a number). A bare
 * identifier that matched one therefore compiled to 0 and said nothing —
 * excluding the kind here is what lets the caller tell "no such name" from
 * "you meant `^name`".
 */
const struct SSC_Symbol*
SSC_SymbolsFindValue(struct SSC_Symbols* symbols, const char* name);

/**
 * How many *distinct kinds* carry this name in a value position, writing the
 * first `max` of them to `out` in the order a bare lookup takes them.
 *
 * `SSC_SymbolsFindValue` answers the first of these and says nothing about the
 * rest, which is how `eadgar_troll_thistle` — npc 4767 and obj 3262 — compiled
 * to the npc inside `if (last_useitem = eadgar_troll_thistle)`, so the branch
 * could never be taken and the thistle fell through to "You can't cook that."
 * 69 names in this tree live in two namespaces. A position that cannot be typed
 * asks this and reports, because a name the compiler could not decide must not
 * be answered with a silent wrong id.
 *
 * Constants are excluded for the reason SSC_SymbolsFindValue excludes them, and
 * a second entry of a kind already counted (an alias pack's row) is not a second
 * kind.
 */
int
SSC_SymbolsValueKinds(
    struct SSC_Symbols* symbols,
    const char* name,
    const struct SSC_Symbol** out,
    int max);

/** The namespace a kind is spelled with — "obj", "npc". Never NULL; "?" when no
 *  register row names that kind. */
const char*
SSC_SymbolKindLabel(enum SSC_SymbolKind kind);

/* ------------------------------------------------------------------ */
/* Compiler                                                            */
/* ------------------------------------------------------------------ */

struct SSC_Compiler;

struct SSC_Compiler*
SSC_New(struct SSC_Symbols* symbols);

void
SSC_Free(struct SSC_Compiler* compiler);

/**
 * Compile one source file, appending its scripts.
 *
 * Two passes over the file set are required overall: the first registers every
 * script's name so `~proc()` can resolve a callee defined later, the second
 * emits code. SSC_Declare does the first, SSC_CompileFile the second.
 */
int
SSC_Declare(
    struct SSC_Compiler* compiler,
    const char* path,
    struct SSC_Diag* diag);

/**
 * One script header as the declare pass reads it: the name and the signature
 * call sites check against. A pure function of the file's text — nothing here
 * depends on another file or on the symbol table — which is what lets an
 * incremental build keep it per file (ssc_build.c).
 */
struct SSC_Decl
{
    char name[SSC_MAX_NAME];
    int line;
    /** 1 for `[debugproc,*]`, 2 for `[login,_]`: names that must be declared
     *  once and get their own duplicate diagnostic. */
    int singleton;
    int8_t int_args;
    int8_t str_args;
    int8_t str_return;
    int8_t int_returns;
    int8_t str_returns;
    uint8_t param_kinds[SS_MAX_PARAM_TYPES];
};

/** Read `path`'s headers into a malloc'd array the caller frees. */
int
SSC_ScanDeclarations(
    const char* path,
    struct SSC_Decl** out_decls,
    int* out_count,
    struct SSC_Diag* diag);

/**
 * Check one declaration against everything registered so far.
 *
 * Returns 1 when it needs an id (pass it to SSC_DeclareAt), 0 when it is a lane
 * seam a strong root already declared (no id; the compile pass drops its body),
 * -1 on a duplicate, with `diag` filled in. Register every strong root's
 * declarations before any weak (`weak` = 1) one.
 */
int
SSC_DeclarePrepare(
    struct SSC_Compiler* compiler,
    const struct SSC_Decl* decl,
    const char* path,
    int weak,
    struct SSC_Diag* diag);

/** Register a prepared declaration at script id `id`, which must be free. */
int
SSC_DeclareAt(
    struct SSC_Compiler* compiler,
    const struct SSC_Decl* decl,
    int id,
    int weak);

/** Grow the id table to at least `size` slots — the ids of retired scripts
 *  stay in the pack as empty slots rather than being reused. */
int
SSC_DeclareTableSize(struct SSC_Compiler* compiler, int size);

int
SSC_CompileFile(
    struct SSC_Compiler* compiler,
    const char* path,
    struct SSC_Diag* diag);

/** Compile every `.rs2` under `dir`, recursively, in sorted order. */
int
SSC_CompileDir(
    struct SSC_Compiler* compiler,
    const char* dir,
    struct SSC_Diag* diag);

/**
 * One directory of `.rs2` sources, and what a name declared in it means.
 *
 * `weak` marks a *seam*: a definition the base tree provides so that a call site
 * compiles whether or not the lane that really implements it is in this build.
 * A strong (non-weak) definition of the same name — which is what a lane ships —
 * replaces it outright, body included. Without this the two are simply a
 * duplicate script name, which SSC_Declare refuses, so the base tree could never
 * name a lane's procedure and every lane was mandatory.
 *
 * Weak only ever loses to strong. Two weak definitions of one name, or two
 * strong ones, are still the duplicate they always were.
 */
struct SSC_SourceRoot
{
    const char* dir;
    int weak;
};

/**
 * Compile several source roots as one pack, skipping anything under `excludes`.
 *
 * The exclusions are path prefixes, and they exist because a lane's server
 * scripts live *inside* the base tree (`server/scripts/ported_<lane>`): a build
 * that leaves the lane out has to subtract that subtree from the base walk, not
 * merely decline to add it.
 *
 * Paths are sorted across all roots together, so a file's script id does not
 * depend on which root it arrived through.
 */
int
SSC_CompileRoots(
    struct SSC_Compiler* compiler,
    const struct SSC_SourceRoot* roots,
    int root_count,
    const char* const* excludes,
    int exclude_count,
    struct SSC_Diag* diag);

/** Writes `<dir>/script.dat` and `<dir>/script.idx`. */
/* Transactional body-only update; declarations must remain compatible. */
int SSC_RecompileFile(struct SSC_Compiler*, const char* path, struct SSC_Diag*);

int
SSC_Write(
    struct SSC_Compiler* compiler,
    const char* dir,
    struct SSC_Diag* diag);

int
SSC_ScriptCount(const struct SSC_Compiler* compiler);

typedef void (*SSC_WarningSink)(void* context, int ambiguous, const char* text);

/** Observe every symbol-table and script-name query the compiler makes. */
void
SSC_SetObserver(
    struct SSC_Compiler* compiler,
    SSC_QueryObserver observe,
    void* context);

/** Take the compiler's warnings (each a whole line, newline included) instead
 *  of letting it print them. With a sink set every ambiguous-name warning is
 *  delivered; the "first 20" cut is the sink's to make. */
void
SSC_SetWarningSink(
    struct SSC_Compiler* compiler,
    SSC_WarningSink sink,
    void* context);

/** The digest of a SSC_QUERY_SCRIPT answer: the id and the signature callers
 *  compile against, or "no such script". */
uint64_t
SSC_ScriptQueryDigest(
    struct SSC_Compiler* compiler,
    const char* name);

/** A seam name a strong root took over (its body is not compiled). */
int
SSC_IsShadowed(
    struct SSC_Compiler* compiler,
    const char* name);

/** Mark the files compiled next as a lane seam root's (see SSC_SourceRoot). */
void
SSC_SetWeakSource(
    struct SSC_Compiler* compiler,
    int weak);

/** What the scripts compiled next record as their source path
 *  (SSVM_Script.source_path) in place of the path they are read from; "" for
 *  the path read. The pack build (SSC_BuildPack) gives each file its path
 *  relative to the content root, so the blobs are the same bytes in every
 *  checkout; a file outside the root keeps its absolute path. */
void
SSC_SetSourceSpelling(
    struct SSC_Compiler* compiler,
    const char* spelled);

/** Bare names compiled where nothing said which namespace was meant, each one
 *  already printed by `report_ambiguous_name`. A count on the summary line is
 *  what makes the number a thing that can go up. */
int
SSC_AmbiguousNameCount(const struct SSC_Compiler* compiler);

/** Borrowed; valid until SSC_Free. */
const struct SSVM_Script*
SSC_ScriptAt(
    const struct SSC_Compiler* compiler,
    int index);

#endif
