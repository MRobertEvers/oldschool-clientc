#ifndef V4_GAME_PLUGIN_CHANGES_H
#define V4_GAME_PLUGIN_CHANGES_H

/*
 * GameCore's work for plugins. Included by game/ alone.
 *
 *   plugin_changes.c        what plugins are told, each line by who changes it, and when they run
 *   plugin_exec.c           PluginExec: what a plugin asks or wants done. v3's table, filled from
 *                           here and from the files below
 *   plugin_exec_world.c     ... of the world: who is there, what is under the pointer
 *   plugin_exec_draw.c      ... of the picture: marks, lines, words, pictures
 *   plugin_exec_highlights.c    ... what scripts have marked there
 *   plugin_exec_objects.c   ... what a plugin puts into the world
 *   plugin_exec_widgets.c   ... of the interface
 *   plugin_exec_menu.c      ... of the menu
 *   gameframe_roles.c              where the cache says which component a part of the interface is
 *   plugin_exec_settings.c  ... the client's own settings, and what is measured of it
 *   plugin_exec_files.c     ... files, each by a Task
 *
 * An event goes GameCore -> v3's host -> the plugins that listen for it. A wish comes back through
 * the table, and calls the same GameCore function as a packet, a script or a click for it. A
 * plugin's `element_id` is the EntityId.
 *
 * core->plugins is NULL until a plugin is on (GameCore_LoadBuiltInPlugins): each function here that
 * tells looks at that first, and there is no other cost.
 */
#include "plugin/torirs_plugin_host.h"

#include <stdbool.h>
#include <stdint.h>

struct CS2VM2_Thread;
struct GameCore;
struct RevPacket;
struct RS_EntityNote;
struct UITreeEmitBuffer;
struct UITreeHostRequest;
struct UIMinimenu;
struct UIMinimenuOption;
struct World;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Scenery;

/* At the end of startup, and before anything that a plugin may read is freed. */
void
GameCore_InitPlugins(struct GameCore* core);
void
GameCore_SavePendingPluginSettings(struct GameCore* core);
void
GameCore_FreePlugins(struct GameCore* core);

/* Four features of the client itself are plugins (v3's nxt_...): highlights of scripts, the raid
 * helper, the cannon's ammunition, bird nests. Without other plugins the host is created only when
 * one of them is needed: whoever makes such a thing calls this first. */
void
GameCore_LoadBuiltInPlugins(struct GameCore* core);

/* A host with all plugins, from now on. */
void
GameCore_LoadAllPlugins(struct GameCore* core);

/* Their window beside the game, if this platform has one (pluginpage/): in each GameCore_Step
 * before the game has the hands' input. */
void
GameCore_UpdatePluginWindow(struct GameCore* core);
/* The row "Manage Plugins" of a client of 2004 (RevConfig's PLUGIN_PANEL). False: another row. */
bool
GameCore_RunManagePluginsRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
/* Input in the window beside the game. False: another command. */
bool
GameCore_HandlePluginWindowCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length);
/* Pixels of a plugin's sprite. False: not loaded yet. */
bool
GameCore_GetPluginSpritePixels(
    struct GameCore const* core,
    int id,
    uint32_t const** argb,
    int* width,
    int* height);

/* ---- when they run ---- */

/* At the start of GameCore_Step, after the bus: what was queued since, and on_frame_start. */
void
GameCore_BeginPluginsFrame(struct GameCore* core);
/* 20 ms. */
void
GameCore_StepPlugins(struct GameCore* core);
/* After the layout, before the list: whoever watches a component. */
void
GameCore_LayoutPlugins(struct GameCore* core);

/* ---- told ---- */

/* All packets of a server tick are done. */
void
GameCore_NotifyPluginsTick(struct GameCore* core);
void
GameCore_NotifyPluginsStatChanged(
    struct GameCore* core,
    int stat);
void
GameCore_NotifyPluginsInventoryChanged(
    struct GameCore* core,
    int inv);
/* A line that the chat box has taken; `text` without the box's own marks. */
void
GameCore_NotifyPluginsChatLine(
    struct GameCore* core,
    int type,
    char const* sender,
    char const* text);
void
GameCore_NotifyPluginsChatMessage(
    struct GameCore* core,
    struct RevPacket const* packet);
/* The server wrote it on a component. */
void
GameCore_NotifyPluginsTextChanged(
    struct GameCore* core,
    char const* text);
void
GameCore_NotifyPluginsInterfaceChanged(
    struct GameCore* core,
    int group,
    bool open);
/* An npc stands there who was not there before. */
void
GameCore_NotifyPluginsNpcSpawned(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
void
GameCore_NotifyPluginsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc); /* it is another npc now */
void
GameCore_NotifyPluginsNpcRemoved(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
/* The big map is another one. */
void
GameCore_NotifyPluginsMapChanged(struct GameCore* core);
/* A tile of the big map in use. `old`, `loc` -1: none. */
struct PluginLoc
{
    int loc;
    int shape;
    int angle;
};
void
GameCore_NotifyPluginsLocChanged(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct PluginLoc old,
    struct PluginLoc now);
void
GameCore_NotifyPluginsLocAnimated(
    struct GameCore* core,
    struct ToriRS_LocAnimSnapshot const* anim);
void
GameCore_NotifyPluginsSpotanimPlayed(
    struct GameCore* core,
    struct ToriRS_MapAnimEvent const* graphic);
enum PluginItemChange
{
    PLUGIN_ITEM_ADDED,
    PLUGIN_ITEM_COUNT_CHANGED, /* there are more of it, or less */
    PLUGIN_ITEM_REMOVED
};
void
GameCore_NotifyPluginsItemChanged(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    enum PluginItemChange change);

/* Before a change that removes items without naming them (another map, a zone reset): afterwards
 * GameCore_NotifyPluginsItemsRemoved compares. */
void
GameCore_SnapshotItemsForPlugins(struct GameCore* core);
void
GameCore_NotifyPluginsItemsRemoved(struct GameCore* core);

/* ---- asked, and one may say that it is his ---- */

/* The keys of this frame. */
bool
GameCore_SendKeysToPlugins(struct GameCore* core);
/* A "::" line, without the "::". True: it is not sent. */
bool
GameCore_SendCommandToPlugins(
    struct GameCore* core,
    char const* text);
/* The menu is built: rows come, go and change places. `hover`: only for
 * the line that says what the pointer is on. */
void
GameCore_LetPluginsEditMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool hover);
/* The player has chosen this option. True: a plugin has handled it. */
bool
GameCore_SendMenuOptionToPlugins(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y);

/* ---- the picture ---- */

/* Behind the client's own marks over the world. */
void
GameCore_PaintPluginsOverWorld(struct GameCore* core);
/* A new picture begins: what is wanted with it goes into it. */
void
GameCore_CollectPluginRequests(struct GameCore* core);
/* What they have put into the world, for the Painter; and what such a thing plays. */
struct WorldPainterView;
/* After the plugins are stopped. */
void
GameCore_FreePluginObjects(struct GameCore* core);

/* Adds the plugins' objects to this picture's painter view. */
void
GameCore_AddPluginObjects(
    struct GameCore* core,
    struct WorldPainterView* view);
struct ScenePose;
void
GameCore_PosePluginObject(
    struct GameCore* core,
    int entity,
    struct ScenePose* pose);
/* Over the interface, behind the menu. */
void
GameCore_PaintPluginsOverInterface(struct GameCore* core);
/* v3's tree asks for their entry in the interface's list; and there is a new list. What is in the
 * entry is known only when the picture is painted. */
int
GameCore_AnswerTreePluginsRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request);
void
GameCore_BindPluginEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);

/* ---- its own files' ---- */

void
PluginExec_World(struct ToriRS_PluginEngine* table);
void
PluginExec_Draw(struct ToriRS_PluginEngine* table);
void
PluginExec_Highlights(struct ToriRS_PluginEngine* table);
void
PluginExec_Settings(struct ToriRS_PluginEngine* table);
void
PluginExec_Objects(struct ToriRS_PluginEngine* table);
void
PluginExec_Widgets(struct ToriRS_PluginEngine* table);
void
PluginExec_Menu(struct ToriRS_PluginEngine* table);
void
PluginExec_Files(struct ToriRS_PluginEngine* table);
struct ToriRS_PluginEngine
PluginExec_Table(struct GameCore* core);

/* A script has changed what it highlights. */
void
GameCore_HandleHighlightChange(struct GameCore* core);

/* Once a server tick, while no plugin runs: if something in the world is highlighted, the plugin
 * that draws highlights is started. */
void
GameCore_LoadPluginForHighlights(struct GameCore* core);

/* What scripts do in v3's VM, and what is searched there. */
void
GameCore_ConnectPluginsToScripts(struct GameCore* core);
/* Height of the entity's model. 0: nothing is drawn for it. */
int
GameCore_GetEntityHeight(
    struct GameCore* core,
    int entity);
/* From now on components can be found by role. Only plugins need it. */
void
GameCore_InitGameframeRoles(struct GameCore* core);
/* No component shows it any more. */
void
GameCore_RemovePluginSprite(
    struct GameCore* core,
    int image);

void
GameCore_FillNpcSnapshot(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc,
    struct ToriRS_NpcSnapshot* out);
void
GameCore_FillItemSnapshot(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    struct ToriRS_GroundItemSnapshot* out);

#endif
