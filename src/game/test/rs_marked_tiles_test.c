/*
 * A tile marked with "Mark tile" is still marked after the client was ended and started
 * (game/rs_marked_tiles.h). Marked as the cache's own scripts do it: group 6 is set up as
 * clientscript 6681 does, `highlight_tile_setup(6, colour, 2, 50, 90)`, and
 * `(6, -1, 0, 0, 64)` while the tiles are not shown; 4762 is the row of the menu.
 */
#include "cs2vm2/cs2_opcode.h"
#include "game/rs_highlight.h"
#include "game/rs_instance_grid.h"
#include "game/rs_marked_tiles.h"
#include "game/rs_shown_tiles.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            g_failures++;                                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
        }                                                                                          \
    } while( 0 )

/* Lumbridge castle's yard, and a tile of Varrock's square. */
#define YARD RS_HIGHLIGHT_COORD(0, 3222, 3218)
#define SQUARE RS_HIGHLIGHT_COORD(0, 3212, 3424)

static int
run(struct RS_HighlightState* state,
    int opcode,
    int count,
    int const* args)
{
    int answer = -1;

    CHECK(RS_HighlightApply(state, opcode, args, count, NULL, &answer), "the op is known");
    return answer;
}

static void
show_marks(
    struct RS_HighlightState* state,
    bool are_shown)
{
    int const shown[] = { 6, 0x00ff00, 2, 50, 90 };
    int const hidden[] = { 6, -1, 0, 0, 64 };

    run(state, CS2_OP_HIGHLIGHT_TILE_SETUP, 5, are_shown ? shown : hidden);
}

static void
press_mark_tile(
    struct RS_HighlightState* state,
    int coord)
{
    int const args[] = { coord, 6, 1 };

    run(state,
        run(state, CS2_OP_HIGHLIGHT_TILE_GET, 3, args) ? CS2_OP_HIGHLIGHT_TILE_OFF
                                                       : CS2_OP_HIGHLIGHT_TILE_ON,
        3,
        args);
}

static bool
is_marked(
    struct RS_HighlightState* state,
    int coord)
{
    int const args[] = { coord, 6, 1 };

    return run(state, CS2_OP_HIGHLIGHT_TILE_GET, 3, args) == 1;
}

/* The client ends and starts again: what is left of `state` is the file. */
static void
restart(
    struct RS_HighlightState* state,
    struct RS_MarkedTiles* marks)
{
    void* text;
    int size;

    RS_MarkedTiles_Encode(state, &text, &size);
    RS_HighlightReset(state);
    memset(marks, 0, sizeof(*marks));
    RS_MarkedTiles_SetFile(marks, "scratch/preferences.ini");
    RS_MarkedTiles_Decode(marks, text, size);
    RS_MarkedTiles_Restore(marks, state);
    ToriMem_Free(ToriMem_Process(), text);
}

static struct RS_HighlightState state;
static struct RS_MarkedTiles marks;

static void
test_restart(void)
{
    int const hovered[] = { YARD, 5, 0 };
    int const hover_setup[] = { 5, 12499566, 0, 70, 10 };

    RS_HighlightReset(&state);
    show_marks(&state, true);
    run(&state, CS2_OP_HIGHLIGHT_TILE_SETUP, 5, hover_setup);
    run(&state, CS2_OP_HIGHLIGHT_TILE_ON, 3, hovered);
    press_mark_tile(&state, YARD);
    press_mark_tile(&state, SQUARE);
    restart(&state, &marks);
    CHECK(is_marked(&state, YARD) && is_marked(&state, SQUARE), "both marks are back");
    CHECK(state.member_count[RS_HIGHLIGHT_TILE] == 2, "and the hovered tile is not");

    /* The file is written again before the login's script has set the group up. */
    restart(&state, &marks);
    CHECK(is_marked(&state, YARD), "a save on the title screen loses none");

    show_marks(&state, false);
    press_mark_tile(&state, YARD);
    restart(&state, &marks);
    CHECK(!is_marked(&state, YARD), "what is unmarked is gone for good");
    CHECK(is_marked(&state, SQUARE), "and what is only hidden is not");

    RS_HighlightClear(&state, RS_HIGHLIGHT_TILE, RS_HIGHLIGHT_GROUP_TILE_MARKERS);
    restart(&state, &marks);
    CHECK(state.member_count[RS_HIGHLIGHT_TILE] == 0, "\"Clear your highlighted tiles\"");
}

static void
test_when_it_is_saved(void)
{
    RS_HighlightReset(&state);
    memset(&marks, 0, sizeof(marks));
    show_marks(&state, true);
    press_mark_tile(&state, YARD);
    CHECK(!RS_MarkedTiles_IsSaveDue(&marks, &state, 1), "never before the file was read");
    CHECK(!RS_MarkedTiles_TakeUnsaved(&marks, &state), "nor at the end");

    restart(&state, &marks);
    show_marks(&state, true);
    CHECK(!RS_MarkedTiles_IsSaveDue(&marks, &state, 10), "what was loaded is no change");
    press_mark_tile(&state, SQUARE);
    CHECK(!RS_MarkedTiles_IsSaveDue(&marks, &state, 11), "not at once");
    CHECK(!RS_MarkedTiles_IsSaveDue(&marks, &state, 20), "it settles");
    CHECK(
        RS_MarkedTiles_IsSaveDue(&marks, &state, 11 + RS_MARKED_TILES_SAVE_SETTLE_TICKS),
        "half a second later");
    CHECK(!RS_MarkedTiles_IsSaveDue(&marks, &state, 1000), "once");
    press_mark_tile(&state, SQUARE);
    CHECK(RS_MarkedTiles_TakeUnsaved(&marks, &state), "at the end, without waiting");
    CHECK(!RS_MarkedTiles_TakeUnsaved(&marks, &state), "once");
}

static void
test_file(void)
{
    static char const by_hand[] =
        "; mine\n[region_12850]\n1=6,22,18,0\nx = 6, 1, 2, 3\n2=6,64,0,0\n"
        "3=99,1,1,0\n4=6,1\n[other]\n1=6,2,2,0\n[region_99999999]\n1=6,2,2,0\n";
    void* text;
    int size;

    RS_HighlightReset(&state);
    memset(&marks, 0, sizeof(marks));
    RS_MarkedTiles_SetFile(&marks, "a/b/preferences.ini");
    CHECK(strcmp(marks.file, "a/b/marked_tiles.ini") == 0, "beside the preferences");
    RS_MarkedTiles_Decode(&marks, by_hand, (int)sizeof(by_hand) - 1);
    RS_MarkedTiles_Restore(&marks, &state);
    CHECK(state.member_count[RS_HIGHLIGHT_TILE] == 2, "two of its lines are marks");
    CHECK(is_marked(&state, YARD), "RuneLite's region 12850, 22, 18");
    CHECK(is_marked(&state, RS_HIGHLIGHT_COORD(3, 3201, 3202)), "with blanks, on level 3");
    RS_MarkedTiles_Encode(&state, &text, &size);
    CHECK(
        strstr(text, "\n[region_12850]\n1=6,1,2,3\n") || strstr(text, "\n1=6,22,18,0\n"),
        "as text");
    CHECK((int)strlen(text) == size, "all of it");
    ToriMem_Free(ToriMem_Process(), text);

    RS_MarkedTiles_SetFile(&marks, "preferences.ini");
    CHECK(strcmp(marks.file, "marked_tiles.ini") == 0, "in the working folder");
    RS_MarkedTiles_SetFile(&marks, NULL);
    CHECK(marks.file[0] == '\0', "off with the preferences");
}

static void
test_limit(void)
{
    int const hovered[] = { YARD, 5, 0 };

    RS_HighlightReset(&state);
    show_marks(&state, true);
    for( int i = 0; i < RS_HIGHLIGHT_SAVED_TILES_MAX + 3; i++ )
        press_mark_tile(&state, RS_HIGHLIGHT_COORD(0, 3000 + i, 3000));
    CHECK(
        state.member_count[RS_HIGHLIGHT_TILE] == RS_HIGHLIGHT_SAVED_TILES_MAX, "no more than fit");
    run(&state, CS2_OP_HIGHLIGHT_TILE_ON, 3, hovered);
    CHECK(
        state.member_count[RS_HIGHLIGHT_TILE] == RS_HIGHLIGHT_SAVED_TILES_MAX + 1,
        "and the hovered tile still has room");
    restart(&state, &marks);
    CHECK(
        state.member_count[RS_HIGHLIGHT_TILE] == RS_HIGHLIGHT_SAVED_TILES_MAX,
        "all of them are back");
}

/* ---- in an instance ---- */

enum
{
    BASE_ZONE_X = 800, /* of the instance: x 6400 */
    BASE_ZONE_Z = 20
};

/* The zone of Lumbridge's yard, in four places, each turned a quarter further. */
static struct RS_InstanceGrid
make_instance(int32_t cells[RS_INSTANCE_GRID_CELLS])
{
    memset(cells, 0, RS_INSTANCE_GRID_CELLS * sizeof(cells[0]));
    for( int turns = 0; turns < 4; turns++ )
        cells[(turns * 13 + 2 + turns) * 13 + 5] =
            0 << 24 | (3222 / 8) << 14 | (3218 / 8) << 3 | turns << 1;
    return (struct RS_InstanceGrid){ cells, BASE_ZONE_X, BASE_ZONE_Z };
}

static void
test_instance(void)
{
    static int32_t cells[RS_INSTANCE_GRID_CELLS];
    struct RS_InstanceGrid const grid = make_instance(cells);
    /* The yard's tile is 6, 2 in its zone; the reference turns (x, z) to (z, 7 - x). */
    static int const inside[4][2] = {
        { 6, 2 },
        { 2, 1 },
        { 1, 5 },
        { 5, 6 }
    };
    struct RS_ShownTiles shown = { 0 };
    int cell = 0;

    for( int turns = 0; turns < 4; turns++ )
    {
        int const copy = RS_HIGHLIGHT_COORD(
            turns,
            (BASE_ZONE_X + 2 + turns) * 8 + inside[turns][0],
            (BASE_ZONE_Z + 5) * 8 + inside[turns][1]);

        CHECK(RS_InstanceGrid_FindSource(&grid, copy) == YARD, "a copy's source");
        CHECK(RS_InstanceGrid_FindNextCopy(&grid, YARD, &cell) == copy, "and the source's copies");
    }
    CHECK(RS_InstanceGrid_FindNextCopy(&grid, YARD, &cell) == -1, "four");
    CHECK(
        RS_InstanceGrid_FindSource(&grid, RS_HIGHLIGHT_COORD(0, 6400, 160)) ==
            RS_HIGHLIGHT_COORD(0, 6400, 160),
        "where no zone is, the tile is its own");

    RS_HighlightReset(&state);
    show_marks(&state, true);
    press_mark_tile(&state, YARD);
    press_mark_tile(&state, SQUARE);
    RS_ShownTiles_Update(&shown, &state, &grid, BASE_ZONE_X * 8, BASE_ZONE_Z * 8, 104);
    CHECK(shown.count == 4, "the mark shows in each copy, the other one's place is not here");

    RS_ShownTiles_NoteSceneChange(&shown);
    RS_ShownTiles_Update(&shown, &state, &(struct RS_InstanceGrid){ 0 }, 3168, 3168, 104);
    CHECK(shown.count == 1 && shown.tiles[0].coord == YARD, "and at home once");
    show_marks(&state, false);
    RS_ShownTiles_Update(&shown, &state, &(struct RS_InstanceGrid){ 0 }, 3168, 3168, 104);
    CHECK(shown.count == 0, "not while the marks are hidden");
    RS_ShownTiles_Cleanup(&shown);

    /* A tile of the instance that is copied from nowhere is not kept. */
    show_marks(&state, true);
    press_mark_tile(&state, RS_HIGHLIGHT_COORD(0, 6400, 160));
    restart(&state, &marks);
    CHECK(state.member_count[RS_HIGHLIGHT_TILE] == 2, "an instance's own tile goes with it");
}

int
main(void)
{
    ToriMem_Init();
    test_restart();
    test_when_it_is_saved();
    test_file();
    test_limit();
    test_instance();
    RS_MarkedTiles_Cleanup(&marks);
    if( g_failures )
        return 1;
    printf("rs_marked_tiles_test: all passed\n");
    return 0;
}
