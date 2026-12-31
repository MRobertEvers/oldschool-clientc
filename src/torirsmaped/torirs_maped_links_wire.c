#include "mem/torirs_mem.h"
/*
 * The editor links over the wire (torirs_maped_links.h, "over the wire"), and
 * REQ_WORLD: what the server serves.
 *
 * Compiled INTO torirs_maped.c (an #include at its end, like the session's
 * wire half), so every link line that names torirs_maped.c carries it. The
 * lookups themselves are torirs_maped_links.c's, included just before this
 * file: one implementation, run where the content tree is. The client's encoder and decoder are
 * torirs_maped_links_codec.c, field for field what this writes.
 */

/* ---- REQ_WORLD ---------------------------------------------------------- */

static void
handle_world(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdBuf out;
    const char* world = Editor_AllocActiveWorld();
    char rev[128];
    char line[1400];
    char root[1024];

    /* The sentence the server printed at start, said again from the tree it
     * serves. */
    (void)Editor_AllocWorldDescribe(maped->content_dir, line, sizeof(line));
    if( !RSCache_TreeRev(maped->content_dir, rev, sizeof(rev)) )
        rev[0] = '\0';
    snprintf(root, sizeof(root), "%s", maped->content_dir);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    {
        char resolved[4096];
        if( realpath(maped->content_dir, resolved) && strlen(resolved) < sizeof(root) )
            snprintf(root, sizeof(root), "%s", resolved);
    }
#endif
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, (uint32_t)Editor_AllocActiveWorldKind());
    ToriRSMapEd_PutString(&out, world ? world : "");
    ToriRSMapEd_PutString(&out, Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "");
    ToriRSMapEd_PutString(&out, rev);
    ToriRSMapEd_PutString(&out, root);
    ToriRSMapEd_PutString(&out, line);
    /* The session's folder, ports and debugger (torirs_maped_session.h). */
    {
        const struct ToriRSMapEdSessionInfo* info = ToriRSMapEd_SessionInfo(maped);
        ToriRSMapEd_PutString(&out, info ? info->dir : "");
        ToriRSMapEd_PutU32(&out, info ? (uint32_t)info->read_only : 0);
        for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
            ToriRSMapEd_PutU32(&out, info ? (uint32_t)info->ports[i] : 0);
        ToriRSMapEd_PutString(&out, info ? info->debug_token : "");
    }
    /* The tree's worlds, so a window with no tree reads a path's world as
     * this server does (Editor_AllocAdoptWorlds). */
    {
        struct Editor_WorldFileWorlds worlds;
        char list[EDITOR_WORLDFILE_WORLDS_MAX * RSCACHE_WORLD_NAME_MAX];
        size_t at = 0;

        list[0] = '\0';
        /* The tree this server serves, read now (meta.ini can be written
         * after the server opened the tree). */
        if( Editor_WorldFileWorldsRead(maped->content_dir, &worlds) == 0 )
            Editor_AllocKnownWorlds(&worlds);
        for( int i = 0; i < worlds.count; i++ )
            at += (size_t)snprintf(list + at, sizeof(list) - at, "%s%s", i ? " " : "", worlds.names[i]);
        ToriRSMapEd_PutString(&out, list);
    }
    send_buf(session, TORIRSMAPED_FACT_WORLD, &out);
    ToriRSMapEd_BufFree(&out);
}

/* ---- REQ_LINKS ---------------------------------------------------------- */

static int
links_query_decode(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdLinksQuery* out)
{
    struct ToriRSMapEdReader reader;

    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->op = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->type, sizeof(out->type));
    ToriRSMapEd_GetString(&reader, out->name, sizeof(out->name));
    ToriRSMapEd_GetString(&reader, out->category, sizeof(out->category));
    ToriRSMapEd_GetString(&reader, out->trigger, sizeof(out->trigger));
    ToriRSMapEd_GetString(&reader, out->feature, sizeof(out->feature));
    ToriRSMapEd_GetString(&reader, out->quest, sizeof(out->quest));
    ToriRSMapEd_GetString(&reader, out->file, sizeof(out->file));
    out->x = (int)ToriRSMapEd_GetU32(&reader);
    out->z = (int)ToriRSMapEd_GetU32(&reader);
    out->level = (int)ToriRSMapEd_GetU32(&reader);
    out->has_tile = (int)ToriRSMapEd_GetU32(&reader);
    return ToriRSMapEd_ReaderDone(&reader);
}

/** The world the links search: the pack revconfig's name (a labelled
 *  revision's too: osrs243 compiles its own list), else the tree's revision. */
static int
links_server_world(
    struct ToriRSMapEd* maped,
    char* out,
    size_t out_size)
{
    if( Editor_AllocPackRevconfig()[0] )
    {
        snprintf(out, out_size, "%s", Editor_AllocPackRevconfigLabel());
        return 1;
    }
    return RSCache_TreeRev(maped->content_dir, out, out_size);
}

/** A text document this server holds with edits no save has taken (its text
 *  is what the session compiles), or NULL: the tree's file is. */
static const struct Editor_TextDoc*
links_session_doc(
    struct ToriRSMapEd* maped,
    const char* key)
{
    struct Editor_DocHandle handle;

    if( !Editor_DocFind(&maped->doc, EDITOR_DOC_TEXT, key, &handle) || !Editor_DocHandleLoaded(&handle) || !handle.text
        || !Editor_DocHandleDirty(&handle) )
        return NULL;
    return handle.text;
}

/** ToriRSMapEd_LinksTextFn over the session's unsaved scripts. */
static char*
links_session_text(
    void* ctx,
    const char* rel)
{
    char key[EDITOR_DOC_KEY_MAX];
    const struct Editor_TextDoc* doc;
    const char* doc_key = Editor_WorldFileDocKey(rel);
    char* text;

    if( !doc_key )
        return NULL;
    snprintf(key, sizeof(key), "rs2:%s", doc_key);
    doc = links_session_doc(ctx, key);
    if( !doc )
        return NULL;
    text = ToriMem_Alloc(ToriMem_Editor(), doc->length + 1);
    assert(text);
    if( doc->length > 0 )
        memcpy(text, doc->text, doc->length);
    text[doc->length] = '\0';
    return text;
}

/** FNV-1a over every unsaved script and script list this server holds: the
 *  set and index are read again when it moves (an edit, an Undo), not only
 *  after a save. 0 when there is none. */
static uint64_t
links_session_hash(const struct ToriRSMapEd* maped)
{
    uint64_t hash = 1469598103934665603ull;
    int any = 0;

    for( int i = 0; i < maped->doc.text_count; i++ )
    {
        const struct Editor_TextDoc* doc = maped->doc.texts[i];
        if( !doc->loaded || !doc->dirty
            || (strncmp(doc->key, "rs2:", 4) != 0 && strncmp(doc->key, "sources:", 8) != 0) )
            continue;
        any = 1;
        for( const char* k = doc->key; *k; k++ )
        {
            hash ^= (unsigned char)*k;
            hash *= 1099511628211ull;
        }
        for( size_t b = 0; b < doc->length; b++ )
        {
            hash ^= (unsigned char)doc->text[b];
            hash *= 1099511628211ull;
        }
    }
    return any ? hash | 1 : 0;
}


/* ---- the links' state: saved, validated and rebuilt in the background ------ */

/** A build of the links' state on a worker thread: the validation of a
 *  loaded state, the build of a first open, and the rebuild after an edit.
 *  While it runs it reads `maped->links_state` as its cache; the main
 *  thread only reads it too (lookups), and takes the result back with
 *  links_job_join before it changes it. */
struct ToriRSMapEdLinksJob
{
    char content_dir[1024];
    char world[64];
    char path[1100];
    const struct ToriRSMapEdLinksState* cache;
    struct ToriRSMapEdLinksState result;
    int ok;
    char why[512];
    int verify;
    int verify_differs;
    char verify_note[512];
    uint32_t stale_serial;
    double started_ms;
    double build_ms;
    int done;
#if CAT_WARM_THREAD
    cat_warm_thread_t thread;
#endif
    int threaded;
};

static void
links_job_run(void* arg)
{
    struct ToriRSMapEdLinksJob* job = arg;
    double const t0 = cat_now_ms();
    job->ok = ToriRSMapEd_LinksStateBuild(job->content_dir, job->world, job->cache, &job->result, job->why,
        sizeof(job->why));
    job->build_ms = cat_now_ms() - t0;
    if( job->ok && job->path[0] )
    {
        char why[512];
        if( !ToriRSMapEd_LinksStateSave(&job->result, job->content_dir, job->path, why, sizeof(why)) )
            TORIRS_ERR("torirsmaped: links: could not save %s: %s\n", job->path, why);
    }
    /* --verify-catalog: the same world built from nothing, compared. */
    if( job->ok && job->verify )
    {
        struct ToriRSMapEdLinksState fresh;
        char why[512];
        if( ToriRSMapEd_LinksStateBuild(job->content_dir, job->world, NULL, &fresh, why, sizeof(why)) )
        {
            char* a = ToriRSMapEd_LinksStateDump(&job->result);
            char* b = ToriRSMapEd_LinksStateDump(&fresh);
            job->verify_differs = strcmp(a, b) != 0;
            if( job->verify_differs )
            {
                const char* x = a;
                const char* y = b;
                while( *x && *x == *y )
                    x++, y++;
                snprintf(job->verify_note, sizeof(job->verify_note), "served \"%.120s\" / fresh \"%.120s\"", x, y);
            }
            ToriMem_Free(ToriMem_Editor(), a);
            ToriMem_Free(ToriMem_Editor(), b);
        }
        ToriRSMapEd_LinksStateFree(&fresh);
    }
    __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
}

/** Take a finished build back (`wait`: wait for it). 1 when it was taken. */
static int
links_job_join(
    struct ToriRSMapEd* maped,
    int wait)
{
    struct ToriRSMapEdLinksJob* job = maped->links_job;
    if( !job )
        return 0;
    if( !wait && !__atomic_load_n(&job->done, __ATOMIC_ACQUIRE) )
        return 0;
#if CAT_WARM_THREAD
    if( job->threaded )
        cat_thread_join(job->thread);
#endif
    maped->links_job = NULL;
    if( job->ok )
    {
        int const changed = !maped->links_loaded || job->result.digest != maped->links_state.digest;
        TORIRS_REPORT("torirsmaped: links: %s %s in %.0f ms: %d files, %d read again, %d headers%s\n",
            maped->links_loaded ? "validated" : "built", job->world, job->build_ms, job->result.set.file_count,
            job->result.reread, job->result.index.count, changed ? " (changed)" : "");
        if( job->verify )
        {
            if( job->verify_differs )
                TORIRS_REPORT("torirsmaped: links: verify: the served links DIFFER from a fresh build: %s\n",
                    job->verify_note);
            else
                TORIRS_REPORT("torirsmaped: links: verify: the served links equal a fresh build\n");
        }
        ToriRSMapEd_LinksStateFree(&maped->links_state);
        maped->links_state = job->result;
        snprintf(maped->links_world, sizeof(maped->links_world), "%s", job->world);
        maped->links_loaded = 1;
        /* An edit noted while it ran is not in it: still stale. */
        maped->links_stale = maped->links_stale_serial != job->stale_serial;
        if( changed )
            maped->links_revision++;
    }
    else
    {
        TORIRS_REPORT("torirsmaped: links: %s\n", job->why);
        ToriRSMapEd_LinksStateFree(&job->result);
    }
    ToriMem_Free(ToriMem_Editor(), job);
    return 1;
}

/** Start a build of `world` with the state in hand as its cache. */
static void
links_job_start(
    struct ToriRSMapEd* maped,
    const char* world)
{
    struct ToriRSMapEdLinksJob* job;
    assert(!maped->links_job);
    job = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*job));
    assert(job);
    snprintf(job->content_dir, sizeof(job->content_dir), "%s", maped->content_dir);
    snprintf(job->world, sizeof(job->world), "%s", world);
    snprintf(job->path, sizeof(job->path), "%s", maped->links_path);
    job->cache = maped->links_loaded && strcmp(maped->links_world, world) == 0 ? &maped->links_state : NULL;
    job->stale_serial = maped->links_stale_serial;
    job->verify = maped->links_verify;
    maped->links_verify = 0;
    job->started_ms = cat_now_ms();
    maped->links_job = job;
#if CAT_WARM_THREAD
    if( cat_thread_spawn(links_job_run, job, &job->thread) )
    {
        job->threaded = 1;
        return;
    }
#endif
    links_job_run(job);
}

void
ToriRSMapEd_LinksPersistIn(
    struct ToriRSMapEd* maped,
    const char* dir,
    int verify)
{
    char world[64];
    char why[512];
    struct ToriRSMapEdLinksState loaded;
    double const t0 = cat_now_ms();

    assert(maped);
    assert(dir);
    snprintf(maped->links_path, sizeof(maped->links_path), "%s/links.bin", dir);
    cat_persist_mkdirs(dir);
    maped->links_verify = verify;
    if( !links_server_world(maped, world, sizeof(world)) || !world[0] )
        return;
    if( ToriRSMapEd_LinksStateLoad(maped->links_path, maped->content_dir, world, &loaded, why, sizeof(why)) )
    {
        ToriRSMapEd_LinksStateFree(&maped->links_state);
        maped->links_state = loaded;
        snprintf(maped->links_world, sizeof(maped->links_world), "%s", world);
        maped->links_loaded = 1;
        maped->links_stale = 0;
        TORIRS_REPORT("torirsmaped: links: saved state loaded in %.0f ms: %d files, %d headers; validating\n",
            cat_now_ms() - t0, maped->links_state.set.file_count, maped->links_state.index.count);
    }
    else
        TORIRS_REPORT("torirsmaped: links: %s: building in the background\n", why);
    /* The validation, or the first build: on a worker, from now, so the
     * window's first question finds it done. */
    links_job_start(maped, world);
}

void
ToriRSMapEd_LinksService(struct ToriRSMapEd* maped)
{
    char world[64];
    assert(maped);
    (void)links_job_join(maped, 0);
    /* An edit (a save, another program's) made the links stale: rebuild in
     * the background, so the next question is answered at once. */
    if( !maped->links_job && maped->links_loaded && maped->links_stale && maped->links_path[0]
        && links_server_world(maped, world, sizeof(world)) && world[0] )
        links_job_start(maped, world);
}

void
ToriRSMapEd_LinksClose(struct ToriRSMapEd* maped)
{
    assert(maped);
    (void)links_job_join(maped, 1);
}

/** The compile set and trigger index, read when the world changed or an edit
 *  made them stale. A loaded state being validated answers meanwhile. */
/** The set and index the links answer from: the session's when it holds
 *  unsaved scripts, else the tree's. */
static const struct ToriRSMapEdCompileSet*
links_set(const struct ToriRSMapEd* maped)
{
    return maped->links_session_on ? &maped->links_session_set : &maped->links_state.set;
}

static const struct ToriRSMapEdTriggerIndex*
links_index(const struct ToriRSMapEd* maped)
{
    return maped->links_session_on ? &maped->links_session_index : &maped->links_state.index;
}

static int
links_server_ensure(
    struct ToriRSMapEd* maped,
    char* why,
    size_t why_size)
{
    char world[64];
    char key[EDITOR_DOC_KEY_MAX];
    const char* sources = NULL;
    uint64_t const hash = links_session_hash(maped);

    if( !links_server_world(maped, world, sizeof(world)) || !world[0] )
    {
        snprintf(why, why_size, "no world is open and the tree names no revision");
        return 0;
    }
    /* Stale or none: what a build in flight brings may be enough. */
    if( !(maped->links_loaded && !maped->links_stale && strcmp(maped->links_world, world) == 0) && maped->links_job )
        (void)links_job_join(maped, 1);
    if( !(maped->links_loaded && !maped->links_stale && strcmp(maped->links_world, world) == 0) )
    {
        struct ToriRSMapEdLinksState next;
        int const same = maped->links_loaded && strcmp(maped->links_world, world) == 0;
        uint32_t const serial = maped->links_stale_serial;
        if( !ToriRSMapEd_LinksStateBuild(maped->content_dir, world, same ? &maped->links_state : NULL, &next, why,
                why_size) )
        {
            ToriRSMapEd_LinksStateFree(&next);
            return 0;
        }
        if( !same || next.digest != maped->links_state.digest )
            maped->links_revision++;
        ToriRSMapEd_LinksStateFree(&maped->links_state);
        maped->links_state = next;
        snprintf(maped->links_world, sizeof(maped->links_world), "%s", world);
        maped->links_loaded = 1;
        maped->links_stale = serial != maped->links_stale_serial;
        if( maped->links_path[0] )
        {
            char save_why[512];
            if( !ToriRSMapEd_LinksStateSave(&maped->links_state, maped->content_dir, maped->links_path, save_why,
                    sizeof(save_why)) )
                TORIRS_ERR("torirsmaped: links: could not save %s: %s\n", maped->links_path, save_why);
        }
    }
    /* The world's scripts as this server holds them: an open script.packsources
     * or .rs2 with edits no save has taken (Make copy or Add trigger, then
     * Undo) is what a following Make copy or Add trigger must plan against --
     * read from the tree, the undone arrow still said "already compiles its
     * copy" and the copy was "opened", empty. Built over the tree's state,
     * again when either moves. */
    if( hash == 0 )
    {
        if( maped->links_session_on )
        {
            ToriRSMapEd_TriggerIndexFree(&maped->links_session_index);
            ToriRSMapEd_CompileSetFree(&maped->links_session_set);
            maped->links_session_on = 0;
        }
        maped->links_sources_hash = 0;
        return 1;
    }
    if( maped->links_session_on && maped->links_sources_hash == hash
        && maped->links_session_revision == maped->links_revision )
        return 1;
    if( maped->links_session_on )
    {
        ToriRSMapEd_TriggerIndexFree(&maped->links_session_index);
        ToriRSMapEd_CompileSetFree(&maped->links_session_set);
        maped->links_session_on = 0;
    }
    snprintf(key, sizeof(key), "sources:%s", world);
    {
        const struct Editor_TextDoc* doc = links_session_doc(maped, key);
        if( doc )
            sources = doc->text ? doc->text : "";
    }
    if( !ToriRSMapEd_CompileSetLoadText(maped->content_dir, world, sources, &maped->links_session_set, why, why_size) )
    {
        ToriRSMapEd_CompileSetFree(&maped->links_session_set);
        return 0;
    }
    ToriRSMapEd_TriggerIndexBuildWith(maped->content_dir, &maped->links_session_set, links_session_text, maped,
        &maped->links_session_index);
    maped->links_session_on = 1;
    maped->links_sources_hash = hash;
    maped->links_session_revision = maped->links_revision;
    return 1;
}

/** Open config's rows: from the catalog's index of `[name]` blocks when it
 *  is there to ask (LinksConfig read every record file under every root
 *  for each question: ~600 ms on the owner's tree), else by reading. */
static int
links_server_config(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdLinksQuery* query,
    struct ToriRSMapEdLink* rows)
{
    enum
    {
        CANDIDATES = 64
    };
    char(*rels)[TORIRSMAPED_CATALOG_RECORD_PATH_MAX] = ToriMem_Alloc(ToriMem_Editor(), CANDIDATES * sizeof(*rels));
    int lines[CANDIDATES];
    const char* names[CANDIDATES];
    int n;
    assert(rels);
    n = maped->catalog ? ToriRSMapEdCatalog_RecordLines(maped->catalog, query->type, query->name, rels, lines,
                                                       CANDIDATES)
                       : -1;
    if( n < 0 )
        n = ToriRSMapEd_LinksConfig(maped->content_dir, &maped->links_state.set, query->type, query->name, rows,
            TORIRSMAPED_LINKS_ROWS_MAX);
    else
    {
        for( int i = 0; i < n; i++ )
            names[i] = rels[i];
        n = ToriRSMapEd_LinksConfigFrom(maped->content_dir, &maped->links_state.set, query->type, query->name, names,
            lines, n, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    }
    ToriMem_Free(ToriMem_Editor(), rels);
    return n;
}

static void
links_put_row(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdLink* row)
{
    ToriRSMapEd_PutString(out, row->header);
    ToriRSMapEd_PutString(out, row->trigger);
    ToriRSMapEd_PutString(out, row->subject);
    ToriRSMapEd_PutString(out, row->rel);
    ToriRSMapEd_PutU32(out, (uint32_t)row->line);
    ToriRSMapEd_PutU32(out, (uint32_t)row->tier);
    ToriRSMapEd_PutU32(out, (uint32_t)row->origin);
    ToriRSMapEd_PutU32(out, (uint32_t)row->effective);
    ToriRSMapEd_PutU32(out, (uint32_t)row->config_rank);
    ToriRSMapEd_PutString(out, row->note);
}

/** The effective handler rows' first file that is official: what Make copy
 *  copies when no file is named. */
static const char*
links_server_official_of(
    const struct ToriRSMapEdLink* rows,
    int count,
    int* out_line)
{
    for( int i = 0; i < count; i++ )
        if( rows[i].effective && rows[i].origin != TORIRSMAPED_LINK_OWN )
        {
            *out_line = rows[i].line;
            return rows[i].rel;
        }
    return NULL;
}

static void
handle_links(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdLinksQuery query;
    struct ToriRSMapEdLink* rows;
    struct ToriRSMapEdBuf out;
    char why[512];
    int n = 0;

    if( !links_query_decode(body, length, &query) || query.op < TORIRSMAPED_LINKS_OP_ENTITY
        || query.op > TORIRSMAPED_LINKS_OP_MAKE_COPY )
    {
        session->alive = 0;
        return;
    }
    memset(&out, 0, sizeof(out));
    why[0] = '\0';
    if( !links_server_ensure(maped, why, sizeof(why)) )
    {
        ToriRSMapEd_PutU32(&out, EDITOR_HOST_REFUSED);
        ToriRSMapEd_PutString(&out, "");
        ToriRSMapEd_PutString(&out, why);
        ToriRSMapEd_PutU32(&out, 0);
        send_buf(session, TORIRSMAPED_FACT_LINKS, &out);
        ToriRSMapEd_BufFree(&out);
        return;
    }
    rows = ToriMem_Calloc(ToriMem_Editor(), TORIRSMAPED_LINKS_ROWS_MAX, sizeof(*rows));
    assert(rows);
    if( query.op == TORIRSMAPED_LINKS_OP_TILE )
        n = ToriRSMapEd_LinksTile(maped->content_dir, links_set(maped), links_index(maped), query.x, query.z,
            query.level, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    else if( query.op == TORIRSMAPED_LINKS_OP_CONFIG )
        n = links_server_config(maped, &query, rows);
    else if( query.op == TORIRSMAPED_LINKS_OP_SPAWNS )
        /* The state's spawn rows: no spawn file read per question. */
        n = ToriRSMapEd_LinksSpawnsIndexed(&maped->links_state, query.type, query.name, query.has_tile ? query.x : -1,
            query.z, query.level, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    else if( query.name[0] )
        n = ToriRSMapEd_LinksForEntity(links_set(maped), links_index(maped), query.type, query.name,
            query.category[0] ? query.category : NULL, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    ToriRSMapEd_PutU32(&out, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&out, maped->links_world);
    ToriRSMapEd_PutString(&out, "");
    ToriRSMapEd_PutU32(&out, (uint32_t)n);
    for( int i = 0; i < n; i++ )
        links_put_row(&out, &rows[i]);
    if( query.op == TORIRSMAPED_LINKS_OP_PLAN_ADD )
    {
        struct ToriRSMapEdAddPlan plan;
        int rule;
        memset(&plan, 0, sizeof(plan));
        rule = ToriRSMapEd_LinksPlanAdd(maped->content_dir, links_set(maped), links_index(maped), query.type,
            query.name, query.category[0] ? query.category : NULL, query.trigger, query.feature[0] ? query.feature : NULL,
            query.quest[0] ? query.quest : NULL, &plan);
        ToriRSMapEd_PutU32(&out, (uint32_t)rule);
        ToriRSMapEd_PutString(&out, plan.rel);
        ToriRSMapEd_PutString(&out, plan.header);
        ToriRSMapEd_PutString(&out, plan.note);
        ToriRSMapEd_PutString(&out, plan.copy_of);
        ToriRSMapEd_PutU32(&out, (uint32_t)plan.copy_line);
    }
    else if( query.op == TORIRSMAPED_LINKS_OP_PLAN_COPY || query.op == TORIRSMAPED_LINKS_OP_MAKE_COPY )
    {
        struct ToriRSMapEdCopyPlan copy;
        const char* official = query.file[0] ? query.file : NULL;
        int line = 1;
        char* text = NULL;
        size_t text_length = 0;

        memset(&copy, 0, sizeof(copy));
        if( !official )
            official = links_server_official_of(rows, n, &line);
        else
            for( int i = 0; i < n; i++ )
                if( strcmp(rows[i].rel, official) == 0 )
                    line = rows[i].line;
        if( official )
        {
            char path[sizeof(maped->content_dir) + TORIRSMAPED_LINKS_PATH_MAX + 8];
            FILE* file;
            /* The plan says, to the host whose save will make the file, that
             * it is the world's version of `official`: that save's list line
             * takes `official`'s, with the version note (never worked out
             * from the path: editor_host.h Editor_HostLocalVersionOf). */
            if( ToriRSMapEd_LinksPlanCopy(maped->content_dir, links_set(maped), official, &copy) == TORIRSMAPED_COPY_OK
                && query.op == TORIRSMAPED_LINKS_OP_MAKE_COPY )
                Editor_HostLocalVersionOf(&maped->files, copy.copy, copy.official);
            snprintf(path, sizeof(path), "%s/%s", maped->content_dir, official);
            file = fopen(path, "rb");
            if( file )
            {
                long size;
                fseek(file, 0, SEEK_END);
                size = ftell(file);
                fseek(file, 0, SEEK_SET);
                text = ToriMem_Alloc(ToriMem_Editor(), size > 0 ? (size_t)size + 1 : 1);
                assert(text);
                if( size > 0 )
                    text_length = fread(text, 1, (size_t)size, file);
                fclose(file);
            }
        }
        else
        {
            copy.status = TORIRSMAPED_COPY_REFUSED;
            snprintf(copy.why, sizeof(copy.why),
                "no effective handler of %s is in a file that is not the world's own (name one with file=)",
                query.name[0] ? query.name : "the selection");
        }
        ToriRSMapEd_PutU32(&out, (uint32_t)copy.status);
        ToriRSMapEd_PutString(&out, copy.official);
        ToriRSMapEd_PutString(&out, copy.copy);
        ToriRSMapEd_PutString(&out, copy.hash);
        ToriRSMapEd_PutString(&out, copy.why);
        ToriRSMapEd_PutU32(&out, (uint32_t)line);
        /* size_plus: 0 when the official file could not be read. */
        ToriRSMapEd_PutU32(&out, text ? (uint32_t)text_length + 1 : 0);
        if( text && text_length > 0 )
            ToriRSMapEd_BufWrite(&out, (const uint8_t*)text, (int)text_length);
        ToriMem_Free(ToriMem_Editor(), text);
    }
    send_buf(session, TORIRSMAPED_FACT_LINKS, &out);
    ToriRSMapEd_BufFree(&out);
    ToriMem_Free(ToriMem_Editor(), rows);
}
