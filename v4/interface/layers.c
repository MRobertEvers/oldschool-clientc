#include "interface/layers.h"

#include "interface/interface_own.h"
#include "interface/nodes.h"

#include <assert.h>

enum
{
    ITEM_LABEL_WIDTH = 108 /* as its script makes it */
};

void
Interface_MakeWorldLayers(struct Interface* ui)
{
    /* v3's: its walk draws it, with all that is in it, right over the world. */
    int32_t const node = UITree_Push(
        ui->tree,
        -1,
        &(struct UITreeNodeSpec){
            .type = UIELEM_BUILTIN_ENTITY_OVERLAY,
            .component_id = -1,
            .has_position = 1,
            .position = { .kind = UIPOS_XY },
        });

    assert(node >= 0);
}

bool
Interface_PlaceWorldLayers(
    struct Interface* ui,
    int x,
    int y,
    int width,
    int height)
{
    int32_t const all = ui->tree->entity_overlay_index;
    struct UITreeElemPosition const* box;

    if( UITree_CompFirstChild(ui->tree, all) < 0 )
        return false;
    box = UITree_CompPosition(ui->tree, all);
    if( box->x != x || box->y != y || box->width != width || box->height != height )
        (void)UITree_SetXYBoxAt(ui->tree, all, x, y, width, height);
    return true;
}

struct InterfaceLayer
Interface_FindLayer(
    struct Interface const* ui,
    int component)
{
    int32_t const node = Interface_FindNode(ui, component);
    struct UITreeElemPosition const* box;

    if( node < 0 )
        return (struct InterfaceLayer){ .node = -1 };
    box = UITree_CompPosition(ui->tree, node);
    return (struct InterfaceLayer){
        .node = node,
        .is_filled = UITree_CompFirstChild(ui->tree, node) >= 0,
        .width = box->width,
        .height = box->height,
        .lift = UITree_WidgetProjectionHeight(ui->tree, node),
    };
}

void
Interface_PlaceLayer(
    struct Interface* ui,
    int32_t layer,
    int x,
    int y)
{
    struct UITreeElemPosition const* const box = UITree_CompPosition(ui->tree, layer);

    (void)UITree_SetProjectionHiddenAt(ui->tree, layer, 0);
    if( box->x != x || box->y != y )
        (void)UITree_EntityOverlaySetLayerPosition(ui->tree, layer, x, y);
}

void
Interface_HideLayer(
    struct Interface* ui,
    int32_t layer)
{
    assert(ui);
    (void)UITree_SetProjectionHiddenAt(ui->tree, layer, 1);
}

int32_t
Interface_NextItemLabel(
    struct Interface const* ui,
    int32_t layer,
    int32_t label)
{
    struct UITree const* const tree = ui->tree;

    for( label = label < 0 ? UITree_CompFirstChild(tree, layer)
                           : UITree_CompNextSibling(tree, label);
         label >= 0;
         label = UITree_CompNextSibling(tree, label) )
        if( !UITree_CompFreed(tree, label) && UITree_CompType(tree, label) == UIELEM_RS_TEXT &&
            UITree_CompWidthMode(tree, label) == 1 &&
            UITree_CompWidth(tree, label) == ITEM_LABEL_WIDTH )
            return label;
    return -1;
}
