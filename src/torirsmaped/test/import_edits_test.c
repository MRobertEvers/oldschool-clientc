/**
 * Import a chunk end to end (torirsmaped/torirs_maped_import.h), on an
 * embedded ToriRSMapEd over a scratch tree, through the real wire
 * (REQ_IMPORT / FACT_IMPORT) and the server's edit path:
 *
 *   the tree   revision osrs243 (labelled), target world wa (the server's),
 *              source world wb, whose square m50_50 is its own and which
 *              states records wa lacks (loc wb_fountain, npc wb_guard,
 *              underlay wb_sand) and one it states differently (loc table,
 *              wb's version of osrs243's table.loc). Every file in the area,
 *              then the world (scripts/<feature>/<world>/), named by the
 *              worlds' lists
 *   plan       counts per feature; the three record cases; the floor; the
 *              destination's spawns (a dump row and wa's own edited row)
 *   apply      one undo step; Save makes m50_50 wa's own, writes the copied
 *              records whole (every field the source's block states) in wa's
 *              own record files with their pinned ids, the spawn file's rows
 *              and its suppression; a fresh server re-reads what the plan said
 *   undo       Undo + Save gives every written file back byte for byte;
 *              Redo + Save brings the import back
 *   refusals   an APPLY whose plan hash is stale; a frozen target (osrs243)
 *
 * argv: <scratch-dir> (absolute)
 */

#include "editor/editor_alloc.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/editor_jm2.h"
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

static char*
slurp(
    const char* root,
    const char* relative)
{
    char path[1400];
    FILE* f;
    long size;
    char* data;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data || fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    return data;
}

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

static int
file_has(
    const char* root,
    const char* relative,
    const char* needle)
{
    char* data = slurp(root, relative);
    int const found = data && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static int
files_equal(
    const char* root,
    const char* a,
    const char* b)
{
    char* x = slurp(root, a);
    char* y = slurp(root, b);
    int const same = x && y && strcmp(x, y) == 0;
    free(x);
    free(y);
    return same;
}

/** Write a square's two halves in the editor's own emitted form, so a
 *  round trip is byte-exact. */
static void
put_square(
    const char* root,
    const char* stem,
    struct Editor_Square* square)
{
    char rel[300];
    size_t size;
    char* text;
    const char* bare = strrchr(stem, '/') + 1;

    size = Editor_Jm2Emit(square, NULL, 0);
    text = malloc(size + 1);
    if( !text )
        abort();
    Editor_Jm2Emit(square, text, size + 1);
    snprintf(rel, sizeof(rel), "%s.jm2", stem);
    put(root, rel, text);
    free(text);
    size = Editor_Jl2Emit(square, NULL, 0);
    text = malloc(size + 1);
    if( !text )
        abort();
    Editor_Jl2Emit(square, text, size + 1);
    snprintf(rel, sizeof(rel), "%s.jl2", stem);
    put(root, rel, text);
    free(text);
    {
        char filepack[200];
        snprintf(filepack, sizeof(filepack), "0=%s.jm2\n1=%s.jl2\n", bare, bare);
        snprintf(rel, sizeof(rel), "%s.filepack", stem);
        put(root, rel, filepack);
    }
}

static void
loc_add(
    struct Editor_Square* square,
    int id,
    int shape,
    int rotation,
    int x,
    int z)
{
    struct Editor_Loc loc = { id, shape, rotation, 0, x, z };
    Editor_SquareLocInsert(square, &loc);
}

static const char k_client_pack[] = "1 = underlay @ underlay.pack\n"
                                    "4 = overlay @ overlay.pack\n"
                                    "6 = loc @ loc.pack\n"
                                    "9 = npc @ npc.pack\n"
                                    "10 = obj @ obj.pack\n";

static void
make_tree(const char* root)
{
    struct Editor_Square* square = calloc(1, sizeof(*square));

    if( !square )
        abort();
    put(root, "meta.ini", "[cache]\nrev_name = osrs243\n[worlds]\nlist = osrs243 wa wb\n");
    /* The revision. */
    put(root, "scripts/base/osrs243/base.loc", "[door]\nname=Door\n\n[statue]\nname=Statue\n");
    put(root, "scripts/base/osrs243/table.loc", "[table]\nname=Table\n");
    put(root, "pack/osrs243/loc.pack", "1=door\n2=table\n3=statue\n");
    put(root, "scripts/base/osrs243/base.npc", "[goblin]\nname=Goblin\n\n[cow]\nname=Cow\n\n[imp]\nname=Imp\n");
    put(root, "pack/osrs243/npc.pack", "1=goblin\n2=cow\n3=imp\n");
    put(root, "scripts/base/osrs243/base.obj", "[coins]\nname=Coins\n");
    put(root, "pack/osrs243/obj.pack", "1=coins\n");
    put(root, "scripts/floors/osrs243/floors.underlay", "[grass]\ncolour=0x00FF00\n");
    put(root, "pack/osrs243/underlay.pack", "2=grass\n");
    put(root, "scripts/floors/osrs243/floors.overlay", "[water]\ncolour=0x0000FF\n");
    put(root, "pack/osrs243/overlay.pack", "0=water\n");
    put(root, "pack/osrs243/pack_revconfig_osrs243.ini", "[sources]\nrev = osrs243\n\n[statements]\n");
    /* Each world's record lists name every record file it builds. */
    put(root, "pack/osrs243/loc.packsources", "// osrs243\nscripts/base/osrs243/base.loc\nscripts/base/osrs243/table.loc\n");
    put(root, "pack/osrs243/npc.packsources", "// osrs243\nscripts/base/osrs243/base.npc\n");
    put(root, "pack/osrs243/obj.packsources", "// osrs243\nscripts/base/osrs243/base.obj\n");
    put(root, "pack/osrs243/underlay.packsources", "// osrs243\nscripts/floors/osrs243/floors.underlay\n");
    put(root, "pack/osrs243/overlay.packsources", "// osrs243\nscripts/floors/osrs243/floors.overlay\n");
    put(root, "pack/osrs243/spawn.packsources", "scripts/areas/area_a/osrs243/a.spawn\n");
    put(root, "pack/osrs243/5_maps.pack", "12850 = m50_50 file(\"osrs243/m50_50\")\n12851 = m50_51 file(\"osrs243/m50_51\")\n");
    put(root, "pack/osrs243/2_configs.client.pack", k_client_pack);
    /* m50_50 of the revision: grass, a statue in the first zone. */
    Editor_SquareInit(square, 50, 50);
    for( int z = 0; z < 16; z++ )
        for( int x = 0; x < 16; x++ )
        {
            square->tiles[Editor_TileIndex(x, z, 0)].has_height = 1;
            square->tiles[Editor_TileIndex(x, z, 0)].height = 5;
            square->tiles[Editor_TileIndex(x, z, 0)].underlay_id = 3;
        }
    loc_add(square, 3, 10, 0, 5, 1);
    loc_add(square, 1, 0, 0, 12, 12);
    put_square(root, "maps/osrs243/m50_50", square);
    Editor_SquareFree(square);
    Editor_SquareInit(square, 50, 51);
    square->tiles[Editor_TileIndex(0, 0, 0)].underlay_id = 3;
    put_square(root, "maps/osrs243/m50_51", square);
    Editor_SquareFree(square);
    put(root, "scripts/areas/area_a/osrs243/a.spawn", "==== NPC ====\ncow 3204 3204 0\n");

    /* The target world wa. */
    /* Its id tables restate every name it packs (pack/<world>/<type>.pack). */
    put(root, "pack/wa/loc.pack", "// wa's loc ids\n1=door\n2=table\n3=statue\n");
    put(root, "pack/wa/npc.pack", "// wa's npc ids\n1=goblin\n2=cow\n3=imp\n");
    put(root, "pack/wa/obj.pack", "1=coins\n");
    put(root, "pack/wa/underlay.pack", "// wa's underlay ids\n2=grass\n");
    put(root, "pack/wa/overlay.pack", "0=water\n");
    put(root, "pack/wa/pack_revconfig_wa.ini", "[sources]\nrev = osrs243\n\n[statements]\n");
    put(root, "pack/wa/loc.packsources", "// wa\nscripts/base/osrs243/base.loc\nscripts/base/osrs243/table.loc\n");
    put(root, "pack/wa/npc.packsources", "// wa\nscripts/base/osrs243/base.npc\n");
    put(root, "pack/wa/obj.packsources", "// wa\nscripts/base/osrs243/base.obj\n");
    put(root, "pack/wa/underlay.packsources", "// wa\nscripts/floors/osrs243/floors.underlay\n");
    put(root, "pack/wa/overlay.packsources", "// wa\nscripts/floors/osrs243/floors.overlay\n");
    put(root, "pack/wa/spawn.packsources",
        "scripts/areas/area_a/osrs243/a.spawn\nscripts/areas/edited/wa/m50_50.spawn\n");
    put(root, "pack/wa/5_maps.pack", "12850 = m50_50 file(\"osrs243/m50_50\")\n12851 = m50_51 file(\"osrs243/m50_51\")\n");
    put(root, "pack/wa/2_configs.client.pack", k_client_pack);
    /* wa's own edited row, in the editor's own column format (what every
     * edited file holds), so an undone delete puts back the same bytes. */
    {
        struct Editor_SpawnFile file;
        struct Editor_SpawnRow row;
        size_t size;
        char* text;

        Editor_SpawnInit(&file);
        memset(&row, 0, sizeof(row));
        snprintf(row.name, sizeof(row.name), "imp");
        row.abs_x = 3205;
        row.abs_z = 3205;
        row.count = 1;
        (void)Editor_SpawnInsert(&file, &row);
        size = Editor_SpawnEmit(&file, NULL, 0);
        text = malloc(size + 1);
        if( !text )
            abort();
        Editor_SpawnEmit(&file, text, size + 1);
        put(root, "scripts/areas/edited/wa/m50_50.spawn", text);
        free(text);
        Editor_SpawnFree(&file);
    }

    /* The source world wb: its own records, and its version of osrs243's
     * table.loc (the version note above its line; the list names it in place
     * of the official file). */
    put(root, "scripts/fountains/wb/wb.loc", "// wb's own locs\n[wb_fountain]\nname=Fountain\nwidth=2\nlength=2\n");
    put(root, "scripts/base/wb/table.loc", "[table]\nname=Old table\n");
    put(root, "pack/wb/loc.pack", "1=door\n2=table\n3=statue\n100=wb_fountain\n");
    /* wb_guard whole in its one home, client and server fields together: a
     * COPY brings every field. */
    put(root, "scripts/guards/wb/guards.npc", "[wb_guard]\nname=Guard\nhitpoints=42\nattack=7\n");
    put(root, "pack/wb/npc.pack", "1=goblin\n2=cow\n3=imp\n100=wb_guard\n");
    put(root, "pack/wb/obj.pack", "1=coins\n");
    put(root, "pack/wb/overlay.pack", "0=water\n");
    put(root, "scripts/floors/wb/wb.underlay", "[wb_sand]\ncolour=0xC2B280\n");
    put(root, "pack/wb/underlay.pack", "2=grass\n50=wb_sand\n");
    put(root, "pack/wb/pack_revconfig_wb.ini", "[sources]\nrev = osrs243\n\n[statements]\n");
    put(root, "pack/wb/loc.packsources",
        "// wb\nscripts/base/osrs243/base.loc\n// version of scripts/base/osrs243/table.loc\nscripts/base/wb/table.loc\n"
        "scripts/fountains/wb/wb.loc\n");
    put(root, "pack/wb/npc.packsources", "// wb\nscripts/base/osrs243/base.npc\nscripts/guards/wb/guards.npc\n");
    put(root, "pack/wb/obj.packsources", "// wb\nscripts/base/osrs243/base.obj\n");
    put(root, "pack/wb/underlay.packsources", "// wb\nscripts/floors/osrs243/floors.underlay\nscripts/floors/wb/wb.underlay\n");
    put(root, "pack/wb/overlay.packsources", "// wb\nscripts/floors/osrs243/floors.overlay\n");
    put(root, "pack/wb/spawn.packsources", "scripts/areas/edited/wb/m50_50.spawn\n");
    put(root, "pack/wb/5_maps.pack", "12850 = m50_50 file(\"wb/m50_50\")\n12851 = m50_51 file(\"osrs243/m50_51\")\n");
    put(root, "pack/wb/2_configs.client.pack", k_client_pack);
    /* wb's m50_50: a raised zone of grass, one tile of wb_sand, a door, the
     * fountain and its own table. */
    Editor_SquareInit(square, 50, 50);
    for( int z = 0; z < 8; z++ )
        for( int x = 0; x < 8; x++ )
        {
            square->tiles[Editor_TileIndex(x, z, 0)].has_height = 1;
            square->tiles[Editor_TileIndex(x, z, 0)].height = 30;
            square->tiles[Editor_TileIndex(x, z, 0)].underlay_id = 3;
        }
    square->tiles[Editor_TileIndex(1, 1, 0)].underlay_id = 51;
    loc_add(square, 1, 0, 0, 2, 2);
    loc_add(square, 100, 10, 0, 4, 4);
    loc_add(square, 2, 10, 1, 6, 6);
    put_square(root, "maps/wb/m50_50", square);
    Editor_SquareFree(square);
    free(square);
    put(root, "scripts/areas/edited/wb/m50_50.spawn",
        "==== NPC ====\nwb_guard 3201 3203 0\ngoblin 3202 3203 0\n\n==== OBJ ====\ncoins 3203 3203 0 5\n");
}

static void
drain(struct EditorHost* host)
{
    struct EditorHostMapEdFacts sink;
    memset(&sink, 0, sizeof(sink));
    (void)Editor_HostMapEdDrainFacts(host, &sink);
}

/** One REQ_IMPORT through the host's ticket path, pumped to its answer. */
static int
import_request(
    struct EditorHost* host,
    const struct ToriRSMapEdImportRequest* request,
    struct ToriRSMapEdImportAnswer* out)
{
    struct ToriRSMapEdBuf buf;
    uint32_t ticket;
    enum EditorHost_RequestState state = EDITOR_HOST_REQUEST_PENDING;
    const uint8_t* body = NULL;
    uint32_t length = 0;
    int ok;

    memset(&buf, 0, sizeof(buf));
    ToriRSMapEdImport_RequestEncode(&buf, request);
    ticket = Editor_HostMapEdRequestBegin(
        host, TORIRSMAPED_REQ_IMPORT, ToriRSMapEd_BufPeek(&buf), (uint32_t)ToriRSMapEd_BufAvailable(&buf), 0);
    ToriRSMapEd_BufFree(&buf);
    for( int i = 0; i < 200000 && state == EDITOR_HOST_REQUEST_PENDING; i++ )
    {
        (void)Editor_HostMapEdPump(host);
        state = Editor_HostMapEdRequestPoll(host, ticket, &body, &length);
    }
    ok = ToriRSMapEdImport_AnswerDecode(state == EDITOR_HOST_REQUEST_DONE ? body : NULL, length, out);
    Editor_HostMapEdRequestRelease(host, ticket);
    drain(host);
    return ok;
}

static const struct ToriRSMapEdImportCount*
count_of(
    const struct ToriRSMapEdImportAnswer* answer,
    uint32_t feature)
{
    static const struct ToriRSMapEdImportCount none;
    for( int i = 0; i < answer->count_count; i++ )
        if( answer->counts[i].feature == feature )
            return &answer->counts[i];
    return &none;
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
request_zone(struct ToriRSMapEdImportRequest* request)
{
    memset(request, 0, sizeof(*request));
    request->op = TORIRSMAPED_IMPORT_OP_PLAN;
    snprintf(request->source, sizeof(request->source), "wb");
    request->x0 = 3200;
    request->z0 = 3200;
    request->x1 = 3208;
    request->z1 = 3208;
    request->levels = 1;
    request->features = TORIRSMAPED_IMPORT_F_ALL;
    request->record_default = TORIRSMAPED_IMPORT_COPY;
}

static void
print_answer(const struct ToriRSMapEdImportAnswer* answer)
{
    char text[8192];
    ToriRSMapEdImport_AnswerText(answer, text, sizeof(text));
    printf("%s", text);
}

static void
test_import(const char* root)
{
    struct EditorHost host;
    struct ToriRSMapEdImportRequest request;
    struct ToriRSMapEdImportAnswer* answer = calloc(1, sizeof(*answer));
    char* before_names;
    char* before_spawn;
    uint32_t hash;

    if( !answer )
        abort();
    Editor_AllocSetPackRevconfig("pack_revconfig_wa.ini");
    Editor_AllocSetActiveWorld(root);
    check(Editor_AllocActiveWorld() && strcmp(Editor_AllocActiveWorld(), "wa") == 0, "world: wa is the active world");
    check(Editor_HostOpenMapEdEmbed(&host, root, NULL) == 1, "server: the embedded server opens the tree");
    check((Editor_HostMapEdCapabilities(&host) & TORIRSMAPED_CAP_IMPORT) != 0, "server: HELLO offers CAP_IMPORT");
    before_names = slurp(root, "pack/wa/loc.pack");
    before_spawn = slurp(root, "scripts/areas/edited/wa/m50_50.spawn");

    /* OP_WORLDS: the server's own list, for a window with no tree. */
    memset(&request, 0, sizeof(request));
    request.op = TORIRSMAPED_IMPORT_OP_WORLDS;
    check(import_request(&host, &request, answer) && answer->world_count == 3 && strcmp(answer->worlds[0], "osrs243") == 0
              && answer->world_frozen[0] == 1 && strcmp(answer->worlds[1], "wa") == 0 && answer->world_frozen[1] == 0
              && strcmp(answer->worlds[2], "wb") == 0,
        "worlds: the server lists osrs243 (frozen), wa and wb");

    /* PLAN: nothing changes. */
    request_zone(&request);
    check(import_request(&host, &request, answer), "plan: answered");
    print_answer(answer);
    check(answer->status == EDITOR_HOST_OK, "plan: OK");
    check(answer->square_count == 1 && answer->squares[0][0] == 50 && answer->squares[0][1] == 50,
        "plan: the destination is m50_50");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_HEIGHTS)->replaced == 64, "plan: 64 tiles of heights");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_FLOORS)->dropped == 1, "plan: the wb_sand tile keeps wa's floor");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 3 && count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->removed == 1,
        "plan: three locs come (door, fountain copied, table kept), wa's statue in the zone goes (REPLACE)");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->added == 2 && count_of(answer, TORIRSMAPED_IMPORT_F_NPCS)->removed == 2,
        "plan: two npcs come (goblin, wb_guard copied), the dump's cow and wa's imp go");
    check(count_of(answer, TORIRSMAPED_IMPORT_F_OBJS)->added == 1, "plan: the coins come");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")->choice == TORIRSMAPED_IMPORT_COPY,
        "plan: wb_fountain is missing in wa, to be copied");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_DIFFERS, "table")
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_DIFFERS, "table")->choice == TORIRSMAPED_IMPORT_KEEP,
        "plan: table differs, wa's is kept");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_guard") != NULL, "plan: npc wb_guard is missing in wa");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_FLOOR_MISSING, NULL) != NULL, "plan: the floor wa lacks is reported");
    check(problem_of(answer, TORIRSMAPED_IMPORT_P_STRADDLE, NULL) == NULL, "plan: nothing straddles (the fountain fits)");
    check(Editor_HostMapEdSaveAll(&host) == 0, "plan: nothing to save (a plan changes nothing)");
    drain(&host);
    hash = answer->plan_hash;

    /* Skip instead: both missing records' placements are left out. */
    request.record_default = TORIRSMAPED_IMPORT_SKIP;
    check(import_request(&host, &request, answer) && count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->added == 1
              && count_of(answer, TORIRSMAPED_IMPORT_F_LOCS)->dropped == 2 && answer->plan_hash != hash,
        "skip: only the door comes; another plan, another hash");
    /* Keep on a missing record narrows to copy (nothing to keep). */
    request.record_default = TORIRSMAPED_IMPORT_KEEP;
    check(import_request(&host, &request, answer)
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")
              && problem_of(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, "wb_fountain")->choice == TORIRSMAPED_IMPORT_COPY
              && answer->plan_hash == hash,
        "keep: a missing record cannot be kept; it copies (the same plan as the default)");

    /* A stale hash is refused, nothing applied. */
    request.record_default = TORIRSMAPED_IMPORT_COPY;
    request.op = TORIRSMAPED_IMPORT_OP_APPLY;
    request.plan_hash = hash + 1;
    check(import_request(&host, &request, answer) && answer->status == EDITOR_HOST_REFUSED
              && strstr(answer->sentence, "plan changed"),
        "apply: a stale plan hash is refused");
    check(Editor_HostMapEdSaveAll(&host) == 0, "apply: the refused apply changed nothing");
    drain(&host);

    /* APPLY the plan shown. */
    request.plan_hash = hash;
    check(import_request(&host, &request, answer) && answer->status == EDITOR_HOST_OK && answer->commands > 0,
        "apply: applied");
    printf("%s\n", answer->sentence);
    check(strstr(answer->sentence, "Undo reverts it") != NULL, "apply: the sentence says Undo reverts it");
    check(Editor_HostMapEdSaveAll(&host) > 0, "apply: Save All writes it");
    drain(&host);
    /* The square's first save makes it wa's own: its files in maps/wa/, and
     * its pack line names them in place of the revision's (a second line
     * would be two files for one group; a kept one, the old square). */
    check(file_has(root, "maps/wa/m50_50.filepack", "m50_50.jm2"), "save: m50_50 is wa's own now (maps/wa/)");
    check(file_has(root, "pack/wa/5_maps.pack", "12850 = m50_50 file(\"wa/m50_50\")")
              && !file_has(root, "pack/wa/5_maps.pack", "file(\"osrs243/m50_50\")")
              && file_has(root, "pack/wa/5_maps.pack", "12851 = m50_51 file(\"osrs243/m50_51\")"),
        "save: pack/wa/5_maps.pack's m50_50 line names wa/m50_50 now, and only that line changed");
    /* A world's own loc is written by name in a .jl2 (its id is the build's). */
    check(file_has(root, "maps/wa/m50_50.jl2", "0 4 4: wb_fountain 10"), "save: the fountain stands at 4,4 (by name)");
    check(file_has(root, "maps/wa/m50_50.jl2", "0 6 6: 2 10 1"), "save: wa's table (id 2) stands at 6,6");
    check(!file_has(root, "maps/wa/m50_50.jl2", "0 5 1: 3 10"), "save: the statue in the zone is gone");
    check(file_has(root, "maps/wa/m50_50.jl2", "0 12 12: 1 0"), "save: the door outside the zone stays");
    check(file_has(root, "maps/wa/m50_50.jm2", "0 2 2: h30"), "save: the zone's heights came");
    check(file_has(root, "maps/wa/m50_50.jm2", "0 1 1: h30 u3"), "save: the wb_sand tile kept wa's grass");
    /* A world's own new record (editor_worldfile.h EDITOR_WORLDFILE_RECORD):
     * scripts/general/wa/<name>.<type>, an npc's scripts/npc/wa/. */
    check(file_has(root, "scripts/general/wa/wb_fountain.loc", "[wb_fountain]")
              && file_has(root, "scripts/general/wa/wb_fountain.loc", "name=Fountain"),
        "save: wb_fountain is wa's own record (scripts/general/wa/)");
    check(file_has(root, "pack/wa/loc.packsources", "scripts/general/wa/wb_fountain.loc"),
        "save: wa's loc list names its new record file");
    check(file_has(root, "pack/wa/loc.pack", "100=wb_fountain"), "save: pinned at the id wb gives it (100)");
    check(file_has(root, "scripts/npc/wa/wb_guard.npc", "[wb_guard]") && file_has(root, "pack/wa/npc.pack", "100=wb_guard"),
        "save: wb_guard is wa's own record, pinned at 100");
    check(file_has(root, "scripts/npc/wa/wb_guard.npc", "name=Guard")
              && file_has(root, "scripts/npc/wa/wb_guard.npc", "hitpoints=42")
              && file_has(root, "scripts/npc/wa/wb_guard.npc", "attack=7"),
        "save: wb_guard came whole, its server fields in the same block");
    check(file_has(root, "scripts/areas/edited/wa/m50_50.spawn", "wb_guard")
              && file_has(root, "scripts/areas/edited/wa/m50_50.spawn", "goblin")
              && file_has(root, "scripts/areas/edited/wa/m50_50.spawn", "coins"),
        "save: the spawn file has the imported rows");
    check(file_has(root, "scripts/areas/edited/wa/m50_50.spawn", "-cow"),
        "save: the dump's cow is hidden by a suppression row");
    check(!file_has(root, "scripts/areas/edited/wa/m50_50.spawn", "imp "),
        "save: wa's own imp row is gone");
    check(file_has(root, "scripts/base/osrs243/table.loc", "[table]\nname=Table"), "save: the revision's records are untouched");

    /* Re-read: a second server sees what the plan said. */
    {
        struct EditorHost reader;
        struct EditorHost_DocText text;
        check(Editor_HostOpenMapEdEmbed(&reader, root, NULL) == 1, "re-read: a second server opens");
        /* "" storage: the world's own copy when it has one, as the editor
         * opens a square on a world. The loc reads back as id 100, the id
         * wb_fountain's name is pinned to. */
        check(Editor_HostMapEdDocOpen(&reader, EDITOR_DOC_SQUARE, "m50_50", &text) == EDITOR_HOST_OK
                  && strcmp(text.storage, "maps/wa") == 0 && text.part_count == 2 && text.parts[1].data
                  && (strstr(text.parts[1].data, "0 4 4: wb_fountain 10") || strstr(text.parts[1].data, "0 4 4: 100 10"))
                  && text.parts[0].data
                  && strstr(text.parts[0].data, "0 2 2: h30"),
            "re-read: m50_50 opens from maps/wa with the fountain and the heights");
        Editor_HostDocTextFree(&text);
        Editor_HostClose(&reader);
    }

    /* Undo: one step takes all of it back; saved, the files are as before. */
    check(Editor_HostMapEdUndo(&host) == (int)answer->commands, "undo: one step reverts every command of the import");
    drain(&host);
    check(Editor_HostMapEdSaveAll(&host) > 0, "undo: Save All writes the reverted documents");
    drain(&host);
    check(files_equal(root, "maps/wa/m50_50.jl2", "maps/osrs243/m50_50.jl2"), "undo: the .jl2 is the original byte for byte");
    check(files_equal(root, "maps/wa/m50_50.jm2", "maps/osrs243/m50_50.jm2"), "undo: the .jm2 is the original byte for byte");
    {
        char* names = slurp(root, "pack/wa/loc.pack");
        char* spawn = slurp(root, "scripts/areas/edited/wa/m50_50.spawn");
        check(names && before_names && strcmp(names, before_names) == 0, "undo: loc.pack is the original byte for byte");
        check(spawn && before_spawn && strcmp(spawn, before_spawn) == 0, "undo: the spawn file is the original byte for byte");
        free(names);
        free(spawn);
    }
    check(!file_has(root, "scripts/general/wa/wb_fountain.loc", "[wb_fountain]"), "undo: the copied record is empty again");

    /* Redo brings it back. */
    check(Editor_HostMapEdRedo(&host) == (int)answer->commands, "redo: the import comes back as one step");
    drain(&host);
    check(Editor_HostMapEdSaveAll(&host) > 0, "redo: Save All writes it");
    drain(&host);
    check(file_has(root, "maps/wa/m50_50.jl2", "0 4 4: wb_fountain 10") && file_has(root, "pack/wa/loc.pack", "100=wb_fountain"),
        "redo: the fountain and its record are back");

    /* An unknown source world. */
    request.op = TORIRSMAPED_IMPORT_OP_PLAN;
    snprintf(request.source, sizeof(request.source), "nope");
    check(import_request(&host, &request, answer) && answer->status == EDITOR_HOST_ABSENT
              && problem_of(answer, TORIRSMAPED_IMPORT_P_SOURCE, NULL),
        "source: a world that is not there is refused with the missing file");
    Editor_HostClose(&host);
    free(before_names);
    free(before_spawn);

    /* A labelled revision as the target. */
    Editor_AllocSetPackRevconfig("pack_revconfig_osrs243.ini");
    Editor_AllocSetActiveWorld(root);
    check(Editor_HostOpenMapEdEmbed(&host, root, NULL) == 1, "frozen: the server opens on osrs243");
    request_zone(&request);
    check(import_request(&host, &request, answer) && answer->status == EDITOR_HOST_FROZEN
              && problem_of(answer, TORIRSMAPED_IMPORT_P_FROZEN, NULL),
        "frozen: an import into osrs243 is refused");
    print_answer(answer);
    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
    free(answer);
}

int
main(
    int argc,
    char** argv)
{
    if( argc != 2 )
    {
        fprintf(stderr, "usage: import_edits_test <scratch-dir>\n");
        return 2;
    }
    make_tree(argv[1]);
    test_import(argv[1]);
    printf("import_edits_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
