/* What a plugin asks of a node (interface/widgets.h). */
#include "interface/interface_internal.h"
#include "interface/widgets.h"
#include "mem/torirs_mem.h"
#include "ui/uitree_host.h"
#include "ui/uitree_scroll.h"

#include <assert.h>
#include <stdlib.h>

/* ---- where it is ---- */

void
Interface_GetBoxes(
    struct Interface* ui,
    int32_t node,
    struct InterfaceBox* drawn,
    struct InterfaceBox* in_parent)
{
    struct UITree* const tree = ui->tree;
    int32_t const in = UITree_CompParent(tree, node);

    assert(drawn);
    assert(in_parent);
    UITree_EnsureLayoutFor(tree, node);
    UITree_NodeDrawnBounds(tree, node, &drawn->x, &drawn->y, &drawn->width, &drawn->height);
    *in_parent = (struct InterfaceBox){
        UITree_CompAbsX(tree, node) - (in >= 0 ? UITree_CompAbsX(tree, in) : 0),
        UITree_CompAbsY(tree, node) - (in >= 0 ? UITree_CompAbsY(tree, in) : 0),
        UITree_CompAbsW(tree, node),
        UITree_CompAbsH(tree, node)
    };
}

bool
Interface_GetLastBox(
    struct Interface const* ui,
    int32_t node,
    struct InterfaceBox* drawn)
{
    struct UITree const* const tree = ui->tree;

    assert(drawn);
    return UITree_CompLayoutResolved(tree, node) && UITree_CompAbsW(tree, node) > 0 &&
           UITree_CompAbsH(tree, node) > 0 &&
           UITree_NodeDrawnBounds(tree, node, &drawn->x, &drawn->y, &drawn->width, &drawn->height);
}

/* ---- is it seen ---- */

bool
Interface_IsWidgetVisible(
    struct Interface const* ui,
    struct UITreeHost const* host,
    int hovered,
    int32_t node)
{
    assert(ui);
    return !UITree_NodeOrAncestorDisplayHidden(ui->tree, node) &&
           UITree_NodeNativeVisible(ui->tree, host, node, hovered);
}

bool
Interface_IsWidgetUsable(
    struct Interface const* ui,
    struct UITreeHost const* host,
    int32_t node)
{
    assert(ui);
    return UITree_NodeNativeInputPresent(ui->tree, host, node) &&
           !UITree_NodeOrAncestorDisplayHiddenEx(ui->tree, node, 1);
}

/* ---- what is on it ---- */

static int
find_sprite(
    struct UITree const* tree,
    int32_t node,
    int* frame)
{
    int const type = UITree_CompType(tree, node);

    *frame = 0;
    if( type == UIELEM_RS_GRAPHIC )
    {
        *frame = UITree_CompRsGraphic(tree, node)->atlas_index;
        return UITree_CompRsGraphic(tree, node)->scene_id;
    }
    if( type == UIELEM_BUILTIN_SPRITE || type == UIELEM_BUILTIN_COMPASS )
    {
        *frame = UITree_CompSprite(tree, node)->atlas_index;
        return UITree_CompSprite(tree, node)->scene_id;
    }
    return 0;
}

void
Interface_ReadWidgetState(
    struct Interface* ui,
    struct UITreeHost const* host,
    int hovered,
    int32_t node,
    struct InterfaceWidgetState* state)
{
    struct UITree const* const tree = ui->tree;

    assert(state);
    Interface_GetBoxes(ui, node, &state->drawn, &state->in_parent);
    state->is_visible = Interface_IsWidgetVisible(ui, host, hovered, node);
    state->is_usable = Interface_IsWidgetUsable(ui, host, node);
    state->is_hidden = UITree_CompHide(tree, node) != 0;
    state->is_hidden_by_game = UITree_CompNativeHide(tree, node) != 0;
    state->has_sprite = state->is_visible && UITree_NodeSubtreePaintsArt(tree, host, node, hovered);
    state->sprite = find_sprite(tree, node, &state->frame);
    state->text_hash = UITree_NodeTextHash(tree, node);
    state->incarnation = UITree_CompIncarnation(tree, node);
}

void
Interface_ReadWidgetDetail(
    struct Interface const* ui,
    int32_t node,
    struct InterfaceWidgetDetail* detail)
{
    struct UITree const* const tree = ui->tree;
    int const type = UITree_CompType(tree, node);
    struct UITreeMenuView options;
    int frame;

    assert(detail);
    *detail = (struct InterfaceWidgetDetail){
        .sprite = find_sprite(tree, node, &frame),
        .obj_count = UITree_CompItemCount(tree, node),
        .model = -1,
        .animation = -1,
        .font = -1,
        .colour = UITree_CompColour(tree, node),
        .x = UITree_CompX(tree, node),
        .y = UITree_CompY(tree, node),
        .width = UITree_CompWidth(tree, node),
        .height = UITree_CompHeight(tree, node),
        .scroll_x = UITree_CompScrollX(tree, node),
        .scroll_y = UITree_CompScrollY(tree, node),
        .transparency = UITree_CompTrans(tree, node),
    };
    if( type == UIELEM_RS_TEXT )
    {
        detail->text = UITree_CompRsText(tree, node)->text;
        detail->colour = UITree_CompRsText(tree, node)->color;
        detail->font = UITree_CompRsText(tree, node)->font_id;
    }
    else if( type == UIELEM_RS_RECT )
        detail->colour = UITree_CompRsRect(tree, node)->color;
    else if( type == UIELEM_RS_MODEL )
    {
        detail->model = UITree_CompRsModel(tree, node)->gamecache_model_id;
        detail->animation = UITree_CompRsModel(tree, node)->anim_seq_id;
    }
    else if( type == UIELEM_RS_LAYER )
    {
        detail->scroll_width = UITree_CompRsLayer(tree, node)->scroll_width;
        detail->scroll_height = UITree_CompRsLayer(tree, node)->scroll_height;
    }
    detail->text = detail->text ? detail->text : UITree_CompDataText(tree, node);
    detail->text = detail->text ? detail->text : "";
    UITree_MenuOptionsView(tree, node, &options);
    detail->option = options.option.text;
    for( int i = 0; i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        detail->operations[i] = options.ops[i].text;
        detail->operation_count = options.ops[i].len ? i + 1 : detail->operation_count;
    }
}

/* ---- what lies in it ---- */

static bool
is_child_of_kind(
    struct UITree const* tree,
    int32_t parent,
    int32_t child,
    enum InterfaceChildren which)
{
    int const above = UITree_CompComponentId(tree, parent);
    int const own = UITree_CompComponentId(tree, child);

    if( UITree_CompFreed(tree, child) )
        return false;
    if( which == CHILDREN_ALL )
        return true;
    if( UITree_CompPluginOwner(tree, child) )
        return false;
    if( UITree_CompDynamic(tree, child) )
        return which == CHILDREN_FROM_SCRIPTS;
    return which == (own >= 0 && above >= 0 && own >> 16 != above >> 16
                         ? CHILDREN_FROM_OPEN_INTERFACES
                         : CHILDREN_FROM_CACHE);
}

static int
compare_child_numbers(
    void const* a,
    void const* b)
{
    return ((struct InterfaceChild const*)a)->number - ((struct InterfaceChild const*)b)->number;
}

int
Interface_ListChildren(
    struct Interface* ui,
    int32_t node,
    enum InterfaceChildren which,
    struct InterfaceChild const** children)
{
    struct UITree const* const tree = ui->tree;
    int count = 0;

    assert(children);
    for( int32_t in = UITree_CompFirstChild(tree, node); in >= 0;
         in = UITree_CompNextSibling(tree, in) )
    {
        if( !is_child_of_kind(tree, node, in, which) )
            continue;
        if( count == ui->child_cap )
        {
            ui->child_cap = ui->child_cap ? ui->child_cap * 2 : 64;
            ui->children = ToriMem_Realloc(
                ToriMem_Ui(), ui->children, (size_t)ui->child_cap * sizeof(*ui->children));
            assert(ui->children);
        }
        ui->children[count] = (struct InterfaceChild){
            which == CHILDREN_FROM_SCRIPTS ? UITree_CompDynamicChildIndex(tree, in) : count, in
        };
        count++;
    }
    if( count > 0 )
        qsort(ui->children, (size_t)count, sizeof(*ui->children), compare_child_numbers);
    *children = ui->children;
    return count;
}

int32_t
Interface_FindParent(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_CompParent(ui->tree, node);
}
