#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "editor.h"

#include "editor_derive.h"
#include "editor_jm2.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "editor_areas.h"
#include "editor_palette.h"
#include "editor_scenes.h"
#include "log/torirs_log.h"
#include "torirsmaped/torirs_maped.h"

static void
intent_on_answer(
    void* ctx,
    uint32_t ticket);

int
Editor_OpenHost(
    struct Editor* editor,
    const struct EditorHost* host,
    const char* label,
    const struct RSCache* profile)
{
    assert(editor);
    assert(host);
    assert(host->vtable);
    assert(label);
    assert(profile);
    /* The session is a mirror; only a ToriRSMapEd connection has an
     * authority behind it to mirror. */
    assert(Editor_HostIsMapEd(host));

    memset(editor, 0, sizeof(*editor));
    Editor_DocInit(&editor->doc, profile);
    Editor_HistoryInit(&editor->history);

    editor->host = *host;
    editor->host_open = 1;
    Editor_HostMapEdSetAnswerHook(&editor->host, intent_on_answer, editor);
    /* The shared view state (editor_view_state.h). The token only has to
     * differ between windows: two processes differ by clock and address,
     * two sessions of one test process by address. */
    EditorViewStateLink_Init(&editor->view_state, (uint32_t)(uintptr_t)editor ^ (uint32_t)time(NULL));

    editor->writable = Editor_HostMapEdWritable(&editor->host);
    editor->capabilities = Editor_HostMapEdCapabilities(&editor->host);
    if( !editor->writable )
    {
        snprintf(editor->read_only_reason, sizeof(editor->read_only_reason), "%s",
            Editor_HostMapEdReadOnlyReason(&editor->host));
        TORIRS_LOG("editor: %s is read-only: %s\n", label,
            editor->read_only_reason[0] ? editor->read_only_reason : "another server holds its tree");
    }

    /* The named areas and square collections (editor_areas.h): one small
     * document every window of every Client mirrors from the start, so the
     * world overlay and the Areas panel never wait on an open. A server that
     * predates the kind refuses it; the session runs without areas. */
    /* All three are asked without waiting (Editor_OpenDocAsync): the window
     * opens while they are on their way, and what reads them finds them once
     * they land. */
    if( Editor_OpenDocAsync(editor, EDITOR_DOC_AREAS, EDITOR_AREAS_DOC_KEY) < 0 )
        TORIRS_LOG("editor: %s serves no areas document; named areas are off\n", label);
    /* The catalog palettes (editor_palette.h), mirrored the same way so the
     * Catalog palette panel of every window shows the same strips. */
    if( Editor_OpenDocAsync(editor, EDITOR_DOC_PALETTES, EDITOR_PALETTES_DOC_KEY) < 0 )
        TORIRS_LOG("editor: %s serves no palettes document; catalog palettes are off\n", label);
    /* The scenes (editor_scenes.h): the Scenes panel, Ctrl+Shift+K and the
     * command palette read them in every window of the Client. */
    if( Editor_OpenDocAsync(editor, EDITOR_DOC_SCENES, EDITOR_SCENES_DOC_KEY) < 0 )
        TORIRS_LOG("editor: %s serves no scenes document; scenes are off\n", label);

    return 1;
}

int
Editor_Open(
    struct Editor* editor,
    const char* content_dir,
    const char* repo_root,
    const struct RSCache* profile)
{
    struct EditorHost host;

    assert(editor);
    assert(content_dir);
    assert(profile);

    if( !Editor_HostOpenMapEdEmbed(&host, content_dir, repo_root) )
        return 0;
    return Editor_OpenHost(editor, &host, content_dir, profile);
}

void
Editor_Close(struct Editor* editor)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !editor )
        return;

    if( editor->host_open )
    {
        Editor_HostClose(&editor->host);
        editor->host_open = 0;
    }
    Editor_DocFree(&editor->doc);
    Editor_HistoryFree(&editor->history);
    ToriMem_Free(ToriMem_Editor(), editor->intents);
    editor->intents = NULL;
    editor->intent_count = 0;
    ToriMem_Free(ToriMem_Editor(), editor->save_expect);
    ToriMem_Free(ToriMem_Editor(), editor->save_seen);
    editor->save_expect = NULL;
    editor->save_seen = NULL;
}

/**
 * Derive a square and hand both halves to the provider.
 *
 * The provider takes ownership of what it is given, and replacing an entry
 * leaks the old one, so a re-seed of a square already resident has to reuse
 * the record in place rather than adding a second.
 */
static int
seed_provider(
    struct Editor* editor,
    struct CacheProvider* provider,
    const struct Editor_Square* square)
{
    int map_id = CacheProvider_MapId(square->map_x, square->map_z);
    struct ToriRS_MapTerrain* terrain;
    struct ToriRS_MapLocs* locs;

    assert(editor);
    assert(provider);
    assert(square);

    terrain = CacheProvider_MapTerrainGet(provider, map_id);
    if( !terrain )
    {
        terrain = ToriMem_Alloc(ToriMem_Assets(), sizeof(*terrain));
        assert(terrain);
        memset(terrain, 0, sizeof(*terrain));
        CacheProvider_MapTerrainAdd(provider, map_id, terrain);
    }
    if( !Editor_SquareDeriveTerrain(square, editor->doc.profile, terrain) )
    {
        TORIRS_ERR("editor: cannot derive terrain for %d,%d\n",
            square->map_x,
            square->map_z);
        return 0;
    }

    locs = CacheProvider_MapSceneryGet(provider, map_id);
    if( !locs )
    {
        locs = ToriMem_Alloc(ToriMem_Assets(), sizeof(*locs));
        assert(locs);
        memset(locs, 0, sizeof(*locs));
        CacheProvider_MapSceneryAdd(provider, map_id, locs);
    }
    ToriMem_Free(ToriMem_Assets(), locs->locs);
    locs->locs = NULL;
    Editor_SquareDeriveLocs(square, locs);

    return 1;
}

/**
 * Fill the mirror's copy of a document from the authority's DOC_OPEN answer.
 * Re-filling a loaded document replaces it — that is the resync path.
 */
static int
mirror_fill(
    struct Editor* editor,
    const struct EditorHost_DocText* text)
{
    struct Editor_DocHandle handle;

    assert(editor);
    assert(text);

    if( !Editor_DocOpen(&editor->doc, text->kind, text->key, &handle) )
    {
        TORIRS_ERR("editor: no room to mirror %s\n", text->key);
        return 0;
    }

    if( handle.square )
    {
        struct Editor_Square* square = handle.square;
        struct Editor_ParseResult result;

        if( text->part_count != 2 )
            return 0;
        result = Editor_Jm2Parse(square, text->parts[0].data, text->parts[0].size);
        if( result.status != EDITOR_PARSE_OK )
        {
            TORIRS_ERR("editor: %s.jm2 line %d: parse error %d\n",
                text->key,
                result.line,
                (int)result.status);
            return 0;
        }
        /* A square with no scenery ships no `.jl2`; zero locs is the right
         * answer, not a parse failure. */
        square->loc_count = 0;
        if( text->parts[1].data && text->parts[1].size > 0 )
        {
            result = Editor_Jl2Parse(square, text->parts[1].data, text->parts[1].size);
            if( result.status != EDITOR_PARSE_OK )
            {
                TORIRS_ERR("editor: %s.jl2 line %d: parse error %d\n",
                    text->key,
                    result.line,
                    (int)result.status);
                return 0;
            }
        }
        Editor_DocSquareSetStorage(&editor->doc, square, text->storage);
        square->dirty_map = (text->dirty & 1) != 0;
        square->dirty_loc = (text->dirty & 2) != 0;
        square->loaded = 1;
        /* Its unsaved state is the open's now, not the unheld list's. */
        (void)Editor_DocForgetUnheld(&editor->doc, text->kind, text->key);
        return 1;
    }

    if( text->part_count != 1 )
        return 0;
    if( handle.spawn )
    {
        struct Editor_SpawnParseResult result = Editor_SpawnParse(
            &handle.spawn->file, text->parts[0].data, text->parts[0].size);
        if( !result.ok )
        {
            TORIRS_ERR("editor: spawn %s line %d does not parse\n", text->key, result.line);
            return 0;
        }
        handle.spawn->loaded = 1;
        handle.spawn->dirty = (text->dirty & 1) != 0;
        (void)Editor_DocForgetUnheld(&editor->doc, text->kind, text->key);
        return 1;
    }
    Editor_TextDocSet(handle.text, text->parts[0].data, text->parts[0].size);
    handle.text->dirty = (text->dirty & 1) != 0;
    (void)Editor_DocForgetUnheld(&editor->doc, text->kind, text->key);
    return 1;
}

static int
doc_loaded(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

int
Editor_OpenDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    int ok;

    assert(editor);
    assert(key);

    /* Open on the AUTHORITY, mirror what it answers — the document's current
     * text, another client's unsaved edits included, plus the dirty flags so
     * this mirror agrees about what is unsaved. Begun as Editor_OpenDocAsync
     * does (so its answer lands where it falls among the facts); this caller
     * needs the document now, so it waits for that one answer -- a wait the
     * shim reports past TORIRS_MAPED_BLOCK_WARN_MS. Callers that can ask again
     * next frame use Editor_OpenDocAsync. */
    ok = Editor_OpenDocAsync(editor, kind, key);
    if( ok == 0 )
    {
        uint32_t ticket = 0;
        for( int i = 0; i < editor->open_count && !ticket; i++ )
            if( editor->opens[i].kind == kind && strcmp(editor->opens[i].key, key) == 0 )
                ticket = editor->opens[i].ticket;
        assert(ticket);
        /* Named, so a wait the block-warning reports can be traced. */
        TORIRS_LOG("editor: waiting for %s (a caller that needs it now)\n", key);
        (void)Editor_HostMapEdWait(&editor->host, ticket);
        Editor_PumpFacts(editor);
        ok = doc_loaded(editor, kind, key) ? 1 : -1;
    }
    if( ok < 0 )
    {
        /* Asked again at once: a caller that must have it is not held off by
         * an earlier failure's back-off. */
        for( int i = 0; i < editor->open_count; i++ )
            if( editor->opens[i].ticket == 0 && editor->opens[i].kind == kind && strcmp(editor->opens[i].key, key) == 0 )
                editor->opens[i] = editor->opens[--editor->open_count];
    }
    return ok > 0;
}

void
Editor_CloseDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    assert(editor);
    assert(key);
    /* Not waited for: nothing the window does next depends on the server
     * having let it go. */
    (void)Editor_HostMapEdDocCloseSend(&editor->host, kind, key);
}

static int
intent_behind(struct Editor* editor);
static struct Editor_Intent*
intent_push(
    struct Editor* editor,
    enum Editor_IntentKind kind,
    uint32_t ticket);
static void
intent_advance(struct Editor* editor);
static int
intent_issued(
    struct Editor* editor,
    uint32_t ticket);

int
Editor_SaveDoc(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    uint32_t ticket;

    assert(editor);
    assert(key);

    /* Not waited for: queued behind the edits issued before it (which it
     * then covers), answered when the server has written; a failure is said
     * through the edit report. A server in this process has answered by the
     * time this returns, so there the count is exact. */
    if( intent_behind(editor) )
        return -1;
    ticket = Editor_HostMapEdSaveBegin(&editor->host, kind, key);
    if( ticket == 0 )
        return -1;
    Editor_HostMapEdRequestNotify(&editor->host, ticket);
    intent_push(editor, EDITOR_INTENT_SAVE, ticket);
    intent_advance(editor);
    if( intent_issued(editor, ticket) )
        return editor->watch_status == EDITOR_HOST_OK ? (int)editor->watch_extra : -1;
    return 1;
}

static int
intent_behind(struct Editor* editor);
static void
intent_mark(
    struct Editor* editor,
    enum Editor_IntentKind kind,
    const char* text);

/** Queue one create or copy (`ticket` already sent): its marks, its intent
 *  and its continuation. */
static enum EditorHost_Status
after_queue(
    struct Editor* editor,
    uint32_t ticket,
    int in_stroke,
    enum Editor_DocKind kind,
    const char* key,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size)
{
    struct Editor_Intent* intent;
    struct Editor_After* after;

    if( ticket == 0 )
    {
        if( !in_stroke )
            intent_mark(editor, EDITOR_INTENT_MARK_BREAK, NULL);
        return EDITOR_HOST_IO_ERROR;
    }
    Editor_HostMapEdRequestNotify(&editor->host, ticket);
    intent = intent_push(editor, EDITOR_INTENT_CREATE, ticket);
    intent->in_stroke = (unsigned char)in_stroke;
    after = &editor->afters[editor->after_count++];
    memset(after, 0, sizeof(*after));
    after->ticket = ticket;
    after->id = -1;
    after->kind = kind;
    snprintf(after->key, sizeof(after->key), "%s", key);
    after->done = done;
    if( ctx_size > 0 )
        memcpy(after->ctx, ctx, (size_t)ctx_size);
    intent_advance(editor);
    /* Its own row ends with it: the next edit is a row of its own. */
    if( !in_stroke )
        intent_mark(editor, EDITOR_INTENT_MARK_BREAK, NULL);
    /* A server in this process answers inside this pump (and the document
     * opens in it too): `done` has run when this returns. */
    (void)intent_issued(editor, ticket);
    return EDITOR_HOST_OK;
}

static int
after_room(
    struct Editor* editor,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size)
{
    assert(done);
    assert(ctx || ctx_size == 0);
    assert(ctx_size >= 0);
    assert(ctx_size <= EDITOR_AFTER_CTX_MAX);
    (void)done;
    (void)ctx;
    (void)ctx_size;
    if( intent_behind(editor) )
        return 0;
    if( editor->after_count == EDITOR_AFTERS_MAX )
    {
        TORIRS_REPORT("editor: %d creates and copies are still on their way; this one was not sent\n",
            editor->after_count);
        return 0;
    }
    return 1;
}

enum EditorHost_Status
Editor_CreateSquareBegin(
    struct Editor* editor,
    const struct EditorHost_DocCreate* request,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size)
{
    char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];

    assert(editor);
    assert(request);
    /* Joining a stroke is asked only of a server that can, inside one. */
    assert(!request->join_stroke || (editor->capabilities & TORIRSMAPED_CAP_DOC_CREATE_STROKE));
    assert(!request->join_stroke || editor->history_stroke);
    if( !after_room(editor, done, ctx, ctx_size) )
        return EDITOR_HOST_IO_ERROR;
    if( request->storage[0] && strcmp(request->storage, "maps") != 0 )
        snprintf(key, sizeof(key), "%s/%s", request->storage, request->key);
    else
        snprintf(key, sizeof(key), "%s", request->key);
    if( !request->join_stroke )
    {
        char label[EDITOR_HISTORY_LABEL_MAX];
        if( request->template_kind == EDITOR_DOC_TEMPLATE_COPY )
            snprintf(label, sizeof(label), "New square %.24s (copy of %.40s)", request->key, request->source_key);
        else
            snprintf(label, sizeof(label), "New square %.24s (%s)", request->key,
                request->template_kind == EDITOR_DOC_TEMPLATE_FLAT ? "flat" : "empty");
        intent_mark(editor, EDITOR_INTENT_MARK_BREAK, label);
    }
    /* The fill's FACT_CMDs come before the answer; this mirror does not hold
     * the square yet, so they apply to nothing -- the open after the answer
     * receives the filled text in one answer. */
    return after_queue(editor, Editor_HostMapEdDocCreateBegin(&editor->host, request), request->join_stroke,
        EDITOR_DOC_SQUARE, key, done, ctx, ctx_size);
}

enum EditorHost_Status
Editor_CopyRecordBegin(
    struct Editor* editor,
    const char* type,
    const char* name,
    const char* new_name,
    Editor_AfterFn done,
    const void* ctx,
    int ctx_size)
{
    char key[EDITOR_DOC_KEY_MAX];
    char new_key[EDITOR_DOC_KEY_MAX];
    char label[EDITOR_HISTORY_LABEL_MAX];
    int written;

    assert(editor);
    assert(type);
    assert(name);
    assert(new_name);
    written = snprintf(key, sizeof(key), "%s:%s", type, name);
    if( written <= 0 || (size_t)written >= sizeof(key) )
        return EDITOR_HOST_REFUSED;
    written = snprintf(new_key, sizeof(new_key), "%s:%s", type, new_name);
    if( written <= 0 || (size_t)written >= sizeof(new_key) )
        return EDITOR_HOST_REFUSED;
    if( !after_room(editor, done, ctx, ctx_size) )
        return EDITOR_HOST_IO_ERROR;
    snprintf(label, sizeof(label), "Copy %.40s to %.40s", key, new_name);
    intent_mark(editor, EDITOR_INTENT_MARK_BREAK, label);
    /* The copy's FACT_CMDs come before the answer: the name table this
     * mirror holds takes them; the new record this mirror does not hold yet
     * arrives whole when it opens. */
    return after_queue(editor, Editor_HostMapEdSaveAsBegin(&editor->host, EDITOR_DOC_CFG, key, new_key), 0,
        EDITOR_DOC_CFG, new_key, done, ctx, ctx_size);
}

/** The answer to a create or copy (from the answer hook, in stream order):
 *  noted for afters_settle, which opens its document outside the drain. */
static void
after_on_answer(
    struct Editor* editor,
    uint32_t ticket,
    enum EditorHost_Status status,
    uint32_t extra)
{
    for( int i = 0; i < editor->after_count; i++ )
        if( editor->afters[i].ticket == ticket )
        {
            editor->afters[i].ticket = 0;
            editor->afters[i].answered = 1;
            editor->afters[i].status = status;
            if( status == EDITOR_HOST_OK && editor->afters[i].kind == EDITOR_DOC_CFG )
                editor->afters[i].id = (int)extra;
            return;
        }
    assert(!"a create's answer with no continuation");
}

/** Run the continuations whose answer is in and whose document is open, in
 *  the order they were issued (a later one waits for an earlier one). */
static void
afters_settle(struct Editor* editor)
{
    if( editor->afters_running )
        return;
    editor->afters_running = 1;
    while( editor->after_count > 0 )
    {
        struct Editor_After after = editor->afters[0];
        if( !after.answered )
            break;
        if( after.status == EDITOR_HOST_OK )
        {
            int const opened = Editor_OpenDocAsync(editor, after.kind, after.key);
            if( opened == 0 )
                break;
            if( opened < 0 )
                after.status = EDITOR_HOST_IO_ERROR;
        }
        memmove(&editor->afters[0], &editor->afters[1], sizeof(editor->afters[0]) * (size_t)(editor->after_count - 1));
        editor->after_count--;
        after.done(after.ctx, editor, after.status, after.status == EDITOR_HOST_OK ? after.id : -1);
    }
    editor->afters_running = 0;
}

/** The synchronous wrappers' continuation: what came back. */
struct after_capture
{
    int done;
    enum EditorHost_Status status;
    int id;
};

static void
after_capture_done(
    void* ctx,
    struct Editor* editor,
    enum EditorHost_Status status,
    int id)
{
    struct after_capture* capture;
    (void)editor;
    memcpy(&capture, ctx, sizeof(capture));
    capture->done = 1;
    capture->status = status;
    capture->id = id;
}

/** Wait for a queued create or copy (the synchronous wrappers: tests, an
 *  in-process server, which has answered already). */
static enum EditorHost_Status
after_wait(
    struct Editor* editor,
    struct after_capture* capture)
{
    for( int round = 0; !capture->done && round < 1000; round++ )
    {
        uint32_t ticket = 0;
        for( int i = 0; i < editor->after_count && !ticket; i++ )
            ticket = editor->afters[i].ticket;
        for( int i = 0; i < editor->open_count && !ticket; i++ )
            ticket = editor->opens[i].ticket;
        if( ticket && !Editor_HostMapEdWait(&editor->host, ticket) )
            break;
        Editor_PumpFacts(editor);
    }
    return capture->done ? capture->status : EDITOR_HOST_IO_ERROR;
}

enum EditorHost_Status
Editor_CreateSquare(
    struct Editor* editor,
    const struct EditorHost_DocCreate* request)
{
    struct after_capture capture = { 0, EDITOR_HOST_IO_ERROR, -1 };
    struct after_capture* at = &capture;
    enum EditorHost_Status status;

    status = Editor_CreateSquareBegin(editor, request, after_capture_done, &at, (int)sizeof(at));
    if( status != EDITOR_HOST_OK )
        return status;
    return after_wait(editor, &capture);
}

enum EditorHost_Status
Editor_CopyRecord(
    struct Editor* editor,
    const char* type,
    const char* name,
    const char* new_name,
    int* out_id)
{
    struct after_capture capture = { 0, EDITOR_HOST_IO_ERROR, -1 };
    struct after_capture* at = &capture;
    enum EditorHost_Status status;

    if( out_id )
        *out_id = -1;
    status = Editor_CopyRecordBegin(editor, type, name, new_name, after_capture_done, &at, (int)sizeof(at));
    if( status != EDITOR_HOST_OK )
        return status;
    status = after_wait(editor, &capture);
    if( out_id && status == EDITOR_HOST_OK )
        *out_id = capture.id;
    return status;
}

const char*
Editor_BusyWith(const struct Editor* editor)
{
    int done = 0;
    int total = 0;

    assert(editor);
    if( editor->intents_waiting > 0 )
        return "edits the editor server has not answered yet";
    if( editor->after_count > 0 )
        return "a new square or a copy is on its way";
    if( Editor_OpensProgress(editor, &done, &total) )
        return "documents are still loading";
    if( editor->save_ticket )
        return "a save is in flight";
    if( editor->squares_deferred )
        return "the scene loads its squares again from their text";
    /* What the counts above do not see: a lookup, a links or file request,
     * an answer its caller has not taken, facts read and not yet applied. */
    if( Editor_HostIsMapEd(&editor->host) )
        return Editor_HostMapEdLinkBusy(&editor->host);
    return NULL;
}

int
Editor_LoadSquare(
    struct Editor* editor,
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    struct Editor_Square* square;
    char key[EDITOR_DOC_KEY_MAX];

    assert(editor);
    assert(provider);

    square = Editor_DocFindSquare(&editor->doc, map_x, map_z);
    if( square && square->loaded )
        return 1;
    if( !square && editor->doc.square_count == EDITOR_DOC_MAX_SQUARES )
    {
        TORIRS_ERR("editor: no room for another square\n");
        return 0;
    }

    Editor_SquareKey(key, map_x, map_z);
    {
        int const opened = Editor_OpenDocAsync(editor, EDITOR_DOC_SQUARE, key);
        if( opened == 0 )
        {
            /* On its way: the load goes on with the cache's square there,
             * and the scene is loaded again once the text is in. */
            editor->squares_deferred = 1;
            return -1;
        }
        if( opened < 0 )
        {
            TORIRS_ERR("editor: cannot read square %d,%d\n", map_x, map_z);
            return 0;
        }
    }
    square = Editor_DocFindSquare(&editor->doc, map_x, map_z);
    assert(square);

    if( !seed_provider(editor, provider, square) )
        return 0;

    /* Says which squares the world is showing from the content tree rather
     * than from the bake — the one fact that distinguishes an editor boot from
     * a normal one, and the first thing to check when an edit does not appear. */
    TORIRS_LOG("editor: seeded m%d_%d from text (%d locs)\n",
        map_x,
        map_z,
        square->loc_count);
    return 1;
}

static void
queue_rebuild(
    struct Editor* editor,
    int map_x,
    int map_z)
{
    assert(editor);

    for( int i = 0; i < editor->rebuild_count; i++ )
    {
        if( editor->rebuild_queue[i * 2] == map_x && editor->rebuild_queue[i * 2 + 1] == map_z )
            return;
    }
    if( editor->rebuild_count >= EDITOR_REBUILD_QUEUE_MAX )
        return;

    editor->rebuild_queue[editor->rebuild_count * 2] = map_x;
    editor->rebuild_queue[editor->rebuild_count * 2 + 1] = map_z;
    editor->rebuild_count++;
}

static void
queue_span(
    struct Editor* editor,
    const struct Editor_Cmd* command)
{
    int coords[EDITOR_REBUILD_QUEUE_MAX * 2];
    int count;

    assert(editor);
    assert(command);

    count = Editor_CmdRebuildSpan(command, coords, EDITOR_REBUILD_QUEUE_MAX);
    if( count > EDITOR_REBUILD_QUEUE_MAX )
        count = EDITOR_REBUILD_QUEUE_MAX;
    for( int i = 0; i < count; i++ )
        queue_rebuild(editor, coords[i * 2], coords[i * 2 + 1]);
}

/* ---- the fact sink: where the mirror actually mutates -------------------- */

static int
doc_loaded(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key);

/** The key the mirror holds a document by: a square's last part
 *  ("maps/torirs/m16_101" is m16_101). */
static const char*
doc_key_canonical(
    enum Editor_DocKind kind,
    const char* key)
{
    if( kind == EDITOR_DOC_SQUARE && strrchr(key, '/') )
        return strrchr(key, '/') + 1;
    return key;
}

/** A FACT_SAVED row while Save all runs: what it wrote (save_check). */
static void
save_seen_add(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    if( editor->save_seen_count == editor->save_seen_capacity )
    {
        editor->save_seen_capacity = editor->save_seen_capacity ? editor->save_seen_capacity * 2 : 16;
        editor->save_seen = ToriMem_Realloc(
            ToriMem_Editor(), editor->save_seen, (size_t)editor->save_seen_capacity * sizeof(*editor->save_seen));
        assert(editor->save_seen);
    }
    editor->save_seen[editor->save_seen_count].kind = kind;
    snprintf(editor->save_seen[editor->save_seen_count].key, sizeof(editor->save_seen[0].key), "%s", key);
    editor->save_seen_count++;
}

static int
doc_ref_listed(
    const struct Editor_DocRef* list,
    int count,
    enum Editor_DocKind kind,
    const char* key)
{
    for( int i = 0; i < count; i++ )
        if( list[i].kind == kind && strcmp(list[i].key, key) == 0 )
            return 1;
    return 0;
}

/** After Save all: what the server wrote is exactly what this window listed
 *  as unsaved when it sent the save ("what the window says is unsaved is what
 *  Save writes"). Anything else is an error line naming the document. */
static void
save_check(struct Editor* editor)
{
    for( int i = 0; i < editor->save_seen_count; i++ )
        if( !doc_ref_listed(editor->save_expect, editor->save_expect_count, editor->save_seen[i].kind,
                editor->save_seen[i].key) )
            TORIRS_ERR("editor: Save all wrote %s (kind %d), which the window did not list as unsaved\n",
                editor->save_seen[i].key, (int)editor->save_seen[i].kind);
    for( int i = 0; i < editor->save_expect_count; i++ )
        if( !doc_ref_listed(editor->save_seen, editor->save_seen_count, editor->save_expect[i].kind,
                editor->save_expect[i].key) )
            TORIRS_ERR("editor: Save all did not write %s (kind %d), which the window listed as unsaved\n",
                editor->save_expect[i].key, (int)editor->save_expect[i].kind);
    editor->save_expect_count = 0;
    editor->save_seen_count = 0;
}

static int
history_debug(void);
static void
history_debug_line(
    const struct Editor* editor,
    const char* what,
    const char* detail);

static void
mirror_on_cmd(
    void* user_data,
    uint32_t seq,
    int direction,
    const struct Editor_Cmd* command)
{
    struct Editor* editor = user_data;

    /*
     * The authority stamps every document fact with a monotonic seq, and a
     * mirror that skips one has silently diverged from the world everyone
     * else is editing. It cannot repair itself — the missing command is gone
     * — so it says so loudly rather than drawing a document nobody agrees
     * with; re-opening the affected squares re-syncs from the authority.
     *
     * Broadcasts share the counter with state facts, so a gap here is normal
     * whenever this Client also moved its selection. Only a BACKWARDS or
     * repeated seq is a true fault.
     */
    if( editor->last_cmd_seq != 0 && seq <= editor->last_cmd_seq )
        TORIRS_LOG("editor: maped command seq went backwards (%u after %u) — this mirror "
            "may have diverged; re-open the square to re-sync\n",
            seq,
            editor->last_cmd_seq);
    editor->last_cmd_seq = seq;
    if( history_debug() )
    {
        char detail[EDITOR_DOC_KEY_MAX + 64];
        snprintf(detail, sizeof(detail), "seq %u %s %s hash %08x", seq,
            direction == EDITOR_CMD_INVERSE ? "inverse" : "forward", command->doc_key,
            (unsigned)Editor_CmdHash(command));
        history_debug_line(editor, "fact", detail);
    }

    /* A command against a square this mirror never opened applies to
     * nothing, and that is correct: this client is not showing it, and the
     * authority's copy is what a save writes. That copy is unsaved now, and
     * Save all writes it: it is counted (Editor_DocNoteUnheld) -- Copy to new
     * said +2 unsaved and wrote 3 files, its server half among them. */
    if( !doc_loaded(editor, command->doc_kind, command->doc_key) )
        Editor_DocNoteUnheld(&editor->doc, command->doc_kind, doc_key_canonical(command->doc_kind, command->doc_key));
    Editor_CmdApply(
        &editor->doc,
        command,
        direction == EDITOR_CMD_INVERSE ? EDITOR_CMD_INVERSE : EDITOR_CMD_FORWARD);
    queue_span(editor, command);
    Editor_HistoryOnFact(
        &editor->history, direction == EDITOR_CMD_INVERSE ? EDITOR_CMD_INVERSE : EDITOR_CMD_FORWARD,
        command);
}

static void
mirror_on_saved(
    void* user_data,
    int count,
    const struct Editor_DocRef* rows)
{
    struct Editor* editor = user_data;

    if( count > 0 )
        editor->saved_serial++;
    for( int i = 0; i < count; i++ )
    {
        struct Editor_DocHandle handle;
        const char* key = doc_key_canonical(rows[i].kind, rows[i].key);
        if( Editor_DocFind(&editor->doc, rows[i].kind, key, &handle) )
            Editor_DocHandleClearDirty(&handle);
        (void)Editor_DocForgetUnheld(&editor->doc, rows[i].kind, key);
        if( editor->save_ticket )
            save_seen_add(editor, rows[i].kind, key);
    }
}

/** A FACT_CMD this build cannot read: re-open the document it named, if
 *  this mirror holds it, so the next frame shows the authority's text. */
static void
mirror_on_resync(
    void* user_data,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor* editor = user_data;
    struct Editor_DocHandle handle;

    if( !Editor_DocFind(&editor->doc, kind, key, &handle) )
        return;
    TORIRS_LOG("editor: a newer peer edited %s in a way this build cannot apply — "
               "re-opening it\n",
        key);
    if( Editor_OpenDoc(editor, kind, key) && handle.square )
        queue_rebuild(editor, handle.square->map_x, handle.square->map_z);
}

/* TORIRS_MAPED_STATE_DEBUG=1: one line per shared-state fact this session
 * hears and per state it sets -- the Client, which key and
 * its first values -- so a relay between windows can be watched in each
 * process's log. */
static int
state_debug(void)
{
    static int known;
    static int on;
    if( !known )
    {
        char const* value = ToriTelemetry_DebugEnv("TORIRS_MAPED_STATE_DEBUG");
        on = value && value[0] && value[0] != '0';
        known = 1;
    }
    return on;
}

/* TORIRS_MAPED_HISTORY_DEBUG=1: one line per intent bracket, mark and echo
 * the derived History sees, so a row cut in the wrong place can be read back
 * from the log of the run that cut it. */
static int
history_debug(void)
{
    static int known;
    static int on;
    if( !known )
    {
        char const* value = ToriTelemetry_DebugEnv("TORIRS_MAPED_HISTORY_DEBUG");
        on = value && value[0] && value[0] != '0';
        known = 1;
    }
    return on;
}

static void
history_debug_line(
    const struct Editor* editor,
    const char* what,
    const char* detail)
{
    const struct Editor_History* h = &editor->history;
    TORIRS_REPORT("maped history: %s%s%s | groups %d applied %d open %d own %d replay %d/%d local %d intents %d\n",
        what, detail ? " " : "", detail ? detail : "", h->count, h->applied, h->open, h->own_edit, h->replay,
        h->replay_left, h->local_replay, editor->intent_count);
}

static void
state_debug_line(
    const struct Editor* editor,
    const char* verb,
    uint32_t key,
    const int32_t* values,
    int count)
{
    TORIRS_REPORT("maped state: Client %u %s key %u [%d]%s%d %d %d\n",
        Editor_HostIsMapEd(&editor->host) ? Editor_HostMapEdClientId(&editor->host) : 0u, verb, key, count,
        count > 0 ? " " : "", count > 0 ? values[0] : 0, count > 1 ? values[1] : 0, count > 2 ? values[2] : 0);
}

static void
mirror_on_state(
    void* user_data,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct Editor* editor = user_data;

    if( state_debug() )
        state_debug_line(editor, "heard", key, values, count);
    if( editor->on_state )
        editor->on_state(editor->on_state_user_data, key, values, count);
}

/** Editor_AbandonStroke's stroke is answered: take back what of it applied
 *  (outside the drain: the Undo is a request of its own). */
static void
abandon_take(struct Editor* editor)
{
    int const applied_before = editor->abandon_applied_before;

    editor->abandon_ready = 0;
    editor->abandon_ticket = 0;
    if( Editor_HistoryAppliedCommands(&editor->history) <= applied_before )
        return;
    if( editor->intents_waiting > 0 )
    {
        TORIRS_LOG("editor: part of a refused step was applied and another edit came after it: Undo takes back that "
                   "edit first, then the step\n");
        return;
    }
    (void)Editor_Undo(editor);
}

int
Editor_PumpFacts(struct Editor* editor)
{
    struct EditorHostMapEdFacts sink;

    assert(editor);

    sink.user_data = editor;
    sink.on_cmd = mirror_on_cmd;
    sink.on_saved = mirror_on_saved;
    sink.on_state = mirror_on_state;
    sink.on_resync = mirror_on_resync;
    /* Once: what the server holds unsaved, for a window that joined after
     * the edits (taken by the answer hook, in stream order). */
    if( !editor->unsaved_asked && Editor_HostIsMapEd(&editor->host) )
    {
        editor->unsaved_asked = 1;
        editor->unsaved_ticket = Editor_HostMapEdUnsavedListBegin(&editor->host);
        if( editor->unsaved_ticket )
            Editor_HostMapEdRequestNotify(&editor->host, editor->unsaved_ticket);
    }
    if( editor->history_intent || editor->intent_count > 0 )
    {
        int const drained = Editor_HostMapEdDrainFacts(&editor->host, &sink);
        if( editor->after_count > 0 )
            afters_settle(editor);
        if( editor->abandon_ready )
            abandon_take(editor);
        return drained;
    }
    if( editor->after_count > 0 )
        afters_settle(editor);
    {
        /* Facts no intent of this session asked for: another window's. Its
         * stroke boundaries are not on the wire, so one pump is one group
         * (inside this session's own stroke they join it, as the
         * authority's single open stroke does). */
        int drained;
        if( !editor->history_stroke )
            Editor_HistoryBreak(&editor->history, NULL);
        drained = Editor_HostMapEdDrainFacts(&editor->host, &sink);
        if( drained > 0 && history_debug() )
            history_debug_line(editor, "unbracketed pump", NULL);
        Editor_HistoryBatchEnd(&editor->history);
        if( !editor->history_stroke )
            Editor_HistoryBreak(&editor->history, NULL);
        return drained;
    }
}

/* ---- intents -------------------------------------------------------------
 *
 * The edit queue. Every edit, Undo and Redo is sent at once and returns; its
 * answer comes back whenever the server gets to it. The server answers one
 * connection's requests in the order it read them, so the ORDERING RULE is
 * the wire's: edits apply in the order they were issued, an Undo issued
 * behind pending edits undoes after them, and a view of the result (the
 * echoes, then the answer) arrives with the answer, on whatever frame that
 * is. There is no optimistic local echo: the mirror only ever shows what the
 * authority applied.
 *
 * What the queue is for is the History panel's rows, which are derived from
 * the echo stream: each echo must land inside the right intent's bracket
 * (own edit, this window's Undo or Redo) and a row boundary or name between
 * the right two echoes. So the history calls an intent made at issue time
 * (Break, Verb) are queued as MARKS behind whatever is pending, and an
 * intent's bracket opens when it reaches the head and closes at its answer,
 * which the link reports in stream order (Editor_HostMapEdSetAnswerHook).
 */

static double
intent_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static struct Editor_Intent*
intent_at(
    struct Editor* editor,
    int index)
{
    assert(index >= 0);
    assert(index < editor->intent_count);
    return &editor->intents[(editor->intent_first + index) % EDITOR_INTENTS_MAX];
}

static int
intent_room(const struct Editor* editor)
{
    return editor->intent_count < EDITOR_INTENTS_MAX - 1;
}

static struct Editor_Intent*
intent_push(
    struct Editor* editor,
    enum Editor_IntentKind kind,
    uint32_t ticket)
{
    struct Editor_Intent* intent;

    if( !editor->intents )
    {
        editor->intents = ToriMem_Calloc(ToriMem_Editor(), EDITOR_INTENTS_MAX, sizeof(*editor->intents));
        assert(editor->intents);
    }
    /* Callers check intent_room first; a mark past it is a caller bug. */
    assert(editor->intent_count < EDITOR_INTENTS_MAX);
    editor->intent_count++;
    intent = intent_at(editor, editor->intent_count - 1);
    memset(intent, 0, sizeof(*intent));
    intent->kind = (unsigned char)kind;
    intent->ticket = ticket;
    if( ticket != 0 )
    {
        if( editor->intents_waiting == 0 )
            editor->intents_since_ms = intent_now_ms();
        editor->intents_waiting++;
    }
    return intent;
}

/** Apply the marks at the head; open the bracket of the request behind them. */
static void
intent_advance(struct Editor* editor)
{
    while( editor->intent_count > 0 )
    {
        struct Editor_Intent* head = intent_at(editor, 0);

        if( head->ticket == 0 )
        {
            if( history_debug() )
                history_debug_line(editor, head->kind == EDITOR_INTENT_MARK_VERB ? "queued verb" : "queued break",
                    head->text);
            if( head->kind == EDITOR_INTENT_MARK_VERB )
                Editor_HistoryVerb(&editor->history, head->text);
            else
                Editor_HistoryBreak(&editor->history, head->text[0] ? head->text : NULL);
            editor->intent_first = (editor->intent_first + 1) % EDITOR_INTENTS_MAX;
            editor->intent_count--;
            continue;
        }
        if( !editor->intent_open )
        {
            /* The echoes that follow are this intent's. A new edit's echo is
             * never read as a Redo, even when it repeats the command undone
             * last: the authority's push dropped the redo tail. */
            if( head->kind == EDITOR_INTENT_CMD || (head->kind == EDITOR_INTENT_CREATE && head->in_stroke) )
                Editor_HistoryOwnEdit(&editor->history, 1);
            else if( head->kind != EDITOR_INTENT_SAVE && head->kind != EDITOR_INTENT_CREATE )
                Editor_HistoryReplayBegin(&editor->history, head->kind == EDITOR_INTENT_UNDO ? -1 : 1);
            editor->intent_open = 1;
            if( history_debug() )
            {
                char detail[64];
                snprintf(detail, sizeof(detail), "kind %d ticket %u%s", (int)head->kind, (unsigned)head->ticket,
                    head->in_stroke ? " in stroke" : "");
                history_debug_line(editor, "open", detail);
            }
        }
        return;
    }
}

static void
intent_mark(
    struct Editor* editor,
    enum Editor_IntentKind kind,
    const char* text)
{
    struct Editor_Intent* mark;

    if( history_debug() )
        history_debug_line(editor, kind == EDITOR_INTENT_MARK_VERB ? "mark verb" : "mark break", text);
    if( editor->intent_count == 0 )
    {
        /* Nothing pending: the mark is in place now. */
        if( kind == EDITOR_INTENT_MARK_VERB )
            Editor_HistoryVerb(&editor->history, text);
        else
            Editor_HistoryBreak(&editor->history, text);
        return;
    }
    mark = intent_push(editor, kind, 0);
    snprintf(mark->text, sizeof(mark->text), "%s", text ? text : "");
}

static int
mirror_fill(
    struct Editor* editor,
    const struct EditorHost_DocText* text);

/** REQ_UNSAVED_LIST was answered, here where it falls among the facts (an
 *  echo before it was counted already, a save after it forgets what it
 *  wrote): every document the server holds unsaved that this mirror does
 *  not hold is counted as the edits it never saw would have counted it. */
static void
unsaved_take(struct Editor* editor)
{
    struct Editor_DocRef* rows = NULL;
    int count = 0;
    int noted = 0;

    (void)Editor_HostMapEdUnsavedListTake(&editor->host, editor->unsaved_ticket, &rows, &count);
    editor->unsaved_ticket = 0;
    for( int i = 0; i < count; i++ )
    {
        struct Editor_DocHandle handle;
        const char* key = doc_key_canonical(rows[i].kind, rows[i].key);
        /* A document this mirror holds carries the server's flag already. */
        if( Editor_DocFind(&editor->doc, rows[i].kind, key, &handle) && Editor_DocHandleLoaded(&handle) )
            continue;
        Editor_DocNoteUnheld(&editor->doc, rows[i].kind, key);
        noted++;
    }
    if( count > 0 )
        TORIRS_LOG("editor: the editor server holds %d document%s unsaved (%d not open here)\n", count,
            count == 1 ? "" : "s", noted);
    ToriMem_Free(ToriMem_Editor(), rows);
}

/** A DOC_OPEN begun by Editor_OpenDocAsync was answered: fill the mirror here,
 *  where the answer falls among the facts (echoes after it apply to the text
 *  it carries). 1 when `ticket` was one of those. */
static int
open_on_answer(
    struct Editor* editor,
    uint32_t ticket)
{
    for( int i = 0; i < editor->open_count; i++ )
    {
        struct Editor_PendingOpen* open = &editor->opens[i];
        struct EditorHost_DocText text;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;

        if( open->ticket != ticket )
            continue;
        (void)Editor_HostMapEdDocOpenTake(&editor->host, ticket, &status, &text);
        open->ticket = 0;
        if( status == EDITOR_HOST_OK && mirror_fill(editor, &text) )
        {
            /* Done: the slot goes (the last one moves into it). A reader
             * keyed on the document's text reads it again. */
            *open = editor->opens[--editor->open_count];
            editor->reload_serial++;
        }
        else
        {
            TORIRS_ERR("editor: cannot open %s (status %d)\n", open->key, (int)status);
            open->status = status;
            open->failed_ms = intent_now_ms();
        }
        Editor_HostDocTextFree(&text);
        return 1;
    }
    return 0;
}

/** The link's answer hook: a DOC_OPEN begun without waiting, or the head
 *  intent's answer, in stream order (every echo before it was delivered).
 *  Inside the drain: no waiting here. */
static void
intent_on_answer(
    void* ctx,
    uint32_t ticket)
{
    struct Editor* editor = ctx;
    struct Editor_Intent* head;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    uint32_t extra = 0;
    enum Editor_IntentKind kind;

    assert(editor);
    if( open_on_answer(editor, ticket) )
        return;
    if( ticket == editor->unsaved_ticket )
    {
        unsaved_take(editor);
        return;
    }
    /* Only this queue begins notify requests, and the server answers them in
     * the order they were sent: the answer is the head's. */
    assert(editor->intent_count > 0);
    head = intent_at(editor, 0);
    assert(head->ticket == ticket);
    assert(editor->intent_open);
    kind = (enum Editor_IntentKind)head->kind;
    if( ticket == editor->abandon_ticket )
        editor->abandon_ready = 1;
    (void)Editor_HostMapEdStatusTake(&editor->host, ticket, &status, &extra);
    if( history_debug() )
    {
        char detail[64];
        snprintf(detail, sizeof(detail), "kind %d ticket %u status %d extra %u", (int)kind, (unsigned)ticket,
            (int)status, (unsigned)extra);
        history_debug_line(editor, "answer", detail);
    }
    if( kind == EDITOR_INTENT_CMD || (kind == EDITOR_INTENT_CREATE && head->in_stroke) )
        Editor_HistoryOwnEdit(&editor->history, 0);
    else if( kind != EDITOR_INTENT_SAVE && kind != EDITOR_INTENT_CREATE )
        Editor_HistoryReplayEnd(&editor->history, status == EDITOR_HOST_OK ? (int)extra : 0);
    editor->intent_open = 0;
    editor->intent_first = (editor->intent_first + 1) % EDITOR_INTENTS_MAX;
    editor->intent_count--;
    editor->intents_waiting--;
    editor->intents_since_ms = editor->intents_waiting > 0 ? intent_now_ms() : 0.0;

    if( kind == EDITOR_INTENT_CREATE )
        /* Its continuation says how it went. */
        after_on_answer(editor, ticket, status, extra);
    else if( ticket == editor->watch_ticket )
    {
        editor->watch_done = 1;
        editor->watch_status = status;
        editor->watch_extra = extra;
    }
    else if( editor->edit_report )
        editor->edit_report(editor->edit_report_ctx, kind, status, (int)extra);
    else if( kind == EDITOR_INTENT_CMD && status != EDITOR_HOST_OK )
        TORIRS_LOG("editor: the editor server refused %u edit(s) (status %d)\n", extra ? extra : 1u, (int)status);
    intent_advance(editor);
}

/** The editor server is too far behind to queue another request: say so
 *  rather than wait for it. */
static int
intent_behind(struct Editor* editor)
{
    if( intent_room(editor) && Editor_HostMapEdRequestsInFlight(&editor->host) < 200 )
        return 0;
    TORIRS_REPORT("editor: the editor server has not answered %d requests; this edit was not sent\n",
        editor->intents_waiting);
    return 1;
}

/** Send, pump once, and say whether the call's own intent was answered in
 *  it (an embedded server answers inside the pump). */
static int
intent_issued(
    struct Editor* editor,
    uint32_t ticket)
{
    editor->watch_ticket = ticket;
    editor->watch_done = 0;
    Editor_PumpFacts(editor);
    editor->watch_ticket = 0;
    return editor->watch_done;
}

int
Editor_Apply(
    struct Editor* editor,
    const struct Editor_Cmd* command)
{
    struct Editor_Intent* tail;
    uint32_t ticket;
    int join;

    assert(editor);
    assert(command);

    if( intent_behind(editor) )
        return 0;
    /* Outside a stroke every command is its own undo step on the authority,
     * and so its own row here. */
    if( !editor->history_stroke )
        intent_mark(editor, EDITOR_INTENT_MARK_BREAK, NULL);
    /* Inside a stroke, a command right behind the stroke's last one joins its
     * run: one request record for a whole fill. */
    tail = editor->intent_count > 0 ? intent_at(editor, editor->intent_count - 1) : NULL;
    join = editor->history_stroke && tail && tail->kind == EDITOR_INTENT_CMD && tail->in_stroke;
    ticket = Editor_HostMapEdCmdBegin(&editor->host, command, join);
    if( ticket == 0 )
        return 0;
    if( !(join && tail->ticket == ticket) )
    {
        struct Editor_Intent* intent = intent_push(editor, EDITOR_INTENT_CMD, ticket);
        intent->in_stroke = (unsigned char)editor->history_stroke;
        intent_advance(editor);
    }
    if( intent_issued(editor, ticket) )
        return editor->watch_status == EDITOR_HOST_OK;
    return 1;
}

static int
history_intent(
    struct Editor* editor,
    int redo)
{
    uint32_t ticket;

    if( intent_behind(editor) )
        return 0;
    /* Facts from elsewhere that are already here are a batch of their own,
     * not part of this undo. */
    Editor_PumpFacts(editor);
    ticket = Editor_HostMapEdHistoryBegin(&editor->host, redo);
    if( ticket == 0 )
        return 0;
    intent_push(editor, redo ? EDITOR_INTENT_REDO : EDITOR_INTENT_UNDO, ticket);
    intent_advance(editor);
    if( intent_issued(editor, ticket) )
        return editor->watch_status == EDITOR_HOST_OK ? (int)editor->watch_extra : 0;
    return -1;
}

int
Editor_Undo(struct Editor* editor)
{
    assert(editor);
    return history_intent(editor, 0);
}

int
Editor_Redo(struct Editor* editor)
{
    assert(editor);
    return history_intent(editor, 1);
}

static int
doc_loaded(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_DocHandle handle;
    /* The mirror holds a square by its coordinates: a key that carries its
     * storage ("maps/torirs/m16_101") is found by its last part. */
    if( kind == EDITOR_DOC_SQUARE && strrchr(key, '/') )
        key = strrchr(key, '/') + 1;
    return Editor_DocFind(&editor->doc, kind, key, &handle) && Editor_DocHandleLoaded(&handle);
}

int
Editor_OpenDocAsync(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_PendingOpen* open = NULL;
    uint32_t ticket;

    assert(editor);
    assert(key);
    if( doc_loaded(editor, kind, key) )
        return 1;
    for( int i = 0; i < editor->open_count && !open; i++ )
        if( editor->opens[i].kind == kind && strcmp(editor->opens[i].key, key) == 0 )
            open = &editor->opens[i];
    if( open && open->ticket != 0 )
        return 0;
    if( open && intent_now_ms() - open->failed_ms < EDITOR_OPEN_RETRY_MS )
        return -1;
    if( Editor_OpensPending(editor) == 0 )
        editor->opens_batch = 0;
    if( !open )
    {
        if( editor->open_count == EDITOR_OPENS_MAX || strlen(key) >= sizeof(open->key) )
            return 0; /* busy: asked again on a later frame */
        open = &editor->opens[editor->open_count++];
        memset(open, 0, sizeof(*open));
        open->kind = kind;
        snprintf(open->key, sizeof(open->key), "%s", key);
    }
    ticket = Editor_HostMapEdDocOpenBegin(&editor->host, kind, key);
    if( ticket == 0 )
    {
        open->failed_ms = intent_now_ms();
        open->status = EDITOR_HOST_IO_ERROR;
        return -1;
    }
    Editor_HostMapEdRequestNotify(&editor->host, ticket);
    open->ticket = ticket;
    editor->opens_batch++;
    /* A server in this process answers inside this pump (which may move the
     * slots: look the open up again). */
    Editor_PumpFacts(editor);
    if( doc_loaded(editor, kind, key) )
        return 1;
    for( int i = 0; i < editor->open_count; i++ )
        if( editor->opens[i].kind == kind && strcmp(editor->opens[i].key, key) == 0 )
            return editor->opens[i].ticket != 0 ? 0 : -1;
    return -1;
}

int
Editor_ReloadDocAsync(
    struct Editor* editor,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_DocHandle handle;
    struct Editor_PendingOpen* open;
    uint32_t ticket;

    assert(editor);
    assert(key);
    /* A square is not a text the watcher reads again; a document with
     * unsaved edits here is never replaced from the file. */
    if( kind == EDITOR_DOC_SQUARE || !Editor_DocFind(&editor->doc, kind, key, &handle)
        || !Editor_DocHandleLoaded(&handle) || Editor_DocHandleDirty(&handle) )
        return 0;
    for( int i = 0; i < editor->open_count; i++ )
        if( editor->opens[i].kind == kind && strcmp(editor->opens[i].key, key) == 0 && editor->opens[i].ticket != 0 )
            return 1; /* asked already: its answer carries the new text */
    if( editor->open_count == EDITOR_OPENS_MAX || strlen(key) >= sizeof(editor->opens[0].key) )
        return 0;
    ticket = Editor_HostMapEdDocOpenBegin(&editor->host, kind, key);
    if( ticket == 0 )
        return 0;
    Editor_HostMapEdRequestNotify(&editor->host, ticket);
    open = &editor->opens[editor->open_count++];
    memset(open, 0, sizeof(*open));
    open->kind = kind;
    snprintf(open->key, sizeof(open->key), "%s", key);
    open->ticket = ticket;
    return 1;
}

const char*
Editor_OpensProgress(
    const struct Editor* editor,
    int* out_done,
    int* out_total)
{
    const char* first = NULL;
    int pending = 0;

    assert(editor);
    assert(out_done);
    assert(out_total);
    for( int i = 0; i < editor->open_count; i++ )
        if( editor->opens[i].ticket != 0 )
        {
            if( !first )
                first = editor->opens[i].key;
            pending++;
        }
    *out_total = editor->opens_batch > pending ? editor->opens_batch : pending;
    *out_done = *out_total - pending;
    return first;
}

int
Editor_SquarePending(
    const struct Editor* editor,
    int map_x,
    int map_z)
{
    char name[32];
    size_t name_length;

    assert(editor);
    snprintf(name, sizeof(name), "m%d_%d", map_x, map_z);
    name_length = strlen(name);
    for( int i = 0; i < editor->open_count; i++ )
    {
        const char* key = editor->opens[i].key;
        size_t const length = strlen(key);
        if( editor->opens[i].ticket == 0 || editor->opens[i].kind != EDITOR_DOC_SQUARE || length < name_length )
            continue;
        if( strcmp(key + length - name_length, name) == 0 && (length == name_length || key[length - name_length - 1] == '/') )
            return 1;
    }
    return 0;
}

int
Editor_SquaresPendingList(
    const struct Editor* editor,
    int* out_xz,
    int max)
{
    int n = 0;

    assert(editor);
    assert(out_xz || max == 0);
    for( int i = 0; i < editor->open_count && n < max; i++ )
    {
        /* A key may carry its storage ("maps/torirs/m50_50"): its last part. */
        const char* key = editor->opens[i].key;
        const char* slash = strrchr(key, '/');
        int map_x;
        int map_z;
        if( editor->opens[i].ticket == 0 || editor->opens[i].kind != EDITOR_DOC_SQUARE )
            continue;
        if( sscanf(slash ? slash + 1 : key, "m%d_%d", &map_x, &map_z) != 2 )
            continue;
        out_xz[n * 2] = map_x;
        out_xz[n * 2 + 1] = map_z;
        n++;
    }
    return n;
}

int
Editor_OpensPending(const struct Editor* editor)
{
    int pending = 0;
    assert(editor);
    for( int i = 0; i < editor->open_count; i++ )
        pending += editor->opens[i].ticket != 0;
    return pending;
}

int
Editor_EditsInFlight(const struct Editor* editor)
{
    assert(editor);
    for( int i = 0; i < editor->intent_count; i++ )
    {
        const struct Editor_Intent* intent = &editor->intents[(editor->intent_first + i) % EDITOR_INTENTS_MAX];
        if( intent->kind == EDITOR_INTENT_CMD || intent->kind == EDITOR_INTENT_UNDO
            || intent->kind == EDITOR_INTENT_REDO || intent->kind == EDITOR_INTENT_CREATE )
            return 1;
    }
    return 0;
}

int
Editor_EditsPending(
    const struct Editor* editor,
    int* out_waited_ms)
{
    assert(editor);
    if( out_waited_ms )
        *out_waited_ms =
            editor->intents_waiting > 0 ? (int)(intent_now_ms() - editor->intents_since_ms) : 0;
    return editor->intents_waiting;
}

void
Editor_Settle(struct Editor* editor)
{
    uint32_t newest = 0;

    assert(editor);
    for( int i = editor->intent_count - 1; i >= 0 && newest == 0; i-- )
        newest = intent_at(editor, i)->ticket;
    if( newest == 0 )
        return;
    /* In order: once the newest is answered, every older one is too. The
     * wait keeps the facts and answers it reads for the drain below. */
    (void)Editor_HostMapEdWait(&editor->host, newest);
    Editor_PumpFacts(editor);
}

void
Editor_AbandonStroke(
    struct Editor* editor,
    int applied_before)
{
    uint32_t newest = 0;

    assert(editor);
    for( int i = editor->intent_count - 1; i >= 0 && newest == 0; i-- )
        newest = intent_at(editor, i)->ticket;
    editor->abandon_applied_before = applied_before;
    editor->abandon_ticket = newest;
    editor->abandon_ready = newest == 0;
    /* Everything is answered already (a server in this process). */
    if( editor->abandon_ready )
        abandon_take(editor);
}

void
Editor_SetEditReport(
    struct Editor* editor,
    Editor_EditReportFn report,
    void* ctx)
{
    assert(editor);
    editor->edit_report = report;
    editor->edit_report_ctx = ctx;
}

void
Editor_HistoryLabel(
    struct Editor* editor,
    const char* label)
{
    assert(editor);
    assert(label);
    intent_mark(editor, EDITOR_INTENT_MARK_BREAK, label);
}

void
Editor_StrokeBegin(struct Editor* editor)
{
    assert(editor);
    /* Not awaited: a stroke bracket must never hold the window behind a
     * slow save (the server keeps the order). */
    (void)Editor_HostMapEdStrokeSend(&editor->host, 1);
    editor->history_stroke = 1;
    intent_mark(editor, EDITOR_INTENT_MARK_BREAK, NULL);
}

const struct Editor_History*
Editor_GetHistory(const struct Editor* editor)
{
    assert(editor);
    return &editor->history;
}

void
Editor_HistoryName(
    struct Editor* editor,
    const char* verb)
{
    assert(editor);
    assert(verb);
    intent_mark(editor, EDITOR_INTENT_MARK_VERB, verb);
}

void
Editor_StrokeEnd(struct Editor* editor)
{
    assert(editor);
    (void)Editor_HostMapEdStrokeSend(&editor->host, 0);
    editor->history_stroke = 0;
    intent_mark(editor, EDITOR_INTENT_MARK_BREAK, NULL);
}

int
Editor_StateSet(
    struct Editor* editor,
    uint32_t key,
    const int32_t* values,
    int count)
{
    assert(editor);
    if( state_debug() )
        state_debug_line(editor, "sets", key, values, count);
    return Editor_HostMapEdStateSet(&editor->host, key, values, count);
}

void
Editor_SetStateCallback(
    struct Editor* editor,
    void (*on_state)(void* user_data, uint32_t key, const int32_t* values, int count),
    void* user_data)
{
    assert(editor);
    editor->on_state = on_state;
    editor->on_state_user_data = user_data;
}

int
Editor_DrainRebuilds(
    struct Editor* editor,
    struct CacheProvider* provider,
    int* out_coords,
    int max)
{
    int reported = 0;

    assert(editor);
    assert(provider);
    assert(out_coords || max == 0);

    /* Other clients' edits land here: their FACT_CMDs mutate the mirror and
     * queue their spans, and this frame's rebuild pass shows them. */
    Editor_PumpFacts(editor);

    for( int i = 0; i < editor->rebuild_count; i++ )
    {
        int map_x = editor->rebuild_queue[i * 2];
        int map_z = editor->rebuild_queue[i * 2 + 1];
        struct Editor_Square* square = Editor_DocFindSquare(&editor->doc, map_x, map_z);

        /* A queued neighbour the document never opened is not an error: the
         * edit reaches across the seam, but there is nothing loaded on the
         * other side to remesh. */
        if( !square || !square->loaded )
            continue;

        seed_provider(editor, provider, square);
        if( reported < max )
        {
            out_coords[reported * 2] = map_x;
            out_coords[reported * 2 + 1] = map_z;
        }
        reported++;
    }
    editor->rebuild_count = 0;

    return reported < max ? reported : max;
}

int
Editor_SaveAll(struct Editor* editor)
{
    int saved;

    assert(editor);

    /* The AUTHORITY emits and writes — its document is the one that counts,
     * and every mirror (this one included) clears its dirty flags on the
     * FACT_SAVED broadcast consumed just below. -1 means the server is
     * read-only, exactly as it meant when the lock was this session's. */
    saved = Editor_HostMapEdSaveAll(&editor->host);
    Editor_PumpFacts(editor);
    return saved;
}

int
Editor_SaveAllBegin(struct Editor* editor)
{
    assert(editor);
    if( editor->save_ticket )
        return 1;
    /* What it must write, as listed now (save_check after it). */
    {
        int const count = Editor_DocUnsavedList(&editor->doc, NULL, 0);
        ToriMem_Free(ToriMem_Editor(), editor->save_expect);
        editor->save_expect = count > 0 ? ToriMem_Alloc(ToriMem_Editor(), (size_t)count * sizeof(*editor->save_expect)) : NULL;
        assert(editor->save_expect || count == 0);
        editor->save_expect_count = Editor_DocUnsavedList(&editor->doc, editor->save_expect, count);
        editor->save_seen_count = 0;
    }
    editor->save_ticket = Editor_HostMapEdSaveAllBegin(&editor->host);
    if( !editor->save_ticket )
        return 0;
    /* An embedded server writes inside this pump, so its answer is in when
     * Begin returns; a server in its own process answers on a later frame. */
    (void)Editor_HostMapEdPump(&editor->host);
    return 1;
}

int
Editor_SaveAllTake(
    struct Editor* editor,
    int* out_saved)
{
    enum EditorHost_Status status;
    uint32_t count = 0;

    assert(editor);
    assert(out_saved);
    if( !editor->save_ticket )
        return 0;
    (void)Editor_HostMapEdPump(&editor->host);
    if( !Editor_HostMapEdStatusTake(&editor->host, editor->save_ticket, &status, &count) )
        return 0;
    /* FACT_SAVED came before the answer: applied now, so every caller sees
     * the dirty flags the save cleared (and save_check what it wrote). */
    Editor_PumpFacts(editor);
    editor->save_ticket = 0;
    if( status == EDITOR_HOST_OK )
        save_check(editor);
    editor->save_expect_count = 0;
    editor->save_seen_count = 0;
    *out_saved = status == EDITOR_HOST_OK ? (int)count : -1;
    return 1;
}

int
Editor_SaveAllRunning(const struct Editor* editor)
{
    assert(editor);
    return editor->save_ticket != 0;
}
