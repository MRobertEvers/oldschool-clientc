#ifndef V4_GAME_TITLE_PART_H
#define V4_GAME_TITLE_PART_H

/* GameCore's part for the title screen (title/title.h). Included by game/ alone. */

#include "scene/scene_host.h"
#include "ui/uitree_host.h"

#include <stdbool.h>

struct GameCore;
struct Title;

struct TitlePart
{
    struct Title* title; /* NULL: the player is in the game, or on his way there without it */
    struct UITreeHost asks;
    SceneId* pictures; /* locked */
    int picture_count;
};

/* It comes as soon as its pictures are here. If it is there already it stays. */
void
GameCore_ShowTitle(struct GameCore* core);
void
GameCore_CloseTitle(struct GameCore* core);
/* A frame's keys and clicks: a login may begin. */
void
GameCore_TitleInput(struct GameCore* core);
/* Into core->picture, in place of the interface's. */
void
GameCore_ListTitle(struct GameCore* core);
/* The session has ended, or did not begin: what the title says of it. */
void
GameCore_ShowLoginMessage(
    struct GameCore* core,
    int event); /* enum SessionEvent */

#endif
