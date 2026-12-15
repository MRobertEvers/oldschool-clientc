/*
 * ToriRSMapEd's core: intents in, the authoritative document mutated, facts
 * out — to the requester and, for document changes, to every session.
 *
 * The file operations are editor_host_local.c doing exactly what it did when
 * the client called it directly; this file moves the call across a wire and
 * puts the document between the wire and the disk. What is worth reading is
 * the framing loop in session_pump — the one place a malformed stream can be
 * noticed, and it must end the session rather than resync, because a
 * length-prefixed stream with a bad length has no resync point.
 */

#include "rscache_nameids.h"
#include "torirs_maped.h"
#include "torirs_maped_files.h"
#include "torirs_maped_catalog.h"
#include "torirs_maped_view.h"
#include "torirs_maped_build.h"
#include "torirs_maped_live.h"
#include "torirs_maped_watch_set.h"
#include "torirs_maped_accounts.h"
#include "torirs_maped_import.h"
#include "torirs_maped_revconfig.h"

#include "editor/editor_alloc.h"
#include "editor/editor_cfg.h"
#include "editor/editor_doc.h"
#include "editor/editor_jm2.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "log/torirs_log.h"

/* The pump trace (TORIRS_MAPED_PUMP_TRACE), defined beside ToriRSMapEd_SessionPump. */
static double
ToriRSMapEd_PumpTraceNow(void);
static void
ToriRSMapEd_PumpTraceSpan(const char* what, int type, double t0);

/* Views (torirs_maped_view.c, compiled into this unit at its end). */
static int
view_state_set_intercept(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t key);
static void
view_session_gone(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session);
static void
handle_spawn_view(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);

/* Builds, RUN and the live link (torirs_maped_build.c, torirs_maped_live.c,
 * compiled into this unit at its end). */
static struct ToriRSMapEdJobs* jobs_create(void);
static void jobs_free(struct ToriRSMapEd* maped);
static void jobs_note_saved(
    struct ToriRSMapEd* maped,
    const struct Editor_DocRef* rows,
    int count);
static void handle_build(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);
static void handle_run(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length);
static void handle_submit(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);
static void handle_live(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);
static void catalog_atlas_changed(
    struct ToriRSMapEd* maped,
    int disk_changed);
static void catalog_saved(struct ToriRSMapEd* maped);
static void saved_paths_clear(struct ToriRSMapEd* maped);
/* Accounts (torirs_maped_accounts.c, compiled into this unit after the live
 * half: it reads the jobs' player list). */
static void handle_accounts(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);
static void acct_state_drop(struct ToriRSMapEd* maped);
/* Revconfig management (torirs_maped_revconfig.c, compiled into this unit
 * after the session's half): 1 when `type` was one of its requests. */
static int handle_revconfig_manage(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);
/* REQ_REVCONFIG_LIST (torirs_maped_session_wire.c, compiled into this unit
 * last). */
static void handle_revconfig_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length);
/* FILE_LIST / FILE_READ (torirs_maped_files_wire.c, compiled into this unit
 * last). */
static void handle_file_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);
static void handle_file_read(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);
/* REQ_WORLD and the editor links (torirs_maped_links_wire.c, compiled into
 * this unit last). */
static void handle_world(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped);
static void handle_links(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);
/* The content tree's watcher and REQ_CATALOG_REVALIDATE (torirs_maped_watch.c,
 * compiled into this unit last). */
static void handle_catalog_revalidate(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped);
/* Import a chunk (torirs_maped_import_wire.c, compiled into this unit last). */
static void handle_import(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length);

/* ------------------------------------------------------------------ */
/* Server lifecycle                                                    */
/* ------------------------------------------------------------------ */

/** ToriRSMapEd_Open, with the tree lock at `lock_path` (a session's own,
 *  named `lock_label` in a refusal) when given, else the tree-wide one. */
static void
maped_open(
    struct ToriRSMapEd* maped,
    const char* content_dir,
    const char* repo_root,
    const char* lock_path,
    const char* lock_label)
{
    assert(maped);
    assert(content_dir);

    memset(maped, 0, sizeof(*maped));
    Editor_HostOpenLocal(&maped->files, content_dir, repo_root);
    if( lock_path )
        Editor_HostLocalSetLockPath(&maped->files, lock_path, lock_label);
    snprintf(maped->content_dir, sizeof(maped->content_dir), "%s", content_dir);
    snprintf(maped->repo_root, sizeof(maped->repo_root), "%s", repo_root ? repo_root : "");
    maped->open = 1;

    /* The document never derives here — deriving needs the cache profile,
     * which lives in the clients. NULL profile spells exactly that. */
    Editor_DocInit(&maped->doc, NULL);
    Editor_UndoInit(&maped->undo);

    /* The server is the single writer, so the tree lock is its to hold for
     * its whole lifetime — not something clients take turns at. */
    maped->writable =
        maped->files.vtable->session(maped->files.user_data, 1) == EDITOR_HOST_OK;
    if( !maped->writable )
    {
        snprintf(maped->read_only_reason, sizeof(maped->read_only_reason), "%s",
            Editor_HostLocalLockHolder(&maped->files));
        TORIRS_LOG("torirsmaped: serving read-only: %s\n", maped->read_only_reason);
    }

    /* The catalog reads nothing here: the service pass warm-builds it in
     * slices (ToriRSMapEdCatalog_Service), a request before that finishes it. */
    maped->catalog = ToriRSMapEdCatalog_Create(content_dir);
    maped->capabilities
        |= TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_PROGRESS | TORIRSMAPED_CAP_CATALOG_SQUARE_LOCS
           | TORIRSMAPED_CAP_CATALOG_USES | TORIRSMAPED_CAP_CATALOG_SQUARES_NOWAIT
           | TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT | TORIRSMAPED_CAP_CATALOG_CHANGED;
    /* DOC_CREATE joins an open stroke when asked (the instance helper). */
    maped->capabilities |= TORIRSMAPED_CAP_DOC_CREATE_STROKE;
    /* A joining window asks what is unsaved (REQ_UNSAVED_LIST). */
    maped->capabilities |= TORIRSMAPED_CAP_UNSAVED_LIST;
    /* The world it serves, and the editor links over its tree
     * (torirs_maped_links_wire.c): a client never reads the tree itself. */
    maped->capabilities |= TORIRSMAPED_CAP_WORLD | TORIRSMAPED_CAP_LINKS | TORIRSMAPED_CAP_IMPORT;
    /* FILE_LIST / FILE_READ: the tree, read only (torirs_maped_files.h). */
    maped->capabilities |= TORIRSMAPED_CAP_FILES;
    /* New, New from, Open revconfig's states, Changes (torirs_maped_revconfig.h). */
    maped->capabilities |= TORIRSMAPED_CAP_REVCONFIG_MANAGE;

    /* Builds and the live link: empty until a host binds them, or the
     * environment names a live dir (torirs_maped_live.h; a session sets it to
     * its folder). No repo root: no builds, so no live binding either. */
    maped->jobs = jobs_create();
    if( repo_root )
        ToriRSMapEd_BindLiveFromEnv(maped, repo_root, content_dir);
}

void
ToriRSMapEd_Open(
    struct ToriRSMapEd* maped,
    const char* content_dir,
    const char* repo_root)
{
    maped_open(maped, content_dir, repo_root, NULL, NULL);
}

void
ToriRSMapEd_Close(struct ToriRSMapEd* maped)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !maped )
        return;

    if( maped->open )
    {
        /* session.json first: a tool must not find a session that is going,
         * and what follows (stopping a build, the game server) can take
         * longer than a closing editor waits. */
        ToriRSMapEd_SessionDetach(maped);
        maped->files.vtable->session(maped->files.user_data, 0);
        Editor_HostClose(&maped->files);
        Editor_DocFree(&maped->doc);
        Editor_UndoFree(&maped->undo);
        ToriRSMapEdCatalog_Free(maped->catalog);
        maped->catalog = NULL;
        saved_paths_clear(maped);
        ToriMem_Free(ToriMem_Editor(), maped->saved_paths);
        maped->saved_paths = NULL;
        maped->saved_path_cap = 0;
        /* Stops a running build and whatever the live link launched. */
        jobs_free(maped);
        acct_state_drop(maped);
        ToriRSMapEd_WatchStop(maped);
        ToriRSMapEdChangeSet_Free(maped->changes);
        maped->changes = NULL;
        ToriRSMapEd_LinksClose(maped);
        ToriRSMapEd_LinksStateFree(&maped->links_state);
        ToriRSMapEd_TriggerIndexFree(&maped->links_session_index);
        ToriRSMapEd_CompileSetFree(&maped->links_session_set);
        maped->links_loaded = 0;
        maped->open = 0;
    }
}

void
ToriRSMapEd_SessionInit(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdTransport* transport)
{
    int slot = -1;

    assert(session);
    assert(maped);
    assert(transport);

    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        if( !maped->sessions[i] )
        {
            slot = i;
            break;
        }
    }
    assert(slot >= 0);

    memset(session, 0, sizeof(*session));
    session->transport = *transport;
    session->alive = 1;
    session->maped = maped;
    maped->sessions[slot] = session;
}

int
ToriRSMapEd_SessionAlive(const struct ToriRSMapEdSession* session)
{
    assert(session);
    return session->alive;
}

void
ToriRSMapEd_SessionFree(struct ToriRSMapEdSession* session)
{
    if( !session )
        return;

    if( session->maped )
    {
        /* Its camera key goes with it (torirs_maped_view.h). */
        view_session_gone(session->maped, session);
        for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
        {
            if( session->maped->sessions[i] == session )
                session->maped->sessions[i] = NULL;
        }
        session->maped = NULL;
    }
    ToriRSMapEd_BufFree(&session->in);
    session->alive = 0;
}

static int
send_frame(
    struct ToriRSMapEdSession* session,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length)
{
    uint8_t header[TORIRSMAPED_FRAME_HEADER];

    assert(session);
    assert(payload || length == 0);

    ToriRSMapEd_WriteU32(header, type);
    ToriRSMapEd_WriteU32(header + 4, length);

    if( session->transport.send(session->transport.ctx, header, sizeof(header)) < 0 )
    {
        session->alive = 0;
        return 0;
    }
    if( length > 0
        && session->transport.send(session->transport.ctx, payload, (int)length) < 0 )
    {
        session->alive = 0;
        return 0;
    }
    return 1;
}

static void
send_status_extra(
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    uint32_t extra)
{
    uint8_t payload[12];

    ToriRSMapEd_WriteU32(payload, request);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)status);
    ToriRSMapEd_WriteU32(payload + 8, extra);
    send_frame(session, TORIRSMAPED_FACT_STATUS, payload, sizeof(payload));
}

static void
send_status(
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status)
{
    send_status_extra(session, request, status, 0);
}

/** A state fact to one Client's connections only. Selection and tool are a
 *  session's own business; another Client editing the same world never
 *  hears them. */
static void
broadcast_group(
    struct ToriRSMapEd* maped,
    uint32_t client_id,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length)
{
    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        if( session && session->alive && session->client_id == client_id )
            send_frame(session, type, payload, length);
    }
}

static void
send_buf(
    struct ToriRSMapEdSession* session,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload)
{
    send_frame(
        session,
        type,
        ToriRSMapEd_BufPeek(payload),
        (uint32_t)ToriRSMapEd_BufAvailable(payload));
}

/**
 * One document change to every session, each in the form it speaks: v2
 * peers get the kind-tagged encoding, v1 peers the 144-byte square form —
 * and nothing at all for a command v1 cannot express (a spawn row, a text
 * splice), since a v1 mirror holds no such document.
 */
static void
broadcast_cmd(
    struct ToriRSMapEd* maped,
    const struct Editor_Cmd* command,
    enum Editor_CmdDirection direction)
{
    struct ToriRSMapEdBuf v2;
    uint8_t v1[8 + TORIRSMAPED_CMD_WIRE_V1];
    int has_v1;

    maped->seq++;
    memset(&v2, 0, sizeof(v2));
    ToriRSMapEd_PutU32(&v2, maped->seq);
    ToriRSMapEd_PutU32(&v2, (uint32_t)direction);
    ToriRSMapEd_CmdEncode(command, &v2);

    ToriRSMapEd_WriteU32(v1, maped->seq);
    ToriRSMapEd_WriteU32(v1 + 4, (uint32_t)direction);
    has_v1 = ToriRSMapEd_CmdEncodeV1(command, v1 + 8);

    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        if( !session || !session->alive )
            continue;
        if( session->version >= TORIRSMAPED_PROTO_VERSION )
            send_buf(session, TORIRSMAPED_FACT_CMD, &v2);
        else if( has_v1 )
            send_frame(session, TORIRSMAPED_FACT_CMD, v1, sizeof(v1));
    }
    ToriRSMapEd_BufFree(&v2);
}

/**
 * What landed on disk, to every session in its own form: v2 rows of
 * (kind, key), or for v1 peers the squares among them as coordinates (and
 * nothing when no square was saved — a v1 mirror holds only squares).
 */
static void
broadcast_saved(
    struct ToriRSMapEd* maped,
    const struct Editor_DocRef* rows,
    int count)
{
    struct ToriRSMapEdBuf v2;
    struct ToriRSMapEdBuf v1;
    uint32_t squares = 0;

    if( count <= 0 )
        return;
    /* What RUN's next reload names (torirs_maped_build.c). */
    jobs_note_saved(maped, rows, count);

    memset(&v2, 0, sizeof(v2));
    memset(&v1, 0, sizeof(v1));
    ToriRSMapEd_PutU32(&v2, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        ToriRSMapEd_PutU32(&v2, (uint32_t)rows[i].kind);
        ToriRSMapEd_PutString(&v2, rows[i].key);
        if( rows[i].kind == EDITOR_DOC_SQUARE )
            squares++;
    }
    ToriRSMapEd_PutU32(&v1, squares);
    for( int i = 0; i < count; i++ )
    {
        int map_x;
        int map_z;
        if( rows[i].kind != EDITOR_DOC_SQUARE
            || !Editor_SquareKeyParse(rows[i].key, &map_x, &map_z) )
            continue;
        ToriRSMapEd_PutU32(&v1, (uint32_t)map_x);
        ToriRSMapEd_PutU32(&v1, (uint32_t)map_z);
    }

    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        if( !session || !session->alive )
            continue;
        if( session->version >= TORIRSMAPED_PROTO_VERSION )
            send_buf(session, TORIRSMAPED_FACT_SAVED, &v2);
        else if( squares > 0 )
            send_buf(session, TORIRSMAPED_FACT_SAVED, &v1);
    }
    ToriRSMapEd_BufFree(&v2);
    ToriRSMapEd_BufFree(&v1);
}

static void
handle_square_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped)
{
    int count = 0;
    int* coords = NULL;
    enum EditorHost_Status status;
    uint8_t* payload;
    uint32_t length;

    /* Probe for the total, then fetch it whole: the reply names every square
     * or none, never a silent prefix. */
    status = maped->files.vtable->square_list(maped->files.user_data, NULL, 0, &count);
    if( status == EDITOR_HOST_OK && count > 0 )
    {
        coords = ToriMem_Alloc(ToriMem_Editor(), (size_t)count * 2 * sizeof(*coords));
        status = maped->files.vtable->square_list(
            maped->files.user_data, coords, count, &count);
    }
    if( status != EDITOR_HOST_OK )
        count = 0;

    length = 8 + (uint32_t)count * 8;
    payload = ToriMem_Alloc(ToriMem_Editor(), length);
    ToriRSMapEd_WriteU32(payload, (uint32_t)status);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        ToriRSMapEd_WriteU32(payload + 8 + (uint32_t)i * 8, (uint32_t)coords[i * 2]);
        ToriRSMapEd_WriteU32(payload + 12 + (uint32_t)i * 8, (uint32_t)coords[i * 2 + 1]);
    }
    send_frame(session, TORIRSMAPED_FACT_SQUARE_LIST, payload, length);
    ToriMem_Free(ToriMem_Editor(), payload);
    ToriMem_Free(ToriMem_Editor(), coords);
}

static void
handle_square_load(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    int map_x;
    int map_z;
    struct EditorHost_Blob jm2 = { NULL, 0 };
    struct EditorHost_Blob jl2 = { NULL, 0 };
    enum EditorHost_Status status;
    uint32_t jm2_plus;
    uint32_t jl2_plus;
    uint8_t* payload;
    uint32_t total;

    if( length != 8 )
    {
        session->alive = 0;
        return;
    }
    map_x = (int)ToriRSMapEd_ReadU32(body);
    map_z = (int)ToriRSMapEd_ReadU32(body + 4);

    status = maped->files.vtable->square_load(
        maped->files.user_data, map_x, map_z, &jm2, &jl2);

    jm2_plus = jm2.data ? (uint32_t)jm2.size + 1 : 0;
    jl2_plus = jl2.data ? (uint32_t)jl2.size + 1 : 0;

    total = 12 + (uint32_t)jm2.size + (uint32_t)jl2.size;
    payload = ToriMem_Alloc(ToriMem_Editor(), total);
    ToriRSMapEd_WriteU32(payload, (uint32_t)status);
    ToriRSMapEd_WriteU32(payload + 4, jm2_plus);
    ToriRSMapEd_WriteU32(payload + 8, jl2_plus);
    if( jm2.size > 0 )
        memcpy(payload + 12, jm2.data, jm2.size);
    if( jl2.size > 0 )
        memcpy(payload + 12 + jm2.size, jl2.data, jl2.size);

    send_frame(session, TORIRSMAPED_FACT_SQUARE_LOAD, payload, total);
    ToriMem_Free(ToriMem_Editor(), payload);
    Editor_HostBlobFree(&jm2);
    Editor_HostBlobFree(&jl2);
}

/* ---- the files a request's saves wrote, for the catalog (catalog_saved) ---- */

static void
saved_paths_clear(struct ToriRSMapEd* maped)
{
    for( int i = 0; i < maped->saved_path_count; i++ )
        ToriMem_Free(ToriMem_Editor(), maped->saved_paths[i]);
    maped->saved_path_count = 0;
}

/** Note content-relative `rel` as written or removed by this request; once. */
static void
saved_path_add(
    struct ToriRSMapEd* maped,
    const char* rel)
{
    for( int i = 0; i < maped->saved_path_count; i++ )
    {
        if( strcmp(maped->saved_paths[i], rel) == 0 )
            return;
    }
    if( maped->saved_path_count == maped->saved_path_cap )
    {
        int const cap = maped->saved_path_cap ? maped->saved_path_cap * 2 : 16;
        maped->saved_paths = ToriMem_Realloc(ToriMem_Editor(), maped->saved_paths, (size_t)cap * sizeof(char*));
        assert(maped->saved_paths);
        maped->saved_path_cap = cap;
    }
    maped->saved_paths[maped->saved_path_count] = ToriMem_Strdup(ToriMem_Editor(), rel);
    assert(maped->saved_paths[maped->saved_path_count]);
    maped->saved_path_count++;
    /* The journal of the changed set: a Submit saves and builds at once,
     * before the watcher's event for this write could arrive. */
    if( maped->changes )
        ToriRSMapEdChangeSet_Note(maped->changes, rel);
}

/** Whether a file call that returned `status` may have changed the tree: OK,
 *  or an IO_ERROR part way (an interface's .if renamed into place, its
 *  .compack not). LOCKED and REFUSED write nothing. */
static int
saved_status_wrote(enum EditorHost_Status status)
{
    return status == EDITOR_HOST_OK || status == EDITOR_HOST_IO_ERROR;
}

/** The file(s) a doc_save(kind, key, part) that returned `status` wrote or
 *  removed: Editor_HostDocPath's, and an interface's sibling .compack (the
 *  local binding rewrites it beside the .if). A scratch square names none. */
static void
saved_doc_note(
    struct ToriRSMapEd* maped,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    enum EditorHost_Status status)
{
    char rel[1024];
    size_t length;

    if( !saved_status_wrote(status) )
        return;
    /* What the save actually wrote: a record's base block may land in another
     * file than its key names today (editor_host_local.c cfg_base_save), and
     * a list beside it. */
    for( int i = 0; i < Editor_HostLocalSavedCount(); i++ )
        saved_path_add(maped, Editor_HostLocalSaved(i));
    if( !Editor_HostDocPath(maped->content_dir, kind, key, part, rel, sizeof(rel)) )
        return;
    saved_path_add(maped, rel);
    length = strlen(rel);
    if( kind == EDITOR_DOC_IFACE && length > 3 && strcmp(rel + length - 3, ".if") == 0 )
    {
        snprintf(rel + length - 3, sizeof(rel) - (length - 3), ".compack");
        saved_path_add(maped, rel);
    }
}

/** The active world's square storage, "maps/<world>" (maps/torirs), or ""
 *  when the active pack revconfig has no folder of its own. A frozen
 *  revision's (maps/osrs1) is read here; its saves are refused by
 *  save_changes_frozen_client. */
static void
maped_world_storage(
    const struct ToriRSMapEd* maped,
    char* out,
    size_t out_size)
{
    char world[64];
    char label[64];

    out[0] = '\0';
    (void)Editor_AllocWorld(maped->content_dir, world, sizeof(world), label, sizeof(label));
    if( world[0] )
        snprintf(out, out_size, "maps/%s", world);
}

/** A whole file under the content root, NUL-terminated; NULL when absent.
 *  Free with ToriMem_Free. */
static char*
maped_read_rel(
    const struct ToriRSMapEd* maped,
    const char* rel,
    size_t* out_size)
{
    char path[2300];
    FILE* f;
    long size;
    char* data;

    *out_size = 0;
    snprintf(path, sizeof(path), "%s/%s", maped->content_dir, rel);
    f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(f);
        return NULL;
    }
    data = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
    assert(data);
    *out_size = fread(data, 1, (size_t)size, f);
    data[*out_size] = '\0';
    fclose(f);
    return data;
}

/**
 * The world's own pack line for square `bare` (m50_50) in
 * pack/<world>/5_maps.pack: `<gid> = <bare> file("<world>/<bare>")`, the
 * line tools/pack_revconfig_init.py writes for a world's own file of a
 * group the cache has (WORLD_KIND_DIRS). OK when it already says so; a
 * square the cache lacks gets its own line, group (x << 8) | z in id order.
 * ABSENT when that group id is another name's, or there is no such pack.
 */
static enum EditorHost_Status
maped_world_map_line(
    struct ToriRSMapEd* maped,
    const char* world,
    const char* bare,
    int map_x,
    int map_z)
{
    char rel[256];
    char want[160];
    size_t size = 0;
    char* text;
    char* line;
    char* found = NULL;
    size_t found_end = 0;
    /* Where a new group's line goes: before the first line with a larger id. */
    size_t insert_at = (size_t)-1;
    long const gid = ((long)map_x << 8) | (long)map_z;
    int gid_taken = 0;
    enum EditorHost_Status status = EDITOR_HOST_ABSENT;

    snprintf(rel, sizeof(rel), "pack/%s/5_maps.pack", world);
    snprintf(want, sizeof(want), " file(\"%s/%s\")", world, bare);
    text = maped_read_rel(maped, rel, &size);
    if( !text )
        return EDITOR_HOST_ABSENT;
    for( line = text; *line; )
    {
        char* end = strchr(line, '\n');
        size_t const length = end ? (size_t)(end - line) : strlen(line);
        const char* eq = memchr(line, '=', length);

        if( eq && line[0] != ';' )
        {
            const char* name = eq + 1;
            size_t name_length;
            long const line_gid = strtol(line, NULL, 10);

            if( line_gid == gid )
                gid_taken = 1;
            if( line_gid > gid && insert_at == (size_t)-1 )
                insert_at = (size_t)(line - text);

            while( *name == ' ' || *name == '\t' )
                name++;
            name_length = strcspn(name, " \t\r\n");
            if( name_length == strlen(bare) && strncmp(name, bare, name_length) == 0 )
            {
                found = line;
                found_end = (size_t)(line - text) + length;
                break;
            }
        }
        line = end ? end + 1 : line + length;
    }
    if( found )
    {
        size_t const line_length = found_end - (size_t)(found - text);
        char* stated = memchr(found, '(', line_length) ? strstr(found, " file(\"") : NULL;
        size_t const world_length = strlen(world);

        if( stated && (size_t)(stated - text) < found_end && strncmp(stated + 7, world, world_length) == 0
            && stated[7 + world_length] == '/' )
            status = EDITOR_HOST_OK; /* already the world's (or a redirect to another of its files) */
        else if( stated && (size_t)(stated - text) < found_end )
        {
            /* The revision's file (`file("osrs243/m50_50")`): the world's copy
             * REPLACES it. Kept, a build that does not regenerate the pack
             * first (torirspack build by hand, the committed-pack server
             * caches) would read the old square and the edit would not
             * appear; tools/check_world_files.py fails such a pack. */
            const char* close = memchr(stated + 7, '"', found_end - (size_t)(stated + 7 - text));
            size_t const want_length = strlen(want);
            size_t cut_from;
            size_t cut_to;
            size_t out_size;
            char* out;

            if( !close || close + 1 >= text + found_end || close[1] != ')' )
                status = EDITOR_HOST_REFUSED; /* a line this code cannot read */
            else
            {
                cut_from = (size_t)(stated - text);
                cut_to = (size_t)(close + 2 - text);
                out_size = size - (cut_to - cut_from) + want_length;
                out = ToriMem_Alloc(ToriMem_Editor(), out_size + 1);
                assert(out);
                memcpy(out, text, cut_from);
                memcpy(out + cut_from, want, want_length);
                memcpy(out + cut_from + want_length, text + cut_to, size - cut_to);
                status = Editor_HostLocalWriteFile(&maped->files, rel, out, out_size);
                if( status == EDITOR_HOST_OK )
                    saved_path_add(maped, rel);
                ToriMem_Free(ToriMem_Editor(), out);
            }
        }
        else
        {
            size_t const want_length = strlen(want);
            size_t const cr = (found_end > 0 && text[found_end - 1] == '\r') ? 1 : 0;
            char* out = ToriMem_Alloc(ToriMem_Editor(), size + want_length + 1);

            assert(out);
            memcpy(out, text, found_end - cr);
            memcpy(out + found_end - cr, want, want_length);
            memcpy(out + found_end - cr + want_length, text + found_end - cr, size - (found_end - cr));
            status = Editor_HostLocalWriteFile(&maped->files, rel, out, size + want_length);
            if( status == EDITOR_HOST_OK )
                saved_path_add(maped, rel);
            ToriMem_Free(ToriMem_Editor(), out);
        }
    }
    else if( !gid_taken )
    {
        /* A square the cache lacks: its own group, numbered as the cache
         * numbers every map group, (x << 8) | z, in id order -- the line
         * tools/pack_revconfig_init.py writes for it (MAP_SQUARE). */
        char line_text[200];
        size_t at = insert_at == (size_t)-1 ? size : insert_at;
        int const n = snprintf(line_text, sizeof(line_text), "%ld = %s file(\"%s/%s\")\n", gid, bare, world, bare);
        size_t const need_nl = (at == size && size > 0 && text[size - 1] != '\n') ? 1 : 0;
        char* out = ToriMem_Alloc(ToriMem_Editor(), size + need_nl + (size_t)n + 1);

        assert(n > 0 && (size_t)n < sizeof(line_text));
        assert(out);
        memcpy(out, text, at);
        if( need_nl )
            out[at] = '\n';
        memcpy(out + at + need_nl, line_text, (size_t)n);
        memcpy(out + at + need_nl + n, text + at, size - at);
        status = Editor_HostLocalWriteFile(&maped->files, rel, out, size + need_nl + (size_t)n);
        if( status == EDITOR_HOST_OK )
            saved_path_add(maped, rel);
        ToriMem_Free(ToriMem_Editor(), out);
    }
    ToriMem_Free(ToriMem_Editor(), text);
    return status;
}

/**
 * Move square `index`, open from the tree's maps/, to the active world's
 * own folder before its first save there (docs/PACK_REVCONFIG.md, "The
 * torirs world"): a world states its squares in maps/<world>/ and its pack
 * line points the group there, so the tree's maps/<name> -- which every
 * other revision packs -- is never written. Its member files and filepack
 * are copied; both halves are then written whole. OK with nothing to do
 * (no world, or the square is a world's or scratch already).
 */
static enum EditorHost_Status
square_move_to_world(
    struct ToriRSMapEd* maped,
    int index)
{
    struct Editor_Square* square = &maped->doc.squares[index];
    char storage[EDITOR_DOC_STORAGE_MAX];
    char bare[EDITOR_DOC_KEY_MAX];
    char rel[600];
    size_t size = 0;
    char* filepack;
    enum EditorHost_Status status;

    if( maped->doc.square_storage[index][0] != '\0' )
        return EDITOR_HOST_OK;
    maped_world_storage(maped, storage, sizeof(storage));
    if( !storage[0] )
        return EDITOR_HOST_OK;
    Editor_SquareKey(bare, square->map_x, square->map_z);
    status = maped_world_map_line(maped, storage + 5, bare, square->map_x, square->map_z);
    if( status != EDITOR_HOST_OK )
    {
        TORIRS_LOG("torirsmaped: %s not saved: pack/%s/5_maps.pack gives its group, %d, to another name\n", bare,
            storage + 5, (square->map_x << 8) | square->map_z);
        return status == EDITOR_HOST_ABSENT ? EDITOR_HOST_REFUSED : status;
    }
    /* The members the filepack names besides the two text halves. */
    /* The tree's own square (maps/<rev>/, first seen): its members are
     * beside its filepack. */
    snprintf(rel, sizeof(rel), "%s/%s.filepack", Editor_DocTreeAssetDir(maped->content_dir, "maps"), bare);
    filepack = maped_read_rel(maped, rel, &size);
    if( filepack )
    {
        for( char* line = filepack; *line && status == EDITOR_HOST_OK; )
        {
            char* end = strchr(line, '\n');
            size_t const length = end ? (size_t)(end - line) : strlen(line);
            const char* eq = memchr(line, '=', length);

            if( eq )
            {
                char member[300];
                size_t member_length = length - (size_t)(eq + 1 - line);

                while( member_length > 0 && (eq[member_length] == '\r' || eq[member_length] == ' ') )
                    member_length--;
                snprintf(member, sizeof(member), "%.*s", (int)member_length, eq + 1);
                if( member[0] && !strstr(member, ".jm2") && !strstr(member, ".jl2") )
                {
                    size_t member_size = 0;
                    char from[600];
                    char to[700];
                    char* bytes;

                    snprintf(from, sizeof(from), "%s/%s", Editor_DocTreeAssetDir(maped->content_dir, "maps"),
                             member);
                    snprintf(to, sizeof(to), "%s/%s", storage, member);
                    bytes = maped_read_rel(maped, from, &member_size);
                    if( !bytes )
                        status = EDITOR_HOST_IO_ERROR;
                    else
                    {
                        status = Editor_HostLocalWriteFile(&maped->files, to, bytes, member_size);
                        if( status == EDITOR_HOST_OK )
                            saved_path_add(maped, to);
                        ToriMem_Free(ToriMem_Editor(), bytes);
                    }
                }
            }
            line = end ? end + 1 : line + length;
        }
        if( status == EDITOR_HOST_OK )
        {
            snprintf(rel, sizeof(rel), "%s/%s.filepack", storage, bare);
            status = Editor_HostLocalWriteFile(&maped->files, rel, filepack, size);
            if( status == EDITOR_HOST_OK )
                saved_path_add(maped, rel);
        }
        ToriMem_Free(ToriMem_Editor(), filepack);
    }
    if( status != EDITOR_HOST_OK )
        return status;
    Editor_DocSquareSetStorage(&maped->doc, square, storage);
    /* Both halves, whole: the world's folder had neither. */
    square->dirty_map = 1;
    square->dirty_loc = 1;
    TORIRS_LOG("torirsmaped: %s is the world's own now: %s/%s, pack/%s/5_maps.pack\n", bare, storage, bare,
        storage + 5);
    return EDITOR_HOST_OK;
}

/**
 * Whether saving a document of `kind` keyed `key` would change the CLIENT
 * cache of a labelled revision (Editor_AllocWorld FROZEN: a pack revconfig
 * named ^osrs[0-9]+$, osrs243 and osrs1 -- osrs1 although configs/osrs1 has a
 * `.revision`), whose client half is its cache: a map square, an interface,
 * or a record's client section -- its base block (a CFG key with no
 * "@overlay": save_frozen_server_only lets one through whose client lines do
 * not move) or the revision folder's own file ("@world:", configs/osrs1/).
 * Server-only documents -- an overlay, a script, a name table, a spawn file
 * -- are saved on any revision. `label` gets the revision's name when it is
 * refused.
 */
static int
save_changes_frozen_client(
    const struct ToriRSMapEd* maped,
    enum Editor_DocKind kind,
    const char* key,
    char* label,
    size_t label_size)
{
    char world[64];

    assert(maped);
    assert(key);
    if( !(kind == EDITOR_DOC_SQUARE || kind == EDITOR_DOC_IFACE
            || (kind == EDITOR_DOC_CFG && (!strchr(key, '@') || strstr(key, "@world:")))) )
        return 0;
    return Editor_AllocWorld(maped->content_dir, world, sizeof(world), label, label_size) == EDITOR_ALLOC_WORLD_FROZEN;
}

/*
 * A labelled revision's own record block (a CFG key with no "@overlay") whose
 * save changes only fields the server reads: allowed. Once the revision is
 * organized (docs/ORGANIZE.md) its server fields live in the record's home
 * block with its client keys, so a server-field edit there is the revision's
 * server half, like an overlay edit before. Any client key that differs, or a
 * record the file does not hold yet, would change the client: refused.
 */
static int
save_frozen_server_only(
    struct ToriRSMapEd* maped,
    enum Editor_DocKind kind,
    const char* key,
    const char* text,
    size_t length,
    char* client_key,
    size_t client_key_size)
{
    const char* colon = strchr(key, ':');
    struct EditorHost_Blob old = { NULL, 0 };
    struct EditorHost_Blob reg = { NULL, 0 };
    struct Editor_CfgRegisterField* fields;
    char reg_key[64];
    int field_count = 0;
    int same = 0;

    client_key[0] = '\0';
    if( kind != EDITOR_DOC_CFG || strchr(key, '@') || !colon || !text || (size_t)(colon - key) >= 32 )
        return 0;
    if( maped->files.vtable->doc_load(maped->files.user_data, EDITOR_DOC_CFG, key, 0, &old) != EDITOR_HOST_OK )
        return 0;
    snprintf(reg_key, sizeof(reg_key), "fields:%.*s.ini", (int)(colon - key), key);
    fields = ToriMem_Calloc(ToriMem_Editor(), EDITOR_CFG_REGISTER_MAX, sizeof(*fields));
    assert(fields);
    if( maped->files.vtable->doc_load(maped->files.user_data, EDITOR_DOC_TEXT, reg_key, 0, &reg) == EDITOR_HOST_OK )
    {
        char type[32];

        snprintf(type, sizeof(type), "%.*s", (int)(colon - key), key);
        field_count = Editor_CfgRegisterParse(type, reg.data, reg.size, fields, EDITOR_CFG_REGISTER_MAX);
        same = !Editor_CfgClientDiff(fields, field_count, old.data, old.size, text, length, client_key, client_key_size);
    }
    ToriMem_Free(ToriMem_Editor(), fields);
    Editor_HostBlobFree(&reg);
    Editor_HostBlobFree(&old);
    return same;
}

static void
save_frozen_log(
    const char* key,
    const char* label)
{
    TORIRS_LOG("torirsmaped: save of %s refused: %s matches its cache, and this would change its client; make "
               "content in the torirs world (manifests/manifest_torirs_mapeditor.ini)\n",
        key, label[0] ? label : "this revision");
}

static void
handle_square_save(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    int map_x;
    int map_z;
    uint32_t jm2_plus;
    uint32_t jl2_plus;
    size_t jm2_size;
    size_t jl2_size;
    const char* jm2_text = NULL;
    const char* jl2_text = NULL;
    enum EditorHost_Status status;

    if( length < 16 )
    {
        session->alive = 0;
        return;
    }
    map_x = (int)ToriRSMapEd_ReadU32(body);
    map_z = (int)ToriRSMapEd_ReadU32(body + 4);
    jm2_plus = ToriRSMapEd_ReadU32(body + 8);
    jl2_plus = ToriRSMapEd_ReadU32(body + 12);
    jm2_size = jm2_plus > 0 ? jm2_plus - 1 : 0;
    jl2_size = jl2_plus > 0 ? jl2_plus - 1 : 0;
    if( 16 + jm2_size + jl2_size != length )
    {
        session->alive = 0;
        return;
    }
    /* The text halves are not NUL-terminated on the wire; the file layer
     * takes (pointer, length) and never treats them as C strings. An absent
     * half stays NULL — that is the "leave this file alone" signal. */
    if( jm2_plus > 0 )
        jm2_text = (const char*)body + 16;
    if( jl2_plus > 0 )
        jl2_text = (const char*)body + 16 + jm2_size;

    {
        char label[64];
        char key[EDITOR_DOC_KEY_MAX];

        Editor_SquareKey(key, map_x, map_z);
        if( save_changes_frozen_client(maped, EDITOR_DOC_SQUARE, key, label, sizeof(label)) )
        {
            save_frozen_log(key, label);
            send_status(session, TORIRSMAPED_REQ_SQUARE_SAVE, EDITOR_HOST_FROZEN);
            return;
        }
    }
    status = maped->files.vtable->square_save(
        maped->files.user_data, map_x, map_z, jm2_text, jm2_size, jl2_text, jl2_size);
    if( saved_status_wrote(status) )
    {
        /* The local binding's square_path: the tree's own squares, no storage. */
        char rel[256];
        const char* tree = Editor_DocTreeAssetDir(maped->content_dir, "maps");
        if( jm2_text )
        {
            snprintf(rel, sizeof(rel), "%s/m%d_%d.jm2", tree, map_x, map_z);
            saved_path_add(maped, rel);
        }
        if( jl2_text )
        {
            snprintf(rel, sizeof(rel), "%s/m%d_%d.jl2", tree, map_x, map_z);
            saved_path_add(maped, rel);
        }
    }
    send_status(session, TORIRSMAPED_REQ_SQUARE_SAVE, status);
}

static void
handle_spawn_save(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    int map_x;
    int map_z;
    uint32_t size_plus;
    size_t size;
    const char* text = NULL;
    enum EditorHost_Status status;

    if( length < 12 )
    {
        session->alive = 0;
        return;
    }
    map_x = (int)ToriRSMapEd_ReadU32(body);
    map_z = (int)ToriRSMapEd_ReadU32(body + 4);
    size_plus = ToriRSMapEd_ReadU32(body + 8);
    size = size_plus > 0 ? size_plus - 1 : 0;
    if( 12 + size != length )
    {
        session->alive = 0;
        return;
    }
    if( size_plus > 0 )
        text = (const char*)body + 12;

    status = maped->files.vtable->spawn_save(
        maped->files.user_data, map_x, map_z, text, size);
    if( saved_status_wrote(status) )
    {
        /* The local binding's spawn file (written, or removed when empty). */
        char rel[96];
        char key[EDITOR_DOC_KEY_MAX];

        Editor_SquareKey(key, map_x, map_z);
        if( !Editor_HostDocPath(maped->content_dir, EDITOR_DOC_SPAWN, key, 0, rel, sizeof(rel)) )
            rel[0] = '\0';
        if( rel[0] )
            saved_path_add(maped, rel);
    }
    send_status(session, TORIRSMAPED_REQ_SPAWN_SAVE, status);
}

/* ------------------------------------------------------------------ */
/* Document handlers                                                   */
/* ------------------------------------------------------------------ */

/** "m50_50" or "maps/<world>/m50_50": the key the file layer takes. */
static void
square_file_key(
    char* out,
    size_t out_size,
    const char* storage,
    const char* key)
{
    if( storage[0] )
        snprintf(out, out_size, "%s/%s", storage, key);
    else
        snprintf(out, out_size, "%s", key);
}

/**
 * Open a square in the AUTHORITY, reading it from `storage` when it is not
 * open yet. `storage` NULL means "whatever is open, else maps/" — the v1
 * alias, which has no storage to name.
 *
 * REFUSED when the square is open from a DIFFERENT storage: the document is
 * keyed by coordinates (one world, one square per place), so a world's copy
 * and the tree's cannot both be open.
 */
static enum EditorHost_Status
authority_open_square(
    struct ToriRSMapEd* maped,
    const char* storage,
    int map_x,
    int map_z,
    struct Editor_Square** out_square)
{
    struct Editor_Square* square;
    char key[EDITOR_DOC_KEY_MAX];
    char file_key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
    struct EditorHost_Blob jm2 = { NULL, 0 };
    struct EditorHost_Blob jl2 = { NULL, 0 };
    enum EditorHost_Status status;
    char world_storage[EDITOR_DOC_STORAGE_MAX];

    *out_square = NULL;
    square = Editor_DocFindSquare(&maped->doc, map_x, map_z);
    /* On a world, the tree's square ("") is the world's own copy once there
     * is one (square_move_to_world): open, or on disk. */
    if( storage && storage[0] == '\0' )
    {
        maped_world_storage(maped, world_storage, sizeof(world_storage));
        if( world_storage[0] )
        {
            char rel[EDITOR_DOC_STORAGE_MAX + EDITOR_DOC_KEY_MAX + 8];
            char path[2400];
            struct stat st;

            Editor_SquareKey(key, map_x, map_z);
            snprintf(rel, sizeof(rel), "%s/%s.jm2", world_storage, key);
            snprintf(path, sizeof(path), "%s/%s", maped->content_dir, rel);
            if( (square && square->loaded && strcmp(Editor_DocSquareStorage(&maped->doc, square), world_storage) == 0)
                || stat(path, &st) == 0 )
                storage = world_storage;
        }
    }
    if( square && square->loaded )
    {
        if( storage && strcmp(Editor_DocSquareStorage(&maped->doc, square), storage) != 0 )
            return EDITOR_HOST_REFUSED;
        *out_square = square;
        return EDITOR_HOST_OK;
    }
    if( !square )
        square = Editor_DocOpenSquare(&maped->doc, map_x, map_z);
    if( !square )
        return EDITOR_HOST_IO_ERROR;
    Editor_DocSquareSetStorage(&maped->doc, square, storage ? storage : "");
    *out_square = square;

    Editor_SquareKey(key, map_x, map_z);
    square_file_key(
        file_key, sizeof(file_key), Editor_DocSquareStorage(&maped->doc, square), key);
    status = maped->files.vtable->doc_load(
        maped->files.user_data, EDITOR_DOC_SQUARE, file_key, 0, &jm2);
    if( status == EDITOR_HOST_OK )
    {
        struct Editor_ParseResult result;

        /* A square with no scenery ships no `.jl2`; absent is data. */
        maped->files.vtable->doc_load(
            maped->files.user_data, EDITOR_DOC_SQUARE, file_key, 1, &jl2);
        result = Editor_Jm2Parse(square, jm2.data, jm2.size);
        if( result.status != EDITOR_PARSE_OK )
        {
            TORIRS_ERR("torirsmaped: %s.jm2 line %d: parse error %d\n",
                file_key,
                result.line,
                (int)result.status);
            status = EDITOR_HOST_IO_ERROR;
        }
        else if( jl2.data && jl2.size > 0 )
        {
            result = Editor_Jl2Parse(square, jl2.data, jl2.size);
            if( result.status != EDITOR_PARSE_OK )
            {
                TORIRS_ERR("torirsmaped: %s.jl2 line %d: parse error %d\n",
                    file_key,
                    result.line,
                    (int)result.status);
                status = EDITOR_HOST_IO_ERROR;
            }
        }
        if( status == EDITOR_HOST_OK )
            square->loaded = 1;
    }
    Editor_HostBlobFree(&jm2);
    Editor_HostBlobFree(&jl2);
    return status;
}

/** The square's current text, both halves, NUL-terminated; free with
 *  ToriMem_Free. The reply is the DOCUMENT's state, not the file's: a square
 *  another client already edited answers with those edits in it, so a
 *  late-joining mirror starts identical to the authority. Emit round-trips
 *  byte-exact, so on first open this equals the file anyway. */
static void
emit_square(
    const struct Editor_Square* square,
    char** out_jm2,
    size_t* out_jm2_size,
    char** out_jl2,
    size_t* out_jl2_size)
{
    *out_jm2_size = Editor_Jm2Emit(square, NULL, 0);
    *out_jm2 = ToriMem_Alloc(ToriMem_Editor(), *out_jm2_size + 1);
    Editor_Jm2Emit(square, *out_jm2, *out_jm2_size + 1);

    *out_jl2_size = Editor_Jl2Emit(square, NULL, 0);
    *out_jl2 = ToriMem_Alloc(ToriMem_Editor(), *out_jl2_size + 1);
    Editor_Jl2Emit(square, *out_jl2, *out_jl2_size + 1);
}

/** The v1 alias of DOC_OPEN(SQUARE): same document, the v1 answer layout. */
static void
handle_square_open(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    int map_x;
    int map_z;
    struct Editor_Square* square = NULL;
    enum EditorHost_Status status;
    char* jm2_text = NULL;
    char* jl2_text = NULL;
    size_t jm2_size = 0;
    size_t jl2_size = 0;
    uint8_t* payload;
    uint32_t total;

    if( length != 8 )
    {
        session->alive = 0;
        return;
    }
    map_x = (int)ToriRSMapEd_ReadU32(body);
    map_z = (int)ToriRSMapEd_ReadU32(body + 4);

    status = authority_open_square(maped, NULL, map_x, map_z, &square);
    if( status == EDITOR_HOST_OK )
        emit_square(square, &jm2_text, &jm2_size, &jl2_text, &jl2_size);

    total = (uint32_t)(28 + jm2_size + jl2_size);
    payload = ToriMem_Alloc(ToriMem_Editor(), total);
    ToriRSMapEd_WriteU32(payload, (uint32_t)status);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)map_x);
    ToriRSMapEd_WriteU32(payload + 8, (uint32_t)map_z);
    ToriRSMapEd_WriteU32(payload + 12, square ? (uint32_t)square->dirty_map : 0);
    ToriRSMapEd_WriteU32(payload + 16, square ? (uint32_t)square->dirty_loc : 0);
    ToriRSMapEd_WriteU32(payload + 20, jm2_text ? (uint32_t)jm2_size + 1 : 0);
    ToriRSMapEd_WriteU32(payload + 24, jl2_text ? (uint32_t)jl2_size + 1 : 0);
    if( jm2_size > 0 )
        memcpy(payload + 28, jm2_text, jm2_size);
    if( jl2_size > 0 )
        memcpy(payload + 28 + jm2_size, jl2_text, jl2_size);
    send_frame(session, TORIRSMAPED_FACT_SQUARE_TEXT, payload, total);
    ToriMem_Free(ToriMem_Editor(), payload);
    ToriMem_Free(ToriMem_Editor(), jm2_text);
    ToriMem_Free(ToriMem_Editor(), jl2_text);
}

/** Read a SPAWN or text document's file into the authority, once. */
static enum EditorHost_Status
authority_load_doc(
    struct ToriRSMapEd* maped,
    struct Editor_DocHandle* handle,
    const char* key)
{
    struct EditorHost_Blob blob = { NULL, 0 };
    enum EditorHost_Status status;

    if( Editor_DocHandleLoaded(handle) )
        return EDITOR_HOST_OK;

    status = maped->files.vtable->doc_load(
        maped->files.user_data, handle->kind, key, 0, &blob);
    /* No file yet is a document that is empty so far — an edited spawn file
     * the square never had, a record or script about to be written. */
    if( status == EDITOR_HOST_ABSENT )
        status = EDITOR_HOST_OK;
    if( status != EDITOR_HOST_OK )
        return status;

    if( handle->spawn )
    {
        struct Editor_SpawnParseResult result =
            Editor_SpawnParse(&handle->spawn->file, blob.data, blob.size);
        if( !result.ok )
        {
            TORIRS_ERR("torirsmaped: spawn %s line %d does not parse\n", key, result.line);
            Editor_SpawnFree(&handle->spawn->file);
            Editor_HostBlobFree(&blob);
            return EDITOR_HOST_IO_ERROR;
        }
        handle->spawn->loaded = 1;
    }
    else
    {
        assert(handle->text);
        Editor_TextDocSet(handle->text, blob.data, blob.size);
    }
    Editor_HostBlobFree(&blob);
    return EDITOR_HOST_OK;
}

static void
send_doc_text(
    struct ToriRSMapEdSession* session,
    enum EditorHost_Status status,
    enum Editor_DocKind kind,
    const char* key,
    const char* storage,
    uint32_t dirty,
    int part_count,
    const char* const* parts,
    const size_t* sizes)
{
    struct ToriRSMapEdBuf payload;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)status);
    ToriRSMapEd_PutU32(&payload, (uint32_t)kind);
    ToriRSMapEd_PutString(&payload, key);
    ToriRSMapEd_PutString(&payload, storage);
    ToriRSMapEd_PutU32(&payload, dirty);
    ToriRSMapEd_PutU32(&payload, (uint32_t)part_count);
    for( int i = 0; i < part_count; i++ )
    {
        ToriRSMapEd_PutU32(&payload, parts[i] ? (uint32_t)sizes[i] + 1 : 0);
        if( parts[i] && sizes[i] > 0 )
            ToriRSMapEd_BufWrite(&payload, (const uint8_t*)parts[i], (int)sizes[i]);
    }
    send_buf(session, TORIRSMAPED_FACT_DOC_TEXT, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
handle_doc_open(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t kind;
    char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];

    ToriRSMapEd_ReaderInit(&reader, body, length);
    kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, key, sizeof(key));
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    if( kind >= EDITOR_DOC_KIND_COUNT )
    {
        send_doc_text(session, EDITOR_HOST_REFUSED, EDITOR_DOC_TEXT, "", "", 0, 0, NULL, NULL);
        return;
    }

    if( kind == EDITOR_DOC_SQUARE )
    {
        char storage[EDITOR_DOC_STORAGE_MAX];
        char bare[EDITOR_DOC_KEY_MAX];
        int map_x = 0;
        int map_z = 0;
        struct Editor_Square* square = NULL;
        enum EditorHost_Status status = EDITOR_HOST_REFUSED;
        char* texts[2] = { NULL, NULL };
        size_t sizes[2] = { 0, 0 };

        if( Editor_DocSplitSquareKey(key, storage, bare) )
        {
            Editor_SquareKeyParse(bare, &map_x, &map_z);
            status = authority_open_square(maped, storage, map_x, map_z, &square);
        }
        else
            snprintf(bare, sizeof(bare), "%.*s", (int)sizeof(bare) - 1, key);
        if( status == EDITOR_HOST_OK )
            emit_square(square, &texts[0], &sizes[0], &texts[1], &sizes[1]);
        send_doc_text(
            session,
            status,
            EDITOR_DOC_SQUARE,
            bare,
            square ? Editor_DocSquareStorage(&maped->doc, square) : "",
            square ? (uint32_t)((square->dirty_map ? 1 : 0) | (square->dirty_loc ? 2 : 0)) : 0,
            status == EDITOR_HOST_OK ? 2 : 0,
            (const char* const*)texts,
            sizes);
        ToriMem_Free(ToriMem_Editor(), texts[0]);
        ToriMem_Free(ToriMem_Editor(), texts[1]);
        return;
    }

    {
        struct Editor_DocHandle handle;
        enum EditorHost_Status status;
        char* text = NULL;
        size_t size = 0;
        const char* part;

        if( strlen(key) >= EDITOR_DOC_KEY_MAX
            || !Editor_DocOpen(&maped->doc, (enum Editor_DocKind)kind, key, &handle) )
        {
            key[EDITOR_DOC_KEY_MAX - 1] = '\0';
            send_doc_text(
                session, EDITOR_HOST_REFUSED, (enum Editor_DocKind)kind, key, "", 0, 0, NULL, NULL);
            return;
        }
        status = authority_load_doc(maped, &handle, key);
        if( status == EDITOR_HOST_OK && handle.spawn )
        {
            size = Editor_SpawnEmit(&handle.spawn->file, NULL, 0);
            text = ToriMem_Alloc(ToriMem_Editor(), size + 1);
            Editor_SpawnEmit(&handle.spawn->file, text, size + 1);
        }
        part = handle.spawn ? text : (handle.text ? handle.text->text : NULL);
        if( handle.text )
            size = handle.text->length;
        send_doc_text(
            session,
            status,
            (enum Editor_DocKind)kind,
            key,
            "",
            Editor_DocHandleDirty(&handle) ? 1u : 0u,
            status == EDITOR_HOST_OK ? 1 : 0,
            &part,
            &size);
        ToriMem_Free(ToriMem_Editor(), text);
    }
}

/** REQ_UNSAVED_LIST: every document the authority holds unsaved, so a
 *  window that joined after the edits counts them (torirs_maped.h). */
static void
handle_unsaved_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length)
{
    struct ToriRSMapEdBuf out;
    struct Editor_DocRef* rows;
    int count;
    int const max = 4096;

    if( length != 0 )
    {
        session->alive = 0;
        return;
    }
    rows = ToriMem_Alloc(ToriMem_Editor(), sizeof(*rows) * (size_t)max);
    assert(rows);
    count = Editor_DocUnsavedList(&maped->doc, rows, max);
    if( count > max )
        count = max;
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        ToriRSMapEd_PutU32(&out, (uint32_t)rows[i].kind);
        ToriRSMapEd_PutString(&out, rows[i].key);
    }
    send_buf(session, TORIRSMAPED_FACT_UNSAVED_LIST, &out);
    ToriRSMapEd_BufFree(&out);
    ToriMem_Free(ToriMem_Editor(), rows);
}

static void
handle_doc_close(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t kind;
    char key[EDITOR_DOC_KEY_MAX];
    struct Editor_DocHandle handle;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, key, sizeof(key));
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    /* The authority keeps the document: its undo history may still name it
     * and another connection may be looking at it. Unloading on the last
     * close (plus a linger) is the design's; until then a close is a
     * statement of interest only. */
    send_status(
        session,
        TORIRSMAPED_REQ_DOC_CLOSE,
        kind < EDITOR_DOC_KIND_COUNT
                && Editor_DocFind(&maped->doc, (enum Editor_DocKind)kind, key, &handle)
            ? EDITOR_HOST_OK
            : EDITOR_HOST_ABSENT);
}

static enum EditorHost_Status
world_record_pin_append(
    struct ToriRSMapEd* maped,
    const char* key,
    struct Editor_TextDoc** out_table);

static void
handle_cmd(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct Editor_Cmd command;
    struct Editor_DocHandle handle;
    int v1 = session->version < TORIRSMAPED_PROTO_VERSION;

    if( v1 )
    {
        if( !ToriRSMapEd_CmdDecodeV1(body, length, &command) )
        {
            session->alive = 0;
            return;
        }
    }
    else
    {
        enum ToriRSMapEdCmdDecodeResult decoded =
            ToriRSMapEd_CmdDecode(body, length, &command);
        if( decoded == TORIRSMAPED_CMD_DECODE_MALFORMED )
        {
            session->alive = 0;
            return;
        }
        /* Well-framed but from a newer build: nothing here can apply it. */
        if( decoded == TORIRSMAPED_CMD_DECODE_UNKNOWN_KIND )
        {
            send_status(session, TORIRSMAPED_REQ_CMD, EDITOR_HOST_REFUSED);
            return;
        }
    }

    /* An edit against a document the authority never opened is a client
     * bug, but a REMOTE one — refuse it, don't die on it. */
    if( !Editor_DocFind(&maped->doc, command.doc_kind, command.doc_key, &handle)
        || !Editor_DocHandleLoaded(&handle) )
    {
        send_status(session, TORIRSMAPED_REQ_CMD, EDITOR_HOST_ABSENT);
        return;
    }
    {
        /* A cache record's first edit on a world: its pin in the world's name
         * table is part of the edit (one undo step with it), not a write
         * Save all makes behind the windows' unsaved lists. Only for the
         * world's own record file: its whole copy of a revision home file
         * keeps the revision's names and ids (Editor_HostCfgWorldRecord). */
        int const pin = command.doc_kind == EDITOR_DOC_CFG && handle.text && !handle.text->dirty
                        && Editor_AllocActiveWorld() && !strchr(command.doc_key, '@') && strchr(command.doc_key, ':')
                        && maped->writable && Editor_HostCfgWorldRecord(maped->content_dir, command.doc_key);
        int const was_in_stroke = maped->undo.in_stroke;
        struct Editor_TextDoc* table = NULL;

        if( !Editor_CmdApply(&maped->doc, &command, EDITOR_CMD_FORWARD) )
        {
            send_status(
                session, TORIRSMAPED_REQ_CMD, v1 ? EDITOR_HOST_IO_ERROR : EDITOR_HOST_REFUSED);
            return;
        }
        if( pin && !was_in_stroke )
            Editor_UndoStrokeBegin(&maped->undo);
        Editor_UndoPush(&maped->undo, &command);
        if( pin )
            (void)world_record_pin_append(maped, command.doc_key, &table);
        if( pin && !was_in_stroke )
            Editor_UndoStrokeEnd(&maped->undo);
    }

    /* Broadcast before the ack: the requester's mirror must have the echo in
     * hand by the time its intent call returns. */
    broadcast_cmd(maped, &command, EDITOR_CMD_FORWARD);
    send_status(session, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK);
}

struct history_ctx
{
    struct ToriRSMapEd* maped;
    enum Editor_CmdDirection direction;
};

static void
history_step_broadcast(
    void* user_data,
    const struct Editor_Cmd* command)
{
    struct history_ctx* ctx = user_data;
    broadcast_cmd(ctx->maped, command, ctx->direction);
}

static void
handle_history(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t request)
{
    struct history_ctx ctx;
    int count;

    ctx.maped = maped;
    if( request == TORIRSMAPED_REQ_UNDO )
    {
        ctx.direction = EDITOR_CMD_INVERSE;
        count = Editor_UndoUndo(&maped->undo, &maped->doc, history_step_broadcast, &ctx);
    }
    else
    {
        ctx.direction = EDITOR_CMD_FORWARD;
        count = Editor_UndoRedo(&maped->undo, &maped->doc, history_step_broadcast, &ctx);
    }
    send_status_extra(session, request, EDITOR_HOST_OK, (uint32_t)count);
}

static struct Editor_TextDoc*
authority_text_doc(
    struct ToriRSMapEd* maped,
    enum Editor_DocKind kind,
    const char* key);
static struct Editor_AllocText
alloc_text_of(const struct Editor_TextDoc* doc);
static void
server_command(
    struct ToriRSMapEd* maped,
    const struct Editor_Cmd* command);
static void
broadcast_saved(
    struct ToriRSMapEd* maped,
    const struct Editor_DocRef* rows,
    int count);
static enum EditorHost_Status
save_doc(
    struct ToriRSMapEd* maped,
    struct Editor_DocHandle* handle,
    struct Editor_DocRef* out_ref);

/**
 * Before a cache record's client section is saved on a world (its own copy,
 * configs/<world>/<name>.<type>: Editor_HostDocPath), pin it at the cache's
 * id in the world's table, the document configs:<world>/<type>.names, so the
 * generator except()s it from the revision's line. Through the document,
 * not behind it: an open, dirty table saved after a file write would drop
 * the line. The table is saved here. OK with nothing to do.
 */
static enum EditorHost_Status
world_record_pin_append(
    struct ToriRSMapEd* maped,
    const char* key,
    struct Editor_TextDoc** out_table);

static enum EditorHost_Status
world_record_pin(
    struct ToriRSMapEd* maped,
    const char* key)
{
    struct Editor_TextDoc* table = NULL;
    enum EditorHost_Status status = world_record_pin_append(maped, key, &table);

    if( status != EDITOR_HOST_OK || !table || !table->dirty )
        return status;
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_TEXT, NULL, NULL, table };
        struct Editor_DocRef ref;

        status = save_doc(maped, &handle, &ref);
        if( status == EDITOR_HOST_OK )
            broadcast_saved(maped, &ref, 1);
        return status;
    }
}

/** The pin's line, appended to the world's table document (not saved): at a
 *  record's first edit (handle_cmd), so the table is unsaved -- and counted
 *  in every window -- from then on, and Save all writes exactly what the
 *  windows listed. `*out_table` is the table, NULL when nothing pins. */
static enum EditorHost_Status
world_record_pin_append(
    struct ToriRSMapEd* maped,
    const char* key,
    struct Editor_TextDoc** out_table)
{
    const char* world = Editor_AllocActiveWorld();
    const char* colon = strchr(key, ':');
    const char* name = colon ? colon + 1 : NULL;
    char rel[256];
    char table_key[EDITOR_DOC_KEY_MAX];
    char line[300];
    size_t size = 0;
    char* index;
    long id = -1;
    struct Editor_TextDoc* table;
    struct Editor_AllocText current;
    struct Editor_Cmd commands[8];
    int count;
    int n;

    assert(world);
    assert(colon);
    *out_table = NULL;
    {
        /* The cache's member index, in the tree's records (configs/<rev>/). */
        char rev[64];

        if( !RSCache_TreeRev(maped->content_dir, rev, sizeof(rev)) )
            return EDITOR_HOST_REFUSED;
        snprintf(rel, sizeof(rel), "configs/%s/all.%.*s.compack", rev, (int)(colon - key), key);
    }
    index = maped_read_rel(maped, rel, &size);
    for( size_t at = 0; index && at < size && id < 0; )
    {
        const char* row = index + at;
        const char* newline = memchr(row, '\n', size - at);
        size_t length = newline ? (size_t)(newline - row) : size - at;
        const char* eq = memchr(row, '=', length);

        at += length + 1;
        while( length > 0 && row[length - 1] == '\r' )
            length--;
        if( eq && (size_t)(row + length - (eq + 1)) == strlen(name) && memcmp(eq + 1, name, strlen(name)) == 0 )
            id = strtol(row, NULL, 10);
    }
    ToriMem_Free(ToriMem_Editor(), index);
    if( id < 0 )
    {
        TORIRS_LOG("torirsmaped: %s is not a cache record; its world copy is not pinned\n", key);
        return EDITOR_HOST_OK;
    }
    snprintf(table_key, sizeof(table_key), "configs:%s/%.*s.names", world, (int)(colon - key), key);
    table = authority_text_doc(maped, EDITOR_DOC_TEXT, table_key);
    if( !table )
        return EDITOR_HOST_IO_ERROR;
    *out_table = table;
    n = snprintf(line, sizeof(line), "%ld=%s", id, name);
    for( size_t at = 0; table->text && at < table->length; )
    {
        const char* row = table->text + at;
        const char* newline = memchr(row, '\n', table->length - at);
        size_t length = newline ? (size_t)(newline - row) : table->length - at;

        at += length + 1;
        while( length > 0 && row[length - 1] == '\r' )
            length--;
        if( length == (size_t)n && memcmp(row, line, (size_t)n) == 0 )
            return EDITOR_HOST_OK; /* pinned already */
    }
    {
        char bytes[320];
        int const lead = table->length > 0 && table->text[table->length - 1] != '\n';
        int const length = snprintf(bytes, sizeof(bytes), "%s%s\n", lead ? "\n" : "", line);

        current = alloc_text_of(table);
        count = Editor_AllocEmitAppend(table_key, &current, bytes, (size_t)length, commands, 8);
        assert(count > 0);
        for( int i = 0; i < count; i++ )
            server_command(maped, &commands[i]);
    }
    return EDITOR_HOST_OK;
}

/**
 * Write one dirty document through the file layer. Only the changed half of
 * a square is emitted — rewriting an untouched `.jl2` would diff placements
 * the user never edited — except for a square DOC_CREATE made, which writes
 * both halves and its `.filepack` the first time.
 */
static enum EditorHost_Status
save_doc(
    struct ToriRSMapEd* maped,
    struct Editor_DocHandle* handle,
    struct Editor_DocRef* out_ref)
{
    const struct EditorHost_VTable* files = maped->files.vtable;
    void* user = maped->files.user_data;
    enum EditorHost_Status status = EDITOR_HOST_OK;

    memset(out_ref, 0, sizeof(*out_ref));
    out_ref->kind = handle->kind;

    {
        char label[64];
        char key[EDITOR_DOC_KEY_MAX];

        if( handle->square )
            Editor_SquareKey(key, handle->square->map_x, handle->square->map_z);
        else if( handle->text )
            snprintf(key, sizeof(key), "%s", handle->text->key);
        else
            key[0] = '\0';
        char client_key[EDITOR_CMD_NAME_MAX] = "";

        if( (handle->square || handle->text) && save_changes_frozen_client(maped, handle->kind, key, label, sizeof(label))
            && !(handle->text
                && save_frozen_server_only(maped, handle->kind, key, handle->text->text, handle->text->length,
                    client_key, sizeof(client_key))) )
        {
            if( client_key[0] )
                TORIRS_LOG("torirsmaped: save of %s refused: its client key '%s' differs from %s's cache (only the "
                           "fields the server reads may change on a labelled revision)\n",
                    key, client_key, label[0] ? label : "this revision");
            else
                save_frozen_log(key, label);
            snprintf(out_ref->key, sizeof(out_ref->key), "%s", key);
            return EDITOR_HOST_FROZEN;
        }
    }

    if( handle->square )
    {
        struct Editor_Square* square = handle->square;
        int index = (int)(square - maped->doc.squares);
        int created;
        char key[EDITOR_DOC_KEY_MAX];

        /* On a world, a tree square becomes the world's own first. */
        status = square_move_to_world(maped, index);
        if( status != EDITOR_HOST_OK )
        {
            Editor_SquareKey(out_ref->key, square->map_x, square->map_z);
            return status;
        }
        created = maped->doc.square_created[index];
        char file_key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];

        Editor_SquareKey(key, square->map_x, square->map_z);
        square_file_key(
            file_key, sizeof(file_key), Editor_DocSquareStorage(&maped->doc, square), key);
        snprintf(out_ref->key, sizeof(out_ref->key), "%s", key);

        if( square->dirty_map || created )
        {
            size_t size = Editor_Jm2Emit(square, NULL, 0);
            char* text = ToriMem_Alloc(ToriMem_Editor(), size + 1);
            Editor_Jm2Emit(square, text, size + 1);
            status = files->doc_save(user, EDITOR_DOC_SQUARE, file_key, 0, text, size);
            ToriMem_Free(ToriMem_Editor(), text);
            saved_doc_note(maped, EDITOR_DOC_SQUARE, file_key, 0, status);
        }
        if( status == EDITOR_HOST_OK && (square->dirty_loc || created) )
        {
            size_t size = Editor_Jl2Emit(square, NULL, 0);
            char* text = ToriMem_Alloc(ToriMem_Editor(), size + 1);
            Editor_Jl2Emit(square, text, size + 1);
            status = files->doc_save(user, EDITOR_DOC_SQUARE, file_key, 1, text, size);
            ToriMem_Free(ToriMem_Editor(), text);
            saved_doc_note(maped, EDITOR_DOC_SQUARE, file_key, 1, status);
        }
        if( status == EDITOR_HOST_OK && created )
        {
            /* The tree indexes a square's files: without this line the cache
             * pack never sees the new square. */
            char filepack[2 * EDITOR_DOC_KEY_MAX + 16];
            int size = snprintf(filepack, sizeof(filepack), "0=%s.jm2\n1=%s.jl2\n", key, key);
            status = files->doc_save(
                user, EDITOR_DOC_SQUARE, file_key, 2, filepack, (size_t)size);
            saved_doc_note(maped, EDITOR_DOC_SQUARE, file_key, 2, status);
            if( status == EDITOR_HOST_OK )
                maped->doc.square_created[index] = 0;
        }
    }
    else if( handle->spawn )
    {
        size_t size = Editor_SpawnEmit(&handle->spawn->file, NULL, 0);
        char* text = ToriMem_Alloc(ToriMem_Editor(), size + 1);

        snprintf(out_ref->key, sizeof(out_ref->key), "%s", handle->spawn->key);
        Editor_SpawnEmit(&handle->spawn->file, text, size + 1);
        /* A file with nothing left in it goes away: absent == no edited
         * spawns, the state the loader already treats it as. */
        status = files->doc_save(
            user, EDITOR_DOC_SPAWN, handle->spawn->key, 0, size > 0 ? text : NULL, size);
        ToriMem_Free(ToriMem_Editor(), text);
        saved_doc_note(maped, EDITOR_DOC_SPAWN, handle->spawn->key, 0, status);
    }
    else
    {
        assert(handle->text);
        snprintf(out_ref->key, sizeof(out_ref->key), "%s", handle->text->key);
        /* A cache record's world copy: pinned in the world's table first. A
         * world's whole copy of a revision home file keeps the revision's
         * names and ids: nothing to pin (Editor_HostCfgWorldRecord). */
        if( handle->kind == EDITOR_DOC_CFG && Editor_AllocActiveWorld() && !strchr(handle->text->key, '@')
            && handle->text->length > 0 && Editor_HostCfgWorldRecord(maped->content_dir, handle->text->key) )
        {
            status = world_record_pin(maped, handle->text->key);
            if( status != EDITOR_HOST_OK )
                return status;
        }
        /* An emptied TEXT document (a detached builder's .interaction) goes
         * away, like an emptied spawn file, and so does an AREAS document
         * whose last record was removed (the codec takes its header back);
         * a CFG or IFACE save always names its text. */
        status = files->doc_save(user,
            handle->kind,
            handle->text->key,
            0,
            (handle->kind == EDITOR_DOC_TEXT || handle->kind == EDITOR_DOC_AREAS
                || handle->kind == EDITOR_DOC_PALETTES || handle->kind == EDITOR_DOC_SCENES)
                    && handle->text->length == 0
                ? NULL
                : handle->text->text,
            handle->text->length);
        saved_doc_note(maped, handle->kind, handle->text->key, 0, status);
    }

    if( status != EDITOR_HOST_OK )
    {
        TORIRS_ERR("torirsmaped: save failed for %s (status %d)\n", out_ref->key, (int)status);
        return status;
    }
    Editor_DocHandleClearDirty(handle);
    return EDITOR_HOST_OK;
}

static enum EditorHost_Status
save_all_docs(
    struct ToriRSMapEd* maped,
    int* out_saved)
{
    struct Editor_DocRef* rows;
    int capacity;
    int saved = 0;

    *out_saved = 0;
    if( !maped->writable )
        return EDITOR_HOST_LOCKED;

    capacity = maped->doc.square_count + maped->doc.spawn_count + maped->doc.text_count + 1;
    rows = ToriMem_Alloc(ToriMem_Editor(), (size_t)capacity * sizeof(*rows));
    assert(rows);

    /* Text documents first: the name tables (`pack:<ns>.names`) are among
     * them, and a square's `.jl2` writes our locs by name through the tables
     * on disk (editor_host_local.c jl2_save_named). Saved after the square,
     * a loc made by Copy to new in this session reached its map by id. */
    for( int i = 0; i < maped->doc.text_count; i++ )
    {
        struct Editor_DocHandle handle = { maped->doc.texts[i]->kind, NULL, NULL,
                                           maped->doc.texts[i] };
        if( !handle.text->loaded || !handle.text->dirty )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
    }
    for( int i = 0; i < maped->doc.square_count; i++ )
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_SQUARE, &maped->doc.squares[i], NULL, NULL };
        /* A scratch square is placed, never saved (EDITOR_DOC_SCRATCH_STORAGE). */
        if( !handle.square->loaded
            || (!Editor_DocHandleDirty(&handle) && !maped->doc.square_created[i])
            || Editor_DocStorageIsScratch(maped->doc.square_storage[i]) )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
    }
    for( int i = 0; i < maped->doc.spawn_count; i++ )
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_SPAWN, NULL, maped->doc.spawns[i], NULL };
        if( !handle.spawn->loaded || !handle.spawn->dirty )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
    }

    broadcast_saved(maped, rows, saved);
    ToriMem_Free(ToriMem_Editor(), rows);
    *out_saved = saved;
    return EDITOR_HOST_OK;
}

/** SAVE_ALL: every dirty document, server-side (save_all_docs; a publish
 *  saves the same way first). */
static void
handle_save_all(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped)
{
    int saved = 0;
    enum EditorHost_Status const status = save_all_docs(maped, &saved);
    send_status_extra(session, TORIRSMAPED_REQ_SAVE_ALL, status, (uint32_t)saved);
}

static void
handle_save(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t kind;
    char key[EDITOR_DOC_KEY_MAX];
    struct Editor_DocHandle handle;
    struct Editor_DocRef row;
    enum EditorHost_Status status;
    int created = 0;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, key, sizeof(key));
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    if( !maped->writable )
    {
        send_status_extra(session, TORIRSMAPED_REQ_SAVE, EDITOR_HOST_LOCKED, 0);
        return;
    }
    if( kind >= EDITOR_DOC_KIND_COUNT
        || !Editor_DocFind(&maped->doc, (enum Editor_DocKind)kind, key, &handle)
        || !Editor_DocHandleLoaded(&handle) )
    {
        send_status_extra(session, TORIRSMAPED_REQ_SAVE, EDITOR_HOST_ABSENT, 0);
        return;
    }
    if( handle.square
        && Editor_DocStorageIsScratch(maped->doc.square_storage[handle.square - maped->doc.squares]) )
    {
        /* Placed, never saved: the client's Place copies it out. */
        send_status_extra(session, TORIRSMAPED_REQ_SAVE, EDITOR_HOST_REFUSED, 0);
        return;
    }
    if( handle.square )
        created = maped->doc.square_created[handle.square - maped->doc.squares];
    if( !Editor_DocHandleDirty(&handle) && !created )
    {
        send_status_extra(session, TORIRSMAPED_REQ_SAVE, EDITOR_HOST_OK, 0);
        return;
    }

    status = save_doc(maped, &handle, &row);
    if( status == EDITOR_HOST_OK )
        broadcast_saved(maped, &row, 1);
    send_status_extra(session, TORIRSMAPED_REQ_SAVE, status, status == EDITOR_HOST_OK ? 1 : 0);
}

/** Apply, record and broadcast one command the SERVER authored. */
static void
server_command(
    struct ToriRSMapEd* maped,
    const struct Editor_Cmd* command)
{
    int applied = Editor_CmdApply(&maped->doc, command, EDITOR_CMD_FORWARD);

    assert(applied);
    (void)applied;
    Editor_UndoPush(&maped->undo, command);
    broadcast_cmd(maped, command, EDITOR_CMD_FORWARD);
}

/**
 * DOC_CREATE(SQUARE, key, storage, template): a NEW square in the authority
 * (design #squares). Nothing is written until Save; the fill reaches every
 * mirror as ordinary FACT_CMDs grouped into one undo step, so undoing it
 * leaves the new square empty, exactly like undoing any other edit.
 */
static void
handle_doc_create(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t kind;
    char key[EDITOR_DOC_KEY_MAX];
    char storage[EDITOR_DOC_STORAGE_MAX];
    uint32_t template_kind;
    char source_key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
    int fill_height;
    int fill_underlay;
    int map_x;
    int map_z;
    char file_key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
    struct EditorHost_Blob existing = { NULL, 0 };
    struct Editor_Square* source = NULL;
    struct Editor_Square* square;
    struct Editor_Square* reuse;
    int scratch;
    int index;
    int was_in_stroke;
    int join_stroke;
    int filled = 0;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, key, sizeof(key));
    ToriRSMapEd_GetString(&reader, storage, sizeof(storage));
    template_kind = ToriRSMapEd_GetU32(&reader);
    join_stroke = (template_kind & TORIRSMAPED_DOC_CREATE_IN_STROKE) != 0;
    template_kind &= ~TORIRSMAPED_DOC_CREATE_IN_STROKE;
    ToriRSMapEd_GetString(&reader, source_key, sizeof(source_key));
    fill_height = (int)ToriRSMapEd_GetU32(&reader);
    fill_underlay = (int)ToriRSMapEd_GetU32(&reader);
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }

    if( kind != EDITOR_DOC_SQUARE )
    {
        send_status(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_UNSUPPORTED);
        return;
    }
    if( strcmp(storage, "maps") == 0 )
        storage[0] = '\0';
    if( !Editor_SquareKeyParse(key, &map_x, &map_z) || !Editor_DocStorageValid(storage)
        || template_kind > EDITOR_DOC_TEMPLATE_FLAT
        || (template_kind == EDITOR_DOC_TEMPLATE_FLAT
            && (fill_height < 0 || fill_height > 255 || fill_underlay < 0
                || fill_underlay > EDITOR_UNDERLAY_MAX)) )
    {
        send_status(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_REFUSED);
        return;
    }

    /* A scratch square lives only on a scratch slot, and nothing else does
     * (Editor_DocStorageIsScratch). */
    scratch = Editor_DocStorageIsScratch(storage);
    if( scratch != Editor_DocIsScratchSlot(map_x, map_z) )
    {
        send_status(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_REFUSED);
        return;
    }
    /* A blank scratch square is a free slot: a placed one was cleared. */
    reuse = Editor_DocFindSquare(&maped->doc, map_x, map_z);
    if( reuse
        && !(scratch && reuse->loaded
             && Editor_DocStorageIsScratch(Editor_DocSquareStorage(&maped->doc, reuse))
             && Editor_SquareIsBlank(reuse)) )
        reuse = NULL;

    /* Taken in that storage, or open at all (one square per place). */
    square_file_key(file_key, sizeof(file_key), storage, key);
    if( maped->files.vtable->doc_load(
            maped->files.user_data, EDITOR_DOC_SQUARE, file_key, 0, &existing)
            == EDITOR_HOST_OK
        || (!reuse && Editor_DocFindSquare(&maped->doc, map_x, map_z)) )
    {
        Editor_HostBlobFree(&existing);
        TORIRS_LOG("torirsmaped: DOC_CREATE refused — %s already exists\n", file_key);
        send_status(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_REFUSED);
        return;
    }
    Editor_HostBlobFree(&existing);

    if( template_kind == EDITOR_DOC_TEMPLATE_COPY )
    {
        char source_storage[EDITOR_DOC_STORAGE_MAX];
        char source_bare[EDITOR_DOC_KEY_MAX];
        int source_x;
        int source_z;
        enum EditorHost_Status status = EDITOR_HOST_REFUSED;

        if( Editor_DocSplitSquareKey(source_key, source_storage, source_bare) )
        {
            Editor_SquareKeyParse(source_bare, &source_x, &source_z);
            status = authority_open_square(maped, source_storage, source_x, source_z, &source);
        }
        if( status != EDITOR_HOST_OK )
        {
            send_status(session, TORIRSMAPED_REQ_DOC_CREATE, status);
            return;
        }
    }

    square = reuse ? reuse : Editor_DocOpenSquare(&maped->doc, map_x, map_z);
    if( !square )
    {
        send_status(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_IO_ERROR);
        return;
    }
    index = (int)(square - maped->doc.squares);
    Editor_DocSquareSetStorage(&maped->doc, square, storage);
    maped->doc.square_created[index] = 1;
    square->loaded = 1;
    square->dirty_map = 1;
    square->dirty_loc = 1;

    /* The fill is its own undo step, whatever stroke a client has open --
     * unless the client asked it to join that stroke (the instance helper,
     * TORIRSMAPED_DOC_CREATE_IN_STROKE). */
    was_in_stroke = maped->undo.in_stroke;
    join_stroke = join_stroke && was_in_stroke;
    if( !join_stroke )
        Editor_UndoStrokeBegin(&maped->undo);
    if( template_kind == EDITOR_DOC_TEMPLATE_FLAT )
    {
        for( int x = 0; x < EDITOR_SQUARE_X; x++ )
        {
            for( int z = 0; z < EDITOR_SQUARE_Z; z++ )
            {
                struct Editor_Cmd command;
                Editor_CmdInitSquare(&command, EDITOR_CMD_TILE, map_x, map_z);
                command.u.tile.level = 0;
                command.u.tile.x = x;
                command.u.tile.z = z;
                /* Height 0 is no `h` token: the perlin ground. */
                command.u.tile.after.has_height = fill_height > 0;
                command.u.tile.after.height = (uint8_t)fill_height;
                command.u.tile.after.underlay_id = (uint16_t)fill_underlay;
                server_command(maped, &command);
                filled++;
            }
        }
    }
    else if( template_kind == EDITOR_DOC_TEMPLATE_COPY )
    {
        static const struct Editor_Tile empty;

        for( int level = 0; level < EDITOR_SQUARE_LEVELS; level++ )
        {
            for( int z = 0; z < EDITOR_SQUARE_Z; z++ )
            {
                for( int x = 0; x < EDITOR_SQUARE_X; x++ )
                {
                    const struct Editor_Tile* tile = &source->tiles[Editor_TileIndex(x, z, level)];
                    struct Editor_Cmd command;

                    if( memcmp(tile, &empty, sizeof(empty)) == 0 )
                        continue;
                    Editor_CmdInitSquare(&command, EDITOR_CMD_TILE, map_x, map_z);
                    command.u.tile.level = level;
                    command.u.tile.x = x;
                    command.u.tile.z = z;
                    command.u.tile.after = *tile;
                    server_command(maped, &command);
                    filled++;
                }
            }
        }
        for( int i = 0; i < source->loc_count; i++ )
        {
            struct Editor_Cmd command;
            Editor_CmdInitSquare(&command, EDITOR_CMD_LOC, map_x, map_z);
            command.has_after = 1;
            command.u.loc.after = source->locs[i];
            server_command(maped, &command);
            filled++;
        }
    }
    if( !join_stroke )
    {
        Editor_UndoStrokeEnd(&maped->undo);
        if( was_in_stroke )
            Editor_UndoStrokeBegin(&maped->undo);
    }

    TORIRS_LOG("torirsmaped: created %s (%d fill commands)\n", file_key, filled);
    send_status_extra(session, TORIRSMAPED_REQ_DOC_CREATE, EDITOR_HOST_OK, (uint32_t)filled);
}

/** Open (kind, key) in the authority and read it, once. NULL when the
 *  document cannot be opened or read; an absent file is an empty document. */
static struct Editor_TextDoc*
authority_text_doc(
    struct ToriRSMapEd* maped,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_DocHandle handle;

    if( !Editor_DocOpen(&maped->doc, kind, key, &handle) || !handle.text )
        return NULL;
    if( authority_load_doc(maped, &handle, key) != EDITOR_HOST_OK )
        return NULL;
    return handle.text;
}

static struct Editor_AllocText
alloc_text_of(const struct Editor_TextDoc* doc)
{
    struct Editor_AllocText text;

    text.text = doc->length > 0 ? doc->text : NULL;
    text.length = doc->length;
    return text;
}

/** The catalog kind of config type `type` ("loc", "npc", ...), or -1. */
static int
save_as_catalog_kind(const char* type)
{
    for( uint32_t kind = 0; kind < TORIRSMAPED_CATALOG_KIND_COUNT; kind++ )
        if( strcmp(ToriRSMapEdCatalog_KindName(kind), type) == 0 )
            return (int)kind;
    return -1;
}

/** Server overlays one record is read from at most: the record editor's
 *  layers less the cache half (editor_cfg.h). */
#define SAVE_AS_OVERLAYS_MAX (EDITOR_CFG_RECORD_LAYERS_MAX - 1)

/**
 * The server half of SAVE_AS (editor_alloc.h Editor_AllocCopyOverlayPlan):
 * the commands that give `new_name` an authored overlay of its own, under
 * the server root `root` (Editor_HostServerRoot), holding
 * what the source's server overlays resolve to. A loc, npc or obj only (a
 * floor has no server half). The overlays are the ones the catalog says
 * state the source; each block is read from the AUTHORITY's document, so an
 * unsaved edit of the source is copied as it stands.
 *
 * Returns the command count with `*out_commands` owned by the caller (NULL
 * when 0). -1 while the catalog is still being built: nobody can say yet
 * which overlays state the source, and the caller refuses the copy. 0 when
 * the source states no server field, and -- said in the log, never silently
 * -- when the copy's overlay key does not fit: the copy is made without its
 * server half, as every copy was before 2026-11-11.
 */
static int
save_as_overlay_plan(
    struct ToriRSMapEd* maped,
    const char* type,
    const char* name,
    const char* new_name,
    const char* root,
    struct Editor_Cmd** out_commands)
{
    char (*overlays)[TORIRSMAPED_CATALOG_OVERLAY_MAX];
    struct Editor_AllocOverlayLayer layers[SAVE_AS_OVERLAYS_MAX];
    struct Editor_Cmd* commands;
    int const kind = save_as_catalog_kind(type);
    int overlay_count;
    int layer_count = 0;
    int capacity;
    int count;

    *out_commands = NULL;
    if( strcmp(type, "loc") != 0 && strcmp(type, "npc") != 0 && strcmp(type, "obj") != 0 )
        return 0;
    if( !maped->catalog || kind < 0 )
        return 0;
    overlays = ToriMem_Calloc(ToriMem_Editor(), SAVE_AS_OVERLAYS_MAX, sizeof(*overlays));
    assert(overlays);
    overlay_count =
        ToriRSMapEdCatalog_RecordOverlays(maped->catalog, (uint32_t)kind, name, overlays, SAVE_AS_OVERLAYS_MAX);
    if( overlay_count < 0 )
    {
        /* Which overlays state the source is the index's answer: without
         * it the copy would be a monster that fights like nothing. */
        ToriMem_Free(ToriMem_Editor(), overlays);
        return -1;
    }
    for( int i = 0; i < overlay_count; i++ )
    {
        char key[EDITOR_DOC_KEY_MAX];
        struct Editor_TextDoc* doc;

        if( !Editor_CfgOverlayKey(key, type, name, overlays[i]) )
            continue;
        doc = authority_text_doc(maped, EDITOR_DOC_CFG, key);
        if( !doc || doc->length == 0 )
            continue;
        layers[layer_count].overlay = overlays[i];
        layers[layer_count].text = doc->text;
        layers[layer_count].length = doc->length;
        layer_count++;
    }
    if( layer_count == 0 )
    {
        ToriMem_Free(ToriMem_Editor(), overlays);
        return 0;
    }
    /* The copy's overlay document, open in the authority before a command
     * names it (a command to a document nobody opened is dropped), and
     * empty: a file left there by an earlier record of this name is not
     * written over. */
    {
        char path[EDITOR_DOC_KEY_MAX];
        char key[EDITOR_DOC_KEY_MAX];
        struct Editor_TextDoc* doc = NULL;

        path[0] = '\0';
        if( Editor_AllocCopyOverlayPath(type, new_name, root, path, sizeof(path))
            && Editor_CfgOverlayKey(key, type, new_name, path) )
            doc = authority_text_doc(maped, EDITOR_DOC_CFG, key);
        if( !doc || doc->length > 0 )
        {
            TORIRS_REPORT("torirsmaped: SAVE_AS %s:%s -> %s: its overlay server/scripts/%s %s, so the copy has "
                          "the cache block only\n", type, name, new_name, path,
                doc ? "already holds a block of that name" : "cannot be opened (too long a name?)");
            ToriMem_Free(ToriMem_Editor(), overlays);
            return 0;
        }
    }
    capacity = Editor_AllocCopyOverlayBound(layers, layer_count);
    commands = ToriMem_Alloc(ToriMem_Editor(), sizeof(*commands) * (size_t)capacity);
    assert(commands);
    count = Editor_AllocCopyOverlayPlan(type, name, new_name, root, layers, layer_count, commands, capacity);
    ToriMem_Free(ToriMem_Editor(), overlays);
    if( count <= 0 )
    {
        if( count < 0 )
            TORIRS_REPORT("torirsmaped: SAVE_AS %s:%s -> %s: its server overlay could not be planned (too long a "
                          "name?), so the copy has the cache block only\n", type, name, new_name);
        ToriMem_Free(ToriMem_Editor(), commands);
        return 0;
    }
    *out_commands = commands;
    return count;
}

/**
 * SAVE_AS(CFG, "<type>:<name>", "<type>:<new name>"): copy a loc, npc, obj,
 * underlay or overlay definition to a new name with a fresh id (design #save
 * "Save as new").
 *
 * The copy is a cache record with model data, so a client must hold it: it
 * is a PINNED line of pack/<rev>/<type>.names, `id=name` at the namespace's next
 * pinned id (editor_alloc.h), numbered over the tree's name tables and
 * member indexes with the table and the member index read from their OPEN
 * documents when they are open — a copy not saved yet holds its id, one an
 * undo took back does not. The copy goes out as ordinary FACT_CMDs in one
 * undo step: the table line, the CFG_BLOCK add and every field of the
 * source -- and, for a loc, npc or obj,
 * the source's SERVER fields into the copy's own authored overlay
 * (save_as_overlay_plan), so a copied monster fights as its source does.
 */
static void
handle_save_as(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t kind;
    char key[EDITOR_DOC_KEY_MAX];
    char new_key[EDITOR_DOC_KEY_MAX];
    char type[32];
    char new_type[32];
    char name[EDITOR_CMD_NAME_MAX];
    char new_name[EDITOR_CMD_NAME_MAX];
    char doc_key[EDITOR_DOC_KEY_MAX];
    struct Editor_TextDoc* source;
    struct Editor_TextDoc* target;
    struct Editor_TextDoc* table;
    struct Editor_TextDoc* index = NULL;
    struct Editor_TextDoc* world_table = NULL;
    struct Editor_DocHandle handle;
    struct Editor_AllocNs state;
    struct Editor_AllocCopyRequest request;
    char world[64];
    char world_label[64];
    enum Editor_AllocWorldKind world_kind;
    struct Editor_AllocText table_text;
    struct Editor_AllocText index_text;
    struct Editor_AllocResult result;
    struct Editor_Cmd* commands;
    struct Editor_Cmd* overlay_commands = NULL;
    enum Editor_AllocStatus status;
    int capacity;
    int overlay_count;
    int was_in_stroke;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, key, sizeof(key));
    ToriRSMapEd_GetString(&reader, new_key, sizeof(new_key));
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    /* An overlay block ("npc:x@<overlay>") is not a definition to copy. */
    if( kind != EDITOR_DOC_CFG || Editor_CfgKeyOverlay(key) || Editor_CfgKeyOverlay(new_key) )
    {
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_UNSUPPORTED);
        return;
    }
    if( !Editor_CfgKeySplit(key, type, sizeof(type), name, sizeof(name))
        || !Editor_CfgKeySplit(new_key, new_type, sizeof(new_type), new_name, sizeof(new_name))
        || strcmp(type, new_type) != 0 || !name[0] || !new_name[0] )
    {
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_REFUSED);
        return;
    }
    /* The types whose records are a block of fields and an id a name table
     * pins. The floors are two of them (the Palette's New underlay / New
     * overlay): their ids are pinned in pack/<rev>/<type>.names too -- a world's
     * underlays are in its configs/<world>/underlay.names the same way -- and a
     * map states one as the id + 1. */
    if( strcmp(type, "loc") != 0 && strcmp(type, "npc") != 0 && strcmp(type, "obj") != 0
        && strcmp(type, "underlay") != 0 && strcmp(type, "overlay") != 0 )
    {
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_UNSUPPORTED);
        return;
    }

    /* Which tree the copy is made in (editor_alloc.h, the active world): a
     * labelled revision's client half is its cache, so it takes no new
     * client record; a world takes it in its own folder and table. */
    world_kind = Editor_AllocWorld(maped->content_dir, world, sizeof(world), world_label, sizeof(world_label));
    if( world_kind == EDITOR_ALLOC_WORLD_FROZEN )
    {
        TORIRS_LOG("torirsmaped: SAVE_AS %s -> %s refused: %s matches its cache and takes no new records; "
                   "make content in a world (manifests/manifest_torirs_mapeditor.ini)\n",
                   key, new_key, world_label[0] ? world_label : "this revision");
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_FROZEN);
        return;
    }

    source = authority_text_doc(maped, EDITOR_DOC_CFG, key);
    if( !source || source->length == 0 )
    {
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_ABSENT);
        return;
    }
    /* The new record must be nobody's: no block of that name on disk or in
     * the authority. The allocator refuses a name any table binds. */
    target = authority_text_doc(maped, EDITOR_DOC_CFG, new_key);
    if( !target || target->length > 0 )
    {
        TORIRS_LOG("torirsmaped: SAVE_AS refused — %s already exists\n", new_key);
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_REFUSED);
        return;
    }
    if( world_kind == EDITOR_ALLOC_WORLD_OWN )
    {
        /* The world's own record file and its name table, open in the
         * authority before a command names them (and the record file empty). */
        char world_key[EDITOR_DOC_KEY_MAX];

        Editor_AllocRecordKey(type, new_name, world, world_key, sizeof(world_key));
        target = authority_text_doc(maped, EDITOR_DOC_CFG, world_key);
        if( !target || target->length > 0 )
        {
            TORIRS_LOG("torirsmaped: SAVE_AS refused — %s already exists\n", world_key);
            send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_REFUSED);
            return;
        }
        snprintf(doc_key, sizeof(doc_key), "configs:%s/%s.names", world, type);
        world_table = authority_text_doc(maped, EDITOR_DOC_TEXT, doc_key);
        if( !world_table )
        {
            send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_IO_ERROR);
            return;
        }
    }
    Editor_AllocDocKey(type, "names", doc_key, sizeof(doc_key));
    table = authority_text_doc(maped, EDITOR_DOC_TEXT, doc_key);
    if( !table )
    {
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_IO_ERROR);
        return;
    }
    /* The member index is read from disk unless someone has it open. */
    Editor_AllocDocKey(type, "index", doc_key, sizeof(doc_key));
    if( Editor_DocFind(&maped->doc, EDITOR_DOC_TEXT, doc_key, &handle) && handle.text
        && handle.text->loaded )
        index = handle.text;

    table_text = alloc_text_of(table);
    if( index )
        index_text = alloc_text_of(index);
    if( !Editor_AllocNsLoadWith(
            &state, maped->content_dir, type, index ? &index_text : NULL, &table_text) )
    {
        TORIRS_LOG("torirsmaped: SAVE_AS %s -> %s refused: %s\n", key, new_key, state.error);
        Editor_AllocNsFree(&state);
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_IO_ERROR);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.ns = type;
    request.source_name = name;
    request.source_text = source->text;
    request.source_length = source->length;
    request.new_name = new_name;
    request.target = EDITOR_ALLOC_CLIENT;
    request.names_file = table_text;
    if( world_kind == EDITOR_ALLOC_WORLD_OWN )
    {
        request.world = world;
        request.world_names_file = alloc_text_of(world_table);
    }
    capacity = Editor_AllocCopyCommandBound(&request);
    commands = ToriMem_Alloc(ToriMem_Editor(), sizeof(*commands) * (size_t)capacity);
    assert(commands);
    status = Editor_AllocCopyPlan(&state, &request, commands, capacity, &result);
    Editor_AllocNsFree(&state);
    if( status != EDITOR_ALLOC_OK )
    {
        TORIRS_LOG("torirsmaped: SAVE_AS %s -> %s refused (allocation status %d)\n", key, new_key,
            (int)status);
        ToriMem_Free(ToriMem_Editor(), commands);
        send_status(session, TORIRSMAPED_REQ_SAVE_AS,
            status == EDITOR_ALLOC_NO_ROOM ? EDITOR_HOST_IO_ERROR : EDITOR_HOST_REFUSED);
        return;
    }

    /* The server half (a loc / npc / obj): what the source's overlays say,
     * into the copy's own. Planned before anything applies, so the step is
     * whole or absent. */
    {
        /* In the server folder of the world the copy is made in, the one it
         * compiles (Editor_HostServerRoot), never the bare server/scripts. */
        char root[EDITOR_HOST_SERVER_ROOT_MAX];
        if( Editor_HostServerRoot(maped->content_dir, root, sizeof(root)) )
            overlay_count = save_as_overlay_plan(maped, type, name, result.name, root, &overlay_commands);
        else
        {
            TORIRS_REPORT("torirsmaped: SAVE_AS %s -> %s: no world folder is known (no pack revconfig, no meta.ini), "
                          "so the copy has the cache block only\n", key, new_key);
            overlay_count = 0;
            overlay_commands = NULL;
        }
    }
    if( overlay_count < 0 )
    {
        /* Refused whole, not made without its server half (until
         * 2026-11-11 a copy in a fresh session's first two minutes was). */
        TORIRS_LOG("torirsmaped: SAVE_AS %s -> %s refused: the catalog index is still being built\n", key, new_key);
        ToriMem_Free(ToriMem_Editor(), commands);
        send_status(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_BUSY);
        return;
    }

    /* One undo step, whatever stroke a client has open. */
    was_in_stroke = maped->undo.in_stroke;
    Editor_UndoStrokeBegin(&maped->undo);
    for( int i = 0; i < result.command_count; i++ )
        server_command(maped, &commands[i]);
    for( int i = 0; i < overlay_count; i++ )
        server_command(maped, &overlay_commands[i]);
    Editor_UndoStrokeEnd(&maped->undo);
    if( was_in_stroke )
        Editor_UndoStrokeBegin(&maped->undo);
    ToriMem_Free(ToriMem_Editor(), commands);
    ToriMem_Free(ToriMem_Editor(), overlay_commands);

    /* No file holds the copy until a save: the catalog lists it from the
     * authority's document meanwhile (ToriRSMapEdCatalog_PendingSync, before
     * the next catalog request is answered). */
    {
        int const kind = save_as_catalog_kind(type);
        if( maped->catalog && kind >= 0 )
            ToriRSMapEdCatalog_PendingAdd(maped->catalog, (uint32_t)kind, (int)result.id, result.name);
    }

    TORIRS_LOG("torirsmaped: copied %s to %s:%s, id %d (%d commands, %d of them its server overlay)\n", key,
        type, result.name, (int)result.id, result.command_count + overlay_count, overlay_count);
    send_status_extra(session, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_OK, (uint32_t)result.id);
}

/* ---- catalog dispatch (torirs_maped_catalog.c does the work) ---- */

static void
handle_catalog(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdCatalog* catalog = maped->catalog;
    struct ToriRSMapEdBuf out;
    uint32_t fact;
    int ok;

    assert(catalog);
    memset(&out, 0, sizeof(out));
    /* The records SAVE_AS made that no file holds yet answer from the
     * authority's documents: listed, current, or gone with their undo. */
    (void)ToriRSMapEdCatalog_PendingSync(catalog, &maped->doc);
    if( type == TORIRSMAPED_REQ_CATALOG_QUERY )
    {
        /* u32 kind, string filter, u32 flags: a TORIRSMAPED_CATALOG_WATCH
         * asker hears FACT_CATALOG_CHANGED from now on. */
        if( length >= 8 )
        {
            uint32_t const filter = (uint32_t)body[4] | ((uint32_t)body[5] << 8) | ((uint32_t)body[6] << 16)
                                    | ((uint32_t)body[7] << 24);
            if( filter <= length - 8 && length - 8 - filter >= 4 )
            {
                const uint8_t* f = body + 8 + filter;
                uint32_t const flags =
                    (uint32_t)f[0] | ((uint32_t)f[1] << 8) | ((uint32_t)f[2] << 16) | ((uint32_t)f[3] << 24);
                if( flags & TORIRSMAPED_CATALOG_WATCH )
                    session->catalog_changed = 1;
            }
        }
        ok = ToriRSMapEdCatalog_HandleQuery(catalog, body, length, &out);
        fact = TORIRSMAPED_FACT_CATALOG_PAGE;
    }
    else if( type == TORIRSMAPED_REQ_CATALOG_RECORD )
    {
        ok = ToriRSMapEdCatalog_HandleRecord(catalog, body, length, &out);
        fact = TORIRSMAPED_FACT_CATALOG_RECORD;
    }
    else if( type == TORIRSMAPED_REQ_CATALOG_USES )
    {
        ok = ToriRSMapEdCatalog_HandleUses(catalog, body, length, &out);
        fact = TORIRSMAPED_FACT_CATALOG_USES;
    }
    else
    {
        ok = ToriRSMapEdCatalog_HandleSquares(
            catalog, &maped->doc, body, length, &session->catalog_square_locs, &out);
        fact = TORIRSMAPED_FACT_CATALOG_SQUARES;
    }
    if( ok )
        send_buf(session, fact, &out);
    else
        session->alive = 0;
    ToriRSMapEd_BufFree(&out);
}

/**
 * The atlas changed under every window: a square was created in the
 * authority (`disk_changed` 0), or a save may have written squares (1: re-stat
 * maps/ and broadcast only if something there changed). Nothing to say until
 * the catalog has been built — until then no connection holds an atlas.
 */
static void
catalog_atlas_changed(
    struct ToriRSMapEd* maped,
    int disk_changed)
{
    struct ToriRSMapEdCatalog* catalog = maped->catalog;
    /* [0] the v2 rows, [1] the rows with loc_count: each connection gets the
     * form it asked CATALOG_SQUARES for, encoded only if someone wants it. */
    struct ToriRSMapEdBuf payload[2];
    int encoded[2] = { 0, 0 };

    assert(catalog);
    if( !ToriRSMapEdCatalog_Built(catalog) )
        return;
    if( disk_changed && !ToriRSMapEdCatalog_RefreshMaps(catalog) )
        return;
    memset(payload, 0, sizeof(payload));
    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        int form;
        if( !session || !session->alive || session->version < TORIRSMAPED_PROTO_VERSION )
            continue;
        form = session->catalog_square_locs ? 1 : 0;
        if( !encoded[form] )
        {
            ToriRSMapEdCatalog_EncodeSquares(catalog, &maped->doc, form, &payload[form]);
            encoded[form] = 1;
        }
        send_buf(session, TORIRSMAPED_FACT_CATALOG_SQUARES_CHANGED, &payload[form]);
    }
    ToriRSMapEd_BufFree(&payload[0]);
    ToriRSMapEd_BufFree(&payload[1]);
}

/**
 * After a request's saves (SAVE, SAVE_ALL, the v1 square and spawn saves,
 * RUN's save, a publish's save-first): the catalog takes in exactly the files
 * they wrote or removed (ToriRSMapEdCatalog_RefreshPaths) -- not a re-stat of
 * maps/ and a whole-tree sweep after it, which held the frame ~0.26 s on
 * every Save -- and every window gets the atlas when a square file was among
 * them (the maps revision moved, as RefreshMaps would have moved it). A
 * request that wrote nothing touches nothing. Until the index is built
 * nobody holds an atlas, and the build reads the tree as it stands.
 */
static void
catalog_saved(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdCatalog* catalog = maped->catalog;

    assert(catalog);
    if( maped->saved_path_count == 0 )
        return;
    /* A saved script or script.packsources changes what the links find. */
    maped->links_stale = 1;
    maped->links_stale_serial++;
    if( ToriRSMapEdCatalog_Built(catalog) )
    {
        uint32_t const maps = ToriRSMapEdCatalog_MapsRevision(catalog);
        (void)ToriRSMapEdCatalog_RefreshPaths(
            catalog, (const char* const*)maped->saved_paths, maped->saved_path_count);
        if( ToriRSMapEdCatalog_MapsRevision(catalog) != maps )
            catalog_atlas_changed(maped, 0);
    }
    saved_paths_clear(maped);
}

/*
 * TORIRSMAPED_TEST_DELAY=<REQUEST>:<ms>[,<REQUEST>:<ms>...]: sleep that long
 * before answering each such request (a name -- SAVE_ALL, SAVE, CATALOG_QUERY,
 * DOC_OPEN, SQUARE_OPEN, CMD, UNDO, CATALOG_RECORD -- a frame number, or * for
 * every request). A
 * test hook: it proves the editor window keeps drawing while its server is
 * slow (editor_host.h, "requests that do not wait"). In an embedded server
 * the sleep is the window's own, as every embedded request's work is.
 */
static int
test_delay_ms(uint32_t type)
{
    static const struct
    {
        const char* name;
        uint32_t type;
    } names[] = {
        { "SAVE_ALL", TORIRSMAPED_REQ_SAVE_ALL },
        { "SAVE", TORIRSMAPED_REQ_SAVE },
        { "CATALOG_QUERY", TORIRSMAPED_REQ_CATALOG_QUERY },
        { "CATALOG_RECORD", TORIRSMAPED_REQ_CATALOG_RECORD },
        { "DOC_OPEN", TORIRSMAPED_REQ_DOC_OPEN },
        { "SQUARE_OPEN", TORIRSMAPED_REQ_SQUARE_OPEN },
        { "CMD", TORIRSMAPED_REQ_CMD },
        { "UNDO", TORIRSMAPED_REQ_UNDO },
    };
    const char* spec = getenv("TORIRSMAPED_TEST_DELAY");
    const char* at;

    if( !spec || !spec[0] )
        return 0;
    for( at = spec; *at; )
    {
        const char* colon = strchr(at, ':');
        const char* comma;
        size_t name_length;
        uint32_t named = 0;

        if( !colon )
            return 0;
        name_length = (size_t)(colon - at);
        /* "*": every request (the window's never-waits check). */
        if( at[0] == '*' && name_length == 1 )
            named = type;
        else if( at[0] >= '0' && at[0] <= '9' )
            named = (uint32_t)atoi(at);
        else
            for( size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++ )
                if( strlen(names[i].name) == name_length && strncmp(names[i].name, at, name_length) == 0 )
                    named = names[i].type;
        if( named == type )
            return atoi(colon + 1);
        comma = strchr(colon, ',');
        if( !comma )
            return 0;
        at = comma + 1;
    }
    return 0;
}

static void
test_delay(uint32_t type)
{
    int const ms = test_delay_ms(type);
    struct timespec ts;

    if( ms <= 0 )
        return;
    fprintf(stderr, "torirsmaped: TORIRSMAPED_TEST_DELAY: request %u answered %d ms late\n", type, ms);
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void
handle_frame(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    int v2 = session->version >= TORIRSMAPED_PROTO_VERSION;

    assert(session);
    assert(maped);
    assert(maped->open);
    test_delay(type);

    switch( type )
    {
    case TORIRSMAPED_REQ_HELLO:
    {
        uint8_t payload[16];
        uint32_t wanted_group;
        uint32_t version;
        if( length != 12 )
        {
            session->alive = 0;
            return;
        }
        /* A v1 peer keeps speaking v1 — every frame it gets back is one it
         * knows. Anything newer than v1 is answered at our version. */
        version = ToriRSMapEd_ReadU32(body);
        session->version = version >= TORIRSMAPED_PROTO_VERSION ? TORIRSMAPED_PROTO_VERSION
                                                                : TORIRSMAPED_PROTO_VERSION_V1;
        session->role = ToriRSMapEd_ReadU32(body + 4);
        /* Group membership: joining an existing Client is stated, a new one
         * granted. Ids only grow, so a departed Client's id never comes
         * back attached to a stranger's state. */
        wanted_group = ToriRSMapEd_ReadU32(body + 8);
        if( wanted_group == 0 )
            wanted_group = ++maped->next_client_id;
        else if( wanted_group > maped->next_client_id )
            maped->next_client_id = wanted_group;
        session->client_id = wanted_group;
        ToriRSMapEd_WriteU32(payload, session->version);
        ToriRSMapEd_WriteU32(payload + 4, (uint32_t)maped->writable);
        ToriRSMapEd_WriteU32(payload + 8, session->client_id);
        ToriRSMapEd_WriteU32(payload + 12, maped->capabilities);
        if( session->version >= TORIRSMAPED_PROTO_VERSION && !maped->writable )
        {
            /* A read-only server names who holds its tree, so every window
             * can say why it cannot save. */
            struct ToriRSMapEdBuf hello;
            memset(&hello, 0, sizeof(hello));
            ToriRSMapEd_BufWrite(&hello, payload, 16);
            ToriRSMapEd_PutString(&hello, maped->read_only_reason);
            send_buf(session, TORIRSMAPED_FACT_HELLO, &hello);
            ToriRSMapEd_BufFree(&hello);
        }
        else
            send_frame(
                session,
                TORIRSMAPED_FACT_HELLO,
                payload,
                session->version >= TORIRSMAPED_PROTO_VERSION ? 16 : 12);
        /* The live state follows the greeting (torirs_maped_live.h
         * ToriRSMapEd_LiveWelcome): the host keeps the facts for the panels
         * that take them once they exist. */
        ToriRSMapEd_LiveWelcome(maped, session);
        return;
    }
    case TORIRSMAPED_REQ_SQUARE_LIST:
        handle_square_list(session, maped);
        return;
    case TORIRSMAPED_REQ_SQUARE_LOAD:
        handle_square_load(session, maped, body, length);
        return;
    case TORIRSMAPED_REQ_SQUARE_SAVE:
        handle_square_save(session, maped, body, length);
        catalog_saved(maped);
        return;
    case TORIRSMAPED_REQ_SPAWN_SAVE:
        handle_spawn_save(session, maped, body, length);
        catalog_saved(maped);
        return;
    case TORIRSMAPED_REQ_SQUARE_OPEN:
        handle_square_open(session, maped, body, length);
        return;
    case TORIRSMAPED_REQ_CMD:
        handle_cmd(session, maped, body, length);
        return;
    case TORIRSMAPED_REQ_UNDO:
    case TORIRSMAPED_REQ_REDO:
        handle_history(session, maped, type);
        return;
    case TORIRSMAPED_REQ_STROKE:
        if( length != 4 )
        {
            session->alive = 0;
            return;
        }
        if( ToriRSMapEd_ReadU32(body) )
            Editor_UndoStrokeBegin(&maped->undo);
        else
            Editor_UndoStrokeEnd(&maped->undo);
        send_status(session, TORIRSMAPED_REQ_STROKE, EDITOR_HOST_OK);
        return;
    case TORIRSMAPED_REQ_SAVE_ALL:
        handle_save_all(session, maped);
        catalog_saved(maped);
        return;
    case TORIRSMAPED_REQ_STATE_SET:
    {
        uint32_t key;
        uint32_t count;
        uint8_t payload[12 + 4 * TORIRSMAPED_STATE_VALUES_MAX];
        int slot = -1;

        if( length < 8 )
        {
            session->alive = 0;
            return;
        }
        key = ToriRSMapEd_ReadU32(body);
        count = ToriRSMapEd_ReadU32(body + 4);
        if( count > TORIRSMAPED_STATE_VALUES_MAX || length != 8 + count * 4 )
        {
            session->alive = 0;
            return;
        }
        /* The VIEW_SELF question, and camera keys only their owner may set
         * (torirs_maped_view.h). */
        if( view_state_set_intercept(session, maped, key) )
            return;

        /* Store last-writer-wins under the requester's group, for that
         * group's STATE_SYNC replay. The store never interprets the values —
         * semantics are the clients' contract. */
        for( int i = 0; i < maped->state_count; i++ )
        {
            if( maped->state[i].client_id == session->client_id
                && maped->state[i].key == key )
            {
                slot = i;
                break;
            }
        }
        if( slot < 0 && maped->state_count < TORIRSMAPED_STATE_KEYS_MAX )
            slot = maped->state_count++;
        if( slot >= 0 )
        {
            maped->state[slot].client_id = session->client_id;
            maped->state[slot].key = key;
            maped->state[slot].count = count;
            for( uint32_t i = 0; i < count; i++ )
                maped->state[slot].values[i] =
                    (int32_t)ToriRSMapEd_ReadU32(body + 8 + i * 4);
        }
        else
            TORIRS_LOG("torirsmaped: state store full — key %u relayed but not stored\n",
                key);

        maped->seq++;
        ToriRSMapEd_WriteU32(payload, maped->seq);
        ToriRSMapEd_WriteU32(payload + 4, key);
        ToriRSMapEd_WriteU32(payload + 8, count);
        memcpy(payload + 12, body + 8, count * 4);
        broadcast_group(
            maped, session->client_id, TORIRSMAPED_FACT_STATE, payload, 12 + count * 4);
        return;
    }
    case TORIRSMAPED_REQ_STATE_SYNC:
    {
        uint8_t payload[12 + 4 * TORIRSMAPED_STATE_VALUES_MAX];
        uint32_t replayed = 0;

        for( int i = 0; i < maped->state_count; i++ )
        {
            uint32_t count = maped->state[i].count;

            if( maped->state[i].client_id != session->client_id )
                continue;
            /* STATE_SET, the store's one writer, refuses a count over the
             * max, so every entry fits payload (test_state_store_bounds).
             * The i686 GCC LTO link cannot see that through the stored count
             * and warned 60 times (-Wstringop-overflow) that this loop writes
             * past payload; the array's own bound beside count is the bound
             * it can see. It never ends the loop: the assert is the rule. */
            assert(count <= TORIRSMAPED_STATE_VALUES_MAX);
            ToriRSMapEd_WriteU32(payload, maped->seq);
            ToriRSMapEd_WriteU32(payload + 4, maped->state[i].key);
            ToriRSMapEd_WriteU32(payload + 8, count);
            for( uint32_t v = 0; v < count && v < TORIRSMAPED_STATE_VALUES_MAX; v++ )
                ToriRSMapEd_WriteU32(
                    payload + 12 + v * 4, (uint32_t)maped->state[i].values[v]);
            send_frame(session, TORIRSMAPED_FACT_STATE, payload, 12 + count * 4);
            replayed++;
        }
        send_status_extra(
            session, TORIRSMAPED_REQ_STATE_SYNC, EDITOR_HOST_OK, replayed);
        return;
    }
    case TORIRSMAPED_REQ_BYE:
        session->alive = 0;
        return;
    default:
        break;
    }

    /* The v2 frames. A v1 peer never sends them; one that does is speaking a
     * protocol it did not declare, which is a framing error like any other. */
    if( v2 && type == TORIRSMAPED_REQ_DOC_OPEN )
    {
        double const t0 = ToriRSMapEd_PumpTraceNow();
        handle_doc_open(session, maped, body, length);
        if( t0 != 0.0 && length > 8 )
        {
            char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
            struct ToriRSMapEdReader reader;
            ToriRSMapEd_ReaderInit(&reader, body, length);
            (void)ToriRSMapEd_GetU32(&reader);
            ToriRSMapEd_GetString(&reader, key, sizeof(key));
            if( ToriRSMapEd_PumpTraceNow() - t0 >= 1.0 )
                fprintf(stderr, "torirsmaped: pump: doc open kind %u '%s' took %.1f ms\n", ToriRSMapEd_ReadU32(body), key,
                    ToriRSMapEd_PumpTraceNow() - t0);
        }
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_DOC_CLOSE )
    {
        handle_doc_close(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_SAVE )
    {
        handle_save(session, maped, body, length);
        catalog_saved(maped);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_SAVE_AS )
    {
        handle_save_as(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_DOC_CREATE )
    {
        int squares_before = maped->doc.square_count;
        handle_doc_create(session, maped, body, length);
        if( maped->doc.square_count != squares_before )
            catalog_atlas_changed(maped, 0);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_SPAWN_VIEW )
    {
        handle_spawn_view(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_BUILD )
    {
        handle_build(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_RUN )
    {
        handle_run(session, maped, length);
        return;
    }
    /* The Submit queue and Restart world (torirs_maped_submit.c). */
    if( v2
        && (type == TORIRSMAPED_REQ_SUBMIT || type == TORIRSMAPED_REQ_SUBMIT_CANCEL
            || type == TORIRSMAPED_REQ_LIVE_RESTART || type == TORIRSMAPED_REQ_LIVE_DEBUG) )
    {
        handle_submit(session, maped, type, body, length);
        return;
    }
    if( v2
        && (type == TORIRSMAPED_REQ_LIVE_ATTACH || type == TORIRSMAPED_REQ_LIVE_DETACH
            || type == TORIRSMAPED_REQ_LIVE_CHEAT || type == TORIRSMAPED_REQ_LIVE_SUBSCRIBE
            || type == TORIRSMAPED_REQ_LIVE_PLAY) )
    {
        handle_live(session, maped, type, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_CATALOG_REVALIDATE )
    {
        handle_catalog_revalidate(session, maped);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_UNSAVED_LIST )
    {
        handle_unsaved_list(session, maped, length);
        return;
    }
    if( v2
        && (type == TORIRSMAPED_REQ_CATALOG_QUERY || type == TORIRSMAPED_REQ_CATALOG_RECORD
            || type == TORIRSMAPED_REQ_CATALOG_SQUARES || type == TORIRSMAPED_REQ_CATALOG_USES) )
    {
        handle_catalog(session, maped, type, body, length);
        return;
    }
    if( v2 && type >= TORIRSMAPED_REQ_ACCOUNTS_RANGE_FIRST && type <= TORIRSMAPED_REQ_ACCOUNTS_RANGE_LAST )
    {
        handle_accounts(session, maped, type, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_WORLD )
    {
        handle_world(session, maped);
        return;
    }
    /* File > Open revconfig's list (torirs_maped_session_wire.c). */
    if( v2 && type == TORIRSMAPED_REQ_REVCONFIG_LIST )
    {
        handle_revconfig_list(session, maped, length);
        return;
    }
    /* New, New from, Open revconfig's states, Changes, Discard
     * (torirs_maped_revconfig.c). */
    if( v2 && handle_revconfig_manage(session, maped, type, body, length) )
        return;
    if( v2 && type == TORIRSMAPED_REQ_LINKS )
    {
        handle_links(session, maped, body, length);
        return;
    }
    /* The content tree, read only, for a window without one of its own
     * (torirs_maped_files.h). */
    if( v2 && type == TORIRSMAPED_REQ_FILE_LIST )
    {
        handle_file_list(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_FILE_READ )
    {
        handle_file_read(session, maped, body, length);
        return;
    }
    if( v2 && type == TORIRSMAPED_REQ_IMPORT )
    {
        handle_import(session, maped, body, length);
        return;
    }

    TORIRS_ERR("torirsmaped: unknown frame type %u — closing\n", type);
    session->alive = 0;
}

/* TORIRS_MAPED_PUMP_TRACE=<ms>: every request handled and every service
 * step of a pump that took longer than that prints a line naming it, so a
 * frame hitch inside the embedded server names its cause. 0 when off, so a
 * span is one branch. */
static int
ToriRSMapEd_PumpTraceMs(void)
{
    static int ms = -1;
    if( ms < 0 )
    {
        const char* env = getenv("TORIRS_MAPED_PUMP_TRACE");
        ms = env ? atoi(env) : 0;
        if( ms < 0 )
            ms = 0;
    }
    return ms;
}

static double
ToriRSMapEd_PumpTraceNow(void)
{
    struct timespec ts;
    if( ToriRSMapEd_PumpTraceMs() == 0 )
        return 0.0;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void
ToriRSMapEd_PumpTraceSpan(
    const char* what,
    int type,
    double t0)
{
    double took;
    if( t0 == 0.0 )
        return;
    took = ToriRSMapEd_PumpTraceNow() - t0;
    if( took < (double)ToriRSMapEd_PumpTraceMs() )
        return;
    if( type >= 0 )
        fprintf(stderr, "torirsmaped: pump: %s %d took %.1f ms\n", what, type, took);
    else
        fprintf(stderr, "torirsmaped: pump: %s took %.1f ms\n", what, took);
    fflush(stderr);
}

int
ToriRSMapEd_SessionPump(struct ToriRSMapEdSession* session)
{
    struct ToriRSMapEd* maped;
    uint8_t chunk[16384];
    int peer_gone = 0;

    assert(session);
    assert(session->maped);
    maped = session->maped;

    if( !session->alive )
        return 0;

    for( ;; )
    {
        int taken = session->transport.recv(session->transport.ctx, chunk, sizeof(chunk));
        if( taken < 0 )
        {
            /* The peer is gone, but its final requests may be sitting whole
             * in the buffer — act on them before dying, the way a socket
             * server drains before it sees EOF. */
            peer_gone = 1;
            break;
        }
        if( taken == 0 )
            break;
        ToriRSMapEd_BufWrite(&session->in, chunk, taken);
        if( taken < (int)sizeof(chunk) )
            break;
    }

    while( session->alive && ToriRSMapEd_BufAvailable(&session->in) >= TORIRSMAPED_FRAME_HEADER )
    {
        const uint8_t* head = ToriRSMapEd_BufPeek(&session->in);
        uint32_t type = ToriRSMapEd_ReadU32(head);
        uint32_t length = ToriRSMapEd_ReadU32(head + 4);

        if( length > TORIRSMAPED_PAYLOAD_MAX )
        {
            TORIRS_LOG("torirsmaped: frame length %u exceeds the %d byte bound — closing\n",
                length,
                TORIRSMAPED_PAYLOAD_MAX);
            session->alive = 0;
            break;
        }
        if( ToriRSMapEd_BufAvailable(&session->in)
            < TORIRSMAPED_FRAME_HEADER + (int)length )
            break;

        ToriRSMapEd_BufConsume(&session->in, TORIRSMAPED_FRAME_HEADER);
        /* The payload is contiguous at the head; handled in place, then
         * consumed. Handlers must not write into `in`, and none can — the
         * only writer is the recv loop above. */
        {
            double const t0 = ToriRSMapEd_PumpTraceNow();
            handle_frame(session, maped, type, ToriRSMapEd_BufPeek(&session->in), length);
            ToriRSMapEd_PumpTraceSpan("request", (int)type, t0);
        }
        ToriRSMapEd_BufConsume(&session->in, (int)length);
    }

    if( peer_gone )
        session->alive = 0;
    /* Builds and the live link advance on every pump: an embed pumps every
     * frame, so it needs no other call (torirs_maped_live.h). */
    ToriRSMapEd_Service(maped);
    {
        double const t0 = ToriRSMapEd_PumpTraceNow();
        ToriRSMapEd_AccountsService(maped);
        ToriRSMapEd_PumpTraceSpan("accounts service", -1, t0);
    }
    return session->alive;
}

/* The catalog is compiled into this unit, not linked beside it: every link
 * line that carries the server (the client with and without EMBED_SERVER,
 * the embed test, the daemon) already names this file. See the note at the
 * top of torirs_maped_catalog.c. */
#include "torirs_maped_catalog.c"

/* Views: SPAWN_VIEW, the camera keys and STATE_VIEW_SELF. Compiled into this
 * unit for the catalog's reason (torirs_maped_view.h, BUILD NOTE). */
#include "torirs_maped_view.c"

/* Builds, RUN and the live link. Compiled into this unit for the catalog's
 * reason (torirs_maped_build.h, BUILD NOTE); the live half shares the build
 * half's job state, so it follows it. */
#include "torirs_maped_build.c"
#include "torirs_maped_live.c"

/* Accounts: the session's player saves (torirs_maped_accounts.h, BUILD NOTE).
 * After the live half: it reads the jobs' player list and sends cheats. */
/* Its pure pieces first: the save codec and the tables (torirs_maped_acctsave.h),
 * also linked alone by io_server. */
#include "torirs_maped_acctsave.c"
#include "torirs_maped_accounts.c"

/* Editor sessions (torirs_maped_session.h): the session folder, its ports and
 * state files (also compiled alone by session_test), then the server's half,
 * which boots the session's game server through the live half above. */
#include "torirs_maped_session.c"
#include "torirs_maped_session_wire.c"

/* Revconfig management (torirs_maped_revconfig.h): New, New from, Open
 * revconfig's states, Changes. After the session's half, whose helpers it
 * reads; its codec is linked by the client too (maped/revconfig.mk). */
#include "torirs_maped_revconfig_codec.c"
#include "torirs_maped_revconfig.c"

/* Editor links (torirs_maped_links.h): the lookups (also compiled alone by
 * links_test), then REQ_WORLD and REQ_LINKS, which use this unit's session
 * helpers. The client reaches them only over the wire. */
#include "torirs_maped_links.c"
#include "torirs_maped_links_wire.c"
/* The development store's codec (src/devstore/devstore.c, libc only): the
 * build service's texts, deltas, verdicts, the session's generation folders.
 * Compiled in here so every link of the editor server -- the binary, the
 * client's embedded one, each test's own list -- has it once; a client with
 * the embedded game server has it from the server core. */
#if !defined(TORIRS_EMBED_SERVER)
#include "devstore/devstore.c"
#endif

/* The changed set (also compiled alone by its test), then the watcher that
 * feeds it. */
#include "torirs_maped_watch_set.c"
#include "torirs_maped_watch.c"
#include "torirs_maped_files.c"
#include "torirs_maped_files_wire.c"

/* Import a chunk (torirs_maped_import.h): the planner and the world reader
 * (also compiled alone by the import unit test), the codec (both directions
 * of REQ_IMPORT / FACT_IMPORT, which the client calls through this unit), then
 * the handler, which uses this unit's session helpers and edit path. */
#include "torirs_maped_import.c"
#include "torirs_maped_import_codec.c"
#include "torirs_maped_import_wire.c"
