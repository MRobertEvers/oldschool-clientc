#include "interface/nodes.h"

#include "interface/interface_internal.h"

#include <assert.h>

int32_t
Interface_FindNode(
    struct Interface const* ui,
    int component)
{
    assert(ui);
    return UITree_FindByComponentId(ui->tree, component);
}

int32_t
Interface_FindChild(
    struct Interface const* ui,
    int component,
    int child)
{
    int32_t const node = Interface_FindNode(ui, component);

    return node >= 0 && child != -1 ? UITree_FindDynamicChildBySubid(ui->tree, node, child) : node;
}

struct UITreeNodeRef
Interface_NodeRef(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_RefAt(ui->tree, node);
}

int32_t
Interface_ResolveNode(
    struct Interface const* ui,
    struct UITreeNodeRef ref)
{
    assert(ui);
    return UITree_ResolveRef(ui->tree, ref);
}

bool
Interface_IsSameNode(
    struct Interface const* ui,
    int32_t node,
    uint64_t incarnation)
{
    assert(ui);
    return UITree_ResolveRef(
               ui->tree, (struct UITreeNodeRef){ ui->tree->instance_id, incarnation, node }) >= 0;
}

bool
Interface_IsNodeShown(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return !UITree_NodeOrAncestorDisplayHidden(ui->tree, node);
}

bool
Interface_IsHiddenByGame(
    struct Interface const* ui,
    int component)
{
    assert(ui);
    return UITree_ComponentOrAncestorHidden(ui->tree, component);
}

bool
Interface_IsHidden(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_CompHide(ui->tree, node) != 0;
}

bool
Interface_HasChildren(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_CompFirstChild(ui->tree, node) >= 0;
}

struct InterfaceNode
Interface_DescribeNode(
    struct Interface const* ui,
    int32_t node)
{
    struct UITree const* const tree = ui->tree;
    int32_t const in = UITree_CompParent(tree, node);

    assert(node >= 0);
    return (struct InterfaceNode){
        .type = UITree_CompType(tree, node),
        .component = UITree_CompComponentId(tree, node),
        .parent = in >= 0 ? UITree_CompComponentId(tree, in) : -1,
        .child = UITree_CompDynamic(tree, node) ? UITree_CompDynamicChildIndex(tree, node) : -1,
        .client_code = UITree_CompClientCode(tree, node),
        .button = UITree_CompButtonType(tree, node),
        .is_if3 = UITree_CompIf3(tree, node),
        .obj = UITree_CompItemId(tree, node),
        .number_mode = UITree_CompItemNumMode(tree, node),
        .owner = UITree_CompPluginOwner(tree, node),
        .operation = UITree_CompPluginOpSerial(tree, node),
    };
}

char const*
Interface_GetNodeOption(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_MenuOption(ui->tree, node).text;
}

int32_t
Interface_NextNode(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    assert(node >= -1);
    /* tree-walk-exempt: a program outside has asked for all nodes; no frame of a player's does */
    for( node++; node < (int32_t)ui->tree->component_count; node++ )
        if( !UITree_CompFreed(ui->tree, node) )
            return node;
    return -1;
}

/* Which tree this is (a new one after a logout), and how often nodes were added or removed. */
struct InterfaceTreeVersion
Interface_GetTreeVersion(struct Interface const* ui)
{
    assert(ui);
    return (struct InterfaceTreeVersion){ ui->tree->instance_id, ui->tree->generation };
}
