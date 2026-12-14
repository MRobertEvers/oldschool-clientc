#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_WATCH_SET_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_WATCH_SET_H
/*
 * The changed set: exactly which content files changed since the session's
 * current generation, so a Submit's build is told what to read instead of
 * finding out by walking the tree (the development store's "change-driven"
 * part; src/devstore/devstore.h, struct DevStore_Request).
 *
 * Where the paths come from while an editor server runs:
 *   - its own saves (torirs_maped_build.c jobs_note_saved: the file each
 *     saved document lives in), the journal. A Submit saves and then builds
 *     at once, before the watcher's event for that save could arrive;
 *   - the content-tree watcher (torirs_maped_watch.c): every file another
 *     program wrote, made, removed or renamed (a VS Code save before a
 *     debugger launch). An event the watcher lost (an overflowed buffer, a
 *     folder made, removed or renamed: its files are not named) makes the set
 *     LOST.
 * What changed while no editor server ran is not this set's: the store keeps
 * the stamps of the current generation, and the first build of an open asks
 * it to compare (DEVSTORE_REQUEST_CATCH_UP) -- once per open, never per
 * Submit. A lost set asks the same of its next build, rather than miss a file.
 *
 * A Submit takes the set (Take empties it), then Commits it (the build
 * published a generation or changed nothing: the paths are in the current
 * generation now) or Returns it (failed, cancelled: owed to the next Submit,
 * with the catch-up it still owed). A path noted while a build runs belongs
 * to the next set.
 *
 * Paths are content-relative with '/' separators. A name starting with '.'
 * (in any folder) is not content, nor is one ending in ".tmp" (a save's
 * temporary file, renamed into place): neither is kept.
 *
 * Compiled as its own unit (MAPED_SERVER_SRCS, src/maped/changes.mk) and
 * alone into its test (test-maped-changeset).
 */

struct ToriRSMapEdChangeSet;

/** What a Submit took. */
struct ToriRSMapEdChangeList
{
    char** paths;
    int count;
    /** The build must compare the world's inputs with the store's stamps
     *  first: the open's first build, or events were lost. */
    int catch_up;
};

/** A new set over the content tree at `content_root` (NULL: no echo
 *  filtering, a test's): its first build owes the catch-up. With a root, a
 *  path noted again after a build took it, whose size and mtime are still
 *  what they were when it was taken (the watcher's echo of this server's own
 *  save, arriving after the Submit's build started), is not noted again. */
struct ToriRSMapEdChangeSet* ToriRSMapEdChangeSet_New(const char* content_root);

void ToriRSMapEdChangeSet_Free(struct ToriRSMapEdChangeSet* set);

/** A path that changed (a save, a watcher event). Idempotent. */
void ToriRSMapEdChangeSet_Note(
    struct ToriRSMapEdChangeSet* set,
    const char* rel);

/** Events were lost: the next build catches up. */
void ToriRSMapEdChangeSet_Lost(struct ToriRSMapEdChangeSet* set);

/** Paths waiting for the next Submit. */
int ToriRSMapEdChangeSet_Count(const struct ToriRSMapEdChangeSet* set);

/** Whether the next build owes the catch-up. */
int ToriRSMapEdChangeSet_CatchUpOwed(const struct ToriRSMapEdChangeSet* set);

/** Path `i` (sorted) of those waiting. */
const char* ToriRSMapEdChangeSet_Path(
    const struct ToriRSMapEdChangeSet* set,
    int i);

/** The set for a build; the set is emptied. */
void ToriRSMapEdChangeSet_Take(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* out);

/** The build published a generation, or found nothing changed. Frees the
 *  list. */
void ToriRSMapEdChangeSet_Commit(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* list);

/** The build failed or was cancelled: the paths (and a catch-up it owed)
 *  are owed to the next Take. Frees the list. */
void ToriRSMapEdChangeSet_Return(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* list);

/** Keep `rel` for the next build though the list it came in was committed
 *  (a scripts-only build left it unbuilt). */
void ToriRSMapEdChangeSet_Owe(
    struct ToriRSMapEdChangeSet* set,
    const char* rel);

void ToriRSMapEdChangeList_Free(struct ToriRSMapEdChangeList* list);

#endif
