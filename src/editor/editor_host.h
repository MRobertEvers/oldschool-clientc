#ifndef SRC_EDITOR_EDITOR_HOST_H
#define SRC_EDITOR_EDITOR_HOST_H

/**
 * The EditorHost seam: everything the editor cannot do from inside a wasm
 * sandbox, and nothing else.
 *
 * The editor frontend — panels, tools, undo, the document, the text codec, the
 * world rebuilds — is one body of code that runs unchanged on the desktop and
 * in the browser. The only thing it cannot carry across is touching the
 * filesystem and running a bake, so exactly that goes behind this vtable, the
 * same way `NetTransport` puts the socket behind two function pointers and
 * lets the whole net stack stay ignorant of which one it got.
 *
 * Two bindings:
 *
 *   - editor_host_local.c   direct calls, same process. Today this is the
 *                           SERVER's file layer: ToriRSMapEd dispatches wire
 *                           frames onto it (torirsmaped/torirs_maped.c), and
 *                           its unit tests drive it directly.
 *   - editor_host_remote.c  the same operations as frames to ToriRSMapEd —
 *                           embedded in this process (`[editor:boot]
 *                           server=embed`) or the torirsmaped daemon over
 *                           TCP (`server=tcp`). The client half of the wire.
 *
 * The host trades in opaque bytes: parsing and emitting `.jm2` text stays in
 * the frontend, so the wire carries files, not tiles, and the host never needs
 * to know the map format. It also means the host is the only thing that builds
 * a path — the frontend addresses a square by (map_x, map_z) and cannot name a
 * file outside the content tree.
 */

#include "editor_cmd.h"
#include <assert.h>
#include "mem/torirs_mem.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/** A file's bytes. NUL-terminated for the text the codec parses; `size`
 *  excludes that terminator. Freed with Editor_HostBlobFree. */
struct EditorHost_Blob
{
    char* data;
    size_t size;
};

/* Inline because both bindings free blobs and neither owns the concept: the
 * local binding fills them from files, the remote one from wire frames, and a
 * shared .c for four lines would be a unit with nothing else in it. */
static inline void
Editor_HostBlobFree(struct EditorHost_Blob* blob)
{
    if( !blob )
        return;

    ToriMem_Free(ToriMem_Editor(), blob->data);
    blob->data = NULL;
    blob->size = 0;
}

enum EditorHost_Status
{
    EDITOR_HOST_OK = 0,
    /** The square has no `.jm2` in the content tree. */
    EDITOR_HOST_ABSENT,
    /** Open/read/write/rename failed; the host logs the detail. */
    EDITOR_HOST_IO_ERROR,
    /** Another editor session holds the content tree. */
    EDITOR_HOST_LOCKED,
    /** A build step the host ran (a RUN's or CHECK's script) exited
     *  non-zero. The name is older than the jobs that use it. */
    EDITOR_HOST_BAKE_FAILED,
    /** The request is well-formed but not allowed: a DOC_CREATE whose key
     *  already exists in that storage, a key or storage that names nothing a
     *  document may address, an edit the document does not match. */
    EDITOR_HOST_REFUSED,
    /** This binding or server does not offer the operation (yet). */
    EDITOR_HOST_UNSUPPORTED,
    /** The server's catalog index is still being built (its warm build runs
     *  on a thread for the first seconds of a session): ask again shortly.
     *  Never a refusal -- the same request answers once the build is done. */
    EDITOR_HOST_BUSY,
    /** The active pack revconfig is a labelled revision (pack/osrs243,
     *  pack/osrs1): its client half is its cache, so nothing that changes the
     *  client is made there (editor_alloc.h Editor_AllocWorld). Content that
     *  ships to a client is made in a world (manifest_torirs_mapeditor.ini). */
    EDITOR_HOST_FROZEN,
};

struct EditorHost_VTable
{
    /**
     * Every square the content tree ships, as (map_x, map_z) pairs written
     * into `out_coords` (2 ints each). Writes at most `max` pairs and always
     * reports the true total, so a caller can size a buffer from a probe.
     */
    enum EditorHost_Status (*square_list)(
        void* user_data,
        int* out_coords,
        int max,
        int* out_count);

    /**
     * A square's two text files. Either may come back empty (`data` NULL) when
     * the tree has only one half, which is legal — a square with no scenery
     * ships no `.jl2`.
     */
    enum EditorHost_Status (*square_load)(
        void* user_data,
        int map_x,
        int map_z,
        struct EditorHost_Blob* out_jm2,
        struct EditorHost_Blob* out_jl2);

    /**
     * Write a square's two halves.
     *
     * Either text may be NULL to leave that half untouched, which is what
     * keeps a terrain edit from rewriting the square's `.jl2` and reordering
     * placements the user never touched.
     *
     * The write is atomic per file — a temporary beside the target, then a
     * rename — so an interrupted save leaves the old file, never a half one.
     */
    enum EditorHost_Status (*square_save)(
        void* user_data,
        int map_x,
        int map_z,
        const char* jm2_text,
        size_t jm2_length,
        const char* jl2_text,
        size_t jl2_length);

    /**
     * Write one square's EDITED spawn file -- the hand-authored file beside
     * the generated one.
     *
     * `scripts/areas/edited/<root>/m<x>_<z>.spawn` (the world being edited's
     * folder of the feature, Editor_HostServerRoot), never the generated
     * `areas/world` file: that one opens with "do not hand-edit, the next run
     * overwrites it", and writing into it would hand the next regeneration
     * our edits to destroy. The world spawns from every file its
     * spawn.packsources names, and the save that makes the file names it
     * there. Atomic like square_save. NULL text with zero
     * length deletes the file (a square whose session spawns were all
     * removed).
     */
    enum EditorHost_Status (*spawn_save)(
        void* user_data,
        int map_x,
        int map_z,
        const char* text,
        size_t length);

    /**
     * Take or release the single-writer lock on the content tree.
     *
     * `acquire` non-zero takes it. EDITOR_HOST_LOCKED means somebody else has
     * it and this session is read-only — which is a state the editor can
     * usefully run in (look, don't save), not a failure to start.
     */
    enum EditorHost_Status (*session)(void* user_data, int acquire);

    /** Release the binding's own resources. NULL-tolerant, like every other
     *  deallocator in this tree. */
    void (*free_)(void* user_data);

    /**
     * One part of a document's text, addressed by (kind, key, part) — never
     * by path. The binding resolves the path (Editor_HostDocPath), so a
     * caller cannot name a file outside the content root.
     *
     *   SQUARE  part 0 `.jm2`, 1 `.jl2`, 2 `.filepack`; the key may carry
     *           its storage ("maps/torirs/m16_101").
     *   SPAWN   part 0, the edited `.spawn`.
     *   CFG     part 0, the `[name]` block's text out of the one file the
     *           lists say states the record (editor_records.h), from its
     *           header to the next header; ABSENT when the record does not
     *           exist.
     *   IFACE   part 0, `interfaces/<name>.if`.
     *   TEXT    part 0, the script.
     *
     * ABSENT when the file (or record) does not exist — data, not failure.
     * The remote binding answers from the AUTHORITY's document (DOC_OPEN).
     */
    enum EditorHost_Status (*doc_load)(
        void* user_data,
        enum Editor_DocKind kind,
        const char* key,
        int part,
        struct EditorHost_Blob* out_blob);

    /**
     * Write one part of a document, atomically, creating directories the
     * path needs. NULL text deletes the file (a CFG record: removes the
     * block, and an empty CFG text is the same; a file left with nothing
     * goes, with its list line). A CFG save replaces the record's block in
     * its file (editor_host_local.c cfg_base_files; appends it when new, in
     * a new file the world's list then names) and leaves every other byte
     * alone. Local binding
     * only: the remote one answers UNSUPPORTED, because a client never writes
     * — the authority saves its own documents (Editor_HostMapEdSave).
     */
    enum EditorHost_Status (*doc_save)(
        void* user_data,
        enum Editor_DocKind kind,
        const char* key,
        int part,
        const char* text,
        size_t length);
};

/**
 * The path, relative to `content_dir`, of one part of a document —
 * the ONE place a document key becomes a file name (see doc_load for the
 * table). A "pack:" key is a file of the tree's own revision folder,
 * pack/<rev>/ (RSCache_TreePackDir: meta.ini's rev_name), so the tree is
 * read for it; a "table:<world>/<ns>" key is the world's id table,
 * pack/<world>/<ns>.pack. Returns 0 when the key or part names nothing a document may
 * address, or the tree names no revision; keys arrive off the wire, so that
 * is an answer, not an assert.
 */
int
Editor_HostDocPath(
    const char* content_dir,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    char* out,
    size_t out_size);

/* ---- where what the editor makes for the server goes ---------------------- */

/** Bytes of a server root, the terminator included: a world's name of up to
 *  EDITOR_WORLD_NAME_LEN_MAX characters. EDITOR_DOC_KEY_MAX grows with it, so
 *  "rs2:scripts/edited/<name>/<root>/<name>.interaction" fits for a builder
 *  subject, a shop key or an instance name of its full length. */
#define EDITOR_HOST_SERVER_ROOT_MAX (EDITOR_WORLD_NAME_LEN_MAX + 1)

/**
 * The world whose folders what the editor makes for the server goes in
 * (editor_worldfile.h: scripts/<feature>/<root>/) -- a builder subject's
 * script (feature `edited/<name>`), a new record (`npc` or `general`), a new quest (`quests/quest_<name>`),
 * a shop (`shop/edited/<key>`), the edited spawns (`areas/edited`): files no
 * world reads unless its lists name them (pack/<world>/script.packsources,
 * spawn.packsources; a save that makes a file names it in the open
 * revconfig's list).
 *
 *   a world (Editor_AllocActiveWorld)    its own folder, "torirs"
 *   a labelled revision (a pack          that revision's folder, the pack
 *   revconfig with no folder of its own) revconfig's name: "osrs243"
 *   no pack revconfig (the tree itself)  the tree's revision, meta.ini's
 *                                        rev_name (RSCache_TreeRev) of
 *                                        `content_dir`, or with NULL of the
 *                                        tree a local host was last opened on
 *
 * `content_dir` NULL: the caller has no content tree of its own (a panel; a
 * window that edits through a server). Returns 1 with the name in `out`; 0
 * (out "") when none can be said -- no pack revconfig and no tree with a
 * meta.ini -- or the name does not fit EDITOR_HOST_SERVER_ROOT_MAX: the
 * caller refuses to make the content and says why.
 */
int
Editor_HostServerRoot(
    const char* content_dir,
    char* out,
    size_t out_size);

/** The tree's own revision (meta.ini's rev_name) of `content_dir`, or with
 *  NULL of the tree a local host was last opened on: whose folder holds the
 *  generated per-square spawns (`scripts/areas/world/<rev>/`), which a world
 *  reads from the revision it is built on. 0 (out "") when none is known. */
int
Editor_HostTreeRevision(
    const char* content_dir,
    char* out,
    size_t out_size);

/* ---- a world's lists ------------------------------------------------------- */

/** Which of a world's lists names a file the editor makes, by its path from
 *  the content root: "script.packsources" (a .rs2 or .constant),
 *  "spawn.packsources" (a .spawn), "<type>.packsources" (a
 *  record file of a config type: `.npc` -> "npc.packsources"), or NULL. A local host's save adds
 *  the file's line to the open revconfig's pack/<world>/<list> when it makes
 *  the file and takes it out when it removes it. */
const char*
Editor_HostListFor(const char* rel);

/** A list's text (one path per line; `//`, `;`, `#` comment lines kept) with
 *  `add` put in its place (under `add_note`, a comment line, when given) and
 *  `remove` taken out with the version note above it (editor_worldfile.h,
 *  `// version of <path>`). Either may be
 *  NULL; `add` already listed is not added twice. A sorted list (`ordered` 0)
 *  puts `add` in its sorted place. An ORDERED list (`ordered` 1: spawn.packsources,
 *  whose order is the load order) is never re-sorted: `add` takes the place of
 *  `remove` when both are given (a world's version for the file it is a version
 *  of, that file back for a removed version), else goes after the last line. 1 and a new buffer in `out`
 *  (ToriMem_Editor) when the text changed, 0 when not. */
int
Editor_HostListTextEdit(
    const char* text,
    size_t length,
    const char* add,
    const char* add_note,
    const char* remove,
    int ordered,
    char** out,
    size_t* out_length);

/** One problem Editor_HostListsCheck found: where it is said, `file` (from
 *  the content root) and its 1-based `line` (0: the whole file); `subject`,
 *  the content file it is about (the gone file a list line names, the file
 *  no list names, or the missing list itself); an error or a warning. */
typedef void (*Editor_HostListProblem)(
    void* context,
    int is_error,
    const char* file,
    int line,
    const char* subject,
    const char* message);

/** Revconfig `world`'s lists (pack/<world>/script.packsources,
 *  spawn.packsources and every <type>.packsources) against the files in its
 *  place (editor_worldfile.h Editor_WorldFileOwner: scripts/<feature>/<world>/,
 *  the tree's worlds from meta.ini), before a build trips over them: an ERROR
 *  for a list missing and for each line whose file is gone (the build stops
 *  on it), a WARNING for each file a list takes that no
 *  list names ("in no revconfig": nothing builds it; a list's
 *  `// unlisted: <path> <why>` line says it is meant). The world Check and
 *  the Changes panel both report what this finds. Returns the errors. */
int
Editor_HostListsCheck(
    const char* content_dir,
    const char* world,
    Editor_HostListProblem problem,
    void* context);

struct EditorHost
{
    const struct EditorHost_VTable* vtable;
    void* user_data;
};

/* ---- open in the user's editor ------------------------------------------- */

/**
 * Hand `path` (absolute, on this machine) and its 1-based `line` to the
 * user's own editor: TORIRS_EDITOR_OPEN_CMD (`{path}` / `{line}` placeholders,
 * editor_open_cmd.h), else `code --goto {path}:{line}` when `code` is on
 * PATH, else `open {path}` (macOS) / `xdg-open {path}`. Spawned as
 * `/bin/sh -c '( <cmd> ) >/dev/null 2>&1 &'` and that shell reaped at once: the
 * editor outlives it and the UI thread never waits on the editor. The
 * command line goes to `out_cmdline` (may be NULL) for the Console.
 * On Windows the line is cmd.exe's (`cmd.exe /d /c <cmd>`, no console, not
 * waited on): VS Code when `code.cmd` is on PATH, else `start "" {path}`,
 * the program the file type is given to.
 * OK when the shell ran; UNSUPPORTED on the web (show the path instead);
 * REFUSED for a command that does not fit; IO_ERROR when the shell could
 * not be started.
 */
enum EditorHost_Status
Editor_HostLocalOpenInEditor(
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size);

/**
 * Editor_HostLocalOpenInEditor with the FOLDER the work is in: `folder`
 * opened as the editor's workspace and `path` (a file in it) at `line` --
 * a new quest's folder with its script in view. The command is
 * TORIRS_EDITOR_OPEN_FOLDER_CMD (`{folder}`, `{path}`, `{line}`), else
 * TORIRS_EDITOR_OPEN_CMD (the user's own editor command: the file alone,
 * unless it names `{folder}`), else `code {folder} --goto {path}:{line}`
 * when VS Code is on PATH, else the desktop's opener on the folder (its file
 * manager). `folder` NULL is Editor_HostLocalOpenInEditor.
 */
enum EditorHost_Status
Editor_HostLocalOpenFolderInEditor(
    const char* folder,
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size);

/**
 * The user's chosen template (Triggers > External editor, saved in
 * editor_prefs.ini): used when TORIRS_EDITOR_OPEN_CMD is not set, in place of
 * the built-in default. NULL or "" forgets it. Copied.
 */
void
Editor_HostLocalSetOpenTemplate(const char* tmpl);

/**
 * Agent sessions never start a program on the desktop by accident. A client
 * started for the agent API (--agent-port, TORIRS_AGENT_PORT: the agent
 * server calls Editor_HostLocalHoldLaunches) or with
 * TORIRS_MAPED_NO_EXTERNAL_EDITOR=1 HOLDS every launch: Open in editor, the
 * file manager and the diff tool build their command line, log it ("editor:
 * not started (...): <command>") and hand it back as if started, and start
 * nothing. A fresh settings folder defaults the external editor to VS Code,
 * and an agent once drove Open config before setting its logger, so a real
 * IDE opened on the owner's desktop.
 *
 * What arms a launch in such a session: Open in editor, only a command set
 * through the agent API's `external_editor` verb in THIS session
 * (Editor_HostLocalArmLaunches; a saved preference or the Triggers panel's
 * dropdown does not); the file manager and the diff tool, only their own
 * TORIRS_EDITOR_REVEAL_CMD / TORIRS_EDITOR_DIFF_CMD set explicitly. An
 * interactive start (no agent port, no variable) is unchanged.
 */
void
Editor_HostLocalHoldLaunches(void);

void
Editor_HostLocalArmLaunches(void);

/** 1 when a launch of `kind` ('e' Open in editor, 'r' the file manager, 'd'
 *  the diff tool) is held by the rule above. */
int
Editor_HostLocalLaunchHeld(char kind);

/** 1 while one of this process's windows (the page, on the web) has the
 *  focus, 0 while another program's has it, -1 where that cannot be told.
 *  The editor asks its server to look over the tree when it comes back
 *  (Editor_HostMapEdCatalogRevalidate). */
int
Editor_HostLocalWindowFocused(void);

/** Where the template Open in editor runs comes from now: 'e' the
 *  environment (TORIRS_EDITOR_OPEN_CMD), 'p' the preference, 'd' the
 *  built-in default; the template itself in `out` (may be NULL). */
char
Editor_HostLocalOpenTemplateSource(
    char* out,
    size_t out_size);

/**
 * Editor_HostLocalOpenFolderInEditor at a column (`{col}`, 1-based), and
 * with `dry_run` the command line only, started by nobody: what the agent
 * API's dry runs and the Test button report. Under WSL a template that starts
 * a Windows program (a `.exe`) is handed `path` (and `folder`) resolved
 * through symlinks and converted by `wslpath -w` (editor_open_cmd.h).
 */
enum EditorHost_Status
Editor_HostLocalOpenAt(
    const char* folder,
    const char* path,
    int line,
    int col,
    int dry_run,
    char* out_cmdline,
    size_t out_size);

/** What the two calls above start on this machine, in words for a status
 *  line ("VS Code", "your TORIRS_EDITOR_OPEN_CMD command", "the program
 *  Windows opens that file type with"; with `folder`, "Explorer" when there
 *  is neither). A static string. */
const char*
Editor_HostLocalEditorWho(int folder);

/** 1 when Open in editor has an EDITOR to start: TORIRS_EDITOR_OPEN_CMD is
 *  set, or VS Code is on PATH. 0: it falls back to the desktop's opener,
 *  which for a `.rs2` is whatever the file type is given to -- often
 *  nothing -- and the caller says so, naming TORIRS_EDITOR_OPEN_CMD. */
int
Editor_HostLocalEditorFound(void);

/**
 * Show `path` (absolute, on this machine) in the desktop's file manager with
 * the file selected: Explorer on Windows (`explorer.exe /select,<path>`),
 * Finder on macOS (`open -R <path>`), the containing directory through
 * `xdg-open` elsewhere. A path that does not exist yet reveals its nearest
 * existing parent directory. Scripts are written in the user's own editor
 * (owner, 2026-11-09); this is how they get from a record to its files.
 * Spawned and never waited on, like Editor_HostLocalOpenInEditor; the command
 * line goes to `out_cmdline` (may be NULL) for the Console. OK when the
 * command was started; UNSUPPORTED on the web; REFUSED for a path that does
 * not fit or of which nothing exists (a missing drive); IO_ERROR when it
 * could not be started. A folder is opened, not selected. The command is
 * TORIRS_EDITOR_REVEAL_CMD when set (`{path}`: the file when it is on disk,
 * else its nearest folder), else editor_open_cmd.h's
 * Editor_RevealCommandDefault / Editor_RevealCommandDefaultWindows.
 */
enum EditorHost_Status
Editor_HostLocalRevealInFileManager(
    const char* path,
    char* out_cmdline,
    size_t out_size);

/* ---- local binding ------------------------------------------------------- */

/**
 * The desktop binding: direct filesystem access, no daemon, no socket.
 *
 * @param content_dir  the revision's content root, the directory holding
 *                     `maps/` (e.g. `OSRS-Content/osrs-content`).
 * @param repo_root    the repository root, or NULL. Nothing in this binding
 *                     reads it since File > Bake was removed (2026-12-13).
 */
int
Editor_HostOpenLocal(
    struct EditorHost* host,
    const char* content_dir,
    const char* repo_root);

/**
 * Who holds the content tree, after a `session(acquire)` on a LOCAL binding
 * answered EDITOR_HOST_LOCKED: "<content_dir> is held by pid 43893 (torirs
 * --manifest ..., since 16:22)" -- the pid, command line and start the
 * lockfile records (or, for a lockfile that predates them, the executable
 * the pid runs). "" when the last acquire took the lock. A lockfile whose
 * pid no longer runs is never reported: the acquire removes it and takes
 * the tree. `host` must be a local binding.
 */
const char*
Editor_HostLocalLockHolder(const struct EditorHost* host);

/** Write `length` bytes as `<content_dir>/<relative>` the way a save writes
 *  (parents made, an atomic replace). For files no document owns: a world
 *  square's member files and its pack line (torirs_maped.c). */
enum EditorHost_Status
Editor_HostLocalWriteFile(
    struct EditorHost* host,
    const char* relative,
    const void* data,
    size_t length);

/** What the local binding itself did to the content tree, said as it does
 *  it: a file written (said after its rename into place) or removed, the
 *  temporary a write goes through (said before it is made), a folder made or
 *  removed. The editor server's watcher (torirs_maped_watch.c) takes these
 *  as its own, so its saves never show as changes made outside the editor. */
enum Editor_HostLocalTouch
{
    EDITOR_HOST_TOUCH_FILE,
    EDITOR_HOST_TOUCH_TEMP,
    EDITOR_HOST_TOUCH_FOLDER,
};

typedef void (*Editor_HostLocalTouchFn)(
    void* user,
    const char* relative,
    enum Editor_HostLocalTouch what);

/** Who hears what the binding writes (one listener; NULL `fn`: nobody).
 *  `relative` is from the content root, '/'-separated. `host` must be a
 *  local binding. */
void
Editor_HostLocalOnTouch(
    struct EditorHost* host,
    Editor_HostLocalTouchFn fn,
    void* user);

/** `relative` (a path from the content root) joins (`present`) or leaves the
 *  open revconfig's list (Editor_HostListFor), as the local host's own saves
 *  do it: the one writer of a list line, for a file that went or came by
 *  another way than a save (a Changes panel Discard that removed a file
 *  HEAD lacks). A path no list takes, or no open revconfig: nothing. Only
 *  pack/<open revconfig>/ is ever written. `host` must be a local binding. */
void
Editor_HostLocalListNote(
    struct EditorHost* host,
    const char* relative,
    int present);

/** The file `relative` that a later save makes is the open world's version
 *  of `of` (Make copy's plan says so: torirs_maped_links_wire.c, PLAN_COPY):
 *  that save's list line takes `of`'s, with the version note above it
 *  (editor_worldfile.h). Said explicitly, never worked out from the path: a
 *  new file may have another world's relative path and be no version of it.
 *  Used by the first save that makes `relative`. `host` must be a local
 *  binding. */
void
Editor_HostLocalVersionOf(
    struct EditorHost* host,
    const char* relative,
    const char* of);

/** The files (from the content root) the last document save of the local
 *  binding wrote or removed, its lists included: a world's first edit of a
 *  record in another world's file writes its own new file and its list. */
int
Editor_HostLocalSavedCount(void);

const char*
Editor_HostLocalSaved(int i);

/** Calls the binding's free_ and clears the host. NULL-tolerant.
 *
 * Inline for the same reason as Editor_HostBlobFree: it belongs to the SEAM,
 * not to either binding, and a caller that links only one binding must still
 * be able to close it. */
static inline void
Editor_HostClose(struct EditorHost* host)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !host )
        return;

    if( host->vtable && host->vtable->free_ )
        host->vtable->free_(host->user_data);
    host->vtable = NULL;
    host->user_data = NULL;
}

/* ---- ToriRSMapEd bindings (editor_host_remote.c) ------------------------- */

/**
 * The embedded server: ToriRSMapEd started inside this process, the wire a
 * pair of in-memory queues. Owns the server; closing the host stops it.
 * Returns 0 when the handshake fails, which for an in-process wire means a
 * build defect rather than a deployment one.
 */
int
Editor_HostOpenMapEdEmbed(
    struct EditorHost* host,
    const char* content_dir,
    const char* repo_root);

/**
 * The torirsmaped daemon over TCP. `port` <= 0 means the default
 * (TORIRSMAPED_DEFAULT_PORT). Returns 0 when the daemon cannot be reached —
 * a legitimate runtime state the caller must handle, unlike a bad argument.
 *
 * `role` is enum ToriRSMapEdRole. `join_group` is the Client id to join — a
 * viewer's, when this connection is a controller for the session that viewer
 * already started — or 0 to be granted a fresh Client. The id the server
 * settled on is readable afterwards with Editor_HostMapEdClientId, which is
 * what a viewer prints for its controllers to pass back.
 */
int
Editor_HostOpenMapEdTcp(
    struct EditorHost* host,
    const char* server_host,
    int port,
    int role,
    uint32_t join_group);

/**
 * Editor_HostOpenMapEdTcp without the wait: the link is made and HELLO sent,
 * and the host is usable for nothing but Editor_HostMapEdConnectPoll until
 * that answers 1 (as Editor_HostOpenMapEdTcpBegin). On the web the link is
 * the page's socket to its session service (`server_host` is a label there);
 * natively the connect to `server_host` is made here. 0 when nothing could be
 * reached. The window's way in (app.c); Editor_HostOpenMapEdTcp, which waits
 * for the answer, is the command-line tool's.
 */
int
Editor_HostOpenMapEdDialBegin(
    struct EditorHost* host,
    const char* server_host,
    int port,
    int role,
    uint32_t join_group);

/**
 * Says the process is an editor WINDOW (app.c, at boot): a request waited for
 * inside a call (the synchronous shim) is then a fault, not a slow path --
 * on the web it is refused at once (a page cannot receive while C waits:
 * "editor: web-sync-wait: <REQUEST> ..."), and natively a wait for a server in
 * another process is logged as an error once per request (and asserts in a
 * debug build run with TORIRS_MAPED_WAIT_STRICT=1). Unit tests and
 * torirsmapedctl never call it.
 */
void
Editor_HostMapEdSetWindow(int window);

/**
 * A second connection to the embedded server another MapEd host owns —
 * a process holding several connections is the design, not a trick. `role`
 * is enum ToriRSMapEdRole; `join_group` non-zero joins the peer's Client
 * (its state relay), zero makes this connection its own Client. The peer
 * host must outlive this one, which does not own the server.
 */
int
Editor_HostOpenMapEdEmbedPeer(
    struct EditorHost* host,
    const struct EditorHost* peer,
    int role,
    int join_group);

struct ToriRSMapEd;

/**
 * The server an embedded MapEd host runs in THIS process (server=embed, the
 * host Editor_HostOpenMapEdEmbed opened or a peer of it), or NULL for a
 * connection to a daemon. What the client's on-demand loopback listener
 * serves (torirsmaped/torirs_maped_net.h), so a second process can join an
 * embedded session. Asserts the host is a MapEd binding.
 */
struct ToriRSMapEd*
Editor_HostMapEdEmbedServer(const struct EditorHost* host);

/* ---- the document and state layer ----------------------------------------
 *
 * Only a MapEd binding offers these — the authoritative document lives in
 * the server, so no local binding could. Every mutating call is an INTENT:
 * the mirror changes only when the server's broadcast comes back through
 * Editor_HostMapEdDrainFacts, the sender consuming its own echo exactly
 * like every other connection.
 */

/** 1 when this host is a ToriRSMapEd connection. The calls below assert it. */
int
Editor_HostIsMapEd(const struct EditorHost* host);

/** FACT_HELLO v2's capability bits (TORIRSMAPED_CAP_*): which optional
 *  bindings — build, live, catalog, spawn_view — the server has. */
uint32_t
Editor_HostMapEdCapabilities(const struct EditorHost* host);

/* ---- the revconfigs the server's tree holds (File > Open revconfig) ----- */

#define EDITOR_HOST_REVCONFIGS_MAX 64

struct EditorHost_Revconfig
{
    char name[64];
    /** editor_alloc.h's EDITOR_ALLOC_WORLD_OWN, or _FROZEN for a labelled
     *  revision (its client side opens read-only). */
    int kind;
    char revision[64];
};

struct EditorHost_RevconfigList
{
    int count;
    struct EditorHost_Revconfig rows[EDITOR_HOST_REVCONFIGS_MAX];
};

/** Ask for the list (REQ_REVCONFIG_LIST). Never waits: the answer is taken
 *  by Editor_HostMapEdRevconfigsTake on a later frame. 1 sent; 0 when the
 *  server does not offer it (no TORIRSMAPED_CAP_REVCONFIGS) or the link did
 *  not take it. */
int
Editor_HostMapEdRevconfigsAsk(struct EditorHost* host);

/** 1 with `out` filled when an answer landed since the last take; 0 while
 *  none has (or a malformed one was dropped, said in the log). */
int
Editor_HostMapEdRevconfigsTake(
    struct EditorHost* host,
    struct EditorHost_RevconfigList* out);

/** What FACT_HELLO reported: can the server save its tree? */
int
Editor_HostMapEdWritable(const struct EditorHost* host);

/** Why the server cannot save, when it said (FACT_HELLO's trailing string):
 *  "<content_dir> is held by pid N (<command>, since HH:MM)". "" when the
 *  server is writable or did not say. */
const char*
Editor_HostMapEdReadOnlyReason(const struct EditorHost* host);

/** The Client (session group) this connection was granted or joined. */
uint32_t
Editor_HostMapEdClientId(const struct EditorHost* host);

/** The world a server serves, as it said in FACT_WORLD (torirs_maped.h).
 *  `kind` takes editor_alloc.h's enum Editor_AllocWorldKind values (TREE,
 *  OWN, FROZEN, UNMADE). */
struct EditorHost_World
{
    int kind;
    /** The served world's own folder name ("torirs"); "" for the tree and
     *  for a labelled revision without a folder (osrs243). */
    char world[64];
    /** The pack revconfig's name ("torirs", "osrs243"); "" for the tree. */
    char label[64];
    /** The tree's revision (its meta.ini): "osrs243". */
    char tree_rev[64];
    /** The server's content folder as the server sees it: a path on the
     *  server's machine, never opened here. */
    char content_root[1024];
    /** The sentence the server printed at start. */
    char line[1400];
    /* The session, from a server that has one (trailing fields; an older
     * server sends none and these stay zero): its folder, whether it was
     * opened read-only, the ports it allocated, and the debugger's token. */
    char session_dir[1024];
    int read_only;
    int game_port;
    int js5_port;
    int io_port;
    int debug_port;
    char debug_token[72];
    /** The tree's worlds (meta.ini's `[worlds] list`), names separated by
     *  spaces (a trailing field: "" from an older server). A window adopts
     *  them (Editor_AllocAdoptWorlds) to read a path's world. */
    char worlds[64 * 64];
};

/** 1 with `out` filled when the server said which world it serves (a server
 *  with TORIRSMAPED_CAP_WORLD answers it before the connection is ready); 0
 *  for an older server, which says nothing of its world. */
int
Editor_HostMapEdWorld(
    const struct EditorHost* host,
    struct EditorHost_World* out);

/**
 * Open a square in the AUTHORITATIVE document and receive its current text —
 * another Client's unsaved edits included — plus its dirty flags, so a
 * mirror joining late agrees about what is unsaved.
 */
enum EditorHost_Status
Editor_HostMapEdSquareOpen(
    struct EditorHost* host,
    int map_x,
    int map_z,
    struct EditorHost_Blob* out_jm2,
    struct EditorHost_Blob* out_jl2,
    int* out_dirty_map,
    int* out_dirty_loc);

/** A document's current text as the authority answers DOC_OPEN. */
struct EditorHost_DocText
{
    enum Editor_DocKind kind;
    /** The canonical key: a square's storage prefix moves to `storage`. */
    char key[EDITOR_DOC_KEY_MAX];
    /** Squares only: "" for the content tree's maps/, else the world's. */
    char storage[EDITOR_DOC_STORAGE_MAX];
    /** Bit 0: the first part is unsaved (a square's terrain, any other
     *  document's text). Bit 1: the second part (a square's locs). */
    uint32_t dirty;
    /** 2 for a square (jm2, jl2), 1 otherwise. A part with NULL data is
     *  absent (no file yet), which differs from empty. */
    int part_count;
    struct EditorHost_Blob parts[2];
};

/** Frees the parts. NULL-tolerant. */
void
Editor_HostDocTextFree(struct EditorHost_DocText* text);

/**
 * Open (kind, key) in the AUTHORITATIVE document and receive its current
 * text — another Client's unsaved edits included. A SQUARE key may carry its
 * storage ("maps/torirs/m16_101"). The v1 SQUARE_OPEN alias below
 * answers the same text for a square.
 */
enum EditorHost_Status
Editor_HostMapEdDocOpen(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    struct EditorHost_DocText* out_text);

/** This connection no longer looks at (kind, key). */
enum EditorHost_Status
Editor_HostMapEdDocClose(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key);

/** DOC_CLOSE without waiting for its answer (thrown away when it comes): a
 *  close the window does not wait for. 0 when the link refused it. */
int
Editor_HostMapEdDocCloseSend(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key);

/** Save one document server-side. Returns 1 when it was written, 0 when it
 *  had nothing unsaved, -1 when the server is read-only or the save failed.
 *  FACT_SAVED tells every mirror what landed. */
int
Editor_HostMapEdSave(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key);

/** What a NEW square starts as (design #squares). */
enum Editor_DocTemplate
{
    /** All-default tiles, no locs. */
    EDITOR_DOC_TEMPLATE_EMPTY = 0,
    /** A copy of `source_key`'s tiles and locs. */
    EDITOR_DOC_TEMPLATE_COPY,
    /** Level 0 at `fill_height` (0: no `h` token, the perlin ground), underlay
     *  `fill_underlay`. */
    EDITOR_DOC_TEMPLATE_FLAT,
};

struct EditorHost_DocCreate
{
    /** SQUARE; the server refuses every other kind for now. */
    enum Editor_DocKind kind;
    /** "m<x>_<z>". */
    char key[EDITOR_DOC_KEY_MAX];
    /** "" (or "maps") for the content tree's maps/, "maps/<world>". */
    char storage[EDITOR_DOC_STORAGE_MAX];
    enum Editor_DocTemplate template_kind;
    /** TEMPLATE_COPY: the square to copy, which may carry its storage. */
    char source_key[EDITOR_DOC_KEY_MAX];
    int fill_height;
    int fill_underlay;
    /** 1: the fill joins the stroke this client has open instead of being
     *  its own undo step (the instance helper's squares, spawns and files
     *  as one step). Only to a server with TORIRSMAPED_CAP_DOC_CREATE_STROKE;
     *  outside a stroke it changes nothing. */
    int join_stroke;
};

/**
 * DOC_CREATE: make a NEW document in the authority. For a square the server
 * refuses (EDITOR_HOST_REFUSED) when the key already exists in that storage
 * or is open from another one; otherwise it creates the square and its
 * `.filepack` line, broadcasts the commands that fill it from the template
 * (one undo step), and writes nothing until Save.
 */
enum EditorHost_Status
Editor_HostMapEdDocCreate(
    struct EditorHost* host,
    const struct EditorHost_DocCreate* request);

/**
 * SAVE_AS: copy a document under a new key in the authority (design #save
 * "Save as new"). Today a CFG record of a loc, npc or obj type: "loc:<name>"
 * to "loc:<new name>", with a fresh id pinned in pack/<rev>/<type>.pack (a
 * client cache holds the copy) and every field of the source, broadcast as
 * one undo step (editor_alloc.h Editor_AllocCopyPlan): one whole record,
 * whose save makes the world's new record file and its list line, and whose
 * undo, saved, leaves neither. `out_id` (may be
 * NULL) gets the new id. REFUSED when the new name is taken or not a name,
 * ABSENT when the source record is not there, UNSUPPORTED for other kinds.
 * Nothing is written until Save.
 */
enum EditorHost_Status
Editor_HostMapEdSaveAs(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    const char* new_key,
    int* out_id);

/** DOC_CREATE and SAVE_AS without waiting: the ticket (0 when the link
 *  refused), answered by FACT_STATUS (SAVE_AS's count field the new id), taken
 *  with Editor_HostMapEdStatusTake. The editor's queue (Editor_CreateSquareBegin,
 *  Editor_CopyRecordBegin) is their caller. */
uint32_t
Editor_HostMapEdDocCreateBegin(
    struct EditorHost* host,
    const struct EditorHost_DocCreate* request);

uint32_t
Editor_HostMapEdSaveAsBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    const char* new_key);

/** Submit one edit. OK means the authority applied it and the echo is on
 *  its way; ABSENT means the square was never opened server-side. */
enum EditorHost_Status
Editor_HostMapEdCmd(
    struct EditorHost* host,
    const struct Editor_Cmd* command);

/** Revert / re-apply the newest history group on the authority. Returns the
 *  command count; the commands themselves arrive as FACT_CMD echoes. */
int
Editor_HostMapEdUndo(struct EditorHost* host);

int
Editor_HostMapEdRedo(struct EditorHost* host);

/** Group the commands until the matching end into one undo step. */
enum EditorHost_Status
Editor_HostMapEdStroke(
    struct EditorHost* host,
    int begin);

/** Save every dirty square server-side. Returns the count, or -1 when the
 *  server is read-only. FACT_SAVED tells every mirror what landed. */
int
Editor_HostMapEdSaveAll(struct EditorHost* host);

/** Publish one shared-state field to this connection's Client. Fire and
 *  forget — the group's echo is the application. Returns 1 if sent. */
int
Editor_HostMapEdStateSet(
    struct EditorHost* host,
    uint32_t key,
    const int32_t* values,
    int count);

/** Replay the Client's whole state store (as stashed FACT_STATEs, delivered
 *  by the next DrainFacts). Returns the key count, or -1. */
int
Editor_HostMapEdStateSync(struct EditorHost* host);

/** SPAWN_VIEW (torirsmaped/torirs_maped_view.h): ask the SERVER's host to
 *  start a viewer joined to this connection's Client, looking at `camera`
 *  (TORIRSMAPED_CAMERA_VALUES, absolute fine units). OK and *out_pid;
 *  UNSUPPORTED when the server has no binding (capability bit clear);
 *  REFUSED for a pose out of range. */
enum EditorHost_Status
Editor_HostMapEdSpawnView(
    struct EditorHost* host,
    const int32_t* camera,
    int* out_pid);

/* ---- the catalog (design #catalog, #squares) ------------------------------
 *
 * Read-only questions about the content tree, answered by the server's index
 * (torirsmaped/torirs_maped_catalog.h has the kinds, flags and the wire).
 * Each answer is one allocation the caller frees; every string in it is
 * NUL-terminated and lives as long as the answer does.
 */

/** One `key=value` summary field. */
struct EditorHost_CatalogField
{
    const char* key;
    const char* value;
};

struct EditorHost_CatalogRow
{
    /** enum ToriRSMapEdCatalogKind. */
    uint32_t kind;
    /** -1 when the entity has no id (a server-only overlay, a trigger). */
    int32_t id;
    /** TORIRSMAPED_PROV_* bits: every source that said something. */
    uint32_t provenance;
    const char* name;
    /** The `name=` field; "" when there is none. */
    const char* display;
    int field_count;
    const struct EditorHost_CatalogField* fields;
};

struct EditorHost_CatalogPage
{
    /** Matches across every page. */
    uint32_t total;
    uint32_t page;
    uint32_t page_size;
    int row_count;
    struct EditorHost_CatalogRow* rows;
    void* storage;
    /** TORIRSMAPED_CATALOG_PAGE_* (PARTIAL: answered from the warm build's
     *  partial index; SCOPED: an "all" query stopped early, so `total` is
     *  only what was found) and the build's progress in KiB, done of
     *  `progress_total` (0 of 0 while the tree is scanned, 1 of 1 once
     *  built). All 0 for a v2 answer: a query without
     *  TORIRSMAPED_CATALOG_PROGRESS, or a server without
     *  TORIRSMAPED_CAP_CATALOG_PROGRESS. */
    uint32_t page_flags;
    uint32_t progress_done;
    uint32_t progress_total;
};

/**
 * CATALOG_QUERY: one page of the records of `kind` (TORIRSMAPED_CATALOG_ANY
 * for every kind) matching `filter` — free terms against name, display name
 * and id, plus `key=value` filters (`op=Open`, `multivar=varb4153`). `flags`
 * TORIRSMAPED_CATALOG_EXACT makes the text one whole name;
 * TORIRSMAPED_CATALOG_PROGRESS asks for an answer that never waits for the
 * server's warm build (page_flags / progress_* above) and is dropped, the
 * answer then a v2 one, when the server lacks
 * TORIRSMAPED_CAP_CATALOG_PROGRESS. `page_size` 0 is the server's default. REFUSED for an unknown kind; UNSUPPORTED when the
 * server has no catalog (capability bit clear).
 */
enum EditorHost_Status
Editor_HostMapEdCatalogQuery(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page);

/** NULL-tolerant. */
void
Editor_HostCatalogPageFree(struct EditorHost_CatalogPage* page);

struct EditorHost_CatalogSource
{
    /** Relative to the content root. */
    const char* path;
    /** The one TORIRSMAPED_PROV_* bit this source contributed as. */
    uint32_t provenance;
    /** 1-based line of the record in that file (its block header). */
    uint32_t line;
    /** Another revconfig's list names the file too (the lists alone say so):
     *  a world's save of it writes a file of the world's own, and swaps its
     *  list line to that (editor_host_local.c cfg_base_files). */
    int shared;
};

struct EditorHost_CatalogRecordField
{
    const char* key;
    const char* value;
    /** Index into `sources`, or -1 for a field only the index derives
     *  (`dialogue`, `users`, a square's `area`). */
    int source;
};

struct EditorHost_CatalogRecord
{
    uint32_t kind;
    int32_t id;
    uint32_t provenance;
    const char* name;
    const char* display;
    int source_count;
    struct EditorHost_CatalogSource* sources;
    int field_count;
    struct EditorHost_CatalogRecordField* fields;
    void* storage;
    /** The catalog's warm build, done of total (KiB), when the record was
     *  asked with TORIRSMAPED_CATALOG_RECORD_NOWAIT; 0 of 0 otherwise. */
    uint32_t progress_done;
    uint32_t progress_total;
};

/**
 * CATALOG_RECORD: the record — its one block (a record is stated once, whole,
 * by one listed file), ids, membership — with the provenance of each field. Addressed
 * by `name` when non-empty, else by `id`. ABSENT when there is no such
 * record.
 */
enum EditorHost_Status
Editor_HostMapEdCatalogRecord(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record);

/** NULL-tolerant. */
void
Editor_HostCatalogRecordFree(struct EditorHost_CatalogRecord* record);

/**
 * CATALOG_RECORD that never waits for the server's catalog build: the answer
 * is the merged record (OK, ABSENT), or, while the warm build still runs,
 * EDITOR_HOST_BUSY with `progress_done` of `progress_total` -- not a record,
 * the asker shows the catalog is being read and asks again. A server without
 * TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT gets the plain request (which waits
 * there for the build, as it always did).
 */
enum EditorHost_Status
Editor_HostMapEdCatalogRecordNoWait(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record);

/** The same, begun: take with Editor_HostMapEdCatalogRecordTake (0 while
 *  pending). The server must have TORIRSMAPED_CAP_CATALOG. */
uint32_t
Editor_HostMapEdCatalogRecordBegin(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name);

int
Editor_HostMapEdCatalogRecordTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogRecord* out_record);

/** One FACT_CATALOG_USES row (torirs_maped_catalog.h): TORIRSMAPED_USE_*. */
struct EditorHost_CatalogUse
{
    uint32_t use;
    /** Relative to the content root. */
    const char* path;
    uint32_t line;
    uint32_t count;
    const char* text;
};

struct EditorHost_CatalogUses
{
    uint32_t kind;
    /** 0: the search is done; else ask again from here. */
    uint32_t next_cursor;
    uint32_t files_done;
    uint32_t files_total;
    int row_count;
    struct EditorHost_CatalogUse* rows;
    void* storage;
};

/**
 * CATALOG_USES (workbench 6.6): one slice of the search for where record
 * `name` of `kind` is named, from `cursor` (0 to start). The server reads
 * for a few milliseconds and answers with the cursor to go on from, so the
 * caller asks again on a later frame until `next_cursor` is 0. ABSENT when
 * the index has no such record (palettes and stamps are still read);
 * UNSUPPORTED without TORIRSMAPED_CAP_CATALOG_USES.
 */
enum EditorHost_Status
Editor_HostMapEdCatalogUses(
    struct EditorHost* host,
    uint32_t kind,
    const char* name,
    uint32_t cursor,
    struct EditorHost_CatalogUses* out_uses);

/** NULL-tolerant. */
void
Editor_HostCatalogUsesFree(struct EditorHost_CatalogUses* uses);

/** CATALOG_USES, begun (the server must have TORIRSMAPED_CAP_CATALOG_USES);
 *  Take answers as Editor_HostMapEdCatalogUses does, 0 while pending. */
uint32_t
Editor_HostMapEdCatalogUsesBegin(
    struct EditorHost* host,
    uint32_t kind,
    const char* name,
    uint32_t cursor);

int
Editor_HostMapEdCatalogUsesTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogUses* out_uses);

/** A world-map area: the surface, a dungeon map, an instance map. */
struct EditorHost_CatalogArea
{
    /** The `.wma` block name ("main", "ancient_cavern"). */
    const char* internal_name;
    /** What the world map calls it ("Gielinor Surface"). */
    const char* display_name;
    int is_main;
};

struct EditorHost_CatalogSquare
{
    int map_x;
    int map_z;
    /** Index into the atlas's `storages`. */
    int storage;
    /** TORIRSMAPED_SQUARE_* bits. */
    uint32_t flags;
    int spawn_count;
    /** The locs its .jl2 places on disk; 0 from a server without
     *  TORIRSMAPED_CAP_CATALOG_SQUARE_LOCS (the row did not say). */
    int loc_count;
    /** 0xRRGGBB averaged over the level-0 floors; 0 when it has none. */
    uint32_t rgb;
    /** Index into `areas` of the most specific claiming area, or -1 for an
     *  unmapped square (the picker's Unmapped tab). */
    int primary_area;
    /** Every area that claims it, most specific first. */
    int area_count;
    const int* areas;
};

struct EditorHost_CatalogSquares
{
    /** "maps" first, then "maps/<world>" for every world directory —
     *  what the New dialog offers as storage. */
    int storage_count;
    const char* const* storages;
    int area_count;
    const struct EditorHost_CatalogArea* areas;
    int square_count;
    const struct EditorHost_CatalogSquare* squares;
    void* storage_mem;
};

/** CATALOG_SQUARES: the square atlas the picker draws. Waits for the
 *  server's index when it is still building. */
enum EditorHost_Status
Editor_HostMapEdCatalogSquares(
    struct EditorHost* host,
    struct EditorHost_CatalogSquares* out_atlas);

/** The same with ToriRSMapEdCatalogSquaresFlag bits:
 *  TORIRSMAPED_CATALOG_SQUARES_NOWAIT answers EDITOR_HOST_BUSY (an empty
 *  atlas) while the index builds on the server's worker thread, for a caller
 *  that asks again every tick (dropped for a server without
 *  TORIRSMAPED_CAP_CATALOG_SQUARES_NOWAIT, which then waits). The loc
 *  counts are asked for whenever the server offers them. */
enum EditorHost_Status
Editor_HostMapEdCatalogSquaresFlags(
    struct EditorHost* host,
    uint32_t flags,
    struct EditorHost_CatalogSquares* out_atlas);

/**
 * The atlas changed under every window — a DOC_CREATE (the new square's row
 * arrives flagged TORIRSMAPED_SQUARE_CREATED before anything is on disk), a
 * save that wrote squares. The server broadcasts the whole atlas; DrainFacts
 * keeps the newest one here instead of handing it to the fact sink (whose
 * callers fill their sinks field by field). Returns 1 and fills `out_atlas`
 * (free it) when one arrived since the last call, else 0. Poll it after
 * Editor_HostMapEdDrainFacts.
 */
int
Editor_HostMapEdCatalogSquaresChanged(
    struct EditorHost* host,
    struct EditorHost_CatalogSquares* out_atlas);

/** NULL-tolerant. */
void
Editor_HostCatalogSquaresFree(struct EditorHost_CatalogSquares* atlas);

/* ---- BUILD, RUN and the live link -------------------------------------------
 *
 * torirsmaped/torirs_maped_build.h and torirs_maped_live.h define the frames;
 * editor/live/live_client.h encodes the requests and decodes the facts. The
 * host only carries them, so a new live frame needs no change here.
 */

/** Send one live-editor request (BUILD, RUN, LIVE_*: types 53..64) with its
 *  payload, fire and forget -- every answer is a broadcast fact. 1 when sent,
 *  0 when the connection is gone. */
int
Editor_HostMapEdLiveSend(
    struct EditorHost* host,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length);

/** The oldest live-editor fact (types 173..190) Editor_HostMapEdDrainFacts
 *  kept, oldest first; 0 when none is waiting. *out_body is ToriMem_Editor's
 *  (ToriMem_Free it). Poll after DrainFacts. */
int
Editor_HostMapEdLiveTake(
    struct EditorHost* host,
    uint32_t* out_type,
    uint8_t** out_body,
    uint32_t* out_length);

/* ---- accounts (torirsmaped/torirs_maped_accounts.h) ---------------------------
 *
 * Carried like the live frames: requests 65..80 fire and forget, facts
 * 191..200 kept for the Accounts panel's poll; editor/accounts/
 * accounts_client.h encodes and decodes them. */

int
Editor_HostMapEdAccountsSend(
    struct EditorHost* host,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length);

/** The oldest accounts fact DrainFacts kept; 0 when none. *out_body is
 *  ToriMem_Editor's (ToriMem_Free it). */
int
Editor_HostMapEdAccountsTake(
    struct EditorHost* host,
    uint32_t* out_type,
    uint8_t** out_body,
    uint32_t* out_length);

/** Where broadcasts land. Any callback may be NULL to ignore that kind. */
struct EditorHostMapEdFacts
{
    void* user_data;
    /** A document mutation: apply `command` in `direction` to the mirror. */
    void (*on_cmd)(
        void* user_data,
        uint32_t seq,
        int direction,
        const struct Editor_Cmd* command);
    /** Documents written to disk, as `count` (kind, key) rows. */
    void (*on_saved)(void* user_data, int count, const struct Editor_DocRef* rows);
    /** A shared-state field changed somewhere in this connection's Client. */
    void (*on_state)(
        void* user_data,
        uint32_t key,
        const int32_t* values,
        int count);
    /** A FACT_CMD of a kind this build does not know arrived for (kind,
     *  key): nothing was applied, and the mirror must re-open that document
     *  to resync (MAPED_IMPLEMENTATION.md section 2). */
    void (*on_resync)(void* user_data, enum Editor_DocKind kind, const char* key);
};

/**
 * Deliver every pending broadcast: the ones stashed while requests awaited
 * their replies, then whatever the wire holds right now. A poll, never a
 * wait — call it once per frame, and after any intent whose echo the caller
 * wants applied before proceeding. Returns the number delivered.
 */
int
Editor_HostMapEdDrainFacts(
    struct EditorHost* host,
    const struct EditorHostMapEdFacts* sink);

/* ---- requests that do not wait ------------------------------------------
 *
 * The window never waits on its editor server (design: "Processes and
 * channels", every request asynchronous). A request begun here is sent at
 * once and answers a TICKET; its answer is filled in later by the per-frame
 * pump -- Editor_HostMapEdDrainFacts, or Editor_HostMapEdPump where no sink
 * is wanted -- and the caller POLLS its ticket from its own frame code.
 *
 * Polling, not callbacks: the pump runs no caller code, so nothing can
 * re-enter it while it walks the bytes it read, and every poller is at a
 * point where it may ask again. Beginning a request only queues bytes, so it
 * is legal anywhere, a fact handler included; WAITING (the synchronous calls
 * above) is not legal inside the drain and aborts there.
 *
 * The wire is unchanged: the server answers one connection's requests in the
 * order it read them, one frame each, so the oldest request still waiting
 * owns the next answer. A request that times out keeps its place until its
 * late answer arrives and is thrown away. When the link fails, every request
 * in flight completes FAILED at once. Releasing a ticket whose answer has not
 * come lets it go (the answer is discarded); polling or releasing a ticket
 * that was released, or never begun, asserts.
 *
 * The synchronous calls above are a shim over the same queue: each wait that
 * holds the window longer than TORIRS_MAPED_BLOCK_WARN_MS (default 50; 0 off)
 * prints "editor: maped <REQUEST> blocked the window for N ms" to the log.
 */

enum EditorHost_RequestState
{
    EDITOR_HOST_REQUEST_PENDING = 0,
    /** The answer is in: Editor_HostMapEdRequestPoll hands out its body. */
    EDITOR_HOST_REQUEST_DONE,
    /** The link failed before the answer came. */
    EDITOR_HOST_REQUEST_FAILED,
    /** No answer within the request's timeout. */
    EDITOR_HOST_REQUEST_TIMED_OUT,
};

/** Also hand each "blocked the window" line to `report` (the editor's Output
 *  console); NULL stops. Process-wide: one editor window per process. */
void
Editor_HostMapEdSetBlockReport(
    void (*report)(void* ctx, const char* line),
    void* ctx);

/** The protocol name of a request type ("SAVE_ALL"), for log lines. */
const char*
Editor_HostMapEdRequestName(uint32_t request);

/**
 * Send `request` (a TORIRSMAPED_REQ_* that has an answer frame) and return
 * its ticket, or 0 when the link refused the bytes (a dead link). `timeout_ms`
 * <= 0 is the default minute.
 */
uint32_t
Editor_HostMapEdRequestBegin(
    struct EditorHost* host,
    uint32_t request,
    const uint8_t* payload,
    uint32_t length,
    int timeout_ms);

/** Where `ticket` stands. DONE hands out the answer frame's body (valid until
 *  the ticket is released); the other states hand out NULL. Never waits. */
enum EditorHost_RequestState
Editor_HostMapEdRequestPoll(
    struct EditorHost* host,
    uint32_t ticket,
    const uint8_t** out_body,
    uint32_t* out_length);

/** Let `ticket` go, answered or not. */
void
Editor_HostMapEdRequestRelease(
    struct EditorHost* host,
    uint32_t ticket);

/** Read what the wire holds, without waiting, and complete the requests it
 *  answers; broadcasts are kept for the next Editor_HostMapEdDrainFacts.
 *  Returns how many requests completed. */
int
Editor_HostMapEdPump(struct EditorHost* host);

/** Requests begun and not yet answered, failed or timed out. */
int
Editor_HostMapEdRequestsInFlight(const struct EditorHost* host);

/** What the link still holds for the window, NULL when nothing: a request
 *  unanswered, an answer its caller has not taken, or facts read off the wire
 *  and not yet applied (stashed for the next Editor_PumpFacts). A catalog or
 *  file lookup (Editor_HostMapEdAsk*) does not count: an action waiting on
 *  one is counted by the panels (their deferred ask). The agent's
 *  `wait until=settled` reads it. */
const char*
Editor_HostMapEdLinkBusy(const struct EditorHost* host);

/**
 * Take a FACT_STATUS answer (SAVE, SAVE_ALL, CMD, ...): 0 while it is
 * pending; 1 when it is done, with `*out_status` (IO_ERROR for a failed link
 * or a timeout) and `*out_extra` (optional: the status frame's count, the
 * number of documents a save wrote) -- the ticket is then released. Ticket 0
 * (a request the link refused) takes at once as IO_ERROR.
 */
int
Editor_HostMapEdStatusTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    uint32_t* out_extra);

/** SAVE_ALL / SAVE, begun: take with Editor_HostMapEdStatusTake. The count
 *  is what Editor_HostMapEdSaveAll / Editor_HostMapEdSave return. */
uint32_t
Editor_HostMapEdSaveAllBegin(struct EditorHost* host);

uint32_t
Editor_HostMapEdSaveBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key);

/** DOC_OPEN, begun; Take answers as Editor_HostMapEdDocOpen does, 0 while
 *  pending. */
uint32_t
Editor_HostMapEdDocOpenBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key);

int
Editor_HostMapEdDocOpenTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_DocText* out_text);

/** CATALOG_QUERY, begun (the server must have TORIRSMAPED_CAP_CATALOG);
 *  Take answers as Editor_HostMapEdCatalogQuery does, 0 while pending. */
uint32_t
Editor_HostMapEdCatalogQueryBegin(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size);

int
Editor_HostMapEdCatalogQueryTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogPage* out_page);

/** STROKE without waiting for its answer (which only ever says OK): the
 *  editor's stroke brackets. 0 when the link refused it. */
int
Editor_HostMapEdStrokeSend(
    struct EditorHost* host,
    int begin);

/** CATALOG_SQUARES, begun (the server must have TORIRSMAPED_CAP_CATALOG);
 *  Take answers as Editor_HostMapEdCatalogSquaresFlags does, 0 while
 *  pending. */
uint32_t
Editor_HostMapEdCatalogSquaresBegin(
    struct EditorHost* host,
    uint32_t flags);

int
Editor_HostMapEdCatalogSquaresTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogSquares* out_atlas);

/* ---- edits that do not wait ----------------------------------------------
 *
 * CMD, UNDO and REDO as tickets whose answers the caller hears of IN STREAM
 * ORDER, between the facts around them: the editor's history must know which
 * echoes answer which of its own intents, and a poll after the drain is too
 * late for that once two answers arrive in one pump. The hook runs inside the
 * drain (Editor_HostMapEdDrainFacts), or, for an answer a pump without a sink
 * read, at the same place of the stream in the next drain; like a fact
 * handler it may take the ticket's status and begin requests, never wait.
 * A request that fails or times out is heard of too.
 *
 * Ordering: the server answers one connection's requests in the order it
 * read them, so edits apply in the order they were issued, whatever the
 * caller polls; an Undo begun behind pending CMDs undoes after them.
 */

/** Hear of each notify request's end (CmdBegin, HistoryBegin); NULL stops. */
void
Editor_HostMapEdSetAnswerHook(
    struct EditorHost* host,
    void (*hook)(void* ctx, uint32_t ticket),
    void* ctx);

/**
 * Send one CMD; its ticket's answer is a FACT_STATUS (Editor_HostMapEdStatusTake).
 * `join` non-zero adds it to the run of CMDs the previous CmdBegin opened when
 * that run is still the newest request and unanswered (the commands of one
 * stroke): the run is one ticket, answered when its last command is, OK or
 * the first refusal's status, with how many were refused as the extra. A
 * 4096-tile fill is then one record, not 4096. 0 when the link is gone.
 */
uint32_t
Editor_HostMapEdCmdBegin(
    struct EditorHost* host,
    const struct Editor_Cmd* command,
    int join);

/** Have the answer hook hear of `ticket` (any request begun and still
 *  pending) in stream order, as CmdBegin's are: for an answer that must be
 *  applied where it falls among the facts (a DOC_OPEN's text: echoes after it
 *  apply to it, echoes before it are in it). */
void
Editor_HostMapEdRequestNotify(
    struct EditorHost* host,
    uint32_t ticket);

/** UNDO (`redo` 0) or REDO, begun; the status's extra is the command count. */
uint32_t
Editor_HostMapEdHistoryBegin(
    struct EditorHost* host,
    int redo);

/**
 * The one deliberate wait: until `ticket` is answered, failed or timed out
 * (1 when answered). For the few callers that must read a result in the same
 * frame; reported like the shim's waits when it holds the window longer than
 * TORIRS_MAPED_BLOCK_WARN_MS. Facts and answer marks that arrive meanwhile
 * are kept, in order, for the next drain. The ticket stays the caller's.
 */
int
Editor_HostMapEdWait(
    struct EditorHost* host,
    uint32_t ticket);

/* ---- the content tree through the server (torirs_maped_files.h) ----------
 *
 * For a window with no tree of its own: list a folder or read a file under the
 * session's content root, read only. Asked like the catalog's long tail
 * (Editor_HostMapEdAskRecord): 1 with the answer from the link's cache, 0
 * while the first answer is on its way (ask again next frame). UNSUPPORTED
 * at once from a server without TORIRSMAPED_CAP_FILES.
 */
struct EditorHost_FileEntry
{
    const char* name;
    int is_dir;
    uint32_t size;
};

struct EditorHost_FileList
{
    int count;
    int truncated;
    struct EditorHost_FileEntry* entries;
    void* storage;
};

struct EditorHost_FileData
{
    uint32_t total;
    uint32_t offset;
    uint32_t length;
    /** `length` bytes, NUL-terminated (the NUL not counted). */
    char* data;
};

void
Editor_HostFileListFree(struct EditorHost_FileList* list);

void
Editor_HostFileDataFree(struct EditorHost_FileData* data);

int
Editor_HostMapEdAskFileList(
    struct EditorHost* host,
    const char* rel,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileList** out_list);

/** The first TORIRSMAPED_FILES_READ_MAX bytes of `rel` (the whole of every
 *  script and config the panels read). */
int
Editor_HostMapEdAskFileRead(
    struct EditorHost* host,
    const char* rel,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileData** out_data);

/** The TORIRSMAPED_FILES_READ_MAX bytes of `rel` from `offset`: a file
 *  longer than one read is asked a slice at a time (each slice its own
 *  answer; `total` says how long the file is). */
int
Editor_HostMapEdAskFileReadAt(
    struct EditorHost* host,
    const char* rel,
    uint32_t offset,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileData** out_data);

/* ---- actions that found their document still on its way ------------------
 *
 * edp_ensure_doc notes each time an action asked for a document still on its
 * way (the action is then re-run when it arrives); the agent server reads the
 * count around a verb, and asks the verb again until its document is in, so a
 * verb never answers "done" for an action that did not happen.
 * Process-wide: one editor window per process.
 */
void
Editor_HostMapEdNoteActionWaited(void);

unsigned
Editor_HostMapEdActionWaits(void);

/** Requests sent so far that change something on the server (an edit, a
 *  save, a create, a build, an account change: everything but reads, opens,
 *  closes and shared-state fields). A verb that sent one before it found its
 *  document in flight is not asked again: it would do that part twice. */
unsigned
Editor_HostMapEdChangesSent(void);

/** Set by the agent server around a verb: the verb is asked again by the
 *  agent server when its document arrives, so the window's own re-run of an
 *  action (edp_edits_tick) must not also take it -- it would run twice. */
void
Editor_HostMapEdAgentVerbRunning(int running);

int
Editor_HostMapEdAgentVerbIsRunning(void);

/* ---- catalog lookups a panel asks again ----------------------------------
 *
 * The long tail of catalog lookups (a record's name for a row, a param's
 * type, a trigger by name) is asked from panel code that runs every frame and
 * reads the answer right away. These answer from a per-connection cache: 1
 * with the answer (the record or page stays valid until a later Ask on this
 * host may evict it: use it before asking again), or 0 while the first answer
 * is on its way -- the panel shows a pending row ("...") and asks again next
 * frame. An answer is asked again in the background once it is
 * REMOTE_ASK_FRESH_MS old (the old one is shown meanwhile), a BUSY one (the
 * catalog still being read) sooner. A server in this process answers inside
 * the call (and as the synchronous calls do, so in-process tests see what
 * they always saw). A server without a catalog answers UNSUPPORTED at once.
 */
int
Editor_HostMapEdAskRecord(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    enum EditorHost_Status* out_status,
    const struct EditorHost_CatalogRecord** out_record);

int
Editor_HostMapEdAskQuery(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    enum EditorHost_Status* out_status,
    const struct EditorHost_CatalogPage** out_page);

/**
 * The same cache, in the shape of the synchronous calls
 * (Editor_HostMapEdCatalogRecord / Query): the caller gets its OWN decoded
 * copy and frees it with Editor_HostCatalogRecordFree / PageFree as before,
 * so a call site changes its function name and nothing else. While the first
 * answer is on its way it answers EDITOR_HOST_BUSY (and an empty record):
 * "ask again shortly", which is what a panel asking every frame does. A site
 * whose ACTION needs the answer (not a row it draws) must not take BUSY as
 * "not found": it asks first and acts on the frame the answer is in.
 */
enum EditorHost_Status
Editor_HostMapEdCatalogRecordCached(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record);

enum EditorHost_Status
Editor_HostMapEdCatalogQueryCached(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page);

/* ---- files changed outside the editor ------------------------------------
 *
 * The editor server watches its content tree (torirs_maped_watch.c): a .rs2
 * or a record file the owner writes in their own text editor is read again
 * within a second and broadcast as FACT_CATALOG_CHANGED to every window that
 * asked (Editor_HostMapEdCatalogWatch). On that fact the link forgets every
 * catalog, record, file and query answer it kept (the next Ask asks again)
 * and gathers what the fact named for the window: the files, and the open
 * documents that changed on disk -- read again on the server when they held
 * no unsaved edits, kept (with the file's text) when they did.
 */

/** One document FACT_CATALOG_CHANGED named. */
struct EditorHost_OutsideDoc
{
    enum Editor_DocKind kind;
    char key[EDITOR_DOC_KEY_MAX];
    /** 0 read again on the server; 1 it holds unsaved edits and was kept;
     *  2 saved but the undo history splices it, kept. */
    uint32_t state;
    /** States 1 and 2: the file's text now (NULL when it was too long to
     *  send). Owned. */
    char* disk;
    size_t disk_length;
};

struct EditorHost_Outside
{
    /** FACT_CATALOG_CHANGED facts gathered (0: none since the last Take). */
    int facts;
    /** Content-relative files named, once each (owned strings), and how many
     *  were named in all (more than are kept past EDITOR_HOST_OUTSIDE_PATHS). */
    char** paths;
    int path_count;
    int path_total;
    struct EditorHost_OutsideDoc* docs;
    int doc_count;
    uint32_t catalog_revision;
    uint32_t links_revision;
};

#define EDITOR_HOST_OUTSIDE_PATHS 64

void
Editor_HostOutsideFree(struct EditorHost_Outside* outside);

/** Ask the server for FACT_CATALOG_CHANGED (a CATALOG_QUERY with
 *  TORIRSMAPED_CATALOG_WATCH), once per link; nothing for a server without
 *  TORIRSMAPED_CAP_CATALOG_CHANGED. 1 when it was asked (now or before). */
int
Editor_HostMapEdCatalogWatch(struct EditorHost* host);

/** The window regained focus: the server sweeps its tree now (a change its
 *  watcher missed follows as FACT_CATALOG_CHANGED). Sent without waiting;
 *  nothing for a server without the capability. 1 when sent. */
int
Editor_HostMapEdCatalogRevalidate(struct EditorHost* host);

/** REQ_UNSAVED_LIST (torirs_maped.h): what the server holds unsaved, asked
 *  right after HELLO by a window (one that joined a session saw none of the
 *  edits before it). 0 for a server without TORIRSMAPED_CAP_UNSAVED_LIST. */
uint32_t
Editor_HostMapEdUnsavedListBegin(struct EditorHost* host);

/** Its answer: 0 while on its way; 1 with `*out_rows` (owned by the caller,
 *  ToriMem_Editor) and `*out_count` (0 and NULL when none, or the link
 *  failed), the ticket let go. Legal inside the fact drain (takes, never
 *  waits). */
int
Editor_HostMapEdUnsavedListTake(
    struct EditorHost* host,
    uint32_t ticket,
    struct Editor_DocRef** out_rows,
    int* out_count);

/** Moves by one for every FACT_CATALOG_CHANGED this link took. A panel that
 *  keeps what it asked compares it, and asks again when it moved. */
uint32_t
Editor_HostMapEdOutsideSerial(const struct EditorHost* host);

/** What came since the last Take, into `out` (the caller frees it with
 *  Editor_HostOutsideFree); 0 with `out` empty when nothing came. */
int
Editor_HostMapEdOutsideTake(
    struct EditorHost* host,
    struct EditorHost_Outside* out);

/**
 * Connect to a torirsmaped on 127.0.0.1:`port` without waiting for it: the
 * socket is connected and HELLO sent, and the host is usable for nothing but
 * Editor_HostMapEdConnectPoll until that answers 1. 0 when nothing listens on
 * the port. Not on the web (its link is the io_server proxy).
 */
int
Editor_HostOpenMapEdTcpBegin(
    struct EditorHost* host,
    int port,
    int role,
    uint32_t join_group);

/** 1 once HELLO is answered (the host is then an ordinary MapEd host), 0
 *  while it is not, -1 when the server refused, went away or never answered
 *  (close the host). Never waits. */
int
Editor_HostMapEdConnectPoll(struct EditorHost* host);

/**
 * The single-writer lock a local host takes is `path` instead of the tree-wide
 * `<content_dir>/.editor-session.lock`, and a refusal names `label` instead of
 * the tree: an editor session locks its revconfig in its session folder
 * (torirsmaped/torirs_maped_session.h), so two revconfigs of one tree are
 * served at once. Before the host's session(1).
 */
void
Editor_HostLocalSetLockPath(
    struct EditorHost* host,
    const char* path,
    const char* label);

#endif
