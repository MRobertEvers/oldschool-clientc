#include "test_harness.h"
#include "uitree_interact.h"

#include <stdlib.h>

/* The composed strings of descs filled one at a time (UITree_EmitFill). */
static struct UITreeEmitText g_test_emit_text;

static uint32_t
count_hook_blocks(struct UITree const* tree)
{
    uint32_t n = 0;
    for( uint32_t i = 0; i < tree->component_count; i++ )
        if( !tree->components[i].freed && tree->components[i].runtime_hooks )
            n++;
    return n;
}

static int
free_list_len(struct UITree const* tree)
{
    int n = 0;
    for( int32_t i = tree->free_head; i >= 0; i = tree->components[i].free_next )
        n++;
    return n;
}

/*
 * Copy of `rs_cs2_hooks_survive_clear`, and the copy is the hazard: this file
 * asserts against its own mirror, so the two drifting apart is invisible here
 * by construction. It drifted once — the mirror and the original both counted
 * only the click-shaped hooks, so a node whose only hooks were hover hooks had
 * its whole block freed by a clear the lines below take care to survive. Move
 * them together.
 */
static int
hooks_survive_clear(struct UITreeRuntimeHooks const* hooks)
{
    return hooks->on_op.script_id > 0 || hooks->on_click.script_id > 0 ||
           hooks->on_hold.script_id > 0 || hooks->on_click_repeat.script_id > 0 ||
           hooks->on_release.script_id > 0 || hooks->on_target_enter.script_id > 0 ||
           hooks->on_target_leave.script_id > 0 || hooks->on_drag.script_id > 0 ||
           hooks->on_drag_complete.script_id > 0 ||
           hooks->on_mouse_over.script_id > 0 || hooks->on_mouse_leave.script_id > 0 ||
           hooks->on_mouse_repeat.script_id > 0 || hooks->on_scroll_wheel.script_id > 0;
}

/* Mirror RS_CS2Host_ClearHooksForInterfaceGroup's per-node policy: clear
 * reactive slots, keep click/op/drag, free the block only when nothing
 * interactive remains. */
static void
clear_reactive_hooks_at(struct UITree* tree, int32_t idx)
{
    struct UITreeRuntimeHooks* hooks = tree->components[idx].runtime_hooks;
    if( !hooks )
        return;
    UITree_HookClear(&hooks->on_timer);
    UITree_HookClear(&hooks->on_key);
    UITree_HookClear(&hooks->on_var_transmit);
    UITree_HookClear(&hooks->on_inv_transmit);
    UITree_HookClear(&hooks->on_misc_transmit);
    UITree_HookClear(&hooks->on_friend_transmit);
    UITree_HookClear(&hooks->on_dialog_abort);
    UITree_HookClear(&hooks->on_resize);
    UITree_HookClear(&hooks->on_sub_change);
    if( !hooks_survive_clear(hooks) )
        UITree_FreeHooksAt(tree, idx);
    else
        UITree_SyncHookMembership(tree, idx);
}

static void
clear_reactive_hooks_for_group(struct UITree* tree, int group_id)
{
    struct UITreeNodeSet const* gset = UITree_GroupNodes(tree, group_id);
    int gi;
    if( !gset )
        return;
    for( gi = 0; gi < gset->count; gi++ )
    {
        int32_t idx = gset->slots[gi];
        int cid = tree->components[idx].component_id;
        if( cid < 0 || ((cid >> 16) & 0xffff) != group_id )
            continue;
        if( tree->components[idx].runtime_hooks )
            clear_reactive_hooks_at(tree, idx);
    }
}

void
test_open_close_steady(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec root_spec;
    struct UITreeNodeSpec panel_spec;
    struct UITreeNodeSpec leaf_spec;
    int32_t root;
    int32_t panel;
    uint32_t baseline_count;
    uint32_t baseline_hooks;
    int cycle;

    printf("TEST: open/close steady-state\n");

    memset(&root_spec, 0, sizeof(root_spec));
    root_spec.type = UIELEM_RS_LAYER;
    root_spec.component_id = (161 << 16) | 0;
    root_spec.width = 765;
    root_spec.height = 503;
    root = UITree_Push(tree, -1, &root_spec);
    TEST_ASSERT(root >= 0, "root push");

    memset(&panel_spec, 0, sizeof(panel_spec));
    panel_spec.type = UIELEM_RS_LAYER;
    panel_spec.component_id = (12 << 16) | 0;
    panel_spec.width = 400;
    panel_spec.height = 300;
    panel = UITree_Push(tree, root, &panel_spec);
    TEST_ASSERT(panel >= 0, "panel push");

    /* Mix of models (anim index) and hooked leaves (hook-block reclaim). */
    for( int i = 0; i < 40; i++ )
    {
        int32_t idx;
        memset(&leaf_spec, 0, sizeof(leaf_spec));
        leaf_spec.type = (i % 4 == 0) ? UIELEM_RS_MODEL : UIELEM_RS_RECT;
        leaf_spec.component_id = (12 << 16) | (i + 1);
        leaf_spec.width = 16;
        leaf_spec.height = 16;
        idx = UITree_Push(tree, panel, &leaf_spec);
        TEST_ASSERT(idx >= 0, "leaf push");
        if( i % 2 == 0 )
        {
            struct UITreeRuntimeHooks* hooks = UITree_HooksMut(&tree->components[idx]);
            hooks->on_timer.script_id = 1000 + i;
            hooks->on_click.script_id = 2000 + i;
            UITree_SyncHookMembership(tree, idx);
        }
    }

    {
        TEST_ASSERT(tree->models.count == 10, "model live set counts only RS_MODEL nodes");
        TEST_ASSERT(tree->timer_hooks.count == 20, "timer live set from hooked leaves");
        TEST_ASSERT(
            tree->models.count < (int)tree->component_count,
            "model set smaller than component_count");
        TEST_ASSERT(UITree_GroupPresent(tree, 12), "group 12 present");
        TEST_ASSERT(
            UITree_GroupNodes(tree, 12)->count == 41,
            "group 12 has panel + 40 leaves");
    }

    baseline_count = tree->component_count;
    baseline_hooks = count_hook_blocks(tree);
    TEST_ASSERT(baseline_hooks == 20, "hook blocks allocated");

    /* Open/close cycle: clear reactive hooks on "close"; interaction (on_click)
     * keeps the block. Remount re-arms timers. */
    for( cycle = 0; cycle < 8; cycle++ )
    {
        clear_reactive_hooks_for_group(tree, 12);
        TEST_ASSERT(
            count_hook_blocks(tree) == baseline_hooks,
            "close keeps interaction hook blocks");
        TEST_ASSERT(tree->timer_hooks.count == 0, "close drops timer live set");

        for( uint32_t i = 0; i < tree->component_count; i++ )
        {
            struct UITreeComponent* c = &tree->components[i];
            if( c->freed || ((c->component_id >> 16) & 0xffff) != 12 )
                continue;
            if( (c->component_id & 0xffff) == 0 )
                continue;
            if( ((c->component_id & 0xffff) - 1) % 2 != 0 )
                continue;
            {
                struct UITreeRuntimeHooks* hooks = UITree_HooksMut(c);
                hooks->on_timer.script_id = 1000;
                hooks->on_click.script_id = 2000;
                UITree_SyncHookMembership(tree, (int32_t)i);
            }
        }
        TEST_ASSERT(
            count_hook_blocks(tree) == baseline_hooks,
            "remount restores hook-block count");
        TEST_ASSERT(
            tree->timer_hooks.count == (int)baseline_hooks,
            "remount restores timer live set");
        TEST_ASSERT(
            tree->component_count == baseline_count,
            "hide-reuse keeps component_count flat across open/close");
    }

    /* Purely reactive leaf: close must free the block. */
    {
        int32_t idx;
        struct UITreeRuntimeHooks* hooks;
        memset(&leaf_spec, 0, sizeof(leaf_spec));
        leaf_spec.type = UIELEM_RS_RECT;
        leaf_spec.component_id = (12 << 16) | 99;
        leaf_spec.width = 8;
        leaf_spec.height = 8;
        idx = UITree_Push(tree, panel, &leaf_spec);
        TEST_ASSERT(idx >= 0, "reactive-only leaf");
        hooks = UITree_HooksMut(&tree->components[idx]);
        hooks->on_timer.script_id = 42;
        UITree_SyncHookMembership(tree, idx);
        clear_reactive_hooks_for_group(tree, 12);
        TEST_ASSERT(
            tree->components[idx].runtime_hooks == NULL,
            "reactive-only block freed on close");
    }

    /* CC_DELETEALL + CC_CREATE rebuild: free-list recycles, count stays flat. */
    {
        uint32_t after_rebuild;
        uint32_t before_dyn;
        int free_after_delete;
        for( int i = 0; i < 40; i++ )
        {
            int32_t idx = UITree_CcCreate(tree, panel, (12 << 16) | 0, 3, i);
            TEST_ASSERT(idx >= 0, "seed dynamic children");
        }
        before_dyn = tree->component_count;
        UITree_CcDeleteAll(tree, panel);
        free_after_delete = free_list_len(tree);
        TEST_ASSERT(free_after_delete > 0, "deleteall feeds free list");
        for( int i = 0; i < 40; i++ )
        {
            int32_t idx = UITree_CcCreate(tree, panel, (12 << 16) | 0, 3, i);
            TEST_ASSERT(idx >= 0, "rebuild dynamic children");
        }
        after_rebuild = tree->component_count;
        TEST_ASSERT(
            after_rebuild == before_dyn,
            "rebuild reuses free-list slots (component_count flat)");
    }

    UITree_Free(tree);
}

void
test_mounted_component_inherits_container_hidden(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    int32_t gameframe;
    int32_t side_slot;
    int32_t side_root;
    int32_t account_slot;
    int32_t account_root;
    int32_t account_hook;

    printf("TEST: mounted component inherits container hidden\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (161 << 16) | 0;
    gameframe = UITree_Push(tree, -1, &spec);

    spec.component_id = (161 << 16) | 78;
    side_slot = UITree_Push(tree, gameframe, &spec);

    spec.component_id = (629 << 16) | 0;
    side_root = UITree_Push(tree, -1, &spec);

    spec.component_id = (629 << 16) | 43;
    account_slot = UITree_Push(tree, side_root, &spec);

    spec.component_id = (712 << 16) | 0;
    account_root = UITree_Push(tree, -1, &spec);

    spec.type = UIELEM_RS_TEXT;
    spec.component_id = (712 << 16) | 2;
    account_hook = UITree_Push(tree, account_root, &spec);

    TEST_ASSERT(
        gameframe >= 0 && side_slot >= 0 && side_root >= 0 && account_slot >= 0 &&
            account_root >= 0 && account_hook >= 0,
        "nested mounted fixture builds");
    UITree_InterfaceParentSet(tree, (161 << 16) | 78, 629, 1);
    UITree_InterfaceParentSet(tree, (629 << 16) | 43, 712, 1);

    TEST_ASSERT(
        !UITree_ComponentOrAncestorHidden(tree, (712 << 16) | 2),
        "visible mount chain leaves child visible");

    tree->components[side_slot].behavior.hide = 1;
    TEST_ASSERT(
        UITree_ComponentOrAncestorHidden(tree, (712 << 16) | 2),
        "hidden outer mount container hides nested interface child");

    tree->components[side_slot].behavior.hide = 0;
    tree->components[account_slot].behavior.hide = 1;
    TEST_ASSERT(
        UITree_ComponentOrAncestorHidden(tree, (712 << 16) | 2),
        "hidden inner mount container hides mounted interface child");

    tree->components[account_slot].behavior.hide = 0;
    tree->components[account_root].behavior.hide = 1;
    TEST_ASSERT(
        UITree_ComponentOrAncestorHidden(tree, (712 << 16) | 2),
        "pack-local hidden ancestor still hides child");

    UITree_Free(tree);
}

/*
 * A click resolves its hook UP the tree: a leaf with no onOp/onClick of its
 * own runs the nearest ancestor's operation hook, and the row is reported
 * under that ancestor's component id -- a dynamic child of a hooked
 * container (an inventory cell, the compass dot's parent) fires the
 * container's script. onOp outranks onClick on the same node; a node with no
 * hook at all is walked through to the next ancestor that has one.
 */
void
test_click_hook_inherits_nearest_parent(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    int32_t root;
    int32_t target;
    int32_t child;
    int hook_component = -1;

    printf("TEST: a click hook resolves to the nearest hooked ancestor\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (505 << 16) | 0;
    root = UITree_Push(tree, -1, &spec);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_RECT;
    spec.component_id = (505 << 16) | 1;
    target = UITree_Push(tree, root, &spec);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_RECT;
    spec.component_id = (505 << 16) | 2;
    child = UITree_Push(tree, target, &spec);
    TEST_ASSERT(root >= 0 && target >= 0 && child >= 0, "click hook fixture");
    UITree_HooksMut(&tree->components[root])->on_click.script_id = 610;
    UITree_HooksMut(&tree->components[target])->on_op.script_id = 611;
    UITree_SyncHookMembership(tree, root);
    UITree_SyncHookMembership(tree, target);

    TEST_ASSERT(
        UITree_ResolveClickHook(tree, child, &hook_component) ==
                &UITree_Hooks(&tree->components[target])->on_op &&
            hook_component == tree->components[target].component_id,
        "a child normally inherits its nearest parent's operation hook");
    TEST_ASSERT(
        UITree_ResolveClickHook(tree, root, &hook_component) ==
                &UITree_Hooks(&tree->components[root])->on_click &&
            hook_component == tree->components[root].component_id,
        "a node with only an onClick answers with that");

    UITree_HooksMut(&tree->components[target])->on_op.script_id = 0;
    UITree_SyncHookMembership(tree, target);
    TEST_ASSERT(
        UITree_ResolveClickHook(tree, child, &hook_component) ==
                &UITree_Hooks(&tree->components[root])->on_click &&
            hook_component == tree->components[root].component_id,
        "with the parent's hook gone the walk continues to the outer ancestor");

    UITree_Free(tree);
}

/* Compass-shaped case: gameframe dynamic child keeps on_op when a sibling
 * pack (bank) is cleared — the live failure was menu ops without on_op. */
void
test_clear_hooks_preserves_sibling_on_op(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    int32_t root;
    int32_t compass_parent;
    int32_t compass;
    int32_t panel;
    int32_t leaf;
    int32_t hover_only;
    struct UITreeRuntimeHooks* hooks;

    printf("TEST: clear hooks preserves sibling on_op\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (161 << 16) | 0;
    root = UITree_Push(tree, -1, &spec);
    TEST_ASSERT(root >= 0, "gameframe root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (161 << 16) | 31;
    compass_parent = UITree_Push(tree, root, &spec);
    TEST_ASSERT(compass_parent >= 0, "compassclick");

    /* script7560 creates sub 0 then sub 1; Look North lives on the dot (sub 1
     * → packed 161:0x8001). */
    TEST_ASSERT(
        UITree_CcCreate(tree, compass_parent, (161 << 16) | 31, 4, 0) >= 0,
        "compass active child");
    compass = UITree_CcCreate(tree, compass_parent, (161 << 16) | 31, 4, 1);
    TEST_ASSERT(compass >= 0, "compass dot child");
    TEST_ASSERT(
        tree->components[compass].component_id == ((161 << 16) | 0x8001),
        "compass id is 161:0x8001");
    hooks = UITree_HooksMut(&tree->components[compass]);
    hooks->on_op.script_id = 1050;
    {
        struct UITreeMenuOptions ops_edit;
        UITree_MenuOptionsGet(tree, &tree->components[compass], &ops_edit);
        UITree_StringSetC(&ops_edit.ops[0], "Look North");
        UITree_MenuOptionsSet(tree, &tree->components[compass], &ops_edit);
    }
    UITree_SyncHookMembership(tree, compass);

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (12 << 16) | 0;
    panel = UITree_Push(tree, root, &spec);
    TEST_ASSERT(panel >= 0, "bank root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_RECT;
    spec.component_id = (12 << 16) | 1;
    leaf = UITree_Push(tree, panel, &spec);
    TEST_ASSERT(leaf >= 0, "bank leaf");
    hooks = UITree_HooksMut(&tree->components[leaf]);
    hooks->on_timer.script_id = 99;
    hooks->on_click.script_id = 88;
    UITree_SyncHookMembership(tree, leaf);

    /*
     * A label whose ONLY handlers are hover ones, which is what interface 182's
     * "Click here to logout" is: `onmouseover` and `onmouseleave` from the
     * cache, no click, no op. The clear preserves both slots and then used to
     * free the block out from under them because neither counted as a reason to
     * keep it, so the text stopped changing colour under the pointer.
     */
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_TEXT;
    spec.component_id = (12 << 16) | 2;
    hover_only = UITree_Push(tree, panel, &spec);
    TEST_ASSERT(hover_only >= 0, "hover-only label");
    hooks = UITree_HooksMut(&tree->components[hover_only]);
    hooks->on_mouse_over.script_id = 45;
    hooks->on_mouse_leave.script_id = 45;
    hooks->on_timer.script_id = 77;
    UITree_SyncHookMembership(tree, hover_only);

    clear_reactive_hooks_for_group(tree, 12);

    TEST_ASSERT(
        tree->components[hover_only].runtime_hooks != NULL,
        "a hover-only label keeps its hook block through a clear");
    TEST_ASSERT(
        tree->components[hover_only].runtime_hooks->on_mouse_over.script_id == 45 &&
            tree->components[hover_only].runtime_hooks->on_mouse_leave.script_id == 45,
        "and keeps both hover hooks");
    TEST_ASSERT(
        tree->components[hover_only].runtime_hooks->on_timer.script_id == 0,
        "while still losing its reactive on_timer");

    TEST_ASSERT(
        tree->components[compass].runtime_hooks != NULL &&
            tree->components[compass].runtime_hooks->on_op.script_id == 1050,
        "compass on_op survives sibling pack clear");
    TEST_ASSERT(
        UITree_MenuOp(tree, &tree->components[compass], 0).len != 0,
        "compass Look North op text still present");
    TEST_ASSERT(
        tree->components[leaf].runtime_hooks != NULL &&
            tree->components[leaf].runtime_hooks->on_click.script_id == 88,
        "bank on_click kept");
    TEST_ASSERT(
        tree->components[leaf].runtime_hooks->on_timer.script_id == 0,
        "bank on_timer cleared");
    TEST_ASSERT(tree->timer_hooks.count == 0, "timer live set empty after clear");

    UITree_Free(tree);
}

static int
count_live_with_component_id(
    struct UITree const* tree,
    int component_id)
{
    int n = 0;
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( tree->components[i].freed )
            continue;
        if( tree->components[i].component_id == component_id )
            n++;
    }
    return n;
}

/* Close and replace reclaim the outgoing group at EVERY mount slot (the
 * reference client's rule: unload unless the same group is being remounted),
 * so a remount cannot keep a hidden copy whose string shadows
 * FindByComponentId / ApplyText. Dialogue packs alternating in the chatbox
 * modal are where that shadowing was first seen; the slot below stands in for
 * any of them. */
void
test_mount_slot_reclaim_no_shadow_text(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    int32_t slot;
    int32_t root_a;
    int32_t text_a;
    int32_t root_b;
    int const group_a = 231;
    int const group_b = 217;
    int const text_cid = (group_a << 16) | 4;
    /* Any mount slot: the rule no longer names one. */
    int const mount_slot_uid = (162 << 16) | 567;

    printf("TEST: mount-slot reclaim — no shadowed pack text\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = mount_slot_uid;
    spec.width = 479;
    spec.height = 96;
    slot = UITree_Push(tree, -1, &spec);
    TEST_ASSERT(slot >= 0, "mount slot");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (group_a << 16) | 0;
    spec.width = 479;
    spec.height = 96;
    root_a = UITree_Push(tree, slot, &spec);
    TEST_ASSERT(root_a >= 0, "dialogue A root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_TEXT;
    spec.component_id = text_cid;
    spec.width = 100;
    spec.height = 20;
    spec.u.rs_text.font_id = 1;
    spec.u.rs_text.text = "old-name";
    text_a = UITree_Push(tree, root_a, &spec);
    TEST_ASSERT(text_a >= 0, "dialogue A name text");
    TEST_ASSERT(UITree_ApplyText(tree, text_cid, "stuck-name"), "set stuck text");
    TEST_ASSERT(
        tree->components[text_a].u.rs_text.text &&
            strcmp(tree->components[text_a].u.rs_text.text, "stuck-name") == 0,
        "stuck text applied");
    TEST_ASSERT(count_live_with_component_id(tree, text_cid) == 1, "one live A name");

    /* Replace A with B in the slot — reclaim A (not hide). */
    UITree_ReclaimInterfaceGroup(tree, group_a);
    TEST_ASSERT(!UITree_GroupPresent(tree, group_a), "group A gone after reclaim");
    TEST_ASSERT(count_live_with_component_id(tree, text_cid) == 0, "no live A name");
    TEST_ASSERT(UITree_FindByComponentId(tree, text_cid) < 0, "FindById misses A");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (group_b << 16) | 0;
    spec.width = 479;
    spec.height = 96;
    root_b = UITree_Push(tree, slot, &spec);
    TEST_ASSERT(root_b >= 0, "dialogue B root");
    TEST_ASSERT(UITree_GroupPresent(tree, group_b), "group B present");

    /* Remount A: fresh bake must start empty until ApplyText. */
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (group_a << 16) | 0;
    spec.width = 479;
    spec.height = 96;
    root_a = UITree_Push(tree, slot, &spec);
    TEST_ASSERT(root_a >= 0, "dialogue A remount root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_TEXT;
    spec.component_id = text_cid;
    spec.width = 100;
    spec.height = 20;
    spec.u.rs_text.font_id = 1;
    spec.u.rs_text.text = "";
    text_a = UITree_Push(tree, root_a, &spec);
    TEST_ASSERT(text_a >= 0, "dialogue A remount text");
    TEST_ASSERT(count_live_with_component_id(tree, text_cid) == 1, "single live A name");
    TEST_ASSERT(
        UITree_FindByComponentId(tree, text_cid) == text_a,
        "FindById hits remounted node");
    {
        char const* t = tree->components[text_a].u.rs_text.text;
        TEST_ASSERT(!t || t[0] == '\0', "remount text empty until ApplyText");
    }
    TEST_ASSERT(UITree_ApplyText(tree, text_cid, "fresh-name"), "apply fresh");
    TEST_ASSERT(
        tree->components[text_a].u.rs_text.text &&
            strcmp(tree->components[text_a].u.rs_text.text, "fresh-name") == 0,
        "ApplyText lands on remounted node");
    TEST_ASSERT(count_live_with_component_id(tree, text_cid) == 1, "still one live A name");

    UITree_Free(tree);
}

/*
 * The "Please wait..." latch a clicked resume-pausebutton sets.
 *
 * The reference replaces that ONE component's text at draw time until the
 * server answers (class163, reading class545.field6272), so the page it is
 * still holding is untouched and comes back the moment the latch is dropped.
 * The three things that have to hold:
 *
 *   - the latched node draws "Please wait..." in its own colour, and nothing
 *     else in the tree changes;
 *   - the text underneath survives, because the latch is a substitution;
 *   - a latch on a node that has been reclaimed names nobody, so a remount
 *     cannot leave a dialogue saying "Please wait..." at a page that arrived.
 */
void
test_pause_pending_please_wait(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    struct UITreeEmitDesc desc;
    int32_t root;
    int32_t continue_node;
    int32_t body_node;
    int const group = 231;
    int const continue_cid = (group << 16) | 5;
    int const body_cid = (group << 16) | 6;

    printf("TEST: pausebutton latch — \"Please wait...\"\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (group << 16) | 0;
    spec.width = 479;
    spec.height = 96;
    root = UITree_Push(tree, -1, &spec);
    TEST_ASSERT(root >= 0, "dialogue root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_TEXT;
    spec.component_id = body_cid;
    spec.width = 380;
    spec.height = 67;
    spec.u.rs_text.font_id = 1;
    spec.u.rs_text.color = 0x000000;
    spec.u.rs_text.text = "Hello there, adventurer!";
    body_node = UITree_Push(tree, root, &spec);
    TEST_ASSERT(body_node >= 0, "dialogue body");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_TEXT;
    spec.component_id = continue_cid;
    spec.width = 380;
    spec.height = 20;
    spec.u.rs_text.font_id = 1;
    spec.u.rs_text.color = 0x0000FF;
    spec.u.rs_text.text = "Click here to continue";
    continue_node = UITree_Push(tree, root, &spec);
    TEST_ASSERT(continue_node >= 0, "continue prompt");
    /* The prompt is a hovered one: that is when it is clicked, and the hover
     * colour is one of the two things the substitution drops. */
    tree->components[continue_node].behavior.over_color = 0xFFFFFF;

    TEST_ASSERT(!UITree_PausePendingActive(tree), "nothing pending on a fresh tree");
    memset(&desc, 0, sizeof(desc));
    TEST_ASSERT(
        UITree_EmitFill(tree, NULL, &tree->components[continue_node], continue_node,
                        continue_cid, &g_test_emit_text, &desc),
        "the prompt draws before the click");
    TEST_ASSERT(
        strcmp(desc.text, "Click here to continue") == 0,
        "before the click the prompt says what the server wrote");
    TEST_ASSERT(desc.color == 0xFFFFFF, "and takes its hover colour");

    UITree_SetPausePending(tree, continue_cid);
    TEST_ASSERT(UITree_PausePendingActive(tree), "the click latches");
    TEST_ASSERT(
        UITree_PausePendingIndex(tree) == continue_node, "the latch names the clicked node");

    memset(&desc, 0, sizeof(desc));
    TEST_ASSERT(
        UITree_EmitFill(tree, NULL, &tree->components[continue_node], continue_node,
                        continue_cid, &g_test_emit_text, &desc),
        "the latched prompt still draws");
    TEST_ASSERT(strcmp(desc.text, "Please wait...") == 0, "the latched prompt waits");
    TEST_ASSERT(desc.color == 0x0000FF, "waiting drops the hover colour for its own");
    TEST_ASSERT(
        tree->components[continue_node].u.rs_text.text &&
            strcmp(tree->components[continue_node].u.rs_text.text, "Click here to continue") == 0,
        "the latch is a substitution, not a write");

    /* One node, not the dialogue. */
    memset(&desc, 0, sizeof(desc));
    TEST_ASSERT(
        UITree_EmitFill(tree, NULL, &tree->components[body_node], body_node, -1, &g_test_emit_text, &desc),
        "the body still draws");
    TEST_ASSERT(
        strcmp(desc.text, "Hello there, adventurer!") == 0, "the page itself does not wait");

    /* Dropping the latch gives the prompt back without a remount. */
    UITree_SetPausePending(tree, -1);
    TEST_ASSERT(!UITree_PausePendingActive(tree), "the latch drops");
    memset(&desc, 0, sizeof(desc));
    TEST_ASSERT(
        UITree_EmitFill(tree, NULL, &tree->components[continue_node], continue_node, -1, &g_test_emit_text, &desc),
        "the prompt draws again");
    TEST_ASSERT(
        strcmp(desc.text, "Click here to continue") == 0, "and says what it said before");

    /* A latched node that is reclaimed names nobody: the next page's prompt
     * occupies the same slot and the same component id, and must not inherit
     * the wait. */
    UITree_SetPausePending(tree, continue_cid);
    TEST_ASSERT(UITree_PausePendingActive(tree), "latched again");
    UITree_ReclaimInterfaceGroup(tree, group);
    TEST_ASSERT(!UITree_PausePendingActive(tree), "a reclaimed latch names nobody");

    UITree_Free(tree);
}

/*
 * Closing a tab takes the panel mounted INSIDE it with it — the mount record
 * as well as the nodes.
 *
 * The shape is the one the gameframe login burst produces every time: the
 * enum mounts `side_journal` (629) into the sidebar's tab slot, 629's own
 * `[if_open]` mounts `account_summary_sidepanel` (712) into 629's
 * `tab_container`, and a tick later the tutorial's tab table closes the slot
 * again because a fresh account has not earned the quest tab yet.
 *
 * The reclaim frees 712's nodes with 629's subtree, so what is left to get
 * wrong is the bookkeeping: a surviving `interface_parents` record for 712
 * makes UITree_InterfaceParentIsMountedGroup answer "live", and
 * uitree_builder_hide_unmounted_spillover then refuses to hide the copy the
 * CS2 runtime bakes the next time a script addresses 712 — which is a tree
 * root, so it draws at the canvas origin over whatever is there.
 */
void
test_reclaim_drops_nested_mount_records(void)
{
    struct UITree* tree = UITree_New(0);
    struct UITreeNodeSpec spec;
    int32_t tab_slot;
    int32_t journal_root;
    int32_t tab_container;
    int32_t summary_root;
    int const gameframe_group = 161;
    int const journal_group = 629;
    int const summary_group = 712;
    int const tab_slot_uid = (gameframe_group << 16) | 61;
    int const tab_container_uid = (journal_group << 16) | 43;

    printf("TEST: reclaim drops the mounts nested inside the closed group\n");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = tab_slot_uid;
    spec.width = 190;
    spec.height = 261;
    tab_slot = UITree_Push(tree, -1, &spec);
    TEST_ASSERT(tab_slot >= 0, "sidebar tab slot");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (journal_group << 16) | 0;
    spec.width = 190;
    spec.height = 261;
    journal_root = UITree_Push(tree, tab_slot, &spec);
    TEST_ASSERT(journal_root >= 0, "journal root");
    (void)UITree_InterfaceParentSet(tree, tab_slot_uid, journal_group, 1);

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = tab_container_uid;
    spec.width = 184;
    spec.height = 233;
    tab_container = UITree_Push(tree, journal_root, &spec);
    TEST_ASSERT(tab_container >= 0, "journal tab container");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (summary_group << 16) | 0;
    spec.width = 184;
    spec.height = 233;
    summary_root = UITree_Push(tree, tab_container, &spec);
    TEST_ASSERT(summary_root >= 0, "summary panel root");
    (void)UITree_InterfaceParentSet(tree, tab_container_uid, summary_group, 1);

    TEST_ASSERT(
        UITree_InterfaceParentIsMountedGroup(tree, summary_group),
        "summary panel is mounted before the close");

    TEST_ASSERT(UITree_GroupCloseSerial(tree, journal_group) == 0, "journal never closed yet");

    /* IF_CLOSESUB on the tab slot: reclaim the group, then drop the slot's own
     * record — the order app_boot's close path uses. */
    UITree_ReclaimInterfaceGroup(tree, journal_group);
    UITree_InterfaceParentClear(tree, tab_slot_uid);

    /* Both groups are unloaded by the one close, and nothing else is: a model
     * set on either before the close must not come back (app_if_forget_closed). */
    TEST_ASSERT(tree->group_close_serial == 1, "one close counted");
    TEST_ASSERT(UITree_GroupCloseSerial(tree, journal_group) == 1, "journal stamped closed");
    TEST_ASSERT(UITree_GroupCloseSerial(tree, summary_group) == 1, "nested summary stamped closed");
    TEST_ASSERT(UITree_GroupCloseSerial(tree, gameframe_group) == 0, "the gameframe stays loaded");

    TEST_ASSERT(!UITree_GroupPresent(tree, journal_group), "journal gone");
    TEST_ASSERT(!UITree_GroupPresent(tree, summary_group), "summary nodes gone");
    TEST_ASSERT(
        !UITree_InterfaceParentIsMountedGroup(tree, journal_group),
        "journal mount record gone");
    TEST_ASSERT(
        !UITree_InterfaceParentIsMountedGroup(tree, summary_group),
        "summary mount record gone — nothing claims it is still on screen");
    TEST_ASSERT(tree->interface_parent_count == 0, "no mount records left at all");
    TEST_ASSERT(tree->components[tab_slot].freed == 0, "the slot itself survives");

    UITree_Free(tree);
}
