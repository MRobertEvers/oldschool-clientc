/*
 * The editor links over the wire (torirs_maped_links.h, "over the wire"), and
 * REQ_WORLD: what the server serves.
 *
 * Compiled INTO torirs_maped.c (an #include at its end, like the lanes' wire
 * half), so every link line that names torirs_maped.c carries it. The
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
    char* text;

    if( strncmp(rel, "server/scripts/", 15) != 0 )
        return NULL;
    snprintf(key, sizeof(key), "rs2:%s", rel + 15);
    doc = links_session_doc(ctx, key);
    if( !doc )
        return NULL;
    text = malloc(doc->length + 1);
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

/** The compile set and trigger index, read when the world changed, a save
 *  made them stale, or the session's unsaved scripts moved. */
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
    if( maped->links_loaded && !maped->links_stale && strcmp(maped->links_world, world) == 0
        && maped->links_sources_hash == hash )
        return 1;
    /* The world's list as this server holds it: an open scripts.sources with
     * edits no save has taken (Make copy, then Undo) is what a following Make
     * copy must plan against -- read from the tree, the undone arrow still
     * said "already compiles its copy", and the copy was "opened", empty. */
    snprintf(key, sizeof(key), "sources:%s", world);
    {
        const struct Editor_TextDoc* doc = links_session_doc(maped, key);
        if( doc )
            sources = doc->text ? doc->text : "";
    }
    ToriRSMapEd_TriggerIndexFree(&maped->links_index);
    ToriRSMapEd_CompileSetFree(&maped->links_set);
    maped->links_loaded = 0;
    maped->links_stale = 0;
    maped->links_sources_hash = hash;
    if( !ToriRSMapEd_CompileSetLoadText(maped->content_dir, world, sources, &maped->links_set, why, why_size) )
        return 0;
    /* The headers too (Add trigger, then Undo: the header is still in the
     * file until a save, and "already there" opened it instead of adding). */
    ToriRSMapEd_TriggerIndexBuildWith(maped->content_dir, &maped->links_set, links_session_text, maped,
        &maped->links_index);
    snprintf(maped->links_world, sizeof(maped->links_world), "%s", world);
    maped->links_loaded = 1;
    return 1;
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
        if( rows[i].effective && rows[i].origin == TORIRSMAPED_LINK_OFFICIAL )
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
        || query.op > TORIRSMAPED_LINKS_OP_PLAN_COPY )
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
        n = ToriRSMapEd_LinksTile(maped->content_dir, &maped->links_set, &maped->links_index, query.x, query.z,
            query.level, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    else if( query.op == TORIRSMAPED_LINKS_OP_CONFIG )
        n = ToriRSMapEd_LinksConfig(maped->content_dir, &maped->links_set, query.type, query.name, rows,
            TORIRSMAPED_LINKS_ROWS_MAX);
    else if( query.op == TORIRSMAPED_LINKS_OP_SPAWNS )
        n = ToriRSMapEd_LinksSpawns(maped->content_dir, &maped->links_set, query.type, query.name,
            query.has_tile ? query.x : -1, query.z, query.level, rows, TORIRSMAPED_LINKS_ROWS_MAX);
    else if( query.name[0] )
        n = ToriRSMapEd_LinksForEntity(&maped->links_set, &maped->links_index, query.type, query.name,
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
        rule = ToriRSMapEd_LinksPlanAdd(maped->content_dir, &maped->links_set, &maped->links_index, query.type,
            query.name, query.category[0] ? query.category : NULL, query.trigger, query.feature[0] ? query.feature : NULL,
            query.quest[0] ? query.quest : NULL, &plan);
        ToriRSMapEd_PutU32(&out, (uint32_t)rule);
        ToriRSMapEd_PutString(&out, plan.rel);
        ToriRSMapEd_PutString(&out, plan.header);
        ToriRSMapEd_PutString(&out, plan.note);
        ToriRSMapEd_PutString(&out, plan.copy_of);
        ToriRSMapEd_PutU32(&out, (uint32_t)plan.copy_line);
    }
    else if( query.op == TORIRSMAPED_LINKS_OP_PLAN_COPY )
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
            (void)ToriRSMapEd_LinksPlanCopy(maped->content_dir, &maped->links_set, official, &copy);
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
                "no official handler file is effective for %s (name one with file=)",
                query.name[0] ? query.name : "the selection");
        }
        ToriRSMapEd_PutU32(&out, (uint32_t)copy.status);
        ToriRSMapEd_PutString(&out, copy.official);
        ToriRSMapEd_PutString(&out, copy.copy);
        ToriRSMapEd_PutString(&out, copy.sources_text);
        ToriRSMapEd_PutString(&out, copy.hash);
        ToriRSMapEd_PutString(&out, copy.restate_in);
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
