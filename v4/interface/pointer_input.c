#include "interface/pointer_input.h"

#include "interface/interface_internal.h"
#include "interface/nodes.h"

#include <assert.h>

bool
Interface_IsPointInNode(
    struct Interface const* ui,
    int32_t node,
    int x,
    int y)
{
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;

    assert(ui);
    UITree_LayoutGetBounds(ui->tree, node, &left, &top, &width, &height);
    return x >= left && x < left + width && y >= top && y < top + height;
}

int
Interface_FindTextFieldAt(
    struct Interface const* ui,
    struct UITreeHost const* asks,
    int x,
    int y)
{
    assert(ui);
    assert(asks);
    return UITree_InputHitTest(ui->tree, asks, x, y);
}

int
Interface_GetFocusedTextField(struct Interface const* ui)
{
    assert(ui);
    return UITree_InputFocusId(ui->tree);
}

int
Interface_FocusTextField(
    struct Interface* ui,
    int field)
{
    int lost;

    assert(ui);
    lost = UITree_InputSetFocusId(ui->tree, field);
    return lost != field ? lost : -1;
}

bool
Interface_HasScriptDragRequest(struct Interface* ui)
{
    int32_t node;

    assert(ui);
    if( !ui->tree->pending_drag_pickup )
        return false;
    node = Interface_ResolveNode(ui, ui->tree->pending_drag_pickup_ref);
    if( node >= 0 && Interface_IsNodeShown(ui, node) )
        return true;
    ui->tree->pending_drag_pickup = 0;
    return false;
}

void
Interface_SetComponentDragBlocked(
    struct Interface* ui,
    bool blocked)
{
    assert(ui);
    ui->tree->anti_drag = blocked;
}

struct DragThreshold
Interface_GetDragThreshold(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return (struct DragThreshold){ .distance = UITree_CompDragDeadZone(ui->tree, node),
                                   .time = UITree_CompDragDeadTime(ui->tree, node) };
}
