#ifndef V4_INTERFACE_COMPONENT_ROLES_H
#define V4_INTERFACE_COMPONENT_ROLES_H

/*
 * A part of Interface: its parts by the names that plugins call them by: "minimap", "sidebar:3",
 * "orb_run". Which component each is, is in a table of the revision's (v3's, ui/uitree_role.h).
 * v3 remembers each answer, also that there is none, until the tree is another one.
 */
#include "ui/uitree_role.h"

#include <stdint.h>

struct Interface;

/* The table of roles; it stays the caller's. Names that are not in it are asked of its
 * `fallback`. */
void
Interface_SetRoleNames(
    struct Interface* ui,
    struct UITreeRoleTable const* names);
/* By a table that is not the interface's own. A role's name alone: no region. -1: none now. */
int32_t
Interface_FindNodeByRole(
    struct Interface const* ui,
    struct UITreeRoleTable* names,
    char const* role);
/* The component with this role or region name. -1: none now. */
int32_t
Interface_FindRegion(
    struct Interface* ui,
    char const* name);
/* A numbered component of a region of the gameframe: tab 3 of the sidebar. `part`: enum
 * UITreeFrameSlot. */
int32_t
Interface_FindRegionMember(
    struct Interface* ui,
    int part,
    int member);
/* All numbered components of the region with this name; -1 where there is none. `members` has
 * room for UITREE_FRAME_SLOT_NODES_MAX. Returns how many; 0: the region has none. */
int
Interface_ListRegionMembers(
    struct Interface* ui,
    char const* name,
    int32_t* members);

#endif
