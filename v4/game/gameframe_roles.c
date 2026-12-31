/*
 * What plugins call a part of the interface (interface/component_roles.h). The revision's RevConfig
 * has the names (core->revision->roles).
 *
 * The parts of the game's frame are named there by the frame 161. Any other frame says in its own
 * cache file which of its components stands for which of 161's: an enum that its first script is
 * given. So a name that is not found by number is looked up there.
 */
#include "cfgstore/cfgstore.h"
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/plugin_changes.h"
#include "interface/component_roles.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    /* The answers of v3's UITreeRoleTable.fallback. */
    ROLE_UNKNOWN = -2,
    ROLE_NOT_FOUND = -1,
    REFERENCE_GAMEFRAME = 161
};

static bool
get_enum_int(
    struct CfgStore const* store,
    int id,
    int key,
    int* out)
{
    struct CfgStore_Enum const* const e = CfgStore_Enum(store, id);

    if( (e->flags & CFGSTORE_ENUM_STRING_OUT) || e->count <= 0 ||
        !CfgStore_EnumHasKey(store, id, key) )
        return false;
    *out = CfgStore_EnumInt(store, id, key);
    return true;
}

static bool
enum_has_value(
    struct CfgStore const* store,
    int id,
    int value)
{
    int const count = CfgStore_EnumCount(store, id);
    int32_t* const keys = ToriMem_Alloc(ToriMem_Plugins(), (size_t)(count + 1) * sizeof(*keys));
    bool found = false;

    assert(keys);
    (void)CfgStore_EnumKeys(store, id, keys, count);
    for( int i = 0; i < count && !found; i++ )
        found = CfgStore_EnumInt(store, id, keys[i]) == value;
    ToriMem_Free(ToriMem_Plugins(), keys);
    return found;
}

/* The plate behind a filter of the chat box: the only picture in its container, which an enum
 * names. The report button is none of the enum: it is the only other one beside them with an
 * option. */
static int
find_chat_plate(
    struct GameCore* core,
    int filter)
{
    struct RevConfigRefs const* const refs = &core->revision->refs;
    struct CfgStore const* const store = Configs_RecordStore(core->configs);
    int const filters = RevConfigRefs_Get(refs, "enum", "chat_filters");
    struct ToriRS_ComponentPack const* const chat =
        GameCore_FindComponentPack(core, RevConfigRefs_Get(refs, "iface", "chat"));
    int container = -1;
    int plate = -1;
    int first;

    if( filters < 0 || !chat )
        return -1;
    UITREE_SCAN_METER_NODES(chat->component_count);
    if( !get_enum_int(store, filters, filter, &container) )
    {
        int parent = -1;

        if( filter != CfgStore_EnumCount(store, filters) ||
            !get_enum_int(store, filters, 0, &first) )
            return -1;
        for( int i = 0; i < chat->component_count; i++ )
            if( chat->components[i].id == first )
                parent = chat->components[i].parent_id;
        for( int i = 0; i < chat->component_count; i++ )
        {
            struct ToriRS_Component const* const c = &chat->components[i];
            bool offers = false;

            for( int op = 0; op < TORIRS_MENU_ACTION_SLOTS; op++ )
                offers |= c->ops[op][0] != '\0';
            if( c->parent_id != parent || !offers || enum_has_value(store, filters, c->id) )
                continue;
            if( container >= 0 )
                return -1;
            container = c->id;
        }
    }
    for( int i = 0; container >= 0 && i < chat->component_count; i++ )
        if( chat->components[i].parent_id == container &&
            chat->components[i].type == TORIRS_COMPONENT_GRAPHIC )
        {
            if( plate >= 0 )
                return -1;
            plate = chat->components[i].id;
        }
    return plate;
}

/* The component of the frame that is open which stands for this one of 161's. */
static int
translate_to_open_gameframe(
    struct GameCore* core,
    int component)
{
    int const top = Interface_TopGroup(core->interface);
    int const script = RevConfigRefs_Get(&core->revision->refs, "script", "frame_init");
    struct ToriRS_ComponentPack const* const file =
        top >= 0 ? GameCore_FindComponentPack(core, top) : NULL;
    int control;
    int map = -1;
    int found = -1;

    if( file )
        UITREE_SCAN_METER_NODES(file->component_count);
    if( !file || script <= 0 || !ToriRS_ComponentPackLoadInt(file, script, 2, &control, &map) ||
        map < 0 || !get_enum_int(Configs_RecordStore(core->configs), map, component, &found) )
        return -1;
    return found;
}

/* v3 remembers the answer until the tree is another one, which is the interface's. */
static int32_t
find_role_component(
    struct UITree const* tree,
    struct UITreeRoleTable const* roles,
    uint16_t role,
    void* user)
{
    struct GameCore* const core = user;
    struct UITreeRoleEntry const* entry;
    int component = -1;

    if( role == 0 || role > roles->count )
        return ROLE_UNKNOWN;
    entry = &roles->entries[role - 1];
    if( strncmp(entry->name, "chat_plate_", 11) == 0 )
        component = find_chat_plate(core, atoi(entry->name + 11));
    else if( strncmp(entry->name, "frame_", 6) == 0 || strncmp(entry->name, "sidetab_", 8) == 0 )
    {
        int of_161 = -1;

        for( int i = 0; i < entry->matcher_count; i++ )
            if( entry->matchers[i].kind == UITREE_ROLE_MATCH_ID &&
                entry->matchers[i].uid >> 16 == REFERENCE_GAMEFRAME )
                of_161 = entry->matchers[i].uid;
        if( of_161 < 0 ) /* it is no part of the frame itself: the orbs */
            return ROLE_UNKNOWN;
        component = translate_to_open_gameframe(core, of_161);
    }
    else
        return ROLE_UNKNOWN;
    return component < 0 ? ROLE_NOT_FOUND : Interface_FindNode(core->interface, component);
}

void
GameCore_InitGameframeRoles(struct GameCore* core)
{
    struct UITreeRoleTable names = core->revision->component_roles;

    names.fallback = find_role_component;
    names.fallback_user = core;
    Interface_SetRoleNames(core->interface, &names);
}
