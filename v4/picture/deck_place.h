#ifndef V4_PICTURE_DECK_PLACE_H
#define V4_PICTURE_DECK_PLACE_H

/* Where a boat's deck is drawn. A thing on it has its place in the world like any other, on the
 * deck's own map, which lies far away; from there it is brought to the boat. A calculation, for who
 * draws and for who looks what is under the pointer. */
struct ToriDraw_Position;

struct PictureDeck
{
    int parent;   /* the view that this one is drawn in: a deck's, or 0 */
    int origin_x; /* the deck's map */
    int origin_z;
    int x; /* where that corner is drawn */
    int y;
    int z;
    int yaw;            /* round it */
    float height_scale; /* how high all on it is, of 1: less for a boat that lies flat */
};

/* `place` of a thing on that deck, as it is drawn. */
struct ToriDraw_Position
PictureDeck_TransformPosition(
    struct PictureDeck const* deck,
    struct ToriDraw_Position const* place);

#endif
