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
#include "game/rs_loc_tasks.h"
#include "world/looks.h"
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
    int near_ground;         /* where he goes who clicks on ground that cannot be reached: v3's enum
                                ToriRS_NearestModel */
    int route_window;        /* as far a route is looked for, in tiles; 0: over all the map */
    /* What v3's World asks the revision itself. The caller's: it is read as long as World is. */
    struct ToriRS_FeatureTable const* features;
};

/* The map of a view, and what is on its way to it. */
struct GameWorldView
{
    /* kind WORLD_BUILD_NONE: there is none; nothing is wanted. */
    struct WorldAsk in_use;
    struct WorldAsk wanted;
    uint64_t wanted_since; /* a cycle: since then the map in use is not the server's any more */
    /* Locs of the map in use that varps choose. */
    struct RS_LocChange* multilocs;
    int multiloc_count;
    /* Changed locs that are to be put on the map that was just installed. */
    struct World_LocChange* standing;
    int standing_count;
};

/* LOC_MERGE: a loc is away for a time. */
struct LocMerge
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
    struct Looks looks;                        /* by EntityId */
    struct LocMerge* merges;
    int merge_count;
    int merge_cap;
    int* route; /* the last that was found (routes.h). NULL: none was looked for */
    uint64_t cycle;
    int last_id;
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
/* From now on, and for every session. */
void
GameWorld_SetRules(
    struct GameWorld* w,
    struct GameWorldRules rules);
void
GameWorld_Free(struct GameWorld* w); /* NULL is fine */
/* The session has ended: no map, nobody, no boats. */
void
GameWorld_Clear(struct GameWorld* w);
/* 20 ms. */
void
GameWorld_Step(struct GameWorld* w);
/* For a new entity. */
int
GameWorld_NewId(struct GameWorld* w);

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

/* Takes `ask`. An older wish is forgotten. */
void
GameWorld_RequestMap(
    struct GameWorld* w,
    struct WorldAsk* ask);
/* NULL: nothing is on its way. It stays where it is until another is wanted or it is installed. */
struct WorldAsk const*
GameWorld_RequestedMap(
    struct GameWorld const* w,
    int view);
/* NULL: there is none yet. */
struct WorldAsk const*
GameWorld_MapInUse(
    struct GameWorld const* w,
    int view);
bool
GameWorld_HasMap(
    struct GameWorld const* w,
    int view);
/* The map in use is an instance: what it has there is a copy of this zone, as the packet named it.
 * 0: of none. */
int32_t
GameWorld_InstanceZone(
    struct GameWorld const* w,
    int view,
    int zone_x,
    int zone_z,
    int level);
/* `made`: the wanted one, built. It is the map now, and everybody has moved; `made` has the old
 * one, for the caller to free. Takes `multilocs`. Then, in this order: every
 * GameWorld_NextStandingLoc is placed, every multiloc is chosen again, every packet that was kept
 * is applied. */
void
GameWorld_InstallMap(
    struct GameWorld* w,
    int view,
    struct World* made,
    struct RS_LocChange* multilocs,
    int multiloc_count);
bool
GameWorld_NextStandingLoc(
    struct GameWorld* w,
    int view,
    struct RS_LocChange* out);

/* Can a packet for this zone be applied now? (If none for it was kept.) */
bool
GameWorld_Contains(
    struct GameWorld const* w,
    struct GameWorldZone zone);

/* The south-west tile of the map that the server counts from. */
void
GameWorld_ServerBase(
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
/* For v3's rules of players and npcs. */
void
GameWorld_FillSceneFrame(
    struct GameWorld const* w,
    int view,
    struct RS_SceneFrame* out);

/* ---- locs: locs.c. Tiles of the map in use, the level the cache's ---- */

/* The one that stands there in the layer of `shape`, or NULL. Good until the next change. */
struct WorldEntity_Scenery const*
GameWorld_LocAt(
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
    int gone_count;
    struct
    {
        int at; /* its place in the pool */
        int entity;
        bool of_map; /* as the map was made, and so in the grid */
    } gone[LOCS_ON_A_TILE];
    int count;
    int at[2];
};
/* What there is instead of `old`, the loc that GameWorld_LocAt says: `c`, whose loc_id is -1 for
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
/* The zone is as its map again: what is to be placed for that. */
int
GameWorld_ResetZone(
    struct GameWorld* w,
    struct GameWorldZone zone,
    struct RS_LocChange out[RS_LOC_ZONE_KEYS]);
void
GameWorld_AddTimedLoc(
    struct GameWorld* w,
    int view,
    int x,
    int z,
    int level,
    int shape,
    int from,
    int until);
/* The next one whose time has come. */
bool
GameWorld_NextExpiredLoc(
    struct GameWorld* w,
    int* out_view,
    struct RS_LocChange* out,
    int* out_until);

/* ---- boats: boats.c ---- */

/* A new view, of the one that packets are for: the deck of a boat that is still to be put there
 * (Wevs_Spawn), so many tiles large. `id`: the server's. -1: that is not possible, or there are too
 * many. */
int
GameWorld_AddDeck(
    struct GameWorld* w,
    int id,
    int size_x,
    int size_z);
void
GameWorld_RemoveBoat(
    struct GameWorld* w,
    int view);
/* A deck has come, moved or gone: whoever stands in its place is on it. */
void
GameWorld_AssignActorsToDecks(struct GameWorld* w);
/* The plane that is walked on this deck. */
int
GameWorld_DeckLevel(
    struct GameWorld const* w,
    int view);
/* How the deck lies on the map that its boat floats on. */
void
GameWorld_DeckBox(
    struct GameWorld const* w,
    int view,
    struct WevDeckBox* out);
/* A place of the view's map, in fine units, becomes one of the big map: where the boat has it. */
void
GameWorld_DeckToMap(
    struct GameWorld const* w,
    int view,
    int* x,
    int* z);
/* On whose deck an actor stands who is just there on his own map; 0: on none. (World says where a
 * step was heard, and not whose it was.) */
int
GameWorld_DeckOfActor(
    struct GameWorld const* w,
    int x,
    int z);
/* How high the ground is there, on that map's own `level`: on a deck, with the height of the boat,
 * and `bobs`, as the waves have it now. */
int
GameWorld_GroundAt(
    struct GameWorld const* w,
    int view,
    int x,
    int z,
    int level,
    bool bobs);

/* ---- who the player is ---- */

/* The pid the local player is filed under. */
int
GameWorld_LocalPid(struct GameWorld const* w);
struct WorldEntity_Player*
GameWorld_LocalPlayer(struct GameWorld* w); /* NULL: not here yet */
/* The level of the big map that is his: aboard, the one on which the boat floats. */
int
GameWorld_PlayerFloor(struct GameWorld* w);

#endif
