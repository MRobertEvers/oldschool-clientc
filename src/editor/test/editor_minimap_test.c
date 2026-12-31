/*
 * The Minimap view's model, headless (editor/editor_minimap.h), and the bake
 * it shows (render/minimap_bake.h, the functions app_minimap_bake_level and
 * app_minimap_redraw_tile call):
 *
 *   - the well's mapping and its inverse at every zoom, zoom about the
 *     pointer, pan, clamp;
 *   - Follow: a view that holds the footprint is left alone, one that lost it
 *     is centred on the focus, a footprint wider than the well keeps the focus;
 *   - each edit's sentence names its kind and reach and fits the panel's four
 *     label rows; the labelled-revision refusal gives the New from... hint;
 *   - a window baked without a player, twice, is the same picture (no state
 *     leaks between bakes: the editor's bake and the game's agree), and after
 *     a paint and a wall change, the dirty tiles redrawn alone equal a full
 *     rebake, the dirty list naming exactly the edited columns.
 *
 * make -C src test-editor-minimap
 */

#include "editor/editor_minimap.h"
#include "render/minimap_bake.h"
#include "world/map/minimap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failed;

static void
check(
    int ok,
    const char* what)
{
    g_checks++;
    if( !ok )
    {
        g_failed++;
        printf("FAIL: %s\n", what);
    }
}

static void
test_mapping(void)
{
    struct EditorMinimapView view = { 3222.5, 3218.5, 2, 300, 200 };
    int x;
    int y;
    int tx;
    int tz;
    int round_trips = 0;
    int zooms = 0;

    for( int zoom = 1; zoom <= EDITOR_MINIMAP_ZOOM_MAX; zoom *= 2 )
    {
        view.zoom = zoom;
        zooms++;
        for( int dx = -20; dx <= 20; dx += 3 )
            for( int dz = -20; dz <= 20; dz += 3 )
            {
                EditorMinimap_TileToWell(&view, 3222 + dx, 3218 + dz, &x, &y);
                /* The tile's NW corner pixel, and the pixel inside it. */
                EditorMinimap_WellToTile(&view, x, y, &tx, &tz);
                round_trips += tx == 3222 + dx && tz == 3218 + dz;
                EditorMinimap_WellToTile(&view, x + zoom - 1, y + zoom - 1, &tx, &tz);
                round_trips += tx == 3222 + dx && tz == 3218 + dz;
            }
    }
    check(round_trips == zooms * 14 * 14 * 2, "every tile's corners map back to the tile, at every zoom");

    view.zoom = 2;
    EditorMinimap_TileToWell(&view, 3222, 3219, &x, &y);
    {
        int x2;
        int y2;
        EditorMinimap_TileToWell(&view, 3222, 3218, &x2, &y2);
        check(y2 == y + 2 && x2 == x, "north is up: the tile north of another is one zoom above it");
    }

    EditorMinimap_WellToTile(&view, 40, 170, &tx, &tz);
    EditorMinimap_ZoomAbout(&view, 40, 170, 8);
    {
        int tx2;
        int tz2;
        EditorMinimap_WellToTile(&view, 40, 170, &tx2, &tz2);
        check(view.zoom == 8 && tx2 == tx && tz2 == tz, "zoom keeps the tile under the pointer");
    }
    EditorMinimap_ZoomAbout(&view, 0, 0, 1000);
    check(view.zoom == EDITOR_MINIMAP_ZOOM_MAX, "zoom is clamped");

    view.zoom = 4;
    view.center_x = 3200;
    view.center_z = 3200;
    EditorMinimap_Pan(&view, 40, -20);
    check(view.center_x == 3190 && view.center_z == 3195, "a pan moves the content with the pointer");
    EditorMinimap_Clamp(&view, 3200, 3200, 256);
    check(view.center_x == 3237.5 && view.center_z == 3225,
        "a pan past the window's corner is clamped so the picture still fills the well");
}

/* The pointer controls (docs/MAPED_HOTKEYS.md "View", Minimap pointer). */
static void
test_controls(void)
{
    struct EditorMinimapView view = { 3230.5, 3230.5, EDITOR_MINIMAP_ZOOM_DEFAULT, 390, 320 };
    struct EditorMinimapScroll scroll;
    int tx;
    int tz;
    int tx2;
    int tz2;

    check(EDITOR_MINIMAP_ZOOM_DEFAULT == EDITOR_MINIMAP_PX_PER_TILE, "the default is 1x: the bake's own 4 px a tile");
    /* The wheel: whole scales about the pointer, the tile under it fixed. */
    EditorMinimap_WellToTile(&view, 70, 250, &tx, &tz);
    EditorMinimap_ZoomStep(&view, 70, 250, 1);
    EditorMinimap_WellToTile(&view, 70, 250, &tx2, &tz2);
    check(view.zoom == 8 && tx2 == tx && tz2 == tz, "a wheel notch in: 2x, the tile under the pointer stays");
    EditorMinimap_ZoomStep(&view, 70, 250, 20);
    check(view.zoom == EDITOR_MINIMAP_ZOOM_MAX, "zoom in stops at 8x");
    EditorMinimap_ZoomStep(&view, 70, 250, -20);
    check(view.zoom == EDITOR_MINIMAP_ZOOM_MIN, "zoom out stops at 1x: never below the bake's scale");
    view.zoom = 6;
    EditorMinimap_ZoomStep(&view, 0, 0, 0);
    check(view.zoom % EDITOR_MINIMAP_PX_PER_TILE == 0, "a zoom between scales lands on a whole one");

    /* Clamp: a 4x4 window (256 tiles, 1024 px at 1x) fills the well; one
     * square (64 tiles, 256 px) is centred in it. */
    view.zoom = 4;
    view.center_x = 3100;
    view.center_z = 3400;
    EditorMinimap_Clamp(&view, 3136, 3136, 256);
    check(view.center_x == 3136 + 390 / 2.0 / 4 && view.center_z == 3136 + 256 - 320 / 2.0 / 4,
        "a pan off the 4x4 window's NW corner is clamped to its corner: no black margin");
    EditorMinimap_Clamp(&view, 3200, 3200, 64);
    check(view.center_x == 3232 && view.center_z == 3232, "a window smaller than the well is centred");

    /* Fit: the largest whole scale that holds the window. */
    EditorMinimap_Fit(&view, 3200, 3200, 64, 3222, 3218);
    check(view.zoom == 4 && view.center_x == 3232, "fit: one square in a 390x320 well is 1x (2x is 512 px)");
    view.well_w = view.well_h = 600;
    EditorMinimap_Fit(&view, 3200, 3200, 64, 3222, 3218);
    check(view.zoom == 8 && view.center_x == 3232 && view.center_z == 3232, "fit: 600x600 holds one square at 2x");
    EditorMinimap_Fit(&view, 3136, 3136, 256, 3222, 3218);
    check(view.zoom == 4 && view.center_x == 3222.5 && view.center_z == 3218.5,
        "fit: a 4x4 window larger than the well is 1x on the focus");

    /* A trackpad's scroll pans by its exact deltas, the part pixel kept. */
    memset(&scroll, 0, sizeof(scroll));
    view.center_x = 3222;
    view.center_z = 3218;
    check(!EditorMinimap_ScrollPan(&view, &scroll, 100, 0) && view.center_x == 3222, "a third of a pixel waits");
    check(!EditorMinimap_ScrollPan(&view, &scroll, 100, 0), "two thirds still wait");
    check(EditorMinimap_ScrollPan(&view, &scroll, 100, 0) && view.center_x == 3222 + 1.0 / 4 && scroll.rem_x == 44,
        "the third makes a whole pixel: a scroll right moves the content left (the view east)");
    check(EditorMinimap_ScrollPan(&view, &scroll, 0, 256 * 8) && view.center_z == 3218 + 2,
        "a vertical scroll pans north-south");
    /* A pinch (a precision touchpad's arrives as ctrl+wheel: the chrome's
     * GRAPH_PINCH) steps the zoom per 1.25x, the rest carried. */
    check(EditorMinimap_PinchSteps(&scroll, 1.1) == 0 && EditorMinimap_PinchSteps(&scroll, 1.15) == 1,
        "pinch out: one step when the ratio passes 1.25");
    scroll.pinch = 1.0;
    check(EditorMinimap_PinchSteps(&scroll, 0.5) == -3, "pinch in to half: three steps out (0.8 a step)");
}

static void
test_follow(void)
{
    struct EditorMinimapView view = { 3222.5, 3218.5, 2, 320, 320 };

    /* 160 tiles a side visible; a 6x6-chunk footprint round the focus. */
    check(!EditorMinimap_Follow(&view, 3222, 3218, 400, 399, 405, 404), "a view holding the footprint stays");
    check(view.center_x == 3222.5, "untouched");
    /* The camera walked 120 tiles east: the footprint left the view. */
    check(EditorMinimap_Follow(&view, 3342, 3218, 415, 399, 420, 404), "a footprint out of view scrolls it");
    check(view.center_x == 3342.5 && view.center_z == 3218.5, "centred on the focus");
    /* A footprint wider than the well: the focus is what must show. */
    view.zoom = 16;
    check(!EditorMinimap_Follow(&view, 3342, 3218, 400, 380, 440, 430), "a huge footprint keeps the focus in view");
    check(EditorMinimap_Follow(&view, 3300, 3218, 400, 380, 440, 430), "and scrolls when the focus leaves");
    /* No footprint yet: the focus alone. */
    view.zoom = 2;
    check(EditorMinimap_Follow(&view, 3100, 3100, 1, 1, 0, 0) && view.center_x == 3100.5, "no footprint: the focus");
}

static int
fits_rows(const char* text)
{
    /* The panel wraps at spaces into four rows of at most 60 bytes. */
    const char* at = text;
    for( int row = 0; row < 4; row++ )
    {
        size_t len = strlen(at);
        if( len <= 60 )
            return 1;
        len = 60;
        while( len > 0 && at[len] != ' ' )
            len--;
        if( len == 0 )
            return 0;
        at += len;
        while( *at == ' ' )
            at++;
    }
    return *at == '\0';
}

static void
test_sentences(void)
{
    char text[EDITOR_MINIMAP_TEXT_MAX];

    EditorMinimap_PaintText(49, 0, 0, 3, text, sizeof(text));
    check(strstr(text, "Paint floor") && strstr(text, ".jm2") && strstr(text, "these tiles only")
              && strstr(text, "live on RUN"),
        "paint names its file, its reach and that it is live");
    check(fits_rows(text), "paint fits the rows");
    EditorMinimap_IconText(23774, 33, 3222, 3218, 0, text, sizeof(text));
    check(strstr(text, "shape-22") && strstr(text, ".jl2") && strstr(text, "this tile") && strstr(text, "mapelement 33"),
        "place icon names the marker, its file and its reach");
    check(fits_rows(text), "place icon fits the rows");
    EditorMinimap_RecolourText(1, 12, "torirs", 812, -1, text, sizeof(text));
    check(strstr(text, "blendcolour=") && strstr(text, "torirs's file for the record") && strstr(text, "812 tiles")
              && strstr(text, "every other tile of this world") && strstr(text, "reloads live on Submit")
              && !strstr(text, "restart"),
        "an overlay's recolour is its blendcolour, the world's file, the count, and live on Submit");
    check(fits_rows(text), "recolour fits the rows");
    EditorMinimap_RecolourText(0, 49, "torirs", 1, 4000, text, sizeof(text));
    check(strstr(text, "colour=") && !strstr(text, "blendcolour") && strstr(text, "4000 tiles of this world"),
        "an underlay's recolour is its colour");
    EditorMinimap_LabelledText("osrs243", text, sizeof(text));
    check(strstr(text, "osrs243") && strstr(text, "labelled revision") && strstr(text, "New from..."),
        "the labelled refusal names the revision and New from...");
    check(fits_rows(text), "the refusal fits the rows");
    check(EditorMinimap_ToolByName("icon") == EDITOR_MINIMAP_TOOL_ICON
              && strcmp(EditorMinimap_ToolName(EDITOR_MINIMAP_TOOL_RECOLOUR), "recolour") == 0
              && EditorMinimap_ToolByName("brush") == -1,
        "tool names");
}

/* A synthetic window, painted the way the world builder stamps it. */
static void
stamp_window(
    struct Minimap* mm,
    uint8_t* flags,
    int size)
{
    for( int x = 0; x < size; x++ )
        for( int z = 0; z < size; z++ )
        {
            minimap_set_tile_color(mm, x, z, 0, 0x306020u + (uint32_t)((x * 7 + z * 3) & 0x3f), MINIMAP_BACKGROUND);
            if( (x * z) % 5 == 1 )
            {
                minimap_set_tile_color(mm, x, z, 0, 0x707070u + (uint32_t)(x & 7), MINIMAP_FOREGROUND);
                minimap_set_tile_shape(mm, x, z, 0, 1 + (x + z) % 12, (x + z) & 3);
            }
            if( (x + 2 * z) % 9 == 0 )
                minimap_add_tile_wall(mm, x, z, 0, MINIMAP_WALL_NORTH);
            minimap_set_tile_color(mm, x, z, 1, 0x402010u, MINIMAP_BACKGROUND);
        }
    for( int i = 0; i < size; i += 7 )
        flags[i + (i % size) * size + 1 * size * size] = MINIMAP_FLAG_VIS_BELOW;
}

static void
test_bake(void)
{
    int const size = 128;
    struct Minimap* mm = minimap_new(size, size);
    uint8_t* flags = calloc((size_t)size * size * MINIMAP_LEVELS, 1);
    int pw = 0;
    int ph = 0;
    int pw2 = 0;
    int ph2 = 0;
    uint32_t* editor_bake;
    uint32_t* game_bake;
    uint32_t* full;

    check(flags != NULL, "flags");
    stamp_window(mm, flags, size);
    /* The editor's bake (no player) and the game's, of the same level. */
    editor_bake = minimap_bake_argb(mm, 0, flags, &pw, &ph);
    minimap_dirty_clear(mm);
    game_bake = minimap_bake_argb(mm, 0, flags, &pw2, &ph2);
    check(pw == size * 4 && ph == size * 4 && pw == pw2 && ph == ph2, "a window's bake is 4 px a tile");
    check(memcmp(editor_bake, game_bake, (size_t)pw * ph * sizeof(uint32_t)) == 0,
        "the bake without a player is the game's picture");
    check(minimap_dirty_count(mm) == 0, "a bake consumes nothing: the list was cleared by its consumer");

    /* Paint three tiles another floor, open a door's wall: what an edit's
     * world rebuild stamps. */
    minimap_set_tile_color(mm, 10, 20, 0, 0xC0C000u, MINIMAP_BACKGROUND);
    minimap_set_tile_color(mm, 11, 20, 0, 0xC0C000u, MINIMAP_BACKGROUND);
    minimap_set_tile_color(mm, 12, 20, 0, 0xC0C000u, MINIMAP_BACKGROUND);
    minimap_add_tile_wall(mm, 40, 41, 0, MINIMAP_DOOR_EAST);
    check(minimap_dirty_count(mm) == 4, "the dirty list names the four edited columns");
    for( int i = 0; i < mm->dirty_count; i++ )
        minimap_bake_redraw_tile(mm, editor_bake, pw, ph, 0, flags, mm->dirty_x[i], mm->dirty_z[i]);
    minimap_dirty_clear(mm);
    full = minimap_bake_argb(mm, 0, flags, &pw2, &ph2);
    check(memcmp(editor_bake, full, (size_t)pw * ph * sizeof(uint32_t)) == 0,
        "the dirty tiles redrawn alone equal a full rebake");
    check(memcmp(editor_bake, game_bake, (size_t)pw * ph * sizeof(uint32_t)) != 0, "and the edit did change it");

    /* Level 1 is another picture: the active level picks it. */
    {
        uint32_t* up = minimap_bake_argb(mm, 1, flags, &pw2, &ph2);
        check(memcmp(up, full, (size_t)pw * ph * sizeof(uint32_t)) != 0, "the active level is what is baked");
        free(up);
    }
    free(editor_bake);
    free(game_bake);
    free(full);
    free(flags);
    minimap_free(mm);
}

int
main(void)
{
    test_mapping();
    test_controls();
    test_follow();
    test_sentences();
    test_bake();
    printf("editor_minimap_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
