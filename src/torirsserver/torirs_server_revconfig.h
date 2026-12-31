#ifndef TORIRSSERVER_REVCONFIG_H
#define TORIRSSERVER_REVCONFIG_H

/*
 * The server revconfig: `server_revconfig_<rev>.ini`, the one file that states
 * a world's server rules for a revision (docs/PACK_REVCONFIG.md, "The three
 * revconfigs"). It lives beside the pack revconfig it serves, in
 * `<content>/pack/<rev>/`, and tools/pack_revconfig_init.py writes both.
 *
 *   ; server_revconfig_osrs243.ini
 *   [server]
 *   pack_revconfig = pack_revconfig_osrs243.ini  ; relative to this file's directory
 *   wire = osrs243                               ; the bytes the world writes (--rev)
 *
 *   [logout]
 *   no_connection_ticks = 500
 *   no_response_ticks = 500
 *
 *   [login]
 *   check_crcs = 0
 *
 * `TORIRSSERVER_SERVER_REVCONFIG=<path>` names it. Unset or empty, nothing here
 * runs and the server behaves exactly as before: the wire from `--rev` /
 * TORIRSSERVER_REV, the logout clocks from the client's revconfig
 * (ToriRSServer_LogoutClocksLoad), and no login CRC check.
 *
 * Set, it needs TORIRSSERVER_SERVER_CACHE: the boot loads the pack revconfig
 * the file names through rscache (RSCache_PackRevLoad, which owns that
 * format) and refuses a server cache whose stamp carries another layout hash,
 * naming both. A key this file states beats the old source of the same rule,
 * and the boot says, once, which file each rule came from.
 *
 * The grammar is strict, because a misspelt rule that is silently ignored is
 * a world that runs a rule nobody wrote: `[section]`, `key = value`, `;` or `#`
 * comments (also after a value, behind whitespace). An unknown section, an
 * unknown key, a key stated twice or a value that does not read is an error
 * naming the file, the line and the key; so is a missing `pack_revconfig` or
 * `wire`. The [logout] keys and [login] are optional: unstated, the rule comes
 * from where it always has.
 *
 * Every whole-file rule is the server's: this module, not rscache, knows them.
 */

#include <stddef.h>
#include <stdint.h>

#define TORIRSSERVER_REVCONFIG_ENV "TORIRSSERVER_SERVER_REVCONFIG"
/* Where the pair's compiled scripts were read from when the build was told
 * (torirspack build --scripts-dir): the layout's `[sources] scripts` is read
 * from there too, so the layout hash is the build's. Unset: as stated. */
#define TORIRSSERVER_SCRIPTS_DIR_ENV "TORIRSSERVER_SCRIPTS_DIR"
/** The file's name is this prefix, the revision, and `.ini`. It sits in
 *  `<content>/pack/<rev>/` beside the pack revconfig, but no cache is built
 *  from it: the server cache's inputs leave it out (torirs_pack_inputs.c,
 *  TorirsPackInputs_IsCacheInput), so a change of rules is not a stale cache. */
#define TORIRSSERVER_REVCONFIG_FILE_PREFIX "server_revconfig_"

struct ToriRSServerRevconfig
{
    /** The file, as named. */
    char path[1024];
    /** [server] pack_revconfig, resolved against the file's directory (an
     *  absolute value is kept as written). */
    char pack_revconfig[2048];
    /** [server] wire: a wire name (torirs_server_wire.h); checked by the boot,
     *  not the parser. */
    char wire[32];
    /** [logout], in ticks; 0 when the file does not state the key. */
    int32_t no_connection_ticks;
    int32_t no_response_ticks;
    /** [login] check_crcs: 1 on, 0 off (also when unstated). */
    int check_crcs;
    int check_crcs_stated;
    /** The layout hash of `pack_revconfig` (RSCache_PackRevConfig.hash),
     *  set by ToriRSServer_RevconfigBoot. */
    uint64_t layout_hash;
};

/** TORIRSSERVER_SERVER_REVCONFIG, or NULL when it is unset or empty. */
const char*
ToriRSServer_RevconfigEnv(void);

/**
 * Parse a server revconfig's `text` (`length` bytes) read from `path`. 1 with
 * `out` filled, or 0 with `err` naming the file, the line and what is wrong.
 * No file is opened: the pack revconfig is only resolved, not read.
 */
int
ToriRSServer_RevconfigParse(
    const char* path,
    const char* text,
    size_t length,
    struct ToriRSServerRevconfig* out,
    char* err,
    size_t err_size);

/**
 * The boot's step, before anything else is read: with
 * TORIRSSERVER_SERVER_REVCONFIG set, read and parse the file, check its wire
 * name, and load the pack revconfig it names for its layout hash. 1 when
 * there is nothing to do or all of it held (the file is then the process's,
 * ToriRSServer_Revconfig), 0 after printing why the server refuses to boot.
 * Idempotent.
 */
int
ToriRSServer_RevconfigBoot(void);

/** The process's server revconfig, NULL when none was given. */
const struct ToriRSServerRevconfig*
ToriRSServer_Revconfig(void);

/** The file's name for log lines: its basename. */
const char*
ToriRSServer_RevconfigName(const struct ToriRSServerRevconfig* rc);

/**
 * The server cache's stamp against the pack revconfig the server revconfig
 * names: 1 when `layout_hash` is that revconfig's, else 0 after a line that
 * starts with `refusal` and names both hashes and all three files. 1 with no
 * server revconfig.
 */
int
ToriRSServer_RevconfigLayoutCheck(
    uint64_t layout_hash,
    const char* server_cache_dir,
    const char* refusal);

/**
 * A reload's form of ToriRSServer_RevconfigLayoutCheck: the pack revconfig
 * the server revconfig names is read AGAIN and the rebuilt cache is held to
 * it as it is now. An editor's RUN on a world regenerates that file before it
 * builds (a world's own square or record is a new pack line), so the hash the
 * boot read refused every pair such a RUN built. When the file moved, the
 * process takes its new hash (and says so). 0 after a line that starts with
 * `refusal` when the file does not load now or the cache was built from
 * another layout. 1 with no server revconfig.
 */
int
ToriRSServer_RevconfigLayoutCheckNow(
    uint64_t layout_hash,
    const char* server_cache_dir,
    const char* refusal);

/** For a test: make `rc` (a parsed file, layout_hash set by the test) the
 *  process's server revconfig without the boot's file and pack-revconfig
 *  reads. */
void
ToriRSServer_RevconfigInstall(const struct ToriRSServerRevconfig* rc);

/** For a test: forget the process's server revconfig. */
void
ToriRSServer_RevconfigReset(void);

#endif
