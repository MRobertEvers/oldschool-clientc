#ifndef V4_GAME_PICTURE_H
#define V4_GAME_PICTURE_H

/*
 * One picture: painted by GameCore_Step, drawn by PlatformX_Present, good to the next
 * GameCore_Step.
 *
 * THE COMMAND LIST. Whoever draws walks it from the first to the last, and asks the game nothing:
 *     `frame`   v3's ToriRS_Frame over the interface's own list, in which the world is one entry:
 *               here, in this rectangle, from this eye. ToriRS_FrameNextCommand gives v3's commands
 *               one by one.
 *     `world`   what stands in the world, each by its SceneId, in the order it is drawn
 *               (painter/world_painter.h). It belongs before `frame`'s END_3D.
 * v3's frame has the world in it as well; but it looks each element up in v3's scene, and poses it
 * there.
 */
#include "platform/client_scale.h"
#include "render/torirs_frame.h"
#include "ui/uitree_emit.h"
#include "world/worldview.h"

#include <stdbool.h>

struct PaintersBuffer;

/* Where a boat's deck is drawn. A thing on it has its place in the world like any other, on the
 * deck's own map, which lies far away; from there it is brought to the boat. */
struct PictureDeck
{
    int parent;   /* the view that this one is drawn in: a deck's, or 0 */
    int corner_x; /* the deck's map */
    int corner_z;
    int x; /* where that corner is drawn */
    int y;
    int z;
    int yaw;      /* round it */
    float height; /* how high all on it is, of 1: less for a boat that lies flat */
};

/* `place` of a thing on that deck, as it is drawn. boats.c */
struct ToriDraw_Position
PictureDeck_Place(
    struct PictureDeck const* deck,
    struct ToriDraw_Position const* place);

/* A tile that a plugin has marked, as part of the ground: drawn behind the entry `after` of
 * `world`, and so under all that stands on it. They are in that order. */
struct PictureMark
{
    int after;
    struct UITreeEmitDesc drawn; /* an entry like those of the interface's list */
};

struct PluginShot
{
    char path[512];
};

/* With a bar or words the list is not drawn. */
struct Picture
{
    int width;
    int height;
    /* How it is put into the window, which is the same for who draws it and for who maps the mouse
     * (canvas/canvas.h). */
    struct ClientScaleSettings scaling;
    int interface_filter; /* with which it is scaled for that; enum ClientScaleFilter */
    /* The window has this size, in points, and else it may not be smaller. 0: no matter. */
    bool fixed;
    int window_width;
    int window_height;
    int loading_percent;       /* of the loading bar, 0..100. -1: none */
    char const* loading_words; /* on it, or alone on black. NULL: none */

    struct ToriRS_Frame frame;
    struct UITreeEmitBuffer const* interface; /* `frame`'s own list. NULL: nothing is open */
    struct UITreeEmitDesc view; /* the world's entry in it: UITREE_EMIT_NONE, it has none. Without a
                                   list: all of it */
    /* NULL: none is here. What is between PNTR_CMD_BEGIN_WORLD and PNTR_CMD_END_WORLD is on the
     * deck that these name. */
    struct PaintersBuffer const* world;
    /* ZBUF: the software renderer draws the world with a depth buffer. The others have one. */
    bool with_depth;
    struct PictureDeck decks[WORLDVIEW_MAX]; /* those that are named there */
    struct PictureMark const* marks;         /* for a painter; for one that tests depth they are in
                                                `frame`, with END_3D */
    int mark_count;
    /* What a plugin wants of the platform with this picture: to be kept under these names, and a
     * page to be shown (NULL: none). */
    struct PluginShot const* shots;
    int shot_count;
    char const* open_url;
    /* The map: its south-west zone, by which a renderer knows which zones to draw, and its side.
     * The eye is counted from its corner. */
    int zone_x;
    int zone_z;
    int zones;
    /* The player's. */
    int player_zone_x;
    int player_zone_z;
};

#endif
