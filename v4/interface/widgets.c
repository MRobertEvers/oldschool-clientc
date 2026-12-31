#include "interface/widgets.h"

#include "interface/interface_own.h"
#include "interface/nodes.h"

#include <assert.h>

int32_t
Interface_MakeWidget(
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

static enum InterfaceWidgetAnswer
changed(bool good)
{
    return good ? WIDGET_CHANGED : WIDGET_FAILED;
}

/* v3 keeps the changes of so many plugins to one node of the game's. */
static enum InterfaceWidgetAnswer
changed_or_full(bool good)
{
    return good ? WIDGET_CHANGED : WIDGET_IS_FULL;
}

static enum InterfaceWidgetAnswer
set_anchor(
    struct UITree* tree,
    struct InterfaceWidgetChange const* c)
{
    if( c->a != UITREE_WIDGET_RELATION_NATIVE && UITree_ResolveRef(tree, c->target) < 0 )
        return WIDGET_IS_GONE;
    switch( UITree_WidgetSetAnchor(
        tree, c->node, c->owner, c->target, (enum UITreeWidgetRelation)c->a) )
    {
    case UITREE_WIDGET_ANCHOR_OK:
        return WIDGET_CHANGED;
    case UITREE_WIDGET_ANCHOR_STALE:
        return WIDGET_IS_GONE;
    case UITREE_WIDGET_ANCHOR_BLOCKED:
        return WIDGET_IS_BLOCKED;
    case UITREE_WIDGET_ANCHOR_BUDGET:
        return WIDGET_IS_FULL;
    default:
        return WIDGET_IS_WRONG;
    }
}

static enum InterfaceWidgetAnswer
set_picture(
    struct UITree* tree,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) == c->owner && type == UIELEM_RS_GRAPHIC )
    {
        if( c->kind == WIDGET_SET_SIZED_PICTURE )
            return changed(UITree_WidgetSetGraphic(tree, c->node, c->owner, c->a, c->b, c->c));
        if( !UITree_SetGraphicAt(tree, node, c->a, 0) )
            return WIDGET_FAILED;
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_IF3, 1);
        return WIDGET_CHANGED;
    }
    if( UITree_CompPluginOwner(tree, node) ||
        (type != UIELEM_BUILTIN_SPRITE && type != UIELEM_RS_GRAPHIC &&
         type != UIELEM_BUILTIN_COMPASS) )
        return WIDGET_IS_BLOCKED;
    if( c->kind == WIDGET_SET_SIZED_PICTURE && (c->b || c->c) )
        return WIDGET_IS_WRONG;
    return changed(UITree_WidgetSetArt(tree, c->node, c->owner, c->a));
}

static enum InterfaceWidgetAnswer
change_any(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    struct UITree* const tree = ui->tree;

    switch( c->kind )
    {
    case WIDGET_SET_POSITION:
        return changed(UITree_WidgetSetPosition(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_SET_SIZE:
        return changed(UITree_WidgetSetSize(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_SET_HIDDEN:
        return changed(UITree_WidgetSetHidden(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_OUTLINE:
        return changed(UITree_WidgetSetTextOutline(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_LIFT:
        if( tree->entity_overlay_index < 0 ||
            UITree_CompParent(tree, node) != tree->entity_overlay_index ||
            UITree_CompType(tree, node) != UIELEM_RS_LAYER )
            return WIDGET_IS_ELSEWHERE;
        return changed(UITree_WidgetSetProjectionHeight(tree, c->node, c->owner, c->a));
    case WIDGET_SET_OPACITY:
        return UITree_CompPluginOwner(tree, node)
                   ? changed(UITree_WidgetSetTransparency(tree, c->node, c->owner, 255 - c->a))
                   : changed_or_full(
                         UITree_WidgetSetNativeTransparency(tree, c->node, c->owner, 255 - c->a));
    case WIDGET_SET_ANCHOR:
        return set_anchor(tree, c);
    case WIDGET_RESET:
        ItemCovers_DropOwner(ui, node, c->owner);
        return changed(UITree_WidgetReset(tree, c->node, c->owner));
    default:
        assert(c->kind == WIDGET_SET_PICTURE || c->kind == WIDGET_SET_SIZED_PICTURE);
        return set_picture(tree, node, c);
    }
}

/* Of what this plugin has made. */
static enum InterfaceWidgetAnswer
change_own(
    struct UITree* tree,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) != c->owner )
        return WIDGET_IS_BLOCKED;
    switch( c->kind )
    {
    case WIDGET_SET_OPERATION:
        return changed(
            UITree_WidgetSetOperation(tree, c->node, c->owner, c->operation, c->a, c->text));
    case WIDGET_REMOVE:
        return changed(UITree_WidgetRemove(tree, c->node, c->owner));
    case WIDGET_SET_CANVAS_POSITION:
        return changed(UITree_WidgetSetCanvasPosition(tree, c->node, c->owner, c->a, c->b));
    case WIDGET_MOVE_AFTER:
        if( UITree_ResolveRef(tree, c->target) < 0 )
            return WIDGET_IS_GONE;
        return UITree_WidgetMoveAfter(tree, c->node, c->owner, c->target) ? WIDGET_CHANGED
                                                                          : WIDGET_IS_WRONG;
    case WIDGET_SET_RECT:
        if( type != UIELEM_RS_RECT )
            return WIDGET_IS_BLOCKED;
        (void)UITree_SetColourAt(tree, node, c->a);
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_FILL, c->b);
        return WIDGET_CHANGED;
    default:
        break;
    }
    if( type != UIELEM_RS_TEXT )
        return WIDGET_IS_BLOCKED;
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
static enum InterfaceWidgetAnswer
cover_item(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    int const type = UITree_CompType(ui->tree, node);
    int const shown = UITree_CompItemSceneId(ui->tree, node);
    int const icon = c->a < 0 ? -1 : c->c;

    if( type != UIELEM_RS_GRAPHIC && type != UIELEM_CC_OBJ )
        return WIDGET_IS_BLOCKED;
    if( !UITree_WidgetSetNativeObject(
            ui->tree, c->node, c->owner, c->a, c->a < 0 ? 0 : c->b, icon, c->d) )
        return WIDGET_IS_FULL;
    ItemCovers_Note(ui, node, c->owner, icon, shown);
    return WIDGET_CHANGED;
}

/* Of the game's. */
static enum InterfaceWidgetAnswer
change_games(
    struct Interface* ui,
    int32_t node,
    struct InterfaceWidgetChange const* c)
{
    struct UITree* const tree = ui->tree;
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) )
        return WIDGET_IS_BLOCKED;
    switch( c->kind )
    {
    case WIDGET_SET_GAMES_HIDDEN:
        return changed_or_full(UITree_WidgetSetNativeHidden(tree, c->node, c->owner, c->a != 0));
    case WIDGET_SET_SCROLL_SIZE:
        return type != UIELEM_RS_LAYER ? WIDGET_IS_BLOCKED
                                       : changed(UITree_SetScrollSizeAt(tree, node, c->a, c->b));
    case WIDGET_SET_MASK:
        return type != UIELEM_BUILTIN_MINIMAP && type != UIELEM_BUILTIN_COMPASS &&
                       type != UIELEM_BUILTIN_SPRITE
                   ? WIDGET_IS_BLOCKED
                   : changed(UITree_WidgetSetMask(tree, c->node, c->owner, c->a));
    case WIDGET_SET_GAMES_ITEM:
        return cover_item(ui, node, c);
    default:
        break;
    }
    if( type != UIELEM_RS_TEXT )
        return WIDGET_IS_BLOCKED;
    if( c->kind == WIDGET_SET_GAMES_TEXT )
        return changed_or_full(UITree_WidgetSetNativeText(tree, c->node, c->owner, c->text));
    assert(c->kind == WIDGET_SET_GAMES_TEXT_COLOUR);
    return changed_or_full(UITree_WidgetSetNativeTextColor(tree, c->node, c->owner, c->a));
}

enum InterfaceWidgetAnswer
Interface_ChangeWidget(
    struct Interface* ui,
    struct InterfaceWidgetChange const* change)
{
    int32_t const node = Interface_ResolveNode(ui, change->node);
    uint64_t const made_by = node < 0 ? 0 : UITree_CompPluginOwner(ui->tree, node);

    assert(change->owner);
    assert(change->kind != WIDGET_CHANGE_NONE);
    if( node < 0 )
        return WIDGET_IS_GONE;
    if( made_by && made_by != change->owner )
        return WIDGET_IS_BLOCKED;
    if( change->kind >= WIDGET_SET_GAMES_HIDDEN )
        return change_games(ui, node, change);
    if( change->kind >= WIDGET_SET_OPERATION )
        return change_own(ui->tree, node, change);
    return change_any(ui, node, change);
}

void
Interface_ResetWidgetsOf(
    struct Interface* ui,
    uint64_t owner)
{
    assert(ui);
    ItemCovers_DropOwner(ui, -1, owner);
    UITree_WidgetResetOwner(ui->tree, owner);
}

void
Interface_ForgetPicture(
    struct Interface* ui,
    int picture)
{
    assert(ui);
    (void)UITree_WidgetClearGraphic(ui->tree, picture);
    (void)UITree_WidgetClearSkin(ui->tree, picture);
}
