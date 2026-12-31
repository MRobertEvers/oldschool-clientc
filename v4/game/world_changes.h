#ifndef V4_GAME_WORLD_CHANGES_H
#define V4_GAME_WORLD_CHANGES_H

/*
 * GameCore's work for the world. World (world/game_world.h) owns what is in it and knows no type of
 * the cache; here the types are looked up, World is told, and then whom else it concerns, there and
 * then. Included by game/ alone.
 *
 *   packets_world.c   which packet is which change, and which must wait for the map that comes
 *   world_changes.c   the changes
 *   loc_model_changes.c       how a loc looks that is no thing of its zone
 *   map_loading_task.c    the Task that brings a map: it does what MapLoading asks for
 *                         (maploading/)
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
struct PainterMap;
struct RegionBuild;
struct ScenePose;
struct ToriDraw_Position;
struct ToriRS_Location;
struct EntityModel;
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
/* Builds the root map again: its cache data has changed. */
void
GameCore_ReloadMap(struct GameCore* core);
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
/* The map is in: applies the packets that waited for it. */
void
GameCore_ApplyDeferredPackets(
    struct GameCore* core,
    int view);
/* For MapLoading_Init. */
size_t
GameCore_GetDeferredPacketSize(void);

/* ---- for the rest of game/ ---- */

/* 20 ms. After the packets. */
void
GameCore_StepWorld(struct GameCore* core);
/* The npc that `id` is now, by the varps. -1: it is not to be seen. */
int
GameCore_ResolveNpcTransform(
    struct GameCore* core,
    int id);
/* A varp has changed: locs, npcs and players that look different by it. -1: any varp. */
void
GameCore_UpdateWorldForVarp(
    struct GameCore* core,
    int varp);
/* The session has ended, or its link is lost. */
void
GameCore_ResetWorld(struct GameCore* core);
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

/* False: in low memory mode, and for a revision with [memory] world_ahead_mb=0. Then the zones of
 * the map in use are freed before those of the next one are made, one at a time. */
bool
GameCore_HasRoomForTwoMaps(struct GameCore const* core);
/* Takes `ask`, fills in rules and varps, and starts the Task that builds the map. Replaces one
 * that is being built for the same view. */
void
GameCore_RequestMap(
    struct GameCore* core,
    struct WorldAsk* ask);
/* On the main strand: the new map takes the place of the old one, for everybody whom it
 * concerns. */
void
GameCore_InstallMap(
    struct GameCore* core,
    int view,
    struct RegionBuild* made,
    struct PainterMap* drawn);
/* The root map that was requested last, installed or not. NULL: none yet. */
struct WorldAsk const*
GameCore_GetNewestMap(struct GameCore const* core);
/* On no strand. */
struct ToriRS_Task*
CreateTask_MapLoading(
    struct GameCore* core,
    int view);
/* Nothing around the player is ready yet, so the world is not drawn. */
bool
GameCore_IsWorldHidden(struct GameCore const* core);
/* If the requested map were installed now, zones around the player would be missing. */
bool
GameCore_WouldWorldBeHidden(struct GameCore const* core);
/* The zones around the player are missing for longer than the revision allows ([frame]
 * work_slice_near_ms). */
bool
GameCore_NeedsMapLoadingBox(struct GameCore const* core);
/* Each step: a log line about a map that has been loading for ten seconds. */
void
GameCore_LogSlowMaps(struct GameCore const* core);
/* Nobody wants the one that is on its way, if there is one. */
void
GameCore_CancelMapLoading(
    struct GameCore* core,
    int view);

/* Scene releases the view's zones, one at a time. */
void
GameCore_ReleaseZones(
    struct GameCore* core,
    int view);
void
GameCore_FreePainterMaps(struct GameCore* core); /* at the end: Scene frees the groups itself */

/* ---- how a loc looks ----
 * One of the map is a thing of its zone's group, but for one that plays a sequence. That one, and
 * any that was changed, is a body: it is put in the grid by its look, and posed for each picture in
 * which it is seen. */

/* The type of loc `shown`, which varps have chosen, with size and default animation of loc
 * `loc`. */
struct ToriRS_Location const*
GameCore_GetShownLocType(
    struct GameCore* core,
    int loc,
    int shown,
    struct ToriRS_Location* storage);
/* The old loc is drawn until the model of the new one is ready. */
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
struct PlayingLoc
{
    struct GameWorldTile at; /* the level is the cache's */
    int shape;
    int sequence;
    uint64_t sequence_start;
};

/* Before a new map: locs that play an animation from a packet. The caller frees the list. */
int
GameCore_ListPlayingLocs(
    struct GameCore* core,
    int view,
    struct PlayingLoc** out);

/* They go on playing on the new map. */
void
GameCore_RestorePlayingLocs(
    struct GameCore* core,
    struct PlayingLoc* played,
    int count);
/* The view has another map, or none. */
void
GameCore_ClearPendingLocs(
    struct GameCore* core,
    int view);
/* The zone's locs that play an animation get a model of their own. */
void
GameCore_ShowAnimatedLocs(
    struct GameCore* core,
    int view,
    struct RegionBuild const* made,
    int zone);
/* Before each picture: old locs whose replacement is ready. */
void
GameCore_RemoveReplacedLocs(struct GameCore* core);
/* One that is shown. `place` is counted from the world's corner. */
void
GameCore_PoseLoc(
    struct GameCore* core,
    struct EntityModel const* look,
    struct ScenePose* pose,
    struct ToriDraw_Position* place);

/* ---- players, npcs (boats: sailing_changes.h) ---- */

void
GameCore_ApplyPlayerInfo(
    struct GameCore* core,
    uint8_t const* info,
    int length);
void
GameCore_ApplyNpcInfo(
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
/* RESET_ANIMS: every actor of the active view stops its action. */
void
GameCore_ResetAnimations(struct GameCore* core);
void
GameCore_SetActorSpotanim(
    struct GameCore* core,
    bool npc,
    struct PktEntitySpotanimSpecific const* graphic);
void
GameCore_SetNpcHeadIcon(
    struct GameCore* core,
    struct PktNpcHeadiconSpecific const* icon);

/* ---- what is in a zone. Tiles are absolute, levels as the server says them ---- */

/* The zone goes back to the map as it was built, without items. */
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
/* LOC_MERGE: from `start` to `end` the loc moves with a player, and is hidden at its place. */
void
GameCore_MergeLocWithPlayer(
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
GameCore_SetItemCount(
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
GameCore_AddSpotanim(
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
