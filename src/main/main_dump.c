#include "main/main_internal.h"

/* TORIRS_DUMP_TREE=1: print the widget tree in the reference client's
 * widgetTreeDump.ts format (interface editor parity diffing). */

static int
dump_widget_type(struct UITreeComponent const* c)
{
    switch( c->type )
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
        return -(int)c->type;
    }
}

static char const*
dump_kind(struct UITreeComponent const* c)
{
    switch( c->type )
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
        return UITree_ComponentTypeStr(c->type);
    }
}

static int
dump_file_id(struct UITreeComponent const* c)
{
    return c->dynamic ? -1 : (c->component_id & 0xFFFF);
}

static int
dump_index(struct UITreeComponent const* c)
{
    return c->dynamic ? c->dynamic_child_index : (c->component_id & 0xFFFF);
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
        if( tree->components[idx].behavior.hide )
            return 1;
        idx = tree->components[idx].parent;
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
    struct UITreeComponent const* c = &tree->components[idx];
    char const* kind = dump_kind(c);
    int i;

    for( i = 0; i < depth; i++ )
        TORIRS_REPORT("  ");
    TORIRS_REPORT(
        "[%d] kind=%s widget_type=%d trans=%d fill_mode=0 user_id=0x%08x (%d<<16|%d) %s",
        dump_index(c),
        kind,
        dump_widget_type(c),
        c->trans,
        (unsigned)c->component_id,
        (c->component_id >> 16) & 0xFFFF,
        c->component_id & 0xFFFF,
        c->dynamic ? "dynamic" : "static");

    if( c->type == UIELEM_RS_GRAPHIC )
        TORIRS_REPORT(
            " graphic=%d",
            UITreeSceneBridge_SpriteCacheIdForScene(&app->bridge, c->u.rs_graphic.scene_id));
    else if( c->type == UIELEM_RS_TEXT )
        TORIRS_REPORT(
            " font=%d color=0x%x text=\"%s\"",
            c->u.rs_text.font_id,
            (unsigned)c->u.rs_text.color,
            c->u.rs_text.text ? c->u.rs_text.text : "");
    else if( c->type == UIELEM_RS_LINE )
        TORIRS_REPORT(
            " color=0x%x width=%d dir=%d",
            (unsigned)c->u.rs_line.color,
            c->u.rs_line.line_width,
            c->u.rs_line.horizontal ? 1 : 0);

    if( c->type != UIELEM_RS_LAYER )
        TORIRS_REPORT(
            " abs=%d,%d %dx%d hidden=%d ownhide=%d",
            c->position.abs_x,
            c->position.abs_y,
            c->position.abs_w,
            c->position.abs_h,
            MainDump_NodeHidden(tree, idx),
            c->behavior.hide);
    TORIRS_REPORT("\n");

    {
        struct DumpChildRef refs[512];
        int count = 0;
        int32_t child = c->first_child;
        while( child >= 0 && count < 512 )
        {
            struct UITreeComponent const* cc = &tree->components[child];
            if( !cc->freed )
            {
                refs[count].idx = child;
                refs[count].file_id = dump_file_id(cc);
                refs[count].child_index = cc->dynamic ? cc->dynamic_child_index : 0;
                count++;
            }
            child = cc->next_sibling;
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
        struct UITreeComponent* c = &app->tree->components[i];
        struct UITreeRuntimeHooks const* hooks;
        int h;
        if( c->freed )
            continue;
        hooks = UITree_Hooks(c);
        for( h = 0; h < UITree_HooksSlotCount(); h++ )
        {
            struct UITreeRuntimeScriptHook const* slot = UITree_HooksSlotAtConst(hooks, h);
            if( !UITree_HookIsSet(slot) )
                continue;
            TORIRS_REPORT(
                "HOOKDUMP com=0x%08x (%d|%d) %s script=%d argc=%d\n",
                c->component_id,
                (c->component_id >> 16) & 0xFFFF,
                c->component_id & 0xFFFF,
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
    for( int32_t i = first; i >= 0; i = app->tree->components[i].next_sibling )
    {
        struct UITreeComponent const* c = &app->tree->components[i];
        if( c->freed )
            continue;
        if( c->component_id >= 0 )
        {
            if( ((c->component_id >> 16) & 0xFFFF) == group_id )
                dump_tree_node(app, i, 0);
            continue;
        }
        dump_tree_group_in(app, c->first_child, group_id);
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
    for( int32_t i = app->tree->root_index; i >= 0; i = app->tree->components[i].next_sibling )
    {
        struct UITreeComponent const* c = &app->tree->components[i];
        int children = 0;
        for( int32_t k = c->first_child; k >= 0; k = app->tree->components[k].next_sibling )
            children++;
        TORIRS_LOG(
            "ROOT[%d] index=%d type=%d com=0x%08x (%d|%d) hide=%d children=%d%s\n",
            n++,
            (int)i,
            (int)c->type,
            (unsigned)c->component_id,
            (c->component_id >> 16) & 0xFFFF,
            c->component_id & 0xFFFF,
            c->behavior.hide,
            children,
            c->freed ? " freed" : "");
    }
}

