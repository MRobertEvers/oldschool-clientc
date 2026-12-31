#ifndef V4_PLUGINSNAPSHOTS_WIDGET_SNAPSHOTS_H
#define V4_PLUGINSNAPSHOTS_WIDGET_SNAPSHOTS_H

/*
 * WHAT A PLUGIN READS OF THE INTERFACE: a component ("widget", as RuneLite and v3's contract with
 * plugins call it) at this moment, in the contract's words (plugin/torirs_plugin_types.h). Nothing
 * is changed here: what a plugin changes goes through GameCore (game/plugin_exec_widgets.c).
 *
 * The answers are written into v3's request (struct PluginWidgetRequest), whose lists have a
 * capacity: `*count` is always how many there are, and with more than fit the result is
 * TORIRS_CONTRACT_BUDGET_EXCEEDED.
 */
#include "plugin/torirs_plugin_host.h"
#include "ui/uitree.h"

#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct RS_CS2TransmitHook;
struct RS_OverlayState;
struct UITreeHost;

/* How the game uses parts of the gameframe now, for a component's facets. */
struct GameframeState
{
    bool in_cutscene;
    int flashing_tab; /* of the sidebar. -1: none */
    bool shows_minimap;
    bool shows_compass;
    bool is_running;
    bool is_special_attack_armed;
};

/* What is read, and what the interface itself does not know. */
struct WidgetSource
{
    struct Interface* interface;
    struct UITreeHost* tree_host;
    int hovered_component; /* v3's id. -1: none */
    struct GameframeState gameframe;
    /* The scripts that listen for varps and inventories: v3's host has them, and not the tree. */
    struct RS_CS2TransmitHook const* var_hooks;
    int var_hook_count;
    struct RS_CS2TransmitHook const* inventory_hooks;
    int inventory_hook_count;
    /* The labels of the items on the ground are in layers that this script makes. 0: none does. */
    struct RS_OverlayState const* overlays;
    int ground_item_label_script;
};

/* A node, as plugins name it; less than 0: a reference to nothing. */
struct ToriRS_WidgetRef
PluginSnapshots_MakeWidgetRef(
    struct Interface const* ui,
    int32_t node);
/* Back again. A reference to nothing becomes a node that is gone. */
struct UITreeNodeRef
PluginSnapshots_GetNodeRef(struct ToriRS_WidgetRef ref);
/* Writes the one reference that is asked for. */
enum ToriRS_ContractResult
PluginSnapshots_WriteWidgetRef(
    struct Interface const* ui,
    int32_t node,
    struct PluginWidgetRequest* request);

/* All components by the name in the request: a region of the gameframe with each of its members in
 * the place of its number, or the labels of the items on the ground. */
enum ToriRS_ContractResult
PluginSnapshots_FindWidgets(
    struct WidgetSource const* source,
    struct PluginWidgetRequest* request);
/* The requests that only read: parent, children, bounds, state, detail, model, text, listener. In
 * the details `sprite_id` is still the interface's id of the sprite, which is Scene's: GameCore
 * puts the cache's in its place. -1: it shows none. */
enum ToriRS_ContractResult
PluginSnapshots_ReadWidget(
    struct WidgetSource const* source,
    int32_t node,
    struct PluginWidgetRequest* request);

#endif
