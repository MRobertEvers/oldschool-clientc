#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_BOOT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_BOOT_H

#include <stddef.h>

/*
 * Bringing the server's static data up, in the one order that works.
 *
 * This exists because the order is load-bearing and was previously spelled out
 * only as a comment in main(). Three examples, all of which fail silently
 * rather than loudly when reversed:
 *
 *   - the content tree seeds combat bonuses from params the *cache* loaders
 *     decoded, so loading content first yields npcs with no bonuses — which
 *     reads as a combat-formula bug, not a load-order one;
 *   - ToriRSServer_IdsResolve looks names up in packs the content load installed,
 *     so running it first leaves every engine-addressed id at -1;
 *   - the bank resolves its container by an id those two steps produced.
 *
 * One caller got this right by construction. A second caller — an in-process
 * host — would have had to get it right by copying, which is how load orders
 * drift. So it is a function, and there is exactly one of it.
 */

struct ToriRSServerBootConfig
{
    /** Cache the config decoders and the scene read from. */
    const char* cache_dir;
    /** That cache's revision (oldschool, dat2): TORIRSSERVER_CACHE_REVISION,
     *  the environment's or the header's. Every decoder opens the cache with
     *  the profile it names (ToriRSServer_CacheProfile). */
    int cache_revision;
    /** The LostCity-shaped content tree. */
    const char* content_dir;
    /** Compiled script pack. Defaults to the boot world's `[sources] scripts`
     *  (ToriRSServer_BootWorldRevconfig, ToriRSServer_PackRevconfigSource). */
    const char* script_dir;
    /** Tile a session logs in on, and respawns at. */
    int home_x;
    int home_z;
    /**
     * Tile a character with no save file starts on -- Tutorial Island.
     *
     * Read exactly once per account, by the login that finds no save. Set it
     * to `home_x`/`home_z` to opt a world out of the tutorial; content reads
     * back "am I standing on the island?" rather than any flag.
     */
    int tutorial_home_x;
    int tutorial_home_z;
};

/**
 * Defaults, with the TORIRSSERVER_* environment overrides applied.
 *
 * `cache_dir` / `content_dir` / `script_dir` point into static storage owned by
 * this module, so the config may be copied but must not outlive the process.
 */
void
ToriRSServer_BootDefaults(struct ToriRSServerBootConfig* config);

/** The content tree the server reads: TORIRSSERVER_CONTENT, else
 *  OSRS-Content/osrs-content from the repo root or from src/. */
const char*
ToriRSServer_BootContentDir(void);

/** The boot world's pack revconfig into `out`: the server revconfig's
 *  pack_revconfig when one was named (TORIRSSERVER_SERVER_REVCONFIG), else the
 *  tree revision's, `<content>/pack/<rev>/pack_revconfig_<rev>.ini` (meta.ini
 *  [cache] rev_name). 0, `out` empty, when the tree names no revision. */
int
ToriRSServer_BootWorldRevconfig(
    const char* content_dir,
    char* out,
    size_t cap);

/** `[sources] <key>` of the pack revconfig `revconfig` (only that file, not
 *  its includes), resolved against the file's folder. 1, or 0 with `out`
 *  empty when the file does not read or states no such key. */
int
ToriRSServer_PackRevconfigSource(
    const char* revconfig,
    const char* key,
    char* out,
    size_t cap);

/** `ToriRSServer_BootLoad`'s refusal: the server pack is missing, or
 *  one of its archives does not validate. The server has no other source for
 *  its npc and loc records, so a caller must not start the world. */
#define TORIRSSERVER_BOOT_NO_PACK (-1)

/**
 * Run every loader, in order. Returns the number of content errors — non-zero
 * means the server will address something that does not exist, which is not
 * fatal but is never what anyone wanted — or TORIRSSERVER_BOOT_NO_PACK, which
 * is: the message names the command that builds the pack, and nothing past the
 * pack loaders ran.
 */
int
ToriRSServer_BootLoad(const struct ToriRSServerBootConfig* config);

/**
 * The wire this world speaks: `wire`, or for a server cache built with
 * `[ids] wide` (the booted profile's, ToriRSServer_ResolveProfiles) the
 * revision derived from it for that set (ToriRSServer_WireForWideIds:
 * osrs243.<set>). NULL after a refusal on stderr when `wire` has no such
 * revision, or is a derived wire whose set is not the cache's. Call after
 * ToriRSServer_BootLoad.
 */
struct ToriRSServerWire;
const struct ToriRSServerWire*
ToriRSServer_BootWire(const struct ToriRSServerWire* wire);

/**
 * Load every config record and the content tree's non-config data, from the
 * server pack (`ToriRSServer_ServPackDir(content_dir, cache_dir)`; `cache_dir`
 * may be NULL). The one load both the
 * server and the `ToriRSServer_Pack` validator run. Returns 0, or
 * TORIRSSERVER_BOOT_NO_PACK after naming the fix.
 */
int
ToriRSServer_BootLoadContent(
    const char* content_dir,
    const char* cache_dir);

/** Release everything ToriRSServer_BootLoad allocated. */
void
ToriRSServer_BootFree(void);

/** The origin zone for a home tile. Derived rather than configured — two
 *  numbers that have to agree are one number. */
static inline int
ToriRSServer_BootZone(int home_tile)
{
    return home_tile >> 3;
}

/* torirs_server_botrun.c: a party of sessionless bots driven by an agent
 * process (`torirsserver --botrun ...`). Returns the process status. */
struct ToriRSServer;
int
ToriRSServer_BotRun(
    struct ToriRSServer* srv,
    const struct ToriRSServerBootConfig* config,
    int argc,
    char** argv);

/**
 * `torirsserver --scriptrun <test.lua> [--bots N] ...`: botrun's sessionless
 * party, each bot running a quest-driver test on its own Lua state in this
 * process, api.drive bound to the server directly (torirs_server_scriptrun.c).
 * Returns the process exit status.
 */
int
ToriRSServer_ScriptRun(
    struct ToriRSServer* srv,
    const struct ToriRSServerBootConfig* config,
    int argc,
    char** argv);

#endif
