/*
 * The world map while it loads: what every world map op answers, through the
 * real CS2 host and bytecode, before and after the map's composite half is
 * here; what the map element draws meanwhile; and that no op waits.
 *
 * The reference (deob osrs242, class652 / class655) parses its areas at boot
 * and loads each area's composite while the scripts run; until its loader is
 * at 100:
 *   - WORLDMAP_ISLOADED (6605) asks the loader (Statics.java:57759-57775),
 *     which is about the current area's files, not the decode: it is made at
 *     boot and is at 100 once they are on hand, so it pushes 1 with the areas
 *     in and 0 with none;
 *   - WORLDMAP_FINDNEARESTELEMENT (6638) pushes -1 (class652.java:1408-1470);
 *   - WORLDMAP_LISTELEMENT_START (6639) pushes -1,-1 (Statics.java:38009-38030),
 *     and leaves no iterator, so _NEXT (6640) pushes -1,-1;
 *   - every op that reads an area (name, origin, zoom, current map, ...)
 *     answers from the area, which is there;
 *   - the map component draws "Loading..." in a red bar (class652.method13775).
 *
 * Checked here:
 *   - areas in, composite not: the area ops answer the truth, ISLOADED 1,
 *     the two element ops answer "not loaded", the script runs to its end (no
 *     yield), and the host asks for the map (worldmap_continuation);
 *   - no areas at all: the ops answer "no map" and still do not yield;
 *   - the composite filled in place: the next op applies it on the spot
 *     (ISLOADED 1, the icons listed) and asks for nothing;
 *   - a host without the hook (the tools) still waits for the map: it yields;
 *   - the loading percent and the cycle's redraw on its change;
 *   - the loading bar's primitives (RS_WorldMapSurface_LoadingBar).
 *
 *   make -C src test-worldmap-loading
 */

#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_script.h"
#include "cs2vm2/cs2vm2_str.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "game/rs_cs2_host.h"
#include "game/rs_worldmap.h"
#include "game/rs_worldmap_surface.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "ui/uitree.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- the fixture: a host over a provider that holds what a test gives it -- */

static int g_asked;

static void
count_ask(void* user)
{
    (void)user;
    g_asked++;
}

struct Fixture
{
    struct RS_CS2Host* host;
    struct UITree tree;
    struct CacheProvider provider;
    struct InvManager invs;
};

static void
fixture_init(
    struct Fixture* fx,
    bool hook)
{
    memset(fx, 0, sizeof(*fx));
    fx->host = calloc(1, sizeof(*fx->host));
    assert(fx->host);
    InvManager_Init(&fx->invs);
    RS_CS2Host_Init(fx->host, &fx->tree, &fx->provider, &fx->invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(fx->host);
    if( hook )
        fx->host->worldmap_continuation = count_ask;
    g_asked = 0;
}

static void
fixture_free(struct Fixture* fx)
{
    RS_WorldMap_Free(fx->host->worldmap);
    CacheProvider_WorldMapSet(&fx->provider, NULL);
    InvManager_Free(&fx->invs);
    free(fx->host);
}

/* What the boot publishes: the main area 0 ("Gielinor Surface", one icon in
 * its composite) and area 7 ("Ancient Cavern"), no composite half. */
static struct ToriRS_WorldMapAreas*
publish_areas(struct Fixture* fx)
{
    struct ToriRS_WorldMapAreas* areas = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*areas));

    assert(areas);
    areas->areas = ToriMem_Calloc(ToriMem_Assets(), 2, sizeof(*areas->areas));
    assert(areas->areas);
    areas->count = 2;
    areas->areas[0].id = 0;
    areas->areas[0].is_main = 1;
    areas->areas[0].zoom = 0;
    areas->areas[0].origin = ToriRS_WorldMapPackCoord(0, 3222, 3218);
    areas->areas[0].external_name = ToriMem_Strdup(ToriMem_Assets(), "Gielinor Surface");
    /* One section: regions 50,50 .. 51,51 shown where they are. */
    areas->areas[0].sections = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*areas->areas[0].sections));
    assert(areas->areas[0].sections);
    areas->areas[0].section_count = 1;
    areas->areas[0].sections[0].min_plane = 0;
    areas->areas[0].sections[0].planes = 4;
    areas->areas[0].sections[0].src_region_x = 50;
    areas->areas[0].sections[0].src_region_y = 50;
    areas->areas[0].sections[0].src_region_x_end = 51;
    areas->areas[0].sections[0].src_region_y_end = 51;
    areas->areas[0].sections[0].src_chunk_x_end = 7;
    areas->areas[0].sections[0].src_chunk_y_end = 7;
    areas->areas[0].sections[0].dst_region_x = 50;
    areas->areas[0].sections[0].dst_region_y = 50;
    areas->areas[0].sections[0].dst_region_x_end = 51;
    areas->areas[0].sections[0].dst_region_y_end = 51;
    areas->areas[0].sections[0].dst_chunk_x_end = 7;
    areas->areas[0].sections[0].dst_chunk_y_end = 7;
    areas->areas[0].region_low_x = 50;
    areas->areas[0].region_low_y = 50;
    areas->areas[0].region_high_x = 51;
    areas->areas[0].region_high_y = 51;
    areas->areas[1].id = 7;
    areas->areas[1].zoom = 50;
    areas->areas[1].origin = ToriRS_WorldMapPackCoord(1, 1700, 5300);
    areas->areas[1].external_name = ToriMem_Strdup(ToriMem_Assets(), "Ancient Cavern");
    CacheProvider_WorldMapSet(&fx->provider, areas);
    return areas;
}

/* The decode's last step: area 0's composite (one icon) filled in place. */
static void
fill_composite(struct ToriRS_WorldMapAreas* areas)
{
    struct RSCache_WorldMapArea entry;
    struct RSCache_WorldMapIcon icon = { 0 };

    memset(&entry, 0, sizeof(entry));
    entry.id = 0;
    icon.element = 33;
    icon.coord = ToriRS_WorldMapPackCoord(0, 3222, 3218);
    entry.icons = &icon;
    entry.icon_count = 1;
    ToriRS_WorldMapAreaAttachComposite(&areas->areas[0], &entry);
    areas->composite_loaded = 1;
}

/* ---- running one op ------------------------------------------------------- */

/* Run PUSH_CONSTANT_INT args..., `op`, RETURN through the real host. Returns
 * the run's result; the op's answer is left on `vm`'s stacks for the caller,
 * who frees `vm`. */
static int
run_op(
    struct RS_CS2Host* host,
    struct CS2VM2* vm,
    struct CS2VM2_Script* script,
    int op,
    int const* args,
    int arg_count)
{
    static uint16_t ops[8];
    static int operands[8];
    static char* strings[8];
    int n = 0;

    assert(arg_count <= 4);
    for( int i = 0; i < arg_count; i++ )
    {
        ops[n] = CS2_OP_PUSH_CONSTANT_INT;
        operands[n] = args[i];
        strings[n] = NULL;
        n++;
    }
    ops[n] = (uint16_t)op;
    operands[n] = 0;
    strings[n] = NULL;
    n++;
    ops[n] = CS2_OP_RETURN;
    operands[n] = 0;
    strings[n] = NULL;
    n++;
    CS2VM2_Init(vm);
    CS2VM2_BindHost(vm, host, RS_CS2Host_Exec);
    CS2VM2_ScriptInit(script);
    script->script_id = 9996;
    script->op_count = n;
    script->opcodes = ops;
    script->int_operands = operands;
    script->string_operands = strings;
    CS2VM2_ScriptPrepare(script);
    CS2VM2_PushCallScript(CS2VM2_ThreadMain(vm), script);
    return CS2VM2_RunScript(CS2VM2_ThreadMain(vm));
}

/* An op that pushes ints: its answers, last pushed first into `out`. False
 * when the script did not run to its end. */
static bool
op_ints(
    struct RS_CS2Host* host,
    int op,
    int const* args,
    int arg_count,
    int* out,
    int out_count)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    int result = run_op(host, &vm, &script, op, args, arg_count);
    bool ok = result != CS2VM_EXECNO_YIELD && result != CS2VM_EXECNO_ERROR;

    for( int i = 0; ok && i < out_count; i++ )
        ok = CS2VM2_PopInt(CS2VM2_ThreadMain(&vm), &out[i]) == CS2VM_EXECNO_OK;
    CS2VM2_Free(&vm);
    return ok;
}

static int
op_int(
    struct RS_CS2Host* host,
    int op,
    int arg)
{
    int out = -99;
    bool ok = op_ints(host, op, &arg, 1, &out, 1);

    CHECK(ok, "op %d did not run to its end", op);
    return out;
}

static int
op_int0(
    struct RS_CS2Host* host,
    int op)
{
    int out = -99;
    bool ok = op_ints(host, op, NULL, 0, &out, 1);

    CHECK(ok, "op %d did not run to its end", op);
    return out;
}

/* WORLDMAP_GETMAPNAME's answer. */
static void
op_mapname(
    struct RS_CS2Host* host,
    int map_id,
    char* out,
    size_t out_size)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    struct CS2VM2_Str* s = NULL;
    int result = run_op(host, &vm, &script, CS2_OP_WORLDMAP_GETMAPNAME, &map_id, 1);

    CHECK(result != CS2VM_EXECNO_YIELD && result != CS2VM_EXECNO_ERROR, "GETMAPNAME did not run to its end");
    out[0] = '\0';
    if( CS2VM2_PopStr(CS2VM2_ThreadMain(&vm), &s) == CS2VM_EXECNO_OK )
        snprintf(out, out_size, "%s", CS2VM2_StrText(s));
    CS2VM2_Free(&vm);
}

/* ---- the tests ------------------------------------------------------------- */

static void
test_areas_in_composite_not(void)
{
    struct Fixture fx;
    struct ToriRS_WorldMapAreas* areas;
    char name[64];
    int pair[2];
    int coord = ToriRS_WorldMapPackCoord(0, 3222, 3218);
    int args[2];

    printf("TEST: areas in, composite not: area ops answer the truth, ISLOADED 1, element ops 'not loaded', nothing waits\n");
    fixture_init(&fx, true);
    areas = publish_areas(&fx);

    /* The reference's loader is at 100 once the area's files are on hand,
     * whatever the decode is doing (rs_cs2_host.c, WORLDMAP_ISLOADED): a
     * script that waits on it (3331, the quest overview's Show on Map) goes on
     * to pan, while the element still draws its loading bar. */
    CHECK(op_int0(fx.host, CS2_OP_WORLDMAP_ISLOADED) == 1, "ISLOADED is not 1 with the areas in");
    CHECK(g_asked > 0, "the op did not ask for the map");
    op_mapname(fx.host, 7, name, sizeof(name));
    CHECK(strcmp(name, "Ancient Cavern") == 0, "GETMAPNAME(7) answered \"%s\" while loading", name);
    CHECK(op_int0(fx.host, CS2_OP_WORLDMAP_GETCURRENTMAP) == 0, "GETCURRENTMAP is not the main area while loading");
    CHECK(op_int(fx.host, CS2_OP_WORLDMAP_GETCONFIGORIGIN, 7) == areas->areas[1].origin,
        "GETCONFIGORIGIN(7) is not the area's origin while loading");
    CHECK(op_int(fx.host, CS2_OP_WORLDMAP_GETCONFIGZOOM, 7) == 50, "GETCONFIGZOOM(7) is not 50 while loading");
    args[0] = 33;
    args[1] = coord;
    CHECK(op_ints(fx.host, CS2_OP_WORLDMAP_FINDNEARESTELEMENT, args, 2, pair, 1) && pair[0] == -1,
        "FINDNEARESTELEMENT answered %d while loading (the reference: -1)", pair[0]);
    CHECK(op_ints(fx.host, CS2_OP_WORLDMAP_LISTELEMENT_START, NULL, 0, pair, 2) && pair[0] == -1 && pair[1] == -1,
        "LISTELEMENT_START answered %d,%d while loading (the reference: -1,-1)", pair[1], pair[0]);
    CHECK(op_ints(fx.host, CS2_OP_WORLDMAP_LISTELEMENT_NEXT, NULL, 0, pair, 2) && pair[0] == -1 && pair[1] == -1,
        "LISTELEMENT_NEXT answered %d,%d while loading (the reference: -1,-1)", pair[1], pair[0]);
    CHECK(!RS_WorldMap_IsLoaded(fx.host->worldmap), "the map says it is loaded");

    /* The composite lands (filled in place): the next op applies it on the
     * spot and asks for nothing. */
    fill_composite(areas);
    g_asked = 0;
    CHECK(op_int0(fx.host, CS2_OP_WORLDMAP_ISLOADED) == 1, "ISLOADED is not 1 with the map resident");
    CHECK(g_asked == 0, "an op asked for a map that is resident");
    CHECK(op_ints(fx.host, CS2_OP_WORLDMAP_LISTELEMENT_START, NULL, 0, pair, 2) && pair[1] == 33,
        "LISTELEMENT_START did not list the icon once loaded (%d)", pair[1]);
    CHECK(op_ints(fx.host, CS2_OP_WORLDMAP_LISTELEMENT_NEXT, NULL, 0, pair, 2) && pair[0] == -1 && pair[1] == -1,
        "LISTELEMENT_NEXT did not end the list");
    fixture_free(&fx);
}

static void
test_no_areas_no_wait(void)
{
    struct Fixture fx;
    char name[64];

    printf("TEST: no areas at all (a host that did not boot them): 'no map' answers, still no wait\n");
    fixture_init(&fx, true);
    CHECK(op_int0(fx.host, CS2_OP_WORLDMAP_ISLOADED) == 0, "ISLOADED is not 0 with no areas");
    op_mapname(fx.host, 0, name, sizeof(name));
    CHECK(name[0] == '\0', "GETMAPNAME answered \"%s\" with no areas", name);
    CHECK(op_int0(fx.host, CS2_OP_WORLDMAP_GETCURRENTMAP) == -1, "GETCURRENTMAP is not -1 with no areas");
    CHECK(op_int(fx.host, CS2_OP_WORLDMAP_GETCONFIGZOOM, 0) == -1, "GETCONFIGZOOM is not -1 with no areas");
    CHECK(g_asked > 0, "the ops did not ask for the map");
    fixture_free(&fx);
}

static void
test_hookless_host_waits(void)
{
    struct Fixture fx;
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    int result;

    printf("TEST: a host without the hook (the tools) still waits for the whole map\n");
    fixture_init(&fx, false);
    (void)publish_areas(&fx);
    result = run_op(fx.host, &vm, &script, CS2_OP_WORLDMAP_ISLOADED, NULL, 0);
    CHECK(result == CS2VM_EXECNO_YIELD, "the hook-less host did not yield (%d)", result);
    CS2VM2_Free(&vm);
    fixture_free(&fx);
}

static void
test_load_percent_and_redraw(void)
{
    struct Fixture fx;
    struct ToriRS_WorldMapAreas* areas;

    printf("TEST: the loading bar's percent follows the load, and a change of it is a redraw\n");
    fixture_init(&fx, true);
    areas = publish_areas(&fx);
    CHECK(RS_WorldMap_LoadPercent(fx.host->worldmap) == 0, "the bar is not empty before the load");
    (void)RS_WorldMap_Cycle(fx.host->worldmap);
    CHECK(!RS_WorldMap_Cycle(fx.host->worldmap), "a cycle with nothing moving asked for a redraw");
    CacheProvider_WorldMapSetCompositePercent(&fx.provider, 33);
    CHECK(RS_WorldMap_LoadPercent(fx.host->worldmap) == 33, "the bar does not follow the load");
    CHECK(RS_WorldMap_Cycle(fx.host->worldmap), "the bar moved and no redraw was asked for");
    CHECK(!RS_WorldMap_Cycle(fx.host->worldmap), "a second cycle at the same percent asked again");
    /* Resident but not yet applied: short of full until it is. */
    fill_composite(areas);
    CHECK(RS_WorldMap_LoadPercent(fx.host->worldmap) == 99, "a map not yet applied drew a full bar");
    CHECK(RS_WorldMap_ApplyComposite(fx.host->worldmap), "the resident map did not apply");
    CHECK(RS_WorldMap_LoadPercent(fx.host->worldmap) == 100, "an applied map's bar is not full");
    fixture_free(&fx);
}

static void
test_loading_bar_primitives(void)
{
    struct RS_WorldMapSurface surface;
    int n;
    int const cx = 10 + 500 / 2;
    int const top = 20 + 300 / 2 - 18 - 20;

    printf("TEST: the loading bar is the reference's: a 304x34 red outline, a red bar pct*3 wide, 'Loading...'\n");
    RS_WorldMapSurface_Init(&surface, NULL);
    n = RS_WorldMapSurface_LoadingBar(&surface, 10, 20, 500, 300, 50, 4);
    CHECK(n == 6, "%d primitives, not 6", n);
    CHECK(surface.loading[0].x == cx - 152 && surface.loading[0].y == top && surface.loading[0].w == 304 &&
              surface.loading[0].h == 1,
        "the outline's top edge is not the reference's");
    CHECK(surface.loading[3].x == cx - 152 + 303 && surface.loading[3].h == 34, "the outline's right edge is wrong");
    CHECK(surface.loading[4].x == cx - 150 && surface.loading[4].y == top + 2 && surface.loading[4].w == 150 &&
              surface.loading[4].h == 30 && surface.loading[4].color == 0xFF0000u,
        "the bar is not 50*3 px of red at the reference's place");
    CHECK(surface.loading[5].kind == UITREE_ENTITY_OVERLAY_TEXT && surface.loading[5].x == cx &&
              surface.loading[5].y == top + 20 && strcmp(surface.loading[5].text, "Loading...") == 0 &&
              surface.loading[5].font_id == 4,
        "the text is not 'Loading...' centred on the bar");
    CHECK(RS_WorldMapSurface_LoadingBar(&surface, 10, 20, 500, 300, 0, 4) == 5, "an empty bar drew a fill");
    CHECK(RS_WorldMapSurface_LoadingBar(&surface, 10, 20, 500, 300, 0, -1) == 4, "no font still drew text");
}

int
main(void)
{
    test_areas_in_composite_not();
    test_no_areas_no_wait();
    test_hookless_host_waits();
    test_load_percent_and_redraw();
    test_loading_bar_primitives();
    if( g_failures )
    {
        printf("rs_worldmap_loading_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("rs_worldmap_loading_test: OK\n");
    return 0;
}
