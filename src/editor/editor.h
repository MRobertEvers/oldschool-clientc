#ifndef SRC_EDITOR_EDITOR_H
#define SRC_EDITOR_EDITOR_H

/**
 * The editor session: one connection's MIRROR of the ToriRSMapEd server.
 *
 * The authoritative document, the undo history, the content tree and the
 * shared session state all live in the server; this session holds a mirror
 * document and the connection. Every edit path — interactive tools, replayed
 * input, undo, redo — goes through the same door (Editor_Apply and friends),
 * but the door now sends an INTENT: the mirror mutates only when the
 * server's broadcast comes back, in Editor_PumpFacts, exactly as it does for
 * every other connection. That is what keeps N clients agreeing about the
 * world: nobody applies their own edit, everybody applies the authority's
 * echo — and the dirty flags, rebuild queue and undo answers can never
 * disagree with a server they all came from.
 *
 * The session never talks to a GAME server. An editor boot's [net:boot]
 * phase does not run; the server here is the editor's own
 * (`[editor:boot] server=embed|tcp`).
 */

#include "editor_cmd.h"
#include "editor_doc.h"
#include "editor_host.h"
#include "editor_types.h"
#include "editor_view_state.h"

#include <stdint.h>

struct CacheProvider;
struct RSCache;

/** Squares queued for a remesh in one frame. Bounded by the load path's own
 *  ceiling; a single edit dirties at most four. */
#define EDITOR_REBUILD_QUEUE_MAX 64

/** Intents of this window not yet answered, history marks included (editor.c
 *  "the edit queue"). A stroke is a few entries however many tiles it
 *  touches; past this the server is minutes behind and an edit is refused
 *  with a status line rather than queued. */
#define EDITOR_INTENTS_MAX 1024

enum Editor_IntentKind
{
    EDITOR_INTENT_CMD = 1,
    EDITOR_INTENT_UNDO,
    EDITOR_INTENT_REDO,
    /** History marks: no request; applied when they reach the head, so the
     *  row boundaries and names fall between the right echoes. */
    EDITOR_INTENT_MARK_BREAK,
    EDITOR_INTENT_MARK_VERB,
    /** One document's SAVE (Editor_SaveDoc): no history bracket; in the
     *  queue so it is ordered with the edits and its failure is reported. */
    EDITOR_INTENT_SAVE,
    /** A DOC_CREATE or SAVE_AS (Editor_CreateSquareBegin,
     *  Editor_CopyRecordBegin): its own History row (marks around it) or, in
     *  a stroke, part of that stroke's; its answer goes to its Editor_After. */
    EDITOR_INTENT_CREATE,
};

struct Editor;

/** What runs when a create or a copy is done: its status (the server's, or
 *  IO_ERROR when the document it made could not be opened) and, for a copy,
 *  the new record's id (-1 otherwise). `ctx` is the caller's bytes, copied
 *  at the Begin. Runs from Editor_PumpFacts, outside the fact drain: it may
 *  issue requests. */
typedef void (*Editor_AfterFn)(
    void* ctx,
    struct Editor* editor,
    enum EditorHost_Status status,
    int id);

/** Creates and copies queued at once (Editor_CreateSquareBegin /
 *  Editor_CopyRecordBegin): more is a caller issuing one per frame. */
#define EDITOR_AFTERS_MAX 16
#define EDITOR_AFTER_CTX_MAX 320

struct Editor_After
{
    /** The request until its answer (0 then). */
    uint32_t ticket;
    int answered;
    enum EditorHost_Status status;
    int id;
    /** The document it made, opened in the mirror before `done` runs. */
    enum Editor_DocKind kind;
    char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
    Editor_AfterFn done;
    unsigned char ctx[EDITOR_AFTER_CTX_MAX];
};

/** Documents opened without waiting at once (Editor_OpenDocAsync). */
#define EDITOR_OPENS_MAX 32
/** A failed open is not asked again for this long (a panel that ensures a
 *  missing document every tick must not send a request every frame). */
#define EDITOR_OPEN_RETRY_MS 2000

struct Editor_PendingOpen
{
    /** The DOC_OPEN's ticket; 0 for a remembered failure. */
    uint32_t ticket;
    enum Editor_DocKind kind;
    char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
    enum EditorHost_Status status;
    double failed_ms;
};

struct Editor_Intent
{
    /** The request's ticket; 0 for a mark. */
    uint32_t ticket;
    unsigned char kind;
    /** CMD: issued inside a stroke (later commands of the stroke join it). */
    unsigned char in_stroke;
    /** MARK_BREAK's label ("" none) or MARK_VERB's verb. */
    char text[EDITOR_HISTORY_LABEL_MAX];
};

/** What an answer that came after its call returned said, for the window's
 *  status line (Editor_SetEditReport). */
typedef void (*Editor_EditReportFn)(
    void* ctx,
    enum Editor_IntentKind kind,
    enum EditorHost_Status status,
    int count);

struct Editor
{
    /** The mirror. The authoritative document is the server's. */
    struct Editor_Doc doc;
    /** The connection — always a ToriRSMapEd binding. */
    struct EditorHost host;
    int host_open;

    /** 0 when the SERVER cannot save its tree (another server holds the
     *  lock). The editor still runs — looking at a tree somebody else is
     *  editing is useful — it just cannot save. */
    int writable;
    /** When not writable, why, as the server said it: "<content_dir> is
     *  held by pid N (<command>, since HH:MM)"; "" when it did not say. */
    char read_only_reason[1024];

    /** FACT_HELLO v2's TORIRSMAPED_CAP_* bits: which optional server
     *  bindings (build, live, catalog, spawn_view) exist. */
    uint32_t capabilities;

    /** Where shared-state facts land (the panel registers here). May be
     *  NULL; the session still mirrors nothing for state — semantics are
     *  the registrant's. */
    void (*on_state)(
        void* user_data,
        uint32_t key,
        const int32_t* values,
        int count);
    void* on_state_user_data;

    /** The newest document-fact seq this mirror applied, for the divergence
     *  check in mirror_on_cmd. 0 until the first one arrives. */
    uint32_t last_cmd_seq;

    /**
     * Squares whose meshes are stale, as (map_x, map_z) pairs.
     *
     * Coalesced rather than rebuilt per edit: a brush drag produces one
     * command per tile, and rebuilding a square for each of them would spend
     * the whole frame remeshing terrain nobody has seen yet. The queue is
     * drained once per frame instead, so a drag costs one rebuild per square
     * per frame however fast the mouse moves.
     */
    int rebuild_queue[EDITOR_REBUILD_QUEUE_MAX * 2];
    int rebuild_count;

    /** The undo groups as this mirror saw them (editor_cmd.h Editor_History):
     *  derived from the FACT_CMD stream and this session's own intents, for
     *  the History panel. The authority's stack is still the only one Undo
     *  and Redo act on. */
    struct Editor_History history;
    /** Inside an intent (Apply, Undo, Redo, a create): the facts its pump
     *  drains are this window's, not a batch from elsewhere. */
    int history_intent;
    /** Between StrokeBegin and StrokeEnd: the facts join one group. */
    int history_stroke;
    /** What Save all must write, as the window listed it unsaved when the
     *  save was sent, and what FACT_SAVED said it wrote while it ran: the
     *  check after it (save_check) names any file outside the list. Owned. */
    struct Editor_DocRef* save_expect;
    int save_expect_count;
    struct Editor_DocRef* save_seen;
    int save_seen_count;
    int save_seen_capacity;
    /** Editor_SaveAllBegin's request while it is in flight (0 none). */
    uint32_t save_ticket;
    /** Creates and copies on their way (Editor_CreateSquareBegin,
     *  Editor_CopyRecordBegin), oldest first; `afters_running` while one's
     *  `done` runs. */
    struct Editor_After afters[EDITOR_AFTERS_MAX];
    int after_count;
    int afters_running;
    /** Editor_AbandonStroke: the abandoned stroke's last request (0 none),
     *  the History's applied count before it, and `abandon_ready` once that
     *  request is answered (Editor_PumpFacts then takes it back). */
    uint32_t abandon_ticket;
    int abandon_applied_before;
    int abandon_ready;

    /** The edit queue (editor.c): a ring of EDITOR_INTENTS_MAX, oldest at
     *  `intent_first`; `intent_open` 1 while the head's history bracket is
     *  open (its echoes are arriving). */
    struct Editor_Intent* intents;
    /** Documents being opened without waiting (Editor_OpenDocAsync), and
     *  the ones whose open failed lately (ticket 0, `failed_ms` set): not
     *  asked again for EDITOR_OPEN_RETRY_MS. */
    struct Editor_PendingOpen opens[EDITOR_OPENS_MAX];
    int open_count;
    /** Opens begun since the last time none was pending (the status line's
     *  "3 of 16"). */
    int opens_batch;
    /** A world load went on without a square whose document was still on its
     *  way (Editor_LoadSquare -1): the app reloads the scene once they are in. */
    int squares_deferred;
    int intent_first;
    int intent_count;
    int intent_open;
    /** Requests among them (marks excluded), and when the oldest unanswered
     *  one was issued (ms, 0 none). */
    int intents_waiting;
    double intents_since_ms;
    /** The intent the current Apply / Undo / Redo call issued: answered
     *  inside the call (an embedded server), its result is returned rather
     *  than reported. */
    uint32_t watch_ticket;
    int watch_done;
    enum EditorHost_Status watch_status;
    uint32_t watch_extra;
    Editor_EditReportFn edit_report;
    void* edit_report_ctx;

    /** The view state this window draws and shares with its Client's other
     *  views (editor_view_state.h): its one writer path is
     *  EditorViewStateLink_Set; Editor_OpenHost initialises it. */
    struct EditorViewStateLink view_state;

    /** Moves when a document already in the mirror was filled again from the
     *  server (Editor_ReloadDocAsync: its file changed outside the editor). A
     *  panel that keeps a parse of a document keys on it with last_cmd_seq. */
    uint32_t reload_serial;

    /** Moves when the server says documents were saved (FACT_SAVED): a panel
     *  that shows where a document's save goes reads it again (the Record
     *  panel's file after a world's first save of another world's record). */
    uint32_t saved_serial;

    /** REQ_UNSAVED_LIST, asked once after the host opens (a window that
     *  joined a session holds none of the edits before it): its ticket while
     *  on its way, taken in stream order by the answer hook. */
    int unsaved_asked;
    uint32_t unsaved_ticket;
};

/**
 * Open a session over an already-opened host — the general form.
 *
 * The host is how the session reaches its content tree, and since the
 * MapEditor became the ToriRSMapEd server it is normally one of the
 * editor_host_remote.c bindings: the embedded server or the torirsmaped
 * daemon. The session takes ownership; Editor_Close closes it.
 *
 * @param label    what to call the tree in messages ("OSRS-Content/…",
 *                 "maped://localhost:43610").
 * @param profile  cache identity, for the terrain codec's tile widths.
 *
 * Takes the content-tree lock if it can. Returns 1 always — a session that
 * could not lock is read-only, not a failure; check `writable`.
 */
int
Editor_OpenHost(
    struct Editor* editor,
    const struct EditorHost* host,
    const char* label,
    const struct RSCache* profile);

/**
 * Convenience form: an embedded ToriRSMapEd over a local content tree — the
 * whole client-server loop in one process, one call.
 *
 * @param content_dir  the revision content root holding `maps/`.
 * @param repo_root    the repository the server builds and runs a session from
 *                     (RUN, CHECK); NULL when it has none.
 *
 * Returns 0 when the embedded server could not start.
 */
int
Editor_Open(
    struct Editor* editor,
    const char* content_dir,
    const char* repo_root,
    const struct RSCache* profile);

void
Editor_Close(struct Editor* editor);

/**
 * Load a square's text into the document and seed the provider with what it
 * derives to, so the next world load meshes the file rather than the bake.
 *
 * Seeding rather than converting in place is what keeps the editor off the
 * baked cache entirely: the world load task skips a square the provider
 * already holds, so the text wins by being there first.
 *
 * Never waits: a square whose document is not in the mirror yet is asked for
 * (Editor_OpenDocAsync) and this load goes on without it, showing what the
 * cache has there; `squares_deferred` is set, and the app reloads the scene
 * once every such document is in (app_map_editor_deferred_tick). The status
 * line counts them (Editor_OpensProgress).
 *
 * Returns 1 on success, 0 when the square cannot be read, -1 while its
 * document is on its way.
 */
int
Editor_LoadSquare(
    struct Editor* editor,
    struct CacheProvider* provider,
    int map_x,
    int map_z);

/**
 * Open any document in the mirror — a square (without seeding the provider;
 * Editor_LoadSquare does that), a spawn file, a config record, an interface,
 * a script — by asking the authority for its current text (DOC_OPEN).
 * Re-opening a loaded document re-syncs it from the authority. A SQUARE key
 * may carry its storage ("maps/torirs/m16_101").
 *
 * Returns 1 on success.
 */
/**
 * Open (kind, key) in the mirror WITHOUT waiting: 1 when it is loaded (now,
 * or already); 0 while its DOC_OPEN is on its way (ask again on a later
 * frame: the answer is applied where it falls among the facts, by the answer
 * hook); -1 when the server could not open it (or did not lately: a failure
 * is remembered for EDITOR_OPEN_RETRY_MS). A server in this process answers
 * inside the call, so there it is Editor_OpenDoc.
 */
int
Editor_OpenDocAsync(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/** DOC_OPENs begun by Editor_OpenDocAsync and not yet answered. */
int
Editor_OpensPending(const struct Editor* editor);

/** Fill (kind, key) again from the server, without waiting: its file changed
 *  outside the editor and the server read it again (FACT_CATALOG_CHANGED).
 *  Only a document the mirror holds with no unsaved edits; 1 when asked. */
int
Editor_ReloadDocAsync(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/** 1 while an edit, Undo, Redo, create or copy this window sent is not yet
 *  answered. The mirror marks a document unsaved only when the edit's echo
 *  comes back, so "nothing unsaved" is true only with none of these on its
 *  way: a guard that asked the dirty flags alone ran Close or Quit over an
 *  edit still in flight. */
int
Editor_EditsInFlight(const struct Editor* editor);

/** The squares whose documents are on their way, as (map_x, map_z) pairs in
 *  `out_xz` (at most `max` pairs); returns how many were written. */
int
Editor_SquaresPendingList(
    const struct Editor* editor,
    int* out_xz,
    int max);

/** 1 while square (map_x, map_z)'s document is on its way (any storage). */
int
Editor_SquarePending(
    const struct Editor* editor,
    int map_x,
    int map_z);

/** The opens of the current batch (since nothing was pending): how many are
 *  in, of how many, and the first key still on its way (NULL when none). */
const char*
Editor_OpensProgress(
    const struct Editor* editor,
    int* out_done,
    int* out_total);

int
Editor_OpenDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/** Tell the authority this session no longer looks at (kind, key). The
 *  mirror keeps its copy. */
void
Editor_CloseDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/** Save one document on the authority. Returns 1 when written, 0 when it had
 *  nothing unsaved, -1 when the server is read-only or the save failed. */
int
Editor_SaveDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/**
 * New square (design #squares): DOC_CREATE on the authority with the storage
 * and template the New dialog chose, then open the created square in this
 * mirror. EDITOR_HOST_REFUSED when the key already exists in that storage.
 * Nothing is written to disk until a save. A request with `join_stroke`
 * (between StrokeBegin and StrokeEnd, to a server with
 * TORIRSMAPED_CAP_DOC_CREATE_STROKE; both asserted) puts the fill in that
 * stroke's undo step and History row.
 */
enum EditorHost_Status
Editor_CreateSquare(
    struct Editor* editor,
    const struct EditorHost_DocCreate* request);

/**
 * Editor_CreateSquare without waiting: the DOC_CREATE joins the edit queue
 * (its History row after every edit still pending, a second create behind
 * the first) and returns; when it is answered and the square is in the
 * mirror, `done` runs with the status (Editor_AfterFn). OK when queued;
 * otherwise the status at once (IO_ERROR: the link is gone or the queue is
 * full) and `done` does not run. `ctx` (ctx_size <= EDITOR_AFTER_CTX_MAX
 * bytes, may be NULL with 0) is copied. The window's path: the synchronous
 * Editor_CreateSquare is for tests and an in-process server.
 */
enum EditorHost_Status
Editor_CreateSquareBegin(
    struct Editor* editor,
    const struct EditorHost_DocCreate* request,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size);

/**
 * Copy a loc / npc / obj definition (CFG "<type>:<name>") to `new_name` with
 * a fresh id: SAVE_AS on the authority (one undo step: the id line, the
 * client membership line, the new block with every field of the source),
 * then open "<type>:<new_name>" in this mirror. `out_id` (may be NULL) gets
 * the new id. EDITOR_HOST_REFUSED when the name is taken or not a name.
 */
/** Editor_CopyRecord without waiting, as Editor_CreateSquareBegin: `done`
 *  gets the new id once the copy is answered and open in the mirror. */
enum EditorHost_Status
Editor_CopyRecordBegin(
    struct Editor* editor,
    const char* type,
    const char* name,
    const char* new_name,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size);

/** What this window still waits for from its server, as a sentence (an edit
 *  unanswered, a create or copy on its way, a document loading, a save), or
 *  NULL when nothing: the agent's `wait until=idle`. */
const char*
Editor_BusyWith(const struct Editor* editor);

enum EditorHost_Status
Editor_CopyRecord(
    struct Editor* editor,
    const char* type,
    const char* name,
    const char* new_name,
    int* out_id);

/**
 * Apply an edit: submit it to the authority; its echo, when it comes back,
 * changes the mirror, marks it dirty and queues the squares it invalidates —
 * the same three effects the local apply used to have, now guaranteed to
 * match every other client's, because everyone applied the same echo.
 *
 * Never waits (design "Debugging while editing": the window does not stall
 * on its server). The command is sent and the wire pumped once: a server in
 * this process has answered by then, so the echo is applied when this
 * returns, as it always was; a server in its own process answers on a later
 * frame (Editor_PumpFacts). Edits apply in the order they were issued,
 * whatever their answers' timing; a refusal that comes later is reported
 * (Editor_SetEditReport).
 *
 * Returns 1 when the command was sent (and, when answered already, was
 * accepted); 0 when it was refused at once, or the link is gone, or the
 * server is EDITOR_INTENTS_MAX intents behind.
 */
int
Editor_Apply(
    struct Editor* editor,
    const struct Editor_Cmd* command);

/** Undo/redo the newest history group ON THE SERVER — the history is the
 *  authority's, shared by every client. Never waits: the commands reverted
 *  when answered at once (0: nothing to undo), or -1 while the answer is
 *  still to come (Editor_SetEditReport says how many it reverted). An Undo
 *  issued behind pending edits undoes after them. */
int
Editor_Undo(struct Editor* editor);

int
Editor_Redo(struct Editor* editor);

/** This window's requests the server has not answered yet (marks excluded),
 *  and for how many ms the oldest of them has waited (0 when none). */
int
Editor_EditsPending(
    const struct Editor* editor,
    int* out_waited_ms);

/**
 * Wait until every edit issued so far is answered and its echo applied: for
 * the few callers that must read the result in the same frame (a builder
 * that undoes its half-made step on failure, the History panel's jump). A
 * wait, reported in the log past TORIRS_MAPED_BLOCK_WARN_MS; no wait at all
 * when nothing is pending.
 */
void
Editor_Settle(struct Editor* editor);

/**
 * A builder's stroke that refused part way (a splice plan another window
 * changed under it): what of it the server applied is taken back once its
 * answers are in -- an Undo when the History then reads more than
 * `applied_before` applied commands -- so half an edit is never left. Never
 * waits: with an in-process server it is done here; else in a later
 * Editor_PumpFacts. An edit sent after the stroke and before its answers
 * leaves it to the user (said in the log): an Undo then would take back
 * that edit, not the stroke.
 */
void
Editor_AbandonStroke(
    struct Editor* editor,
    int applied_before);

/** Where the answers that arrive after their call returned are told (a
 *  refused edit, an Undo's count). NULL stops. */
void
Editor_SetEditReport(
    struct Editor* editor,
    Editor_EditReportFn report,
    void* ctx);

/** A labelled row boundary for an intent whose commands do not say what it
 *  was ("New trigger ..."): Editor_HistoryBreak, in order with the edits
 *  still pending. */
void
Editor_HistoryLabel(
    struct Editor* editor,
    const char* label);

/** Group every command until StrokeEnd into one undo step (a brush drag). */
void
Editor_StrokeBegin(struct Editor* editor);

/** The mirror's derived history (read only): one summary per undo group,
 *  `applied` the position, `serial` bumping on every change. */
const struct Editor_History*
Editor_GetHistory(const struct Editor* editor);

/** Name the action the open (or next) undo group records -- "Raise",
 *  "nudge locs" -- for the History panel's row. Affects nothing else. */
void
Editor_HistoryName(
    struct Editor* editor,
    const char* verb);

void
Editor_StrokeEnd(struct Editor* editor);

/**
 * Apply every pending broadcast from the server to the mirror: other
 * clients' edits, save confirmations, and this Client's shared-state
 * changes (forwarded to `on_state`). Editor_DrainRebuilds calls this, so a
 * session that rebuilds each frame is always current; call it directly when
 * acting on the mirror outside that cadence.
 */
int
Editor_PumpFacts(struct Editor* editor);

/** Publish one shared-state field to this session's Client — selection,
 *  tool, catalog pick. Semantics live with the subscribers; see
 *  enum ToriRSMapEdStateKey for the registry. */
int
Editor_StateSet(
    struct Editor* editor,
    uint32_t key,
    const int32_t* values,
    int count);

/** Register where shared-state facts land. One registrant; NULL clears. */
void
Editor_SetStateCallback(
    struct Editor* editor,
    void (*on_state)(void* user_data, uint32_t key, const int32_t* values, int count),
    void* user_data);

/**
 * Push the document's current derivation of every queued square back into the
 * provider and clear the queue.
 *
 * Returns the squares that need a world rebuild as (map_x, map_z) pairs, so
 * the caller can hand them to the load path. Call once per frame.
 */
int
Editor_DrainRebuilds(
    struct Editor* editor,
    struct CacheProvider* provider,
    int* out_coords,
    int max);

/**
 * Write every dirty document back to the content tree as text.
 *
 * Only the halves that changed are written — a terrain edit does not rewrite
 * the square's `.jl2` — and each file lands atomically. Saving writes text
 * and stops there: the caches the game reads are rebuilt by a RUN (the Live
 * panel), which the user asks for explicitly.
 *
 * Returns the number of documents saved, or -1 when the session is read-only.
 */
int
Editor_SaveAll(struct Editor* editor);

/**
 * Editor_SaveAll without waiting: SAVE_ALL is sent and the window goes on
 * drawing while the server writes. 1 when a save is running (this one, or
 * one already in flight, which this joins), 0 when the link refused it. An
 * embedded server answers inside this call, so its save is done on return.
 */
int
Editor_SaveAllBegin(struct Editor* editor);

/** 1 once the save Editor_SaveAllBegin started is done, with `*out_saved` as
 *  Editor_SaveAll returns it (FACT_SAVED already applied to the mirror); 0
 *  while it runs or when none was started. Never waits. */
int
Editor_SaveAllTake(
    struct Editor* editor,
    int* out_saved);

/** 1 while a save begun by Editor_SaveAllBegin has not been taken. */
int
Editor_SaveAllRunning(const struct Editor* editor);

#endif
