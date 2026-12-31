#include "interface/widgets.h"

#include "interface/interface_internal.h"
#include "interface/nodes.h"

#include <assert.h>

int32_t
Interface_CreateWidget(
    struct Interface* ui,
    struct UITreeNodeRef parent,
    uint64_t owner,
    enum InterfaceWidgetKind kind,
    char const* name,
    int font)
{
    assert(ui);
    assert(name);
    switch( kind )
    {
    case WIDGET_TEXT:
        return UITree_WidgetCreateText(ui->tree, parent, owner, name, font);
    case WIDGET_RECT:
        return UITree_WidgetCreateRect(ui->tree, parent, owner, name);
    case WIDGET_MODEL:
        return UITree_WidgetCreateModel(ui->tree, parent, owner, name);
    default:
        assert(kind == WIDGET_IMAGE);
        return UITree_WidgetCreateGraphic(ui->tree, parent, owner, name);
    }
}

/* ---- changed ---- */

static enum InterfaceWidgetResult
to_widget_result(bool good)
{
    return good ? WIDGET_CHANGED : WIDGET_FAILED;
}

/* v3 keeps the changes of so many plugins to one node of the game's. */
static enum InterfaceWidgetResult
to_widget_result_or_full(bool good)
{
    return good ? WIDGET_CHANGED : WIDGET_TOO_MANY_OWNERS;
}

static enum InterfaceWidgetResult
set_anchor(
    struct UITree* tree,
    struct InterfaceWidgetChange const* c)
{
    if( c->a != UITREE_WIDGET_RELATION_NATIVE && UITree_ResolveRef(tree, c->target) < 0 )
        return WIDGET_NOT_FOUND;
    switch( UITree_WidgetSetAnchor(
        tree, c->node, c->owner, c->target, (enum UITreeWidgetRelation)c->a) )
    {
    case UITREE_WIDGET_ANCHOR_OK:
        return WIDGET_CHANGED;
    case UITREE_WIDGET_ANCHOR_STALE:
        return WIDGET_NOT_FOUND;
    case UITREE_WIDGET_ANCHOR_BLOCKED:
        return WIDGET_NOT_ALLOWED;
    case UITREE_WIDGET_ANCHOR_BUDGET:
        return WIDGET_TOO_MANY_OWNERS;
    default:
        return WIDGET_BAD_ARGUMENT;
    }
}

static enum InterfaceWidgetResult
set_sprite(
    struct UITree* tree,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) == c->owner && type == UIELEM_RS_GRAPHIC )
    {
        if( c->kind == WIDGET_SET_SIZED_SPRITE )
            return to_widget_result(
                UITree_WidgetSetGraphic(tree, c->node, c->owner, c->a, c->b, c->c));
        if( !UITree_SetGraphicAt(tree, node, c->a, 0) )
            return WIDGET_FAILED;
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_IF3, 1);
        return WIDGET_CHANGED;
    }
    if( UITree_CompPluginOwner(tree, node) ||
        (type != UIELEM_BUILTIN_SPRITE && type != UIELEM_RS_GRAPHIC &&
         type != UIELEM_BUILTIN_COMPASS) )
        return WIDGET_NOT_ALLOWED;
    if( c->kind == WIDGET_SET_SIZED_SPRITE && (c->b || c->c) )
        return WIDGET_BAD_ARGUMENT;
    return to_widget_result(UITree_WidgetSetArt(tree, c->node, c->owner, c->a));
}

static enum InterfaceWidgetResult
change_component(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    struct UITree* const tree = ui->tree;

    switch( c->kind )
    {
    case WIDGET_SET_POSITION:
        return to_widget_result(UITree_WidgetSetPosition(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_SET_SIZE:
        return to_widget_result(UITree_WidgetSetSize(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_SET_HIDDEN:
        return to_widget_result(UITree_WidgetSetHidden(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_OUTLINE:
        return to_widget_result(UITree_WidgetSetTextOutline(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_EXTRA_HEIGHT:
        if( tree->entity_overlay_index < 0 ||
            UITree_CompParent(tree, node) != tree->entity_overlay_index ||
            UITree_CompType(tree, node) != UIELEM_RS_LAYER )
            return WIDGET_NOT_IN_WORLD_LAYER;
        return to_widget_result(UITree_WidgetSetProjectionHeight(tree, c->node, c->owner, c->a));
    case WIDGET_SET_OPACITY:
        return UITree_CompPluginOwner(tree, node)
                   ? to_widget_result(
                         UITree_WidgetSetTransparency(tree, c->node, c->owner, 255 - c->a))
                   : to_widget_result_or_full(
                         UITree_WidgetSetNativeTransparency(tree, c->node, c->owner, 255 - c->a));
    case WIDGET_SET_ANCHOR:
        return set_anchor(tree, c);
    case WIDGET_RESET:
        ItemCovers_RemoveOwner(ui, node, c->owner);
        return to_widget_result(UITree_WidgetReset(tree, c->node, c->owner));
    default:
        assert(c->kind == WIDGET_SET_SPRITE || c->kind == WIDGET_SET_SIZED_SPRITE);
        return set_sprite(tree, node, c);
    }
}

/* Of what this plugin has made. */
static enum InterfaceWidgetResult
change_plugin_component(
    struct UITree* tree,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) != c->owner )
        return WIDGET_NOT_ALLOWED;
    switch( c->kind )
    {
    case WIDGET_SET_OPERATION:
        return to_widget_result(
            UITree_WidgetSetOperation(tree, c->node, c->owner, c->operation, c->a, c->text));
    case WIDGET_REMOVE:
        return to_widget_result(UITree_WidgetRemove(tree, c->node, c->owner));
    case WIDGET_SET_CANVAS_POSITION:
        return to_widget_result(
            UITree_WidgetSetCanvasPosition(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_MOVE_AFTER:
        if( UITree_ResolveRef(tree, c->target) < 0 )
            return WIDGET_NOT_FOUND;
        return UITree_WidgetMoveAfter(tree, c->node, c->owner, c->target) ? WIDGET_CHANGED
                                                                          : WIDGET_BAD_ARGUMENT;
    case WIDGET_SET_RECT:
        if( type != UIELEM_RS_RECT )
            return WIDGET_NOT_ALLOWED;
        (void)UITree_SetColourAt(tree, node, c->a);
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_FILL, c->b);
        return WIDGET_CHANGED;
    default:
        break;
    }
    if( type != UIELEM_RS_TEXT )
        return WIDGET_NOT_ALLOWED;
    if( c->kind == WIDGET_SET_TEXT )
        (void)UITree_SetTextAt(tree, node, c->text);
    else if( c->kind == WIDGET_SET_TEXT_COLOUR )
        (void)UITree_SetColourAt(tree, node, c->a);
    else
    {
        assert(c->kind == WIDGET_SET_TEXT_ALIGN);
        (void)UITree_SetTextAlignAt(tree, node, c->a, c->b, 0);
    }
    return WIDGET_CHANGED;
}

/* The one that it shows until now is in no node any more. */
static enum InterfaceWidgetResult
cover_game_item(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(ui->tree, node);
    int const shown = UITree_CompItemSceneId(ui->tree, node);
    int const icon = c->a < 0 ? -1 : c->c;

    if( type != UIELEM_RS_GRAPHIC && type != UIELEM_CC_OBJ )
        return WIDGET_NOT_ALLOWED;
    if( !UITree_WidgetSetNativeObject(
            ui->tree, c->node, c->owner, c->a, c->a < 0 ? 0 : c->b, icon, c->d) )
        return WIDGET_TOO_MANY_OWNERS;
    ItemCovers_AddCover(ui, node, c->owner, icon, shown);
    return WIDGET_CHANGED;
}

/* Of the game's. */
static enum InterfaceWidgetResult
change_game_component(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    struct UITree* const tree = ui->tree;
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) )
        return WIDGET_NOT_ALLOWED;
    switch( c->kind )
    {
    case WIDGET_SET_GAME_HIDDEN:
        return to_widget_result_or_full(
            UITree_WidgetSetNativeHidden(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_SCROLL_SIZE:
        return type != UIELEM_RS_LAYER
                   ? WIDGET_NOT_ALLOWED
                   : to_widget_result(UITree_SetScrollSizeAt(tree, node, c->a, c->b));
    case WIDGET_SET_MASK:
        return type != UIELEM_BUILTIN_MINIMAP && type != UIELEM_BUILTIN_COMPASS &&
                       type != UIELEM_BUILTIN_SPRITE
                   ? WIDGET_NOT_ALLOWED
                   : to_widget_result(UITree_WidgetSetMask(tree, c->node, c->owner, c->a));
    case WIDGET_SET_GAME_ITEM:
        return cover_game_item(ui, node, c);
    default:
        break;
    }
    if( type != UIELEM_RS_TEXT )
        return WIDGET_NOT_ALLOWED;
    if( c->kind == WIDGET_SET_GAME_TEXT )
        return to_widget_result_or_full(
            UITree_WidgetSetNativeText(tree, c->node, c->owner, c->text));
    assert(c->kind == WIDGET_SET_GAME_TEXT_COLOUR);
    return to_widget_result_or_full(UITree_WidgetSetNativeTextColor(tree, c->node, c->owner, c->a));
}

enum InterfaceWidgetResult
Interface_ChangeWidget(
    struct Interface* ui,
    struct InterfaceWidgetChange const* change)
{
    int32_t const node = Interface_ResolveNode(ui, change->node);
    uint64_t const made_by = node < 0 ? 0 : UITree_CompPluginOwner(ui->tree, node);

    assert(change->owner);
    assert(change->kind != WIDGET_CHANGE_NONE);
    if( node < 0 )
        return WIDGET_NOT_FOUND;
    if( made_by && made_by != change->owner )
        return WIDGET_NOT_ALLOWED;
    if( change->kind >= WIDGET_SET_GAME_HIDDEN )
        return change_game_component(ui, node, change);
    if( change->kind >= WIDGET_SET_OPERATION )
        return change_plugin_component(ui->tree, node, change);
    return change_component(ui, node, change);
}

void
Interface_ResetPluginChanges(
    struct Interface* ui,
    uint64_t owner)
{
    assert(ui);
    ItemCovers_RemoveOwner(ui, -1, owner);
    UITree_WidgetResetOwner(ui->tree, owner);
}

void
Interface_RemoveSpriteEverywhere(
    struct Interface* ui,
    int picture)
{
    assert(ui);
    (void)UITree_WidgetClearGraphic(ui->tree, picture);
    (void)UITree_WidgetClearSkin(ui->tree, picture);
}
