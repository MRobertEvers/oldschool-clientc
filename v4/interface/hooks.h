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

/* Every node that has one and that the game does not hide: the one behind `node` (-1: the first).
 * -1: no more. It looks at every node: only when something has happened that they listen for. */
int32_t
Interface_NextListener(
    struct Interface const* ui,
    enum UITreeHookKind kind,
    int32_t node);
/* Those of onTimer, in the order of the reference's walk. `at`: 0 before the first. -1: no more. */
int32_t
Interface_NextTimer(
    struct Interface* ui,
    int* at);
/* Of onResize, all. */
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
