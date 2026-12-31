#ifndef V4_WORLD_GAME_WORLD_H
#define V4_WORLD_GAME_WORLD_H

/*
 * The world as the server says it: v3's struct World, and what goes with it (which server slot is
 * which entity, the boats, the WorldWindow that is wanted). It calls nobody. What is the cache's (a
 * type's size, its options, what varps make of it) is GameCore's to look up and to hand over; so it
 * is GameCore's functions in game/packets_world.c that change things here, and that tell the
 * others.
 *
 * ENTITIES. World owns every player, npc, loc, ground item, projectile and graphic. Each gets an
 * EntityId that is never used again. It is in v3's field for it, `element_id`.
 *
 * VIEWS. View 0 is the map. Every other is a boat's deck: a small map of its own, far outside the
 * big one, that is drawn where the boat floats. Players and npcs are all in the root's World, those
 * on a deck too: view_placement.home_view says whose tiles they are counted in.
 *
 * TILES in this interface are absolute, and so names of a place, whatever map is in use. In a
 * World, and in struct RS_LocChange, they count from its south-west corner (World::_base_tile_x).
 *
 * A WORLDWINDOW THAT IS ON ITS WAY. The server is a step ahead: from its rebuild packet on it
 * speaks of the new map. No packet waits for that:
 *     players and npcs    are placed at once, where the map in use has their tile; the others are
 *                         parked with their absolute tile (v3: World_PlayerPark), and the install
 *                         places them
 *     zones               a packet for a zone that is the same piece of the world in both maps is
 *                         applied at once, and carried over. Any other GameCore keeps, in order
 * With no map at all, after a login, an empty one is made there and then for them to stand on.
 */

#include "engine/world_builder/world_ask.h"
#include "game/rs_entity_sync.h"
#include "game/rs_instance_grid.h"
#include "game/rs_loc_tasks.h"
#include "world/entity_models.h"
#include "world/wev.h"
#include "world/world.h"
#include "world/world_set.h"
#include "world/worldview.h"

#include <stdbool.h>
#include <stdint.h>

struct RS_SceneFrame;
struct ToriRS_FeatureTable;
struct ToriRS_Location;

/* What a zone packet is for: the south-west tile of its zone. */
struct GameWorldZone
{
    int view;
    int x;
    int z;
    int level; /* as the server says it: the one that is walked */
};

/* A tile. The level is the one that is walked, unless it is said otherwise. */
struct GameWorldTile
{
    int view;
    int x;
    int z;
    int level;
};

/* How this game's world behaves. Whoever owns the world says it. */
struct GameWorldRules
{
    bool still_decor_blocks; /* a floor decoration that nothing can be done with blocks, too */
    int nearest_tile_rule;   /* where he goes who clicks on ground that cannot be reached: v3's enum
                          ToriRS_NearestModel */
    int route_search_size;   /* as far a route is looked for, in tiles; 0: over all the map */
    /* What v3's World asks the revision itself. The caller's: it is read as long as World is. */
    struct ToriRS_FeatureTable const* features;
};

/* The map of a view, and what is on its way to it. */
struct GameWorldView
{
    /* kind WORLD_BUILD_NONE: there is none; nothing is wanted. */
    struct WorldAsk current_map;
    struct WorldAsk requested_map;
    uint64_t requested_cycle; /* a cycle: since then the map in use is not the server's any more */
    /* Locs of the map in use that varps choose. */
    struct RS_LocChange* multilocs;
    int multiloc_count;
    /* Changed locs that are to be put on the map that was just installed. */
    struct World_LocChange* carried_changes;
    int carried_change_count;
};

/* What waits for a model or a sequence, each list in a table that grows (pending_models.h). */
struct PendingModels
{
    struct PendingLoc* locs;
    int loc_count;
    int loc_capacity;
    struct HandItems
    {
        int pid;
        int sequence;
        bool is_held; /* it plays, and has its items in the hands */
    }* hand_items;
    int hand_item_count;
    int hand_item_capacity;
    struct PendingGraphic* graphics;
    int graphic_count;
    int graphic_capacity;
};

/* LOC_MERGE: a loc is away for a time. */
struct HiddenLoc
{
    struct GameWorldZone at; /* its own tile; the level is the cache's */
    int shape;
    uint64_t hide_at;
    uint64_t show_at;
    bool hidden;
};

struct GameWorld
{
    struct GameWorldRules rules;
    struct World* root;             /* views.views[0].world */
    struct WorldviewRegistry views; /* and the view that packets are for */
    struct Wevs boats;
    struct WorldSet set;
    struct RS_EntitySync sync;                 /* server slot -> entity */
    struct GameWorldView* view[WORLDVIEW_MAX]; /* NULL: no window was wanted for it */
    struct EntityModels entity_models;         /* by EntityId */
    struct PendingModels pending;
    struct HiddenLoc* hidden_locs;
    int hidden_loc_count;
    int hidden_loc_capacity;
    int* route; /* the last that was found (routes.h). NULL: none was looked for */
    uint64_t cycle;
    int last_entity_id;
    bool sound_events_enabled;
    bool has_npc_info_origin;
    int npc_info_origin_x;
    int npc_info_origin_z;
    /* How far GameWorld_NextEvent is. */
    int events_read;
    int graphics_left; /* -1: it is at the events */
};

struct GameWorld*
GameWorld_New(void);
/* How this game's world behaves, from now on. v3's World has further rules (World_SetFeatures). */
void
GameWorld_SetRules(
    struct GameWorld* w,
    struct GameWorldRules rules);
void
GameWorld_Free(struct GameWorld* w); /* NULL is fine */
/* The session has ended: no map, nobody, no boats. */
void
GameWorld_Reset(struct GameWorld* w);
/* Moves everything by one step of 20 ms. */
void
GameWorld_Step(struct GameWorld* w);
/* A number for a new entity; none is ever used again. */
int
GameWorld_NewEntityId(struct GameWorld* w);

/* ---- what World needs, and what it has to tell ---- */

enum GameWorldEventKind
{
    WORLD_NEEDS_SEQUENCE,    /* `id`: GameWorld_SetSequenceInfo. Until then it does not play */
    WORLD_NEEDS_GRAPHIC,     /* `id`: GameWorld_SetGraphicSequence. The same; it is asked again */
    WORLD_NPC_REMOVED,       /* `npc`: as he was */
    WORLD_SEQUENCE_SOUND_DUE /* a frame of sequence `id` has begun that has one */
};
struct GameWorldEvent
{
    enum GameWorldEventKind kind;
    int id;
    struct WorldEntity_NPC const* npc;
    int frame;
    /* Where: fine units of the view's map. */
    int view;
    int x;
    int z;
};
/* The next one, after a change or a step. All of them are read, one after another; what has gone by
 * them has no look any more. False: there is no other. */
bool
GameWorld_NextEvent(
    struct GameWorld* w,
    struct GameWorldEvent* out);
void
GameWorld_SetSequenceInfo(
    struct GameWorld* w,
    int sequence,
    struct World_SeqInfo const* info);
/* `sequence` -1: it has none. */
void
GameWorld_SetGraphicSequence(
    struct GameWorld* w,
    int graphic,
    int sequence);
/* From now on, and for every session: somebody listens. */
void
GameWorld_EnableSoundEvents(struct GameWorld* w);

/* ---- the map: window.c ---- */

/* The server has sent a new map: it is requested, and an older request is dropped. Takes `ask`. */
void
GameWorld_RequestMap(
    struct GameWorld* w,
    struct WorldAsk* ask);
/* The map that is being loaded for this view. NULL: none. Valid until it is installed or
 * replaced by another request. */
struct WorldAsk const*
GameWorld_GetRequestedMap(
    struct GameWorld const* w,
    int view);
/* The map that this view shows. NULL: none yet. */
struct WorldAsk const*
GameWorld_GetCurrentMap(
    struct GameWorld const* w,
    int view);
bool
GameWorld_HasMap(
    struct GameWorld const* w,
    int view);
/* In an instanced map: the zone of the cache that is shown in this zone, as the packet named it.
 * 0: none, or it is no instance. */
int32_t
GameWorld_FindInstanceSource(
    struct GameWorld const* w,
    int view,
    int zone_x,
    int zone_z,
    int level);
/* All of them, for v3's functions that find a tile's source and the source's copies. Without cells:
 * it is no instance, or there is no map. The cells are good until the next map. */
struct RS_InstanceGrid
GameWorld_GetInstanceGrid(
    struct GameWorld const* w,
    int view);
/* Since which cycle the map in use is not the server's any more. A map was wanted for this view. */
uint64_t
GameWorld_GetMapRequestCycle(
    struct GameWorld const* w,
    int view);
/* The locs of the map in use that varps choose, one by one. False: there are not so many. */
bool
GameWorld_GetMultiloc(
    struct GameWorld const* w,
    int view,
    int index,
    struct RS_LocChange* out);
/* Puts the requested map in, now that it was built (`made`), and moves all actors. `made` then
 * holds the old map, for the caller to free. Takes `multilocs`. After it the caller, in this
 * order: makes the changes of GameWorld_TakeCarriedLocChange, chooses every multiloc again, and
 * applies the packets that waited. */
void
GameWorld_InstallMap(
    struct GameWorld* w,
    int view,
    struct World* made,
    struct RS_LocChange* multilocs,
    int multiloc_count);

/* The next loc change of the old map that has to be made on the new one. False: no more. */
bool
GameWorld_TakeCarriedLocChange(
    struct GameWorld* w,
    int view,
    struct RS_LocChange* out);

/* Whether a packet for this zone can be applied now, or has to wait for the requested map. */
bool
GameWorld_CanApplyZonePacket(
    struct GameWorld const* w,
    struct GameWorldZone zone);

/* The south-west tile from which the server's coordinates count: that of the requested map, if
 * there is one. */
void
GameWorld_GetServerBase(
    struct GameWorld const* w,
    int view,
    int* out_x,
    int* out_z);
/* On whose deck this tile of the whole world is, and where on it; 0: on none. */
int
GameWorld_FindDeckAtTile(
    struct GameWorld const* w,
    int x,
    int z,
    int* out_x,
    int* out_z);
/* From where an NPC_INFO of this view counts: the tile that the server has named for it, or where
 * the player walks to. Tiles of the map in use. */
void
GameWorld_GetNpcInfoOrigin(
    struct GameWorld* w,
    int view,
    int* x,
    int* z,
    int* level);
/* It names one: a tile of the map that it counts from. It holds until the session ends. */
void
GameWorld_SetNpcInfoOrigin(
    struct GameWorld* w,
    int x,
    int z);
/* The coordinates in v3's form, for its code that applies player and npc packets. */
void
GameWorld_FillSceneFrame(
    struct GameWorld const* w,
    int view,
    struct RS_SceneFrame* out);

/* ---- locs: locs.c. Tiles of the map in use, the level the cache's ---- */

/* The loc on this tile in the layer of `shape`. NULL: none. Valid until the next change of a
 * loc. */
struct WorldEntity_Scenery const*
GameWorld_FindLoc(
    struct GameWorld* w,
    int view,
    int x,
    int z,
    int level,
    int shape);
enum
{
    LOCS_ON_A_TILE = 16
};

/* A wall round a corner (shape 2) and a double wall decoration (8) are two: each half has its own
 * model. */
struct PlacedLoc
{
    int removed_count;
    struct
    {
        int pool_index; /* its place in the pool */
        int entity;
        bool is_original; /* as the map was made, and so in the grid */
    } removed[LOCS_ON_A_TILE];
    int count;
    int pool_index[2];
};
/* The change is kept for the next map that has this place (GameWorld_TakeCarriedLocChange), and the
 * current one stays as it is: in low memory mode it has only the player's level. */
void
GameWorld_RecordLocChange(
    struct GameWorld* w,
    int view,
    struct RS_LocChange const* c,
    int until);
/* What there is instead of `old`, the loc that GameWorld_FindLoc says: `c`, whose loc_id is -1 for
 * nothing. `old_type`, `type`: as shown, with the size of the loc itself (RegionBuild does it so);
 * NULL: nothing is shown. `turns`: varps choose it. `until`: it is a merge's, which no other map
 * gets; -1: for good. */
void
GameWorld_PlaceLoc(
    struct GameWorld* w,
    int view,
    struct RS_LocChange const* c,
    struct ToriRS_Location const* old_type,
    struct ToriRS_Location const* type,
    bool turns,
    int until,
    struct PlacedLoc* out);
/* The zone goes back to the map as it was built: lists the locs to place for that. Returns how
 * many. */
int
GameWorld_ListZoneResets(
    struct GameWorld* w,
    struct GameWorldZone zone,
    struct RS_LocChange out[RS_LOC_ZONE_KEYS]);

/* Hides the loc on this tile from cycle `from` until cycle `until`. */
void
GameWorld_HideLoc(
    struct GameWorld* w,
    int view,
    int x,
    int z,
    int level,
    int shape,
    int from,
    int until);
/* The next loc that is to be hidden or shown again in this cycle. False: none. */
bool
GameWorld_TakeDueHiddenLoc(
    struct GameWorld* w,
    int* out_view,
    struct RS_LocChange* out,
    int* out_until);

/* ---- boats: boats.c; the boats themselves: boats.h ---- */

/* A deck was added, moved or removed: finds out again which actors stand on which deck. */
void
GameWorld_AssignActorsToDecks(struct GameWorld* w);
/* The level of this deck's map that actors walk on. */
int
GameWorld_GetDeckLevel(
    struct GameWorld const* w,
    int view);
/* Position, size and direction of the deck on the map that its boat floats on. */
void
GameWorld_GetDeckBounds(
    struct GameWorld const* w,
    int view,
    struct WevDeckBox* out);
/* Converts a position on a deck's map, in fine units, to the root map, where the boat is now. */
void
GameWorld_DeckToRootPosition(
    struct GameWorld const* w,
    int view,
    int* x,
    int* z);
/* The deck on which an actor stands whose position on the deck's own map is `x`, `z`; 0: on
 * none. For World's footstep events, which have the position and not the actor. */
int
GameWorld_FindActorDeck(
    struct GameWorld const* w,
    int x,
    int z);
/* Height of the ground at this position of the view's map, on that map's `level`. On a deck the
 * boat's height is added, and with `bobs` its movement on the waves. */
int
GameWorld_GroundHeightAt(
    struct GameWorld const* w,
    int view,
    int x,
    int z,
    int level,
    bool bobs);

/* ---- what v3 wants all of ---- */

/* v3's own functions that ask for the whole world (its menu, its picking, its rules of the server's
 * packets) are handed this, and nobody else. */
struct V3World
{
    struct World* root;
    struct WorldviewRegistry* views;
    struct Wevs* boats;
    struct RS_EntitySync* sync;
};
struct V3World
GameWorld_GetV3World(struct GameWorld* w);

/* ---- who the player is ---- */

/* UPDATE_PID. v3's World is told too: it sets the local player down, where it would let another
 * walk, near the edge of the map; its menu and the painter look for them by it. */
void
GameWorld_SetLocalPid(
    struct GameWorld* w,
    int pid);
/* The pids of the players in sight, in the server's order: not the local player. */
int const*
GameWorld_GetTrackedPlayers(
    struct GameWorld const* w,
    int* count);

/* The local player's index. */
int
GameWorld_LocalPid(struct GameWorld const* w);
/* Is this pid the local player's? Also as long as the server has not said which is. */
bool
GameWorld_MayBeLocalPid(
    struct GameWorld const* w,
    int pid);
struct WorldEntity_Player*
GameWorld_LocalPlayer(struct GameWorld* w); /* NULL: not here yet */
/* The level of the big map that is his: aboard, the one on which the boat floats. */
int
GameWorld_GetPlayerLevel(struct GameWorld* w);

#endif
