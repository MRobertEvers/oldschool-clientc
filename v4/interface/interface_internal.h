#ifndef V4_INTERFACE_INTERNAL_H
#define V4_INTERFACE_INTERNAL_H

/* Interface's own files alone. */
#include "interface/interface.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_hook.h"
#include "ui/uitree_if_events.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_role.h"

/* The size of each that listens for another one, before a layout. */
struct ListenerSizes
{
    struct UITreeResizeHookSnapshot listeners[INTERFACE_MAX_RESIZE_LISTENERS];
    int count;
};

/* What it has of Scene's (assets.c). Each is locked once, however many nodes have it; and let go
 * when a look over the tree finds no node with it. */
struct ShownAssets
{
    struct ShownAsset
    {
        uint8_t held; /* enum LockState (assets.c) */
        bool filled;  /* or a sprite that is known to stay empty */
    }* by_asset_id;
    int asset_id_end; /* so far are they used */
    int asset_id_capacity;
    int locked_count;
    int locked_after_scan; /* held_count after the last look */
    bool scan_is_due;      /* something was, since then: a look is worth it */
    bool has_new_loaded;   /* since the last list */
    /* A node has v3's name for these, not the number. A model is in v3's scene under that name,
     * from when it is filled: v3's frame and v3's animation of components look there. */
    struct ShownByName
    {
        enum InterfaceAssetKind what; /* no sprite */
        int name;
        int asset;
        int shown_model; /* a model: what v3's scene has, until `asset` is filled the one before it.
                      0: nothing yet */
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
    }* node_sprites;
    int on_nodes_cap;
    uint32_t list_count; /* made so far */
    bool listed;         /* the last picture had one: it may be drawn again */
    /* Entries of the list as it is that wait for a picture. */
    struct ShownLate
    {
        int at;
        int32_t node; /* whose picture it is then. -1: one of many on it */
        int asset;
    }* pending_sprites;
    int pending_count;
    int late_cap;
};

/* The items that plugins have put over the game's own (item_covers.c). v3's tree keeps the game's
 * icon, and that of a plugin that another one has covered, where no look over the tree finds
 * them. */
struct ItemCovers
{
    struct ItemCover
    {
        struct UITreeNodeRef node; /* incarnation 0: this row is free */
        uint64_t owner;
        int icon;
        int game_icon;
        int next; /* of the same node, or free: its row + 1; 0: none */
    }* rows;
    int count;
    int cap;
    int free;   /* a row + 1 */
    int* first; /* by the node's place: a row + 1 */
    int first_cap;
};

/* An interface that is being unpacked (unpack.c): first the sprites and fonts are asked for, in
 * the order in which v3's bake writes them into the nodes; then the models of the nodes. */
struct UnpackState
{
    int group; /* 0: none */
    struct ToriRS_ComponentPack const* components;
    bool nodes_are_created; /* its nodes are */
    struct UnpackAsset
    {
        enum InterfaceAssetKind what;
        int name;
        int asset; /* 0: not answered yet */
    }* assets;
    int asset_count;
    int wanted_cap;
    int answered_count; /* so many of them */
    int used_count;     /* and written into nodes */
};

/* The frame of a client of 2004 (gameframe.c). */
struct InterfaceGameframe
{
    bool is_built;
    int selected_tab; /* that is seen */
    int flashing_tab; /* that is pointed at. -1: none */
    bool flash_hidden;
    bool changed;           /* since the last list */
    bool input_prompt_open; /* something is asked for in the chat box */
    int32_t chat_node;      /* the node of the chat box; -1: none */
    /* client_component_count.c */
    int client_component_count; /* so many were there when they were written */
    int gender_sprites[2];
};

struct Interface
{
    /* Its `interface_parents` are the slots: a component, and the group in it. */
    struct UITree* tree;
    int top;           /* -1: none */
    int32_t top_layer; /* the node it hangs under, so that what is drawn over it stays behind it in
                          the tree */
    /* When the top was last changed. What stays open without its slot had these sizes when it was
     * last seen. */
    struct ListenerSizes last_top_sizes;
    struct UIIfEventTable events;
    struct UITreeEmitBuffer list;
    struct UITreeEmitRetainGate list_stamp; /* the tree's marks when it was made */
    bool list_is_stale;                     /* the components that it points into have moved */
    int world_entry;                        /* in it, where the world is seen. -1: nowhere */
    struct ShownAssets assets;
    struct ItemCovers item_covers;
    struct UnpackState unpacking;
    struct InterfaceRequest* requests; /* those without an answer */
    int request_count;
    int request_cap;
    int requests_taken;
    struct UITreeRoleTable role_names; /* component_roles.c */
    struct InterfaceGameframe gameframe;
    /* Of the hook that was given out last (hooks.c). */
    int hook_ints[UITREE_HOOK_ARG_MAX];
    char const* hook_texts[UITREE_HOOK_STR_ARG_MAX];
    /* The list that was given out last (widgets_read.c). */
    struct InterfaceChild* children;
    int child_cap;
};

/* Puts the interface's outermost nodes under `parent`; -1: detached and invisible. */
void
Interface_AttachGroup(
    struct Interface* ui,
    int group,
    int32_t parent);
/* gameframe.c */
void
Interface_ResetGameframe(struct Interface* ui);
/* A slot was filled or emptied: decides again what the chat box shows. */
void
Interface_UpdateChatSlots(
    struct Interface* ui,
    int slot);
/* True once after a change: the draw list has to be made again. */
bool
Interface_TakeGameframeChanged(struct Interface* ui);
/* unpack.c */
void
Interface_AddRequest(
    struct Interface* ui,
    struct InterfaceRequest request);
/* Fills in fonts and loaded sprites of a new draw list. */
void
ShownAssets_ResolveList(struct Interface* ui);
/* The same list as before: fills in the sprites that were loaded since. False: none. */
bool
ShownAssets_ResolvePending(struct Interface* ui);

/* Sprites, fonts, models and animations of the components: which are locked, which no component
 * uses any more, and which are not loaded yet. */
void
ShownAssets_Free(struct ShownAssets* assets);
/* A plugin shows `icon` over what the node showed until now, `shown`. */
void
ItemCovers_AddCover(
    struct Interface* ui,
    int32_t node,
    uint64_t owner,
    int icon,
    int shown);
/* The game has changed the item itself: no plugin covers it any more. */
void
ItemCovers_RemoveNode(
    struct Interface* ui,
    int32_t node);
/* Removes this plugin's cover from `node`, or from all nodes (-1). */
void
ItemCovers_RemoveOwner(
    struct Interface* ui,
    int32_t node,
    uint64_t owner);
/* Removes the covers of nodes that no longer exist. */
void
ItemCovers_RemoveStale(struct Interface* ui);

#endif
