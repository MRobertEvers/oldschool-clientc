#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_SAVEFILE_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_SAVEFILE_H

/*
 * The save directory and how a file in it is named and written.
 *
 * Split out of torirs_server_save.c so that a process with no world can keep
 * the same files: io_server's sign-in gate reads and writes the account
 * records (torirs_server_auth.h) under the same names, in the same directory,
 * with the same atomic write. Nothing here knows what a player is.
 *
 *   <TORIRSSERVER_SAVES, default "saves">/
 *     <name>.ini                 the character (torirs_server_save.h)
 *     accounts/<name>.ini        the player account: password and privileges
 *     names/<name>               a display name set on Tutorial Island, and the
 *                                account (its save name) that holds it
 *     reports/<name>/            the bug and abuse reports that account sent,
 *                                for staff (torirs_server_reportfile.h)
 *     accounts.sqlite            web logins for io_server's sign-in gate (a
 *                                separate account, not a player), invites,
 *                                hiscores, history: the account server's
 *                                (accountserver/account_db.h)
 *     gate/<name>.ini            before accounts.sqlite: a web login, and
 *     gate/invites/<code>.ini    an invite; imported once, read no more
 *     gate/gate.key              the key the gate's ticket is signed with
 */

#include <stddef.h>
#include <stdio.h>

/** TORIRSSERVER_SAVES, or "saves". */
const char*
ToriRSServer_SaveDir(void);

/**
 * The file name a login name saves under: `[a-z0-9_]`, or "" when nothing is
 * left. Uppercase folds, `-` and space become `_`, everything else is dropped.
 * The character save and the account record share it, so one name is one
 * character is one password -- and two spellings that sanitise alike ARE the
 * same account.
 */
void
ToriRSServer_SaveFileName(
    const char* display_name,
    char* name,
    size_t cap);

/**
 * Where this process keeps a player's save. Returns a pointer to static
 * storage.
 *
 * The name is sanitised to `[a-z0-9_]` — it comes off the login screen, so it
 * is attacker-controlled, and a name of `../../etc/passwd` must not become a
 * path. An empty result means the name was unusable and nothing should be
 * written.
 *
 * `<save dir>/<name>.ini`, the save itself -- except in a world that leases
 * its characters from the account server, which keeps the save of
 * every character it holds in a directory of its own
 * (ToriRSServer_SaveSetCharacterDir) and hands it back at logout.
 */
const char*
ToriRSServer_SavePath(const char* display_name);

/**
 * `<save dir>/<name>.ini` whatever this process's character directory: the
 * account server's copy, the one a login is handed. Static storage;
 * "" for an unusable name.
 */
const char*
ToriRSServer_SaveCanonicalPath(const char* display_name);

/**
 * From now on ToriRSServer_SavePath answers `<dir>/<name>.ini`: a world's
 * held saves (accountserver/account_server.h). NULL goes back to the save
 * directory. Once, at boot, before any path is asked for.
 */
void
ToriRSServer_SaveSetCharacterDir(const char* dir);

/** The directory ToriRSServer_SaveSetCharacterDir set, or NULL. */
const char*
ToriRSServer_SaveCharacterDir(void);

/**
 * Where a login name's account record lives: `<save dir>/accounts/<name>.ini`,
 * the same sanitised name ToriRSServer_SavePath uses, so a password and a
 * character are keyed identically. Static storage; "" for an unusable name.
 * See torirs_server_auth.h.
 */
const char*
ToriRSServer_AccountPath(const char* display_name);

/**
 * Where a web login for the sign-in gate lived before the account database:
 * `<save dir>/gate/<name>.ini`, sanitised the same way. Only the database's
 * one-time import reads it (accountserver/account_db.h). Static storage; "" for
 * an unusable name.
 */
const char*
ToriRSServer_GateAccountPath(const char* name);

/**
 * Replace `path` with `text`, the way a save is written: the directory is
 * created, the text goes to `<path>.tmp`, and the temp is renamed over the
 * file, so a crash leaves the old file or the new one and never half of
 * either. Returns 1 on success; a failure is reported on stderr.
 */
int
ToriRSServer_SaveWriteText(
    const char* path,
    const char* text);

/** `mkdir -p` the directory `path` is in; the save directory when it names none. */
void
ToriRSServer_SaveMkdirParent(const char* path);

/**
 * Create `path` for writing (binary) only if it does not exist yet: fopen's
 * "wbx", which msvcrt.dll -- the C runtime of the repository's MinGW
 * toolchains and of Windows XP -- does not know, so there every such fopen
 * failed. NULL when the file exists or cannot be made.
 */
FILE*
ToriRSServer_SaveCreateExclusive(const char* path);

/** Rename `temp` over `path`, replacing it atomically (MoveFileEx on Windows,
 *  whose rename() refuses an existing destination). 0 on success. */
int
ToriRSServer_SaveReplace(
    const char* temp,
    const char* path);

/**
 * Which account holds the display name `name`, as its save name, into
 * `owner`. 1 when one does: the account that set it (`names/<name>`), or
 * the account whose login name it is -- a save or an account record under
 * that name -- since every account shows its login name until it sets
 * another. 0 when the name is free. `name` must sanitise to something
 * (ToriRSServer_SaveFileName).
 */
int
ToriRSServer_DisplayNameOwner(
    const char* name,
    char* owner,
    size_t cap);

/**
 * Reserve the display name `name` for the account saved as `account`. 1 when
 * it is the account's now (or already was); 0 when another account holds it
 * (or, asked of the account server, nothing answered). The
 * reservation is an exclusive create, so of two worlds asking at once one
 * wins.
 */
int
ToriRSServer_DisplayNameClaim(
    const char* name,
    const char* account);

/** Give up the reservation of `name`, when `account` is the one holding it. */
void
ToriRSServer_DisplayNameRelease(
    const char* name,
    const char* account);

/**
 * Where the three calls above are answered. Unset, by the files here
 * (`<save dir>/names/`, the ...File functions) -- a development world, the
 * embedded world, the tests. A world that leases its characters points them
 * at the account server (accountserver/account_client.h), which owns the
 * registry, so two worlds cannot hand one name to two accounts. That is a
 * wait on the tick, paid when a player names their character: a direct call
 * when the world hosts the server, a loopback request when it does not.
 */
struct ToriRSServerDisplayNames
{
    int (*owner)(const char* name, char* owner, size_t cap);
    int (*claim)(const char* name, const char* account);
    void (*release)(const char* name, const char* account);
};

void
ToriRSServer_DisplayNamesUse(const struct ToriRSServerDisplayNames* names);

/** The registry's own files: what the account server answers with. */
int
ToriRSServer_DisplayNameOwnerFile(
    const char* name,
    char* owner,
    size_t cap);

int
ToriRSServer_DisplayNameClaimFile(
    const char* name,
    const char* account);

void
ToriRSServer_DisplayNameReleaseFile(
    const char* name,
    const char* account);

#endif
