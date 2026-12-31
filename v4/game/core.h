#ifndef V4_GAME_CORE_H
#define V4_GAME_CORE_H

/* What GameCore is made of, and what the parts of game/ tell it. Included by game/ alone; the
 * platform's side is game_core.h. */

#include "device/device.h"
#include "game/boats_part.h"
#include "game/camera_part.h"
#include "game/client_sprites.h"
#include "game/entity_info_scratch.h"
#include "game/game_config.h"
#include "game/input_part.h"
#include "game/interface_part.h"
#include "game/loading_box.h"
#include "game/login_part.h"
#include "game/minimap_changes.h"
#include "game/overlays_changes.h"
#include "game/phone_part.h"
#include "game/picture.h"
#include "game/platform_features.h"
#include "game/plugin_part.h"
#include "game/rs_chat.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_loot_store.h"
#include "game/rs_npc_update_origin.h"
#include "game/rs_player_ops.h"
#include "game/rs_player_stats.h"
#include "game/rs_rebuild_region.h"
#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "game/scripts_part.h"
#include "game/title_changes.h"
#include "game/worldmap_changes.h"
#include "inv/inv_manager.h"
#include "library/cache_library.h"
#include "minimap/minimap.h"
#include "net/rev/pktnames.h"
#include "overlays/overlays.h"
#include "perf/frame_clock.h"
#include "scene/scene.h"
#include "scheduler/frame_tier.h"
#include "scripts/scripts.h"
#include "title/title.h"
#include "ui/inv_drag.h"
#include "ui/target_select.h"
#include "ui/uitree_cross.h"
#include "ui/uitree_host.h"
#include "ui/uitree_interact.h"
#include "ui/uitree_minimenu.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"
#include "world/game_world.h"
#include "worldmap/worldmap.h"

#include <stdbool.h>
#include <stdint.h>

struct Assets;
struct Configs;
struct DrawnMap;
struct FilledHands;
struct GameWorld;
struct GameCoreScheduler;
struct GameHost;
struct Interface;
struct LocToCome;
struct PaintersBuffer;
struct PktUpdateInvPartialEntry;
struct Plugins;
struct Revision;
struct RS_Prefs;
struct RS_TitleAccounts;
struct RevPacket;
struct Scene;
struct Session;
struct Sound;
struct Strand;
struct ToriRS_CmdBus;
struct ToriRS_Task;

/* For the one line at the end of a run. */
struct RunTally
{
    uint32_t frames;
    uint32_t late; /* over after the next one was to begin */
    uint32_t turns;
    uint32_t tier_changes;
    uint32_t long_frame_steps; /* done in a frame longer than 20 ms, before its next picture */
    uint64_t longest_us;
    uint32_t steady; /* in the world, and nothing of the interface changed (scan_meter.c) */
};

struct GameCore
{
    struct GameConfig config;
    int window_width; /* the canvas is config.canvas_width (canvas.c) */
    int window_height;
    struct GameHost const* host;
    struct PlatformFeatures features; /* as the platform said last (GameCore_SetFeatures) */
    struct ToriRS_CmdBus* bus;

    struct GameCoreScheduler* scheduler;
    struct Strand* main;
    struct Strand* startup;

    /* ---- the modules ---- */
    struct Revision* revision;
    struct Configs* configs;
    struct Session* session;
    struct LoginPart login; /* login_part.h */
    struct VarPManager varps;
    struct RS_PlayerStats stats;
    struct InvManager invs;
    struct RS_Chat chat;
    int chat_filters[RS_UI_CHAT_FILTER_COUNT];
    struct RS_Social friends;
    struct LootStore loot;
    /* scripts_part.h */
    struct RS_CS2Host* cs2; /* v3's: what scripts read and write. NULL until Configs has started */
    struct Scripts scripts; /* the machine */
    struct Listeners* listeners;
    struct VarCManager varcs; /* the variables that only scripts have */
    int scripts_nested;       /* one presses the operation of another */
    bool all_piles;           /* every label of what lies on the ground is to be made anew */
    /* What another player's menu offers: SET_PLAYER_OP. */
    struct RS_PlayerOps player_ops;
    /* What a click may do in each view, and whose options are not offered at all. */
    struct RS_InteractionMode interaction_modes;
    struct
    {
        bool npc;
        bool loc;
        bool obj;
    } hidden_ops;
    /* world_part.h */
    struct GameWorld* world;
    struct ToriRS_Task*
        world_windows[WORLDVIEW_MAX]; /* by view: the Task that brings its map, or NULL */
    uint64_t windows_shelved;         /* so many so far: each has its number (background_part.h) */
    struct CacheLibraryCache cache;   /* its words for sealed tasks */
    struct Assets* loading;           /* what the library is loading. NULL until then */
    struct CacheLibrary* library;     /* NULL until Configs has started */
    struct DrawnMap* drawn[WORLDVIEW_MAX]; /* by view: what Scene has of its map (painter/) */
    struct WorldZoneFacts* zone_facts[WORLDVIEW_MAX]; /* what its zones were made of */
    /* What one packet leaves behind for reading the next. */
    struct GameWorldZone zone; /* of a header: those behind it are for it */
    struct RS_NpcUpdateOrigin npc_origin;
    struct RS_RebuildRegion rebuild; /* the centre that was asked for last */
    struct KeptPacket* kept;         /* packets for a map that is on its way, in their order */
    int kept_count;
    int kept_cap;
    struct LocToCome* locs_to_come; /* the map's own is drawn until this one's body is there */
    int locs_to_come_count;
    int locs_to_come_cap;
    struct FilledHands* hands; /* entity_looks.h */
    int hands_count;
    int hands_cap;
    struct BoatsPart boats;
    struct SceneGround loc_ground;       /* that GameCore_PoseLoc's answer points to */
    struct EntityInfoScratch info_lists; /* what a PLAYER_INFO and an NPC_INFO are read into */

    /* input_part.h */
    struct Device device;
    struct Picked picked;
    bool turning;                 /* the camera, by the mouse */
    struct UIInteraction pointer; /* over the interface; its minimenu is the one that is shown */
    struct UITargetSelect armed;  /* an item to be used, or a spell */
    struct UIInvDrag held;
    struct UICross click_mark;
    struct UIMinimenu left_click; /* what one runs: the default row of the same menu, unseen */

    struct PhonePart phone; /* phone_part.h */

    struct Title title;                /* title_changes.h */
    struct RS_TitleAccounts* accounts; /* account_part.h. NULL: a password is one */
    bool link_lost;                    /* and not taken up again yet */

    /* interface_part.h */
    struct Interface* interface; /* NULL until Configs has started */
    struct UITreeHost tree_asks;
    struct InterfaceShows shows;
    /* In its list, those that are filled anew for every picture. NULL: the list has it not. Good
     * until another list is made. */
    struct
    {
        struct UITreeEmitDesc* world_map;
        struct UITreeEmitDesc* world_map_overview;
        struct UITreeEmitDesc* minimap;
        struct UITreeEmitDesc* compass;
        struct UITreeEmitDesc* overlays; /* over the actors */
    } entries;

    /* paint_part.h */
    struct Scene* scene;           /* NULL until Configs has started */
    int movers;                    /* its group of all that moves */
    struct CameraPart camera;      /* camera_part.h */
    bool with_depth;               /* ZBUF */
    SceneId sky_wanted;            /* CAM_SKYBOX's model. Locked; 0: none */
    SceneId sky_shown;             /* the one before, until that is here */
    struct PaintersBuffer* listed; /* the CommandList's part of the world */

    struct ClientSprites client_sprites; /* client_sprites.h */
    struct MiniMap minimap;              /* minimap_changes.h */
    struct ToriRS_Task* minimap_task;    /* that gets what it misses, or NULL */
    struct Overlays overlays;            /* overlays_changes.h */
    struct WorldMap world_map;           /* worldmap_changes.h */
    struct ToriRS_Task* world_map_task;  /* that gets what it misses, or NULL */

    /* sound_part.h */
    struct Sound* sound; /* NULL: nobody hears */
    uint32_t sound_dice; /* which of a frame's sounds */
    int sound_places;    /* World's count of changes to what sounds by itself, as Sound was told */

    struct RS_Prefs* settings; /* settings_part.h. NULL: none are kept */
    struct Plugins* plugins;   /* plugin_part.h. NULL: none is on */
    int cannon_varp; /* what calls for one of the client's own. -1: this revision has none */
    int raid_group;
    /* A script marks something in the world, if it is there. Until there are plugins, which look by
     * themselves, it is looked for once a tick, and among the locs only if the second is true. */
    bool marks;
    bool marks_or_locs_changed;

    /* A step of the game is 20 ms. */
    struct FrameClockStep clock;
    uint64_t steps; /* since the start */
    /* Of the step that is being done: step.c. */
    enum GameStepPart
    {
        STEP_ENDED,
        STEP_PACKETS,
        STEP_SCRIPTS
    } step_part;
    /* From a login to the end of the step that opened the interface: some thirty of them, which
     * takes a phone half a second. So a step has a part of each frame, and the picture is
     * "Loading - please wait." alone, as in the real client. */
    bool logging_in;
    int server_ticks; /* ended, since the start */

    struct FrameTierSettings tier_settings;
    struct FrameTier tier;
    uint64_t frame_us;            /* how long this frame is to be */
    uint64_t began_us;            /* this frame */
    uint64_t long_frame_steps_us; /* what the steps since the last picture took */
    uint64_t turn_us;  /* when GameCore_Step began; 0 in a frame-locked run, which reads no clock */
    uint64_t work_us;  /* of the frame before: what is not Tasks' */
    uint64_t slice_us; /* of it, what Tasks took before the picture */
    uint64_t draw_us;  /* when it was over, and the renderer had its turn */

    bool starting;    /* the startup Task has not ended: the loading bar is its */
    int startup_rest; /* of what startup does after the configs and the interfaces, in percent */
    int loading_percent;
    char loading_words[96]; /* on the bar, or alone after a login; "": none */
    /* Set by whoever changes something that is seen; the next Paint clears it. */
    bool seen_changed;
    bool painted; /* by the last GameCore_Step */
    struct Picture picture;
    struct LoadingBox loading_box;

    struct RunTally tally;
    char const* worst_lookup; /* that has been complained of. NULL: none */
    /* By name: those that no part of the game takes yet. */
    uint32_t packets_untaken[PKT_NAME_COUNT];
};

/* Once a frame, last: scan_meter.c. */
void
GameCore_CloseScanMeter(struct GameCore* core);
/* The loading bar, 0..100, or -1: gone. */
void
GameCore_SetLoading(
    struct GameCore* core,
    int percent);
/* A picture of these words alone. "": the usual one again. */
void
GameCore_ShowTextScreen(
    struct GameCore* core,
    char const* words);
/* canvas.c. The game area of the window, in its pixels. */
void
GameCore_SetWindow(
    struct GameCore* core,
    int width,
    int height);
/* After whatever may change the canvas: the window mode, and the strip that scripts lay beside the
 * frame. */
void
GameCore_FitCanvas(struct GameCore* core);

/* Reads what a login needs, then logs in (startup.c). */
struct ToriRS_Task*
CreateTask_Startup(struct GameCore* core);
int
GameCore_StartupPercent(struct GameCore const* core);
/* Its bar as it stands now, with what the revision says of what is being loaded. */
void
GameCore_ShowStartup(struct GameCore* core);

/* ---- what can change (changes.c) ----
 * One function for each kind. It writes the module and tells whom that concerns. */

/* The server's value. (A script's own write is one that the server has not confirmed: v3's op does
 * it, and varp_written in scripts_changes.c tells.) */
void
GameCore_SetVarp(
    struct GameCore* core,
    int id,
    int value);
void
GameCore_SetVarpLong(
    struct GameCore* core,
    int id,
    int64_t value);
void
GameCore_SyncVarps(struct GameCore* core); /* back to what the server last said */
void
GameCore_ResetVarps(struct GameCore* core);
void
GameCore_SetStat(
    struct GameCore* core,
    int stat,
    int level,
    int xp);
void
GameCore_SetRunEnergy(
    struct GameCore* core,
    int percent,
    int hundredths);
void
GameCore_SetRunWeight(
    struct GameCore* core,
    int weight);
/* All of it. `count` 0: emptied. */
void
GameCore_SetInventory(
    struct GameCore* core,
    int inv,
    int const* objs,
    int const* counts,
    int count);
void
GameCore_SetInventorySlots(
    struct GameCore* core,
    int inv,
    struct PktUpdateInvPartialEntry const* slots,
    int count);
void
GameCore_EmptyInventory(
    struct GameCore* core,
    int inv);
/* These have rules of their own for each packet, and v3 has them (rs_server_state.c). */
void
GameCore_AddChat(
    struct GameCore* core,
    struct RevPacket const* packet);
void
GameCore_SetFriends(
    struct GameCore* core,
    struct RevPacket const* packet);
void
GameCore_SetAccountInfo(
    struct GameCore* core,
    struct RevPacket const* packet);
void
GameCore_SetMenuRules(
    struct GameCore* core,
    struct RevPacket const* packet);

/* ---- the server ---- */

/* What Session has to tell, there and then: what goes with a session is forgotten here. */
void
GameCore_SessionEvents(struct GameCore* core);
/* Takes what is in `packet`. For the main strand, and it ends in its first step (packet.c). */
struct ToriRS_Task*
CreateTask_Packet(
    struct GameCore* core,
    struct RevPacket* packet);
char const*
PacketName(int name);
void
GameCore_PrintPacketNames(struct GameCore const* core);
/* The families. False: not one of theirs. */
bool
GameCore_HandleDataPacket(
    struct GameCore* core,
    struct RevPacket* packet);

#endif
