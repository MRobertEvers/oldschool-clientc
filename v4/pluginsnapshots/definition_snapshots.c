#include "pluginsnapshots/definition_snapshots.h"

#include "cfgstore/cfgstore.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "world/world_seq_table.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

_Static_assert(
    TORIRS_DEF_ACTIONS == TORIRS_MENU_ACTION_SLOTS,
    "a definition has every option that a type can have");

static void
copy_text(
    char* out,
    size_t size,
    char const* text)
{
    snprintf(out, size, "%s", text ? text : "");
}

static void
copy_list(
    struct ToriRS_DefList* list,
    int const* values,
    int count)
{
    list->count = values ? count : 0;
    for( int i = 0; i < list->count && i < list->capacity; i++ )
        list->values[i] = values[i];
}

/* ---- objs ---- */

enum
{
    /* The params of an item that is worn, behind the bonuses, which have their own numbers. */
    PARAM_RANGED_STRENGTH = 12,
    PARAM_ATTACK_RATE = 14,
    PARAM_RANGED_STRENGTH_OF_AMMO = 189
};

/* False: it has none. */
static bool
fill_bonuses(
    struct ToriRS_Objtype const* type,
    struct ToriRS_ItemInfo* out)
{
    bool found = false;

    for( int i = 0; i < type->param_count; i++ )
    {
        struct ToriRS_Param const* const param = &type->params[i];

        if( param->string_value )
            continue;
        if( param->key >= 0 && param->key < TORIRS_EQUIPMENT_BONUS_COUNT )
            out->bonus[param->key] = param->int_value;
        else if( param->key == PARAM_ATTACK_RATE )
            out->attack_rate = param->int_value;
        else if(
            param->key == PARAM_RANGED_STRENGTH || param->key == PARAM_RANGED_STRENGTH_OF_AMMO )
            out->ranged_strength += param->int_value;
        else
            continue;
        found = true;
    }
    return found;
}

void
PluginSnapshots_FillItem(
    int obj,
    struct ToriRS_Objtype const* type,
    struct ToriRS_ItemInfo* out)
{
    assert(type);
    assert(out);
    *out = (struct ToriRS_ItemInfo){
        .obj_id = obj,
        .cost = type->cost,
        .stackable = type->stackable != 0,
        .cert_link = type->cert_template >= 0 ? type->cert_link : -1,
        .wearpos = type->wearpos,
        .wearpos2 = type->wearpos2,
        .wearpos3 = type->wearpos3,
        .attack_rate = -1,
    };
    copy_text(out->name, sizeof(out->name), type->name);
    out->has_bonuses = fill_bonuses(type, out);
}

/* ---- npcs and locs ---- */

void
PluginSnapshots_FillNpcDefinition(
    int npc,
    struct ToriRS_Npctype const* type,
    int impostor,
    struct ToriRS_NpcDef* out)
{
    assert(type);
    assert(out);
    out->id = npc;
    copy_text(out->name, sizeof(out->name), type->name);
    for( int i = 0; i < TORIRS_DEF_ACTIONS; i++ )
        copy_text(out->actions[i], sizeof(out->actions[i]), type->actions[i]);
    out->size = type->size;
    out->combat_level = type->combat_level;
    out->transform_varbit = type->transform_varbit;
    out->transform_varp = type->transform_varp;
    out->impostor = impostor;
    copy_list(&out->transforms, type->transforms, type->transform_count);
    copy_list(&out->models, type->models, type->models_count);
    copy_list(&out->recolor_from, type->recolors_from, type->recolor_count);
    copy_list(&out->recolor_to, type->recolors_to, type->recolor_count);
}

void
PluginSnapshots_FillLocDefinition(
    int loc,
    struct ToriRS_Location const* type,
    int impostor,
    struct ToriRS_LocDef* out)
{
    assert(type);
    assert(out);
    out->id = loc;
    copy_text(out->name, sizeof(out->name), type->name);
    for( int i = 0; i < TORIRS_DEF_ACTIONS; i++ )
        copy_text(out->actions[i], sizeof(out->actions[i]), type->actions[i]);
    out->size_x = type->size_x;
    out->size_z = type->size_z;
    out->transform_varbit = type->transform_varbit;
    out->transform_varp = type->transform_varp;
    out->impostor = impostor;
    out->map_scene = type->map_scene_id;
    out->map_icon = type->map_function_id;
    copy_list(&out->transforms, type->transforms, type->transform_count);
}

/* ---- sequences and enums ---- */

void
PluginSnapshots_FillSequenceDefinition(
    int sequence,
    struct World_SeqInfo const* info,
    struct ToriRS_SeqDef* out)
{
    assert(info);
    assert(info->frame_count > 0);
    assert(out);
    out->id = sequence;
    out->frame_count = info->frame_count;
    out->frame_step = info->frame_step > 0 ? info->frame_step : -1;
    out->skeletal = info->frame_delays == NULL;
    out->duration = 0;
    out->frame_lengths.count = info->frame_count;
    for( int i = 0; i < info->frame_count; i++ )
    {
        int const length = info->frame_delays ? info->frame_delays[i] : 1;

        out->duration += length;
        if( i < out->frame_lengths.capacity )
            out->frame_lengths.values[i] = length;
    }
}

static void
fill_enum_entries(
    int id,
    struct CfgStore const* store,
    int entry_count,
    bool has_strings,
    struct ToriRS_EnumEntry* entries,
    int capacity)
{
    int32_t* const keys = ToriMem_Alloc(ToriMem_Plugins(), (size_t)entry_count * sizeof(*keys));
    int key_count;

    assert(keys);
    key_count = CfgStore_EnumKeys(store, id, keys, entry_count);
    for( int i = 0; i < key_count && i < capacity; i++ )
    {
        entries[i].key = keys[i];
        entries[i].int_value = has_strings ? 0 : CfgStore_EnumInt(store, id, keys[i]);
        copy_text(
            entries[i].string_value,
            sizeof(entries[i].string_value),
            has_strings ? CfgStore_EnumString(store, id, keys[i]) : "");
    }
    ToriMem_Free(ToriMem_Plugins(), keys);
}

void
PluginSnapshots_FillEnumDefinition(
    int id,
    struct CfgStore const* store,
    struct ToriRS_EnumDef* out,
    struct ToriRS_EnumEntry* entries,
    int capacity)
{
    struct CfgStore_Enum const* const definition = CfgStore_Enum(store, id);
    bool const has_strings = (definition->flags & CFGSTORE_ENUM_STRING_OUT) != 0;

    assert(out);
    *out = (struct ToriRS_EnumDef){
        .id = id,
        .key_type = definition->input_type,
        .value_type = definition->output_type ? definition->output_type : 'i',
        .value_is_string = has_strings,
        .default_int = has_strings ? 0 : (int)definition->default_value,
        .count = definition->count,
    };
    copy_text(
        out->default_string,
        sizeof(out->default_string),
        CfgStore_String(store, definition->default_string));
    if( definition->count > 0 && capacity > 0 )
        fill_enum_entries(id, store, definition->count, has_strings, entries, capacity);
}
