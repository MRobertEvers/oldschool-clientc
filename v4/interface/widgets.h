#ifndef V4_INTERFACE_WIDGETS_H
#define V4_INTERFACE_WIDGETS_H

/*
 * A part of Interface: what plugins make of it. A plugin makes nodes of its own, and changes the
 * game's. Of those v3's tree keeps what the game has written, and goes on taking what it writes; so
 * all of a plugin can be taken back at once, or a node of it.
 *
 * `owner` is the plugin's number, never 0. What it changes is said in one struct and done by one
 * function; what is locked for it (an icon, a picture) is handed over first.
 */
#include "ui/uitree.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Interface;
struct UITreeHost;

enum InterfaceWidgetResult
{
    WIDGET_CHANGED,
    WIDGET_FAILED,
    WIDGET_NOT_FOUND,         /* it, or the one that it was to be put beside */
    WIDGET_NOT_ALLOWED,       /* it is somebody else's, or of another kind */
    WIDGET_BAD_ARGUMENT,      /* what is asked for */
    WIDGET_TOO_MANY_OWNERS,   /* so many plugins have changed it already */
    WIDGET_NOT_IN_WORLD_LAYER /* it is in no layer over the world */
};

/* ---- made ---- */

enum InterfaceWidgetKind
{
    WIDGET_TEXT,
    WIDGET_IMAGE, /* or an item */
    WIDGET_RECT,
    WIDGET_MODEL
};
/* A component made by a plugin, only one with this name in `parent`. `font`: v3's name for the
 * font of a text. -1: it is not possible. */
int32_t
Interface_CreateWidget(
    struct Interface* ui,
    struct UITreeNodeRef parent,
    uint64_t owner,
    enum InterfaceWidgetKind kind,
    char const* name,
    int font);

/* ---- changed ---- */

/* In three parts, by whose node it may be. */
enum InterfaceWidgetChangeKind
{
    WIDGET_CHANGE_NONE,
    /* Of any node, the game's or its own. */
    WIDGET_SET_POSITION,     /* a, b */
    WIDGET_SET_SIZE,         /* a, b */
    WIDGET_SET_HIDDEN,       /* a; the game goes on as if it were not */
    WIDGET_SET_OUTLINE,      /* a: a text has one */
    WIDGET_SET_EXTRA_HEIGHT, /* a: of a layer over the world */
    WIDGET_SET_OPACITY,      /* a: 0..255 */
    WIDGET_SET_ANCHOR,       /* a: enum UITreeWidgetRelation, to `target` */
    WIDGET_SET_SPRITE,       /* a: Scene's number. The game's is seen again when it is taken back */
    WIDGET_SET_SIZED_SPRITE, /* and its size, b, c; 0, 0 on the game's */
    WIDGET_RESET,            /* as the game has it */
    /* Of its own. */
    WIDGET_SET_OPERATION, /* a: 1..; `text` is its option, `operation` who listens. "": none */
    WIDGET_REMOVE,
    WIDGET_SET_CANVAS_POSITION, /* a, b */
    WIDGET_MOVE_AFTER,          /* `target` */
    WIDGET_SET_TEXT,            /* `text` */
    WIDGET_SET_TEXT_COLOUR,     /* a: 0xRRGGBB */
    WIDGET_SET_TEXT_ALIGN,      /* a, b: across and down, v3's */
    WIDGET_SET_RECT,            /* a: 0xRRGGBB; b: it is filled */
    /* Of the game's. */
    WIDGET_SET_GAME_HIDDEN,      /* a; it is so for the game too */
    WIDGET_SET_SCROLL_SIZE,      /* a, b */
    WIDGET_SET_MASK,             /* a: Scene's number; 0: none */
    WIDGET_SET_GAME_TEXT,        /* `text` */
    WIDGET_SET_GAME_TEXT_COLOUR, /* a: 0xRRGGBB */
    WIDGET_SET_GAME_ITEM /* a: the obj, -1: none; b: its count; c: its icon, Scene's number; d: its
                             number mode, -1: the game's */
};
struct InterfaceWidgetChange
{
    enum InterfaceWidgetChangeKind kind;
    struct UITreeNodeRef node;
    struct UITreeNodeRef target;
    uint64_t owner;
    int a;
    int b;
    int c;
    int d;
    char const* text;
    uint64_t operation;
};
enum InterfaceWidgetResult
Interface_ChangeWidget(
    struct Interface* ui,
    struct InterfaceWidgetChange const* change);
/* The plugin has ended: removes its components and undoes its changes. */
void
Interface_ResetPluginChanges(
    struct Interface* ui,
    uint64_t owner);
/* A plugin's sprite was freed: no component shows it any more. */
void
Interface_RemoveSpriteEverywhere(
    struct Interface* ui,
    int picture);

/* ---- read (widgets_read.c) ---- */

struct InterfaceBox
{
    int x;
    int y;
    int width;
    int height;
};
/* Its box on the canvas as it is drawn, and its box within its parent. Computes the layout if
 * needed. */
void
Interface_GetBoxes(
    struct Interface* ui,
    int32_t node,
    struct InterfaceBox* drawn,
    struct InterfaceBox* in_parent);
/* Its box on the canvas from the last layout. False: it has none, or is not visible. */
bool
Interface_GetLastBox(
    struct Interface const* ui,
    int32_t node,
    struct InterfaceBox* drawn);

/* `host`, `hovered`: as for Interface_BuildDrawList. */
bool
Interface_IsWidgetVisible(
    struct Interface const* ui,
    struct UITreeHost const* host,
    int hovered,
    int32_t node);
/* A click can reach it, even if a plugin has hidden it. */
bool
Interface_IsWidgetUsable(
    struct Interface const* ui,
    struct UITreeHost const* host,
    int32_t node);

/* What of it a plugin watches: read often. */
struct InterfaceWidgetState
{
    struct InterfaceBox drawn;
    struct InterfaceBox in_parent;
    bool is_visible;
    bool is_usable;
    bool is_hidden;         /* it itself, */
    bool is_hidden_by_game; /* by a packet or a script */
    bool has_sprite;        /* a picture, it or what lies in it */
    int sprite;             /* Scene's number, and its frame. 0: none */
    int frame;
    uint64_t text_hash;
    uint64_t incarnation;
};
void
Interface_ReadWidgetState(
    struct Interface* ui,
    struct UITreeHost const* host,
    int hovered,
    int32_t node,
    struct InterfaceWidgetState* state);

/* All else that is on it. The words are good until the tree is changed. */
struct InterfaceWidgetDetail
{
    int sprite; /* Scene's number. 0: none */
    int obj_count;
    int model;     /* v3's name; -1: none */
    int animation; /* -1: none, or it is no model */
    int font;      /* v3's name; -1: none, or it is no text */
    int colour;
    int x; /* as it was given to the layout */
    int y;
    int width;
    int height;
    int scroll_x;
    int scroll_y;
    int scroll_width; /* 0: it is no layer */
    int scroll_height;
    int transparency; /* 0..255 */
    char const* text;
    char const* option;
    char const* operations[UITREE_MENU_OPTION_SLOTS];
    int operation_count; /* up to the last that is not "" */
};
void
Interface_ReadWidgetDetail(
    struct Interface const* ui,
    int32_t node,
    struct InterfaceWidgetDetail* detail);

enum InterfaceChildren
{
    CHILDREN_ALL,
    CHILDREN_FROM_CACHE,          /* the interface's own */
    CHILDREN_FROM_SCRIPTS,        /* by their numbers, not as they lie */
    CHILDREN_FROM_OPEN_INTERFACES /* of another interface */
};
struct InterfaceChild
{
    int number; /* a script's own, else its place in the list */
    int32_t node;
};
/* The component's children, without those made by plugins (except CHILDREN_ALL). Valid until the
 * next call. Returns how many. */
int
Interface_ListChildren(
    struct Interface* ui,
    int32_t node,
    enum InterfaceChildren which,
    struct InterfaceChild const** children);
/* The node that it lies in. -1: none. */
int32_t
Interface_FindParent(
    struct Interface const* ui,
    int32_t node);

#endif
