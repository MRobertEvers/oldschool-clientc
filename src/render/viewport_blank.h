#ifndef SRC_RENDER_VIEWPORT_BLANK_H
#define SRC_RENDER_VIEWPORT_BLANK_H

/*
 * A viewport with no world to draw, and the picture that stands in for it.
 *
 * After a teleport there are frames whose world is not there yet: until the new
 * one's nearest zones have come, and, of a client with no room for two, from
 * the old one's going. The reference draws its "Loading - please wait." box
 * over the last frame it drew, which stays on the screen (deob
 * Statics.method6189). Here the interface is drawn live, so the world's pixels
 * are what has to be kept:
 *
 *   KEEP  a picture of the world is copied out of this frame, once, when the
 *         world to come has nothing where the player will stand (`ends`);
 *   DRAW  it is drawn where the world would be, on every frame without one;
 *   DROP  it goes: the new world is drawn, or none is to be waited for.
 *
 * No other frame copies anything, and nothing is held between two teleports.
 * There may be none -- the first world, a renderer that could not take it (it
 * draws black for DRAW then), a commit before a frame could be drawn -- or it
 * may have stood for VIEWPORT_BLANK_HOLD_MAX_US: the viewport is black.
 *
 * The box waits VIEWPORT_BLANK_BOX_AFTER_US, so a world that is there within a
 * few frames shows none.
 *
 * Nothing here draws or reads the game: the caller says what it sees once a
 * drawn frame and hands the renderer the answer.
 */

#include "render/torirs_render.h"

#include <stdbool.h>
#include <stdint.h>

#define VIEWPORT_BLANK_BOX_AFTER_US (150u * 1000u)
#define VIEWPORT_BLANK_HOLD_MAX_US (10u * 1000u * 1000u)

/** What the frame about to be drawn has. */
struct ViewportBlankFrame
{
    /** There is a world viewport (not the title, nor the lobby). */
    bool viewport;
    /** Its world is drawn. */
    bool world;
    /** It is blanked: the player is not where the drawn world is, or none is
     *  drawn. */
    bool blanked;
    /** The world drawn will go before there is one to draw in its place. */
    bool ends;
    /** Which world it is; another one after each commit. */
    uint32_t world_id;
    uint64_t now_us;
};

struct ViewportBlank
{
    bool blanked;
    uint64_t since_us;
    /** A picture was asked for and not dropped, and of which world. */
    bool kept;
    uint32_t kept_of;
    /** This frame's step. */
    enum ToriRS_WorldHoldOp op;
};

/** Once for a frame that is drawn, before it is. */
enum ToriRS_WorldHoldOp
ViewportBlank_Step(
    struct ViewportBlank* blank,
    struct ViewportBlankFrame const* frame);

/** The world of a frame wants keeping, and no frame has been drawn since: the
 *  next one is not one to leave out. */
bool
ViewportBlank_Owed(
    struct ViewportBlank const* blank,
    struct ViewportBlankFrame const* frame);

/** The last step's: the picture stands where the world would be. */
bool
ViewportBlank_Held(struct ViewportBlank const* blank);

/** The viewport has been blanked for long enough to say so. */
bool
ViewportBlank_BoxDue(
    struct ViewportBlank const* blank,
    uint64_t now_us);

#endif
