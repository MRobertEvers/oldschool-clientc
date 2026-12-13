/*
 * REQ_IMPORT (torirs_maped_import.h): the plan and the apply, on the
 * authority. Compiled INTO torirs_maped.c, after the planner
 * (torirs_maped_import.c) and the codec, so it uses this unit's session
 * helpers and its edit path: every command goes through server_command
 * (Editor_CmdApply, the undo stack, FACT_CMD to every mirror) inside one
 * stroke, as DOC_CREATE's fill and SAVE_AS's copy do. Nothing is written to
 * disk here; Save writes it, and an unsaved import is an unsaved edit like
 * any other.
 */

/** The squares of each side, for the planner's callbacks. */
struct import_squares
{
    struct ToriRSMapEd* maped;
    /* Source squares, parsed from the source world's files (owned). */
    int count;
    int keys[TORIRSMAPED_IMPORT_SQUARES_MAX];
    struct Editor_Square* squares[TORIRSMAPED_IMPORT_SQUARES_MAX];
};

static const struct Editor_Square*
import_source_square(
    void* ctx,
    int map_x,
    int map_z)
{
    struct import_squares* side = ctx;
    for( int i = 0; i < side->count; i++ )
        if( side->keys[i] == ((map_x << 8) | map_z) )
            return side->squares[i];
    return NULL;
}

static const struct Editor_Square*
import_target_square(
    void* ctx,
    int map_x,
    int map_z)
{
    struct import_squares* side = ctx;
    struct Editor_Square* square = Editor_DocFindSquare(&side->maped->doc, map_x, map_z);
    return square && square->loaded ? square : NULL;
}

/**
 * A source `.jl2` with its loc names turned into the ids the SOURCE world's
 * tables give them (malloc'd; NULL with `*out_line` at a name it does not
 * bind). A world writes its own locs by name (editor_host_local.c, "A .jl2
 * names a loc the tree allocated by its name"); the planner maps every source
 * id to the target's through the record's name.
 */
static char*
import_jl2_ids(
    const struct ToriRSMapEdImportWorld* world,
    const char* text,
    size_t length,
    size_t* out_length,
    int* out_line)
{
    size_t at = 0;
    size_t used = 0;
    char* buf = malloc(length + 1);
    int line = 0;

    assert(buf);
    while( at < length )
    {
        size_t end = at;
        const char* colon;
        size_t tok;
        size_t tok_end;
        char number[24];
        size_t piece;

        line++;
        while( end < length && text[end] != '\n' )
            end++;
        colon = memchr(text + at, ':', end - at);
        tok = colon ? (size_t)(colon - text) + 1 : end;
        while( tok < end && (text[tok] == ' ' || text[tok] == '\t') )
            tok++;
        tok_end = tok;
        while( tok_end < end && text[tok_end] != ' ' && text[tok_end] != '\t' && text[tok_end] != '\r' )
            tok_end++;
        if( colon && tok_end > tok && text[at] >= '0' && text[at] <= '9'
            && ((text[tok] >= 'a' && text[tok] <= 'z') || (text[tok] >= 'A' && text[tok] <= 'Z') || text[tok] == '_') )
        {
            char name[EDITOR_CMD_NAME_MAX];
            int64_t id;
            snprintf(name, sizeof(name), "%.*s", (int)(tok_end - tok), text + tok);
            id = ToriRSMapEdImport_WorldId(world, TORIRSMAPED_IMPORT_T_LOC, name);
            if( id < 0 )
            {
                free(buf);
                *out_line = line;
                return NULL;
            }
            snprintf(number, sizeof(number), "%lld", (long long)id);
            piece = (tok - at) + strlen(number) + (end - tok_end) + 1;
            buf = realloc(buf, used + piece + length - end + 2);
            assert(buf);
            memcpy(buf + used, text + at, tok - at);
            used += tok - at;
            memcpy(buf + used, number, strlen(number));
            used += strlen(number);
            memcpy(buf + used, text + tok_end, end - tok_end);
            used += end - tok_end;
        }
        else
        {
            buf = realloc(buf, used + (end - at) + length - end + 2);
            assert(buf);
            memcpy(buf + used, text + at, end - at);
            used += end - at;
        }
        if( end < length )
            buf[used++] = '\n';
        at = end + 1;
    }
    buf[used] = '\0';
    *out_length = used;
    return buf;
}

/** Parse the source world's square (x, z) from its files; NULL when the
 *  world has none or it does not parse. */
static struct Editor_Square*
import_read_source_square(
    const char* content_dir,
    const struct ToriRSMapEdImportWorld* world,
    int map_x,
    int map_z)
{
    const char* stem = ToriRSMapEdImport_WorldSquare(world, map_x, map_z);
    char rel[400];
    char* jm2;
    char* jl2;
    size_t jm2_size = 0;
    size_t jl2_size = 0;
    struct Editor_Square* square;

    if( !stem )
        return NULL;
    snprintf(rel, sizeof(rel), "%s.jm2", stem);
    jm2 = imp_read(content_dir, rel, &jm2_size);
    if( !jm2 )
        return NULL;
    snprintf(rel, sizeof(rel), "%s.jl2", stem);
    jl2 = imp_read(content_dir, rel, &jl2_size);
    square = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*square));
    assert(square);
    Editor_SquareInit(square, map_x, map_z);
    struct Editor_ParseResult result = Editor_Jm2Parse(square, jm2, jm2_size);
    int const jm2_ok = result.status == EDITOR_PARSE_OK;
    if( jm2_ok && jl2 && jl2_size > 0 )
    {
        size_t ids_length = 0;
        int bad_line = 0;
        char* ids = import_jl2_ids(world, jl2, jl2_size, &ids_length, &bad_line);
        if( ids )
            result = Editor_Jl2Parse(square, ids, ids_length);
        else
        {
            result.status = EDITOR_PARSE_BAD_LINE;
            result.line = bad_line;
            TORIRS_ERR("torirsmaped: import: %s.jl2 line %d names a loc %s's tables do not bind\n", stem,
                bad_line, world->name);
        }
        free(ids);
    }
    if( result.status != EDITOR_PARSE_OK )
    {
        TORIRS_ERR("torirsmaped: import: %s.%s line %d does not parse (status %d)\n", stem, jm2_ok ? "jl2" : "jm2",
            result.line, (int)result.status);
        Editor_SquareFree(square);
        ToriMem_Free(ToriMem_Editor(), square);
        square = NULL;
    }
    else
        square->loaded = 1;
    free(jm2);
    free(jl2);
    return square;
}

static void
import_answer_send(
    struct ToriRSMapEdSession* session,
    const struct ToriRSMapEdImportAnswer* answer)
{
    struct ToriRSMapEdBuf out;
    memset(&out, 0, sizeof(out));
    ToriRSMapEdImport_AnswerEncode(&out, answer);
    send_buf(session, TORIRSMAPED_FACT_IMPORT, &out);
    ToriRSMapEd_BufFree(&out);
}

/** The record copies COPY asks for, as commands: each a pinned line in the
 *  target world's table (the id the tree already binds the name to, else
 *  the next pinned one) and the record's client blocks as the world's own
 *  file. Sets each copied record's `copied_id`. 0 with `why` when one cannot
 *  be planned. */
static int
import_plan_copies(
    struct ToriRSMapEd* maped,
    const char* world,
    struct ToriRSMapEdImportRecord* records,
    int record_count,
    struct ToriRSMapEdImportCmds* cmds,
    char* why,
    size_t why_size)
{
    for( int i = 0; i < record_count; i++ )
    {
        struct ToriRSMapEdImportRecord* r = &records[i];
        const char* type = ToriRSMapEdImport_TypeName(r->type);
        char doc_key[EDITOR_DOC_KEY_MAX];
        char record_key[EDITOR_DOC_KEY_MAX];
        struct Editor_TextDoc* table;
        struct Editor_TextDoc* world_table;
        struct Editor_TextDoc* record_doc;
        struct Editor_AllocNs state;
        struct Editor_AllocText table_text;
        struct Editor_AllocText world_text;
        int64_t id = -1;
        char spelling[EDITOR_CMD_NAME_MAX];
        char line[EDITOR_CMD_NAME_MAX + 48];
        size_t line_length;
        struct Editor_Cmd splices[64];
        int n;

        if( r->target_id >= 0 || r->choice != TORIRSMAPED_IMPORT_COPY || !r->source_text )
            continue;
        snprintf(doc_key, sizeof(doc_key), "configs:%s/%s.names", world, type);
        world_table = authority_text_doc(maped, EDITOR_DOC_TEXT, doc_key);
        Editor_AllocRecordKey(type, r->name, world, record_key, sizeof(record_key));
        record_doc = authority_text_doc(maped, EDITOR_DOC_CFG, record_key);
        Editor_AllocDocKey(type, "names", doc_key, sizeof(doc_key));
        table = authority_text_doc(maped, EDITOR_DOC_TEXT, doc_key);
        if( !world_table || !record_doc || !table )
        {
            snprintf(why, why_size, "the %s tables of %s cannot be opened", type, world);
            return 0;
        }
        if( record_doc->length > 0 )
        {
            snprintf(why, why_size, "%s already holds a record file for %s %s", world, type, r->name);
            return 0;
        }
        table_text = alloc_text_of(table);
        world_text = alloc_text_of(world_table);
        if( !Editor_AllocNsLoadWith(&state, maped->content_dir, type, NULL, &table_text) )
        {
            snprintf(why, why_size, "the %s name tables do not load: %s", type, state.error);
            Editor_AllocNsFree(&state);
            return 0;
        }
        /* A name the tree binds anywhere keeps that id (one name, one id in
         * every table); a new one takes the next pinned id. */
        if( !Editor_AllocNsLookup(&state, r->name, &id, spelling, sizeof(spelling)) )
        {
            if( Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, r->name, &id, spelling, sizeof(spelling))
                != EDITOR_ALLOC_OK )
                id = -1;
        }
        Editor_AllocNsFree(&state);
        if( id < 0 )
        {
            snprintf(why, why_size, "no id can be given to %s %s in %s", type, r->name, world);
            return 0;
        }
        line_length = Editor_AllocNamesAppend(type, &world_text, id, r->name, line, sizeof(line));
        if( line_length == 0 )
        {
            snprintf(why, why_size, "the %s table line for %s does not fit", type, r->name);
            return 0;
        }
        snprintf(doc_key, sizeof(doc_key), "configs:%s/%s.names", world, type);
        n = Editor_AllocEmitAppend(doc_key, &world_text, line, line_length, splices, 64);
        assert(n > 0);
        for( int k = 0; k < n; k++ )
            ToriRSMapEdImport_CmdsPush(cmds, &splices[k]);
        {
            struct Editor_AllocText empty = { NULL, 0 };
            n = Editor_AllocEmitAppend(record_key, &empty, r->source_text, strlen(r->source_text), splices, 64);
            if( n < 0 )
            {
                snprintf(why, why_size, "%s %s is longer than an import copies (%d bytes)", type, r->name,
                    64 * EDITOR_CMD_SPLICE_MAX);
                return 0;
            }
            for( int k = 0; k < n; k++ )
            {
                splices[k].doc_kind = EDITOR_DOC_CFG;
                ToriRSMapEdImport_CmdsPush(cmds, &splices[k]);
            }
        }
        /* Its server sections, as the target's own overlay under the
         * target's server folder: what SAVE_AS writes for a copy
         * (Editor_AllocCopyOverlayPlan), merged as the pack merges them. */
        if( r->server_count > 0 )
        {
            char root[EDITOR_HOST_SERVER_ROOT_MAX];
            char path[EDITOR_DOC_KEY_MAX];
            char key[EDITOR_DOC_KEY_MAX];
            struct Editor_TextDoc* overlay = NULL;
            struct Editor_AllocOverlayLayer layers[TORIRSMAPED_IMPORT_SERVER_LAYERS];
            struct Editor_Cmd* commands;
            int capacity;
            int count;

            if( !Editor_HostServerRoot(maped->content_dir, root, sizeof(root)) )
            {
                snprintf(why, why_size, "no server folder is known for %s, so %s %s's server sections have nowhere to go",
                    world, type, r->name);
                return 0;
            }
            if( Editor_AllocCopyOverlayPath(type, r->name, root, path, sizeof(path))
                && Editor_CfgOverlayKey(key, type, r->name, path) )
                overlay = authority_text_doc(maped, EDITOR_DOC_CFG, key);
            if( !overlay || overlay->length > 0 )
            {
                snprintf(why, why_size, "server/scripts/%s %s", path,
                    overlay ? "already holds a block: the copy would write over it" : "cannot be opened");
                return 0;
            }
            for( int k = 0; k < r->server_count; k++ )
            {
                layers[k].overlay = r->server_paths[k];
                layers[k].text = r->server_texts[k];
                layers[k].length = r->server_texts[k] ? strlen(r->server_texts[k]) : 0;
            }
            capacity = Editor_AllocCopyOverlayBound(layers, r->server_count);
            commands = ToriMem_Alloc(ToriMem_Editor(), sizeof(*commands) * (size_t)capacity);
            assert(commands);
            count = Editor_AllocCopyOverlayPlan(type, r->name, r->name, root, layers, r->server_count, commands, capacity);
            if( count < 0 )
            {
                ToriMem_Free(ToriMem_Editor(), commands);
                snprintf(why, why_size, "%s %s's server sections cannot be planned (too long a name?)", type, r->name);
                return 0;
            }
            for( int k = 0; k < count; k++ )
                ToriRSMapEdImport_CmdsPush(cmds, &commands[k]);
            ToriMem_Free(ToriMem_Editor(), commands);
        }
        r->copied_id = id;
    }
    return 1;
}

/** The target's spawn rows in the destination: its own edited documents
 *  (current, from the authority) and every other file of its spawns roots. */
static void
import_target_spawns(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdImportWorld* target,
    const struct ToriRSMapEdImportAnswer* plan_squares,
    int x0,
    int z0,
    int x1,
    int z1,
    uint32_t levels,
    struct ToriRSMapEdImportSpawns* out)
{
    char root[EDITOR_HOST_SERVER_ROOT_MAX];
    char skip[EDITOR_HOST_SERVER_ROOT_MAX + 64];

    skip[0] = '\0';
    if( Editor_HostServerRoot(maped->content_dir, root, sizeof(root)) )
        snprintf(skip, sizeof(skip), "server/scripts/%s/areas/edited", root);
    ToriRSMapEdImport_SpawnsRead(maped->content_dir, target, x0, z0, x1, z1, levels, skip, out);
    for( int i = 0; i < out->count; i++ )
        out->rows[i].edited = 0;
    for( int s = 0; s < plan_squares->square_count; s++ )
    {
        char key[EDITOR_DOC_KEY_MAX];
        struct Editor_DocHandle handle;

        Editor_SquareKey(key, plan_squares->squares[s][0], plan_squares->squares[s][1]);
        if( !Editor_DocOpen(&maped->doc, EDITOR_DOC_SPAWN, key, &handle) || !handle.spawn )
            continue;
        if( authority_load_doc(maped, &handle, key) != EDITOR_HOST_OK )
            continue;
        for( int l = 0; l < handle.spawn->file.line_count; l++ )
        {
            const struct Editor_SpawnLine* line = &handle.spawn->file.lines[l];
            const struct Editor_SpawnRow* row = &line->row;
            if( line->kind != EDITOR_SPAWN_LINE_ROW )
                continue;
            if( row->suppress )
            {
                /* Hidden already: what it hides is not in the destination. */
                for( int i = 0; i < out->count; i++ )
                {
                    const struct Editor_SpawnRow* r = &out->rows[i].row;
                    if( !out->rows[i].edited && r->is_obj == row->is_obj && r->abs_x == row->abs_x
                        && r->abs_z == row->abs_z && r->level == row->level && strcmp(r->name, row->name) == 0 )
                    {
                        out->rows[i] = out->rows[out->count - 1];
                        out->count--;
                        break;
                    }
                }
                continue;
            }
            if( row->abs_x < x0 || row->abs_x >= x1 || row->abs_z < z0 || row->abs_z >= z1 || row->level < 0
                || row->level > 3 || !(levels & (1u << row->level)) )
                continue;
            imp_spawns_push(out, row, 1);
        }
    }
}

/** Everything the plan needs, read; the plan computed into `answer` and
 *  `cmds`. 1 when it can apply. */
static int
import_compute(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdImportRequest* request,
    struct ToriRSMapEdImportAnswer* answer,
    struct ToriRSMapEdImportCmds* cmds)
{
    struct ToriRSMapEdImportWorld* source = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*source));
    struct ToriRSMapEdImportWorld* target = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*target));
    struct import_squares source_side;
    struct import_squares target_side;
    struct ToriRSMapEdImportSpawns source_spawns;
    struct ToriRSMapEdImportSpawns target_spawns;
    struct ToriRSMapEdImportInput input;
    struct ToriRSMapEdImportRecord* records;
    int record_count;
    int underlays[512];
    int overlays[512];
    int underlay_count = 0;
    int overlay_count = 0;
    int missing_u[512];
    int missing_o[512];
    int missing_u_count = 0;
    int missing_o_count = 0;
    char world[64];
    char label[64];
    enum Editor_AllocWorldKind kind;
    int ok = 0;
    int const records_max = 4096;

    assert(source);
    assert(target);
    memset(&source_side, 0, sizeof(source_side));
    memset(&target_side, 0, sizeof(target_side));
    memset(&source_spawns, 0, sizeof(source_spawns));
    memset(&target_spawns, 0, sizeof(target_spawns));
    source_side.maped = maped;
    target_side.maped = maped;
    records = ToriMem_Calloc(ToriMem_Editor(), (size_t)records_max, sizeof(*records));
    assert(records);

    kind = Editor_AllocWorld(maped->content_dir, world, sizeof(world), label, sizeof(label));
    memset(&input, 0, sizeof(input));
    input.request = request;
    input.source_square = import_source_square;
    input.source_ctx = &source_side;
    input.target_square = import_target_square;
    input.target_ctx = &target_side;
    input.target_frozen = kind == EDITOR_ALLOC_WORLD_FROZEN;
    input.target_name = label[0] ? label : (world[0] ? world : "the tree");

    if( input.target_frozen )
    {
        (void)ToriRSMapEdImport_Plan(&input, answer, cmds);
        goto done;
    }
    if( kind == EDITOR_ALLOC_WORLD_UNMADE )
    {
        imp_refuse(answer, EDITOR_HOST_REFUSED, TORIRSMAPED_IMPORT_P_REQUEST,
            "the open world is not made (its pack revconfig or .revision is missing)");
        goto done;
    }
    ToriRSMapEdImport_WorldLoad(source, maped->content_dir, request->source);
    if( !source->readable )
    {
        imp_refuse(answer, EDITOR_HOST_ABSENT, TORIRSMAPED_IMPORT_P_SOURCE, source->why);
        goto done;
    }
    ToriRSMapEdImport_WorldLoad(target, maped->content_dir, label[0] ? label : (world[0] ? world : ""));

    /* A first pass with no records and no squares validates the request
     * (offset, size, levels) before anything is read. */
    {
        struct ToriRSMapEdImportCmds probe;
        struct ToriRSMapEdImportInput none = input;
        memset(&probe, 0, sizeof(probe));
        none.source_square = import_source_square;
        if( !ToriRSMapEdImport_Plan(&none, answer, &probe) )
        {
            ToriRSMapEdImport_CmdsFree(&probe);
            goto done;
        }
        ToriRSMapEdImport_CmdsFree(&probe);
        answer->problem_count = 0;
    }

    /* The source squares, from the source world's files. */
    for( int sx = ToriRSMapEdImport_SquareOf(request->x0); sx <= ToriRSMapEdImport_SquareOf(request->x1 - 1); sx++ )
        for( int sz = ToriRSMapEdImport_SquareOf(request->z0); sz <= ToriRSMapEdImport_SquareOf(request->z1 - 1); sz++ )
        {
            struct Editor_Square* square = import_read_source_square(maped->content_dir, source, sx, sz);
            if( square && source_side.count < TORIRSMAPED_IMPORT_SQUARES_MAX )
            {
                source_side.keys[source_side.count] = (sx << 8) | sz;
                source_side.squares[source_side.count++] = square;
            }
        }
    if( source_side.count == 0 )
    {
        char text[TORIRSMAPED_IMPORT_TEXT_MAX];
        snprintf(text, sizeof(text), "%s has no square under that rectangle", source->name);
        imp_refuse(answer, EDITOR_HOST_ABSENT, TORIRSMAPED_IMPORT_P_SOURCE, text);
        goto done;
    }
    /* The target squares, open in the authority (the documents the import
     * edits). A square the target world does not have is refused: make it
     * first (New square), so the import never invents a square's other
     * tiles. */
    for( int s = 0; s < answer->square_count; s++ )
    {
        struct Editor_Square* square = NULL;
        enum EditorHost_Status status =
            authority_open_square(maped, "", answer->squares[s][0], answer->squares[s][1], &square);
        if( status != EDITOR_HOST_OK )
        {
            char text[TORIRSMAPED_IMPORT_TEXT_MAX];
            snprintf(text, sizeof(text), "the destination square m%d_%d is not in %s (status %d): make it first",
                answer->squares[s][0], answer->squares[s][1], input.target_name, (int)status);
            imp_refuse(answer, EDITOR_HOST_REFUSED, TORIRSMAPED_IMPORT_P_REQUEST, text);
            goto done;
        }
    }

    if( request->features & (TORIRSMAPED_IMPORT_F_NPCS | TORIRSMAPED_IMPORT_F_OBJS) )
    {
        ToriRSMapEdImport_SpawnsRead(maped->content_dir, source, request->x0, request->z0, request->x1, request->z1,
            request->levels, NULL, &source_spawns);
        import_target_spawns(maped, target, answer, request->x0 + request->dx, request->z0 + request->dz,
            request->x1 + request->dx, request->z1 + request->dz, request->levels, &target_spawns);
    }
    input.source_spawns = &source_spawns;
    input.target_spawns = &target_spawns;

    record_count = ToriRSMapEdImport_Collect(
        &input, records, records_max, underlays, &underlay_count, overlays, &overlay_count, 512);
    for( int i = 0; i < record_count; i++ )
    {
        struct ToriRSMapEdImportRecord* r = &records[i];
        if( r->type == TORIRSMAPED_IMPORT_T_LOC )
        {
            const char* name = ToriRSMapEdImport_WorldName(source, r->type, r->source_id);
            snprintf(r->name, sizeof(r->name), "%s", name ? name : "");
            r->target_id = name ? ToriRSMapEdImport_WorldId(target, r->type, name) : -1;
            if( !name && ToriRSMapEdImport_WorldName(target, r->type, r->source_id) == NULL )
                r->target_id = -1;
        }
        else
        {
            r->source_id = ToriRSMapEdImport_WorldId(source, r->type, r->name);
            r->target_id = ToriRSMapEdImport_WorldId(target, r->type, r->name);
        }
    }
    ToriRSMapEdImport_RecordsRead(maped->content_dir, source, 1, records, record_count);
    ToriRSMapEdImport_RecordsRead(maped->content_dir, target, 0, records, record_count);
    for( int i = 0; i < record_count; i++ )
    {
        /* A loc id the source's tables do not name (a tree without name
         * tables, a test's): the same id in both is the same record. */
        if( records[i].type == TORIRSMAPED_IMPORT_T_LOC && !records[i].name[0] )
        {
            snprintf(records[i].name, sizeof(records[i].name), "loc_%lld", (long long)records[i].source_id);
            records[i].target_id = records[i].source_id;
            records[i].target_hash = records[i].source_hash;
        }
    }
    ToriRSMapEdImport_RecordsDecide(request, records, record_count);
    for( int i = 0; i < underlay_count; i++ )
    {
        const char* s = ToriRSMapEdImport_WorldName(source, TORIRSMAPED_IMPORT_T_UNDERLAY, underlays[i]);
        const char* t = ToriRSMapEdImport_WorldName(target, TORIRSMAPED_IMPORT_T_UNDERLAY, underlays[i]);
        if( s && (!t || strcmp(s, t) != 0) )
            missing_u[missing_u_count++] = underlays[i];
    }
    for( int i = 0; i < overlay_count; i++ )
    {
        const char* s = ToriRSMapEdImport_WorldName(source, TORIRSMAPED_IMPORT_T_OVERLAY, overlays[i]);
        const char* t = ToriRSMapEdImport_WorldName(target, TORIRSMAPED_IMPORT_T_OVERLAY, overlays[i]);
        if( s && (!t || strcmp(s, t) != 0) )
            missing_o[missing_o_count++] = overlays[i];
    }
    input.records = records;
    input.record_count = record_count;
    input.missing_underlays = missing_u;
    input.missing_underlay_count = missing_u_count;
    input.missing_overlays = missing_o;
    input.missing_overlay_count = missing_o_count;

    {
        char why[TORIRSMAPED_IMPORT_TEXT_MAX];
        if( !import_plan_copies(maped, world[0] ? world : input.target_name, records, record_count, cmds, why,
                sizeof(why)) )
        {
            imp_refuse(answer, EDITOR_HOST_REFUSED, TORIRSMAPED_IMPORT_P_RECORD_MISSING, why);
            goto done;
        }
    }
    ok = ToriRSMapEdImport_Plan(&input, answer, cmds);
    answer->commands = (uint32_t)cmds->count;

done:
    for( int i = 0; i < source_side.count; i++ )
    {
        Editor_SquareFree(source_side.squares[i]);
        ToriMem_Free(ToriMem_Editor(), source_side.squares[i]);
    }
    for( int i = 0; i < records_max; i++ )
        ToriRSMapEdImport_RecordFree(&records[i]);
    ToriMem_Free(ToriMem_Editor(), records);
    ToriRSMapEdImport_SpawnsFree(&source_spawns);
    ToriRSMapEdImport_SpawnsFree(&target_spawns);
    ToriRSMapEdImport_WorldFree(source);
    ToriRSMapEdImport_WorldFree(target);
    ToriMem_Free(ToriMem_Editor(), source);
    ToriMem_Free(ToriMem_Editor(), target);
    return ok;
}

/** OP_WORLDS: every pack/<name>/ holding pack_revconfig_<name>.ini, sorted;
 *  a labelled revision is marked (a fine source, never a target). */
static void
import_list_worlds(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdImportAnswer* answer)
{
    char dir_path[1200];
    DIR* dir;
    struct dirent* entry;

    snprintf(dir_path, sizeof(dir_path), "%s/pack", maped->content_dir);
    dir = opendir(dir_path);
    answer->world_count = 0;
    while( dir && (entry = readdir(dir)) != NULL && answer->world_count < TORIRSMAPED_IMPORT_WORLDS_MAX )
    {
        char ini[1600];
        struct stat st;
        if( entry->d_name[0] == '.' || strlen(entry->d_name) >= TORIRSMAPED_IMPORT_WORLD_MAX )
            continue;
        snprintf(ini, sizeof(ini), "%s/%s/pack_revconfig_%s.ini", dir_path, entry->d_name, entry->d_name);
        if( stat(ini, &st) != 0 )
            continue;
        snprintf(answer->worlds[answer->world_count], sizeof(answer->worlds[0]), "%s", entry->d_name);
        answer->world_frozen[answer->world_count] = (uint8_t)Editor_AllocIsLabelledRevision(entry->d_name);
        answer->world_count++;
    }
    if( dir )
        closedir(dir);
    for( int i = 1; i < answer->world_count; i++ )
        for( int j = i; j > 0 && strcmp(answer->worlds[j - 1], answer->worlds[j]) > 0; j-- )
        {
            char t[TORIRSMAPED_IMPORT_WORLD_MAX];
            uint8_t f = answer->world_frozen[j - 1];
            memcpy(t, answer->worlds[j - 1], sizeof(t));
            memcpy(answer->worlds[j - 1], answer->worlds[j], sizeof(t));
            memcpy(answer->worlds[j], t, sizeof(t));
            answer->world_frozen[j - 1] = answer->world_frozen[j];
            answer->world_frozen[j] = f;
        }
    snprintf(answer->sentence, sizeof(answer->sentence), "Import: %d world%s to import from", answer->world_count,
        answer->world_count == 1 ? "" : "s");
}

static void
handle_import(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdImportRequest* request = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*request));
    struct ToriRSMapEdImportAnswer* answer = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*answer));
    struct ToriRSMapEdImportCmds cmds;
    int ok;

    assert(request);
    assert(answer);
    memset(&cmds, 0, sizeof(cmds));
    if( !ToriRSMapEdImport_RequestDecode(body, length, request) )
    {
        session->alive = 0;
        goto out;
    }
    answer->op = request->op;
    if( request->op == TORIRSMAPED_IMPORT_OP_WORLDS )
    {
        import_list_worlds(maped, answer);
        import_answer_send(session, answer);
        goto out;
    }
    if( request->op != TORIRSMAPED_IMPORT_OP_PLAN && request->op != TORIRSMAPED_IMPORT_OP_APPLY )
    {
        imp_refuse(answer, EDITOR_HOST_UNSUPPORTED, TORIRSMAPED_IMPORT_P_REQUEST, "unknown import op");
        import_answer_send(session, answer);
        goto out;
    }
    if( request->op == TORIRSMAPED_IMPORT_OP_APPLY && !maped->writable )
    {
        imp_refuse(answer, EDITOR_HOST_LOCKED, TORIRSMAPED_IMPORT_P_REQUEST, maped->read_only_reason);
        import_answer_send(session, answer);
        goto out;
    }
    ok = import_compute(maped, request, answer, &cmds);
    if( ok && request->op == TORIRSMAPED_IMPORT_OP_APPLY )
    {
        if( request->plan_hash != 0 && request->plan_hash != answer->plan_hash )
        {
            imp_refuse(answer, EDITOR_HOST_REFUSED, TORIRSMAPED_IMPORT_P_REQUEST,
                "the plan changed since it was shown (something was edited): look at the new plan and confirm again");
        }
        else if( cmds.count == 0 )
        {
            snprintf(answer->sentence, sizeof(answer->sentence), "Import: nothing to change (the destination already "
                                                                 "holds what the chunk has)");
        }
        else
        {
            /* One undo step, whatever stroke a client has open. Each command
             * was planned against the document as it stands, so each
             * applies; one that does not is a planner bug, and the asserts
             * in server_command say so here rather than leaving half an
             * import. */
            int const was_in_stroke = maped->undo.in_stroke;
            uint32_t applied = 0;

            if( was_in_stroke )
                Editor_UndoStrokeEnd(&maped->undo);
            Editor_UndoStrokeBegin(&maped->undo);
            for( int i = 0; i < cmds.count; i++ )
            {
                server_command(maped, &cmds.commands[i]);
                applied++;
            }
            Editor_UndoStrokeEnd(&maped->undo);
            if( was_in_stroke )
                Editor_UndoStrokeBegin(&maped->undo);
            answer->commands = applied;
            {
                char const* plan_sentence = strchr(answer->sentence, ':');
                char sentence[TORIRSMAPED_IMPORT_SENTENCE_MAX];
                snprintf(sentence, sizeof(sentence), "Imported from %s%s (%u edits, one undo step: Undo reverts it)",
                    request->source, plan_sentence ? plan_sentence : "", applied);
                snprintf(answer->sentence, sizeof(answer->sentence), "%s", sentence);
            }
            TORIRS_LOG("torirsmaped: %s\n", answer->sentence);
        }
    }
    import_answer_send(session, answer);
out:
    ToriRSMapEdImport_CmdsFree(&cmds);
    ToriMem_Free(ToriMem_Editor(), request);
    ToriMem_Free(ToriMem_Editor(), answer);
}
