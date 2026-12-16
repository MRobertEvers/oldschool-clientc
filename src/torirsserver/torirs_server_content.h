#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_CONTENT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_CONTENT_H

#include <stddef.h>

struct RSCache_ServerPack;

/*
 * The mock's content tree: LostCity's pack files, config syntax and map format,
 * read straight off disk.
 *
 *   content/pack/<rev>/<namespace>.pack       `id=name`, one file per namespace
 *   content/scripts/<area>/configs/     .npc  `[symbol]` + `key=value` + `param=`
 *                                       .param  parameter declarations
 *                                       .loc  loc overlays (doors, stairs)
 *                                       .constant  `^name = value`
 *                                       .dbtable / .dbrow  (see torirs_server_db.h)
 *                                       .spawn  `==== NPC ====` / `==== OBJ ====`
 *   content/scripts/<area>/             .rs2  behaviour (see torirs_server_scripts.c)
 *
 * Why a reader rather than a packer: LostCity's own tooling compiles this tree
 * into the binary configs its cache serves, because its *client* has to see the
 * npcs and locs the content invents. Nothing here invents one — every npc, obj
 * and loc already exists in cache.osrs230 exactly as OldSchool ships it, so a
 * config block is an **overlay** carrying only what a cache cannot state:
 * hitpoints, combat levels, aggression and what a door opens into. Reading the
 * text at boot costs about a millisecond and removes a build step from the edit
 * loop. `ToriRSServer_Pack` is the validator, not a required build stage.
 *
 * The one thing that *is* packed is a derived cache — see torirs_server_pack.c
 * --cache-out — for the case where an overlay should be visible to the client
 * too.
 */

#include "torirs_spawn_text.h"

#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Config text                                                         */
/* ------------------------------------------------------------------ */

/*
 * The three-line grammar every LostCity config shares: `[section]` headers,
 * `key=value` lines, `//` comments.
 *
 * Exported because this file is no longer the only reader — torirs_server_db.c reads
 * `.dbtable`/`.dbrow` with the same grammar, and a second copy of "trim a line"
 * is how two readers of one format start disagreeing about whether a trailing
 * space is significant.
 *
 * All three edit in place and return a pointer into the caller's buffer.
 */

/** Strip a `//` comment and surrounding whitespace, in place. */
char*
ToriRSServer_ContentCleanLine(char* line);

/** Split `key=value` in place. Returns the value, or NULL when there is no `=`. */
char*
ToriRSServer_ContentSplitKeyValue(char* line);

/** `[name]` section header; returns the name in place, or NULL. */
char*
ToriRSServer_ContentSectionHeader(char* line);

/* ------------------------------------------------------------------ */
/* Symbols                                                             */
/* ------------------------------------------------------------------ */

enum ToriRSServerPackKind
{
    TORIRSSERVER_PACK_NPC = 0,
    TORIRSSERVER_PACK_OBJ,
    TORIRSSERVER_PACK_LOC,
    TORIRSSERVER_PACK_SEQ,
    TORIRSSERVER_PACK_SPOTANIM,
    TORIRSSERVER_PACK_INV,
    TORIRSSERVER_PACK_VARP,
    TORIRSSERVER_PACK_VARBIT,
    TORIRSSERVER_PACK_VARN,
    TORIRSSERVER_PACK_VARS,
    TORIRSSERVER_PACK_INTERFACE,
    TORIRSSERVER_PACK_COMPONENT,
    TORIRSSERVER_PACK_STAT,
    TORIRSSERVER_PACK_PARAM,
    TORIRSSERVER_PACK_HITSPLAT,
    TORIRSSERVER_PACK_HEALTHBAR,
    /*
     * Sound effects, `pack/<rev>/4_soundeffects.pack`, where the id *is* the name
     * (`1352=synth_1352`).
     *
     * A namespace whose names carry no information looks pointless, and is not:
     * without it a `param=attack_sound_stance1,synth_1352` row has no kind to
     * resolve against, so every weapon sound overlay fails the pack validator.
     * That is why no weapon in this tree states an attack sound, which is why
     * every weapon swings the `attack_sound_stanceN` default. See
     * docs/WEAPON_FX.md §6.6.
     */
    TORIRSSERVER_PACK_SYNTH,
    /*
     * The server's own namespaces.
     *
     * Nothing in the cache names an enum, struct or dbtable the *server* defines,
     * so their ids are allocated one past the largest id the cache's own group
     * holds — `tools/ss_allocate.py`, LostCity's `pack.max++` rule. They share
     * `pack/<rev>/<ns>.pack` with the cache's own names where the cache has any
     * (dbtable, dbrow) and own the file outright where it does not (enum, struct).
     * See docs/CONTENT_PACK_PLAN.md §4.
     *
     * `category` is the odd one and is here for the opposite reason: the id is the
     * cache's (an obj record's config opcode 94) and only the *name* is ours, so
     * it has a pack file and no allocator.
     */
    TORIRSSERVER_PACK_ENUM,
    TORIRSSERVER_PACK_STRUCT,
    TORIRSSERVER_PACK_DBTABLE,
    TORIRSSERVER_PACK_DBROW,
    TORIRSSERVER_PACK_CATEGORY,
    /* Identity kits -- the body parts a character is made of. Only the name
     * table and one field (`bodypart`) are read; see load_idk_bodyparts. */
    TORIRSSERVER_PACK_IDK,
    TORIRSSERVER_PACK_COUNT
};

/**
 * The namespace a kind is spelled with: `pack/<rev>/<name>.pack`, and the row
 * `ContentRegister_Find` answers to. Never NULL.
 *
 * Exported because the register is keyed by namespace name and the runtime is keyed
 * by kind, and something has to bridge the two. One table does it (see the
 * implementation); a second spelling of the same list is how a kind ends up
 * loadable and unnameable.
 */
const char*
ToriRSServer_ContentPackName(enum ToriRSServerPackKind kind);

/**
 * The first server-only id of `kind`'s namespace: what the name tables'
 * loader numbered from (RSCache_ServerOnlyIdBase), recorded as the tables
 * load; TORIRSSERVER_ID_SERVER_BASE for a namespace whose tables were not.
 */
int64_t
ToriRSServer_ContentServerOnlyBase(enum ToriRSServerPackKind kind);

/**
 * A live reload's enums and params (torirs_server_control.c,
 * ToriRSServer_ReloadConfigKind): the kind loaded from `pack` into new tables
 * and swapped in, the old freed; 1, or 0 with `why` and the running table
 * kept. A new enum or param NAME is not reachable until a restart (names are
 * read at boot): the reload's classification refuses that case first.
 */
struct RSCache_ServerPack;
int
ToriRSServer_ContentReloadEnums(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size);
int
ToriRSServer_ContentReloadParams(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size);

/** Moves at each live enum reload: a table derived from an enum and keyed on
 *  its def pointer compares it too. */
unsigned
ToriRSServer_ContentEnumGeneration(void);

/**
 * Every namespace's first server-only id from `cache`'s client id lists, as a
 * boot from it states them. A live reload calls it with the rebuilt pair it
 * applies: a record the editor made since the boot (Copy to new) is in the
 * new client cache, and its id must stop reading as server-only.
 */
struct ToriRSServerCache;
void
ToriRSServer_ContentServerOnlyBasesFromCache(const struct ToriRSServerCache* cache);

/** State `kind`'s first server-only id (a cache boot, tests); a negative
 *  `base` forgets it, so the band applies again. */
void
ToriRSServer_ContentSetServerOnlyBase(
    enum ToriRSServerPackKind kind,
    int64_t base);

/**
 * `id`, of `kind`, is about to be written into a client-bound packet field.
 * A server-only id is the caller's bug: counted, logged, and an assert
 * (TORIRSSERVER_WIRE_CLIENT_ID). Negatives (the protocol's "none") pass.
 */
void
ToriRSServer_WireClientId(
    enum ToriRSServerPackKind kind,
    int64_t id);

/** How many server-only ids ToriRSServer_WireClientId has been handed. */
int
ToriRSServer_WireLeakCount(void);

/** The `default=` declared for a param in the cache's param records, or 0 when it
 *  declares none — the cache decoder's own zeroed-record value. This is what
 *  answers `oc_param`/`nc_param` for a record that carries no row; 365 of the
 *  469 declared defaults are -1, so 0-for-absent and -1 are both real answers
 *  and neither is a sentinel. */
int
ToriRSServer_ContentParamDefault(int param_id);

/** Id for a symbol, or -1. `null` resolves to -1 without a diagnostic, which is
 *  what LostCity's `default=null` params mean. */
int
ToriRSServer_ContentSymbol(
    enum ToriRSServerPackKind kind,
    const char* name);

/*
 * The same lookup, but able to say *why* it answered -1.
 *
 * `ToriRSServer_ContentSymbol` cannot: it maps the literal `null` to -1 by design —
 * that is what `param=death_drop,null` means — and it maps a name nothing knows
 * to -1 as well. A caller that only sees the number cannot tell "the author said
 * nothing" from "the author misspelled `bones`", so `param=death_drop,bones_TYPO`
 * used to load at 0 errors and drop nothing. It reads exactly like a correct
 * npc.
 *
 * That is triage §13 bar 1 — an unresolved name is a pack-time error, never a
 * default — so every caller that resolves an *authored* name goes through this
 * and reports on 0. Returns:
 *
 *   1, *out_id = -1   the literal `null`: a stated absence
 *   1, *out_id = id   a resolved name
 *   0, *out_id = -1   nothing in that namespace is spelled this way
 */
int
ToriRSServer_ContentSymbolChecked(
    enum ToriRSServerPackKind kind,
    const char* name,
    int* out_id);

/**
 * Walk a namespace's symbols. Returns the entry count for the kind; when
 * `index` is inside it, fills `*out_id` and `*out_name` (the name is the pack's
 * own storage and lives as long as the tree stays loaded).
 *
 * The one thing here that iterates rather than looks up, and it exists because a
 * *derived* namespace has a bar the others do not: `pack/<rev>/category.pack` is a set
 * of claims about what this cache's records carry, so validating it means asking
 * the question from the pack's side — "is anything actually in this category" —
 * which a name-to-id lookup cannot express.
 */
int
ToriRSServer_ContentSymbolWalk(
    enum ToriRSServerPackKind kind,
    int index,
    int* out_id,
    const char** out_name);

/*
 * A var by its name without its kind (and, for ours, `torirs_`), or -1.
 *
 * Var names carry their kind (`varbit_cutscene_status`, ours
 * `varbit_torirs_...`), so a name the engine *computes* --
 * `sailing_boat_<slot>_owned`, one varbit per slot -- is looked up by the rest:
 * `base` is `sailing_boat_3_owned`, the answer is the id of
 * `varbit_sailing_boat_3_owned`. A name written out in full goes through
 * ToriRSServer_ContentSymbol.
 */
int
ToriRSServer_ContentVarSymbol(
    enum ToriRSServerPackKind kind,
    const char* base);

/**
 * The name the record called `old_name` goes by now, or NULL.
 *
 * From `<content>/port/renames.compack`, lines of `<type> <old>=<new>`
 * (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"): the cache upgrade
 * writes one whenever a record keeps its id and changes its name, so a save
 * that names the old one still finds it. A rename can itself be renamed; the
 * caller follows the chain.
 */
const char*
ToriRSServer_ContentRenamed(
    enum ToriRSServerPackKind kind,
    const char* old_name);

/**
 * Read a rename table, replacing the one loaded: one `<type> <old>=<new>` a
 * line, `//` comments. ToriRSServer_ContentLoad reads
 * `<content>/port/renames.compack`; a missing file is no renames.
 */
void
ToriRSServer_ContentLoadRenames(const char* path);

/**
 * The name our record `old_id` of `kind` had before names, or NULL: a
 * MIGRATION RECORD, read only by the numeric-save path (torirs_server_save.c),
 * never by a packer or compiler. From `<content>/port/save_old_ids.compack`,
 * lines of `<type> <old id>=<name>` written once from the last id ledgers
 * (tools/save_old_ids.py; docs/PACK_REVCONFIG.md, "Names, not ids, on disk"):
 * a save written before names holds our records by those numbers, which the
 * server-only band no longer gives them.
 */
const char*
ToriRSServer_ContentSaveOldIdName(
    enum ToriRSServerPackKind kind,
    int old_id);

/**
 * Read the old-id record, replacing the one loaded. ToriRSServer_ContentLoad
 * reads `<content>/port/save_old_ids.compack`; a missing file is none.
 */
void
ToriRSServer_ContentLoadSaveOldIds(const char* path);

/** The old-id record's file as read, "" when it was absent (none loaded):
 *  then a number of ours in a save cannot be named, and the save path says
 *  so once (torirs_server_save.c). */
const char*
ToriRSServer_ContentSaveOldIdsPath(void);

/** The file the loaded rename table was read from. "" before any load. */
const char*
ToriRSServer_ContentRenamesPath(void);

/** Symbol for an id, or NULL. Only for diagnostics — the reverse map is a
 *  linear scan. */
const char*
ToriRSServer_ContentSymbolName(
    enum ToriRSServerPackKind kind,
    int symbol_id);

/*
 * Resolving a table of symbols in one go.
 *
 * The engine addresses a few dozen ids directly — the interfaces it opens, the
 * components it arms, the varbits it writes. LostCity's engine never sees those
 * numbers because its content names all of them; this is the same arrangement
 * for a server whose interface logic is in C: one table per subsystem, resolved
 * once at boot, and nothing downstream holds a literal.
 *
 * A name that does not resolve leaves its `out` at -1, prints, and counts
 * towards ToriRSServer_ContentErrorCount — the same treatment a bad config line
 * gets, because it is the same mistake.
 */
struct ToriRSServerSymbolRef
{
    enum ToriRSServerPackKind kind;
    const char* name;
    int* out;
};

/** Does the world's engine_ids state `name` absent (`<name> = -`)? A
 *  constant is asked for with its caret (`^lootdrop_duration`). */
int
ToriRSServer_ContentEngineAbsent(const char* name);

/** Resolve `count` refs; returns how many failed. `what` names the caller in
 *  the diagnostic ("bank", "prayer"). */
int
ToriRSServer_ContentResolve(
    const char* what,
    const struct ToriRSServerSymbolRef* refs,
    int count);

/* ------------------------------------------------------------------ */
/* Constants (`.constant`)                                             */
/* ------------------------------------------------------------------ */

/*
 * LostCity's `^name = value`, scattered through the tree in `.constant` files
 * and referenced with a leading caret. The compiler substitutes them into
 * RuneScript; here they are the tuning numbers the C engine reads — quantity
 * modes, prayer indices, headicon slots. Anything that is a *number the client
 * and server have to agree on* belongs in one, so both ends can be read off the
 * same line.
 *
 * A constant may also be used on either side of a `.enum` val= line, exactly as
 * the reference does (`val=^prayer_thickskin,3`).
 */

/** The literal text of `^name` (with or without the caret), or NULL. */
const char*
ToriRSServer_ContentConstant(const char* name);

/** `^name` as a number. Missing or non-numeric yields `fallback` and a
 *  diagnostic — a constant the engine reads is content it needs. */
int
ToriRSServer_ContentConstantInt(
    const char* name,
    int fallback);

/* ------------------------------------------------------------------ */
/* Combat parameters                                                   */
/* ------------------------------------------------------------------ */

/*
 * LostCity's combat.param names, in the order the OldSchool cache's own param
 * table numbers them — which is the whole point of this enum. Param ids 0..11
 * in an OldSchool obj or npc record ARE these bonuses (OpenRune's
 * cache/src/main/kotlin/org/alter/ParamMapper.kt documents the mapping and
 * cache.osrs230 was checked against it: bronze scimitar reads +7 slashattack,
 * +6 strengthbonus, attackrate 4). So the loader can seed every bonus from the
 * cache and a `param=` line in a config is a genuine override.
 *
 * Ordering is load-bearing twice over: `TORIRSSERVER_PARAM_STABATTACK + style` picks
 * the attack bonus for a damage type and `+ TORIRSSERVER_PARAM_STABDEFENCE` the
 * defence one, exactly as OpenRune's MeleeCombatFormula indexes BonusSlot.
 */
enum ToriRSServerCombatParam
{
    TORIRSSERVER_PARAM_STABATTACK = 0,
    TORIRSSERVER_PARAM_SLASHATTACK = 1,
    TORIRSSERVER_PARAM_CRUSHATTACK = 2,
    TORIRSSERVER_PARAM_MAGICATTACK = 3,
    TORIRSSERVER_PARAM_RANGEATTACK = 4,
    TORIRSSERVER_PARAM_STABDEFENCE = 5,
    TORIRSSERVER_PARAM_SLASHDEFENCE = 6,
    TORIRSSERVER_PARAM_CRUSHDEFENCE = 7,
    TORIRSSERVER_PARAM_MAGICDEFENCE = 8,
    TORIRSSERVER_PARAM_RANGEDEFENCE = 9,
    TORIRSSERVER_PARAM_STRENGTHBONUS = 10,
    TORIRSSERVER_PARAM_PRAYERBONUS = 11,
    TORIRSSERVER_PARAM_BONUS_COUNT = 12,
    /*
     * How many authored `param=` rows one npc block can carry, for the by-id
     * copy `npc_param` reads. `apply_param` knows twenty-three names — the
     * twelve bonuses plus eleven singles — so this is that with room to grow,
     * and overflow is an error rather than a silent drop.
     *
     * Raised from 24 when `elemental_weakness`, `elemental_weakness_percent`
     * and `combat_xp_multiplier` joined the whitelist: the three richest boss
     * blocks in the tree (Arrg, the Monkey Madness demon, the Haunted Mine
     * boss ghost) state 26 rows each, and the ceiling is what decides how many
     * of them a script can read back.
     */
    TORIRSSERVER_NPCDEF_PARAM_MAX = 32
};

/* Cache param ids that are not bonuses. `ATTACKRATE` is ticks between swings;
 * `RANGEBONUS` is the ranged strength bonus, which OldSchool keeps far away
 * from the contiguous block for reasons of its own. */
enum
{
    TORIRSSERVER_CACHE_PARAM_ATTACKRATE = 14,
    TORIRSSERVER_CACHE_PARAM_RANGEBONUS = 189,
};

/* Damage types, matching LostCity's `damagetype` param: which of the three
 * melee bonuses a swing rolls with, and which defence it rolls against. */
enum ToriRSServerDamageType
{
    TORIRSSERVER_DAMAGE_STAB = 0,
    TORIRSSERVER_DAMAGE_SLASH = 1,
    TORIRSSERVER_DAMAGE_CRUSH = 2,
};

/* ------------------------------------------------------------------ */
/* NPC definitions                                                     */
/* ------------------------------------------------------------------ */

/**
 * LostCity `huntmode`: whether an npc starts fights on its own.
 *
 * The numbers are the pack's (fields/npc.ini `[npc.huntmode] values`).
 * `aggressive` and `aggressive_melee` are the reference's two player hunts
 * (all.hunt); both carry `check_vis=lineofsight`, and the engine treats them
 * alike -- see ToriRSServer_HuntModeHuntsPlayers.
 */
enum ToriRSServerHuntMode
{
    TORIRSSERVER_HUNT_NONE = 0,
    TORIRSSERVER_HUNT_AGGRESSIVE = 1,
    TORIRSSERVER_HUNT_AGGRESSIVE_MELEE = 2,
};

/** Whether `huntmode` makes an npc take players on its own. */
static inline int
ToriRSServer_HuntModeHuntsPlayers(int huntmode)
{
    return huntmode == TORIRSSERVER_HUNT_AGGRESSIVE ||
           huntmode == TORIRSSERVER_HUNT_AGGRESSIVE_MELEE;
}

/** Waypoints one patrol route may carry. The reference's longest is ten. */
#define TORIRSSERVER_NPC_PATROL_MAX 16

/** `healthbar` unstated: the encoder substitutes the standard bar. Distinct
 *  from -1, which is `healthbar=null` — a record saying it has no bar. */
#define TORIRSSERVER_NPC_HEALTHBAR_UNSET (-2)

/** One authored `param=` row, filed under its param id — see the `params`
 *  field below for why this exists beside the named C fields. */
struct ToriRSServerNpcDefParam
{
    int32_t key;
    int32_t value;
};

/** One patrol waypoint — see the `patrol` field below. */
struct ToriRSServerNpcDefPatrol
{
    int x;
    int z;
    int level;
    /** Ticks to stand still on arrival before moving to the next one. */
    int pause;
};

struct ToriRSServerNpcDef
{
    int npc_id;
    /** Points into the pack's own storage; never freed separately. */
    const char* symbol;

    /* Authored — a cache states none of these. 0 hitpoints means the npc has no
     * combat block at all, which is how "not a fighter" is spelled. */
    int hitpoints;
    int attack;
    int strength;
    int defence;
    int magic;
    int ranged;

    int respawnrate; /* ticks from despawn to respawn */
    /* `timer=<ticks>` — the interval this npc's `[ai_timer]` runs at, armed on
     * spawn. 0 means "not armed", which is a real state and the default: an
     * npc whose only ai_timer job is to re-arm itself with a random interval
     * calls `npc_settimer` in the hook instead. Without this key the hook can
     * only be reached by an npc that already ran it once, which is nobody —
     * see [[ai-timer-never-armed]]. */
    int timer;
    /* Ticks the corpse lies there once the death *animation* has started — the
     * reference's `npc_delay(1)` in `[proc,npc_death]`, which is two. The blow
     * itself is one tick earlier than that, plus `npc_arrivedelay`. */
    int death_delay;
    int wanderrange; /* 0 = stays put */
    int blockwalk;   /* 0 none, 1 npc, 2 all, 3 player; default 1 (npc) */
    int blocksight;  /* default 0 */
    /* 0 normal, 1 blocked, 2 blocked_normal/los, 3 indoors, 4 outdoors,
     * 5 nomove, 6 passthru — keep nomove working as today. */
    int moverestrict;
    int nomove; /* derived/compat: set when moverestrict==5 */
    /**
     * NpcType.turnspeed, restated on the server. -1 = not stated, use the
     * cache record's own value.
     *
     * The cache carries this field and the client honours it, but the *server*
     * is what sets the FACE_ENTITY latch an npc turns toward, and the server
     * boots from whichever cache TORIRSSERVER_CACHE_DIR names — normally the
     * pristine one, not a bake. A fixture that must not turn therefore has to
     * say so somewhere the server reads unconditionally, or it turns on the
     * wire and only a baked client stops it on screen.
     */
    int turnspeed;
    /**
     * The compass direction this npc spawns facing, in the client's turn-angle
     * index (0 NW, 1 N, 2 NE, 3 W, 4 E, 5 SW, 6 S, 7 SE — see `face_dir` on
     * `struct ToriRSServerNpc`). -1 = not stated, use the engine default (south).
     *
     * `npc_spawn` seeds `face_dir` once and nothing revisits it for an npc
     * that never steps, so a boss with `moverestrict=nomove` is stuck in
     * whatever orientation it spawned with until something explicitly turns
     * it (`npc_facesquare`, which drives a separate live-turn mechanism, does
     * not touch this field — see the field's comment). A stationary boss
     * whose real spawn orientation is not south has no other way to say so.
     */
    int facing;

    enum ToriRSServerHuntMode huntmode;
    int huntrange;
    /**
     * How far from its spawn tile this npc will follow a target — LostCity's
     * `maxrange`, and its leash.
     *
     * The reference checks it in `Npc.targetWithinMaxRange` and drops the target
     * the moment the check fails, which is what stops a monster following a
     * player out of its area. Same default as the reference's NpcType: 7.
     */
    int maxrange;
    /** LostCity `givechase=no`: this npc drops its target rather than following
     *  it a single tile. Default yes, as the reference's NpcType has it. */
    int givechase;
    /**
     * `retaliate=no`: being hit does not give this npc a target.
     *
     * Ours, not the reference's. `ToriRSServer_CombatHitNpc` fights back for any
     * npc that is hit "whatever its hunt mode says", which is right for
     * everything that fights and wrong for the handful of npcs that are scenery
     * with hitpoints. `givechase=no` is not the same statement — it drops the
     * target after one step, so the npc has still stopped, turned and taken
     * that step — and `defaultmode=none` is not either, because the latch is
     * `combat_target` and the npc phase hands movement to combat while one is
     * live, ahead of any mode.
     *
     * The Inferno's Ancestral Glyph is the case: the adds chew on it for the
     * whole Zuk phase and it must walk its row through all of it. Default yes,
     * so every other npc keeps fighting back.
     */
    int retaliate;
    /**
     * `forcemulti=yes`: this npc fights by multi-combat rules wherever it
     * stands, whatever `maps/multiway.csv` says about the zone.
     *
     * The reference's own escape hatch — `player_combat.rs2` and
     * `npc_combat.rs2` both open with `if (map_multiway(npc_coord) = false &
     * nc_param(npc_type, npc_forcemulti) = ^false)` before refusing a second
     * attacker, so the zone set is only half the gate.
     *
     * It is not a convenience. `maps/multiway.csv` is ported verbatim from the
     * reference, which means it describes the multi-combat geography of 2004:
     * the wilderness and a handful of dungeons. Every encounter this tree has
     * that OldSchool made multi-combat afterwards — God Wars, the Inferno, the
     * Chambers, the Theatre, the Tombs, the Fight Caves — is in a zone that
     * file has never heard of, and without a per-npc override enforcing
     * single-way would lock a player to the first add that swung at them and
     * make every one of those fights unwinnable. Default no, so the rule still
     * applies to everything the zone set does describe.
     */
    int forcemulti;
    /**
     * Which healthbar config this npc's hits raise, `-1` for none.
     *
     * The reference's headbar update mask carries a healthbar id, and a bar
     * exists on an actor only while the server has sent that mask for it — the
     * hitsplat mask is unrelated and carries no health at all. So "this npc has
     * no bar" is not a flag there, it is simply an id the server never sends,
     * and the id it does send selects the sprites, the fade and the health
     * scale the fill is expressed in.
     *
     * `healthbar=null` is that absence, spelled. Ours defaults to
     * `TORIRSSERVER_NPC_HEALTHBAR_UNSET` rather than to the standard bar's id
     * because the id is a symbol resolved after this default is seeded; the
     * encoder substitutes `healthbar_0` for the sentinel, so an npc that says
     * nothing keeps exactly the bar it has today.
     */
    int healthbar;
    /**
     * `hitsplat=no`: this npc's hits raise a health bar and no splat.
     *
     * Ours, not the reference's. The two masks are already independent on the
     * wire — the hitsplat block carries no health and the headbar block carries
     * no damage — so "bar, no splat" is a shape the protocol can express and
     * only the server's choice of masks decides. It is the exact twin of
     * `healthbar=null` one field up, which spells the other half.
     *
     * The Nylocas supports are the case, and Near-Reality states it the same
     * way: `PillarSupport.processHit` flags the hit and calls `addHitbar()`
     * without ever adding the hit to the splat list, so a support chewed by
     * 120 nylocas over a room shows a draining bar and not one number. Ours
     * showed a red splat per bite per pillar — four columns of scrolling
     * damage nobody in the raid can act on.
     *
     * Default yes, so every npc that is actually fought keeps its splats.
     *
     * Only the rev-239 writer can honour this. The classic (rev-230) npc mask
     * puts the splat and the health in ONE block, so there the choice is the
     * whole block or nothing; `put_npc_extended` drops it, which costs the bar
     * as well. Stated rather than silently ignored, because a revision that
     * cannot express the field is worth knowing about at the one call site.
     */
    int hitsplat;

    /* Seeded from the cache's params, overridable with `param=`. */
    int bonus[TORIRSSERVER_PARAM_BONUS_COUNT];
    int attackrate;
    int attackrange;
    int damagetype;

    int attack_anim;
    int defend_anim;
    int death_anim;
    int death_drop; /* obj id, -1 for `param=death_drop,null` */

    /*
     * The sounds that go with the three animations above: swinging, being hit,
     * and dying. Synth ids, -1 for silent.
     *
     * -1 and not 0, because sound effect 0 is a real clip and "states no sound"
     * has to be a value rather than an absence — a 0 default is exactly what
     * made every weapon in the game play the same sound on every swing
     * (docs/WEAPON_FX.md 6.6). Most npcs are legitimately -1: no public source
     * describes npc combat sound for a modern cache, so silence is the honest
     * answer for the ~96% nothing covers (docs/NPC_SOUNDS_ANIMS.md).
     */
    int attack_sound;
    int defend_sound;
    int death_sound;

    /*
     * Area mode for the defend and death sounds: > 0 sends ONE SOUND_AREA zone
     * packet with this range instead of the per-player synths -- the defend at
     * the npc's centre tile on the tick the hit lands, the death at its
     * south-west tile when the death animation starts, loops 1, delay 0 --
     * and sends it even when the sound is -1, as Jagex does (`sound_area
     * id=-1, range=8` at a ToA npc's death; Ba-Ba's defend `id=6017 range=9`
     * at her centre). 0 keeps the synths.
     *
     * NOT band fields: the npc params `defend_sound_range` /
     * `death_sound_range` (skill_combat/osrs243/npc_combat.param, default 0),
     * read off the cache record when the def is seeded. A band field would
     * make every npc record restate it; a param is opt-in per npc.
     */
    int defend_sound_range;
    int death_sound_range;

    /*
     * Nonzero: the overhead bar and the boss HUD show what has been TAKEN out
     * of the pool rather than what is left -- the Wardens' phase-two shield
     * (healthbar 38), which fills from 0 to full as raiders hit it and kneels
     * when it is full (RSProx 14: fill 10, 18, 27 ... 140 for hits of 10, 8,
     * 9 ... on a 140 pool; HUD varbit 6099 counting up the same way). The npc
     * param `headbar_inverted` (skill_combat/osrs243/npc_combat.param,
     * default 0), opt-in per record like the sound ranges above.
     */
    int headbar_inverted;

    /*
     * The same authored params again, filed under their param *id*.
     *
     * The fields above are what the engine reads; this is what `npc_param`
     * reads, because a script names a param by id and has no way back to a C
     * field name. Rank 1 in CONTENT_ARCHITECTURE.md §3.1's sense — an authored
     * overlay value that overrides the cache record's own param table — so the
     * opcode reads this first and `ToriRSServer_NpcParam` second.
     *
     * Only params whose name the pack knows land here. `death_drop` (2634) is
     * the one that has always been script-visible, and it was visible by having
     * its name spelled in C.
     *
     * Heap-allocated at exactly `param_count` entries, NULL when the block
     * stated none. This and `patrol` were inline
     * `[TORIRSSERVER_NPCDEF_PARAM_MAX]` / `[TORIRSSERVER_NPC_PATROL_MAX]`
     * arrays — 512 bytes of a 720-byte struct — and with a def seeded for
     * every cache npc that inline emptiness was ~8MB of the server's boot
     * footprint.
     */
    struct ToriRSServerNpcDefParam* params;
    int param_count;

    /*
     * Patrol route — LostCity's `defaultmode=patrol` plus `patrol1..patrolN`.
     *
     * A patrol is not a wander with a bigger radius. Hans walks a fixed ring
     * round the castle grounds and pauses at one corner of it, which is what
     * makes him findable: a wanderer of the same range is somewhere random in a
     * hundred tiles. The reference spells each waypoint
     * `<level>_<mapx>_<mapz>_<localx>_<localz>,<pause>`, so the absolute tile is
     * `mapx * 64 + localx`.
     *
     * Sized at 16 because the reference's longest route is ten and a route long
     * enough to need more is one an author should be splitting. Overflow is a
     * content error, not a truncation.
     *
     * Heap-allocated at the full TORIRSSERVER_NPC_PATROL_MAX on the first
     * `patrol<N>=` line (N decides the slot, so lines may arrive out of
     * order), NULL for the overwhelming majority of npcs that never patrol.
     */
    struct ToriRSServerNpcDefPatrol* patrol;
    int patrol_count;
    /** The mode an npc starts in and returns to. Only meaningful when
     *  `defaultmode_stated` is set; a `wanderrange` still implies wander, which
     *  is what every npc without a `defaultmode=` line gets. */
    int defaultmode;
    /**
     * Whether a block actually SAID `defaultmode=`.
     *
     * Needed because `TORIRSSERVER_NPCMODE_NONE` is zero, so "the block asked for
     * none" and "the block said nothing" were the same value, and
     * `ToriRSServer_WorldNpcDefaultMode` distinguished them with
     * `if( def->defaultmode != TORIRSSERVER_NPCMODE_NONE )`. That test can never be
     * true for `none`: every `defaultmode=none` line in the tree — 90-odd of
     * them, most of the Theatre of Blood roster among them — was a no-op, and
     * the npc silently kept the wander it was trying to turn off.
     *
     * It went unnoticed because the npcs that state it usually also state
     * `moverestrict=nomove`, which zeroes `wander_radius` at spawn and makes
     * the first branch answer NONE anyway. The ones that must MOVE cannot use
     * that cover, and they were the ones that broke: a Nylocas Matomenos walked
     * two tiles at the Maiden and was dragged back to its spawn tile by the
     * roam it had asked not to have.
     *
     * The parser's own comment already promised this: "a `defaultmode` the
     * engine silently ignored would give an npc the *wander* behaviour under a
     * config line saying it does something else — which is a config that reads
     * correct and behaves wrong, the worst outcome available here."
     */
    int defaultmode_stated;
};

/** Definition for an npc type, or NULL when the content tree has no block for
 *  it. Every caller must cope with NULL: a spawn is allowed to name an npc that
 *  no config describes, and gets engine defaults. */
const struct ToriRSServerNpcDef*
ToriRSServer_ContentNpc(int npc_id);

/** Engine defaults, which are OpenRune's NpcCombatDef.DEFAULT: 10 hitpoints,
 *  4-tick attacks, a 3-tick corpse, 25-tick respawn, human unarmed animations.
 *  Never NULL. */
const struct ToriRSServerNpcDef*
ToriRSServer_ContentNpcDefault(void);

/**
 * An authored `param=` row off an npc block, by param id.
 *
 * Returns 1 and writes `*out` when the block stated the param, 0 when it did
 * not — which is a different answer from "the value is 0", and the caller needs
 * both: `npc_param` reads this first (rank 1) and falls back to the cache
 * record's own param table (rank 0), then to the param's declared `default=`.
 *
 * A NULL def reports 0, so the caller does not branch twice.
 */
int
ToriRSServer_ContentNpcParam(
    const struct ToriRSServerNpcDef* def,
    int param_id,
    int32_t* out);

/* Obj bonuses are not repeated here: they live on `struct ToriRSServerObjInfo` in
 * torirs_server.h, beside the wearpos fields, because both come out of the same
 * one-pass decode of the obj config group. A second decode to build a parallel
 * table would cost a tenth of a second at boot and buy nothing. */

/* ------------------------------------------------------------------ */
/* Varp definitions                                                    */
/* ------------------------------------------------------------------ */

/*
 * A player variable's declaration, from a `.varp` config.
 *
 * The only field the engine acts on is `transmit`, and it is the one that
 * matters: a varp the *client's own CS2* reads has to reach the client, and one
 * that is purely server bookkeeping must not — sending it costs a packet per
 * change and, worse, invites the client to react to something it should not see.
 * LostCity spells that decision `transmit=yes` in a config file, so this does
 * too.
 *
 * `protect` and `scope` are carried but unread: this server has no protected
 * scripts and no persistence. They exist so a config shared with a LostCity
 * tree keeps its meaning rather than being quietly dropped.
 */
struct ToriRSServerVarpDef
{
    int varp_id;
    const char* symbol;
    int transmit;
    int protect;
    /** 0 temp, 1 perm. */
    int scope_perm;
    int clientcode;
    /**
     * `wholewrite=allow` — this varp may be written whole even though the cache
     * packs varbits into it.
     *
     * The escape hatch for docs/LOSTCITY_PORT_TRIAGE.md §7.5's class, and it is
     * declared in content because two readers need the same answer: sscompile
     * refuses the write without it, and `torirs_server_world.c` counts one at runtime
     * for the writers a compiler cannot see (a `::` cheat, C, a packet). See
     * `fields/varp.ini`.
     */
    int wholewrite_allowed;
    /** `wholeread=allow`: stated for the compiler; the runtime reads nothing. */
    int wholeread_allowed;
};

/** Declaration for a varp, or NULL when nothing declared it. An undeclared
 *  varp is server-only — the safe default, and the one that keeps the mock's
 *  own bookkeeping variables off the wire. */
const struct ToriRSServerVarpDef*
ToriRSServer_ContentVarp(int varp_id);

/* ------------------------------------------------------------------ */
/* Enums                                                               */
/* ------------------------------------------------------------------ */

/*
 * A LostCity `.enum`: a keyed table of `val=key,value` lines with declared
 * input and output namespaces.
 *
 * The mock uses one, for the gameframe layout — 24 slot/interface pairs that
 * were a literal table in C. Keeping the reference's shape rather than
 * inventing a `.gameframe` file means the next keyed table has an obvious home,
 * and that a LostCity `.enum` can be read here unchanged.
 *
 * Order is preserved. The gameframe is mounted in the order it is listed, and
 * the chatbox has to exist before anything writes to it.
 */
struct ToriRSServerEnumValue
{
    int key;
    int value;
    /** The output when the enum declares `outputtype=string`, else NULL. Owned
     *  by the def. `value` is meaningless for those entries — read the flag on
     *  the def, never the pointer, or an enum of empty strings looks like an
     *  enum of ints. */
    const char* text;
};

struct ToriRSServerEnumDef
{
    const char* symbol;
    enum ToriRSServerPackKind input_kind;
    enum ToriRSServerPackKind output_kind;
    /*
     * Whether each side is *text* rather than a number.
     *
     * `input_kind`/`output_kind` cannot carry this: they name the pack a side
     * resolves against, and both `int` and `string` resolve against no pack at
     * all, so both arrive as TORIRSSERVER_PACK_COUNT. The RuneScript `enum` opcode
     * has to know the difference because the output type decides which *stack*
     * it pushes onto — get it wrong and every later value in the script is read
     * off the wrong stack.
     */
    int input_is_string;
    int output_is_string;
    /** `default=`. What a key with no entry yields — 0 / "null" in the
     *  reference, and the reason a missing key is not an error. */
    int default_int;
    const char* default_text;
    /** Heap-owned. Growable: the cache's enum records has enums with
     *  more than a thousand values (max measured 1658), and a fixed 256-slot
     *  array was the reason ServerScript could not read those tables. */
    struct ToriRSServerEnumValue* values;
    int count;
    int capacity;
};

/** How many names this pack's table holds, i.e. one past the highest id. */
int
ToriRSServer_ContentSymbolCount(enum ToriRSServerPackKind kind);

/**
 * Whether this id was minted by content rather than named by the cache.
 *
 * Set per row as the name tables load. A record or var namespace's rows come
 * from the world's id table (pack/<world>/<ns>.pack): a bare (server-only)
 * row is minted; a pinned row is minted when the world states the cache's
 * gameval table of the namespace (`gameval_<ns>.memberpack` in its pack
 * revconfig's [statements]) and that table names no record of the id. That
 * is Jagex's own list of the records its cache holds: for loc, npc, obj, inv,
 * seq and spotanim it names every one. For varp, varbit and dbrow it names
 * fewer than the cache holds and nothing else the world states lists the
 * cache's ids, so the table is not read for them: their pinned rows read as
 * the cache's, as every pinned row does in a world that states no gameval
 * table (osrs1). An asset namespace's rows (interface, component, synth,
 * ...) come from the world's own pack file, which states every group the
 * world packs, cache or not: every row 0. Read by the world selftest's cache
 * loc counts.
 */
int
ToriRSServer_ContentSymbolIsMinted(
    enum ToriRSServerPackKind kind,
    int id);

/* ------------------------------------------------------------------ */
/* Identity kits                                                       */
/* ------------------------------------------------------------------ */

/**
 * An idk's `bodypart`, or -1 when the tree has no idk dump / the id is unknown.
 *
 * 0..6 are hair, jaw, torso, arms, hands, legs, feet on the male body and
 * 7..13 the same seven on the female one.
 */
int
ToriRSServer_ContentIdkBodypart(int idk_id);

/**
 * The appearance WEAR POSITION an idk occupies, or -1.
 *
 * Both bodies collapse onto the same seven positions -- the appearance array
 * has one "hair" slot whoever is wearing it -- which is the translation
 * `setidkit` needs and the reason this is not just the body part.
 */
int
ToriRSServer_ContentIdkWearpos(int idk_id);

/** Whether this kit belongs to the female body (`bodypart` 7..13). */
int
ToriRSServer_ContentIdkIsFemale(int idk_id);

/**
 * The equivalent kit on the body `gender` names (0 male, 1 female).
 *
 * Derived from the cache -- the Nth kit of a body part maps to the Nth kit of
 * the same part on the other body -- rather than from the reference's two
 * hand-written translation tables, which a cache bump would invalidate in
 * silence. Returns the input unchanged when it is already on that body, and -1
 * when the id names no kit.
 */
int
ToriRSServer_ContentIdkForGender(int idk_id, int gender);

/** An enum by name, or NULL. */
const struct ToriRSServerEnumDef*
ToriRSServer_ContentEnum(const char* symbol);

/**
 * An enum by the id the `enum` namespace gives its name, or NULL.
 *
 * This is the lookup RuneScript needs and the C consumers do not: a compiled
 * script carries the *number* tools/ss_allocate.py assigned, never the name. The
 * two lookups are the same table read two ways rather than two tables.
 */
const struct ToriRSServerEnumDef*
ToriRSServer_ContentEnumById(int enum_id);

/* ------------------------------------------------------------------ */
/* Loc definitions (doors, gates, stairs)                              */
/* ------------------------------------------------------------------ */

struct ToriRSServerLocDef
{
    int loc_id;
    const char* symbol;
    /**
     * A `category` id, resolved through `pack/<rev>/category.pack`, or -1.
     *
     * This was a private two-valued door enum (`TORIRSSERVER_LOC_CATEGORY_DOOR_CLOSED`
     * / `_OPENED`) until 2026-08-02, and the enum was wrong in the way that is
     * worst: it *aliased* onto the real namespace. Its values were 1 and 2, which
     * are `weapon_staff` and — nothing yet, but the next crawl could name it — so
     * handing it to `SSVM_ProviderGetByTrigger` as a category would have bound
     * every door in the game to a weapon's scripts. `interaction_category` in
     * `torirs_server_world.c` answered -1 for locs rather than risk it, and that -1 was
     * the whole reason `[oploc1,_door_closed]` could not bind.
     *
     * It is one id space now: the cache's own opcode 61 for the 8,407 records
     * that state one, and ids from `content.ini`'s `server_base` for concepts the
     * cache does not group (`door_closed` is 8192). Read it through
     * `ToriRSServer_LocCategory`, which applies the overlay-then-cache order; this
     * field is only the overlay's half.
     */
    int category;
    /** `param=next_loc_stage,<symbol>`: what this loc becomes when used. -1
     *  when it has none, which makes the op a no-op rather than a crash. */
    int next_loc_stage;
};

/*
 * A `.loc` block's `op1=`..`op5=` are deliberately NOT a field here.
 *
 * They go straight to `ToriRSServer_SceneLocOpOverlay` as they are parsed, because
 * the only reader is `ToriRSServer_SceneLocOp` and `torirs_server_scene.c` is the half of
 * the server that knows nothing about a content tree — `collision_doors_test`
 * links it against the cache alone. Storing them here and having the scene pull
 * them back out would reverse that, for no gain: nothing else asks a loc def
 * what its ops are.
 */

const struct ToriRSServerLocDef*
ToriRSServer_ContentLoc(int loc_id);

/** The authored loc defs by position, NULL past the end. For the callers that
 *  have to walk every one of them — `ToriRSServer_LocCategoryMembers` counts the
 *  overlay's rows the way it counts the cache's. */
const struct ToriRSServerLocDef*
ToriRSServer_ContentLocAt(int index);

/* ------------------------------------------------------------------ */
/* Map spawns (.spawn text, or the server cache's mapspawns index)      */
/* ------------------------------------------------------------------ */

/* struct ToriRSServerMapNpcSpawn and struct ToriRSServerMapObjSpawn are
 * torirs_spawn_text.h's: the one `.spawn` parser fills them, here and in the
 * server's packer. */

/** The world-event names `.spawn` sections are tagged with, by index; NULL past
 *  the end. Fixed once the content has loaded. */
const char*
ToriRSServer_ContentEventName(int index);

/** Every npc spawn in the tree, in file order. */
const struct ToriRSServerMapNpcSpawn*
ToriRSServer_ContentNpcSpawns(int* count);

/**
 * What the cache's param records declares param `param_id`'s value to be, as the
 * cache's own one-character type code, or 0 when nothing declares it.
 *
 * Only `'s'` is a string. Every other letter is an integer of some flavour —
 * `i` plain, `d` a coord, `o` an obj, `1` a boolean — and the VM has one int
 * stack for all of them. The distinction is the whole reason the `*_param`
 * opcodes are marked `runtime_typed`.
 */
char
ToriRSServer_ContentParamType(int param_id);

const struct ToriRSServerMapObjSpawn*
ToriRSServer_ContentObjSpawns(int* count);

/* ------------------------------------------------------------------ */
/* Loading                                                             */
/* ------------------------------------------------------------------ */

/**
 * Read the tree's symbols and every grammar the server still reads as text
 * (constants, enums, varps, objs, invs, spawns, maps, params, structs). When
 * `pack` is bound to a server cache (ToriRSServer_ServPackCache), the spawns
 * come from its mapspawns index instead and no `.spawn` text is read
 * (ToriRSServer_ContentLoadSpawnsFromCache, ToriRSServer_ContentSpawnsRefused).
 *
 * npc and loc definitions are NOT read here: they come from the server pack
 * alone, `ToriRSServer_ContentLoadPack`, which runs after this (it needs the
 * symbols and the registers this loads) and seeds every npc def from what this
 * leaves in `ToriRSServer_ContentNpcDefault()`.
 *
 * Returns the number of symbols read, or 0 when `dir` does not exist.
 */
int
ToriRSServer_ContentLoad(
    const char* dir,
    struct RSCache_ServerPack* pack);

/**
 * The symbol tables alone (the first half of ToriRSServer_ContentLoad): the
 * register, each namespace's `id=name` index, the renames, the world's own groups
 * and the components, validated. Frees what was loaded before. For a reader of names
 * that needs no server pack: a save resolving its varps by name. Returns the
 * number of symbols read.
 */
struct ToriRSServerKindRecords;
/** The identity kits' body parts from records already read (ids ascending),
 *  by idk slot (torirs_server_idslot.h); replaces the table. Returns the kits
 *  that state a body part. ToriRSServer_ContentIdkSlotsUsed is the table's
 *  length: one per id up to the highest client-range kit, one per server-only
 *  kit. */
int
ToriRSServer_ContentIdkLoadRecords(const struct ToriRSServerKindRecords* records);
int
ToriRSServer_ContentIdkSlotsUsed(void);

int
ToriRSServer_ContentLoadSymbols(const char* dir);

/**
 * The npc and loc definitions, from the server pack (`torirs_server_servpack.h`).
 *
 * **Call after `ToriRSServer_ContentLoad`, `ToriRSServer_NpcInfoLoad` and
 * `ToriRSServer_LocInfoLoad`.** Each npc def is seeded from the built-in numbers,
 * the pack's `[default]` band over them, and the record's own params
 * (`ToriRSServer_NpcInfo`); then its band is applied through the register
 * bindings. Each loc band fills its def and the loc param table; the loc
 * records' categories and ops (`ToriRSServer_LocInfo*`) fill the rest.
 *
 * Returns 0, or -1 after a report: the pack has no `[default]` band, an archive
 * does not validate, a band does not decode whole, or the registers disagree
 * with the bindings. Every one of those is a boot failure — the server has no
 * other source for these records.
 */
int
ToriRSServer_ContentLoadPack(struct RSCache_ServerPack* pack);

void
ToriRSServer_ContentFree(void);

/**
 * Live reload of one config kind (docs/serverpack.md "The hot-reload contract"
 * section 5), from a pack the caller opened and holds under its shared lock.
 * Each checks the whole kind first -- every client record decodes, every band
 * (and npc's `[default]`) decodes whole -- and touches nothing when it does not:
 * 0 with the reason in `why`. Then the kind's records AND bands are replaced the
 * way the boot loads them, and 1 is returned (`why` set to a note when a band
 * reported a content error while being applied; the table is replaced anyway).
 *
 *   loc: ToriRSServer_LocInfo*, the scene's raw records, the loc defs, their
 *        categories and the scene's op overlays.
 *   npc: ToriRSServer_NpcInfo*, `[default]` (in place) and the npc defs. The
 *        old def array is RETIRED: the caller re-points every npc's `def` and
 *        then calls ToriRSServer_ContentNpcRetiredFree.
 *   obj: ToriRSServer_ObjInfo* and the requirement rows the obj bands write.
 *
 * Call only at a tick boundary (no script is mid-instruction).
 */
int
ToriRSServer_ContentReloadLocs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size);

int
ToriRSServer_ContentReloadNpcs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size);

void
ToriRSServer_ContentNpcRetiredFree(void);

int
ToriRSServer_ContentReloadObjs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size);


/**
 * Merge every `.spawn` file the list `list` (a world's spawn.packsources)
 * names, in its order, each relative to `content_dir`, into the spawn tables,
 * then apply
 * the edited lane's `-name x z level` suppression rows
 * (docs/MAPED_DESIGN.html #placement): every spawn of that npc/obj on that
 * tile and level is removed, once, after the last file merged. A tree with no
 * `-` rows loads exactly as before. ToriRSServer_ContentLoad calls this after
 * the packs when it boots from today's server pack (never over a server
 * cache: ToriRSServer_ContentLoadSpawnsFromCache); a test may call it alone on a tree whose rows use the `#<id>`
 * escape, which needs no pack. Returns the number of spawns suppressed.
 */
int
ToriRSServer_ContentLoadSpawns(
    const char* content_dir,
    const char* list);

/**
 * The spawn tables from the server cache's `mapspawns` index
 * (torirs_mapspawns.h; written by `torirspack build`) instead of the `.spawn`
 * text: what ToriRSServer_ContentLoad calls in place of
 * ToriRSServer_ContentLoadSpawns when the server boots from a server
 * cache (TORIRSSERVER_SERVER_CACHE). Reads no `.spawn` file.
 *
 * Fills exactly what the text loader fills, in the same order: the npc roster
 * and the obj list as the text loader merges them (rows put back at their
 * stored order), the event names interned in the order the build met them
 * (an index already interned keeps its slot, as a second text load would),
 * and one per-file record per .spawn file the build read, holding that file's
 * surviving rows. The spawn tables and per-file records present before the
 * call are freed first.
 *
 * The index holds the rows AFTER the suppressions and no `-name` rows, so the
 * tables it fills cannot take a live reload of one file's text:
 * ToriRSServer_ContentReloadSpawnFiles refuses while they are loaded.
 *
 * Returns the spawns the build's suppressions removed (what the text loader
 * returns), or -1, with a content error, when the cache has no `mapspawns`
 * index or it does not decode (the tables are then empty). `cache` is an open server cache (ToriRSServer_ServCacheOpen,
 * torirs_server_servcache.h); the index's two groups are found by name
 * (TorirsPack_FindNamedGroup).
 */
struct ToriRSServerCache;

int
ToriRSServer_ContentLoadSpawnsFromCache(struct ToriRSServerCache* cache);

/** The world `cache` was built for: its stamp's pack revconfig stem
 *  (`pack_revconfig_<world>`), into `out`. Its lists and tables are
 *  `<content>/pack/<world>/`. 0, `out` empty, when the stamp names none. */
int
ToriRSServer_ServCacheWorld(
    const struct ToriRSServerCache* cache,
    char* out,
    size_t cap);

/**
 * 1 when the last ToriRSServer_ContentLoad was over a server cache
 * (ToriRSServer_ServPackCache) whose mapspawns index it refused -- missing,
 * or undecodable. The boot refuses
 * then (torirs_server_boot.c): content errors alone do not stop a boot, and a
 * world with no spawns, or with the text's in place of the cache's, is not the
 * world the cache describes. Cleared by ToriRSServer_ContentFree.
 */
int
ToriRSServer_ContentSpawnsRefused(void);

/** 1 when the boot's server cache is a world's whose own name tables
 *  (pack/<world>/<ns>.pack, as its server pack names them) this content
 *  lacks: the boot stops rather than run world-less. */
int
ToriRSServer_ContentWorldTablesRefused(void);

/**
 * Is this tile in a multi-combat zone? — `maps/multiway.csv`, the reference's
 * `GameMap.isMulti`.
 *
 * Answers 0 for every tile when the file is absent, which is the same answer the
 * reference gives (`if (fs.existsSync(...))` — no file, empty set). A tree
 * without the data therefore behaves as single-way everywhere rather than
 * failing to boot, and that is the safe direction: single-way is the more
 * restrictive rule.
 */
int
ToriRSServer_ContentMultiway(
    int x,
    int z,
    int level);

/**
 * Is a copy of the template square holding this tile single-way? —
 * `maps/instance_singleway.csv`. Asked of an instance tile's SOURCE tile; see
 * ToriRSServer_TileMultiway.
 */
int
ToriRSServer_ContentInstanceSingleway(
    int x,
    int z);

/** Diagnostics: what the last load rejected. Zero means the tree is clean. */
int
ToriRSServer_ContentErrorCount(void);

/**
 * Report a rejected config line from *another* reader, counting it here.
 *
 * `torirs_server_db.c` reads `.dbtable`/`.dbrow` and has to fail the same way this file
 * does, or a tree with a broken dbrow starts anyway and the fight is quietly
 * wrong. One counter, one prefix, one exit status.
 */
void
ToriRSServer_ContentReportError(
    const char* fmt,
    ...);

#endif
