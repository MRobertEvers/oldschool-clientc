#ifndef V4_GAME_WORLD_CHANGES_H
#define V4_GAME_WORLD_CHANGES_H

/*
 * GameCore's work for the world. World (world/game_world.h) owns what is in it and knows no type of
 * the cache; here the types are looked up, World is told, and then whom else it concerns, there and
 * then. Included by game/ alone.
 *
 *   packets_world.c   which packet is which change, and which must wait for the map that comes
 *   world_changes.c   the changes
 *   loc_looks.c       how a loc looks that is no thing of its zone
 *   world_window.c    the Task that brings a map: it does what MapLoading asks for (maploading/)
 */

#include "net/rev/revpacket.h"
#include "world/game_world.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct Digest;
struct GameCore;
struct PktNpcInfo;
struct PktObjAdd;
struct DrawnMap;
struct RegionBuild;
struct ScenePose;
struct ToriDraw_Position;
struct ToriRS_Location;
struct WorldLook;
struct RevPacket;
struct ToriRS_Task;
struct TorirsControlFrame;
struct WorldEntity_ObjCustomise;

/* False: it is another part's. (UPDATE_PID and SERVER_TICK_END are others' too: what World must
 * know of them is written, and it is still false.) */
bool
GameCore_HandleWorldPacket(
    struct GameCore* core,
    struct RevPacket* packet);
/* Of the big map, as it is: the cache that it is made of has changed. */
void
GameCore_RebuildMap(struct GameCore* core);
/* CACHE_INVALIDATE (cache_changes.c). */
void
GameCore_HandleCacheChange(
    struct GameCore* core,
    struct TorirsControlFrame const* frame);
/* One of a zone's, for a map that has the zone. `age`: the cycles that it has waited for that
 * map. */
void
GameCore_ApplyZonePacket(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* packet,
    int age);
/* What was said of a map that is not there yet waits for it (maploading/). The map is in: */
void
GameCore_ApplyWaitingPackets(
    struct GameCore* core,
    int view);
/* What waits is copied as so many bytes. */
size_t
GameCore_WaitingPacketSize(void);

/* ---- for the rest of game/ ---- */

/* 20 ms. After the packets. */
void
GameCore_StepWorld(struct GameCore* core);
/* A varp has another value: some locs and npcs look different by it. -1: any of them. */
void
GameCore_UpdateWorldForVarp(
    struct GameCore* core,
    int varp);
/* The session has ended, or its link is lost. */
void
GameCore_ClearWorld(struct GameCore* core);
/* The domains of World (compare/digest.h). */
void
GameCore_DigestWorld(
    struct GameCore const* core,
    struct Digest* digest,
    FILE* dump);

/* What World has to say after a change or a step. */
void
GameCore_HandleWorldEvents(struct GameCore* core);

/* ---- the map ---- */

/* Takes `ask`, whose rules and varps are filled in here, and starts the Task that brings it. One
 * for the same view that is on its way gives way. */
void
GameCore_WantWorldWindow(
    struct GameCore* core,
    struct WorldAsk* ask);
/* What the Task has made is the map from here on. On the main strand. */
void
GameCore_InstallWorldWindow(
    struct GameCore* core,
    int view,
    struct RegionBuild* made,
    struct DrawnMap* drawn);
/* Of the big map: the one that was wanted last, installed or not. NULL: there was none yet. */
struct WorldAsk const*
GameCore_NewestMap(struct GameCore const* core);
/* On no strand. */
struct ToriRS_Task*
CreateTask_WorldWindow(
    struct GameCore* core,
    int view);
/* There is a map, and nothing of it to be seen yet: the last picture of the one before stands. */
bool
GameCore_IsWorldAwaited(struct GameCore const* core);
/* A map is wanted, and as the player stands now it would begin like that. */
bool
GameCore_WillWorldBeAwaited(struct GameCore const* core);
/* The zones round the player are not shown yet, although the time is over that the revision gives
 * them ([frame] work_slice_near_ms). Then the loading box is shown. */
bool
GameCore_IsMapLoadingBoxNeeded(struct GameCore const* core);
/* Each step: a line about a map that is wanted for ten seconds. */
void
GameCore_LogSlowMaps(struct GameCore const* core);
/* Nobody wants the one that is on its way, if there is one. */
void
GameCore_DropWorldWindow(
    struct GameCore* core,
    int view);

/* What Scene has of the view's map goes, a zone at a time. */
void
GameCore_FreeZones(
    struct GameCore* core,
    int view);
void
GameCore_FreeDrawnMaps(struct GameCore* core); /* at the end: Scene frees the groups itself */

struct GameWorldTile
{
    int view;
    int x;
    int z;
    int level;
};

/* ---- how a loc looks ----
 * One of the map is a thing of its zone's group, but for one that plays a sequence. That one, and
 * any that was changed, is a body: it is put in the grid by its look, and posed for each picture in
 * which it is seen. */

/* A loc's type as it is shown as `shown`, with the size of the loc itself, and its sequence if that
 * has none. */
struct ToriRS_Location const*
GameCore_ShownLocType(
    struct GameCore* core,
    int loc,
    int shown,
    struct ToriRS_Location* storage);
/* What stood there gives way to what stands there now, once that is here. */
void
GameCore_ReplaceLocModel(
    struct GameCore* core,
    int view,
    struct RS_LocChange const* c,
    struct PlacedLoc const* placed);
/* `at`: its place in World's pool. `type`: as it is shown; `half`: which of two (PlacedLoc);
 * `replaced`: another one stood there. */
void
GameCore_UpdateLocModel(
    struct GameCore* core,
    int view,
    int at,
    struct ToriRS_Location const* type,
    int half,
    bool replaced);
void
GameCore_AnimateLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    int shape,
    int sequence,
    int age);
/* What packets have had locs of the view's map play since another one is wanted. The server says it
 * once: so it is done again in that one. TakePlayedLocs: before that is put in; `*out` is the
 * caller's to free. PlayLocsAgain: once all stands there; frees it. */
struct PlayedLoc
{
    struct GameWorldTile at; /* the level is the cache's */
    int shape;
    int sequence;
    uint64_t since;
};
int
GameCore_TakePlayedLocs(
    struct GameCore* core,
    int view,
    struct PlayedLoc** out);
void
GameCore_PlayLocsAgain(
    struct GameCore* core,
    struct PlayedLoc* played,
    int count);
/* The view has another map, or none. */
void
GameCore_DropPendingLocs(
    struct GameCore* core,
    int view);
/* The locs of a zone that play a sequence: each has its look from now on. */
void
GameCore_ShowMovingLocs(
    struct GameCore* core,
    int view,
    struct RegionBuild const* made,
    int zone);
/* Before a picture. A loc of the map that was changed is drawn until the new one's body is
 * there. */
void
GameCore_RemoveReplacedLocs(struct GameCore* core);
/* One that is shown. `place` is counted from the world's corner. */
void
GameCore_PoseLoc(
    struct GameCore* core,
    struct WorldLook const* look,
    struct ScenePose* pose,
    struct ToriDraw_Position* place);

/* ---- players, npcs (boats: boats.h) ---- */

void
GameCore_ApplyPlayers(
    struct GameCore* core,
    uint8_t const* info,
    int length);
void
GameCore_ApplyNpcs(
    struct GameCore* core,
    struct PktNpcInfo const* info);
/* Every npc and boat of the view that packets are for. */
void
GameCore_ClearEntities(struct GameCore* core);
/* The local player where the packet says, a tile of the map that comes (an old protocol's
 * rebuild). */
void
GameCore_PlaceLocalPlayer(
    struct GameCore* core,
    int x,
    int z,
    int level);
/* Of one actor, for this player alone. */
void
GameCore_AnimatePlayer(
    struct GameCore* core,
    int pid,
    int seq,
    int delay);
void
GameCore_AnimateNpc(
    struct GameCore* core,
    int slot,
    int seq,
    int delay);
/* Nobody of the view that packets are for acts any more: they stand and walk. */
void
GameCore_StopActions(struct GameCore* core);
void
GameCore_SetActorGraphic(
    struct GameCore* core,
    bool npc,
    struct PktEntitySpotanimSpecific const* graphic);
void
GameCore_SetNpcHeadIcon(
    struct GameCore* core,
    struct PktNpcHeadiconSpecific const* icon);

/* ---- what is in a zone. Tiles are absolute, levels as the server says them ---- */

/* As its map, with no item in it. */
void
GameCore_ClearZone(
    struct GameCore* core,
    struct GameWorldZone zone);
/* `loc` -1: the one there goes. `ops`: which of its options are shown; `text`: "" for its type's
 * own. */
void
GameCore_PlaceLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    int loc,
    int shape,
    int angle,
    int ops,
    char const text[5][32]);
/* It rides with the player from `from` to `until` cycles from now, and is not in its place
 * meanwhile. */
void
GameCore_MergeLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktLocMerge const* merge,
    int age);

void
GameCore_AddItem(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktObjAdd const* item,
    int age);
void
GameCore_RemoveItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj);
void
GameCore_CountItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int old_count,
    int count);
void
GameCore_SetItemOps(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int ops);
/* NULL: as its type. */
void
GameCore_CustomiseItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int count,
    struct WorldEntity_ObjCustomise const* as);

/* `age`: the cycles that such an effect has waited for its map. It is as far on as it would be. */
void
GameCore_AddGraphic(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktMapAnim const* graphic,
    int age);
void
GameCore_AddProjectile(
    struct GameCore* core,
    struct PktProjAnimSpecific const* projectile,
    int age);
void
GameCore_AddScriptedProjectile(
    struct GameCore* core,
    struct GameWorldTile from,
    struct PktScriptedProjAdd const* projectile,
    int age);
void
GameCore_ChangeScriptedProjectile(
    struct GameCore* core,
    struct PktScriptedProjChange const* change);

#endif
