#ifndef SRC_NET_REV_REVPACKET_H
#define SRC_NET_REV_REVPACKET_H

/*
 * Revision-independent parsed-packet payloads. Wire opcodes differ per
 * revision but every payload layout here is shared by the builds this
 * client targets (lc245_2, lc254); RevPacket.packet_type is the canonical
 * GameProtoPktName, never a wire opcode.
 */

#include "mem/torirs_mem.h"
#include "pktnames.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* src/net/torirs_control.h */
struct TorirsControlFrame;

struct PktMapRebuild
{
    int zonex;
    int zonez;
    /* rev 239+ REBUILD_NORMAL: the world-entity view this rebuild rebuilds
     * (leading wire field; 0 = the root world). The exec resolves it through
     * the worldview registry, which asserts on an id no view holds — the deob
     * throws there too. REBUILD_REGION's codec carries no view id; the parse's
     * memset leaves 0, and an instance is a root-world scene. */
    int world_area;
    /* dat2 / osrs230 REBUILD_NORMAL carries per-map-square XTEA keys (dat1
     * maps are unencrypted, so these stay 0/NULL there). region_keys holds
     * region_count*4 ints; region_ids[i] = (mapSquareX<<8)|mapSquareZ. Both
     * heap-allocated, freed by gameproto_free. */
    int region_count;
    int* region_ids;
    int32_t* region_keys;

    /*
     * REBUILD_REGION only: the template-chunk descriptor grid, which is what
     * makes a scene instanced.
     *
     * `PKT_NAME_REBUILD_REGION` reuses this struct rather than getting its own
     * because everything above is identical between the two packets and the
     * world-load path wants one shape, not two. `zones` is NULL for
     * REBUILD_NORMAL and that is the test for "build from the cache the ordinary
     * way".
     *
     * PKT_MAP_REBUILD_ZONES ints, indexed
     * `[level * 13 * 13 + zone_x * 13 + zone_z]` with zone_x/zone_z relative to
     * the scene's south-west zone. 0 means the destination zone has no source
     * and stays void; otherwise it is the client's own packed form —
     * `rotation = v >> 1 & 0x3`, `srcZoneZ = v >> 3 & 0x7ff`,
     * `srcZoneX = v >> 14 & 0x3ff`, `srcLevel = v >> 24 & 0x3`. Heap-allocated,
     * freed by gameproto_free.
     */
    int32_t* zones;

    /*
     * LostCity 225's REBUILD_NORMAL: the squares the scene touches,
     * `map_squares[i]` = (mapSquareX << 8) | mapSquareZ, and each one's
     * terrain and loc checksums, `map_crcs[2 * i]` and `[2 * i + 1]` (0 = the
     * square has no such file). The 225 client asks for the files it lacks
     * (REBUILD_GETMAPS) and the server streams them over this connection
     * (struct PktMapData). 0 / NULL on every other revision. Heap-allocated,
     * freed by gameproto_free.
     */
    int map_square_count;
    int32_t* map_squares;
    int32_t* map_crcs;

    /*
     * osrs1's REBUILD_NORMAL also places the local player: its tile inside the
     * new scene (0..103) and the level (startRebuild -> localPlayer.teleport).
     * That build's login sends no player-info teleport, so this is the only
     * thing that puts the player anywhere. `local_valid` 0 on every other
     * revision.
     */
    int local_valid;
    int local_x;
    int local_z;
    int local_level;
};

/**
 * LostCity 225's map transfer: one chunk of a square's terrain (kind 0) or loc
 * (kind 1) file -- the file as stored, a four-byte length then headerless
 * bzip2 -- at `offset` within its `total` bytes (DATA_LAND / DATA_LOC), or the
 * end of the file (the _DONE pair: offset, total and data unset).
 * `data` is ToriMem_Net's, freed by gameproto_free.
 */
struct PktMapData
{
    int kind;
    int map_x;
    int map_z;
    int offset;
    int total;
    uint8_t* data;
    int data_length;
};

/** Descriptors in a REBUILD_REGION grid: 4 levels x 13 x 13 zones. */
#define PKT_MAP_REBUILD_ZONES (4 * 13 * 13)

// Player info packet is more of a command stream
// than a fixed format packet
struct PktNpcInfo
{
    int length;
    uint8_t* data;
    /** NPC_INFO_LARGE: extended view, 8-bit low-resolution deltas. */
    int large;
};

struct PktPlayerInfo
{
    int length;
    uint8_t* data;
};

struct PktUpdateInvFull
{
    int component_id;
    /* Container id the revision addresses separately from the bound component
     * (rev 230+ sends both: combinedId + inventoryId). -1 when the revision has
     * no such field and the component id *is* the container key. CS2 reads
     * containers by inventory id (93 backpack, 94 worn), so this wins when set. */
    int inv_id;
    int size;
    // These are 1-indexed, e.g. 841 is shortbow. Over the
    // network, it's sent as 842.
    int* obj_ids;
    int* obj_counts;
};

struct PktIfSetTab
{
    int component_id;
    int tab_id;
};

struct PktIfOpenChat
{
    int component_id; /* g2: chat interface component to show */
};

struct PktIfClose
{
    /* No payload - closes sidebar, chat, viewport */
    uint8_t _torirs_empty; /* C requires a member; keep 1-byte layout */
};

struct PktIfSetTabActive
{
    int tab_id;
};

struct PktVarpSmall
{
    int variable;
    int value; /* g1b signed byte */
};

struct PktVarpLarge
{
    int variable;
    int value; /* g4 */
};

/* VARP_LONG (rev 241): a varp's 64-bit value. */
struct PktVarpLong
{
    int variable;
    int64_t value;
};

struct PktUpdateStat
{
    int stat;   /* g1: 0-22 */
    int xp;     /* g4 */
    int level;  /* g1: effective level */
};

struct PktUpdateRunEnergy
{
    int run_energy; /* g1: 0-100 */
    /** What the wire carried: hundredths of a percent, 0-10000, on the revisions
     *  that send two bytes; run_energy * 100 on the one-byte wires. RUNENERGY
     *  (3331) answers this; RUNENERGY_VISIBLE the percent. */
    int run_energy_raw;
};

struct PktIfSetColour
{
    int component_id; /* g2 */
    int colour;       /* g2: 15-bit (r<<10|g<<5|b) */
};

struct PktIfSetHide
{
    int component_id; /* g2 */
    int hide;        /* g1: 1=hide */
};

/**
 * The server declaring which of a component's slots are interactive.
 *
 * `events` is a bitmask of what the client may send for slots `from`..`to`.
 * rev 230 has no clickable-by-default: a component the server never enabled
 * produces no menu row, which is why an interface that renders fine can still
 * swallow every click.
 */
struct PktIfSetEvents
{
    int component_id; /* p4 combined uid at rev 230 */
    int from;
    int to;
    int events;
    uint32_t events1;
    uint32_t events2;
};

struct PktIfResyncMount
{
    int target_uid;
    int interface_id;
    int type;
};

struct PktIfResyncEvent
{
    int component_id;
    int from;
    int to;
    uint32_t events1;
    uint32_t events2;
};

struct PktIfResync
{
    int root_interface_id;
    int mount_count;
    struct PktIfResyncMount* mounts;
    int event_count;
    struct PktIfResyncEvent* events;
};

struct PktIfClearInv
{
    int component_id;
};

struct PktIfSetObject
{
    int component_id; /* g2 */
    int obj_id;      /* g2 */
    int zoom;        /* g2 */
};

struct PktIfSetModel
{
    int component_id; /* g2 */
    int model_id;     /* g2 */
};

struct PktIfSetAnim
{
    int component_id; /* g2 */
    int anim_id;      /* g2 */
};

struct PktIfSetPlayerHead
{
    int component_id; /* g2 */
};

struct PktIfSetText
{
    int component_id; /* g2 */
    char* text;       /* gjstr / newline-terminated */
};

struct PktIfSetNpcHead
{
    int component_id; /* g2 */
    int npc_id;       /* g2 */
};

struct PktIfSetPosition
{
    int component_id; /* g2 */
    int x;            /* g2b */
    int z;            /* g2b */
};

struct PktIfSetScrollPos
{
    int component_id; /* g2 */
    int pos;          /* g2 */
};

struct PktIfSetRotateSpeed
{
    int component_id;
    int x_speed;
    int y_speed;
};

struct PktIfSetAngle
{
    int component_id;
    int zoom;
    int angle_x;
    int angle_y;
};

struct PktIfSetNpcHeadActive
{
    int component_id;
    int index;
};

struct PktIfSetPlayerModel
{
    int component_id;
    int index;
    int value;
};

struct PktMessageGame
{
    /**
     * The chat type -- which filter tab the line belongs to and which colour
     * and prefix the cache's chatbox script gives it. Carried by the packet at
     * every revision that has one (a p1 at 230, a smart at 239); the client
     * used to read it and throw it away, which filed every server line under
     * type 0 whatever the server said.
     */
    int type;
    /** Optional sender, present only when the packet says so. NULL otherwise
     *  -- a game message has no sender, and "" would be a sender named "". */
    char* name;
    char* text; /* gjstr / newline-terminated */
};

struct PktMessagePrivate
{
    /** The sender's display name as the wire carries it (rev 222+: a jstr,
     *  capitals and NBSPs kept; the deob shows it and ignore-tests it as
     *  sent). The base37 wires give the decoded key, lowercase. */
    char sender[32];
    int message_id;    /* g4 */
    int staff_mod;     /* g1: the crown index */
    char* text;        /* WordPack.unpack(psize-13) */
};

struct PktChatFilterSettings
{
    int chat_public_mode;  /* g1 */
    int chat_private_mode; /* g1 */
    int chat_trade_mode;   /* g1 */
};

/* Zone packets: position = base_x + (pos>>4)&7, base_z + pos&7. Base and,
 * where the revision supplies it, plane are set by UPDATE_ZONE_*. level=-1
 * means this revision's header has no plane and the executor uses the player
 * plane for its classic wire semantics. */
struct PktUpdateZonePartialFollows
{
    int base_x; /* g1: zone base for subsequent zone packets */
    int base_z; /* g1 */
    int level;  /* header plane, or -1 when absent */
};

struct PktUpdateZoneFullFollows
{
    int base_x; /* g1 */
    int base_z; /* g1 */
    int level;  /* header plane, or -1 when absent */
};

/** Longest replacement loc menu label the client keeps, matching
 *  WorldEntityFacet_Action.name. Anything longer is truncated rather than
 *  dropped: a shortened menu row is legible, a missing one is a dead click. */
#define PKT_LOC_OP_TEXT_MAX 32

struct PktLocAddChange
{
    int pos;   /* g1: x = base_x + (pos>>4)&7, z = base_z + pos&7 */
    int info;  /* g1: shape = info>>2, angle = info&3 */
    int loc_id; /* g2 */
    /*
     * The two fields LOC_ADD_CHANGE_V2 added at rev 228, and they belong to
     * this PLACEMENT rather than to the loctype.
     *
     * `op_flags` is a 5-bit mask of which right-click options are SHOWN (bit 0
     * is op1); `ops[i]` REPLACES the loctype's label for slot i when non-empty,
     * including on a slot the loctype leaves empty. The reference applies them
     * in that order — mask first as a veto, then the loctype's label, then the
     * override (deob `src_osrs239_rl1_12_33`: class69.method1514/1518/1532, read
     * by the loc menu builder in class108).
     *
     * A revision with no such fields fills `op_flags` with all five bits and
     * leaves `ops` empty, which is the same menu the loctype alone describes.
     */
    int op_flags;
    char ops[5][PKT_LOC_OP_TEXT_MAX];
};

struct PktLocDel
{
    int pos;  /* g1 */
    int info; /* g1: shape = info>>2, angle = info&3 */
};

struct PktLocAnim
{
    int pos;    /* g1 */
    int info;   /* g1 */
    int seq_id; /* g2 */
};

struct PktObjAdd
{
    int pos;   /* g1 */
    int obj_id; /* g2 */
    int count;  /* g2 */
    /*
     * The four fields OldSchool added with per-player loot ownership. All are
     * in GAME TICKS or are flags, and all are zero on a revision whose codec
     * does not carry them -- which reads as "public already, never despawns",
     * the truth for a classic obj pile.
     *
     * They are what the cache's ground-items overlay draws its two timers and
     * its ownership filter from (`_6860`, `_6861`, `_6862`, OBJ_OWNER); the
     * client used to decode them and throw them away, so every one of those
     * ops had no answer to give.
     */
    int time_until_public;   /* g2  ticks until everyone can see it */
    int time_until_despawn;  /* g2  ticks until it vanishes */
    int ownership_type;      /* g1  0/1 mine-or-public, 2 someone else's, 3 group */
    int never_becomes_public; /* g1  bool: stays private for its whole life */
};

struct PktObjDel
{
    int pos;    /* g1 */
    int obj_id; /* g2 */
};

struct PktObjReveal
{
    int pos;       /* g1 */
    int obj_id;    /* g2 */
    int count;     /* g2 */
    int receiver;  /* g2: player index, skip if != local */
    /* OBJ_ENABLED_OPS, which shares this name: the five op bits for the first
     * stack of obj_id on the tile (deob Statics.method6758). */
    int has_enabled_ops;
    int enabled_ops;
};

/* How many (index, value) pairs one customise packet is kept to. RSProt's V2
 * limit is 255; an obj carries a handful of recolours. */
#define PKT_OBJ_CUSTOMISE_MAX_PAIRS 8

/* What a customise packet replaces (deob Statics.method4117). model and tint
 * are -1 for "keep"; indices name the objtype's recolour/retexture slots. */
struct PktObjCustomiseFields
{
    int model;
    int tint;
    int recol_count;
    int recol_index[PKT_OBJ_CUSTOMISE_MAX_PAIRS];
    int recol_value[PKT_OBJ_CUSTOMISE_MAX_PAIRS];
    int retex_count;
    int retex_index[PKT_OBJ_CUSTOMISE_MAX_PAIRS];
    int retex_value[PKT_OBJ_CUSTOMISE_MAX_PAIRS];
};

struct PktObjCustomise
{
    int pos;
    int obj_id;
    int count;
    struct PktObjCustomiseFields fields;
};

struct PktObjUncustomise
{
    int pos;
    int obj_id;
    int count;
};

/* OBJ_CUSTOMISE_SPECIFIC(_V2) / OBJ_UNCUSTOMISE_SPECIFIC: absolute tile. */
struct PktObjCustomiseSpecific
{
    int x;
    int z;
    int level;
    int obj_id;
    int count;
    struct PktObjCustomiseFields fields;
};

/* SCRIPTEDPROJ_CHANGE: deob class278.field3434 -> class56.method1481. target_x
 * is -1 when the target does not change; freeze_cycles is -1 when the freeze
 * does not. */
struct PktScriptedProjChange
{
    int slot;
    int target_x;
    int target_z;
    int target_level;
    int target_offset_x;
    int target_offset_z;
    int target_height;
    int target;
    int freeze_cycles;
    int delete_on_freeze_end;
};

struct PktObjCount
{
    int pos;       /* g1 */
    int obj_id;    /* g2 */
    int old_count; /* g2 */
    int new_count; /* g2 */
};

struct PktLocMerge
{
    int pos;   /* g1 */
    int info;  /* g1 */
    int loc_id; /* g2 */
    int start;  /* g2 */
    int end;    /* g2 */
    int pid;    /* g2 */
    int east;   /* g1b */
    int south;  /* g1b */
    int west;   /* g1b */
    int north;  /* g1b */
};

struct PktMapProjAnim
{
    int pos;         /* g1 */
    int dx_offset;   /* g1b: dx = x + dx_offset */
    int dz_offset;   /* g1b: dz = z + dz_offset */
    int target;      /* g2b */
    int spotanim;    /* g2 */
    int src_height;  /* g1 */
    int dst_height;  /* g1 */
    int start_delay; /* g2 */
    int end_delay;   /* g2 */
    int peak;        /* g1 */
    int arc;         /* g1 */

    /*
     * Revision 239's MapProjAnimV2 states the destination as an ABSOLUTE
     * packed CoordGrid instead of the signed per-axis offsets above; the two
     * are the same field conceptually and nothing on the wire distinguishes
     * them. `dst_abs` says which pair is meaningful — the executor knows the
     * scene origin, and this layer does not — so a decoder that sets it leaves
     * dx_offset/dz_offset at zero and vice versa.
     */
    int dst_abs;
    int dst_abs_x;
    int dst_abs_z;
    int dst_abs_level;

    /* Revision 239's source ACTOR, in the target's encoding (>0 npc slot + 1,
     * <0 player -(slot) - 1); 0 = none, which every classic packet is. */
    int source;
};

/*
 * SCRIPTEDPROJ_ADD (rev 241 zone sub-ordinal 13): a projectile whose path is
 * three curve clientscripts run on its progress (deob class56). The source is
 * the zone tile `pos`; the target an absolute CoordGrid. Either end may name
 * an actor (MAP_PROJANIM's encoding, 0 = none) the client then prefers. The
 * heights are RAW (no x4), the four offsets fine units.
 */
struct PktScriptedProjAdd
{
    int pos;
    int source;
    int source_offset_x;
    int source_offset_z;
    int source_height;
    int target;
    int target_x; /* absolute tile */
    int target_z;
    int target_level;
    int target_offset_x;
    int target_offset_z;
    int target_height;
    int spotanim;
    int slot;
    int start_delay;
    int end_delay;
    int curve_h;
    int curve_a;
    int curve_t;
};

struct PktMapAnim
{
    int pos;    /* g1 */
    int id;     /* g2 */
    int height; /* g1 */
    int delay;  /* g2 */
};

/*
 * MAP_ANIM_SPECIFIC (osrs239 prot 90, MapAnimSpecificEncoder): one player's
 * map anim as a top-level packet. The tile is a BUILD-AREA (scene-local)
 * coordinate with no zone header; the plane is the receiver's own (deob
 * client.java: worldview.field1400).
 */
struct PktMapAnimSpecific
{
    int x;      /* scene-local tile: zone corner + xInZone */
    int z;
    int id;
    int height;
    int delay;
};

/*
 * SOUND_AREA (osrs239 zone sub-ordinal 14, standalone opcode 32).
 *
 * A sound effect at a place in the world. The rev-221+ layout splits the two
 * radii the way loc ambient sounds do: `radius` is where it becomes inaudible,
 * `inner` is where it stops being at full volume. The older single-radius form
 * (the 2004-era client packs radius and loops into one byte) is the same idea
 * with `inner` fixed at zero.
 *
 * `pos` is kept packed the way every other zone sub-packet keeps it, so the
 * zone's base coordinate is applied in one place by the executor.
 */
struct PktSoundArea
{
    int pos;    /* (dx << 4) | dz within the zone */
    int radius; /* tiles; `range` on the wire */
    int inner;  /* tiles; `drop_off_range` on the wire */
    int loops;
    int id;
    int delay; /* client ticks */
};

/* One decoded zone sub-packet from UPDATE_ZONE_PARTIAL_ENCLOSED. */
struct PktZoneSubPacket
{
    enum GameProtoPktName name;
    union
    {
        struct PktLocAddChange _loc_add_change;
        struct PktLocDel _loc_del;
        struct PktLocAnim _loc_anim;
        struct PktObjAdd _obj_add;
        struct PktObjDel _obj_del;
        struct PktObjReveal _obj_reveal;
        struct PktObjCount _obj_count;
        struct PktLocMerge _loc_merge;
        struct PktMapProjAnim _map_projanim;
        struct PktMapAnim _map_anim;
        struct PktSoundArea _sound_area;
        struct PktScriptedProjAdd _scriptedproj_add;
        struct PktScriptedProjChange _scriptedproj_change;
        struct PktObjCustomise _obj_customise;
        struct PktObjUncustomise _obj_uncustomise;
    };
};

struct PktUpdateZoneEnclosed
{
    int base_x; /* g1 */
    int base_z; /* g1 */
    int level;  /* header plane, or -1 when absent */
    int count;
    struct PktZoneSubPacket* entries; /* heap-allocated */
};

struct PktCamLookAt
{
    int local_x; /* g1 (classic) / g2 world tile (V2, absolute=1) */
    int local_z; /* g1 (classic) / g2 world tile (V2, absolute=1) */
    int height;  /* g2 */
    int rate;    /* g1 */
    int rate2;   /* g1 */
    /* V2 (rev 239) carries ABSOLUTE world tiles — "a specific coordinate in
     * the root world" — where the classic byte pair is scene-local 0..103.
     * The exec subtracts the live scene base when this is set; treating the
     * absolute pair as scene-local renders as a black viewport, not as
     * anything that looks like a camera bug. */
    int absolute;
};

struct PktCamMoveTo
{
    int local_x; /* g1 (classic) / g2 world tile (V2, absolute=1) */
    int local_z; /* g1 (classic) / g2 world tile (V2, absolute=1) */
    int height;  /* g2 */
    int rate;    /* g1 */
    int rate2;   /* g1 */
    /* See PktCamLookAt.absolute. */
    int absolute;
};

/*
 * CAM_MOVETO_CYCLES (rev 241 CAM_MOVETO_CYCLES_V3): move the camera's eye to a
 * world tile and height over `cycles` client cycles on easing curve
 * `easing`. The deob builds the interpolation from where the camera IS to the
 * target: client.java, the class243.field3064 handler -> class568.
 */
struct PktCamMoveToCycles
{
    int x;               /* absolute world tile */
    int z;
    int height;
    int cycles;
    int ignore_terrain;  /* height above sea level rather than above the ground */
    int easing;
    int height_relative; /* relative to the previous move's height */
    int absolute;        /* x/z are world tiles; 0: build-area tiles (one byte, 222-236's v1) */
};

/*
 * CAM_MOVETO_ARC: CAM_MOVETO_CYCLES along the arc of the circle through the
 * eye, `via` and the destination (deob class561, client.java's
 * class243.field3062/field3063 handlers). Tiles as PktCamMoveToCycles's.
 */
struct PktCamMoveToArc
{
    int x;
    int z;
    int via_x; /* RSProt's center_x: a point the arc passes through */
    int via_z;
    int height;
    int cycles;
    int ignore_terrain;
    int easing;
    int height_relative;
    int absolute;
};

/*
 * CAM_ROTATETO_COORDINATE (rev 241 CAM_ROTATETO_COORDINATE_V3): turn the
 * camera's pitch and yaw toward a world tile and height over `cycles` client
 * cycles on easing curve `easing` (0 cycles: at once). Deob: client.java, the
 * class243.field3046 handler -> two class563 angle interpolations.
 */
struct PktCamRotateToCoordinate
{
    int x;
    int z;
    int height;
    int cycles;
    int easing;
    int height_relative;
    int track_target;
    int absolute; /* as PktCamMoveToCycles.absolute */
};

/*
 * CAM_TARGET: what the camera follows. `type` is the wire's: 0 a player, 1 an
 * npc, 2 a world entity at every version; `index` is the target's slot, -1 for
 * none (V3 / V4 say that with 65535).
 */
struct PktCamTarget
{
    int type;
    int index;
};

struct PktCamShake
{
    int axis;      /* g1 */
    int amplitude; /* g1 */
    int frequency; /* g1 */
    int speed;     /* g1 */
};

struct PktIfOpenMain
{
    int component_id; /* g2 */
};

struct PktIfOpenSide
{
    int component_id; /* g2 */
};

struct PktIfOpenOverlay
{
    int component_id; /* g2 */
};

struct PktIfOpenMainSide
{
    int main_component_id; /* g2 */
    int side_component_id; /* g2 */
};

/* rev-230 IF_OPENTOP: open a group as the gameframe root (TS setRootInterface).
 * Wire (RSProt IfOpenTopEncoder): interfaceId as p2Alt1 (little-endian short). */
struct PktIfOpenTop
{
    int interface_id;
};

/* rev-230 IF_OPENSUB: mount a sub-interface group into a component slot of an
 * already-open root (TS openSubInterface). Wire (RSProt IfOpenSubEncoder):
 * p1 type, p2Alt2 interfaceId, p4Alt3 destinationCombinedId. target_uid is the
 * packed (destInterface<<16 | destComponent) mount slot; type 0=modal, 1=overlay,
 * 3=tab/sidemodal. */
struct PktIfOpenSub
{
    int target_uid;    /* packed parent<<16 | child of the mount slot */
    int interface_id;  /* sub-interface group to mount */
    int type;          /* 0 modal, 1 overlay, 3 tab/sidemodal */
};

/* rev-230 IF_CLOSESUB: unmount whatever is mounted at a component slot. Wire
 * (RSProt IfCloseSubEncoder): combinedId as p4 (big-endian packed). */
struct PktIfCloseSub
{
    int target_uid; /* packed parent<<16 | child of the mount slot */
};

/* rev-230 IF_MOVESUB: move a mounted sub from source slot to destination slot.
 * Wire (RSProt IfMoveSubEncoder): destinationCombinedId then sourceCombinedId,
 * each as p4Alt1. */
struct PktIfMoveSub
{
    int dest_uid;   /* packed dest parent<<16 | child */
    int source_uid; /* packed source parent<<16 | child */
};

/* Always 6 bytes on the wire: p1 type + p2 + p2 + p1. Field meaning varies:
 * type 1 = npc slot in `id`; type 2-6 = tile target (id=x, z, height=y);
 * type 10 = player slot in `id`; type 255/-1 = clear. */
struct PktHintArrow
{
    int type;   /* g1 */
    int id;     /* g2: npc/player slot, or tile x */
    int z;      /* g2: tile z (types 2-6) */
    int height; /* g1: height offset (types 2-6) */
};

struct PktUpdatePid
{
    int local_player_index; /* g2 */
    int unused;             /* g1 */
};

struct PktUpdateRunWeight
{
    int run_weight; /* g2s: weight in grams */
};

struct PktUpdateInvStopTransmit
{
    int component_id; /* g2 */
    int inv_id;       /* see PktUpdateInvFull.inv_id; -1 when absent */
};

struct PktUpdateInvPartialEntry
{
    int slot;   /* g1 or g2 (varies) */
    int obj_id; /* g2 */
    int count;  /* g1 or g4 */
};

struct PktUpdateInvPartial
{
    int component_id;
    int inv_id; /* see PktUpdateInvFull.inv_id; -1 when absent */
    int count;
    struct PktUpdateInvPartialEntry* entries; /* heap-allocated, count entries */
};

struct PktSetMultiway
{
    int multiway; /* g1: 1=in multicombat zone */
};

/* Native minimap/compass state. The six-state interpretation is centralized
 * in game/rs_minimap_state.h; raw wire state is retained for diagnostics. */
struct PktMinimapToggle
{
    int state;
};

/* CAM_UNLOCK: deob client.java, the class243.field3065 handler -- `field758 =
 * g1 == 1`. While set, the orbit camera's pitch clamp is 1..4160 instead of
 * 1024..3064 (class112.method3876/3877, in eighths of our 0..2047 pitch).
 * Every cutscene's unlock sends it false (RSProx 4336 [613]). */
struct PktCamUnlock
{
    int unlock;
};

/* CAM_SMOOTHRESET: deob client.java, the class243.field2963 handler (rev 241:
 * class259.field3230) reads none of the four bytes; the glide runs at the last
 * CAM_MOVETO's and CAM_LOOKAT's rates. Kept for the tick log and the camera
 * event ring. RSProx 4487 [1194] sends 10, 12, 6, 8. */
struct PktCamSmoothReset
{
    int move_constant_speed;
    int move_proportional_speed;
    int look_constant_speed;
    int look_proportional_speed;
};

/* CAM_ROTATEBY / CAM_ROTATETO: deob client.java class259.field3190 / 3187. By:
 * signed deltas, an axis at 0 is left alone. To: a negative angle leaves its
 * axis alone. Angles are the client's 2048 units. */
struct PktCamRotate
{
    int yaw;
    int pitch;
    int cycles;
    int easing;
};

/* CAM_LOOKAT_CYCLES: the look-at point eased to a world tile over `cycles`
 * (deob class259.field3232 -> class586). */
struct PktCamLookAtCycles
{
    int x;
    int z;
    int height;
    int cycles;
    int easing;
    int height_relative;
};

struct PktMessagePrivateEcho
{
    char recipient[32];
    char* text;
};

struct PktMessageFriendChannel
{
    char sender[32];
    int64_t channel_name; /* base37 */
    int world;
    int counter;
    int crown;
    char* text;
};

/* ANIM_SPECIFIC: a seq on the local player only (deob class259.field3150). */
struct PktAnimSpecific
{
    int id; /* -1 stops */
    int delay;
};

/* NPC_ANIM_SPECIFIC (deob class259.field3183). */
struct PktNpcAnimSpecific
{
    int index;
    int id; /* -1 stops */
    int delay;
};

/* NPC_SPOTANIM_SPECIFIC / PLAYER_SPOTANIM_SPECIFIC (deob class259.field3196 /
 * field3174, both class83.method2252). */
struct PktEntitySpotanimSpecific
{
    int index;
    int slot;
    int id; /* -1 clears the slot */
    int height;
    int delay;
};

/* LOC_ANIM_SPECIFIC: LOC_ANIM at a build-area tile (deob class259.field3139). */
struct PktLocAnimSpecific
{
    int x;
    int z;
    int info;
    int seq_id;
};

/* PROJANIM_SPECIFIC_V4: both ends are absolute (deob class259.field3164). */
struct PktProjAnimSpecific
{
    int level;
    int x;
    int z;
    int dst_level;
    int dst_x;
    int dst_z;
    int spotanim; /* 65535 is no projectile */
    int src_height;
    int dst_height;
    int start_delay;
    int end_delay;
    int peak;
    int arc;
    int target;
    int source;
};

/* HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS: the kind is the packet type. */
struct PktHideOps
{
    int hidden;
};

/* One UPDATE_IGNORELIST entry. On rev 221+ an entry is a change to the list
 * the client holds (deob class428.method9746): a leading 4 removes `name`;
 * otherwise `name` is added, or renamed onto an entry it already has. */
struct PktUpdateIgnoreListEntry
{
    /** As the wire spells it (rev 221+: a jstr, capitals and NBSPs kept);
     *  the base37 wires give the key as their client showed it. */
    char name[64];
    /** The name before a rename, "" when none. */
    char previous_name[64];
    /** The leading byte was 4: `name` is no longer ignored. */
    int removed;
    /** The leading byte's low bit (RSProt `added`): the reference also finds
     *  the entry by `previous_name` (class428.method9746 var7). */
    int match_previous;
};

struct PktUpdateIgnoreList
{
    /** 1 when the packet IS the list (the rs-family wires: the 2004 client
     *  replaces its list); 0 when each entry changes the list held. */
    int replaces;
    int count;
    struct PktUpdateIgnoreListEntry* entries; /* heap-allocated, count entries */
};

struct PktUpdateFriendListEntry
{
    /** The display name as the wire carries it (rev 221+: a jstr, capitals
     *  and NBSPs kept); the base37 wires give the decoded key as their client
     *  showed it ("bob_smith" -> "Bob Smith"). */
    char name[64];
    /** The friend's previous display name, "" when none (rev 239 only). */
    char previous_name[64];
    /** The leading byte was 1 (RSProt `added`): the reference also finds the
     *  friend by `previous_name` (Statics.method10091 var4), a rename. */
    int match_previous;
    int world; /* 0=offline, >0 world/node id */
    /** The friend's friends-chat rank (rev 239 g1; 0 on the older wires). */
    int rank;
};

/* Every entry the payload carries: the deob (Statics.method10091) reads them
 * until the packet ends, and a login's first update holds the whole list. A
 * count of 0 is legal and completes initial sync. */
struct PktUpdateFriendList
{
    int count;
    struct PktUpdateFriendListEntry* entries; /* heap-allocated, count entries */
};

struct PktSetNpcUpdateOrigin
{
    int x;
    int z;
};

/* SET_ACTIVE_WORLD: the world view + plane the following entity/zone packets
 * address. world_id is the server's world-entity id, normalised by the
 * adapter so the root is WORLDVIEW_WIRE_ROOT (-1) at every revision (237 moved
 * the wire's root from -1 to 0; before it a hull could be id 0). The exec maps
 * it to a local view slot. SERVER_TICK_END resets the exec cursor to root. */
struct PktSetActiveWorld
{
    int world_id; /* g2s: world-entity id, -1 = root */
    int level;    /* g1: plane the addressed view draws */
};

/*
 * WORLDENTITY_INFO (rev 239+): per-view sailing-boat sync. Count movement
 * entries walk the ACTIVE view's entity list in list order, then a trailer
 * of new-entity spawns runs while bytes remain. SAILING.md §5.4.
 *
 * Neither list has a protocol bound short of the frame itself (a g1 count; a
 * trailer that runs while bytes remain), and a busy world sends 25 hulls a
 * tick (RSProx 4281), so both arrays are owned heap payloads sized to the
 * frame; gameproto_free releases them.
 */

/* Wire movement ops. */
#define PKT_WEV_OP_DESPAWN 0
#define PKT_WEV_OP_FLAGS 1
#define PKT_WEV_OP_ENQUEUE 2
#define PKT_WEV_OP_SNAP 3

/**
 * Default op-enabled mask: the deob's class467 constructor seeds field5694
 * with 31 (five bits, every right-click op enabled). The updateFlags bit-0x2
 * payload replaces it; entities that never carry one keep all five.
 */
#define PKT_WEV_OP_MASK_ALL 31

struct PktWevUpdate
{
    int op; /* PKT_WEV_OP_* */
    /* Ops 2/3 only: signed deltas off the 2-bit-per-axis bitfield
     * (0 → 0, 1 → i8, 2 → i16, 3 → i32), fine units / angle units. */
    int dx;
    int dy;
    int dz;
    int dangle;
    /* Raw updateFlags byte. Both payload bits are decoded into the fields
     * below; op 0 (despawn) carries NO flags byte at all and leaves this 0.
     */
    unsigned update_flags;
    /* Bit 0x2: the 5-bit op-enabled mask (deob field5694), read with the
     * (128 - b) & 0xFF transform. Absent → PKT_WEV_OP_MASK_ALL, which the
     * exec layer must NOT apply (an absent mask leaves the entity's own). */
    int has_op_mask;
    int op_mask;
    int has_seq;
    int seq_id; /* -1 = clear (65535 on the wire) */
    int seq_delay;
};

struct PktWevSpawn
{
    int id; /* g2: world-entity id, 1..15 (0 is the root view) */
    unsigned update_flags;
    int has_op_mask;
    int op_mask;
    int has_seq;
    int seq_id;
    int seq_delay;
    int size_x_tiles; /* ((-sizeByte & 0xFF) >> 4 & 0xF) * 8 */
    int size_z_tiles; /* ((-sizeByte & 0xFF)      & 0xF) * 8 */
    int priority_group; /* g1 (b - 128) & 0xFF ownerTypeIndex (deob class276) */
    int config_id;      /* signed little-endian u16: archive-72 record */
    /* Absolute transform: the same 4-axis delta bitfield applied to
     * (0, 0, 0, 0), so x/z land in fine units (tiles<<7), y 0, angle 0. */
    int x;
    int y;
    int z;
    int angle; /* & 0x7FF */
};

struct PktWorldEntityInfo
{
    int count; /* entities that remain, in list order */
    struct PktWevUpdate* updates; /* `count` records; NULL when 0 */
    int spawn_count;
    struct PktWevSpawn* spawns; /* `spawn_count` records, each `id` the
                                 * server's world-entity id; NULL when 0 */
};

/**
 * REBUILD_WORLDENTITY: rebuild the ACTIVE view's deck map. base_x/base_z are
 * the view's SW corner in absolute root-world tiles (the off-map staging
 * rectangle — deob field1405/field1395), zone-aligned. The zone-descriptor
 * grid is bit-packed over [4 levels][view_size_x/8][view_size_z/8] —
 * dimensions the server took from the view's spawn-time size and did NOT put
 * on the wire, so the grid cannot be read until the view is known. The arm
 * keeps the whole payload (`data`, heap, freed by gameproto_free) and the
 * revision's codec that reads it (`codec`, the packet's `version`); the exec
 * layer reruns it with the view's size (PktRebuildWev_DecodeZones).
 */
struct RsprotExec;

struct PktRebuildWev
{
    int base_x;
    int base_z;
    int length; /* the whole payload */
    uint8_t* data;
    int version; /* REBUILD_WORLDENTITY_V<version>: 2, 3 or 4 */
    void (*codec)(struct RsprotExec* x, void* msg);
};

/** The grid, once the active view's size is known: the kept codec rerun over
 *  the payload (net/proto/proto_adapt.c), restrided onto the 13x13 instance
 *  array, -1 (no zone) as 0. 1 when it read whole. */
int
PktRebuildWev_DecodeZones(
    struct PktRebuildWev const* p,
    int zones_x,
    int zones_z,
    int32_t* out_zones);

/*
 * A packet carried as its bytes, for a store that decodes it with client state
 * (the friends-chat and clan packets). `data` is heap, freed by gameproto_free;
 * NULL with `length` 0 for an empty payload, which several of these use as a
 * meaning of its own ("left the channel").
 */
struct PktRawPayload
{
    int length;
    uint8_t* data;
};

/* MESSAGE_CLANCHANNEL / MESSAGE_CLANCHANNEL_SYSTEM. `text` is heap, freed by
 * gameproto_free. The system form has no sender and no crown (crown -1). */
struct PktMessageClanChannel
{
    int clan_type; /* signed: 0..3 affined, negative the listened clan */
    char sender[32];
    int world;
    int counter; /* g3 */
    int crown;   /* chat crown id, -1 on the system form */
    char* text;
};

/* UPDATE_STOCKMARKET_SLOT: one Grand Exchange offer slot, replaced whole. */
struct PktUpdateStockmarketSlot
{
    int slot;   /* 0..7 */
    int status; /* signed byte: & 7 state, & 8 sell; 0 = empty */
    int obj;
    int64_t price; /* 4 bytes before 241's version-2 slot, 8 from it */
    int count;
    int completed_count;
    int64_t completed_gold;
};

/* UPDATE_TRADINGPOST (_V1, _V2): the trading-post offer list. `offers` is
 * heap, freed by gameproto_free. V2 widened the price to 8 bytes. */
struct PktTradingPostOffer
{
    char name[32];
    char previous_name[32];
    int world;
    int64_t time_ms; /* server clock */
    int64_t price;
    int count;
};

struct PktUpdateTradingPost
{
    int present; /* 0: no list (the client's null list) */
    int64_t server_ms;
    int obj;
    int sell;
    int count;
    struct PktTradingPostOffer* offers;
};

/* SEND_PING: two values the reply returns. */
struct PktSendPing
{
    int value1;
    int value2;
};

/* UNKNOWN_STRING, SITE_SETTINGS: one string, heap, freed by gameproto_free. */
struct PktText
{
    char* text;
};

/* LOGOUT_WITHREASON: 1 kicked, 2 updating (RSProx LogoutWithReason). */
struct PktLogoutWithReason
{
    int reason;
};

/* PACKET_GROUP_START: the bytes of packets that follow and are one group. */
struct PktPacketGroupStart
{
    int length;
};

/* SET_INTERACTION_MODE / RESET_INTERACTION_MODE (deob class61 method1382 /
 * method1412): a world view's tile and entity interaction modes. world_id is
 * the wire's UNSIGNED u16 world-entity id, as read: 65534 (-2 as a short) is
 * every view (method1414, the defaults), and the root is the revision's own
 * (65535 before 237, 0 from it) -- the exec resolves both. A reset carries
 * modes -1. */
struct PktInteractionMode
{
    int world_id;
    int tile_mode;   /* class481: 0 none, 1 walk here, 2 set heading */
    int entity_mode; /* class500: 0..3 */
};

/* NPC_HEADICON_SPECIFIC: one head-icon slot of one npc, for this player
 * (deob class86.method2936). */
struct PktNpcHeadiconSpecific
{
    int npc_index; /* server slot */
    int slot;
    int group;
    int index; /* signed short: -1 none */
};

/* OBJ_ADD_SPECIFIC / OBJ_DEL_SPECIFIC / OBJ_COUNT_SPECIFIC: a ground obj for
 * this player only, at an ABSOLUTE tile rather than a zone offset. */
struct PktObjSpecific
{
    int x;
    int z;
    int level;
    int obj_id;
    int count;     /* add: the stack; count: the new quantity */
    int old_count; /* count only */
    int time_until_public;
    int time_until_despawn;
    int ownership_type;
    int never_becomes_public;
    int op_flags; /* OBJ_ENABLED_OPS_SPECIFIC */
};

/* OBJUNLOCK_UPDATE: words of the unlocked-obj bitset, each named by its delta
 * from the last (deob class561.method12548). */
struct PktObjUnlockEntry
{
    int delta;
    int64_t bits;
};

struct PktObjUnlock
{
    int count;
    struct PktObjUnlockEntry* entries; /* heap-allocated */
};

/* CAM_MODE, OCULUS_SYNC, CAM_SKYBOX, SET_HEATMAP_ENABLED. */
struct PktIntValue
{
    int value;
};

/* GROUP_VAR(_INT, _LONG): deob class630.method13783. */
struct PktGroupVarUpdate
{
    int index;
    int packed;
    int32_t int_value;
    int64_t long_value;
    char* string_value; /* heap-allocated, or NULL */
};

struct PktGroupVar
{
    int count;
    struct PktGroupVarUpdate* updates; /* heap-allocated */
};

/* UPDATE_UID192: deob Statics.method578. */
struct PktUid192
{
    uint8_t data[24];
    int crc;
};

/* ZBUF: the server's choice of depth buffering. */
struct PktZBuf
{
    int enabled;
};

/* LOGOUT_TRANSFER: the session moves to another world. `host` is heap. */
struct PktLogoutTransfer
{
    char* host;
    int world_id;
    int properties;
};

struct PktFriendListLoaded
{
    int status; /* g1: 2 = connected */
};

struct PktUpdateRebootTimer
{
    int ticks; /* g2 */
};

struct PktLastLoginInfo
{
    int last_ip;             /* g4 */
    int days_since_login;    /* g2 */
    int days_since_recovery; /* g1 */
    int unread_messages;     /* g2 */
    int member_warning;      /* g1 (trailing byte) */
};

struct PktTutFlash
{
    int tab; /* g1 */
};

struct PktTutOpen
{
    int component_id; /* g2 */
};

struct PktSynthSound
{
    int id;    /* g2 */
    int loops; /* g1 */
    int delay; /* g2 */
};

struct PktMidiSong
{
    int id; /* g2 */
    /*
     * Fade envelope, in milliseconds, from MIDI_SONG_V2.
     *
     * The wire carries four numbers in client cycles -- a delay and a speed for
     * each direction.  The reference scheduler uses all four and can overlap
     * two players.  This common packet representation currently retains the
     * two ramp lengths only: the local one-generator backend serializes a
     * handoff and cannot represent reference-style overlap.  Its explicit
     * region profile has zero delays.
     */
    int fade_out_ms;
    int fade_in_ms;
    /* 225 names its song instead (`id` is -1 then), with the checksum and the
     * length of its file on the server's web port. NET, freed with the packet;
     * NULL: it has an id. */
    char* name;
    uint32_t crc;
    int length;
};

struct PktMidiJingle
{
    int id;    /* g2 */
    int delay; /* g2 */
    /* 225 sends the jingle itself (`id` is -1 then): bzip2 without its head, of
     * `unpacked` bytes. NET, freed with the packet; NULL: it has an id. */
    uint8_t* data;
    int data_size;
    int unpacked;
};

/**
 * A song plus a pre-queued tonal variant of itself.
 *
 * `secondary_id` is not the next track -- it is the same arrangement with a
 * different mood (an upbeat versus a somber mix of one piece). MIDI_SWAP later
 * crossfades to it *without restarting*, so the phrase keeps running and only
 * the instrumentation changes. That is why the two ids arrive together: the
 * client has to have the variant's soundfont ready before the swap arrives.
 */
struct PktMidiSongWithSecondary
{
    int primary_id;
    int secondary_id;
    int fade_out_ms;
    int fade_in_ms;
};

/**
 * Crossfade to the variant pre-queued by MIDI_SONG_WITHSECONDARY.
 *
 * Carries no id: the target is whatever the last WITHSECONDARY named. With no
 * pending secondary this is a no-op, which is what the reference does too.
 */
struct PktMidiSwap
{
    int fade_out_ms;
    int fade_in_ms;
};

struct PktMidiSongStop
{
    /** Fade length in milliseconds (the wire carries client cycles). */
    int fade_out_ms;
};

/**
 * Server-driven background ambience.
 *
 * `id` is a sound-effect id played on a loop until AMBIENTSOUND_STOP. It has no
 * position: this is the bed for a region, not a thing standing somewhere, which
 * is why it does not go through the positional area-sound path.
 */
struct PktAmbientSoundStart
{
    int id;
    int fade_ms;
};

struct PktAmbientSoundStop
{
    int fade_ms;
};

/* SET_MAP_FLAG / UNSET_MAP_FLAG. Scene-local (x, z); 255,255 clears. lc254
 * sends a 0-byte UNSET which is treated as clear. */
struct PktSetMapFlag
{
    int x;
    int z;
    int clear; /* 1 = clear the flag */
    /* Revision 239's SetMapFlagV2 carries an absolute packed coord where the
     * classic packet carries two scene-local tile bytes. Set by the decoder
     * that read the absolute form; the executor subtracts the scene origin. */
    int absolute;
};

struct PktSetPlayerOp
{
    int slot;    /* g1: op slot 1-5 */
    int primary; /* g1: 1 = left-click priority op */
    char* text;  /* gjstr, heap */
};

/** RUNCLIENTSCRIPT: a clientscript id plus its arguments. `str_mask` bit i
 *  marks argument i as a string rather than the int in `intv[i]`, the same
 *  convention the CS2 hook-argument plumbing already uses; the string itself
 *  is in the packet's own arena (`pkt_runclientscript_str`).
 *
 *  28 matches `ge_pricechecker_prices` (script 785) and the compiler / mock
 *  host caps. `str_mask` is uint32_t so the hard ceiling is 32. */
#define PKT_RUNCLIENTSCRIPT_ARG_MAX 28
/*
 * A RUNCLIENTSCRIPT string argument is not a label, it is a *payload*, and the
 * caps on it have been wrong twice in the same way: the truncated payload
 * still parses, so the clientscript lays out what survived and nothing errors.
 *
 * rev 230's multi-choice dialogue takes its whole option list as one string
 * (`chatbox_multi_init` splits it on `|`). At 128 bytes Hans's 132-character
 * three-way choice rendered as a tidy two-option one. At 512 bytes per
 * argument, Sins of the Father's Arboretum note (`longscroll_setup`, script
 * 418: 839 characters, index 1621 [5780]) lost the sentence that names the
 * gallons the valves must make. Jagex sends single arguments up to ~2,900
 * characters (the longest in the RSProx archive's transcripts).
 *
 * So the strings share one arena per payload rather than a fixed slot each:
 * any one argument may use all of it, the payload stays a plain value (the
 * clientscript queue copies it by assignment), and it is smaller than the
 * 28 x 512 matrix it replaces. A payload whose strings outgrow the arena is
 * truncated, never overrun.
 */
#define PKT_RUNCLIENTSCRIPT_STRBUF 8192
/* The longest one string argument can be. */
#define PKT_RUNCLIENTSCRIPT_STR_LEN PKT_RUNCLIENTSCRIPT_STRBUF

struct PktRunClientScript
{
    int script_id;
    int argc;
    uint32_t str_mask;
    /* Bit i: argument i is the int64 in `longv[i]` (type 0xCF, rev 241's GE
     * price scripts). Never set together with the same str_mask bit. */
    uint32_t long_mask;
    int intv[PKT_RUNCLIENTSCRIPT_ARG_MAX];
    int64_t longv[PKT_RUNCLIENTSCRIPT_ARG_MAX];
    /* Argument i's string starts at `strbuf[stroff[i]]` (NUL-terminated);
     * `strbuf_used` is the arena's fill. */
    uint16_t stroff[PKT_RUNCLIENTSCRIPT_ARG_MAX];
    uint16_t strbuf_used;
    char strbuf[PKT_RUNCLIENTSCRIPT_STRBUF];
};

_Static_assert(PKT_RUNCLIENTSCRIPT_STRBUF <= 65535, "stroff is 16 bits");

/** Argument `i`'s string. `i` must be a string argument. */
static inline char const*
pkt_runclientscript_str(
    struct PktRunClientScript const* pkt,
    int i)
{
    assert(pkt);
    assert(i >= 0);
    assert(i < PKT_RUNCLIENTSCRIPT_ARG_MAX);
    assert(pkt->str_mask & (1u << i));
    return pkt->strbuf + pkt->stroff[i];
}

/**
 * Begin argument `i`'s string in the arena and return where to write it; up
 * to `*room` bytes (the NUL not counted) fit. Finish with
 * `pkt_runclientscript_str_end`.
 */
static inline char*
pkt_runclientscript_str_begin(
    struct PktRunClientScript* pkt,
    int i,
    int* room)
{
    assert(pkt);
    assert(room);
    assert(i >= 0);
    assert(i < PKT_RUNCLIENTSCRIPT_ARG_MAX);
    assert(pkt->strbuf_used < PKT_RUNCLIENTSCRIPT_STRBUF);
    pkt->stroff[i] = pkt->strbuf_used;
    pkt->str_mask |= 1u << i;
    *room = PKT_RUNCLIENTSCRIPT_STRBUF - 1 - pkt->strbuf_used;
    return pkt->strbuf + pkt->strbuf_used;
}

/** Terminate argument `i`'s string at `n` bytes and claim them. */
static inline void
pkt_runclientscript_str_end(
    struct PktRunClientScript* pkt,
    int i,
    int n)
{
    assert(pkt);
    assert(n >= 0);
    assert(pkt->stroff[i] + n < PKT_RUNCLIENTSCRIPT_STRBUF);
    pkt->strbuf[pkt->stroff[i] + n] = '\0';
    /* The last argument's NUL may sit on the arena's final byte; later
     * strings (truncated to nothing) then share it. */
    pkt->strbuf_used = (uint16_t)(pkt->stroff[i] + n + 1 < PKT_RUNCLIENTSCRIPT_STRBUF
                                      ? pkt->stroff[i] + n + 1
                                      : PKT_RUNCLIENTSCRIPT_STRBUF - 1);
}

/** Argument `i`'s string, copied from `s` (`n` bytes, truncated to fit). */
static inline void
pkt_runclientscript_set_str(
    struct PktRunClientScript* pkt,
    int i,
    char const* s,
    size_t n)
{
    int room;
    char* dst = pkt_runclientscript_str_begin(pkt, i, &room);

    assert(s);
    if( n > (size_t)room )
        n = (size_t)room;
    memcpy(dst, s, n);
    pkt_runclientscript_str_end(pkt, i, (int)n);
}

/**
 * The packet's strings as the COMPACTED list the CS2 dispatch wants, and how
 * many entries it wrote.
 *
 * Two conventions meet at this call and they are not the same one. Here, an
 * argument's string belongs to the argument's own index `i` -- the index
 * `str_mask` bit `i` names. `RS_CS2_RunScript` takes the CS2 hook path's
 * convention instead: string 0 first (struct RS_CS2Call).
 *
 * Passing argument-indexed strings bound string N of the *packet* to string
 * local N of the *clientscript*, so a payload whose only string is the last
 * argument bound string local 0 to an empty slot. It could not have shown up
 * earlier: an all-int payload has nothing to place and an all-string one is
 * already compact, and those were the only two shapes content sent.
 *
 * Inline and here, beside the struct, so the conversion is testable without
 * the app: `src/net/test/runclientscript_test.c` asserts it against the same
 * packets `osrs230_parse` produced.
 */
static inline int
pkt_runclientscript_compact_strings(
    struct PktRunClientScript const* pkt,
    char const** out,
    int out_max)
{
    int count = 0;

    for( int i = 0; i < pkt->argc && i < PKT_RUNCLIENTSCRIPT_ARG_MAX; i++ )
    {
        if( !(pkt->str_mask & (1u << i)) )
            continue;
        if( count >= out_max )
            break;
        out[count++] = pkt_runclientscript_str(pkt, i);
    }
    return count;
}

struct RevPacket
{
    enum GameProtoPktName packet_type;

    /*
     * RUNCLIENTSCRIPT alone, owned separately rather than in the union
     * below, because its 28 argument slots x a 512-byte string each come
     * to 14460 bytes and the next largest payload here is 176. In the
     * union that 14 KB was the size of EVERY packet: the framer zeroes a
     * RevPacket on the stack per arrival and net.c queues each parsed one
     * by value, so a login burst of zone updates and varp writes paid it
     * a few hundred times over for string storage none of them used.
     *
     * NULL unless a parser decoded one. Ownership follows the same rule
     * as the other heap payloads here (_npc_info.data, _map_rebuild.*):
     * it transfers with the packet, and gameproto_free releases it.
     */
    struct PktRunClientScript* _runclientscript;

    /*
     * Not a game packet: a control frame the server reached through the
     * control escape (src/net/torirs_control.h), queued here so it keeps its
     * place among the packets around it. `packet_type` is PKT_NAME_NONE when
     * this is set; no opcode and no PKT_NAME stands for it. Owned like
     * `_runclientscript`, freed by gameproto_free.
     */
    struct TorirsControlFrame* _control;

    union
    {
        struct PktMapRebuild _map_rebuild;
        struct PktMapData _map_data;
        struct PktNpcInfo _npc_info;
        struct PktPlayerInfo _player_info;
        struct PktUpdateInvFull _update_inv_full;
        struct PktIfSetTab _if_settab;
        struct PktIfOpenChat _if_openchat;
        struct PktIfClose _if_close;
        struct PktIfSetTabActive _if_settab_active;
        struct PktVarpSmall _varp_small;
        struct PktVarpLarge _varp_large;
        struct PktVarpLong _varp_long;
        struct PktUpdateStat _update_stat;
        struct PktUpdateRunEnergy _update_run_energy;
        struct PktIfSetColour _if_setcolour;
        struct PktIfSetHide _if_sethide;
        struct PktIfSetEvents _if_setevents;
        struct PktIfResync _if_resync;
        struct PktIfClearInv _if_clearinv;
        struct PktIfSetObject _if_setobject;
        struct PktIfSetModel _if_setmodel;
        struct PktIfSetAnim _if_setanim;
        struct PktIfSetPlayerHead _if_setplayerhead;
        struct PktIfSetText _if_settext;
        struct PktIfSetNpcHead _if_setnpchead;
        struct PktIfSetPosition _if_setposition;
        struct PktIfSetScrollPos _if_setscrollpos;
        struct PktIfSetRotateSpeed _if_setrotatespeed;
        struct PktIfSetAngle _if_setangle;
        struct PktIfSetNpcHeadActive _if_setnpchead_active;
        struct PktIfSetPlayerModel _if_setplayermodel;
        struct PktMessageGame _message_game;
        struct PktMessagePrivate _message_private;
        struct PktChatFilterSettings _chat_filter_settings;
        struct PktUpdateZonePartialFollows _update_zone_partial_follows;
        struct PktUpdateZoneFullFollows _update_zone_full_follows;
        struct PktUpdateZoneEnclosed _update_zone_enclosed;
        struct PktLocAddChange _loc_add_change;
        struct PktLocDel _loc_del;
        struct PktLocAnim _loc_anim;
        struct PktObjAdd _obj_add;
        struct PktObjDel _obj_del;
        struct PktObjReveal _obj_reveal;
        struct PktObjCount _obj_count;
        struct PktLocMerge _loc_merge;
        struct PktMapProjAnim _map_projanim;
        struct PktScriptedProjAdd _scriptedproj_add;
        struct PktMapAnim _map_anim;
        struct PktMapAnimSpecific _map_anim_specific;
        struct PktSoundArea _sound_area;
        struct PktCamLookAt _cam_lookat;
        struct PktCamMoveTo _cam_moveto;
        struct PktCamMoveToCycles _cam_moveto_cycles;
        struct PktCamMoveToArc _cam_moveto_arc;
        struct PktCamRotateToCoordinate _cam_rotateto_coordinate;
        struct PktCamShake _cam_shake;
        struct PktCamTarget _cam_target;
        struct PktIfOpenMain _if_openmain;
        struct PktIfOpenSide _if_openside;
        struct PktIfOpenOverlay _if_openoverlay;
        struct PktIfOpenMainSide _if_openmain_side;
        struct PktIfOpenTop _if_opentop;
        struct PktIfOpenSub _if_opensub;
        struct PktIfCloseSub _if_closesub;
        struct PktIfMoveSub _if_movesub;
        struct PktHintArrow _hint_arrow;
        struct PktUpdatePid _update_pid;
        struct PktUpdateRunWeight _update_runweight;
        struct PktUpdateInvStopTransmit _update_inv_stop_transmit;
        struct PktUpdateInvPartial _update_inv_partial;
        struct PktSetMultiway _set_multiway;
        struct PktMinimapToggle _minimap_toggle;
        struct PktCamUnlock _cam_unlock;
        struct PktCamSmoothReset _cam_smoothreset;
        struct PktCamRotate _cam_rotate;
        struct PktCamLookAtCycles _cam_lookat_cycles;
        struct PktMessagePrivateEcho _message_private_echo;
        struct PktMessageFriendChannel _message_friendchannel;
        struct PktAnimSpecific _anim_specific;
        struct PktNpcAnimSpecific _npc_anim_specific;
        struct PktEntitySpotanimSpecific _entity_spotanim_specific;
        struct PktLocAnimSpecific _loc_anim_specific;
        struct PktProjAnimSpecific _projanim_specific;
        struct PktHideOps _hide_ops;
        struct PktUpdateIgnoreList _update_ignorelist;
        struct PktUpdateFriendList _update_friendlist;
        struct PktFriendListLoaded _friendlist_loaded;
        struct PktUpdateRebootTimer _update_reboot_timer;
        struct PktLastLoginInfo _last_login_info;
        struct PktTutFlash _tut_flash;
        struct PktTutOpen _tut_open;
        struct PktSynthSound _synth_sound;
        struct PktMidiSong _midi_song;
        struct PktMidiJingle _midi_jingle;
        struct PktMidiSongStop _midi_song_stop;
        struct PktMidiSongWithSecondary _midi_song_with_secondary;
        struct PktMidiSwap _midi_swap;
        struct PktAmbientSoundStart _ambientsound_start;
        struct PktAmbientSoundStop _ambientsound_stop;
        struct PktSetMapFlag _set_map_flag;
        struct PktSetPlayerOp _set_player_op;
        struct PktSetNpcUpdateOrigin _set_npc_update_origin;
        struct PktSetActiveWorld _set_active_world;
        struct PktWorldEntityInfo _worldentity_info;
        struct PktRebuildWev _rebuild_wev;
        struct PktRawPayload _raw_payload;
        struct PktMessageClanChannel _message_clanchannel;
        struct PktUpdateStockmarketSlot _update_stockmarket_slot;
        struct PktUpdateTradingPost _update_tradingpost;
        struct PktSendPing _send_ping;
        struct PktText _text;
        struct PktLogoutWithReason _logout_withreason;
        struct PktPacketGroupStart _packet_group_start;
        struct PktInteractionMode _interaction_mode;
        struct PktNpcHeadiconSpecific _npc_headicon_specific;
        struct PktObjSpecific _obj_specific;
        struct PktScriptedProjChange _scriptedproj_change;
        struct PktObjCustomise _obj_customise;
        struct PktObjUncustomise _obj_uncustomise;
        struct PktObjCustomiseSpecific _obj_customise_specific;
        struct PktObjUnlock _objunlock_update;
        struct PktUid192 _uid192;
        struct PktIntValue _int_value;
        struct PktGroupVar _group_var;
        struct PktZBuf _zbuf;
        struct PktLogoutTransfer _logout_transfer;
    };
};

/**
 * Mint (or re-zero) the separately-owned RUNCLIENTSCRIPT payload a parser is
 * about to fill, and hand it back to fill.
 *
 * Idempotent because the three parsers are tried in order against the same
 * RevPacket and one may claim the payload before another decides the packet
 * is its own; re-zeroing is what the fill used to do to the inline member.
 */
static inline struct PktRunClientScript*
pkt_runclientscript_reset(struct RevPacket* out)
{
    assert(out);

    if( !out->_runclientscript )
    {
        out->_runclientscript = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*out->_runclientscript));
    }
    else
    {
        memset(out->_runclientscript, 0, sizeof(*out->_runclientscript));
    }
    return out->_runclientscript;
}

/** FIFO node for parsed packets awaiting exec (v0 packets list). */
struct RevPacketItem
{
    struct RevPacket packet;
    /** A member of a PACKET_GROUP whose bytes are not all in yet: not handed
     *  out until the group is (ToriRS_Network_PopPacket). */
    int held;
    struct RevPacketItem* next_nullable;
};

/** Free heap fields inside a parsed packet (safe after exec). */
void
gameproto_free(struct RevPacket* packet);

/*
 * THE PACKET KINDS (revpacket.c): one row per canonical packet name. The packet
 * pump's two questions are read off the row and nowhere else:
 *
 * LATCH -- does the packet open the visual server tick? The client opens that
 * transaction on the first such packet and holds the framebuffer until the
 * tick's SERVER_TICK_END, so a tick's interface is shown whole and a client
 * script later in the same tick reads the packet's write as part of it.
 * SERVER_TICK_END is not a universal reply fence -- immediate world feedback is
 * valid between ticks -- so a packet that cannot change the interface or what
 * a client script reads does not latch.
 *
 * FLUSH -- does the packet release the RUNCLIENTSCRIPTs held for the tick
 * fence ahead of itself? The reference runs a RUNCLIENTSCRIPT inline, in wire
 * order, so a script keeps its order against a packet that changes what is
 * MOUNTED (one sent before an IF_CLOSESUB runs while its group is still up,
 * Scrambled!'s last jigsaw piece, b72), that writes a property of ONE
 * COMPONENT (Jagex's `quest_journal_reset` before the journal rows, RSProx
 * index 4400 [2130]), or that runs component HOOKS. Inventory and varp writes
 * do not flush: that is the price checker, which the hold exists for (see
 * `pending_clientscripts` in app.h). A row that flushes also latches.
 *
 * WAIT -- documentation, and test-packet-kinds: whether the packet's task, or
 * a task it queues on the main queue, waits for something it needs before
 * the next packet (GAMEPROTO_WAIT_REQUIRED), and whether it hands work that
 * must not hold the packet pump to a task on the load queue
 * (GAMEPROTO_WAIT_PARALLEL). `waits_for` names what, in that order.
 */
enum GameProtoLatch
{
    GAMEPROTO_LATCH_NONE = 0,
    GAMEPROTO_LATCH_UI,
};

enum GameProtoFlush
{
    GAMEPROTO_FLUSH_NONE = 0,
    GAMEPROTO_FLUSH_MOUNT,
    GAMEPROTO_FLUSH_COMPONENT,
    GAMEPROTO_FLUSH_HOOKS,
};

#define GAMEPROTO_WAIT_NONE 0
#define GAMEPROTO_WAIT_REQUIRED 1
#define GAMEPROTO_WAIT_PARALLEL 2

struct GameProtoPacketKind
{
    /** 1 for every name the table states; a row left out is all zeros. */
    uint8_t stated;
    uint8_t latch; /* enum GameProtoLatch */
    uint8_t flush; /* enum GameProtoFlush */
    uint8_t wait;  /* GAMEPROTO_WAIT_* bits */
    /** What it waits for, or hands to the load queue; NULL when wait is 0. */
    char const* waits_for;
};

/** The row for `packet_type` (PKT_NAME_NONE is the control frame's). */
struct GameProtoPacketKind const*
gameproto_packet_kind(enum GameProtoPktName packet_type);

/** The row's latch is not GAMEPROTO_LATCH_NONE: the packet opens the tick. */
int
gameproto_packet_latches(enum GameProtoPktName packet_type);

/** The row flushes: the held client scripts run ahead of this packet. */
int
gameproto_packet_flushes_held_scripts(enum GameProtoPktName packet_type);

#endif
