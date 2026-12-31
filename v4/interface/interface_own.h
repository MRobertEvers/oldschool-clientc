#ifndef V4_INTERFACE_OWN_H
#define V4_INTERFACE_OWN_H

/* Interface's own files alone. */
#include "interface/interface.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_if_events.h"
#include "ui/uitree_layout.h"

/* The size of each that listens for another one, before a layout. */
struct Sizes
{
    struct UITreeResizeHookSnapshot of[INTERFACE_LISTEN_MOST];
    int count;
};

struct Interface
{
    struct CacheProvider* provider;
    /* Its `interface_parents` are the slots: a component, and the group in it. */
    struct UITree* tree;
    int top;           /* -1: none */
    int32_t top_place; /* the node it hangs under, so that what is drawn over it stays behind it in
                          the tree */
    /* When the top was last changed. What stays open without its slot had these sizes when it was
     * last seen. */
    struct Sizes seen;
    struct UIIfEventTable events;
    struct UITreeEmitBuffer list;
    struct UITreeEmitRetainGate listed; /* the tree's marks when it was made */
};

#endif
