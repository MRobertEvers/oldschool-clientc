#ifndef V4_GAME_MINIMAP_CHANGES_H
#define V4_GAME_MINIMAP_CHANGES_H

/*
 * The round map (minimap/minimap.h) in the game: GameCore tells it which map is in use, which door
 * has changed and who is where, and answers what it asks for. Included by game/ alone.
 *
 * THE LIST STANDS WHILE THE CAMERA TURNS. The interface's list has one entry each for the map and
 * the compass. What is in them is another in every picture, so Paint writes it there; nobody is
 * told, and no list is made for it.
 */
struct GameCore;
struct ToriRS_Location;
struct UITreeEmitBuffer;
struct UITreeHostRequest;

void
GameCore_ResetMiniMap(struct GameCore* core); /* the session has ended */
/* Another map is in use: its corner is so many tiles further. */
void
GameCore_MoveMiniMapToMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z);
/* The player may be on another level. */
void
GameCore_UpdateMiniMapLevel(struct GameCore* core);
/* A loc of the big map is another one now. `type` NULL: there is none. */
struct MinimapLocChange
{
    int shape;
    int angle;
    struct ToriRS_Location const* type;
};
void
GameCore_UpdateMiniMapLoc(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct MinimapLocChange const* was,
    struct MinimapLocChange const* now);
/* A tile of the view's map in use; less than 0: none. The scripts are told. */
void
GameCore_SetMapFlag(
    struct GameCore* core,
    int view,
    int x,
    int z);

/* What v3's tree asks for its two entries. */
int
GameCore_AnswerTreeMinimapRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request);
/* A new list. */
void
GameCore_BindMiniMapEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);
/* For the picture. After the world's part. */
void
GameCore_PaintMiniMap(struct GameCore* core);

#endif
