#include "main/main_internal.h"

/* TORIRS_DUMP_TREE=1: print the widget tree in the reference client's
 * widgetTreeDump.ts format (interface editor parity diffing). */

static int
dump_widget_type(struct UITree const* tree, int c)
{
    switch( UITree_CompType(tree, c) )
    {
    case UIELEM_RS_LAYER:
        return 0;
    case UIELEM_RS_INV:
        return 2;
    case UIELEM_RS_RECT:
        return 3;
    case UIELEM_RS_TEXT:
        return 4;
    case UIELEM_RS_GRAPHIC:
        return 5;
    case UIELEM_RS_MODEL:
        return 6;
    case UIELEM_RS_LINE:
        return 9;
    case UIELEM_RS_INV_TEXT:
        return 8;
    default:
        return -(int)UITree_CompType(tree, c);
    }
}

static char const*
dump_kind(struct UITree const* tree, int c)
{
    switch( UITree_CompType(tree, c) )
    {
    case UIELEM_RS_LAYER:
        return "layer";
    case UIELEM_RS_INV:
        return "inventory";
    case UIELEM_RS_RECT:
        return "rectangle";
    case UIELEM_RS_TEXT:
        return "text";
    case UIELEM_RS_GRAPHIC:
        return "graphic";
    case UIELEM_RS_MODEL:
        return "model";
    case UIELEM_RS_LINE:
        return "line";
    default:
        return UITree_ComponentTypeStr(UITree_CompType(tree, c));
    }
}

static int
dump_file_id(struct UITree const* tree, int c)
{
    return UITree_CompDynamic(tree, c) ? -1 : (UITree_CompComponentId(tree, c) & 0xFFFF);
}

static int
dump_index(struct UITree const* tree, int c)
{
    return UITree_CompDynamic(tree, c) ? UITree_CompDynamicChildIndex(tree, c) : (UITree_CompComponentId(tree, c) & 0xFFFF);
}

struct DumpChildRef
{
    int32_t idx;
    int file_id;
    int child_index;
};

static int
dump_child_cmp(
    void const* va,
    void const* vb)
{
    struct DumpChildRef const* a = (struct DumpChildRef const*)va;
    struct DumpChildRef const* b = (struct DumpChildRef const*)vb;
    if( a->file_id != b->file_id )
        return a->file_id - b->file_id;
    return a->child_index - b->child_index;
}

int
MainDump_NodeHidden(
    struct UITree const* tree,
    int32_t idx)
{
    while( idx >= 0 )
    {
        if( UITree_CompHide(tree, idx) )
            return 1;
        idx = UITree_CompParent(tree, idx);
    }
    return 0;
}

static void
dump_tree_node(
    struct App* app,
    int32_t idx,
    int depth)
{
    struct UITree const* tree = app->tree;
    char const* kind = dump_kind(tree, idx);
    int i;

    for( i = 0; i < depth; i++ )
        TORIRS_REPORT("  ");
    TORIRS_REPORT(
        "[%d] kind=%s widget_type=%d trans=%d fill_mode=0 user_id=0x%08x (%d<<16|%d) %s",
        dump_index(tree, idx),
        kind,
        dump_widget_type(tree, idx),
        UITree_CompTrans(tree, idx),
        (unsigned)UITree_CompComponentId(tree, idx),
        (UITree_CompComponentId(tree, idx) >> 16) & 0xFFFF,
        UITree_CompComponentId(tree, idx) & 0xFFFF,
        UITree_CompDynamic(tree, idx) ? "dynamic" : "static");

    if( UITree_CompType(tree, idx) == UIELEM_RS_GRAPHIC )
        TORIRS_REPORT(
            " graphic=%d",
            UITreeSceneBridge_SpriteCacheIdForScene(&app->bridge, UITree_CompRsGraphic(tree, idx)->scene_id));
    else if( UITree_CompType(tree, idx) == UIELEM_RS_TEXT )
        TORIRS_REPORT(
            " font=%d color=0x%x text=\"%s\"",
            UITree_CompRsText(tree, idx)->font_id,
            (unsigned)UITree_CompRsText(tree, idx)->color,
            UITree_CompRsText(tree, idx)->text ? UITree_CompRsText(tree, idx)->text : "");
    else if( UITree_CompType(tree, idx) == UIELEM_RS_LINE )
        TORIRS_REPORT(
            " color=0x%x width=%d dir=%d",
            (unsigned)UITree_CompRsLine(tree, idx)->color,
            UITree_CompRsLine(tree, idx)->line_width,
            UITree_CompRsLine(tree, idx)->horizontal ? 1 : 0);

    if( UITree_CompType(tree, idx) != UIELEM_RS_LAYER )
        TORIRS_REPORT(
            " abs=%d,%d %dx%d hidden=%d ownhide=%d",
            UITree_CompAbsX(tree, idx),
            UITree_CompAbsY(tree, idx),
            UITree_CompAbsW(tree, idx),
            UITree_CompAbsH(tree, idx),
            MainDump_NodeHidden(tree, idx),
            UITree_CompHide(tree, idx));
    TORIRS_REPORT("\n");

    {
        struct DumpChildRef refs[512];
        int count = 0;
        int32_t child = UITree_CompFirstChild(tree, idx);
        while( child >= 0 && count < 512 )
        {
            int cc = child;
            if( !UITree_CompFreed(tree, cc) )
            {
                refs[count].idx = child;
                refs[count].file_id = dump_file_id(tree, cc);
                refs[count].child_index = UITree_CompDynamic(tree, cc) ? UITree_CompDynamicChildIndex(tree, cc) : 0;
                count++;
            }
            child = UITree_CompNextSibling(tree, cc);
        }
        qsort(refs, (size_t)count, sizeof(refs[0]), dump_child_cmp);
        for( i = 0; i < count; i++ )
            dump_tree_node(app, refs[i].idx, depth + 1);
    }
}

/* Runtime hook script ids per component. Callable both at boot and after the
 * frame loop: server-mounted sub-interfaces (prayer tab 541, …) only carry
 * their hooks once IF_OPENSUB has landed, so the boot-time dump shows none. */
void
MainDump_Hooks(struct App* app)
{
    uint32_t i;

    /* Positional walk over the slots. The names and the range check belong to
     * the slot type (ui/uitree_hook.h) rather than to a table kept here — the
     * copy that used to live in this function drifted out of step with the
     * struct and silently relabelled every hook past on_mouse_repeat. */
    /* tree-walk-exempt: TORIRS_DUMP_HOOKS debug dump */
    for( i = 0; i < app->tree->component_count; i++ )
    {
        struct UITreeRuntimeHooks const* hooks;
        int h;
        if( UITree_CompFreed(app->tree, i) )
            continue;
        hooks = UITree_Hooks(app->tree, i);
        for( h = 0; h < UITree_HooksSlotCount(); h++ )
        {
            struct UITreeRuntimeScriptHook const* slot = UITree_HooksSlotAtConst(hooks, h);
            if( !UITree_HookIsSet(slot) )
                continue;
            TORIRS_REPORT(
                "HOOKDUMP com=0x%08x (%d|%d) %s script=%d argc=%d\n",
                UITree_CompComponentId(app->tree, i),
                (UITree_CompComponentId(app->tree, i) >> 16) & 0xFFFF,
                UITree_CompComponentId(app->tree, i) & 0xFFFF,
                UITree_HooksSlotName(h),
                slot->script_id,
                slot->argc);
        }
    }
}

/*
 * Find `group_id`'s top-level nodes in a sibling list, descending through mount
 * owners. A `type=rs_iface` node from the boot manifest's RevConfig carries no
 * uid of its own (component_id -1) and the group's pack hangs beneath it, so a
 * root-siblings-only scan dumps nothing on a config-built tree.
 */
static void
dump_tree_group_in(
    struct App* app,
    int32_t first,
    int group_id)
{
    for( int32_t i = first; i >= 0; i = UITree_CompNextSibling(app->tree, i) )
    {
        if( UITree_CompFreed(app->tree, i) )
            continue;
        if( UITree_CompComponentId(app->tree, i) >= 0 )
        {
            if( ((UITree_CompComponentId(app->tree, i) >> 16) & 0xFFFF) == group_id )
                dump_tree_node(app, i, 0);
            continue;
        }
        dump_tree_group_in(app, UITree_CompFirstChild(app->tree, i), group_id);
    }
}

void
MainDump_Tree(
    struct App* app,
    int group_id)
{
    if( !app->tree )
        return;
    dump_tree_group_in(app, app->tree->root_index, group_id);
}

/*
 * TORIRS_DUMP_ROOTS=1: the root sibling list in paint order.
 *
 * Root order is the boot manifest's RevConfig layout order, and it has to stay
 * that way for the life of the tree — a debug overlay declared after the
 * gameframe must still paint after it once the CS2 scripts have finished
 * rearranging the frame. That only holds because a cache pack is baked *under*
 * its `rs_iface` owner, so this list is the direct check on it: it should read
 * back exactly as the layout section declared, however many mounts and
 * reparents happened in between. Kept out of MainDump_Tree so that stays
 * byte-comparable with the reference client's widgetTreeDump.
 */
void
MainDump_Roots(struct App* app)
{
    int n = 0;
    if( !app->tree )
        return;
    for( int32_t i = app->tree->root_index; i >= 0; i = UITree_CompNextSibling(app->tree, i) )
    {
        int children = 0;
        for( int32_t k = UITree_CompFirstChild(app->tree, i); k >= 0; k = UITree_CompNextSibling(app->tree, k) )
            children++;
        TORIRS_LOG(
            "ROOT[%d] index=%d type=%d com=0x%08x (%d|%d) hide=%d children=%d%s\n",
            n++,
            (int)i,
            (int)UITree_CompType(app->tree, i),
            (unsigned)UITree_CompComponentId(app->tree, i),
            (UITree_CompComponentId(app->tree, i) >> 16) & 0xFFFF,
            UITree_CompComponentId(app->tree, i) & 0xFFFF,
            UITree_CompHide(app->tree, i),
            children,
            UITree_CompFreed(app->tree, i) ? " freed" : "");
    }
}

