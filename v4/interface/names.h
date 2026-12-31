#ifndef V4_INTERFACE_NAMES_H
#define V4_INTERFACE_NAMES_H

/*
 * A part of Interface: its parts by the names that plugins call them by: "minimap", "sidebar:3",
 * "orb_run". Which component each is, is in a table of the revision's (v3's, ui/uitree_role.h).
 * v3 remembers each answer, also that there is none, until the tree is another one.
 */
#include "ui/uitree_role.h"

#include <stdint.h>

struct Interface;

/* Its rows stay whose they are. What is not in it, v3 asks its `fallback` for. */
void
Interface_SetPartNames(
    struct Interface* ui,
    struct UITreeRoleTable const* names);
/* -1: there is none now. */
int32_t
Interface_FindPart(
    struct Interface* ui,
    char const* name);
/* One of a part's members: tab 3 of the sidebar. `part`: enum UITreeFrameSlot. */
int32_t
Interface_FindPartMember(
    struct Interface* ui,
    int part,
    int member);
/* Of a part that has members, by its name: each in the place of its number, -1 where there is none.
 * `members` has room for UITREE_FRAME_SLOT_NODES_MAX. Returns how many are written; 0: it has none,
 * or is no such part. */
int
Interface_ListPartMembers(
    struct Interface* ui,
    char const* name,
    int32_t* members);

#endif
