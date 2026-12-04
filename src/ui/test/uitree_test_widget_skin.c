/*
 * Native re-skin through the widget API: a plugin retains art and/or a mask on
 * a native picture-bearing widget, the emit walk applies it last and only while
 * the native widget shows a graphic, and reset/release take it back.
 */
#include "test_harness.h"
#include "uitree_frame.h"

static struct UITreeEmitDesc const* desc_for(struct UITreeEmitBuffer const* buffer, int32_t node, enum UITreeEmitKind kind)
{
    for( int i = 0; i < buffer->count; i++ )
        if( buffer->cmds[i].node_index == node && buffer->cmds[i].kind == kind ) return &buffer->cmds[i];
    return NULL;
}

void test_widget_skin(void)
{
    struct UITree* tree = UITree_New(16);
    struct UITreeHost host;
    struct TestHostState state;
    struct UITreeEmitBuffer buffer;
    int32_t root = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 795 << 16, 0, 0, 765, 503);
    int32_t sprite = UITree_TestPushXy(tree, root, UIELEM_BUILTIN_SPRITE, -1, 0, 0, 100, 100);
    int32_t compass = UITree_TestPushXy(tree, root, UIELEM_BUILTIN_COMPASS, -1, 10, 10, 32, 32);
    int32_t minimap = UITree_TestPushXy(tree, root, UIELEM_BUILTIN_MINIMAP, (795 << 16) | 4, 50, 50, 100, 100);
    int32_t rect = UITree_TestPushXy(tree, root, UIELEM_RS_RECT, (795 << 16) | 5, 200, 200, 10, 10);
    int32_t owned = UITree_WidgetCreateGraphic(tree, UITree_RefAt(tree, root), 9, "own");
    UITree_CompSpriteMut(tree, sprite)->scene_id = 5;
    UITree_CompSpriteMut(tree, compass)->scene_id = 6;
    UITree_CompSpriteMut(tree, compass)->mask_scene_id = 7;
    UITree_CompMinimapMut(tree, minimap)->mask_scene_id = 8;
    tree->mask_keep_opaque = 1;
    TEST_ASSERT(owned >= 0 && UITree_WidgetSetGraphic(tree, UITree_RefAt(tree, owned), 9, 950, 8, 8), "an owned image control exists");
    UITree_TestHostInit(&host, &state);
    state.minimap_scene_id = 123;
    UITree_TestResolve(tree);
    UITree_EmitBufferInit(&buffer);
#define PUBLISH() do { UITree_TestResolve(tree); buffer.count = 0; UITree_EmitWalk(tree, &host, &buffer, -1); } while( 0 )
    PUBLISH();
    struct UITreeEmitDesc const* d;
    d = desc_for(&buffer, sprite, UITREE_EMIT_SPRITE);
    TEST_ASSERT(d && d->scene_id == 5, "the native sprite emits its own art");
    d = desc_for(&buffer, compass, UITREE_EMIT_COMPASS);
    TEST_ASSERT(d && d->scene_id == 6 && d->mask_scene_id == 7 && d->mask_keep_opaque == 1, "the native compass emits its art, mask and era polarity");
    d = desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP);
    TEST_ASSERT(d && d->mask_scene_id == 8 && d->mask_keep_opaque == 1, "the native minimap emits its mask and era polarity");

    struct UITreeNodeRef const rs = UITree_RefAt(tree, sprite), rc = UITree_RefAt(tree, compass),
                              rm = UITree_RefAt(tree, minimap), rr = UITree_RefAt(tree, rect), ro = UITree_RefAt(tree, owned);
    TEST_ASSERT(UITree_WidgetSetArt(tree, rs, 7, 900) && UITree_WidgetSetArt(tree, rc, 7, 901) &&
                UITree_WidgetSetMask(tree, rc, 7, 902) && UITree_WidgetSetMask(tree, rm, 7, 0),
                "art on sprite and compass, masks on compass and minimap are accepted");
    TEST_ASSERT(!UITree_WidgetSetArt(tree, rm, 7, 903), "the minimap has no art to replace");
    TEST_ASSERT(!UITree_WidgetSetMask(tree, rr, 7, 903), "a rect has no mask");
    TEST_ASSERT(!UITree_WidgetSetArt(tree, rs, 7, 0), "art needs a scene id");
    TEST_ASSERT(!UITree_WidgetSetArt(tree, ro, 9, 904) && !UITree_WidgetSetArt(tree, ro, 7, 904),
                "owned controls take their picture through set_image, not a skin");
    PUBLISH();
    d = desc_for(&buffer, sprite, UITREE_EMIT_SPRITE);
    printf("WIDGET_SKIN sprite art=%d compass art/mask=%d/%d keep=%d minimap mask=%d keep=%d\n",
           d ? d->scene_id : -1,
           desc_for(&buffer, compass, UITREE_EMIT_COMPASS) ? desc_for(&buffer, compass, UITREE_EMIT_COMPASS)->scene_id : -1,
           desc_for(&buffer, compass, UITREE_EMIT_COMPASS) ? desc_for(&buffer, compass, UITREE_EMIT_COMPASS)->mask_scene_id : -1,
           desc_for(&buffer, compass, UITREE_EMIT_COMPASS) ? desc_for(&buffer, compass, UITREE_EMIT_COMPASS)->mask_keep_opaque : -1,
           desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP) ? desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP)->mask_scene_id : -1,
           desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP) ? desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP)->mask_keep_opaque : -1);
    TEST_ASSERT(d && d->scene_id == 900 && d->atlas_index == 0, "the sprite wears the plugin art");
    d = desc_for(&buffer, compass, UITREE_EMIT_COMPASS);
    TEST_ASSERT(d && d->scene_id == 901 && d->mask_scene_id == 902 && d->mask_keep_opaque == 0,
                "the compass wears plugin art and a transparent-is-window plugin mask");
    d = desc_for(&buffer, minimap, UITREE_EMIT_MINIMAP);
    TEST_ASSERT(d && d->mask_scene_id == 0 && d->mask_keep_opaque == 0, "an empty plugin mask draws the minimap unmasked");

    /* Latest writer wins; resetting that writer reveals the earlier one. */
    TEST_ASSERT(UITree_WidgetSetArt(tree, rs, 8, 950), "a second owner re-skins the sprite");
    PUBLISH();
    d = desc_for(&buffer, sprite, UITREE_EMIT_SPRITE);
    TEST_ASSERT(d && d->scene_id == 950, "the latest writer's art shows");
    TEST_ASSERT(UITree_WidgetReset(tree, rs, 8), "the later owner resets");
    PUBLISH();
    d = desc_for(&buffer, sprite, UITREE_EMIT_SPRITE);
    TEST_ASSERT(d && d->scene_id == 900, "the remaining owner's art is revealed");

    /* Releasing the image drops every skin naming it; the mask edit survives. */
    TEST_ASSERT(UITree_WidgetClearSkin(tree, 901) == 1, "one skin named the released image");
    PUBLISH();
    d = desc_for(&buffer, compass, UITREE_EMIT_COMPASS);
    TEST_ASSERT(d && d->scene_id == 6 && d->mask_scene_id == 902, "released art reveals the native compass; the mask stays");
    TEST_ASSERT(UITree_WidgetReset(tree, rc, 7), "the compass owner resets");
    PUBLISH();
    d = desc_for(&buffer, compass, UITREE_EMIT_COMPASS);
    TEST_ASSERT(d && d->mask_scene_id == 7 && d->mask_keep_opaque == 1, "reset restores the native mask and its polarity");

    /* A native widget that stopped showing a graphic is not resurrected by a skin. */
    UITree_CompSpriteMut(tree, sprite)->scene_id = 0;
    UITree_MarkNodeDirty(tree, sprite);
    PUBLISH();
    TEST_ASSERT(desc_for(&buffer, sprite, UITREE_EMIT_SPRITE) == NULL, "a skin does not substitute for a graphic the lane took away");
#undef PUBLISH
    UITree_EmitBufferFree(&buffer);
    UITree_Free(tree);
}

static struct UITreeEmitDesc const* desc_of(struct UITreeEmitBuffer const* buffer, int32_t node)
{
    for( int i = 0; i < buffer->count; i++ )
        if( buffer->cmds[i].node_index == node ) return &buffer->cmds[i];
    return NULL;
}

/*
 * A script rebuild -- cc_deleteall, then cc_create of the same child -- keeps a
 * plugin's re-skin on the rebuilt node for the frame the rebuild happens in.
 * The skin used to be freed with the old node, so that frame emitted the
 * lane's own art: the chatbox backing flickered on every chat filter click.
 * A delete nothing recreates before the emit drops its edits, and a create of a
 * different type at the same sub id does not take them.
 */
void test_widget_skin_survives_cc_rebuild(void)
{
    struct UITree* tree = UITree_New(16);
    struct UITreeHost host;
    struct TestHostState state;
    struct UITreeEmitBuffer buffer;
    int32_t const root = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 162 << 16, 0, 0, 519, 165);
    int const root_cid = UITree_CompComponentId(tree, root);
    int32_t backing = UITree_CcCreate(tree, root, root_cid, 5, 0);
    struct UITreeEmitDesc const* d;

    TEST_ASSERT(backing >= 0, "a script-created graphic exists");
    UITree_CompRsGraphicMut(tree, backing)->scene_id = 40;
    UITree_TestHostInit(&host, &state);
    UITree_EmitBufferInit(&buffer);
#define PUBLISH() do { UITree_TestResolve(tree); buffer.count = 0; UITree_EmitWalk(tree, &host, &buffer, -1); } while( 0 )
    TEST_ASSERT(UITree_WidgetSetArt(tree, UITree_RefAt(tree, backing), 7, 900), "a plugin re-skins it");
    PUBLISH();
    d = desc_of(&buffer, backing);
    TEST_ASSERT(d && d->scene_id == 900, "the graphic wears the plugin art");

    /* The rebuild, as toplevel_chatbox_background runs it. */
    UITree_CcDeleteAll(tree, root);
    backing = UITree_CcCreate(tree, root, root_cid, 5, 0);
    TEST_ASSERT(backing >= 0, "the script creates the graphic again");
    UITree_CompRsGraphicMut(tree, backing)->scene_id = 40;
    PUBLISH();
    d = desc_of(&buffer, backing);
    TEST_ASSERT(d && d->scene_id == 900, "the rebuilt graphic still wears the plugin art the frame it is rebuilt");

    /* cc_create over the same sub id is the other rebuild shape. */
    backing = UITree_CcCreate(tree, root, root_cid, 5, 0);
    UITree_CompRsGraphicMut(tree, backing)->scene_id = 40;
    PUBLISH();
    d = desc_of(&buffer, backing);
    TEST_ASSERT(d && d->scene_id == 900, "a create that replaces the child in place keeps the art");

    /* A delete with no create before the emit loses its edits. */
    UITree_CcDeleteAll(tree, root);
    PUBLISH();
    TEST_ASSERT(tree->parked_edit_count == 0, "an unclaimed parked edit is dropped at emit");
    backing = UITree_CcCreate(tree, root, root_cid, 5, 0);
    UITree_CompRsGraphicMut(tree, backing)->scene_id = 40;
    PUBLISH();
    d = desc_of(&buffer, backing);
    TEST_ASSERT(d && d->scene_id == 40, "a child created after the emit is a new node with the lane's art");

    /* A different TYPE at the same sub id is a different node. */
    TEST_ASSERT(UITree_WidgetSetArt(tree, UITree_RefAt(tree, backing), 7, 900), "re-skinned again");
    UITree_CcDeleteAll(tree, root);
    int32_t const rect = UITree_CcCreate(tree, root, root_cid, 3, 0);
    TEST_ASSERT(rect >= 0 && UITree_CompWidgetGeometry(tree, rect) == NULL,
                "a rect created at the graphic's sub id does not take the graphic's skin");
#undef PUBLISH
    UITree_EmitBufferFree(&buffer);
    UITree_Free(tree);
}
