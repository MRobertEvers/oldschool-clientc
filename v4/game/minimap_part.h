#ifndef V4_GAME_MINIMAP_PART_H
#define V4_GAME_MINIMAP_PART_H

/*
 * GameCore's part for the round map, for what is drawn over the world, for the server's camera, and
 * for the client's own sprites. Included by game/ alone.
 *
 *   client_sprites.c     the sprites that the client itself draws with, and any other that it keeps
 *   minimap_changes.c    the map's picture and its marks
 *   overlays_changes.c   what is over the actors, and what scripts hang there
 *   packets_camera.c     CAM_*, HINT_ARROW, the map's two packets, and the server's rules for the
 *                        menu
 *
 * THE LIST STANDS WHILE THE CAMERA TURNS. The interface's list has one entry each for the map, the
 * compass and the overlays. What is in them is another in every picture, so Paint writes it there;
 * nobody is told, and no list is made for it.
 */
#include "engine/static_sprites.h"
#include "scene/scene_host.h"

#include <stdbool.h>

struct GameCore;
struct RevPacket;
struct ToriRS_Location;
struct ToriRS_Task;
struct UITreeEmitBuffer;
struct UITreeEmitDesc;
struct UITreeHostRequest;

struct MapPart
{
    struct ToriRS_Task* task; /* that makes the picture, or NULL */
    SceneId picture;          /* 0: none yet */
    SceneId* icons;           /* of World::mapfuncs: banks, altars. 0: it has none */
    int icon_count;
    int icons_known; /* those before it */

    int graphics[STATIC_SPRITE_COUNT]; /* the client's own, as the cache numbers them; -1: it has it
                                          not */
    /* Locked once, for good: there are few. */
    struct KeptAsset
    {
        enum SceneKind kind;
        int cache_id;
        SceneId id;
    }* kept;
    int kept_count;
    int kept_cap;
    bool has_font_icons;

    /* In the interface's list; NULL: it shows none. Good until another list is made. */
    struct UITreeEmitDesc* map;
    struct UITreeEmitDesc* compass;
    struct UITreeEmitDesc* over;
};

/* ---- the client's own sprites ---- */

/* In startup: which they are. */
struct ToriRS_Task*
CreateTask_ClientSprites(struct GameCore* core);
/* 0: the cache has it not. */
SceneId
GameCore_ClientSprite(
    struct GameCore* core,
    enum StaticSpriteSlot slot);
/* Any sprite of the cache: locked at the first ask, and kept. -1: none, 0. */
SceneId
GameCore_LoadGraphic(
    struct GameCore* core,
    int graphic);
/* A font, the same. >= 0. */
SceneId
GameCore_LoadFont(
    struct GameCore* core,
    int font);

/* ---- the map ---- */

void
GameCore_FreeMap(struct GameCore* core); /* before Scene */
void
GameCore_ForgetMap(struct GameCore* core); /* the session has ended */
/* Another map is in use, its corner so many tiles further. */
void
GameCore_ShiftMiniMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z);
/* The trees, rocks and altars of the map in use: MiniMap_DrawThing for each. */
void
GameCore_DrawMapThings(
    struct GameCore* core,
    bool coming);
/* The player may be on another floor. */
void
GameCore_UpdateMiniMapFloor(struct GameCore* core);
/* A loc of the big map is another one now. `type` NULL: there is none. */
struct MapLoc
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
    struct MapLoc const* was,
    struct MapLoc const* now);
/* A tile of the view's map in use; less than 0: none. The scripts are told. */
void
GameCore_SetMapFlag(
    struct GameCore* core,
    int view,
    int x,
    int z);

/* What v3's tree asks for the three entries. */
int
GameCore_AnswerTreeMap(
    struct GameCore* core,
    struct UITreeHostRequest* request);
/* A new list. */
void
GameCore_BindMiniMapEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);
/* For the picture. After the world's part. */
void
GameCore_PaintMap(struct GameCore* core);

/* ---- over the world ---- */

/* The node under which scripts hang theirs, in a new tree. */
void
GameCore_OpenOverlays(struct GameCore* core);
/* The layers of scripts go where their npc or tile is on the canvas. Before the list of a
 * picture. */
void
GameCore_PlaceScriptLayers(struct GameCore* core);
void
GameCore_PaintOverlays(struct GameCore* core);

/* ---- packets ---- */

/* False: not one of them. */
bool
GameCore_HandleCameraPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

#endif
