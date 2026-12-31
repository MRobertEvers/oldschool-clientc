#ifndef V4_INTERFACE_HOOKS_H
#define V4_INTERFACE_HOOKS_H

/*
 * A part of Interface: which scripts its nodes have for what may happen to them, and who has one.
 * Running them is GameCore's.
 */
#include "interface/interface.h"
#include "ui/uitree_hook.h"

#include <stdbool.h>
#include <stdint.h>

/* The script, and what it is given: by position, a string where that bit of `strings` is set. */
struct InterfaceHook
{
    int script;
    int component; /* that has it */
    int const* ints;
    int count;
    uint64_t strings;
    char const* const* texts; /* the first `text_count` of them, in their order */
    int text_count;
};
/* False: it has none. The arguments are good until the next call, or until a hook is changed. */
bool
Interface_FindHook(
    struct Interface* ui,
    int32_t node,
    enum UITreeHookKind kind,
    struct InterfaceHook* hook);

/* Goes over every visible node with a script for this event: the one after `node` (-1: the
 * first). -1: no more. It looks at every node, so only call it when the event has happened. */
int32_t
Interface_NextListener(
    struct Interface const* ui,
    enum UITreeHookKind kind,
    int32_t node);
/* Goes over the visible nodes with an onTimer script, in the reference's order. `at`: 0 before
 * the first. -1: no more. */
int32_t
Interface_NextTimer(
    struct Interface* ui,
    int* at);
/* All components with an onResize script. */
void
Interface_ListResizeListeners(
    struct Interface const* ui,
    struct InterfaceResized* listeners);
/* Of onSubChange, those that are open: into `listeners`, which has room for so many as
 * Interface_CountSlotListeners says. Returns how many. */
int
Interface_CountSlotListeners(struct Interface const* ui);
int
Interface_ListSlotListeners(
    struct Interface const* ui,
    struct UITreeNodeRef* listeners);

#endif
