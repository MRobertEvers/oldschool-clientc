#ifndef SRC_UI_TORIRS_CHROME_HANDLE_H
#define SRC_UI_TORIRS_CHROME_HANDLE_H

/*
 * Where the draggable handle stands on the edge of the screen.
 *
 * The person chooses a place; the game may cover it (the bank, a tab, the
 * world map). While it is covered the handle stands at the nearest free one,
 * and at the chosen one again when that is clear, because the chosen place is
 * an input here and never overwritten.
 *
 * Pure arithmetic over boxes: no state, no platform.
 */

enum ToriRSChromeHandleEdge
{
    TORIRS_CHROME_HANDLE_LEFT = 0,
    TORIRS_CHROME_HANDLE_RIGHT,
    TORIRS_CHROME_HANDLE_TOP,
    TORIRS_CHROME_HANDLE_BOTTOM,
    TORIRS_CHROME_HANDLE_COUNT
};

/** The middle of the handle, along its edge. In thousandths of that edge, so
 *  that it means the same place at another size. */
struct ToriRSChromeHandlePlace
{
    int edge;
    int along_milli;
};

struct ToriRSChromeHandleBox
{
    int x;
    int y;
    int w;
    int h;
};

struct ToriRSChromeHandleRoom
{
    int window_w;
    int window_h;
    /** The handle along its edge, and out from it. */
    int length;
    int depth;
    /** Kept clear between the handle and anything else, corners included. */
    int gap;
    struct ToriRSChromeHandleBox const* blocked;
    int blocked_count;
};

/**
 * @return 0 when no edge has room: the handle is not wanted now.
 * `out_place` is the place `out_box` stands at.
 */
int
ToriRSChromeHandle_Place(
    struct ToriRSChromeHandleRoom const* room,
    struct ToriRSChromeHandlePlace const* chosen,
    struct ToriRSChromeHandlePlace* out_place,
    struct ToriRSChromeHandleBox* out_box);

/** The edge place nearest to a finger. Free or not. */
struct ToriRSChromeHandlePlace
ToriRSChromeHandle_FromPoint(struct ToriRSChromeHandleRoom const* room, int x, int y);

/** The handle's box at a place. Free or not. */
struct ToriRSChromeHandleBox
ToriRSChromeHandle_Box(
    struct ToriRSChromeHandleRoom const* room, struct ToriRSChromeHandlePlace const* place);

#endif
