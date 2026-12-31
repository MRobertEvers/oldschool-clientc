#ifndef V4_GAME_LOADING_BOX_H
#define V4_GAME_LOADING_BOX_H

/*
 * The box over the last picture: "Loading - please wait." while what is near the player takes too
 * long after a teleport (GameCore_NeedsMapLoadingBox), and that the connection is lost. The real
 * client has one for both. Scripts can switch it off (setshowloadingmessages: a cutscene).
 *
 * It is the last entries of the picture's list. That list is the interface's, which keeps it as
 * long as nothing changes: so while there is a box, and only then, the picture has a copy.
 */
#include "ui/uitree_emit.h"

#include <stdbool.h>

struct GameCore;

struct LoadingBox
{
    bool shown; /* in the last picture */
    struct UITreeEmitBuffer list;
};

/* The box over the world: connection lost, or the map is loading. */
bool
GameCore_NeedsLoadingBox(struct GameCore const* core);
/* Last in Paint. */
void
GameCore_PaintLoadingBox(struct GameCore* core);
void
GameCore_FreeLoadingBox(struct GameCore* core);

#endif
