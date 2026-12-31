#include "test_harness.h"

#include <stdlib.h>

void
test_dirty_marking(void)
{
    printf("TEST: dirty marking\n");

    struct UITree* tree = UITree_New(16);
    TEST_ASSERT(tree != NULL, "UITree_New");

    int32_t layer = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 100, 0, 0, 200, 150);
    int32_t rect = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 101, 5, 5, 40, 30);
    TEST_ASSERT(layer >= 0 && rect >= 0, "push nodes");

    TEST_ASSERT(UITree_CompIsDirty(tree, layer) == 1, "push marks layer dirty");
    TEST_ASSERT(UITree_CompIsDirty(tree, rect) == 1, "push marks rect dirty");
    TEST_ASSERT(UITree_NodeNeedsEmit(tree, rect), "needs emit when dirty");

    UITree_ClearNodeDirty(tree, rect);
    TEST_ASSERT(UITree_CompIsDirty(tree, rect) == 0, "clear dirty");
    TEST_ASSERT(!UITree_NodeNeedsEmit(tree, rect), "no emit when clean");

    UITree_MarkNodeDirty(tree, rect);
    TEST_ASSERT(UITree_CompIsDirty(tree, rect) == 1, "mark node dirty");

    UITree_ClearNodeDirty(tree, layer);
    UITree_ClearNodeDirty(tree, rect);
    UITree_MarkAllDirty(tree);
    TEST_ASSERT(UITree_CompIsDirty(tree, layer) == 1, "mark all dirty layer");
    TEST_ASSERT(UITree_CompIsDirty(tree, rect) == 1, "mark all dirty rect");

    /* always_dirty keeps emit after clear */
    UITree_CompSetAlwaysDirty(tree, rect, 1);
    UITree_ClearNodeDirty(tree, rect);
    TEST_ASSERT(UITree_NodeNeedsEmit(tree, rect), "always_dirty still needs emit");
    UITree_CompSetAlwaysDirty(tree, rect, 0);
    TEST_ASSERT(!UITree_NodeNeedsEmit(tree, rect), "cleared always_dirty");

    /* Frame always-dirty types */
    int32_t world = UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_WORLD, -1, 0, 0, 100, 100);
    int32_t compass = UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_COMPASS, -1, 0, 0, 32, 32);
    UITree_ClearNodeDirty(tree, world);
    UITree_ClearNodeDirty(tree, compass);
    UITree_MarkFrameAlwaysDirtyTypes(tree);
    TEST_ASSERT(UITree_CompIsDirty(tree, world) == 1, "world dirty after frame mark");
    TEST_ASSERT(UITree_CompAlwaysDirty(tree, world) == 1, "world always_dirty set");
    TEST_ASSERT(UITree_CompAlwaysDirty(tree, compass) == 1, "compass always_dirty set");
    TEST_ASSERT(UITree_TypeIsAlwaysDirtyFrame(UIELEM_BUILTIN_MINIMAP), "minimap always-dirty type");
    TEST_ASSERT(!UITree_TypeIsAlwaysDirtyFrame(UIELEM_RS_RECT), "rect not always-dirty type");

    /* Apply_* re-dirties */
    UITree_ClearNodeDirty(tree, layer);
    TEST_ASSERT(UITree_ApplyHide(tree, 100, 1), "apply hide");
    TEST_ASSERT(UITree_CompIsDirty(tree, layer) == 1, "apply hide dirties");

    struct UITreeNodeSpec text_spec;
    memset(&text_spec, 0, sizeof(text_spec));
    text_spec.type = UIELEM_RS_TEXT;
    text_spec.component_id = 102;
    text_spec.x = 0;
    text_spec.y = 0;
    text_spec.width = 50;
    text_spec.height = 20;
    text_spec.u.rs_text.font_id = 1;
    text_spec.u.rs_text.text = "hi";
    int32_t text = UITree_Push(tree, layer, &text_spec);
    UITree_ClearNodeDirty(tree, text);
    TEST_ASSERT(UITree_ApplyText(tree, 102, "bye"), "apply text");
    TEST_ASSERT(UITree_CompIsDirty(tree, text) == 1, "apply text dirties");

    /* Typed by-index mutation owns all of its cache impacts.  Geometry makes
     * layout stale; paint-only fields do not, and repeated values are quiet. */
    {
        int32_t const graphic =
            UITree_TestPushXy(tree, layer, UIELEM_RS_GRAPHIC, 103, 10, 10, 16, 16);
        int32_t const arc = UITree_TestPushXy(tree, layer, UIELEM_RS_ARC, 104, 0, 0, 20, 20);
        int32_t const model =
            UITree_TestPushXy(tree, layer, UIELEM_RS_MODEL, 105, 0, 0, 40, 40);
        int32_t const minimenu =
            UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_MINIMENU, 106, 0, 0, 0, 0);
        uint32_t dirty_before;

        TEST_ASSERT(graphic >= 0 && arc >= 0 && model >= 0 && minimenu >= 0,
                    "typed-setter nodes pushed");
        UITree_TestResolve(tree);

        UITree_ClearNodeDirty(tree, rect);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetPositionAt(tree, rect, 8, 9), "set position at");
        TEST_ASSERT(UITree_CompX(tree, rect) == 8 &&
                        UITree_CompY(tree, rect) == 9,
                    "position fields changed");
        TEST_ASSERT(!UITree_CompLayoutResolved(tree, rect) && tree->layout_stale,
                    "position invalidates its box and layout walk");
        TEST_ASSERT(UITree_CompIsDirty(tree, rect) && tree->dirty_gen != dirty_before,
                    "position invalidates retained emit");

        UITree_TestResolve(tree);
        UITree_ClearNodeDirty(tree, rect);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetPositionAt(tree, rect, 8, 9), "repeat position at");
        TEST_ASSERT(!tree->layout_stale && UITree_CompLayoutResolved(tree, rect),
                    "same position leaves layout current");
        TEST_ASSERT(!UITree_CompIsDirty(tree, rect) && tree->dirty_gen == dirty_before,
                    "same position is emit-quiet");

        TEST_ASSERT(UITree_SetXYBoxAt(tree, rect, 12, 13, 48, 34), "set explicit XY box at");
        TEST_ASSERT(UITree_CompPositionKind(tree, rect) == UIPOS_XY &&
                        UITree_CompX(tree, rect) == 12 &&
                        UITree_CompY(tree, rect) == 13 &&
                        UITree_CompWidth(tree, rect) == 48 &&
                        UITree_CompHeight(tree, rect) == 34 &&
                        tree->layout_stale,
                    "explicit XY box changes all geometry through one impact");
        UITree_TestResolve(tree);

        TEST_ASSERT(UITree_SetSizeModesAt(tree, rect, 50, 35, 0, 0), "set size modes at");
        TEST_ASSERT(!UITree_CompLayoutResolved(tree, rect) && tree->layout_stale,
                    "size modes invalidate layout");
        UITree_TestResolve(tree);

        UITree_ClearNodeDirty(tree, layer);
        TEST_ASSERT(UITree_SetScrollSizeAt(tree, layer, 300, 400), "set scroll size at");
        TEST_ASSERT(!UITree_CompLayoutResolved(tree, layer) &&
                        !UITree_CompLayoutResolved(tree, rect),
                    "scroll extent invalidates child coordinate-space boxes");
        UITree_TestResolve(tree);
        UITree_ClearNodeDirty(tree, layer);
        TEST_ASSERT(UITree_SetScrollPosAt(tree, layer, 4, 6), "set scroll position at");
        TEST_ASSERT(!tree->layout_stale && UITree_CompLayoutResolved(tree, layer),
                    "scroll offset is paint-only for cached boxes");
        TEST_ASSERT(UITree_CompIsDirty(tree, layer), "scroll offset invalidates emit");

        UITree_ClearNodeDirty(tree, text);
        TEST_ASSERT(UITree_SetTextAt(tree, text, "typed"), "set text at");
        TEST_ASSERT(strcmp(UITree_CompRsText(tree, text)->text, "typed") == 0,
                    "typed text copied");
        TEST_ASSERT(!tree->layout_stale && UITree_CompIsDirty(tree, text),
                    "text is paint-only");

        UITree_ClearNodeDirty(tree, graphic);
        TEST_ASSERT(UITree_SetGraphicAt(tree, graphic, 7, 2), "set graphic at");
        TEST_ASSERT(UITree_CompIsDirty(tree, graphic) && !tree->layout_stale,
                    "graphic is paint-only");

        UITree_ClearNodeDirty(tree, rect);
        TEST_ASSERT(UITree_SetColourAt(tree, rect, 0x123456), "set colour at");
        TEST_ASSERT(UITree_CompRsRect(tree, rect)->color == 0x123456,
                    "colour updates type payload");
        TEST_ASSERT(UITree_SetFillColourAt(tree, rect, 0x654321), "set fill colour at");
        TEST_ASSERT(UITree_SetTransparencyAt(tree, rect, 128), "set transparency at");
        TEST_ASSERT(UITree_CompFillColour(tree, rect) == 0x654321 &&
                        UITree_CompTrans(tree, rect) == 128,
                    "visual fields changed");
        TEST_ASSERT(!tree->layout_stale, "visual setters preserve layout cache");

        UITree_ClearNodeDirty(tree, minimenu);
        TEST_ASSERT(UITree_SetMinimenuFontAt(tree, minimenu, 77), "set minimenu font at");
        TEST_ASSERT(UITree_CompMinimenu(tree, minimenu)->font_id == 77 &&
                        UITree_CompIsDirty(tree, minimenu),
                    "minimenu font invalidates emit");

        UITree_ClearNodeDirty(tree, arc);
        TEST_ASSERT(UITree_SetArcAnglesAt(tree, arc, 1024, 32768), "set arc angles at");
        TEST_ASSERT(UITree_CompRsArc(tree, arc)->arc_start == 1024 &&
                        UITree_CompRsArc(tree, arc)->arc_end == 32768 &&
                        UITree_CompIsDirty(tree, arc),
                    "arc angles invalidate emit");

        UITree_ClearNodeDirty(tree, model);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetModelAt(tree, model, 321), "set model at");
        TEST_ASSERT(UITree_CompRsModel(tree, model)->gamecache_model_id == 321 &&
                        UITree_CompIsDirty(tree, model) && tree->dirty_gen != dirty_before,
                    "model replacement invalidates retained emit");
        UITree_ClearNodeDirty(tree, model);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetModelAt(tree, model, 321), "repeat model at");
        TEST_ASSERT(!UITree_CompIsDirty(tree, model) && tree->dirty_gen == dirty_before,
                    "same model replacement is emit-quiet");

        TEST_ASSERT(UITree_SetModelPoseAt(tree, model, 3, 4, 100, 200, 300, 900),
                    "set model pose at");
        TEST_ASSERT(UITree_CompRsModel(tree, model)->x_offset == 3 &&
                        UITree_CompRsModel(tree, model)->y_offset == 4 &&
                        UITree_CompRsModel(tree, model)->xan == 100 &&
                        UITree_CompRsModel(tree, model)->yan == 200 &&
                        UITree_CompRsModel(tree, model)->zan == 300 &&
                        UITree_CompRsModel(tree, model)->zoom == 900 &&
                        UITree_CompIsDirty(tree, model),
                    "model pose invalidates emit");
        TEST_ASSERT(UITree_SetModelPoseAt(tree, model, 5, 6, 101, 201, 301, 0),
                    "set model pose preserving zoom");
        TEST_ASSERT(UITree_CompRsModel(tree, model)->zoom == 900,
                    "non-positive model pose zoom preserves zoom");

        UITree_ClearNodeDirty(tree, layer);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetHideAt(tree, layer, 0), "set hide at");
        TEST_ASSERT(!UITree_CompHide(tree, layer) && UITree_CompIsDirty(tree, layer),
                    "hide changes visibility and dirties");
        TEST_ASSERT(tree->dirty_gen != dirty_before, "hide always invalidates reachability");

        UITree_ClearNodeDirty(tree, rect);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetCS1ActiveAt(tree, rect, 1), "set CS1 active at");
        TEST_ASSERT(UITree_CompCs1Active(tree, rect) && UITree_CompIsDirty(tree, rect) &&
                        tree->dirty_gen != dirty_before,
                    "CS1 active result invalidates retained emit");
        UITree_ClearNodeDirty(tree, rect);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetCS1ValueAt(tree, rect, 0, 42), "set CS1 value at");
        TEST_ASSERT(UITree_CompCs1Values(tree, rect)[0] == 42 &&
                        UITree_CompIsDirty(tree, rect) && tree->dirty_gen != dirty_before,
                    "CS1 placeholder result invalidates retained emit");

        UITree_ClearNodeDirty(tree, layer);
        dirty_before = tree->dirty_gen;
        TEST_ASSERT(UITree_SetScreenHiddenAt(tree, layer, 1), "set screen hidden at");
        TEST_ASSERT(UITree_CompScreenHidden(tree, layer) && UITree_CompIsDirty(tree, layer) &&
                        tree->dirty_gen != dirty_before,
                    "screen suppression invalidates reachability");
        TEST_ASSERT(UITree_SetScreenHiddenAt(tree, layer, 0), "release screen hidden at");

        TEST_ASSERT(!UITree_SetPositionAt(tree, -1, 0, 0), "invalid index rejected");
        TEST_ASSERT(!UITree_SetCS1ValueAt(tree, rect, UITREE_CS1_VALUE_MAX, 0),
                    "invalid CS1 value index rejected");
        TEST_ASSERT(!UITree_SetGraphicAt(tree, rect, 0, 0), "wrong graphic type rejected");
        TEST_ASSERT(!UITree_SetModelAt(tree, rect, 0), "wrong model type rejected");
        TEST_ASSERT(!UITree_SetScrollSizeAt(tree, rect, 0, 0), "wrong layer type rejected");
    }

    /* Emit-loop simulation: second frame only always_dirty */
    UITree_MarkAllDirty(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( UITree_NodeNeedsEmit(tree, i) )
            UITree_ClearNodeDirty(tree, (int32_t)i);
    }
    int need_after = 0;
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( UITree_NodeNeedsEmit(tree, i) )
            need_after++;
    }
    TEST_ASSERT(need_after >= 1, "always_dirty world/compass still need emit");
    TEST_ASSERT(!UITree_NodeNeedsEmit(tree, rect), "clean rect no emit after frame");

    UITree_Free(tree);
}

/* A layout invalidation that knows its node names it, so the resolve walks
 * that node's subtree and not the tree. Opening the bank used to sweep ten
 * thousand nodes four times: twice because a reparent named no node, twice
 * because a scroll extent invalidated every box. */
void
test_layout_named_invalidation(void)
{
    printf("TEST: layout invalidations name their node\n");

    struct UITree* tree = UITree_New(16);
    TEST_ASSERT(tree != NULL, "UITree_New");

    int32_t const a = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 200, 10, 20, 100, 100);
    int32_t const b = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 201, 300, 40, 100, 100);
    int32_t const child = UITree_TestPushXy(tree, a, UIELEM_RS_LAYER, 202, 5, 6, 50, 50);
    int32_t const grand = UITree_TestPushXy(tree, child, UIELEM_RS_RECT, 203, 1, 2, 10, 10);
    int32_t const other = UITree_TestPushXy(tree, b, UIELEM_RS_RECT, 204, 7, 8, 10, 10);
    TEST_ASSERT(a >= 0 && b >= 0 && child >= 0 && grand >= 0 && other >= 0, "push nodes");
    UITree_TestResolve(tree);
    TEST_ASSERT(UITree_CompAbsX(tree, child) == 15 &&
                    UITree_CompAbsY(tree, child) == 26 &&
                    UITree_CompAbsX(tree, grand) == 16 &&
                    UITree_CompAbsY(tree, grand) == 28 &&
                    UITree_CompAbsX(tree, other) == 307 &&
                    UITree_CompAbsY(tree, other) == 48,
                "boxes before");

    /* A reparent: the node that moved and its descendants, and no sweep. */
    TEST_ASSERT(UITree_Reparent(tree, child, b), "reparent");
    TEST_ASSERT(tree->layout_stale && !tree->layout_dirty_overflow,
                "a reparent names its node");
    TEST_ASSERT(UITree_CompLayoutResolved(tree, other) &&
                    UITree_CompLayoutResolved(tree, a),
                "a reparent leaves every other box resolved");
    UITree_TestResolve(tree);
    TEST_ASSERT(UITree_CompAbsX(tree, child) == 305 &&
                    UITree_CompAbsY(tree, child) == 46 &&
                    UITree_CompAbsX(tree, grand) == 306 &&
                    UITree_CompAbsY(tree, grand) == 48,
                "the reparented subtree takes its new parent's box");
    TEST_ASSERT(UITree_CompAbsX(tree, other) == 307 &&
                    UITree_CompAbsY(tree, other) == 48 && !tree->layout_stale,
                "its new siblings keep theirs");

    /* A scroll extent: the layer and its direct children, and no sweep. */
    TEST_ASSERT(UITree_SetScrollSizeAt(tree, b, 300, 400), "set scroll size");
    TEST_ASSERT(tree->layout_stale && !tree->layout_dirty_overflow,
                "a scroll extent names its layer");
    TEST_ASSERT(!UITree_CompLayoutResolved(tree, b) &&
                    !UITree_CompLayoutResolved(tree, child) &&
                    !UITree_CompLayoutResolved(tree, other),
                "the layer and its children read as unresolved");
    TEST_ASSERT(UITree_CompLayoutResolved(tree, a),
                "a layer elsewhere in the tree does not");
    UITree_TestResolve(tree);
    TEST_ASSERT(UITree_CompLayoutResolved(tree, b) &&
                    UITree_CompLayoutResolved(tree, child) &&
                    UITree_CompLayoutResolved(tree, other) &&
                    UITree_CompLayoutResolved(tree, grand) && !tree->layout_stale,
                "one resolve settles them");

    /* Two hundred seeds, deepest first and then an ancestor of all of them:
     * the seed sort is linear now, and its order is still shallowest first. */
    {
        int32_t rows[200];
        for( int i = 0; i < 200; i++ )
        {
            rows[i] = UITree_TestPushXy(tree, child, UIELEM_RS_RECT, 1000 + i, i, 2 * i, 4, 4);
            TEST_ASSERT(rows[i] >= 0, "push row");
        }
        UITree_TestResolve(tree);
        for( int i = 0; i < 200; i++ )
            TEST_ASSERT(UITree_SetPositionAt(tree, rows[i], i + 1, 2 * i + 1), "move row");
        TEST_ASSERT(UITree_SetPositionAt(tree, b, 400, 50), "move their grandparent");
        TEST_ASSERT(!tree->layout_dirty_overflow && tree->layout_dirty_count == 201,
                    "201 seeds, none of them a sweep");
        UITree_TestResolve(tree);
        TEST_ASSERT(UITree_CompAbsX(tree, child) == 405 &&
                        UITree_CompAbsY(tree, child) == 56,
                    "the moved ancestor's child follows it");
        TEST_ASSERT(UITree_CompAbsX(tree, rows[0]) == 406 &&
                        UITree_CompAbsY(tree, rows[0]) == 57 &&
                        UITree_CompAbsX(tree, rows[199]) == 605 &&
                        UITree_CompAbsY(tree, rows[199]) == 455,
                    "every seeded row lands under the ancestor's new box");
        TEST_ASSERT(UITree_CompAbsX(tree, other) == 407 &&
                        UITree_CompAbsY(tree, other) == 58,
                    "and so does a node that was not a seed");
    }

    UITree_Free(tree);
}
