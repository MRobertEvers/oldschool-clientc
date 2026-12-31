#ifndef V4_PLUGINSNAPSHOTS_DEFINITION_SNAPSHOTS_H
#define V4_PLUGINSNAPSHOTS_DEFINITION_SNAPSHOTS_H

/*
 * WHAT A PLUGIN READS OF THE CACHE'S TYPES: an obj, an npc, a loc, a sequence, an enum, in the
 * words of v3's contract with plugins (plugin/torirs_plugin_types.h). GameCore finds the type; all
 * types are in memory, so none is ever "not ready yet".
 *
 * A list in the answer has a capacity: `count` is how many there are, also when fewer fit.
 */
#include "plugin/torirs_plugin_api.h"
#include "plugin/torirs_plugin_types.h"

struct CfgStore;
struct ToriRS_Location;
struct ToriRS_Npctype;
struct ToriRS_Objtype;
struct World_SeqInfo;

/* With the bonuses of an item that is worn, which are params of its type. */
void
PluginSnapshots_FillItem(
    int obj,
    struct ToriRS_Objtype const* type,
    struct ToriRS_ItemInfo* out);
/* `impostor`: the npc or loc that is seen in its place now, by a varbit or varp. -1: none. */
void
PluginSnapshots_FillNpcDefinition(
    int npc,
    struct ToriRS_Npctype const* type,
    int impostor,
    struct ToriRS_NpcDef* out);
void
PluginSnapshots_FillLocDefinition(
    int loc,
    struct ToriRS_Location const* type,
    int impostor,
    struct ToriRS_LocDef* out);
/* The sequence has frames. */
void
PluginSnapshots_FillSequenceDefinition(
    int sequence,
    struct World_SeqInfo const* info,
    struct ToriRS_SeqDef* out);
/* The enum is in the store. As many entries as fit into `capacity`. */
void
PluginSnapshots_FillEnumDefinition(
    int id,
    struct CfgStore const* store,
    struct ToriRS_EnumDef* out,
    struct ToriRS_EnumEntry* entries,
    int capacity);

#endif
