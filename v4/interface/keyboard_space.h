#ifndef V4_INTERFACE_KEYBOARD_SPACE_H
#define V4_INTERFACE_KEYBOARD_SPACE_H

/*
 * A part of Interface: the space that a phone's on-screen keyboard takes from the canvas. v3's
 * layout keeps it once for all trees of components, the title's too: so no struct Interface is
 * named here, and it may be set before there is one. After a change lay them out again
 * (Interface_InvalidateLayout, Title_InvalidateLayout).
 */
#include <stdbool.h>

/* In rows of the canvas, from its bottom. 0: it is down. */
void
KeyboardSpace_SetHeight(int height);
/* The first row that is covered; without a keyboard the height of the canvas. */
int
KeyboardSpace_GetTopEdge(void);
/* All is drawn so many rows higher, for the field that is typed into to be seen. False: it was so
 * already. */
bool
KeyboardSpace_SetLift(int rows);

#endif
