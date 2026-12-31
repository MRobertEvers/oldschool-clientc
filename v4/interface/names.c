#include "interface/names.h"

#include "interface/interface_own.h"
#include "ui/uitree_frame.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

void
Interface_SetPartNames(
    struct Interface* ui,
    struct UITreeRoleTable const* names)
{
    assert(ui);
    assert(names);
    ui->part_names = *names;
}

static int32_t
named(
    struct Interface* ui,
    char const* name)
{
    return UITree_RoleNodeByName(ui->tree, &ui->part_names, name);
}

int32_t
Interface_FindPartMember(
    struct Interface* ui,
    int part,
    int member)
{
    char name[UITREE_ROLE_NAME_MAX];

    assert(ui);
    snprintf(name, sizeof(name), "frame_%s_%d", UITree_RoleSlotName(part), member);
    return named(ui, name);
}

int
Interface_ListPartMembers(
    struct Interface* ui,
    char const* name,
    int32_t* members)
{
    int const part = UITree_RoleSlotFromName(name);
    int count = 0;

    assert(members);
    for( int i = 0; part >= 0 && i < UITREE_FRAME_SLOT_NODES_MAX; i++ )
    {
        members[i] = Interface_FindPartMember(ui, part, i);
        if( members[i] >= 0 )
            count = i + 1;
    }
    return count;
}

/* All tabs lie in one component: that is the sidebar. */
static int32_t
find_sidebar(struct Interface* ui)
{
    int32_t all = -1;

    for( int i = 0; i < UITREE_FRAME_SLOT_NODES_MAX; i++ )
    {
        int32_t const tab = Interface_FindPartMember(ui, UITREE_FRAME_SLOT_SIDEBAR, i);
        int32_t const in = tab >= 0 ? UITree_CompParent(ui->tree, tab) : -1;

        if( in < 0 )
            continue;
        if( all >= 0 && all != in )
            return -1;
        all = in;
    }
    return all;
}

int32_t
Interface_FindPart(
    struct Interface* ui,
    char const* name)
{
    int const slot = UITree_RoleSlotFromName(name);
    char const* const colon = strchr(name, ':');
    char part[UITREE_ROLE_NAME_MAX];
    int32_t node;

    assert(ui);
    if( slot >= 0 )
    {
        if( slot == UITREE_FRAME_SLOT_SIDEBAR && (node = find_sidebar(ui)) >= 0 )
            return node;
        snprintf(part, sizeof(part), "frame_%s", UITree_RoleSlotName(slot));
        node = named(ui, part);
        return node >= 0 ? node : UITree_FrameSlotNode(ui->tree, slot);
    }
    node = named(ui, name);
    if( node >= 0 || !colon || colon == name || (size_t)(colon - name) >= sizeof(part) )
        return node;
    /* "sidebar:3" */
    snprintf(part, sizeof(part), "%.*s", (int)(colon - name), name);
    if( UITree_RoleSlotFromName(part) < 0 )
        return -1;
    return Interface_FindPartMember(
        ui,
        UITree_RoleSlotFromName(part),
        UITree_RoleSlotMemberFromName(UITree_RoleSlotFromName(part), colon + 1));
}
