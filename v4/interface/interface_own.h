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

/* What it has of Scene's (assets.c). Each is locked once, however many nodes have it; and let go
 * when a look over the tree finds no node with it. */
struct ShownAssets
{
    struct ShownAsset
    {
        uint8_t held; /* enum HeldAs (assets.c) */
        bool filled;  /* or a sprite that is known to stay empty */
    }* by_number;
    int by_number_end; /* so far are they used */
    int by_number_cap;
    int held_count;
    int looked_at;    /* held_count after the last look */
    bool closed;      /* something was, since then: a look is worth it */
    bool some_filled; /* since the last list */
    /* A node has v3's name for these, not the number. A model is in v3's scene under that name,
     * from when it is filled: v3's frame and v3's animation of components look there. */
    struct ShownByName
    {
        enum InterfaceAssetKind what; /* no sprite */
        int name;
        int asset;
        int there; /* a model: what v3's scene has, until `asset` is filled the one before it. 0:
                      nothing yet */
    }* named;
    int named_count;
    int named_cap;
    /* The picture that each node had in the last list, by its place in the tree: until another one
     * is filled, it keeps that. An icon is new with each count and border, so this is seen
     * often. */
    struct ShownOnNode
    {
        uint64_t incarnation; /* of the node: its place may be another one's by now */
        uint32_t list;        /* `lists` when it was in one */
        int asset;
    }* on_nodes;
    int on_nodes_cap;
    uint32_t lists; /* made so far */
    bool listed;    /* the last picture had one: it may be drawn again */
    /* Entries of the list as it is that wait for a picture. */
    struct ShownLate
    {
        int at;
        int32_t node; /* whose picture it is then. -1: one of many on it */
        int asset;
    }* late;
    int late_count;
    int late_cap;
};

/* An interface that is being unpacked (requests.c): first the sprites and fonts are asked for, in
 * the order in which v3's bake writes them into the nodes; then the models of the nodes. */
struct Unpacking
{
    int group; /* 0: none */
    struct ToriRS_ComponentPack const* components;
    bool made; /* its nodes are */
    struct WantedAsset
    {
        enum InterfaceAssetKind what;
        int name;
        int asset; /* 0: not answered yet */
    }* wanted;
    int wanted_count;
    int wanted_cap;
    int answered; /* so many of them */
    int used;     /* and written into nodes */
};

struct Interface
{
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
    int world_entry;                    /* in it, where the world is seen. -1: nowhere */
    struct ShownAssets assets;
    struct Unpacking unpacking;
    struct InterfaceRequest* requests; /* those without an answer */
    int request_count;
    int request_cap;
    int requests_given;
};

/* Those nodes of the group that hang under none of its own go under `parent`; -1: nowhere, and
 * unseen. */
void
Interface_Hang(
    struct Interface* ui,
    int group,
    int32_t parent);
/* requests.c */
void
Interface_Ask(
    struct Interface* ui,
    struct InterfaceRequest request);
/* assets.c. A new list: each entry gets the number of its font, and a sprite that can be seen. */
void
ShownAssets_FillList(struct Interface* ui);
/* The same list again: those that have come since. False: none has. */
bool
ShownAssets_FillLate(struct Interface* ui);
void
ShownAssets_Free(struct ShownAssets* assets);

#endif
