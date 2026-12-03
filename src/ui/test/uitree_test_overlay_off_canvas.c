/*
 * An entity-overlay layer wholly off the canvas draws and hits nothing, so the
 * App hiding it once (projection_hidden) instead of moving it every frame
 * changes no picture and no hit: the claim app_entity_overlay_layout's
 * off-canvas early out rests on, at all four edges, with the emit list
 * compared byte for byte hidden against shown.
 */
#include "test_harness.h"

#define QF_W UITREE_LAYOUT_ROOT_W
#define QF_H UITREE_LAYOUT_ROOT_H
#define QF_STRIP_W 42

/* The resizable toplevel's shape (uitree_test_canvas_floor.c), plus a text
 * label in the carved area and an entity overlay with one layer. */
struct QfScene
{
    struct UITree* tree;
    int32_t root, strip, area, core, label, overlay, layer, layer_child;
};

static void
qf_scene_build(struct QfScene* s)
{
    memset(s, 0, sizeof(*s));
    s->tree = UITree_New(16);
    struct UITree* tree = s->tree;
    tree->layer_clip_compounds = 1;
    s->root = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 1, 0, 0, 0, 0);
    UITree_SetSizeModesAt(tree, s->root, 0, 0, 1, 1);
    s->strip = UITree_TestPushXy(tree, s->root, UIELEM_RS_LAYER, 2, 0, 0, QF_STRIP_W, 0);
    UITree_SetSizeModesAt(tree, s->strip, QF_STRIP_W, 0, 0, 1);
    UITree_SetPositionModesAt(tree, s->strip, 0, 0, 2, 0);
    s->area = UITree_TestPushXy(tree, s->root, UIELEM_RS_LAYER, 3, 0, 0, QF_STRIP_W, 0);
    UITree_SetSizeModesAt(tree, s->area, QF_STRIP_W, 0, 1, 1);
    s->core = UITree_TestPushXy(tree, s->area, UIELEM_RS_RECT, 4, 0, 0, QF_W + 100, 100);
    UITree_SetSizeModesAt(tree, s->core, QF_W + 100, 100, 0, 0);
    s->label = UITree_TestPushXy(tree, s->area, UIELEM_RS_TEXT, 5, 10, 58, 200, 15);
    s->overlay = UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_ENTITY_OVERLAY, 6, 0, 0, QF_W, QF_H);
    s->layer = UITree_EntityOverlayCreateLayer(tree, 0, 60, 60);
    s->layer_child = UITree_TestPushXy(tree, s->layer, UIELEM_RS_RECT, 7, 3, 7, 36, 32);
    UITree_TestResolve(tree);
}

static int
qf_emit_mentions(struct UITreeEmitBuffer const* emit, int component_id)
{
    for( int i = 0; i < emit->count; i++ )
        if( emit->cmds[i].component_id == component_id )
            return 1;
    return 0;
}

static void
qf_off_canvas_overlay(void)
{
    struct QfScene s;
    qf_scene_build(&s);
    struct UITree* tree = s.tree;
    struct TestHostState hs;
    struct UITreeHost host;
    struct UITreeEmitBuffer shown;
    struct UITreeEmitBuffer hidden;

    printf("TEST: overlay layout -- an overlay layer wholly off the canvas draws and hits nothing\n");
    UITree_TestHostInit(&host, &hs);
    int const child_id = tree->components[s.layer_child].component_id;

    /* On canvas: the child draws (the fixture is honest). */
    UITree_EntityOverlaySetLayerPosition(tree, s.layer, 100, 80);
    UITree_TestResolve(tree);
    UITree_EmitBufferInit(&shown);
    UITree_EmitWalk(tree, &host, &shown, -1);
    TEST_ASSERT(qf_emit_mentions(&shown, child_id), "an on-canvas overlay layer's child draws");
    UITree_EmitBufferFree(&shown);

    /* Off every edge: the full walk emits nothing for it, and the list is the
     * same with the layer projection-hidden -- which is what the App does. */
    int const spots[4][2] = { { QF_W + 216, 80 }, { -222, 80 }, { 100, QF_H + 5 }, { 100, -61 } };
    for( int k = 0; k < 4; k++ )
    {
        UITree_SetProjectionHiddenAt(tree, s.layer, 0);
        UITree_EntityOverlaySetLayerPosition(tree, s.layer, spots[k][0], spots[k][1]);
        UITree_TestResolve(tree);
        UITree_EmitBufferInit(&shown);
        UITree_EmitWalk(tree, &host, &shown, -1);
        TEST_ASSERT(!qf_emit_mentions(&shown, child_id), "an off-canvas overlay layer draws nothing");
        int const hit_x = tree->components[s.layer_child].position.abs_x + 1;
        int const hit_y = tree->components[s.layer_child].position.abs_y + 1;
        int32_t collected[16];
        int const n = UITree_CollectNodesAt(tree, &host, hit_x, hit_y, collected, 16);
        for( int i = 0; i < n; i++ )
            TEST_ASSERT(collected[i] != s.layer_child && collected[i] != s.layer,
                "an off-canvas overlay layer is not hit");

        UITree_SetProjectionHiddenAt(tree, s.layer, 1);
        UITree_TestResolve(tree);
        UITree_EmitBufferInit(&hidden);
        UITree_EmitWalk(tree, &host, &hidden, -1);
        TEST_ASSERT(shown.count == hidden.count, "hiding an off-canvas layer leaves the list's length");
        if( shown.count == hidden.count )
            TEST_ASSERT(!memcmp(shown.cmds, hidden.cmds, (size_t)shown.count * sizeof(*shown.cmds)),
                "hiding an off-canvas layer leaves every descriptor byte-identical");
        UITree_EmitBufferFree(&shown);
        UITree_EmitBufferFree(&hidden);
    }

    /* Back on canvas and shown: it draws again. */
    UITree_SetProjectionHiddenAt(tree, s.layer, 0);
    UITree_EntityOverlaySetLayerPosition(tree, s.layer, 120, 90);
    UITree_TestResolve(tree);
    UITree_EmitBufferInit(&shown);
    UITree_EmitWalk(tree, &host, &shown, -1);
    TEST_ASSERT(qf_emit_mentions(&shown, child_id), "a returning overlay layer draws again");
    UITree_EmitBufferFree(&shown);
    UITree_Free(tree);
}

void
test_overlay_off_canvas(void)
{
    qf_off_canvas_overlay();
}
