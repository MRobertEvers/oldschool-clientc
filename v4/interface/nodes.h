#ifndef V4_INTERFACE_NODES_H
#define V4_INTERFACE_NODES_H

/*
 * A part of Interface: its nodes. Which one a component is, and what one is.
 *
 * A node is named by its place in v3's tree, which is another one's when it has gone. Who keeps one
 * keeps a struct UITreeNodeRef, or its place and `incarnation`.
 */
#include "ui/uitree.h"

#include <stdbool.h>
#include <stdint.h>

struct Interface;

/* -1: there is none now. */
int32_t
Interface_FindNode(
    struct Interface const* ui,
    int component);
/* The one with this number that a script made in the component; `child` -1: the component
 * itself. */
int32_t
Interface_FindChild(
    struct Interface const* ui,
    int component,
    int child);

struct UITreeNodeRef
Interface_NodeRef(
    struct Interface const* ui,
    int32_t node);
/* -1: it has gone. */
int32_t
Interface_ResolveNode(
    struct Interface const* ui,
    struct UITreeNodeRef ref);
bool
Interface_IsSameNode(
    struct Interface const* ui,
    int32_t node,
    uint64_t incarnation);

/* It and all that it lies in are to be seen, whatever is drawn over it. */
bool
Interface_IsNodeShown(
    struct Interface const* ui,
    int32_t node);
/* Whether the game hides it or its parents. What only a plugin hides does not count, so that its
 * scripts go on. */
bool
Interface_IsHiddenByGame(
    struct Interface const* ui,
    int component);

/* Whether it is hidden itself; its parents do not count. */
bool
Interface_IsHidden(
    struct Interface const* ui,
    int32_t node);
bool
Interface_HasChildren(
    struct Interface const* ui,
    int32_t node);

/* What a node is. */
struct InterfaceNode
{
    int type; /* enum UITreeComponentType */
    int component;
    int parent;         /* the component that it lies in; -1: none */
    int child;          /* its number there, if a script made it; else -1 */
    int client_code;    /* the cache's word for what the client itself puts there */
    int button;         /* of an old interface: what a click on it does */
    bool is_if3;        /* of the newer kind of interface */
    int obj;            /* -1: none */
    int number_mode;    /* v3's, of the number on the obj */
    uint64_t owner;     /* the plugin that made it; 0: it is the game's */
    uint64_t operation; /* that plugin's name for whoever listens to a click on it */
};
struct InterfaceNode
Interface_DescribeNode(
    struct Interface const* ui,
    int32_t node);
/* The option that its file or a script gave it: "Continue". */
char const*
Interface_GetNodeOption(
    struct Interface const* ui,
    int32_t node);

/* Goes over all nodes: the one after `node` (-1: the first). -1: no more. It is a walk over the
 * whole tree: for who writes all of it down (game/game_snapshot.c), and for nothing in a frame. */
int32_t
Interface_NextNode(
    struct Interface const* ui,
    int32_t node);

/* Which tree this is, another one after a logout; and the count of changes to who is in it. */
struct InterfaceTreeVersion
{
    uint64_t tree;
    uint32_t changes;
};

/* Which tree this is (a new one after a logout), and how often nodes were added or removed. */
struct InterfaceTreeVersion
Interface_GetTreeVersion(struct Interface const* ui);

#endif
