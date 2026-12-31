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
 *   plugin_exec_marked.c    ... what scripts have marked there
 *   plugin_exec_objects.c   ... what a plugin puts into the world
 *   plugin_exec_widgets.c   ... of the interface
 *   plugin_exec_menu.c      ... of the menu
 *   plugin_roles.c              where the cache says which component a part of the interface is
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
GameCore_OpenPlugins(struct GameCore* core);
void
GameCore_SaveLastPluginSettings(struct GameCore* core);
void
GameCore_ClosePlugins(struct GameCore* core);

/* No plugin is on, and so there is no host: core->plugins is NULL, and none of this costs a thing.
 * But four features of the client itself are plugins too, v3's nxt_...: what scripts mark in the
 * world, the raid's helper, the cannon's balls, a bird's nest. Whoever makes the one thing that
 * calls for one of them (a mark, that interface, a cannon that stands, a nest) says so here, before
 * it is told. */
void
GameCore_LoadBuiltInPlugins(struct GameCore* core);

/* A host with all plugins, from now on. */
void
GameCore_LoadAllPlugins(struct GameCore* core);

/* Their window beside the game, if this platform has one (pluginpage/): in each GameCore_Step
 * before the game has the hands' input. */
void
GameCore_UpdatePluginWindow(struct GameCore* core);
/* What was done in it. False: not of these. */
bool
GameCore_HandlePluginWindowCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length);
/* A picture that a plugin shows, by its number in what is drawn. False: it is not there yet. */
bool
GameCore_PluginPicture(
    struct GameCore const* core,
    int id,
    uint32_t const** argb,
    int* width,
    int* height);

/* ---- when they run ---- */

/* At the start of GameCore_Step, after the bus: what was queued since, and on_frame_start. */
void
GameCore_PluginsFrame(struct GameCore* core);
/* 20 ms. */
void
GameCore_PluginsStep(struct GameCore* core);
/* After the layout, before the list: whoever watches a component. */
void
GameCore_PluginsLayout(struct GameCore* core);

/* ---- told ---- */

/* All packets of a server tick are done. */
void
GameCore_TellPluginsTick(struct GameCore* core);
void
GameCore_TellPluginsStatChanged(
    struct GameCore* core,
    int stat);
void
GameCore_TellPluginsInventoryChanged(
    struct GameCore* core,
    int inv);
/* A line that the chat box has taken; `text` without the box's own marks. */
void
GameCore_TellPluginsChatLine(
    struct GameCore* core,
    int type,
    char const* sender,
    char const* text);
void
GameCore_TellPluginsChatMessage(
    struct GameCore* core,
    struct RevPacket const* packet);
/* The server wrote it on a component. */
void
GameCore_TellPluginsTextChanged(
    struct GameCore* core,
    char const* text);
void
GameCore_TellPluginsInterfaceChanged(
    struct GameCore* core,
    int group,
    bool open);
/* An npc stands there who was not there before. */
void
GameCore_TellPluginsNpcSpawned(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
void
GameCore_TellPluginsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc); /* it is another npc now */
void
GameCore_TellPluginsNpcRemoved(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
/* The big map is another one. */
void
GameCore_TellPluginsMapChanged(struct GameCore* core);
/* A tile of the big map in use. `old`, `loc` -1: none. */
struct PluginLoc
{
    int loc;
    int shape;
    int angle;
};
void
GameCore_TellPluginsLocChanged(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct PluginLoc old,
    struct PluginLoc now);
void
GameCore_TellPluginsLocAnimated(
    struct GameCore* core,
    struct ToriRS_LocAnimSnapshot const* anim);
void
GameCore_TellPluginsGraphicPlayed(
    struct GameCore* core,
    struct ToriRS_MapAnimEvent const* graphic);
enum PluginItemChange
{
    PLUGIN_ITEM_CAME,
    PLUGIN_ITEM_COUNTS, /* there are more of it, or less */
    PLUGIN_ITEM_GOES
};
void
GameCore_TellPluginsItemAdded(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    enum PluginItemChange change);

/* Around what takes items away without saying which: another map, a zone that is as its map
 * again. */
void
GameCore_SnapshotItemsForPlugins(struct GameCore* core);
void
GameCore_TellPluginsItemsRemoved(struct GameCore* core);

/* ---- asked, and one may say that it is his ---- */

/* The keys of this frame. */
bool
GameCore_GivePluginsKeys(struct GameCore* core);
/* A "::" line, without the "::". True: it is not sent. */
bool
GameCore_GivePluginsCommand(
    struct GameCore* core,
    char const* text);
/* The menu is built: rows come, go and change places. `hover`: only for
 * the line that says what the pointer is on. */
void
GameCore_PluginsBuildMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool hover);
/* A row was chosen. True: there is nothing more to do. */
bool
GameCore_GivePluginsMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y);

/* ---- the picture ---- */

/* Behind the client's own marks over the world. */
void
GameCore_PluginsPaintWorld(struct GameCore* core);
/* A new picture begins: what is wanted with it goes into it. */
void
GameCore_CollectPluginRequests(struct GameCore* core);
/* What they have put into the world, for the Painter; and what such a thing plays. */
struct WorldPainterView;
/* After the plugins are stopped. */
void
GameCore_FreePluginObjects(struct GameCore* core);
void
GameCore_PutPluginObjects(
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
GameCore_PluginsPaintCanvas(struct GameCore* core);
/* v3's tree asks for their entry in the interface's list; and there is a new list. What is in the
 * entry is known only when the picture is painted. */
int
GameCore_AnswerTreePlugins(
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
PluginExec_Marked(struct ToriRS_PluginEngine* table);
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

/* A script has said something of what it marks. The game itself does at each login: marks of grace,
 * if one lies there. So what calls for the plugin that draws it is a marked thing in the world. */
void
GameCore_NoteScriptHighlight(struct GameCore* core);
void
GameCore_FindHighlighted(struct GameCore* core);

/* What scripts do in v3's VM, and what is searched there. */
void
GameCore_ConnectPluginsToScripts(struct GameCore* core);
/* How high something is that stands in the world. 0: nothing is drawn of it. */
int
GameCore_PluginThingHeight(
    struct GameCore* core,
    int entity);
/* The interface knows its parts by the revision's names from now on (plugin_roles.c). Before
 * anybody asks by one: only plugins do. */
void
GameCore_NameInterfaceParts(struct GameCore* core);
/* A node, as plugins name it. Less than 0: none. */
struct ToriRS_WidgetRef
GameCore_PluginWidget(
    struct GameCore* core,
    int32_t node);
/* Nobody shows it any more. */
void
GameCore_ReleasePluginImage(
    struct GameCore* core,
    int image);

void
GameCore_PluginNpc(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc,
    struct ToriRS_NpcSnapshot* out);
void
GameCore_PluginItem(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    struct ToriRS_GroundItemSnapshot* out);

#endif
