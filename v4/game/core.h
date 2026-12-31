#ifndef V4_GAME_CORE_H
#define V4_GAME_CORE_H

/* What GameCore is made of, and what the parts of game/ tell it. Included by game/ alone; the
 * platform's side is game_core.h. */

#include "actors/actors.h"
#include "canvas/canvas.h"
#include "chat/chat_box.h"
#include "chat/report.h"
#include "conditions/conditions.h"
#include "device/device.h"
#include "features/features.h"
#include "game/boats.h"
#include "game/camera.h"
#include "game/chat_changes.h"
#include "game/client_sprites.h"
#include "game/entity_info_scratch.h"
#include "game/game_config.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/loading_box.h"
#include "game/login.h"
#include "game/minimap_changes.h"
#include "game/overlays_changes.h"
#include "game/phone_changes.h"
#include "game/picture.h"
#include "game/platform_features.h"
#include "game/plugin_changes.h"
#include "game/pointer_changes.h"
#include "game/rs_chat.h"
#include "game/rs_idk_design.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_ops.h"
#include "game/rs_player_stats.h"
#include "game/rs_social.h"
#include "game/rs_title_music.h"
#include "game/rs_ui_slots.h"
#include "game/sailing_changes.h"
#include "game/scripts_changes.h"
#include "game/server_maps.h"
#include "game/title_changes.h"
#include "game/worldmap_changes.h"
#include "inv/inv_manager.h"
#include "library/cache_library.h"
#include "maploading/map_loading.h"
#include "minimap/minimap.h"
#include "net/rev/pktnames.h"
#include "overlays/overlays.h"
#include "phone/phone.h"
#include "pointer/pointer.h"
#include "render/viewport_blank.h"
#include "revconfig/revconfig_profile.h"
#include "sailing/helm.h"
#include "scene/scene.h"
#include "scheduler/io_queue.h"
#include "scripts/scripts.h"
#include "task/task_trigger.h"
#include "timing/frame_timing.h"
#include "title/title.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree_host.h"
#include "ui/uitree_minimenu.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"
#include "world/game_world.h"
#include "worldmap/worldmap.h"

#include <stdbool.h>
#include <stdint.h>

struct Assets;
struct CacheReader;
struct Configs;
struct PainterMap;
struct SequenceItems;
struct GameProtoRevTable;
struct GameWorld;
struct GameCoreScheduler;
struct GameHost;
struct Interface;
struct PendingSpotanim;
struct PendingLoc;
struct PaintersBuffer;
struct SettingsPickers;
struct PktUpdateInvPartialEntry;
struct PluginPage;
struct Plugins;
struct PluginWorldObjects;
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

struct GameCore
{
    struct GameConfig config;
    int window_width; /* the canvas is config.canvas_width (canvas.c) */
    int window_height;
    struct Canvas canvas; /* and how it came to that */
    int strip_width;      /* that scripts lay beside the gameframe, as it is seen now */
    struct GameHost const* host;
    struct IoQueue* io;               /* the main loop's. NULL before the first GameCore_Step */
    uint64_t memory_used;             /* bytes, as the platform said last. 0: it is not known */
    struct PlatformFeatures features; /* as the platform said last (GameCore_SetFeatures) */
    struct ToriRS_CmdBus* bus;

    struct GameCoreScheduler* scheduler;
    struct Background* background; /* sealed tasks, and the thread for them */
    struct Strand* main_strand;
    struct Strand* startup_strand;
    struct Strand* save_strand; /* what is written of the player's: GameCore_IsEverythingSaved */

    /* ---- the modules ---- */
    struct Revision const* revision;          /* the platform's */
    struct GameProtoRevTable const* protocol; /* how its server's packets are (protocol_table.h) */
    /* The two parts of it that a plugin may change while the game runs (plugin_exec_settings.c):
     * who wants to know them asks here. */
    struct
    {
        struct ToriRS_FeatureTable features;
        struct RevConfigCameraItem camera;
    } rules;
    struct CacheReader* cache_reader;
    struct Configs* configs;
    struct Session* session;
    /* login.h */
    struct
    {
        struct ToriRS_Task* task; /* NULL: nobody is logging in */
        /* It waits for this: bytes have come, or the link is closed. */
        struct ToriRS_Trigger link_event;
        struct ToriRS_TriggerOwner server; /* who fires it */
        uint64_t paused_until;             /* a step: then the Task dials again */
        int seconds_shown;                 /* by the title. -1: it does not count them */
    } login;
    struct VarPManager varps;
    struct RS_PlayerStats stats;
    struct InvManager invs;
    struct RS_Chat chat;
    int chat_filters[RS_UI_CHAT_FILTER_COUNT];
    struct RS_Social friends;
    /* A client of 2004 writes these itself (chat_changes.h, component_buttons_2004.h). */
    struct TitleFlames* title_fire; /* title_fire.h. NULL: the title is closed, or has none */
    struct ChatBox chat_box;
    struct WordFilter* word_filter; /* old_chat_lines.h. NULL: nothing is censored */
    struct Actors* actors;
    struct AppearanceCache*
        appearance_cache;             /* world/appearance_cache.h. NULL: a newer server, or none */
    struct ServerMapList server_maps; /* of 225: which are here */
    struct Report report;
    int report_group; /* the interface of a report. 0: none was ever opened */
    struct RS_IdkDesign character_design;
    struct /* what the server's varps say to the client itself */
    {
        int music; /* 0, the loudest, to 4 */
        int sounds;
        bool bank_inserts;
        bool plain_speech;     /* no colours and no effects */
        bool one_mouse_button; /* a click opens the menu, where there is a choice */
        bool split_letters;    /* private messages stand over the world, not in the chat box */
    } client_varps;
    bool client_components_dirty; /* a name, or what else is in its rows, is another */
    struct LootStore loot;
    /* scripts_changes.h */
    struct RS_CS2Host* cs2; /* v3's: what scripts read and write. NULL until Configs has started */
    struct Scripts scripts; /* the machine */
    struct Conditions conditions; /* what an interface of 2004 has instead */
    struct Listeners* listeners;
    struct VarCManager varcs; /* the variables that only scripts have */
    int script_depth;         /* one presses the operation of another */
    bool ground_labels_dirty; /* every label of what lies on the ground is to be made anew */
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
    /* world_changes.h */
    struct GameWorld* world;
    struct ToriRS_Task*
        map_tasks[WORLDVIEW_MAX];   /* by view: the Task that brings its map, or NULL */
    struct CacheLibraryCache cache; /* its words for sealed tasks */
    struct Assets* assets_loading;  /* what the library is loading. NULL until then */
    struct CacheLibrary* library;   /* NULL until Configs has started */
    struct WorldPainter* painter;
    struct PainterMap*
        painter_maps[WORLDVIEW_MAX]; /* by view: what Scene has of its map (painter/) */
    struct WorldZoneFacts* zone_facts[WORLDVIEW_MAX]; /* what its zones were made of */
    struct MapLoading map_loading; /* maploading/: what is next for a map that is wanted */
    /* What one packet leaves behind for reading the next. */
    struct GameWorldZone zone;       /* of a header: those behind it are for it */
    struct PendingLoc* pending_locs; /* the map's own is drawn until this one's body is there */
    int pending_loc_count;
    int pending_loc_capacity;
    struct SequenceItems* sequence_items; /* entity_model_changes.h */
    int sequence_item_count;
    int sequence_item_capacity;
    struct PendingSpotanim* pending_spotanims; /* entity_model_changes.h */
    int pending_spotanim_count;
    int pending_spotanim_capacity;
    struct Boats boats;
    struct SailingHelm sailing_helm;     /* sailing_changes.h */
    struct SceneGround loc_ground;       /* that GameCore_PoseLoc's answer points to */
    struct EntityInfoScratch info_lists; /* what a PLAYER_INFO and an NPC_INFO are read into */

    /* pointer_changes.h */
    struct Device device;
    struct Pointer pointer; /* over the interface, and what it holds */

    struct Phone phone; /* phone_changes.h */

    struct ViewportBlank
        last_world_picture;            /* v3's: the last picture of a map that has gone (paint.c) */
    struct Title title;                /* title_changes.h */
    struct RS_TitleMusic title_music;  /* v3's: when its song begins and ends */
    struct RS_TitleAccounts* accounts; /* accounts.h. NULL: a password is one */
    bool connection_lost;              /* and not taken up again yet */

    /* interface_changes.h */
    struct Interface* interface; /* NULL until Configs has started */
    struct UITreeHost tree_host;
    struct ComponentPlayers component_players;
    struct ActiveNpcHeads active_npc_heads;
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

    /* paint.h */
    struct Scene* scene;                      /* NULL until Configs has started */
    int dynamic_group;                        /* its group of all that moves */
    struct GameCamera camera;                 /* camera.h */
    bool has_depth_test;                      /* ZBUF */
    SceneId requested_sky;                    /* CAM_SKYBOX's model. Locked; 0: none */
    SceneId shown_sky;                        /* the one before, until that is here */
    struct PaintersBuffer* world_paint_order; /* the CommandList's part of the world */

    struct ClientSprites client_sprites; /* client_sprites.h */
    struct MiniMap minimap;              /* minimap_changes.h */
    struct ToriRS_Task* minimap_task;    /* that gets what it misses, or NULL */
    struct Overlays overlays;            /* overlays_changes.h */
    struct WorldMap world_map;           /* worldmap_changes.h */
    struct ToriRS_Task* world_map_task;  /* that gets what it misses, or NULL */

    /* sound_changes.h */
    struct Sound* sound;         /* NULL: nobody hears */
    uint32_t sound_random_state; /* which of a frame's sounds */
    int sound_source_version;    /* World's count of changes to what sounds by itself, as Sound was
                                    told */

    struct RS_Prefs* settings;                /* settings_changes.h. NULL: none are kept */
    struct SettingsPickers* settings_pickers; /* settings_changes.h. NULL until one was open */
    SceneId chrome_sprites[TORIRS_CHROME_SKIN_SLOT_COUNT]; /* client_sprites.h. 0: not asked for */
    struct Plugins* plugins;                               /* plugin_changes.h. NULL: none is on */
    /* What they have put into the world (plugin_exec_objects.c). NULL: nothing. */
    struct PluginWorldObjects* plugin_objects;
    struct PluginPage* plugin_page; /* their window beside the game. NULL: there is none */
    int cannon_varp; /* what calls for one of the client's own. -1: this revision has none */
    int raid_group;
    /* A script marks something in the world, if it is there. Until there are plugins, which look by
     * themselves, it is looked for once a tick, and among the locs only if the second is true. */
    bool has_highlights;
    bool highlights_dirty;

    struct FrameTiming timing; /* timing/: how long a frame is, and what is due in it */
    uint64_t step_count;       /* since the start: 20 ms each */
    /* Of the frame: step.c. */
    bool runs_short_slice; /* GameCore_Step is at its Tasks, and is to be called again */
    uint64_t short_slice_end_us;
    enum TasksStopReason tasks_stopped; /* why, when they ran last */
    bool frame_is_open; /* the picture is shown, and not every Task has had its turn */
    uint64_t next_frame_us;
    /* Of the step that is being done: step.c. */
    enum GameStepPhase
    {
        STEP_ENDED,
        STEP_PACKETS,
        STEP_SCRIPTS
    } step_phase;
    /* From a login to the end of the step that opened the interface: some thirty of them, which
     * takes a phone half a second. So a step has a part of each frame, and the picture is
     * "Loading - please wait." alone, as in the real client. */
    bool logging_in;
    int server_tick_count; /* ended, since the start */

    bool starting;                   /* the startup Task has not ended: the loading bar is its */
    struct IoCacheCheck cache_check; /* startup's */
    int final_startup_percent; /* of what startup does after the configs and the interfaces, in
                                  percent */
    int loading_percent;
    char loading_text[96]; /* on the bar, or alone after a login; "": none */
    /* Set by whoever changes something that is seen; the next Paint clears it. */
    bool picture_dirty;
    bool was_painted;       /* by the last GameCore_Step */
    char page_to_open[512]; /* in the browser of this machine. "": none */
    struct Picture picture;
    struct LoadingBox loading_box;

    /* For the lines at the end: in the world, and nothing of the interface changed. */
    uint32_t steady_frames;
    char const* reported_tree_walk; /* that has been complained of. NULL: none */
    /* By name: those that no part of the game takes yet. */
    uint32_t unhandled_packets[PKT_NAME_COUNT];
};

/* Once a frame: v3's meter for walks over the whole component tree. In a build with asserts too
 * many of them end the client. */
void
GameCore_CheckScanMeter(struct GameCore* core);
/* The loading bar, 0..100, or -1: gone. */
void
GameCore_SetLoadingPercent(
    struct GameCore* core,
    int percent);
/* A screen with only this text. "": back to the game. */
void
GameCore_ShowTextScreen(
    struct GameCore* core,
    char const* words);
/* Size of the game's area of the window, in its pixels. */
void
GameCore_SetWindowSize(
    struct GameCore* core,
    int width,
    int height);
/* After whatever may change the canvas: the window mode, and the strip that scripts lay beside the
 * frame. */
void
GameCore_UpdateCanvas(struct GameCore* core);

/* Reads what a login needs, then logs in (startup.c). */
struct ToriRS_Task*
CreateTask_Startup(struct GameCore* core);
int
GameCore_GetStartupPercent(struct GameCore const* core);
/* Its bar as it stands now, with what the revision says of what is being loaded. */
void
GameCore_ShowStartupProgress(struct GameCore* core);

/* ---- what can change (changes.c) ----
 * One function for each kind. It writes the module and tells whom that concerns. */

/* What the server has said of the options of other players' menus. */
void
GameCore_ResetPlayerOps(struct GameCore* core);
/* The server's value. (A script's own write is one that the server has not confirmed: v3's op does
 * it, and varp_written in scripts_changes.c tells.) */
void
GameCore_SetVarp(
    struct GameCore* core,
    int id,
    int value);
/* By a click, before the server confirms it. */
void
GameCore_SetVarpOptimistic(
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
/* One is another: by who has changed it himself. */
void
GameCore_NotifyInventoryChanged(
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
GameCore_HandleSessionEvents(struct GameCore* core);
/* The server's tick is complete: SERVER_TICK_END, or PLAYER_INFO in revisions without it. */
void
GameCore_EndServerTick(struct GameCore* core);
/* Takes what is in `packet`. For the main strand, and it ends in its first step (packet.c). */
struct ToriRS_Task*
CreateTask_Packet(
    struct GameCore* core,
    struct RevPacket* packet);
char const*
Packet_GetName(int name);
void
GameCore_PrintUnhandledPackets(struct GameCore const* core);
/* The families. False: not one of theirs. */
bool
GameCore_HandleDataPacket(
    struct GameCore* core,
    struct RevPacket* packet);

#endif
