/**
 * Import a chunk, the pure parts (torirsmaped/torirs_maped_import.h): the
 * planner on squares and spawn rows built here, and the world reader on a
 * small tree written under the scratch folder.
 *
 *   rectangle and zone cutting   tiles and locs outside the rectangle stay out;
 *                                a loc belongs to its origin tile
 *   offset mapping               whole zones move tiles, locs and rows across
 *                                a square boundary; a part-zone offset is refused
 *   straddling locs              a 2x2 centrepiece at the edge comes whole and
 *                                is counted
 *   merge rules                  REPLACE removes (edited rows deleted, others
 *                                suppressed), ADD keeps and drops duplicates
 *                                and taken (level, tile, shape) keys
 *   records                      missing -> copy (remapped id) or skip;
 *                                differs -> keep (target id) or skip; the
 *                                request's default narrowed to what is allowed
 *   floors                       a floor the target lacks keeps the target's
 *   refusals                     frozen target, too large, no level
 *   the codec                    a request and an answer round-trip
 *   the world reader             5_maps.pack, name tables, record blocks,
 *                                spawns with a suppression applied
 *
 * argv: <scratch-dir>
 */

#include "mem/torirs_mem.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_spawn.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_import.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

/* ---- squares the planner reads ------------------------------------------- */

struct side
{
    int count;
    int keys[8];
    struct Editor_Square* squares[8];
};

static const struct Editor_Square*
side_square(
    void* ctx,
    int map_x,
    int map_z)
{
    struct side* side = ctx;
    for( int i = 0; i < side->count; i++ )
        if( side->keys[i] == ((map_x << 8) | map_z) )
            return side->squares[i];
    return NULL;
}

static struct Editor_Square*
side_add(
    struct side* side,
    int map_x,
    int map_z)
{
    struct Editor_Square* square = calloc(1, sizeof(*square));
    if( !square )
        abort();
    Editor_SquareInit(square, map_x, map_z);
    square->loaded = 1;
    side->keys[side->count] = (map_x << 8) | map_z;
    side->squares[side->count++] = square;
    return square;
}

static void
side_free(struct side* side)
{
    for( int i = 0; i < side->count; i++ )
    {
        Editor_SquareFree(side->squares[i]);
        free(side->squares[i]);
    }
    side->count = 0;
}

static void
loc_add(
    struct Editor_Square* square,
    int id,
    int shape,
    int rotation,
    int level,
    int x,
    int z)
{
    struct Editor_Loc loc = { id, shape, rotation, level, x, z };
    Editor_SquareLocInsert(square, &loc);
}

static void
row_add(
    struct ToriRSMapEdImportSpawns* spawns,
    const char* name,
    int is_obj,
    int x,
    int z,
    int level,
    int edited)
{
    spawns->rows = realloc(spawns->rows, (size_t)(spawns->count + 1) * sizeof(*spawns->rows));
    if( !spawns->rows )
        abort();
    memset(&spawns->rows[spawns->count], 0, sizeof(spawns->rows[0]));
    snprintf(spawns->rows[spawns->count].row.name, sizeof(spawns->rows[0].row.name), "%s", name);
    spawns->rows[spawns->count].row.is_obj = is_obj;
    spawns->rows[spawns->count].row.abs_x = x;
    spawns->rows[spawns->count].row.abs_z = z;
    spawns->rows[spawns->count].row.level = level;
    spawns->rows[spawns->count].row.count = 1;
    spawns->rows[spawns->count].edited = edited;
    spawns->count++;
    spawns->capacity = spawns->count;
}

static int
count_cmds(
    const struct ToriRSMapEdImportCmds* cmds,
    enum Editor_CmdKind kind,
    int has_after)
{
    int n = 0;
    for( int i = 0; i < cmds->count; i++ )
        if( cmds->commands[i].kind == kind && cmds->commands[i].has_after == has_after )
            n++;
    return n;
}

static const struct ToriRSMapEdImportCount*
count_of(
    const struct ToriRSMapEdImportAnswer* answer,
    uint32_t feature)
{
    for( int i = 0; i < answer->count_count; i++ )
        if( answer->counts[i].feature == feature )
            return &answer->counts[i];
    return NULL;
}

static const struct ToriRSMapEdImportProblem*
problem_of(
    const struct ToriRSMapEdImportAnswer* answer,
    uint32_t kind,
    const char* name)
{
    for( int i = 0; i < answer->problem_count; i++ )
        if( answer->problems[i].kind == kind && (!name || strcmp(answer->problems[i].name, name) == 0) )
            return &answer->problems[i];
    return NULL;
}

static void
request_init(
    struct ToriRSMapEdImportRequest* request,
    int x0,
    int z0,
    int x1,
    int z1,
    uint32_t features)
{
    memset(request, 0, sizeof(*request));
    request->op = TORIRSMAPED_IMPORT_OP_PLAN;
    snprintf(request->source, sizeof(request->source), "wb");
    request->x0 = x0;
    request->z0 = z0;
    request->x1 = x1;
    request->z1 = z1;
    request->levels = 1;
    request->features = features;
    request->record_default = TORIRSMAPED_IMPORT_COPY;
}

static struct ToriRSMapEdImportRecord
record_make(
    enum ToriRSMapEdImportType type,
    const char* name,
    int64_t source_id,
    int64_t target_id,
    uint32_t source_hash,
    uint32_t target_hash)
{
    struct ToriRSMapEdImportRecord r;
    memset(&r, 0, sizeof(r));
    r.type = type;
    snprintf(r.name, sizeof(r.name), "%s", name);
    r.source_id = source_id;
    r.target_id = target_id;
    r.source_hash = source_hash;
    r.target_hash = target_hash;
    r.source_text = NULL;
    r.width = 1;
    r.length = 1;
    r.copied_id = -1;
    return r;
}

/** Tiles and locs: the rectangle cuts, the offset moves, REPLACE and ADD. */
static void
test_cut_and_offset(void)
{
    struct side source = { 0 };
    struct side target = { 0 };
    struct Editor_Square* s = side_add(&source, 50, 50);
    struct Editor_Square* t1 = side_add(&target, 50, 50);
    struct Editor_Square* t2 = side_add(&target, 50, 51);
    struct ToriRSMapEdImportRequest request;
    struct ToriRSMapEdImportInput input;
    struct ToriRSMapEdImportAnswer* answer = calloc(1, sizeof(*answer));
    struct ToriRSMapEdImportCmds cmds;
    struct ToriRSMapEdImportRecord records[3];
    int ok;

    if( !answer )
        abort();
    (void)t1;
    /* Heights on the first zone of m50_50 (8x8 tiles), and one tile just past
     * it that must not come. */
    for( int z = 0; z < 9; z++ )
        for( int x = 0; x < 9; x++ )
        {
            s->tiles[Editor_TileIndex(x, z, 0)].has_height = 1;
            s->tiles[Editor_TileIndex(x, z, 0)].height = (uint8_t)(10 + x);
        }
    /* Locs: id 1 inside, id 2 (a 2x2 centrepiece) at the zone's corner tile
     * (7, 7): its origin is inside, its footprint is not; id 3 outside. */
    loc_add(s, 1, 10, 0, 0, 2, 3);
    loc_add(s, 2, 10, 0, 0, 7, 7);
    loc_add(s, 3, 10, 0, 0, 8, 1);
    /* The target's square north (m50_51) already has a loc where the zone
     * lands, and another the import moves over exactly. */
    loc_add(t2, 9, 10, 0, 0, 5, 5);
    loc_add(t2, 1, 10, 0, 0, 2, 3);

    records[0] = record_make(TORIRSMAPED_IMPORT_T_LOC, "barrel", 1, 1, 7, 7);
    records[1] = record_make(TORIRSMAPED_IMPORT_T_LOC, "fountain", 2, 2, 8, 8);
    records[1].width = 2;
    records[1].length = 2;
    records[2] = record_make(TORIRSMAPED_IMPORT_T_LOC, "statue", 3, 3, 9, 9);

    request_init(&request, 3200, 3200, 3208, 3208, TORIRSMAPED_IMPORT_F_HEIGHTS | TORIRSMAPED_IMPORT_F_LOCS);
    request.dz = 64; /* a whole square north: m50_51 */
    memset(&input, 0, sizeof(input));
    input.request = &request;
    input.source_square = side_square;
    input.source_ctx = &source;
    input.target_square = side_square;
    input.target_ctx = &target;
    input.records = records;
    input.record_count = 3;
    input.target_name = "wa";
    ToriRSMapEdImport_RecordsDecide(&request, records, 3);

    memset(&cmds, 0, sizeof(cmds));
    ok = ToriRSMapEdImport_Plan(&input, answer, &cmds);
    check(ok, "cut: the plan can apply");
    check(answer->square_count == 1 && answer->squares[0][0] == 50 && answer->squares[0][1] == 51,
        "offset: the zone lands in m50_51 only");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_HEIGHTS) && count_of(answer, TORIRSMAPED_IMPORT_F_HEIGHTS)->replaced == 64,
        "cut: 64 tiles of heights (the 9th row and column stay out)");
    check(count_cmds(&cmds, EDITOR_CMD_TILE, 1) == 64, "cut: 64 TILE commands");
    {
        int on_target = 1;
        for( int i = 0; i < cmds.count; i++ )
            if( cmds.commands[i].kind == EDITOR_CMD_TILE && strcmp(cmds.commands[i].doc_key, "m50_51") != 0 )
                on_target = 0;
        check(on_target, "offset: every TILE command edits m50_51");
    }
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 1, "replace: one loc added (fountain; barrel is already there)");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->removed == 1, "replace: the target's loc 9 is removed");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_STRADDLE, NULL) && problem_of(answer, TORIRSMAPED_IMPORT_P_STRADDLE, NULL)->count == 1,
        "straddle: the 2x2 fountain at the corner is counted");
    {
        int fountain = 0;
        int statue = 0;
        for( int i = 0; i < cmds.count; i++ )
        {
            const struct Editor_Cmd* c = &cmds.commands[i];
            if( c->kind == EDITOR_CMD_LOC && c->has_after && c->u.loc.after.loc_id == 2 && c->u.loc.after.x == 7
                && c->u.loc.after.z == 7 && strcmp(c->doc_key, "m50_51") == 0 )
                fountain = 1;
            if( c->kind == EDITOR_CMD_LOC && c->has_after && c->u.loc.after.loc_id == 3 )
                statue = 1;
        }
        check(fountain, "straddle: the fountain comes whole, at its origin (7, 7) of m50_51");
        check(!statue, "cut: a loc whose origin is outside the rectangle stays out");
    }
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_OVERLAP, "") != NULL, "overlap: the destination's locs are reported");
    {
        uint32_t const hash = answer->plan_hash;
        struct ToriRSMapEdImportCmds again;
        memset(&again, 0, sizeof(again));
        (void)ToriRSMapEdImport_Plan(&input, answer, &again);
        check(answer->plan_hash == hash && hash != 0, "hash: the same input plans the same hash");
        ToriRSMapEdImport_CmdsFree(&again);
    }

    /* ADD: the target's loc 9 stays; the barrel is a duplicate. */
    ToriRSMapEdImport_CmdsFree(&cmds);
    request.add = TORIRSMAPED_IMPORT_F_LOCS;
    request.features = TORIRSMAPED_IMPORT_F_LOCS;
    (void)ToriRSMapEdImport_Plan(&input, answer, &cmds);
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->removed == 0, "add: nothing removed");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 1, "add: the fountain added");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->dropped == 1, "add: the duplicate barrel dropped");
    /* ADD onto a taken (level, tile, shape): the target's stays. */
    loc_add(t2, 5, 10, 1, 0, 7, 7);
    ToriRSMapEdImport_CmdsFree(&cmds);
    (void)ToriRSMapEdImport_Plan(&input, answer, &cmds);
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 0 && count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->dropped == 2,
        "add: a taken (level, tile, shape) drops the incoming fountain");

    /* Refusals. */
    ToriRSMapEdImport_CmdsFree(&cmds);
    request.dz = 60;
    check(!ToriRSMapEdImport_Plan(&input, answer, &cmds) && answer->status == 5,
        "offset: 60 tiles (not whole zones) is refused");
    request.dz = 64;
    request.levels = 0;
    check(!ToriRSMapEdImport_Plan(&input, answer, &cmds), "levels: no level is refused");
    request.levels = 1;
    request.x1 = request.x0 + 300;
    check(!ToriRSMapEdImport_Plan(&input, answer, &cmds), "size: 300 tiles a side is refused");
    request.x1 = 3208;
    input.target_frozen = 1;
    input.target_name = "osrs243";
    check(!ToriRSMapEdImport_Plan(&input, answer, &cmds) && answer->status == 8
              && problem_of(answer, TORIRSMAPED_IMPORT_P_FROZEN, NULL),
        "frozen: a labelled revision as target is refused (FROZEN)");
    check(strstr(answer->sentence, "osrs243") != NULL, "frozen: the sentence names the revision");

    ToriRSMapEdImport_CmdsFree(&cmds);
    side_free(&source);
    side_free(&target);
    free(answer);
}

/** Records: missing -> copy / skip, differs -> keep / skip; floors. */
static void
test_records(void)
{
    struct side source = { 0 };
    struct side target = { 0 };
    struct Editor_Square* s = side_add(&source, 50, 50);
    struct ToriRSMapEdImportRequest request;
    struct ToriRSMapEdImportInput input;
    struct ToriRSMapEdImportAnswer* answer = calloc(1, sizeof(*answer));
    struct ToriRSMapEdImportCmds cmds;
    struct ToriRSMapEdImportRecord records[4];
    struct ToriRSMapEdImportSpawns source_rows = { 0 };
    struct ToriRSMapEdImportSpawns target_rows = { 0 };
    char text[] = "[wb_fountain]\nname=Fountain\n";
    int missing_underlay[1] = { 50 };

    if( !answer )
        abort();
    (void)side_add(&target, 50, 50);
    loc_add(s, 100, 10, 0, 0, 1, 1); /* wb_fountain: missing in the target */
    loc_add(s, 2, 10, 0, 0, 2, 2);   /* table: differs, target numbers it 2 too */
    s->tiles[Editor_TileIndex(0, 0, 0)].underlay_id = 51; /* record 50: missing */
    s->tiles[Editor_TileIndex(1, 0, 0)].underlay_id = 5;
    row_add(&source_rows, "wb_guard", 0, 3201, 3201, 0, 0);
    row_add(&source_rows, "goblin", 0, 3202, 3202, 0, 0);
    row_add(&target_rows, "cow", 0, 3203, 3203, 0, 0);  /* a dump row: suppressed */
    row_add(&target_rows, "imp", 0, 3204, 3204, 0, 1);  /* the world's own: deleted */
    row_add(&target_rows, "rat", 0, 3300, 3204, 0, 0);  /* outside: kept */

    records[0] = record_make(TORIRSMAPED_IMPORT_T_LOC, "wb_fountain", 100, -1, 11, 0);
    records[0].source_text = text;
    records[1] = record_make(TORIRSMAPED_IMPORT_T_LOC, "table", 2, 2, 12, 13);
    records[2] = record_make(TORIRSMAPED_IMPORT_T_NPC, "wb_guard", 100, -1, 14, 0);
    records[3] = record_make(TORIRSMAPED_IMPORT_T_NPC, "goblin", 1, 1, 15, 15);

    request_init(&request, 3200, 3200, 3264, 3264, TORIRSMAPED_IMPORT_F_ALL);
    memset(&input, 0, sizeof(input));
    input.request = &request;
    input.source_square = side_square;
    input.source_ctx = &source;
    input.target_square = side_square;
    input.target_ctx = &target;
    input.source_spawns = &source_rows;
    input.target_spawns = &target_rows;
    input.records = records;
    input.record_count = 4;
    input.missing_underlays = missing_underlay;
    input.missing_underlay_count = 1;
    input.target_name = "wa";

    /* Default copy: the missing loc copies (an id the caller gives it), the
     * differing one narrows to keep; wb_guard has no block to copy: skip. */
    ToriRSMapEdImport_RecordsDecide(&request, records, 4);
    check(records[0].choice == TORIRSMAPED_IMPORT_COPY, "missing: copy is the default");
    check(records[1].choice == TORIRSMAPED_IMPORT_KEEP, "differs: copy narrows to keep");
    check(records[2].choice == TORIRSMAPED_IMPORT_SKIP, "missing with no block: skip only");
    records[0].copied_id = 65000;
    memset(&cmds, 0, sizeof(cmds));
    check(ToriRSMapEdImport_Plan(&input, answer, &cmds), "records: the plan can apply");
    {
        int copied = 0;
        int kept = 0;
        for( int i = 0; i < cmds.count; i++ )
        {
            const struct Editor_Cmd* c = &cmds.commands[i];
            if( c->kind == EDITOR_CMD_LOC && c->has_after && c->u.loc.after.loc_id == 65000 )
                copied = 1;
            if( c->kind == EDITOR_CMD_LOC && c->has_after && c->u.loc.after.loc_id == 2 )
                kept = 1;
        }
        check(copied, "copy: the fountain is placed with the copied record's id");
        check(kept, "keep: the table is placed with the target's id");
    }
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")->allowed == 5,
        "missing: the problem offers copy and skip");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_DIFFERS, "table")
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_DIFFERS, "table")->allowed == 6,
        "differs: the problem offers keep and skip");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->added == 1, "npcs: goblin arrives, wb_guard is skipped");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->dropped == 1, "npcs: wb_guard counted as dropped");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->removed == 2, "replace: two target rows in the square go");
    check(count_cmds(&cmds, EDITOR_CMD_SPAWN_SUPPRESS, 1) == 1, "replace: the dump's cow is hidden by a suppression row");
    {
        int imp_deleted = 0;
        for( int i = 0; i < cmds.count; i++ )
            if( cmds.commands[i].kind == EDITOR_CMD_SPAWN && cmds.commands[i].has_before
                && strcmp(cmds.commands[i].u.spawn.name, "imp") == 0 )
                imp_deleted = 1;
        check(imp_deleted, "replace: the world's own imp row is deleted");
    }
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_FLOOR_MISSING, NULL) != NULL, "floors: the missing underlay is reported");
    {
        int kept_floor = 1;
        int took_floor = 0;
        for( int i = 0; i < cmds.count; i++ )
        {
            const struct Editor_Cmd* c = &cmds.commands[i];
            if( c->kind != EDITOR_CMD_TILE )
                continue;
            if( c->u.tile.x == 0 && c->u.tile.z == 0 && c->u.tile.after.underlay_id != 0 )
                kept_floor = 0;
            if( c->u.tile.x == 1 && c->u.tile.z == 0 && c->u.tile.after.underlay_id == 5 )
                took_floor = 1;
        }
        check(kept_floor, "floors: the tile with the missing underlay keeps the target's");
        check(took_floor, "floors: a known underlay comes");
    }

    /* Skip everything that is a problem. */
    request.record_default = TORIRSMAPED_IMPORT_SKIP;
    ToriRSMapEdImport_RecordsDecide(&request, records, 4);
    ToriRSMapEdImport_CmdsFree(&cmds);
    (void)ToriRSMapEdImport_Plan(&input, answer, &cmds);
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 0 && count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->dropped == 2,
        "skip: both problem locs are left out");
    /* A row of its own overrides the default. */
    request.choice_count = 1;
    snprintf(request.choices[0].type, sizeof(request.choices[0].type), "loc");
    snprintf(request.choices[0].name, sizeof(request.choices[0].name), "table");
    request.choices[0].choice = TORIRSMAPED_IMPORT_KEEP;
    ToriRSMapEdImport_RecordsDecide(&request, records, 4);
    check(records[1].choice == TORIRSMAPED_IMPORT_KEEP && records[0].choice == TORIRSMAPED_IMPORT_SKIP,
        "choices: a named row overrides the default");

    /* ADD for spawns: the target's rows stay, a duplicate is dropped. */
    request.add = TORIRSMAPED_IMPORT_F_NPCS;
    row_add(&target_rows, "goblin", 0, 3202, 3202, 0, 0);
    ToriRSMapEdImport_CmdsFree(&cmds);
    (void)ToriRSMapEdImport_Plan(&input, answer, &cmds);
    check(count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->removed == 0 && count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->added == 0,
        "add: nothing removed; the goblin is already there");

    /* The codec round-trips both frames. */
    {
        struct ToriRSMapEdBuf buf;
        struct ToriRSMapEdImportRequest back;
        struct ToriRSMapEdImportAnswer* decoded = calloc(1, sizeof(*decoded));
        char line[4096];
        if( !decoded )
            abort();
        memset(&buf, 0, sizeof(buf));
        request.dx = -8;
        ToriRSMapEdImport_RequestEncode(&buf, &request);
        check(ToriRSMapEdImport_RequestDecode(ToriRSMapEd_BufPeek(&buf), (uint32_t)ToriRSMapEd_BufAvailable(&buf), &back)
                  && back.dx == -8 && back.choice_count == 1 && strcmp(back.choices[0].name, "table") == 0
                  && back.features == request.features,
            "codec: the request round-trips");
        ToriRSMapEd_BufFree(&buf);
        memset(&buf, 0, sizeof(buf));
        ToriRSMapEdImport_AnswerEncode(&buf, answer);
        check(ToriRSMapEdImport_AnswerDecode(ToriRSMapEd_BufPeek(&buf), (uint32_t)ToriRSMapEd_BufAvailable(&buf), decoded)
                  && decoded->problem_count == answer->problem_count && decoded->plan_hash == answer->plan_hash
                  && strcmp(decoded->sentence, answer->sentence) == 0,
            "codec: the answer round-trips");
        ToriRSMapEdImport_AnswerText(decoded, line, sizeof(line));
        check(strstr(line, "record differs loc:table") != NULL, "text: the plan's text names the problem");
        ToriRSMapEd_BufFree(&buf);
        free(decoded);
    }

    ToriRSMapEdImport_CmdsFree(&cmds);
    free(source_rows.rows);
    free(target_rows.rows);
    side_free(&source);
    side_free(&target);
    free(answer);
}

/* ---- the world reader on a small tree ------------------------------------- */

static void
mkdir_p(const char* path)
{
    char buf[1400];
    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
#ifdef _WIN32
        (void)mkdir(buf);
#else
        (void)mkdir(buf, 0755);
#endif
        *p = '/';
    }
#ifdef _WIN32
    (void)mkdir(buf);
#else
    (void)mkdir(buf, 0755);
#endif
}

static void
put(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[1400];
    char dir[1400];
    char* slash;
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    if( slash )
    {
        *slash = '\0';
        mkdir_p(dir);
    }
    f = fopen(path, "wb");
    if( !f || fwrite(text, 1, strlen(text), f) != strlen(text) )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fclose(f);
}

static void
test_world_reader(const char* root)
{
    struct ToriRSMapEdImportWorld world;
    struct ToriRSMapEdImportRecord records[2];
    struct ToriRSMapEdImportSpawns rows = { 0 };

    /* Every file in the area, then the world, named by the worlds' lists. wb
     * has its own version of osrs243's table.loc (the whole record, with a
     * field the official one lacks), named in its list in that file's place. */
    put(root, "meta.ini", "[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243 wb wc\n");
    put(root, "scripts/base/osrs243/base.loc", "[door]\nname=Door\n");
    put(root, "scripts/base/osrs243/table.loc", "[table]\nname=Table\nwidth=2\nlength=3\n");
    put(root, "pack/osrs243/loc.pack", "1=door\n2=table\n");
    put(root, "scripts/fountains/wb/wb.loc", "// the world's own\n[wb_fountain]\nname=Fountain\r\n\r\n");
    put(root, "pack/wb/loc.pack", "// header\n1=door\n2=table\n100=wb_fountain\n");
    put(root, "scripts/base/wb/table.loc", "[table]\nname=Table\nwidth=2\nlength=3\nblockwalk=no\n");
    put(root, "pack/wb/pack_revconfig_wb.ini",
        "[pack]\nrevision = 243\n[sources]\ncontent = ../..\n[statements]\n");
    put(root, "pack/wb/loc.packsources",
        "// wb\nscripts/base/osrs243/base.loc\n// version of scripts/base/osrs243/table.loc\nscripts/base/wb/table.loc\n"
        "scripts/fountains/wb/wb.loc\n");
    put(root, "pack/wb/spawn.packsources",
        "// wb\nscripts/areas/area_a/wb/a.spawn\nscripts/areas/edited/wb/m50_50.spawn\n");
    put(root, "pack/wb/5_maps.pack", "; generated\n12850 = m50_50 file(\"wb/m50_50\")\n12851 = m50_51 file(\"osrs243/m50_51\")\n");
    put(root, "pack/wb/2_configs.client.pack", "6 = loc @ loc.pack\n");
    put(root, "scripts/areas/area_a/wb/a.spawn",
        "==== NPC ====\ngoblin 3201 3202 0\ncow 3203 3204 0\nrat 3400 3204 0\nimp 3205 3205 1\n");
    put(root, "scripts/areas/edited/wb/m50_50.spawn", "==== NPC ====\n-cow 3203 3204 0\n");

    ToriRSMapEdImport_WorldLoad(&world, root, "wb");
    check(world.readable, "reader: world wb is readable");
    check(!world.frozen, "reader: wb is not a labelled revision");
    check(world.spawn_file_count == 2, "reader: the spawn files its list names");
    check(ToriRSMapEdImport_WorldSquare(&world, 50, 50) && strcmp(ToriRSMapEdImport_WorldSquare(&world, 50, 50), "maps/wb/m50_50") == 0,
        "reader: m50_50 is the world's own file");
    check(ToriRSMapEdImport_WorldSquare(&world, 50, 51) && strcmp(ToriRSMapEdImport_WorldSquare(&world, 50, 51), "maps/osrs243/m50_51") == 0,
        "reader: m50_51 is taken from the base revision's folder");
    check(ToriRSMapEdImport_WorldSquare(&world, 49, 50) == NULL, "reader: a square it does not build is NULL");
    check(ToriRSMapEdImport_WorldName(&world, TORIRSMAPED_IMPORT_T_LOC, 100)
              && strcmp(ToriRSMapEdImport_WorldName(&world, TORIRSMAPED_IMPORT_T_LOC, 100), "wb_fountain") == 0,
        "reader: loc 100 is wb_fountain (the world's table)");
    check(ToriRSMapEdImport_WorldId(&world, TORIRSMAPED_IMPORT_T_LOC, "table") == 2, "reader: table is loc 2 (the index)");

    records[0] = record_make(TORIRSMAPED_IMPORT_T_LOC, "table", 2, 2, 0, 0);
    records[1] = record_make(TORIRSMAPED_IMPORT_T_LOC, "wb_fountain", 100, -1, 0, 0);
    ToriRSMapEdImport_RecordsRead(root, &world, 1, records, 2);
    check(records[0].source_hash != 0 && records[0].width == 2 && records[0].length == 3,
        "reader: table's blocks are hashed, its size read");
    check(records[0].source_text && strstr(records[0].source_text, "name=Table") && strstr(records[0].source_text, "blockwalk=no"),
        "reader: the copy text is the whole record (every field its block states)");
    check(records[1].source_text && strstr(records[1].source_text, "[wb_fountain]") && !strchr(records[1].source_text, '\r')
              && !strstr(records[1].source_text, "//"),
        "reader: wb_fountain's block without CRs or comments");
    {
        uint32_t const wb_table = records[0].source_hash;
        struct ToriRSMapEdImportWorld bare;
        put(root, "pack/wc/pack_revconfig_wc.ini", "[sources]\ncontent = ../..\n");
        put(root, "pack/wc/loc.packsources", "// wc\nscripts/base/osrs243/base.loc\nscripts/base/osrs243/table.loc\n");
        put(root, "pack/wc/spawn.packsources", "// wc\n");
        put(root, "pack/wc/5_maps.pack", "12850 = m50_50 file(\"osrs243/m50_50\")\n");
        ToriRSMapEdImport_WorldLoad(&bare, root, "wc");
        records[0].target_hash = 0;
        ToriRSMapEdImport_RecordsRead(root, &bare, 0, records, 1);
        check(records[0].target_hash != 0 && records[0].target_hash != wb_table,
            "reader: a world with the official table.loc hashes table differently");
        ToriRSMapEdImport_WorldFree(&bare);
    }
    ToriMem_Free(ToriMem_Editor(), records[0].source_text);
    ToriMem_Free(ToriMem_Editor(), records[1].source_text);

    ToriRSMapEdImport_SpawnsRead(root, &world, 3200, 3200, 3264, 3264, 1, NULL, &rows);
    {
        int goblin = 0;
        int cow = 0;
        for( int i = 0; i < rows.count; i++ )
        {
            goblin += strcmp(rows.rows[i].row.name, "goblin") == 0;
            cow += strcmp(rows.rows[i].row.name, "cow") == 0;
        }
        check(rows.count == 1 && goblin == 1 && cow == 0,
            "reader: spawns in the rectangle on level 0, the cow hidden by the edited file's suppression");
    }
    ToriRSMapEdImport_SpawnsFree(&rows);

    {
        struct ToriRSMapEdImportWorld missing;
        ToriRSMapEdImport_WorldLoad(&missing, root, "nope");
        check(!missing.readable && strstr(missing.why, "pack/nope/pack_revconfig_nope.ini"),
            "reader: a world that is not there says which file is missing");
        ToriRSMapEdImport_WorldFree(&missing);
        ToriRSMapEdImport_WorldLoad(&missing, root, "osrs1");
        check(missing.frozen, "reader: osrs1 is a labelled revision");
        ToriRSMapEdImport_WorldFree(&missing);
    }
    ToriRSMapEdImport_WorldFree(&world);
}

int
main(
    int argc,
    char** argv)
{
    if( argc != 2 )
    {
        fprintf(stderr, "usage: import_test <scratch-dir>\n");
        return 2;
    }
    check(ToriRSMapEdImport_SquareOf(3263) == 50 && ToriRSMapEdImport_SquareOf(3264) == 51 && ToriRSMapEdImport_SquareOf(0) == 0,
        "squares: tile to square");
    test_cut_and_offset();
    test_records();
    test_world_reader(argv[1]);
    printf("import_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
