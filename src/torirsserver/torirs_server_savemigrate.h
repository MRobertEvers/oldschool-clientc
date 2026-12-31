#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_SAVEMIGRATE_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_SAVEMIGRATE_H

/*
 * The one-shot save migration: every player save in a saves directory
 * rewritten from the id form (`[varps] 6402 = 1`, `0 = 995 125000`) to the
 * name form (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"), through the
 * real loader and writer.
 *
 *   torirsserver --migrate-saves <saves dir> [--dry-run] [--force]
 *   torirsserver --compare-saves <dir a> <dir b>
 *
 * Per save: its name is printed first (so an assert inside the loader names
 * it); it is loaded as a login loads it; written to `<save>.migrating` beside
 * it; that is loaded again and compared field for field with what the
 * original loaded as, and written a second time and compared byte for byte
 * with the first write. Only when all of that holds is the original's bytes
 * kept under `<saves>/pre-names-migration/` and the new file renamed over it.
 * A save that does not load whole (the reader stopped early, a line it could
 * not read), or whose round trip differs, is left byte for byte as it was and
 * reported: the server's loader still reads the id form, so that save loads
 * at the next login exactly as it does today.
 *
 * Which files are saves: `<saves>/<name>.ini` (the account server's copies)
 * and `<saves>/worlds/<world>/<name>.ini` (the copies a world held when it stopped,
 * which it hands back at its next start). Everything else -- accounts/,
 * gate/, oauth/, names/, history/, recordings/, snapshots/, checkpoints/,
 * the sqlite databases, service.key, the spools -- is skipped and counted.
 *
 * When every save has been read, `<saves>/save-format.txt` records that the
 * directory is in the name form (and names the saves left as they were), and
 * a later run (every start of a deployed world runs one, before any server:
 * torirsd.ini `[before.migrate_saves]`, src/daemon/torirsd.c) stops at it
 * before loading any content. `--force` runs past it; `--dry-run` writes
 * nothing under the saves directory and prints the same report. A run cut
 * short leaves every save either as it was or whole in the new form; the
 * next run removes its `.migrating` leftovers and carries on.
 *
 * The process's own TORIRSSERVER_SAVES is pointed at a scratch directory
 * under $TMPDIR (removed at the end; TORIRS_MIGRATE_KEEP_SCRATCH=1 keeps it,
 * with each save's first and second writes, for reading a failure).
 *
 * `--compare-saves` loads every save of <dir a> and the save of the same path
 * under <dir b> and compares the two loaded players as the migration does:
 * how a test shows that a migrated save loads as its original did.
 */

struct ToriRSServer;
struct ToriRSServerBootConfig;

/**
 * Before anything boots: read the arguments, stop at a current marker, and
 * point TORIRSSERVER_SAVES at a scratch directory so nothing the boot or the
 * world writes lands in the saves being migrated. Returns -1 to go on and
 * boot, otherwise the exit status (0: nothing to do, 2: usage).
 */
int
ToriRSServer_SaveMigratePrepare(
    int argc,
    char** argv);

/** The migration (or the comparison), once content and scripts are loaded.
 *  Returns the exit status: 0 when every save migrated or was already
 *  current, 1 when any failed. */
int
ToriRSServer_SaveMigrateRun(
    struct ToriRSServer* srv,
    const struct ToriRSServerBootConfig* config);

#endif
