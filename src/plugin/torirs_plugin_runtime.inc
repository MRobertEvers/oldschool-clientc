#include "plugin/torirs_plugin_runtime.h"

#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum V2ResourceKind
{
    V2_RESOURCE_IMAGE = 0,
    V2_RESOURCE_MODEL,
    V2_RESOURCE_MESH,
    V2_RESOURCE_INSTANCE,
};

#define V2_RESOURCE_SLOT_MASK ((1u << TORIRS_PLUGIN_V2_RESOURCE_SLOT_BITS) - 1u)
#define V2_RESOURCE_KIND_MASK ((1u << TORIRS_PLUGIN_V2_RESOURCE_KIND_BITS) - 1u)
#define V2_RESOURCE_NAMESPACE_MASK                                                     \
    ((1u << TORIRS_PLUGIN_V2_RESOURCE_NAMESPACE_BITS) - 1u)

_Static_assert(
    TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX <= V2_RESOURCE_SLOT_MASK,
    "image tokens fit encoded slot");
_Static_assert(
    TORIRS_PLUGIN_V2_MODEL_TOKENS_MAX <= V2_RESOURCE_SLOT_MASK,
    "model tokens fit encoded slot");
_Static_assert(
    TORIRS_PLUGIN_V2_MESH_TOKENS_MAX <= V2_RESOURCE_SLOT_MASK,
    "mesh tokens fit encoded slot");
_Static_assert(
    TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX <= V2_RESOURCE_SLOT_MASK,
    "scene-instance tokens fit encoded slot");
_Static_assert(V2_RESOURCE_INSTANCE <= V2_RESOURCE_KIND_MASK, "resource kinds fit token");

static int
v2_resource_encode(
    int slot,
    uint32_t incarnation,
    enum V2ResourceKind kind,
    uint32_t resource_namespace)
{
    uint32_t const value =
        (incarnation << TORIRS_PLUGIN_V2_RESOURCE_INCAR_SHIFT) |
        (resource_namespace << TORIRS_PLUGIN_V2_RESOURCE_NAMESPACE_SHIFT) |
        ((uint32_t)kind << TORIRS_PLUGIN_V2_RESOURCE_SLOT_BITS) |
        (uint32_t)(slot + 1);

    assert(slot >= 0 && slot < (int)V2_RESOURCE_SLOT_MASK);
    assert(incarnation <= TORIRS_PLUGIN_V2_RESOURCE_INCAR_MAX);
    assert(resource_namespace <= V2_RESOURCE_NAMESPACE_MASK);
    assert(value > 0 && value <= INT_MAX);
    return (int)value;
}

/* Allocation is deliberately off the retained hot path.  Resolution below
 * is O(1); acquiring scans one small, fixed table so it can both preserve the
 * token for a repeated request and reuse a retired engine_slot handle safely. */
static int
v2_resource_acquire(
    struct PluginV2ResourceToken* entries,
    int count,
    enum V2ResourceKind kind,
    uint32_t resource_namespace,
    int engine_slot)
{
    int free_slot = -1;

    assert(entries);
    if( engine_slot < 0 )
        return 0;
    for( int i = 0; i < count; i++ )
    {
        struct PluginV2ResourceToken* entry = &entries[i];
        if( entry->active && entry->slot == engine_slot )
            return v2_resource_encode(i, entry->incarnation, kind, resource_namespace);
        if( !entry->active && !entry->retired && free_slot < 0 )
            free_slot = i;
    }
    if( free_slot < 0 )
        return 0;
    /* Incarnation zero is reserved so even plugin namespace zero's first
     * token can never be mistaken for the historical engine_slot-slot + 1 box. */
    if( entries[free_slot].incarnation == 0 )
        entries[free_slot].incarnation = 1;
    entries[free_slot].slot = engine_slot;
    entries[free_slot].source_revision = 0;
    entries[free_slot].active = true;
    return v2_resource_encode(
        free_slot, entries[free_slot].incarnation, kind, resource_namespace);
}

/** Acquire an evictable host resource whose slot can change identity. */
static int
v2_resource_acquire_versioned(
    struct PluginV2ResourceToken* entries,
    int count,
    enum V2ResourceKind kind,
    uint32_t resource_namespace,
    int engine_slot,
    uint64_t source_revision)
{
    int free_slot = -1;

    assert(entries);
    if( engine_slot < 0 || source_revision == 0 )
        return 0;
    for( int i = 0; i < count; i++ )
    {
        struct PluginV2ResourceToken* entry = &entries[i];
        if( entry->active && entry->slot == engine_slot )
        {
            if( entry->source_revision == source_revision )
                return v2_resource_encode(
                    i, entry->incarnation, kind, resource_namespace);
            entry->active = false;
            entry->slot = -1;
            entry->source_revision = 0;
            if( entry->incarnation == TORIRS_PLUGIN_V2_RESOURCE_INCAR_MAX )
                entry->retired = true;
            else
                entry->incarnation++;
        }
        if( !entry->active && !entry->retired && free_slot < 0 )
            free_slot = i;
    }
    if( free_slot < 0 )
        return 0;
    if( entries[free_slot].incarnation == 0 )
        entries[free_slot].incarnation = 1;
    entries[free_slot].slot = engine_slot;
    entries[free_slot].source_revision = source_revision;
    entries[free_slot].active = true;
    return v2_resource_encode(
        free_slot, entries[free_slot].incarnation, kind, resource_namespace);
}

static int
v2_resource_resolve(
    struct PluginV2ResourceToken const* entries,
    int count,
    enum V2ResourceKind kind,
    uint32_t resource_namespace,
    int value)
{
    struct PluginV2ResourceToken const* entry;
    uint32_t encoded;
    uint32_t incarnation;
    uint32_t encoded_kind;
    uint32_t encoded_namespace;
    int slot;

    assert(entries);
    if( value <= 0 )
        return -1;
    encoded = (uint32_t)value;
    slot = (int)(encoded & V2_RESOURCE_SLOT_MASK) - 1;
    encoded_kind =
        (encoded >> TORIRS_PLUGIN_V2_RESOURCE_SLOT_BITS) & V2_RESOURCE_KIND_MASK;
    encoded_namespace =
        (encoded >> TORIRS_PLUGIN_V2_RESOURCE_NAMESPACE_SHIFT) &
        V2_RESOURCE_NAMESPACE_MASK;
    incarnation = encoded >> TORIRS_PLUGIN_V2_RESOURCE_INCAR_SHIFT;
    if( slot < 0 || slot >= count || encoded_kind != (uint32_t)kind ||
        encoded_namespace != resource_namespace )
        return -1;
    entry = &entries[slot];
    if( !entry->active || entry->retired || entry->incarnation != incarnation )
        return -1;
    return entry->slot;
}

static void
v2_resource_invalidate(
    struct PluginV2ResourceToken* entries,
    int count,
    enum V2ResourceKind kind,
    uint32_t resource_namespace,
    int value)
{
    uint32_t const encoded = value > 0 ? (uint32_t)value : 0;
    int const slot = (int)(encoded & V2_RESOURCE_SLOT_MASK) - 1;

    assert(entries);
    if( v2_resource_resolve(entries, count, kind, resource_namespace, value) < 0 )
        return;
    assert(slot >= 0 && slot < count);
    entries[slot].active = false;
    entries[slot].slot = -1;
    entries[slot].source_revision = 0;
    if( entries[slot].incarnation == TORIRS_PLUGIN_V2_RESOURCE_INCAR_MAX )
        entries[slot].retired = true;
    else
        entries[slot].incarnation++;
}

static void
v2_resource_reset(
    struct PluginV2ResourceToken* entries,
    int count)
{
    assert(entries);
    for( int i = 0; i < count; i++ )
    {
        struct PluginV2ResourceToken* entry = &entries[i];
        if( !entry->active )
            continue;
        entry->active = false;
        entry->slot = -1;
        entry->source_revision = 0;
        if( entry->incarnation == TORIRS_PLUGIN_V2_RESOURCE_INCAR_MAX )
            entry->retired = true;
        else
            entry->incarnation++;
    }
}

static bool
v2_output_copy(
    void* output,
    uint32_t capacity,
    void const* snapshot,
    size_t snapshot_size)
{
    assert(output);
    assert(snapshot);
    if( capacity < sizeof(uint32_t) )
        return false;
    memcpy(output, snapshot, capacity < snapshot_size ? capacity : snapshot_size);
    return true;
}

int
plugin_v2_runtime_image_slot(
    struct PluginV2Runtime const* runtime,
    struct ToriRS_ImageRef image)
{
    assert(runtime);
    return v2_resource_resolve(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image.value);
}

int
plugin_v2_runtime_model_slot(
    struct PluginV2Runtime const* runtime,
    struct ToriRS_ModelRef model)
{
    assert(runtime);
    return v2_resource_resolve(
        runtime->model_tokens,
        TORIRS_PLUGIN_V2_MODEL_TOKENS_MAX,
        V2_RESOURCE_MODEL,
        ((uint32_t)runtime->context->index),
        model.value);
}


static struct PluginV2Runtime*
v2_runtime(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime;

    assert(api);
    runtime = api->instance;
    assert(runtime);
    assert(&runtime->api == api);
    assert(runtime->context);
    return runtime;
}

static bool v2_panel_options_valid(
    struct ToriRS_SelectOption const* options,
    int option_count);

static void
v2_core_log(
    struct ToriRS_Api* api,
    char const* format,
    ...)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    char message[1024];
    va_list args;

    assert(format);
    va_start(args, format);
    (void)vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    api_log(runtime->context, "%s", message);
}

static void
v2_core_notify(
    struct ToriRS_Api* api,
    char const* text)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(text);
    api_notify(runtime->context, text);
}

static int
v2_core_screen(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_screen(runtime->context);
}

static uint64_t
v2_core_frame_ms(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_frame_ms(runtime->context);
}

static uint64_t
v2_core_frame_work_us(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_frame_work_us(runtime->context);
}

static bool
v2_core_lane(
    struct ToriRS_Api* api,
    struct ToriRS_LaneInfo* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_lane(runtime->context, out);
}

static bool
v2_core_capability(
    struct ToriRS_Api* api,
    char const* name)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(name);
    return plugin_v2_capability(
        runtime->context->host, runtime->context, name);
}

static char const*
v2_core_plugin_id(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return runtime->context->name;
}

static bool
v2_config_has(
    struct ToriRS_Api* api,
    char const* key)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    return api_cfg_has(runtime->context, key);
}

static bool
v2_config_get_bool(
    struct ToriRS_Api* api,
    char const* key,
    bool* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    assert(out);
    if( false ||
        !api_cfg_has(runtime->context, key) )
        return false;
    *out = api_cfg_bool(runtime->context, key) != 0;
    return true;
}

static bool
v2_config_get_int(
    struct ToriRS_Api* api,
    char const* key,
    int* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    assert(out);
    if( false ||
        !api_cfg_has(runtime->context, key) )
        return false;
    *out = api_cfg_int(runtime->context, key);
    return true;
}

static bool
v2_config_get_color(
    struct ToriRS_Api* api,
    char const* key,
    uint32_t* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    assert(out);
    if( false ||
        !api_cfg_has(runtime->context, key) )
        return false;
    *out = api_cfg_color(runtime->context, key);
    return true;
}

static bool
v2_config_get_string(
    struct ToriRS_Api* api,
    char const* key,
    char const** out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    assert(out);
    if( false ||
        !api_cfg_has(runtime->context, key) )
        return false;
    *out = api_cfg_str(runtime->context, key);
    return true;
}

static enum ToriRS_Result
v2_config_set(
    struct ToriRS_Api* api,
    char const* key,
    char const* value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(key);
    assert(value);
    return api_cfg_set(runtime->context, key, value) ? TORIRS_RESULT_OK
                                                     : TORIRS_RESULT_INVALID;
}

static bool v2_world_scene_origin(struct ToriRS_Api* api,int* x,int* z)
{
    struct ToriRS_PluginHost* host=v2_runtime(api)->context->host;
    if( !x || !z || !host->engine.scene_origin ) return false;
    return host->engine.scene_origin(host->engine.user,x,z);
}

static bool
v2_world_instance_zone(
    struct ToriRS_Api* api, int level, int zone_x, int zone_z, struct ToriRS_InstanceZone* out)
{
    struct ToriRS_PluginHost* host = v2_runtime(api)->context->host;

    assert(out);
    if( !host->engine.instance_zone )
        return false;
    return host->engine.instance_zone(host->engine.user, level, zone_x, zone_z, out);
}

static bool
v2_world_local_player(
    struct ToriRS_Api* api,
    struct ToriRS_PlayerSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_local_player(runtime->context, out);
}

static int
v2_world_npc_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_NpcSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_npc_next(runtime->context, iterator, out);
}

static bool
v2_world_npc_by_slot(
    struct ToriRS_Api* api,
    int slot,
    struct ToriRS_NpcSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_npc_by_slot(runtime->context, slot, out);
}

static int
v2_world_player_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_PlayerSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_player_next(runtime->context, iterator, out);
}

static int
v2_world_item_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_GroundItemSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_obj_next(runtime->context, iterator, out);
}

static int
v2_world_scenery_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_loc_next(runtime->context, iterator, out);
}

static int
v2_world_loc_anim_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_LocAnimSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_loc_anim_next(runtime->context, iterator, out);
}

static bool
v2_input_key_held(
    struct ToriRS_Api* api,
    int key)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_key_held(runtime->context, key);
}

static bool
v2_input_pointer(
    struct ToriRS_Api* api,
    int* out_x,
    int* out_y)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out_x);
    assert(out_y);
    return api_mouse_pos(runtime->context, out_x, out_y);
}

static bool
v2_input_hover_tile(
    struct ToriRS_Api* api,
    int* out_x,
    int* out_z,
    int* out_level)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out_x);
    assert(out_z);
    assert(out_level);
    return api_hover_tile(runtime->context, out_x, out_z, out_level);
}

static bool
v2_input_hover_entity(
    struct ToriRS_Api* api,
    struct ToriRS_HoverTarget* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out);
    return api_hover_entity(runtime->context, out);
}

static void
v2_input_text_input(
    struct ToriRS_Api* api,
    bool enabled)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
        api_text_input(runtime->context, enabled ? 1 : 0);
}

static void
v2_input_chat_focus(
    struct ToriRS_Api* api,
    bool focused)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
        api_chat_focus(runtime->context, focused ? 1 : 0);
}

static bool
v2_ui_menu_add(
    struct ToriRS_Api* api,
    struct ToriRS_MenuBuildEvent* menu,
    char const* text,
    uint32_t action_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(menu);
    assert(text);
    return api_menu_add(
               runtime->context, menu, text, action_id) != 0;
}

static enum ToriRS_Result
v2_ui_menu_set_order(
    struct ToriRS_Api* api,
    struct ToriRS_MenuBuildEvent* menu,
    struct ToriRS_MenuRowRef const* rows,
    int count)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(menu);
    return api_menu_set_order(runtime->context, menu, rows, count);
}

static enum ToriRS_Result
v2_ui_menu_set_text(
    struct ToriRS_Api* api,
    struct ToriRS_MenuBuildEvent* menu,
    int row,
    char const* text)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(menu);
    assert(text);
    return api_menu_set_text(runtime->context, menu, row, text);
}

static bool
v2_ui_menu_shown(
    struct ToriRS_Api* api,
    struct ToriRS_Rect* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_menu_shown(runtime->context, out);
}

static bool
v2_draw_project(
    struct ToriRS_Api* api,
    int fine_x,
    int fine_z,
    int height,
    int* out_x,
    int* out_y)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out_x);
    assert(out_y);
    return api_project(runtime->context, fine_x, fine_z, height, out_x, out_y);
}

static int
v2_draw_element_height(
    struct ToriRS_Api* api,
    int element_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return 1
               ? api_element_height(runtime->context, element_id)
               : 0;
}

static int
v2_draw_hsl_from_rgb(
    struct ToriRS_Api* api,
    uint32_t rgb)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_hsl_from_rgb(runtime->context, rgb);
}

static uint32_t
v2_draw_hsl_to_rgb(
    struct ToriRS_Api* api,
    int hsl)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_hsl_to_rgb(runtime->context, hsl);
}

static bool
v2_asset_name_valid(char const* name)
{
    size_t length;

    assert(name);
    length = strlen(name);
    if( length == 0 || length >= TORIRS_PLUGIN_ASSET_NAME_MAX || strstr(name, "..") )
        return false;
    for( size_t i = 0; i < length; i++ )
    {
        char const c = name[i];
        if( (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '.' || c == '_' || c == '-' )
            continue;
        return false;
    }
    return true;
}

static enum ToriRS_AssetState
v2_asset_state_checked(enum ToriRS_AssetState state)
{
    return state >= TORIRS_ASSET_PENDING && state <= TORIRS_ASSET_ERROR
               ? state
               : TORIRS_ASSET_ERROR;
}

static enum ToriRS_AssetState
v2_assets_request(
    struct ToriRS_Api* api,
    char const* name)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(name);
    if( !v2_asset_name_valid(name) )
        return TORIRS_ASSET_INVALID;
    return v2_asset_state_checked(plugin_v2_asset_request(
        runtime->context->host, runtime->context, name));
}

static bool
v2_assets_bytes(
    struct ToriRS_Api* api,
    char const* name,
    void const** out_data,
    size_t* out_size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    void const* data;
    int size = 0;

    assert(name);
    assert(out_data);
    assert(out_size);
    if( !v2_asset_name_valid(name) )
        return false;
    if( v2_asset_state_checked(plugin_v2_asset_request(
            runtime->context->host, runtime->context, name)) != TORIRS_ASSET_READY )
        return false;
    data = api_asset_data(runtime->context, name, &size);
    if( size < 0 )
        return false;
    *out_data = data;
    *out_size = (size_t)size;
    return true;
}

static enum ToriRS_Result
v2_assets_save(
    struct ToriRS_Api* api,
    char const* name,
    void const* data,
    size_t size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(name);
    assert(data || size == 0);
    if( !v2_asset_name_valid(name) || size > INT_MAX )
        return TORIRS_RESULT_INVALID;
    return api_asset_save(runtime->context, name, data, (int)size)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_ERROR;
}

static void
v2_assets_release(
    struct ToriRS_Api* api,
    char const* name)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(name);
        api_asset_release(runtime->context, name);
}

static enum ToriRS_AssetState
v2_assets_image(
    struct ToriRS_Api* api,
    char const* name,
    struct ToriRS_ImageRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int width = 0;
    int height = 0;
    int image = -1;
    enum ToriRS_AssetState state;

    assert(name);
    assert(out);
    out->value = 0;
    if( !v2_asset_name_valid(name) )
        return TORIRS_ASSET_INVALID;
    state = v2_asset_state_checked(plugin_v2_image_request(
        runtime->context->host, runtime->context, name, &image));
    if( state != TORIRS_ASSET_PENDING && state != TORIRS_ASSET_READY )
        return state;
    if( image < 0 )
        return TORIRS_ASSET_ERROR;
    out->value = v2_resource_acquire(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image);
    if( out->value == 0 )
        return TORIRS_ASSET_BUDGET;
    (void)width;
    (void)height;
    return state;
}

static bool
v2_assets_image_size(
    struct ToriRS_Api* api,
    struct ToriRS_ImageRef image,
    int* out_width,
    int* out_height)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out_width);
    assert(out_height);
    int const image_slot = plugin_v2_runtime_image_slot(runtime, image);
    if( image_slot < 0 )
        return false;
    return api_image_size(runtime->context, image_slot, out_width, out_height) != 0;
}

static void
v2_assets_image_release(
    struct ToriRS_Api* api,
    struct ToriRS_ImageRef image)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const image_slot = plugin_v2_runtime_image_slot(runtime, image);
    if( image_slot < 0 )
        return;
    plugin_v2_image_release(
        runtime->context->host, runtime->context, image);
    v2_resource_invalidate(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image.value);
}

static enum ToriRS_AssetState
v2_assets_model(
    struct ToriRS_Api* api,
    char const* name,
    struct ToriRS_ModelRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int model = -1;
    enum ToriRS_AssetState state;

    assert(name);
    assert(out);
    out->value = 0;
    if( !v2_asset_name_valid(name) )
        return TORIRS_ASSET_INVALID;
    state = v2_asset_state_checked(plugin_v2_model_request(
        runtime->context->host, runtime->context, name, &model));
    if( state != TORIRS_ASSET_PENDING && state != TORIRS_ASSET_READY )
        return state;
    if( model < 0 )
        return TORIRS_ASSET_ERROR;
    out->value = v2_resource_acquire(
        runtime->model_tokens,
        TORIRS_PLUGIN_V2_MODEL_TOKENS_MAX,
        V2_RESOURCE_MODEL,
        ((uint32_t)runtime->context->index),
        model);
    if( out->value == 0 )
        return TORIRS_ASSET_BUDGET;
    return state;
}

static void
v2_assets_model_release(
    struct ToriRS_Api* api,
    struct ToriRS_ModelRef model)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    if( plugin_v2_runtime_model_slot(runtime, model) < 0 )
        return;
    plugin_v2_model_release(
        runtime->context->host, runtime->context, model);
    v2_resource_invalidate(
        runtime->model_tokens,
        TORIRS_PLUGIN_V2_MODEL_TOKENS_MAX,
        V2_RESOURCE_MODEL,
        ((uint32_t)runtime->context->index),
        model.value);
}

static enum ToriRS_Result
v2_assets_screenshot(
    struct ToriRS_Api* api,
    char const* destination,
    char const* name,
    char* out_path,
    size_t out_path_size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(name);
    assert(out_path);
    if( out_path_size == 0 || out_path_size > INT_MAX || !v2_asset_name_valid(name) )
        return TORIRS_RESULT_INVALID;
    return api_screenshot(
               runtime->context, destination, name, out_path, (int)out_path_size)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_ERROR;
}

static bool
v2_assets_image_pixels(
    struct ToriRS_Api* api,
    struct ToriRS_ImageRef image,
    uint32_t* out_argb,
    size_t capacity,
    size_t* out_count)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const image_slot = plugin_v2_runtime_image_slot(runtime, image);
    int width = 0;
    int height = 0;
    size_t required;
    int copied;

    assert(out_count);
    *out_count = 0;
    if( image_slot < 0 || !out_argb ||
        !api_image_size(runtime->context, image_slot, &width, &height) ||
        width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / (size_t)height )
        return false;
    required = (size_t)width * (size_t)height;
    if( required > capacity || required > INT_MAX )
        return false;
    copied = api_image_pixels(
        runtime->context, image_slot, out_argb, (int)capacity);
    if( copied < 0 || (size_t)copied != required )
        return false;
    *out_count = required;
    return true;
}

static enum ToriRS_AssetState
v2_assets_image_compose(
    struct ToriRS_Api* api,
    char const* name,
    int width,
    int height,
    uint32_t const* argb,
    struct ToriRS_ImageRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int image;

    assert(name);
    assert(out);
    out->value = 0;
    if( !v2_asset_name_valid(name) || !argb || width <= 0 || height <= 0 )
        return TORIRS_ASSET_INVALID;
    image = api_image_compose(
        runtime->context, name, width, height, argb);
    if( image < 0 )
        return TORIRS_ASSET_BUDGET;
    out->value = v2_resource_acquire(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image);
    return out->value ? TORIRS_ASSET_READY : TORIRS_ASSET_BUDGET;
}

static enum ToriRS_CaptureStore
v2_assets_capture_root(
    struct ToriRS_Api* api,
    char const* destination,
    char* out_root,
    size_t out_root_size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(out_root);
    assert(out_root_size > 0 && out_root_size <= INT_MAX);
    return (enum ToriRS_CaptureStore)api_capture_root(
        runtime->context, destination ? destination : "", out_root, (int)out_root_size);
}

static enum ToriRS_Result
v2_assets_capture_list(
    struct ToriRS_Api* api,
    char const* destination,
    uint32_t* out_ticket)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int ticket = 0;
    enum ToriRS_Result result;

    assert(out_ticket);
    result = api_capture_list(runtime->context, destination ? destination : "", &ticket);
    *out_ticket = (uint32_t)ticket;
    return result;
}

static enum ToriRS_Result
v2_assets_capture_open(
    struct ToriRS_Api* api,
    char const* destination,
    char const* path,
    uint32_t* out_ticket)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int ticket = 0;
    enum ToriRS_Result result;

    assert(out_ticket);
    result = api_capture_open(runtime->context, destination ? destination : "", path, &ticket);
    *out_ticket = (uint32_t)ticket;
    return result;
}

static enum ToriRS_Result
v2_assets_pick_folder(
    struct ToriRS_Api* api,
    char const* start,
    uint32_t* out_ticket)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int ticket = 0;
    enum ToriRS_Result result;

    assert(out_ticket);
    result = api_pick_folder(runtime->context, start ? start : "", &ticket);
    *out_ticket = (uint32_t)ticket;
    return result;
}

static enum ToriRS_AssetState
v2_assets_capture_answer(
    struct ToriRS_Api* api,
    uint32_t ticket,
    char const** out_text,
    size_t* out_size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int size = 0;
    enum ToriRS_AssetState state;

    assert(out_text);
    assert(out_size);
    *out_size = 0;
    if( ticket == 0 || ticket > INT_MAX )
    {
        *out_text = NULL;
        return TORIRS_ASSET_INVALID;
    }
    state = api_capture_answer(runtime->context, (int)ticket, out_text, &size);
    *out_size = (size_t)size;
    return state;
}

static enum ToriRS_AssetState
v2_assets_capture_image(
    struct ToriRS_Api* api,
    char const* destination,
    char const* path,
    int max_width,
    int max_height,
    struct ToriRS_ImageRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int image = -1;
    uint64_t revision = 0;
    enum ToriRS_AssetState state;

    assert(path);
    assert(out);
    out->value = 0;
    state = api_capture_image(runtime->context, destination ? destination : "", path,
                              max_width, max_height, &image, &revision);
    if( state != TORIRS_ASSET_READY )
        return state;
    /* Versioned, as the item icon cache's handles are: an evicted slot given
     * to another picture retires every handle to the old one. */
    out->value = v2_resource_acquire_versioned(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image,
        revision);
    return out->value ? state : TORIRS_ASSET_BUDGET;
}

static enum ToriRS_Result
v2_scene_mesh_create(
    struct ToriRS_Api* api,
    struct ToriRS_MeshRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int mesh;

    assert(out);
    out->value = 0;
    mesh = api_mesh_create(runtime->context);
    if( mesh < 0 )
        return TORIRS_RESULT_BUDGET;
    out->value = v2_resource_acquire(
        runtime->mesh_tokens,
        TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH,
        ((uint32_t)runtime->context->index),
        mesh);
    if( out->value == 0 )
    {
            api_mesh_destroy(runtime->context, mesh);
        return TORIRS_RESULT_BUDGET;
    }
    return TORIRS_RESULT_OK;
}

static void
v2_scene_mesh_destroy(
    struct ToriRS_Api* api,
    struct ToriRS_MeshRef mesh)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const mesh_slot = v2_resource_resolve(
        runtime->mesh_tokens,
        TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH,
        ((uint32_t)runtime->context->index),
        mesh.value);
    if( mesh_slot < 0 )
        return;
    api_mesh_destroy(runtime->context, mesh_slot);
    v2_resource_invalidate(
        runtime->mesh_tokens,
        TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH,
        ((uint32_t)runtime->context->index),
        mesh.value);
}

static enum ToriRS_Result
v2_scene_mesh_vertex(
    struct ToriRS_Api* api,
    struct ToriRS_MeshRef mesh,
    int x,
    int y,
    int z)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    int const mesh_slot = v2_resource_resolve(
        runtime->mesh_tokens,
        TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH,
        ((uint32_t)runtime->context->index),
        mesh.value);
    if( mesh_slot < 0 )
        return TORIRS_RESULT_INVALID;
    return api_mesh_vertex(runtime->context, mesh_slot, x, y, z) >= 0
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_BUDGET;
}

static enum ToriRS_Result
v2_scene_mesh_face(
    struct ToriRS_Api* api,
    struct ToriRS_MeshRef mesh,
    int a,
    int b,
    int c,
    int hsl,
    int alpha)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    int const mesh_slot = v2_resource_resolve(
        runtime->mesh_tokens,
        TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH,
        ((uint32_t)runtime->context->index),
        mesh.value);
    if( mesh_slot < 0 || a < 0 || b < 0 || c < 0 || alpha < 0 ||
        alpha > TORIRS_PLUGIN_MESH_ALPHA_MAX )
        return TORIRS_RESULT_INVALID;
    return api_mesh_face(runtime->context, mesh_slot, a, b, c, hsl, alpha) >= 0
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_BUDGET;
}

static enum ToriRS_Result
v2_scene_instance_create(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int instance;

    assert(out);
    out->value = 0;
    instance = api_object_create(runtime->context);
    if( instance < 0 )
        return TORIRS_RESULT_BUDGET;
    out->value = v2_resource_acquire(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance);
    if( out->value == 0 )
    {
            api_object_destroy(runtime->context, instance);
        return TORIRS_RESULT_BUDGET;
    }
    return TORIRS_RESULT_OK;
}

static void
v2_scene_instance_destroy(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance.value);
    if( instance_slot < 0 )
        return;
    api_object_destroy(runtime->context, instance_slot);
    v2_resource_invalidate(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance.value);
}

static enum ToriRS_Result
v2_scene_instance_model(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    struct ToriRS_ModelRef model)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance.value);
    int const model_slot = plugin_v2_runtime_model_slot(runtime, model);
    if( instance_slot < 0 || model_slot < 0 )
        return TORIRS_RESULT_INVALID;
    api_object_set_model(
        runtime->context, instance_slot, TORIRS_HOST_MODEL_ASSET, model_slot);
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
v2_scene_instance_position(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int tile_x,
    int tile_z,
    int level,
    int height,
    int yaw)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance.value);
    if( instance_slot < 0 || level < 0 || yaw < 0 || yaw > 2047 )
        return TORIRS_RESULT_INVALID;
    api_object_set_position(
        runtime->context, instance_slot, tile_x, tile_z, level, height, yaw);
    return TORIRS_RESULT_OK;
}

static void
v2_scene_instance_active(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    bool active)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens,
        TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE,
        ((uint32_t)runtime->context->index),
        instance.value);
    if( instance_slot >= 0 )
        api_object_set_active(runtime->context, instance_slot, active ? 1 : 0);
}

static enum ToriRS_Result
v2_scene_instance_mesh(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    struct ToriRS_MeshRef mesh)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    int const mesh_slot = v2_resource_resolve(
        runtime->mesh_tokens, TORIRS_PLUGIN_V2_MESH_TOKENS_MAX,
        V2_RESOURCE_MESH, ((uint32_t)runtime->context->index), mesh.value);

    if( instance_slot < 0 || mesh_slot < 0 )
        return TORIRS_RESULT_INVALID;
    api_object_set_model(
        runtime->context, instance_slot, TORIRS_HOST_MODEL_MESH, mesh_slot);
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
v2_scene_instance_cache_model(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int kind,
    int id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    int source;

    if( instance_slot < 0 || id < 0 ||
        (kind != TORIRS_SCENE_MODEL_CACHE && kind != TORIRS_SCENE_MODEL_SPOTANIM) )
        return TORIRS_RESULT_INVALID;
    source = kind == TORIRS_SCENE_MODEL_CACHE ? TORIRS_HOST_MODEL_CACHE
                                              : TORIRS_HOST_MODEL_SPOTANIM;
    api_object_set_model(runtime->context, instance_slot, source, id);
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
v2_scene_instance_recolor(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int from_hsl,
    int to_hsl)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot < 0 )
        return TORIRS_RESULT_INVALID;
    api_object_recolor(runtime->context, instance_slot, from_hsl, to_hsl);
    return TORIRS_RESULT_OK;
}

static void
v2_scene_instance_clear_recolors(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot >= 0 )
        api_object_clear_recolors(runtime->context, instance_slot);
}

static enum ToriRS_Result
v2_scene_instance_animation(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int sequence_id,
    bool loop)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot < 0 || sequence_id < -1 )
        return TORIRS_RESULT_INVALID;
    api_object_set_anim(
        runtime->context, instance_slot, sequence_id, loop ? 1 : 0);
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
v2_scene_instance_light(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int ambient,
    int contrast)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot < 0 )
        return TORIRS_RESULT_INVALID;
    api_object_set_light(
        runtime->context, instance_slot, ambient, contrast);
    return TORIRS_RESULT_OK;
}

static bool
v2_scene_instance_ready(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    return instance_slot >= 0 && api_object_ready(runtime->context, instance_slot) != 0;
}

/* Absolute FINE units (tile * 128 + 0..127): RuneLite's LocalPoint carried to
 * the world, so an object can stand between tiles (a walking fake npc). */
static enum ToriRS_Result
v2_scene_instance_place(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance,
    int fine_x,
    int fine_z,
    int level,
    int height,
    int yaw)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot < 0 || fine_x < 0 || fine_z < 0 || level < 0 || level > 3 || yaw < 0 || yaw > 2047 )
        return TORIRS_RESULT_INVALID;
    if( !api_object_set_fine_position(runtime->context, instance_slot, fine_x, fine_z, level, height, yaw) )
        return TORIRS_RESULT_UNSUPPORTED;
    return TORIRS_RESULT_OK;
}

static int
v2_scene_instance_element(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    if( instance_slot < 0 )
        return -1;
    return api_object_element(runtime->context, instance_slot);
}

static bool
v2_scene_instance_hit(
    struct ToriRS_Api* api,
    struct ToriRS_SceneInstanceRef instance)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int const instance_slot = v2_resource_resolve(
        runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX,
        V2_RESOURCE_INSTANCE, ((uint32_t)runtime->context->index), instance.value);
    return instance_slot >= 0 && api_object_hit(runtime->context, instance_slot) != 0;
}

static enum ToriRS_Result
v2_panel_request(
    struct ToriRS_Api* api,
    struct ToriRS_PanelDescriptor const* description)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);

    assert(description);
    return api_panel_request(runtime->context, description) ? TORIRS_RESULT_OK
                                                                         : TORIRS_RESULT_ERROR;
}

static void
v2_panel_invalidate(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
        api_panel_clear(runtime->context);
}

static void
v2_panel_attention(
    struct ToriRS_Api* api,
    bool wanted)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
        (void)api_panel_set_attention(runtime->context, wanted);
}

static void
v2_panel_show(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    api_panel_show(runtime->context);
}

static enum ToriRS_Result
v2_panel_set_text(
    struct ToriRS_Api* api,
    char const* id,
    char const* text)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    assert(text);
    return api_panel_set_text(runtime->context, id, text)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static int
v2_panel_scroll(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_panel_scroll(runtime->context);
}

static enum ToriRS_Result
v2_panel_scroll_to(
    struct ToriRS_Api* api,
    int scroll)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_panel_scroll_to(runtime->context, scroll)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static enum ToriRS_Result
v2_panel_set_label(
    struct ToriRS_Api* api,
    char const* id,
    char const* label)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    assert(label);
    return api_panel_set_label(runtime->context, id, label)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static enum ToriRS_Result
v2_panel_set_value(
    struct ToriRS_Api* api,
    char const* id,
    int value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    return api_panel_set_value(runtime->context, id, value)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static enum ToriRS_Result
v2_panel_set_height(
    struct ToriRS_Api* api,
    char const* id,
    int preferred_height)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    return api_panel_set_height(
               runtime->context, id, preferred_height)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static enum ToriRS_Result
v2_panel_set_options(
    struct ToriRS_Api* api,
    char const* id,
    char const* value,
    struct ToriRS_SelectOption const* options,
    int option_count)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    assert(value);
    if( !v2_panel_options_valid(options, option_count) )
        return TORIRS_RESULT_INVALID;
    return plugin_v2_panel_set_options(
        runtime->context->host,
        runtime->context,
        id,
        value,
        options,
        option_count);
}

static void
v2_panel_redraw(
    struct ToriRS_Api* api,
    char const* id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
        api_panel_invalidate(runtime->context, id);
}

static enum ToriRS_Result
v2_panel_reidentify(
    struct ToriRS_Api* api,
    char const* id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(id);
    return api_panel_reidentify(runtime->context, id)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static int
v2_cache_varbit(
    struct ToriRS_Api* api,
    int id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_varbit(runtime->context, id);
}

static int
v2_cache_varp(
    struct ToriRS_Api* api,
    int id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_varp(runtime->context, id);
}

static bool
v2_cache_component_rect(
    struct ToriRS_Api* api,
    int component_id,
    struct ToriRS_Rect* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int x;
    int y;
    int width;
    int height;

    assert(out);
    if( false ||
        !api_component_rect(runtime->context, component_id, &x, &y, &width, &height) )
        return false;
    *out = (struct ToriRS_Rect){ x, y, width, height };
    return true;
}

static bool
v2_cache_invoke(
    struct ToriRS_Api* api,
    int component_id,
    int op)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    if( component_id < 0 || op < 0 || op > 10 )
        return false;
    return api_if_click(runtime->context, component_id, op) != 0;
}

static bool
v2_cache_named_id(
    struct ToriRS_Api* api,
    char const* kind,
    char const* name,
    int* out_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int id;

    assert(kind);
    assert(name);
    assert(out_id);
    id = api_cache_id(runtime->context, kind, name);
    if( id < 0 )
        return false;
    *out_id = id;
    return true;
}

static int
v2_cache_varc_int(
    struct ToriRS_Api* api,
    int id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    bool supported;
    return api_varc_int(runtime->context, id, &supported);
}

static bool
v2_cache_varc_str(
    struct ToriRS_Api* api,
    int id,
    char* out,
    size_t capacity,
    size_t* required)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    char const* value;
    size_t length;

    assert(required);
    if( capacity > 0 )
        assert(out);
    value = api_varc_str(runtime->context, id);
    if( !value )
    {
        *required = 0;
        return false;
    }
    length = strlen(value);
    *required = length + 1;
    if( capacity > 0 )
        (void)snprintf(out, capacity, "%s", value);
    return true;
}

static enum ToriRS_Result
v2_cache_set_varc_int(
    struct ToriRS_Api* api,
    int id,
    int value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_set_varc_int(runtime->context, id, value);
}

static enum ToriRS_Result
v2_cache_set_varc_str(
    struct ToriRS_Api* api,
    int id,
    char const* value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(value);
    return api_set_varc_str(runtime->context, id, value);
}

static enum ToriRS_AssetState
v2_cache_enum_def(
    struct ToriRS_Api* api,
    int id,
    struct ToriRS_EnumDef* out,
    struct ToriRS_EnumEntry* entries,
    int capacity)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_enum_def(runtime->context, id, out, entries, capacity);
}

static enum ToriRS_AssetState
v2_cache_npc_def(
    struct ToriRS_Api* api,
    int id,
    struct ToriRS_NpcDef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_npc_def(runtime->context, id, out);
}

static enum ToriRS_AssetState
v2_cache_loc_def(
    struct ToriRS_Api* api,
    int id,
    struct ToriRS_LocDef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_loc_def(runtime->context, id, out);
}

static enum ToriRS_AssetState
v2_cache_seq_def(
    struct ToriRS_Api* api,
    int id,
    struct ToriRS_SeqDef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_seq_def(runtime->context, id, out);
}

static enum ToriRS_Result
v2_cache_set_varbit(
    struct ToriRS_Api* api,
    int id,
    int value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_set_varbit(runtime->context, id, value);
}

static enum ToriRS_AssetState
v2_cache_sprite_image(
    struct ToriRS_Api* api,
    int sprite_id,
    int frame,
    struct ToriRS_ImageRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    struct ToriRS_PluginHost* host;
    uint32_t const* argb = NULL;
    int w = 0;
    int h = 0;
    int got;
    char name[TORIRS_PLUGIN_ASSET_NAME_MAX];

    assert(out);
    out->value = 0;
    host = runtime->context->host;
    assert(host);
    if( sprite_id < 0 || frame < 0 )
        return TORIRS_ASSET_INVALID;
    if( !host->engine.sprite_pixels )
        return TORIRS_ASSET_MISSING;
    got = host->engine.sprite_pixels(host->engine.user, sprite_id, frame, &argb, &w, &h);
    if( got == 0 )
        return TORIRS_ASSET_PENDING;
    if( got < 0 )
        return TORIRS_ASSET_MISSING;
    assert(argb);
    assert(w > 0);
    assert(h > 0);
    snprintf(name, sizeof(name), "cache-sprite-%d-%d", sprite_id, frame);
    return v2_assets_image_compose(api, name, w, h, argb, out);
}

static bool
v2_client_display_get(
    struct ToriRS_Api* api,
    int setting,
    int* out_value,
    int* out_min,
    int* out_max)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_display_setting(
               runtime->context, setting, out_value, out_min, out_max) != 0;
}

static enum ToriRS_Result
v2_client_display_set(
    struct ToriRS_Api* api,
    int setting,
    int value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_display_setting_set(runtime->context, setting, value)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static int
v2_client_feature_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_FeatureInfo* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return 1
               ? api_feature_next(runtime->context, iterator, out)
               : -1;
}

static bool
v2_client_feature_get(
    struct ToriRS_Api* api,
    char const* key,
    int* out_value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int value;
    assert(key);
    assert(out_value);
    value = api_feature_get(runtime->context, key);
    if( value == TORIRS_FEATURE_UNSET )
        return false;
    *out_value = value;
    return true;
}

static enum ToriRS_Result
v2_client_feature_set(
    struct ToriRS_Api* api,
    char const* key,
    int value)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(key);
    return api_feature_set(runtime->context, key, value)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_INVALID;
}

static int
v2_client_world_cycle(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return 1
               ? api_world_cycle(runtime->context)
               : 0;
}

static bool
v2_client_datestamp(
    struct ToriRS_Api* api,
    char* out,
    size_t out_size)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    if( out_size == 0 || out_size > INT_MAX )
        return false;
    return api_datestamp(
               runtime->context, out, (int)out_size) != 0;
}

static uint32_t
v2_client_setting_color(
    struct ToriRS_Api* api,
    int varp_id,
    uint32_t fallback)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return 1
               ? api_setting_color(runtime->context, varp_id, fallback)
               : fallback;
}

static bool
v2_client_memory_bytes(
    struct ToriRS_Api* api,
    uint64_t* out_bytes)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return plugin_v2_memory_bytes(
        runtime->context->host, runtime->context, out_bytes);
}

static void
v2_client_disable_self(
    struct ToriRS_Api* api,
    char const* reason)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(reason);
        api_disable_self(runtime->context, reason);
}

static enum ToriRS_Result
v2_client_open_url(
    struct ToriRS_Api* api,
    char const* url)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(url);
    return api_open_url(runtime->context, url);
}

static enum ToriRS_Result
v2_client_monitor_arm(
    struct ToriRS_Api* api,
    bool on)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_client_monitor_arm(runtime->context, on);
}

static void
v2_client_monitor(
    struct ToriRS_Api* api,
    struct ToriRS_ClientMonitor* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    api_client_monitor(runtime->context, out);
}

static int
v2_client_frame_history(
    struct ToriRS_Api* api,
    uint32_t* out_work_us,
    uint32_t* out_interval_us,
    int capacity)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_client_frame_history(runtime->context, out_work_us, out_interval_us, capacity);
}

static void
v2_client_telemetry(
    struct ToriRS_Api* api,
    struct ToriRS_Telemetry* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    api_client_telemetry(runtime->context, out);
}

static enum ToriRS_Result
v2_client_telemetry_set(
    struct ToriRS_Api* api,
    int source,
    bool on)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_client_telemetry_set(runtime->context, source, on);
}

static enum ToriRS_Result
v2_client_worldmap_jump(
    struct ToriRS_Api* api,
    int tile_x,
    int tile_z,
    int level)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_worldmap_jump(runtime->context, tile_x, tile_z, level);
}

/*
 * One skill, and whether the server has STATED it.
 *
 * The return value is unchanged and deliberately so: false for a skill with
 * no reading yet is what xp_orbs sizes its tables on ("before the server has
 * stated a single stat there is no table to size"), so answering true there
 * would seed every tracker with 25 fictional skills on the title screen. What
 * is new is that the OUT snapshot is filled on both false paths, and tells
 * them apart:
 *
 *   no such skill index -> zeroed, index -1, stated false
 *   stated, no reading  -> index and name, zero readings, stated false
 *   a real reading      -> everything, stated true (and returns true)
 *
 * @see ToriRS_SkillSnapshot::stated, RS_PlayerStats::last_seen_level.
 */
static bool
v2_game_skill(
    struct ToriRS_Api* api,
    int index,
    struct ToriRS_SkillSnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    struct ToriRS_SkillSnapshot snapshot;
    char const* name;
    uint32_t capacity;

    assert(out);
    capacity = out->struct_size;
    if( capacity < TORIRS_SKILL_SNAPSHOT_REQUIRED_SIZE )
        return false;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.struct_size = capacity < sizeof(snapshot) ? capacity : sizeof(snapshot);
    snapshot.index = -1;
    name = index >= 0 ? api_skill_name(runtime->context, index) : NULL;
    if( !name )
    {
        (void)v2_output_copy(out, capacity, &snapshot, sizeof(snapshot));
        return false;
    }
    snapshot.index = index;
    (void)snprintf(snapshot.name, sizeof(snapshot.name), "%s", name);
    if( !api_stat(
            runtime->context, index, &snapshot.current_level, &snapshot.base_level) ||
        !api_stat_xp(
            runtime->context,
            index,
            &snapshot.xp,
            &snapshot.level_xp,
            &snapshot.next_level_xp) )
    {
        /* The levels api_stat may have written are the fresh-account seed and
         * not a reading, so they go back to zero with the rest. */
        snapshot.current_level = 0;
        snapshot.base_level = 0;
        snapshot.xp = 0;
        snapshot.level_xp = 0;
        snapshot.next_level_xp = 0;
        (void)v2_output_copy(out, capacity, &snapshot, sizeof(snapshot));
        return false;
    }
    snapshot.stated = true;
    return v2_output_copy(out, capacity, &snapshot, sizeof(snapshot));
}

static enum ToriRS_Result
v2_game_chat_add(
    struct ToriRS_Api* api,
    int type,
    char const* sender,
    char const* text)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(sender);
    assert(text);
    return api_chat_add(runtime->context, type, sender, text);
}

static enum ToriRS_Result
v2_game_hint_arrow_tile(
    struct ToriRS_Api* api,
    int tile_x,
    int tile_z,
    int level)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    /* The client's arrow has no level to put this in: @see
     * ToriRS_GameApi::hint_arrow_tile. It is still the plugin's number, so a
     * level no map has is still bad input. */
    if( level < 0 || level > 3 )
        return TORIRS_RESULT_INVALID;
    return api_hint_arrow_set(runtime->context, TORIRS_HINT_ARROW_TILE, tile_x, tile_z);
}

static enum ToriRS_Result
v2_game_hint_arrow_npc(
    struct ToriRS_Api* api,
    int server_slot)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_hint_arrow_set(runtime->context, TORIRS_HINT_ARROW_NPC, server_slot, 0);
}

static enum ToriRS_Result
v2_game_hint_arrow_clear(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_hint_arrow_set(runtime->context, TORIRS_HINT_ARROW_NONE, 0, 0);
}

static bool
v2_game_hint_arrow(
    struct ToriRS_Api* api,
    struct ToriRS_HintArrowInfo* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_hint_arrow_get(runtime->context, out);
}

static enum ToriRS_Result
v2_game_sound(
    struct ToriRS_Api* api,
    int sound_id,
    int loops,
    int delay)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_sound(runtime->context, sound_id, loops, delay);
}

static int
v2_game_weight(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_weight(runtime->context);
}

static int
v2_game_world_types(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_world_types(runtime->context);
}

static int
v2_game_tick(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_tick(runtime->context);
}

static int
v2_game_run_energy(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return 1
               ? api_run_energy(runtime->context)
               : 0;
}

static int
v2_game_inventory_size(struct ToriRS_Api* api, int inventory)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return 1
               ? api_inv_size(runtime->context, inventory)
               : 0;
}

static bool
v2_game_inventory_slot(
    struct ToriRS_Api* api,
    int inventory,
    int slot,
    int* out_obj_id,
    int* out_count)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_inv_slot(
               runtime->context, inventory, slot, out_obj_id, out_count) != 0;
}

static int
v2_game_container_size(struct ToriRS_Api* api, int container_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_container_size(runtime->context, container_id);
}

static bool
v2_game_container_slot(
    struct ToriRS_Api* api,
    int container_id,
    int slot,
    int* out_obj_id,
    int* out_count)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_container_slot(
               runtime->context, container_id, slot, out_obj_id, out_count) != 0;
}

static int
v2_game_world_entity_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_WorldEntitySnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_world_entity_next(runtime->context, iterator, out);
}

static bool
v2_game_world_entity_to_main(
    struct ToriRS_Api* api,
    int id,
    int deck_fine_x,
    int deck_fine_z,
    int* out_fine_x,
    int* out_fine_z)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return api_world_entity_to_main(
               runtime->context, id, deck_fine_x, deck_fine_z, out_fine_x, out_fine_z) != 0;
}

static int
v2_game_world_entity_loc_next(
    struct ToriRS_Api* api,
    int id,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_world_entity_loc_next(runtime->context, id, iterator, out);
}

static bool
v2_game_item_info(
    struct ToriRS_Api* api,
    int obj_id,
    struct ToriRS_ItemInfo* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return api_obj_info(runtime->context, obj_id, out) != 0;
}

static enum ToriRS_AssetState
v2_game_item_image(
    struct ToriRS_Api* api,
    int obj_id,
    int count,
    int style,
    struct ToriRS_ImageRef* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    int image;
    uint64_t revision = 0;
    enum ToriRS_AssetState state;

    assert(out);
    out->value = 0;
    state = v2_asset_state_checked(plugin_v2_item_image(
        runtime->context->host,
        runtime->context,
        obj_id,
        count,
        style,
        &image,
        &revision));
    if( state != TORIRS_ASSET_PENDING && state != TORIRS_ASSET_READY )
        return state;
    if( image < 0 || revision == 0 )
        return state == TORIRS_ASSET_PENDING ? state : TORIRS_ASSET_ERROR;
    out->value = v2_resource_acquire_versioned(
        runtime->image_tokens,
        TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX,
        V2_RESOURCE_IMAGE,
        ((uint32_t)runtime->context->index),
        image,
        revision);
    return out->value ? state : TORIRS_ASSET_BUDGET;
}

static int
v2_game_highlight_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_HighlightItem* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return 1
               ? api_highlight_next(runtime->context, iterator, out)
               : -1;
}

static int
v2_game_loot_source_next(
    struct ToriRS_Api* api,
    int iterator,
    struct ToriRS_LootSource* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return 1
               ? api_loot_source_next(runtime->context, iterator, out)
               : -1;
}

static int
v2_game_loot_row_next(
    struct ToriRS_Api* api,
    int source_id,
    int iterator,
    struct ToriRS_LootRow* out)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(out);
    return 1
               ? api_loot_row_next(
                     runtime->context, source_id, iterator, out)
               : -1;
}

static char const*
v2_game_entity_part(
    struct ToriRS_Api* api,
    int kind,
    int a,
    int b,
    int c,
    int d,
    char* buffer,
    size_t capacity)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    if( !buffer || capacity == 0 || capacity > INT_MAX )
        return NULL;
    return api_entity_part(
        runtime->context, kind, a, b, c, d, buffer, (int)capacity);
}

static enum ToriRS_Result
v2_game_entity_look(
    struct ToriRS_Api* api,
    char const* part,
    struct ToriRS_EntityAppearance const* look)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(part);
    assert(look);
    return api_entity_look(runtime->context, part, look)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static enum ToriRS_Result
v2_game_entity_ops(
    struct ToriRS_Api* api,
    char const* part,
    int mode,
    char const* const* operations,
    int operation_count,
    uint32_t action_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    assert(part);
    return api_entity_ops(
               runtime->context,
               part,
               mode,
               operations,
               operation_count,
               action_id)
               ? TORIRS_RESULT_OK
               : TORIRS_RESULT_NOT_FOUND;
}

static uint64_t
v2_game_loot_revision(struct ToriRS_Api* api)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return plugin_v2_loot_revision(
        runtime->context->host, runtime->context);
}

static bool
v2_game_loot_source_clear(
    struct ToriRS_Api* api,
    int source_id)
{
    struct PluginV2Runtime* runtime = v2_runtime(api);
    return source_id >= 0 && plugin_v2_loot_source_clear(
        runtime->context->host, runtime->context, source_id);
}

static struct PluginV2DrawScope*
v2_draw_scope(struct ToriRS_Graphics* draw)
{
    struct PluginV2DrawScope* scope;

    assert(draw);
    scope = draw->implementation;
    assert(scope);
    assert(scope->active);
    assert(scope->runtime);
    return scope;
}

static int
v2_alpha(int alpha)
{
    if( alpha < 0 )
        return 0;
    if( alpha > 255 )
        return 255;
    return alpha;
}

static bool
v2_clip_rect(
    struct PluginV2DrawScope const* scope,
    struct ToriRS_Rect* rect)
{
    int64_t left;
    int64_t top;
    int64_t right;
    int64_t bottom;

    assert(scope);
    assert(rect);
    if( (int64_t)rect->x + scope->origin_x < INT_MIN ||
        (int64_t)rect->x + scope->origin_x > INT_MAX ||
        (int64_t)rect->y + scope->origin_y < INT_MIN ||
        (int64_t)rect->y + scope->origin_y > INT_MAX )
        return false;
    rect->x += scope->origin_x;
    rect->y += scope->origin_y;
    if( rect->width <= 0 || rect->height <= 0 )
        return false;
    if( !scope->clip_active )
        return true;
    left = rect->x > scope->clip.x ? rect->x : scope->clip.x;
    top = rect->y > scope->clip.y ? rect->y : scope->clip.y;
    right = (int64_t)rect->x + rect->width;
    if( right > (int64_t)scope->clip.x + scope->clip.width )
        right = (int64_t)scope->clip.x + scope->clip.width;
    bottom = (int64_t)rect->y + rect->height;
    if( bottom > (int64_t)scope->clip.y + scope->clip.height )
        bottom = (int64_t)scope->clip.y + scope->clip.height;
    if( right <= left || bottom <= top )
        return false;
    *rect = (struct ToriRS_Rect){ (int)left, (int)top, (int)(right - left), (int)(bottom - top) };
    return true;
}

static bool
v2_clip_line(
    struct PluginV2DrawScope const* scope,
    int* x0,
    int* y0,
    int* x1,
    int* y1)
{
    double t0 = 0.0;
    double t1 = 1.0;
    double dx;
    double dy;
    double p[4];
    double q[4];
    int original_x;
    int original_y;

    assert(scope);
    if( (int64_t)*x0 + scope->origin_x < INT_MIN ||
        (int64_t)*x0 + scope->origin_x > INT_MAX ||
        (int64_t)*x1 + scope->origin_x < INT_MIN ||
        (int64_t)*x1 + scope->origin_x > INT_MAX ||
        (int64_t)*y0 + scope->origin_y < INT_MIN ||
        (int64_t)*y0 + scope->origin_y > INT_MAX ||
        (int64_t)*y1 + scope->origin_y < INT_MIN ||
        (int64_t)*y1 + scope->origin_y > INT_MAX )
        return false;
    *x0 += scope->origin_x;
    *x1 += scope->origin_x;
    *y0 += scope->origin_y;
    *y1 += scope->origin_y;
    dx = (double)*x1 - *x0;
    dy = (double)*y1 - *y0;
    p[0] = -dx;
    p[1] = dx;
    p[2] = -dy;
    p[3] = dy;
    q[0] = (double)*x0 - scope->clip.x;
    q[1] = (double)scope->clip.x + scope->clip.width - *x0;
    q[2] = (double)*y0 - scope->clip.y;
    q[3] = (double)scope->clip.y + scope->clip.height - *y0;
    original_x = *x0;
    original_y = *y0;
    if( !scope->clip_active )
        return true;
    if( scope->clip.width <= 0 || scope->clip.height <= 0 )
        return false;
    for( int i = 0; i < 4; i++ )
    {
        if( p[i] == 0.0 )
        {
            if( q[i] < 0.0 )
                return false;
            continue;
        }
        double const ratio = q[i] / p[i];
        if( p[i] < 0.0 )
        {
            if( ratio > t1 )
                return false;
            if( ratio > t0 )
                t0 = ratio;
        }
        else
        {
            if( ratio < t0 )
                return false;
            if( ratio < t1 )
                t1 = ratio;
        }
    }
    *x0 = original_x + (int)(dx * t0);
    *y0 = original_y + (int)(dy * t0);
    *x1 = original_x + (int)(dx * t1);
    *y1 = original_y + (int)(dy * t1);
    return true;
}

static void
v2_builder_rect(
    struct ToriRS_Graphics* draw,
    struct ToriRS_Rect rect,
    uint32_t rgb,
    int alpha)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    if( v2_clip_rect(scope, &rect) )
        api_draw_rect(
            scope->runtime->context,
            scope->surface_token,
            rect.x,
            rect.y,
            rect.width,
            rect.height,
            rgb,
            v2_alpha(alpha));
}

static void
v2_builder_line(
    struct ToriRS_Graphics* draw,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb,
    int alpha)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    /* The low-level line renderer has no alpha channel. Fully transparent is
     * a no-op; every visible alpha uses its exact geometry and colour. */
    if( v2_alpha(alpha) > 0 && v2_clip_line(scope, &x0, &y0, &x1, &y1) )
        api_draw_line(scope->runtime->context, scope->surface_token, x0, y0, x1, y1, rgb);
}

static void
v2_builder_text(
    struct ToriRS_Graphics* draw,
    int x,
    int y,
    char const* text,
    uint32_t rgb)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(text);
    if( (int64_t)x + scope->origin_x < INT_MIN ||
        (int64_t)x + scope->origin_x > INT_MAX ||
        (int64_t)y + scope->origin_y < INT_MIN ||
        (int64_t)y + scope->origin_y > INT_MAX )
        return;
    x += scope->origin_x;
    y += scope->origin_y;
    if( scope->clip_active &&
        (x < scope->clip.x || y < scope->clip.y ||
         x >= scope->clip.x + scope->clip.width || y >= scope->clip.y + scope->clip.height) )
        return;
    api_draw_text(scope->runtime->context, scope->surface_token, x, y, text, rgb);
}

static void
v2_builder_image(
    struct ToriRS_Graphics* draw,
    struct ToriRS_ImageRef image,
    int x,
    int y,
    int alpha)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    int const opaque_alpha = v2_alpha(alpha);
    int const image_slot = plugin_v2_runtime_image_slot(scope->runtime, image);

    if( image_slot < 0 || opaque_alpha == 0 ||
        (int64_t)x + scope->origin_x < INT_MIN ||
        (int64_t)x + scope->origin_x > INT_MAX ||
        (int64_t)y + scope->origin_y < INT_MIN ||
        (int64_t)y + scope->origin_y > INT_MAX )
        return;
    x += scope->origin_x;
    y += scope->origin_y;
    api_draw_image(
        scope->runtime->context,
        scope->surface_token,
        image_slot,
        x,
        y,
        scope->clip_active ? scope->clip.x : 0,
        scope->clip_active ? scope->clip.y : 0,
        scope->clip_active ? scope->clip.width : 0,
        scope->clip_active ? scope->clip.height : 0,
        255 - opaque_alpha);
}

static void
v2_builder_image_clip(
    struct ToriRS_Graphics* draw,
    struct ToriRS_ImageRef image,
    int x,
    int y,
    struct ToriRS_Rect clip,
    int alpha)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    int const opaque_alpha = v2_alpha(alpha);
    int const image_slot = plugin_v2_runtime_image_slot(scope->runtime, image);

    if( image_slot < 0 || opaque_alpha == 0 ||
        (int64_t)x + scope->origin_x < INT_MIN ||
        (int64_t)x + scope->origin_x > INT_MAX ||
        (int64_t)y + scope->origin_y < INT_MIN ||
        (int64_t)y + scope->origin_y > INT_MAX || !v2_clip_rect(scope, &clip) )
        return;
    x += scope->origin_x;
    y += scope->origin_y;
    api_draw_image(
        scope->runtime->context,
        scope->surface_token,
        image_slot,
        x,
        y,
        clip.x,
        clip.y,
        clip.width,
        clip.height,
        255 - opaque_alpha);
}

static enum ToriRS_Result
v2_builder_world_tile(
    struct ToriRS_Graphics* draw,
    int tile_x,
    int tile_z,
    int level,
    uint32_t fill_rgb,
    uint32_t outline_rgb,
    int outline_width,
    int alpha,
    int depth)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    /* The host's answer, not a constant. This returned OK unconditionally for
     * as long as it existed, which made the frame allotment a silent truncation
     * for every tile overlay in the tree. */
    return api_draw_tile(
        scope->runtime->context,
        scope->surface_token,
        tile_x,
        tile_z,
        level,
        outline_rgb,
        outline_width,
        fill_rgb,
        v2_alpha(alpha),
        depth);
}

static enum ToriRS_Result
v2_builder_world_hull(
    struct ToriRS_Graphics* draw,
    int element_id,
    uint32_t rgb,
    int alpha,
    int shape)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    if( shape != TORIRS_HULL_BOUNDS && shape != TORIRS_HULL_MESH )
        return TORIRS_RESULT_INVALID;
    /* The host's answer, not OK-regardless. BUDGET says the frame's allotment
     * ran out; CONFLICT says another plugin holds this entity's APPEARANCE.
     * Returning OK over either is what made a dropped outline invisible to
     * the plugin that asked for it. */
    return api_draw_hull(
        scope->runtime->context, scope->surface_token, element_id, rgb, v2_alpha(alpha), shape);
}

static bool
v2_builder_context(
    struct ToriRS_Graphics* draw,
    struct ToriRS_DrawContext* out)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    struct ToriRS_DrawContext snapshot;
    uint32_t capacity;

    assert(out);
    capacity = out->struct_size;
    if( !scope->context_valid || capacity < sizeof(uint32_t) )
        return false;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.struct_size = capacity < sizeof(snapshot) ? capacity : sizeof(snapshot);
    snapshot.bounds = scope->local_bounds;
    snapshot.clip = scope->local_clip;
    return v2_output_copy(out, capacity, &snapshot, sizeof(snapshot));
}

/*
 * Sutherland-Hodgman against one edge of the clip box. Per edge the output is
 * at most one and a half times the input (each inside vertex, plus one entry
 * point per run of outside vertices), so four edges stay within
 * V2_POLYGON_CLIP_CAP of TORIRS_DRAW_POLYGON_POINTS_MAX input points.
 */
enum
{
    V2_POLYGON_CLIP_CAP = TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX,
};

static int
v2_polygon_clip_edge(
    int64_t const* in_x,
    int64_t const* in_y,
    int count,
    int axis,
    int64_t bound,
    bool keep_above,
    int64_t* out_x,
    int64_t* out_y)
{
    int out = 0;

    assert(in_x);
    assert(in_y);
    assert(out_x);
    assert(out_y);
    for( int i = 0; i < count; i++ )
    {
        int const j = (i + 1) % count;
        int64_t const a = axis == 0 ? in_x[i] : in_y[i];
        int64_t const b = axis == 0 ? in_x[j] : in_y[j];
        bool const a_in = keep_above ? a >= bound : a <= bound;
        bool const b_in = keep_above ? b >= bound : b <= bound;

        if( a_in != b_in )
        {
            /* The crossing, on the clip line itself. Integer pixels in,
             * integer pixels out: the remainder is below a pixel. */
            int64_t const t_num = bound - a;
            int64_t const t_den = b - a;
            assert(out < V2_POLYGON_CLIP_CAP);
            if( axis == 0 )
            {
                out_x[out] = bound;
                out_y[out] = in_y[i] + (in_y[j] - in_y[i]) * t_num / t_den;
            }
            else
            {
                out_x[out] = in_x[i] + (in_x[j] - in_x[i]) * t_num / t_den;
                out_y[out] = bound;
            }
            out++;
        }
        if( b_in )
        {
            assert(out < V2_POLYGON_CLIP_CAP);
            out_x[out] = in_x[j];
            out_y[out] = in_y[j];
            out++;
        }
    }
    return out;
}

/* Pixel scratch for the clip, off the stack because a callback may hold 256
 * points and the four ping-pong buffers are 48 KB: too much for a stack that
 * the web lane also runs on. Made by the first polygon drawn and kept (one
 * every frame is normal), so a process that never draws one carries none;
 * PluginHost_Free ends it. Drawing is single-threaded (one frame loop). */
struct V2PolygonScratch
{
    int64_t clip[4][V2_POLYGON_CLIP_CAP];
    int out[2][V2_POLYGON_CLIP_CAP];
};
static struct V2PolygonScratch* g_v2_polygon;

static void
plugin_v2_polygon_scratch_free(void)
{
    ToriMem_Free(ToriMem_Plugins(), g_v2_polygon);
    g_v2_polygon = NULL;
}

static enum ToriRS_Result
v2_builder_polygon(
    struct ToriRS_Graphics* draw,
    int const* xs,
    int const* ys,
    int count,
    uint32_t fill_rgb,
    int fill_alpha,
    uint32_t outline_rgb,
    int outline_width)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    struct V2PolygonScratch* const s =
        g_v2_polygon ? g_v2_polygon
                     : (g_v2_polygon = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*g_v2_polygon)));
    int64_t* ax;
    int64_t* ay;
    int64_t* bx;
    int64_t* by;
    int* px;
    int* py;
    int const wash = v2_alpha(fill_alpha);
    int const border = outline_width < 0 ? 0 : outline_width;
    bool inside = true;
    int n = count;
    enum ToriRS_Result result = TORIRS_RESULT_OK;

    assert(s);
    assert(xs);
    assert(ys);
    assert(count > 0);
    assert(count <= TORIRS_DRAW_POLYGON_POINTS_MAX);
    ax = s->clip[0];
    ay = s->clip[1];
    bx = s->clip[2];
    by = s->clip[3];
    px = s->out[0];
    py = s->out[1];

    for( int i = 0; i < count; i++ )
    {
        ax[i] = (int64_t)xs[i] + scope->origin_x;
        ay[i] = (int64_t)ys[i] + scope->origin_y;
        if( ax[i] < INT_MIN || ax[i] > INT_MAX || ay[i] < INT_MIN || ay[i] > INT_MAX )
            return TORIRS_RESULT_INVALID;
        if( scope->clip_active &&
            (ax[i] < scope->clip.x || ay[i] < scope->clip.y ||
             ax[i] >= (int64_t)scope->clip.x + scope->clip.width ||
             ay[i] >= (int64_t)scope->clip.y + scope->clip.height) )
            inside = false;
    }
    if( wash == 0 && border == 0 )
        return TORIRS_RESULT_OK;
    if( scope->clip_active && (scope->clip.width <= 0 || scope->clip.height <= 0) )
        return TORIRS_RESULT_OK;

    /* The common case -- every vertex already on the surface -- is one call
     * carrying both parts, so the border stays one closed outline. */
    if( inside )
    {
        for( int i = 0; i < count; i++ )
        {
            px[i] = (int)ax[i];
            py[i] = (int)ay[i];
        }
        return api_draw_polygon(
            scope->runtime->context,
            scope->surface_token,
            px,
            py,
            count,
            fill_rgb,
            wash,
            outline_rgb,
            border);
    }

    /* Otherwise the two parts clip differently: the wash is the polygon cut to
     * the box, but the border is the polygon's own EDGES cut to the box --
     * the edges the cut introduces along the box are not the shape's, and
     * outlining them would draw a frame nobody asked for. */
    if( wash > 0 && count >= 3 )
    {
        int64_t const left = scope->clip.x;
        int64_t const top = scope->clip.y;
        int64_t const right = (int64_t)scope->clip.x + scope->clip.width - 1;
        int64_t const bottom = (int64_t)scope->clip.y + scope->clip.height - 1;

        n = v2_polygon_clip_edge(ax, ay, n, 0, left, true, bx, by);
        if( n > 0 )
            n = v2_polygon_clip_edge(bx, by, n, 0, right, false, ax, ay);
        if( n > 0 )
            n = v2_polygon_clip_edge(ax, ay, n, 1, top, true, bx, by);
        if( n > 0 )
            n = v2_polygon_clip_edge(bx, by, n, 1, bottom, false, ax, ay);
        if( n >= 3 )
        {
            /* Clipping adds vertices along the box edges -- the engine's cap
             * is the clip's own bound, so nothing is thinned -- and can repeat
             * one where the cut passes through a vertex; repeats are dropped. */
            int kept = 0;
            for( int i = 0; i < n; i++ )
            {
                if( kept > 0 && px[kept - 1] == (int)ax[i] && py[kept - 1] == (int)ay[i] )
                    continue;
                px[kept] = (int)ax[i];
                py[kept] = (int)ay[i];
                kept++;
            }
            assert(kept <= TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX);
            if( kept >= 3 )
                result = api_draw_polygon(
                    scope->runtime->context,
                    scope->surface_token,
                    px,
                    py,
                    kept,
                    fill_rgb,
                    wash,
                    outline_rgb,
                    0);
        }
    }
    if( border > 0 && result == TORIRS_RESULT_OK )
    {
        int const edges = count < 2 ? 0 : count == 2 ? 1 : count;
        for( int i = 0; i < edges && result == TORIRS_RESULT_OK; i++ )
        {
            int const j = (i + 1) % count;
            int x0 = xs[i];
            int y0 = ys[i];
            int x1 = xs[j];
            int y1 = ys[j];
            int seg_x[2];
            int seg_y[2];

            if( !v2_clip_line(scope, &x0, &y0, &x1, &y1) )
                continue;
            seg_x[0] = x0;
            seg_y[0] = y0;
            seg_x[1] = x1;
            seg_y[1] = y1;
            result = api_draw_polygon(
                scope->runtime->context,
                scope->surface_token,
                seg_x,
                seg_y,
                2,
                fill_rgb,
                0,
                outline_rgb,
                border);
        }
    }
    return result;
}

static int
v2_builder_text_width(
    struct ToriRS_Graphics* draw,
    char const* text)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(text);
    return api_text_width(scope->runtime->context, text);
}

static int
v2_builder_text_height(struct ToriRS_Graphics* draw)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);
    return api_text_height(scope->runtime->context);
}

/* Every answer below is a canvas pixel from the engine, handed back in the
 * callback's own coordinates so it can go straight into rect/line/polygon. */
static bool
v2_builder_project(
    struct ToriRS_Graphics* draw,
    int fine_x,
    int fine_z,
    int height,
    int* out_x,
    int* out_y)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(out_x);
    assert(out_y);
    if( !api_project(scope->runtime->context, fine_x, fine_z, height, out_x, out_y) )
        return false;
    *out_x -= scope->origin_x;
    *out_y -= scope->origin_y;
    return true;
}

static bool
v2_builder_minimap_project(
    struct ToriRS_Graphics* draw,
    int fine_x,
    int fine_z,
    int* out_x,
    int* out_y)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(out_x);
    assert(out_y);
    if( !api_minimap_project(scope->runtime->context, fine_x, fine_z, out_x, out_y) )
        return false;
    *out_x -= scope->origin_x;
    *out_y -= scope->origin_y;
    return true;
}

static bool
v2_builder_minimap_bounds(
    struct ToriRS_Graphics* draw,
    struct ToriRS_MinimapBounds* out)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(out);
    if( !api_minimap_bounds(scope->runtime->context, out) )
        return false;
    out->box.x -= scope->origin_x;
    out->box.y -= scope->origin_y;
    out->centre_x -= scope->origin_x;
    out->centre_y -= scope->origin_y;
    return true;
}

static bool
v2_builder_worldmap_project(
    struct ToriRS_Graphics* draw,
    int tile_x,
    int tile_z,
    int level,
    int* out_x,
    int* out_y)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(out_x);
    assert(out_y);
    if( !api_worldmap_project(scope->runtime->context, tile_x, tile_z, level, out_x, out_y) )
        return false;
    *out_x -= scope->origin_x;
    *out_y -= scope->origin_y;
    return true;
}

static bool
v2_builder_worldmap_bounds(
    struct ToriRS_Graphics* draw,
    struct ToriRS_Rect* out)
{
    struct PluginV2DrawScope* scope = v2_draw_scope(draw);

    assert(out);
    if( !api_worldmap_bounds(scope->runtime->context, out) )
        return false;
    out->x -= scope->origin_x;
    out->y -= scope->origin_y;
    return true;
}

void
plugin_v2_runtime_draw_begin(
    struct PluginV2Runtime* runtime,
    void* surface_token,
    struct PluginV2DrawScope* scope,
    struct ToriRS_Graphics* out)
{
    assert(runtime);
    assert(surface_token);
    assert(scope);
    assert(out);
    memset(scope, 0, sizeof(*scope));
    scope->runtime = runtime;
    scope->surface_token = surface_token;
    scope->active = true;
    *out = (struct ToriRS_Graphics){
        .struct_size = sizeof(*out),
        .implementation = scope,
        .rect = v2_builder_rect,
        .line = v2_builder_line,
        .text = v2_builder_text,
        .image = v2_builder_image,
        .world_tile = v2_builder_world_tile,
        .world_hull = v2_builder_world_hull,
        .image_clip = v2_builder_image_clip,
        .context = v2_builder_context,
        .polygon = v2_builder_polygon,
        .text_width = v2_builder_text_width,
        .text_height = v2_builder_text_height,
        .project = v2_builder_project,
        .minimap_project = v2_builder_minimap_project,
        .minimap_bounds = v2_builder_minimap_bounds,
        .worldmap_project = v2_builder_worldmap_project,
        .worldmap_bounds = v2_builder_worldmap_bounds,
    };
}

void
plugin_v2_runtime_draw_end(
    struct PluginV2DrawScope* scope,
    struct ToriRS_Graphics* builder)
{
    assert(scope);
    assert(builder);
    assert(scope->active);
    assert(builder->implementation == scope);
    scope->active = false;
    builder->implementation = NULL;
}

void
plugin_v2_runtime_draw_region(
    struct PluginV2DrawScope* scope,
    struct ToriRS_Rect region)
{
    assert(scope);
    assert(scope->active);
    scope->context_valid = region.width > 0 && region.height > 0;
    if( !scope->context_valid )
        return;
    scope->origin_x = region.x;
    scope->origin_y = region.y;
    scope->local_bounds = (struct ToriRS_Rect){ 0, 0, region.width, region.height };
    scope->local_clip = scope->local_bounds;
    scope->clip_active = true;
    scope->clip = region;
}

static struct PluginV2PanelScope*
v2_panel_scope(struct ToriRS_PanelBuilder* panel)
{
    struct PluginV2PanelScope* scope;

    assert(panel);
    scope = panel->implementation;
    assert(scope);
    assert(scope->active);
    assert(scope->runtime);
    return scope;
}

static void
v2_panel_generated_id(
    struct PluginV2PanelScope* scope,
    char const* kind,
    char* out,
    size_t out_size)
{
    assert(scope);
    assert(kind);
    assert(out);
    assert(out_size > 0);
    (void)snprintf(out, out_size, "_v2_%s_%d", kind, scope->generated_id++);
}

static void
v2_builder_heading(
    struct ToriRS_PanelBuilder* panel,
    char const* text)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);
    char id[TORIRS_PLUGIN_WIDGET_ID_MAX];

    assert(text);
    v2_panel_generated_id(scope, "heading", id, sizeof(id));
        (void)api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_SECTION, id, text);
}

static void
v2_builder_paragraph(
    struct ToriRS_PanelBuilder* panel,
    char const* text)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);
    char id[TORIRS_PLUGIN_WIDGET_ID_MAX];

    assert(text);
    v2_panel_generated_id(scope, "paragraph", id, sizeof(id));
        (void)api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_PARAGRAPH, id, text);
}

static void
v2_builder_toggle(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* label,
    bool value)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    if( api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_TOGGLE, id, label) )
        (void)api_panel_set_value(scope->runtime->context, id, value ? 1 : 0);
}

static bool
v2_panel_options_valid(
    struct ToriRS_SelectOption const* options,
    int option_count)
{
    if( option_count < 0 || option_count > 128 || (option_count > 0 && !options) )
        return false;
    for( int i = 0; i < option_count; i++ )
    {
        if( options[i].struct_size < TORIRS_SELECT_OPTION_REQUIRED_SIZE || !options[i].value ||
            !options[i].value[0] || !options[i].label )
            return false;
        for( int j = 0; j < i; j++ )
            if( strcmp(options[i].value, options[j].value) == 0 )
                return false;
    }
    return true;
}

static void
v2_builder_select(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* label,
    char const* value,
    struct ToriRS_SelectOption const* options,
    int option_count)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);
    struct PluginV2Runtime* runtime = scope->runtime;
    assert(id);
    assert(value);
    if( !v2_panel_options_valid(options, option_count) )
        return;
    plugin_v2_panel_select(
        runtime->context->host,
        runtime->context,
        id,
        label,
        value,
        options,
        option_count);
}

static void
v2_builder_button(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* label,
    bool enabled)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    if( api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_BUTTON, id, label) )
        (void)api_panel_set_value(scope->runtime->context, id, enabled ? 1 : 0);
}

static void
v2_builder_custom(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    int preferred_height)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    if( api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_CUSTOM, id, NULL) )
        (void)api_panel_set_height(
            scope->runtime->context, id, preferred_height);
}

static void
v2_builder_label(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* text)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    assert(text);
    if( api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_LABEL, id, NULL) )
        (void)api_panel_set_text(
            scope->runtime->context, id, text);
}

static void
v2_builder_key_value(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* label,
    char const* value)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    assert(label);
    assert(value);
    if( api_panel_widget(
            scope->runtime->context, TORIRS_PANEL_WIDGET_KEY_VALUE, id, label) )
        (void)api_panel_set_text(
            scope->runtime->context, id, value);
}

static enum ToriRS_Result
v2_builder_node(
    struct ToriRS_PanelBuilder* panel,
    struct ToriRS_PanelNode const* node)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);
    int kind = -1;

    assert(node);
    if( node->struct_size < TORIRS_PANEL_NODE_REQUIRED_SIZE || !node->id ||
        !node->id[0] || node->kind < TORIRS_PANEL_HEADING ||
        node->kind > TORIRS_PANEL_ACTION_ROW )
        return TORIRS_RESULT_INVALID;
    switch( node->kind )
    {
    case TORIRS_PANEL_HEADING: kind = TORIRS_PANEL_WIDGET_SECTION; break;
    case TORIRS_PANEL_PARAGRAPH: kind = TORIRS_PANEL_WIDGET_PARAGRAPH; break;
    case TORIRS_PANEL_LABEL: kind = TORIRS_PANEL_WIDGET_LABEL; break;
    case TORIRS_PANEL_KEY_VALUE: kind = TORIRS_PANEL_WIDGET_KEY_VALUE; break;
    case TORIRS_PANEL_TOGGLE: kind = TORIRS_PANEL_WIDGET_TOGGLE; break;
    case TORIRS_PANEL_INPUT: kind = TORIRS_PANEL_WIDGET_INPUT; break;
    case TORIRS_PANEL_TEXTAREA: kind = TORIRS_PANEL_WIDGET_TEXTAREA; break;
    case TORIRS_PANEL_SELECT: kind = TORIRS_PANEL_WIDGET_DROPDOWN; break;
    case TORIRS_PANEL_BUTTON: kind = TORIRS_PANEL_WIDGET_BUTTON; break;
    case TORIRS_PANEL_SEPARATOR: kind = TORIRS_PANEL_WIDGET_SEPARATOR; break;
    case TORIRS_PANEL_PROGRESS: kind = TORIRS_PANEL_WIDGET_PROGRESS; break;
    case TORIRS_PANEL_ERROR: kind = TORIRS_PANEL_WIDGET_ERROR; break;
    case TORIRS_PANEL_LIST_ROW: kind = TORIRS_PANEL_WIDGET_LIST_ROW; break;
    case TORIRS_PANEL_CUSTOM: kind = TORIRS_PANEL_WIDGET_CUSTOM; break;
    case TORIRS_PANEL_ACTION_ROW: kind = TORIRS_PANEL_WIDGET_ACTION_ROW; break;
    default: return TORIRS_RESULT_INVALID;
    }
    if( node->kind == TORIRS_PANEL_SELECT )
    {
        if( !node->text || !v2_panel_options_valid(node->options, node->option_count) )
            return TORIRS_RESULT_INVALID;
        plugin_v2_panel_select(
            scope->runtime->context->host,
            scope->runtime->context,
            node->id,
            node->label,
            node->text,
            node->options,
            node->option_count);
        return TORIRS_RESULT_OK;
    }
    if( false ||
        !api_panel_widget(scope->runtime->context, kind, node->id, node->label) )
        return TORIRS_RESULT_BUDGET;
    {
        if( node->text )
            (void)api_panel_set_text(
                scope->runtime->context, node->id, node->text);
        if( (node->kind == TORIRS_PANEL_TOGGLE ||
             node->kind == TORIRS_PANEL_PROGRESS ||
             node->kind == TORIRS_PANEL_LIST_ROW ||
             node->kind == TORIRS_PANEL_BUTTON) )
            (void)api_panel_set_value(
                scope->runtime->context, node->id, node->value);
        if( (node->kind == TORIRS_PANEL_CUSTOM ||
             node->kind == TORIRS_PANEL_TEXTAREA) )
            (void)api_panel_set_height(
                scope->runtime->context, node->id, node->preferred_height);
    }
    return TORIRS_RESULT_OK;
}

static void
v2_builder_action_row(
    struct ToriRS_PanelBuilder* panel,
    char const* id,
    char const* label,
    char const* text)
{
    struct PluginV2PanelScope* scope = v2_panel_scope(panel);

    assert(id);
    if( api_panel_widget(
            scope->runtime->context,
            TORIRS_PANEL_WIDGET_ACTION_ROW,
            id,
            label) )
        (void)api_panel_set_text(
            scope->runtime->context, id, text ? text : "");
}

void
plugin_v2_runtime_panel_begin(
    struct PluginV2Runtime* runtime,
    struct PluginV2PanelScope* scope,
    struct ToriRS_PanelBuilder* out)
{
    assert(runtime);
    assert(scope);
    assert(out);
    memset(scope, 0, sizeof(*scope));
    scope->runtime = runtime;
    scope->active = true;
    *out = (struct ToriRS_PanelBuilder){
        .struct_size = sizeof(*out),
        .implementation = scope,
        .heading = v2_builder_heading,
        .paragraph = v2_builder_paragraph,
        .toggle = v2_builder_toggle,
        .select = v2_builder_select,
        .button = v2_builder_button,
        .custom = v2_builder_custom,
        .label = v2_builder_label,
        .key_value = v2_builder_key_value,
        .node = v2_builder_node,
        .action_row = v2_builder_action_row,
    };
}

void
plugin_v2_runtime_panel_end(
    struct PluginV2PanelScope* scope,
    struct ToriRS_PanelBuilder* builder)
{
    assert(scope);
    assert(builder);
    assert(scope->active);
    assert(builder->implementation == scope);
    scope->active = false;
    builder->implementation = NULL;
}

static enum ToriRS_ContractResult script_access(void* user,struct ToriRS_ScriptRef ref,
    struct PluginScriptStack const** out)
{
    struct PluginV2Runtime* runtime=user;
    struct PluginContext* ctx=runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->tearing_down || ctx->host->dispatching!=ctx->index ||
        !plugin_ev_is_in_script(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( !ref.token || ref.token!=ctx->host->script_ref.token || !ctx->host->script_stack )
        return TORIRS_CONTRACT_STALE_REFERENCE;
    *out=ctx->host->script_stack;return TORIRS_CONTRACT_OK;
}
static bool script_available(void* user)
{
    struct PluginV2Runtime* runtime=user;
    struct ToriRS_PluginHost* host=runtime->context->host;
    return host->engine.capability && host->engine.capability(host->engine.user,"scripts.callbacks");
}
static enum ToriRS_ContractResult script_invalidate(void* user,char const* name)
{
    struct PluginV2Runtime* runtime=user;
    struct PluginContext* ctx=runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->host->dispatching!=ctx->index ||
        plugin_ev_is_draw(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( !name || !*name ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    return ctx->host->engine.script_invalidate && ctx->host->engine.script_invalidate(ctx->host->engine.user,name)
        ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_UNAVAILABLE;
}
static enum ToriRS_ContractResult script_counts(void* u,struct ToriRS_ScriptRef ref,size_t* ints,size_t* strings)
{
    if( !ints || !strings ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginScriptStack const* stack;
    enum ToriRS_ContractResult result=script_access(u,ref,&stack);
    if( result!=TORIRS_CONTRACT_OK ) return result;
    *ints=stack->int_count;*strings=stack->string_count;return TORIRS_CONTRACT_OK;
}
static enum ToriRS_ContractResult script_get_int(void* u,struct ToriRS_ScriptRef ref,size_t index,int32_t* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginScriptStack const* stack;
    enum ToriRS_ContractResult result=script_access(u,ref,&stack);
    if( result!=TORIRS_CONTRACT_OK ) return result;
    if( index>=stack->int_count ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out=stack->get_int(stack->user,index);return TORIRS_CONTRACT_OK;
}
static enum ToriRS_ContractResult script_set_int(void* u,struct ToriRS_ScriptRef ref,size_t index,int32_t value)
{
    struct PluginScriptStack const* stack;
    enum ToriRS_ContractResult result=script_access(u,ref,&stack);
    if( result!=TORIRS_CONTRACT_OK ) return result;
    if( index>=stack->int_count ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( index>=64 || !(stack->writable_ints & (UINT64_C(1)<<index)) ) return TORIRS_CONTRACT_NATIVE_BLOCKED;
    stack->set_int(stack->user,index,value);return TORIRS_CONTRACT_OK;
}
static enum ToriRS_ContractResult script_get_string(void* u,struct ToriRS_ScriptRef ref,size_t index,
    char* out,size_t capacity,size_t* required)
{
    if( !required || (capacity && !out) ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginScriptStack const* stack;
    enum ToriRS_ContractResult result=script_access(u,ref,&stack);
    if( result!=TORIRS_CONTRACT_OK ) return result;
    if( index>=stack->string_count ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    char const* value=stack->get_string(stack->user,index);
    if( !value ) value="";
    *required=strlen(value)+1;
    if( capacity ) snprintf(out,capacity,"%s",value);
    return capacity<*required ? TORIRS_CONTRACT_BUDGET_EXCEEDED : TORIRS_CONTRACT_OK;
}
static enum ToriRS_ContractResult script_set_string(void* u,struct ToriRS_ScriptRef ref,size_t index,char const* value)
{
    if( !value || strlen(value)>16384 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginScriptStack const* stack;
    enum ToriRS_ContractResult result=script_access(u,ref,&stack);
    if( result!=TORIRS_CONTRACT_OK ) return result;
    if( index>=stack->string_count ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( index>=64 || !(stack->writable_strings & (UINT64_C(1)<<index)) ) return TORIRS_CONTRACT_NATIVE_BLOCKED;
    return stack->set_string(stack->user,index,value) ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_FAILED;
}
static enum ToriRS_ContractResult script_run(void* u,int32_t script_id,struct ToriRS_ScriptArg const* args,
    size_t arg_count,struct ToriRS_ScriptResult* out)
{
    struct PluginV2Runtime* runtime=u;
    assert(runtime);
    assert(runtime->context);
    assert(out);
    if( arg_count>0 ) assert(args);
    return api_script_run(runtime->context,script_id,args,arg_count,out);
}

static enum ToriRS_ContractResult script_watch(void* u,int32_t script_id,bool on)
{
    struct PluginV2Runtime* runtime=u;
    assert(runtime);
    assert(runtime->context);
    return api_script_watch(runtime->context,script_id,on);
}

static enum ToriRS_ContractResult
plugin_widget_request(void* user, struct PluginWidgetRequest* request)
{
    struct PluginV2Runtime* runtime = user;
    struct PluginContext* ctx = runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->host->dispatching != ctx->index )
        return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( request->kind == PLUGIN_WIDGET_INVOKE && (ctx->tearing_down ||
        plugin_ev_is_in_script(ctx->host->dispatch_event)) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( (request->kind == PLUGIN_WIDGET_CREATE_TEXT || request->kind == PLUGIN_WIDGET_CREATE_ITEM ||
         request->kind == PLUGIN_WIDGET_CREATE_RECT || request->kind == PLUGIN_WIDGET_CREATE_MODEL) &&
        ctx->tearing_down ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( request->kind >= PLUGIN_WIDGET_POSITION && plugin_ev_is_draw(ctx->host->dispatch_event) )
        return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( !ctx->host->engine.widget_request ) return TORIRS_CONTRACT_UNAVAILABLE;
    return ctx->host->engine.widget_request(ctx->host->engine.user, (uint64_t)ctx->index + 1, request);
}
static enum ToriRS_ContractResult widget_find(void* u, char const* role, struct ToriRS_WidgetRef* out)
{
    if( !role || !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out = (struct ToriRS_WidgetRef){0};
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_FIND, .name=role, .refs=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_get(void* u, int32_t id, struct ToriRS_WidgetRef* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out = (struct ToriRS_WidgetRef){0};
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_GET, .id=id, .refs=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_children(void* u, struct ToriRS_WidgetRef ref,
                                                struct ToriRS_WidgetRef* out, size_t cap, size_t* count)
{
    if( !count || (cap && !out) ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *count = 0;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_CHILDREN, .ref=ref, .refs=out, .capacity=cap, .count=count};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_find_all(void* u,char const* role,
    struct ToriRS_WidgetRef* out,size_t cap,size_t* count)
{
    if( !role || !*role || !count || (cap && !out) ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *count=0;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_FIND_ALL,.name=role,.refs=out,.capacity=cap,.count=count};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_set_hidden(void* u,struct ToriRS_WidgetRef ref,bool hidden)
{
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_HIDDEN,.ref=ref,.a=hidden};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_text_outline(void* u,struct ToriRS_WidgetRef ref,bool outline)
{
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_TEXT_OUTLINE,.ref=ref,.a=outline};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_visible(void* u,struct ToriRS_WidgetRef ref,bool* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out=false;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_VISIBLE,.ref=ref,.flag=out};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_actions(void* u,struct ToriRS_WidgetRef ref,
    struct ToriRS_WidgetAction* out,size_t capacity,size_t* count)
{
    if( !count || (capacity && !out) ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *count=0;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_ACTIONS,.ref=ref,.actions=out,.capacity=capacity,.count=count};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_invoke(void* u,struct ToriRS_WidgetActionRef action)
{
    if( !action.operation || !action.revision ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_INVOKE,.ref=action.widget,.action=action};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_parent(void* u,struct ToriRS_WidgetRef ref,struct ToriRS_WidgetRef* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out=(struct ToriRS_WidgetRef){{0}};
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_PARENT,.ref=ref,.refs=out};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_projection_height(void* u,struct ToriRS_WidgetRef ref,int32_t height)
{
    if( height<0 || height>32767 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_PROJECTION_HEIGHT,.ref=ref,.a=height};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_bounds(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetBounds* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out = (struct ToriRS_WidgetBounds){0};
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_BOUNDS, .ref=ref, .bounds=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_text(void* u, struct ToriRS_WidgetRef ref, char* out, size_t cap, size_t* count)
{
    if( !count || (cap && !out) ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *count = 0;
    if( cap ) out[0] = 0;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_TEXT, .ref=ref, .text=out, .capacity=cap, .count=count};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_state(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetState* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    /* The caller's struct_size is the only field it owns; everything else is
     * this answer, so a stale read cannot survive a failed request. */
    uint32_t const declared = out->struct_size;
    memset(out, 0, sizeof(*out));
    out->struct_size = declared;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_STATE, .ref=ref, .state=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_local_bounds(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetBounds* out)
{
    if( !out ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out = (struct ToriRS_WidgetBounds){0};
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_LOCAL_BOUNDS, .ref=ref, .bounds=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_position(void* u, struct ToriRS_WidgetRef ref, int32_t x, int32_t y)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_POSITION, .ref=ref, .a=x, .b=y};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_canvas_position(void* u, struct ToriRS_WidgetRef ref, int32_t x, int32_t y)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_CANVAS_POSITION, .ref=ref, .a=x, .b=y};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_move_after(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetRef sibling)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_MOVE_AFTER, .ref=ref, .target=sibling};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_size(void* u, struct ToriRS_WidgetRef ref, int32_t w, int32_t h)
{
    if( w < 0 || h < 0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SIZE, .ref=ref, .a=w, .b=h};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_revalidate(void* u, struct ToriRS_WidgetRef ref)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_REVALIDATE, .ref=ref};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_reset(void* u, struct ToriRS_WidgetRef ref)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_RESET, .ref=ref};
    return plugin_widget_request(u, &r);
}

static enum ToriRS_ContractResult widget_create_text(void* u, struct ToriRS_WidgetRef parent, char const* key, struct ToriRS_WidgetRef* out)
{
    if( !out || !key || !*key || strlen(key)>63 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out=(struct ToriRS_WidgetRef){0};
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_CREATE_TEXT,.ref=parent,.name=key,.refs=out};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_set_text(void* u, struct ToriRS_WidgetRef ref, char const* text)
{
    if( !text ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( strlen(text)>4096 ) return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_SET_TEXT,.ref=ref,.name=text};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_text_color(void* u, struct ToriRS_WidgetRef ref, uint32_t rgb)
{
    if( rgb>0xffffff ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_TEXT_COLOR,.ref=ref,.a=(int)rgb};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_text_align(void* u, struct ToriRS_WidgetRef ref, int h, int v)
{
    if( h<0 || h>2 || v<0 || v>2 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_TEXT_ALIGN,.ref=ref,.a=h,.b=v};
    return plugin_widget_request(u,&r);
}
/*
 * Arm or clear ONE of an owned control's menu operations.
 *
 * The table is keyed by CONTROL and not by op: a control has one listener
 * however many rows it offers -- the way one [if_button] handler answers for
 * every op of a cache component -- and one registration serial, which is what
 * the native retained row carries back. `armed` says which of its op slots
 * currently hold a label. So a second op on a control already in the table
 * costs no slot, and clearing one op leaves the control armed until its last
 * row goes.
 *
 * Every ARMING mints a fresh registration, as it always did: that is what
 * retires the retained rows built before it, and it costs the control's other
 * rows nothing -- the tree keeps one `plugin_op_serial` per component, the
 * host's record moves with it, and both rows go on dispatching under the new
 * one. A CLEAR keeps the registration while any row is left, because the rows
 * that remain are still the same offer; the host refuses the cleared op from
 * its armed mask. The last row out takes the registration with it.
 */
static enum ToriRS_ContractResult widget_set_on_op(void* u,struct ToriRS_WidgetRef ref,
    int op,char const* label,ToriRS_WidgetListener listener,void* user)
{
    struct PluginV2Runtime* runtime=u;
    struct PluginContext* ctx=runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->host->dispatching!=ctx->index ||
        plugin_ev_is_draw(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    /* Teardown already dropped the registrations and resets the owned widgets. */
    if( ctx->tearing_down ) return listener ? TORIRS_CONTRACT_WRONG_CONTEXT : TORIRS_CONTRACT_OK;
    if( op<1 || op>TORIRS_WIDGET_OP_SLOTS ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( listener && (!label || !*label || strlen(label)>=TORIRS_WIDGET_OP_LABEL_MAX) )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( !ctx->host->engine.widget_request ) return TORIRS_CONTRACT_UNAVAILABLE;
    if( listener && ctx->host->widget_watch_serial==UINT64_MAX ) return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    if( !ctx->widget_ops )
    {
        if( !listener ) return TORIRS_CONTRACT_OK;
        ctx->widget_ops=
            ToriMem_Calloc(ToriMem_Plugins(),PLUGIN_WIDGET_OP_MAX,sizeof(*ctx->widget_ops));
    }
    int slot=-1;
    bool matched=false;
    for( int i=0;i<PLUGIN_WIDGET_OP_MAX;++i )
    {
        if( ctx->widget_ops[i].armed && ToriRS_WidgetRefEqual(ctx->widget_ops[i].widget,ref) )
        { slot=i;matched=true;break; }
        if( slot<0 && !ctx->widget_ops[i].armed ) slot=i;
    }
    /* Removing an operation from a control that has none changes nothing. */
    if( !matched && !listener ) return TORIRS_CONTRACT_OK;
    if( slot<0 )
    {
        /* Every slot is armed: reclaim one whose widget no longer exists.
         * Live registrations are never evicted for a newcomer. */
        for( int i=0;i<PLUGIN_WIDGET_OP_MAX;++i )
        {
            bool visible;
            if( widget_visible(u,ctx->widget_ops[i].widget,&visible)==TORIRS_CONTRACT_STALE_REFERENCE ) { slot=i;break; }
        }
    }
    if( slot<0 ) return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    struct PluginWidgetOp const previous=matched ? ctx->widget_ops[slot] : (struct PluginWidgetOp){0};
    uint32_t const bit=1u<<(op-1);
    uint32_t const armed=listener ? (previous.armed|bit) : (previous.armed&~bit);
    /* A clear never changes the listener: it is the same control answering
     * for one row fewer. */
    ToriRS_WidgetListener const next_listener=listener ? listener : previous.listener;
    void* const next_user=listener ? user : previous.user;
    uint64_t serial;
    if( !armed ) serial=0;
    else if( listener ) serial=++ctx->host->widget_watch_serial;
    else serial=previous.serial;
    struct PluginWidgetRequest request={.kind=PLUGIN_WIDGET_SET_ON_OP,.ref=ref,
        .name=listener ? label : "",.registration=serial,.op=op};
    enum ToriRS_ContractResult result=plugin_widget_request(u,&request);
    if( result!=TORIRS_CONTRACT_OK )
    {
        /* A registration whose widget vanished is dead either way. */
        if( result==TORIRS_CONTRACT_STALE_REFERENCE && matched )
            ctx->widget_ops[slot]=(struct PluginWidgetOp){0};
        return result;
    }
    ctx->widget_ops[slot]= armed ? (struct PluginWidgetOp){ref,serial,armed,next_listener,next_user}
                                 : (struct PluginWidgetOp){0};
    return TORIRS_CONTRACT_OK;
}
static enum ToriRS_ContractResult widget_create_image(void* u, struct ToriRS_WidgetRef parent, char const* key, struct ToriRS_WidgetRef* out)
{
    if( !out || !key || !*key || strlen(key)>63 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    *out=(struct ToriRS_WidgetRef){0};
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_CREATE_IMAGE,.ref=parent,.name=key,.refs=out};
    return plugin_widget_request(u,&r);
}
/* The image token is resolved here, against this plugin's own live resources,
 * so the adapter only ever sees a validated slot. */
static enum ToriRS_ContractResult widget_set_image(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_ImageRef image, int width, int height)
{
    struct PluginV2Runtime* runtime=u;
    struct PluginContext* ctx=runtime ? runtime->context : NULL;
    /* Context before arguments: paint never learns anything from this call,
     * not even whether its image token is still live. */
    if( !ctx || !ctx->running || ctx->host->dispatching!=ctx->index ||
        plugin_ev_is_draw(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( width<0 || height<0 || width>4096 || height>4096 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    int slot=plugin_v2_runtime_image_slot(runtime,image);
    if( slot<0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_SET_IMAGE,.ref=ref,.id=slot,.a=width,.b=height};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_set_mask(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_ImageRef image)
{
    struct PluginV2Runtime* runtime=u;
    struct PluginContext* ctx=runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->host->dispatching!=ctx->index ||
        plugin_ev_is_draw(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    /* An empty reference is the explicit "no mask"; anything else must be a live token. */
    int slot=-1;
    if( image.value )
    {
        slot=plugin_v2_runtime_image_slot(runtime,image);
        if( slot<0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    }
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_SET_MASK,.ref=ref,.id=slot};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_set_opacity(void* u, struct ToriRS_WidgetRef ref, int opacity)
{
    if( opacity<0 || opacity>255 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_OPACITY,.ref=ref,.a=opacity};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_set_anchor(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetRef target,
                                                    enum ToriRS_WidgetRelation relation)
{
    if( relation<TORIRS_WIDGET_RELATION_NATIVE || relation>TORIRS_WIDGET_RELATION_REPLACE ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( relation!=TORIRS_WIDGET_RELATION_NATIVE && !ToriRS_WidgetRefValid(target) ) return TORIRS_CONTRACT_STALE_REFERENCE;
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_ANCHOR,.ref=ref,.target=target,.a=(int)relation};
    return plugin_widget_request(u,&r);
}
static enum ToriRS_ContractResult widget_detail(void* u, struct ToriRS_WidgetRef ref, struct ToriRS_WidgetDetail* out)
{
    assert(out);
    assert(out->struct_size == sizeof(*out));
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_DETAIL, .ref=ref, .detail=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_child_list(void* u, struct ToriRS_WidgetRef ref, enum PluginWidgetRequestKind kind,
                                                    struct ToriRS_WidgetRef* out, size_t cap, size_t* count)
{
    assert(count);
    if( cap ) assert(out);
    *count = 0;
    struct PluginWidgetRequest r = {.kind=kind, .ref=ref, .refs=out, .capacity=cap, .count=count};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_dynamic_children(void* u, struct ToriRS_WidgetRef ref,
                                                          struct ToriRS_WidgetRef* out, size_t cap, size_t* count)
{ return widget_child_list(u, ref, PLUGIN_WIDGET_DYNAMIC_CHILDREN, out, cap, count); }
static enum ToriRS_ContractResult widget_static_children(void* u, struct ToriRS_WidgetRef ref,
                                                         struct ToriRS_WidgetRef* out, size_t cap, size_t* count)
{ return widget_child_list(u, ref, PLUGIN_WIDGET_STATIC_CHILDREN, out, cap, count); }
static enum ToriRS_ContractResult widget_nested_children(void* u, struct ToriRS_WidgetRef ref,
                                                         struct ToriRS_WidgetRef* out, size_t cap, size_t* count)
{ return widget_child_list(u, ref, PLUGIN_WIDGET_NESTED_CHILDREN, out, cap, count); }
static enum ToriRS_ContractResult widget_set_native_text(void* u, struct ToriRS_WidgetRef ref, char const* text)
{
    assert(text);
    if( strlen(text) > TORIRS_WIDGET_NATIVE_TEXT_MAX ) return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_NATIVE_TEXT, .ref=ref, .name=text};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_native_text_color(void* u, struct ToriRS_WidgetRef ref, uint32_t rgb)
{
    if( rgb > 0xffffff ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_NATIVE_TEXT_COLOR, .ref=ref, .a=(int)rgb};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_create_item(void* u, struct ToriRS_WidgetRef parent, char const* key, struct ToriRS_WidgetRef* out)
{
    assert(out);
    assert(key);
    *out = (struct ToriRS_WidgetRef){0};
    if( !*key || strlen(key) > 63 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_CREATE_ITEM, .ref=parent, .name=key, .refs=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_item(void* u, struct ToriRS_WidgetRef ref, int32_t obj_id, int32_t quantity,
                                                  int32_t quantity_mode)
{
    if( obj_id < -1 || quantity < 0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( quantity_mode < -1 || quantity_mode > 2 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_ITEM, .ref=ref, .a=obj_id, .b=quantity, .id=quantity_mode};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_create_rect(void* u, struct ToriRS_WidgetRef parent, char const* key, struct ToriRS_WidgetRef* out)
{
    assert(out);
    assert(key);
    *out = (struct ToriRS_WidgetRef){0};
    if( !*key || strlen(key) > 63 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_CREATE_RECT, .ref=parent, .name=key, .refs=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_rect(void* u, struct ToriRS_WidgetRef ref, uint32_t rgb, bool filled)
{
    if( rgb > 0xffffff ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_RECT, .ref=ref, .a=(int)rgb, .b=filled ? 1 : 0};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_create_model(void* u, struct ToriRS_WidgetRef parent, char const* key, struct ToriRS_WidgetRef* out)
{
    assert(out);
    assert(key);
    *out = (struct ToriRS_WidgetRef){0};
    if( !*key || strlen(key) > 63 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_CREATE_MODEL, .ref=parent, .name=key, .refs=out};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_model(void* u, struct ToriRS_WidgetRef ref, int32_t kind, int32_t id)
{
    if( kind < TORIRS_WIDGET_MODEL_NONE || kind > TORIRS_WIDGET_MODEL_PLAYER ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( kind != TORIRS_WIDGET_MODEL_NONE && kind != TORIRS_WIDGET_MODEL_PLAYER && id < 0 )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_MODEL, .ref=ref, .a=kind, .b=id};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_model_pose(void* u, struct ToriRS_WidgetRef ref, int32_t x_angle, int32_t y_angle,
                                                        int32_t z_angle, int32_t zoom)
{
    if( zoom < 0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    /* Angles are 2048ths of a turn: any integer names one, so wrap it. */
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_MODEL_POSE, .ref=ref,
                                    .a=x_angle & 2047, .b=y_angle & 2047, .id=z_angle & 2047, .op=zoom};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_model_anim(void* u, struct ToriRS_WidgetRef ref, int32_t sequence)
{
    if( sequence < -1 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_MODEL_ANIM, .ref=ref, .a=sequence};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_scroll_size(void* u, struct ToriRS_WidgetRef ref, int32_t width, int32_t height)
{
    if( width < 0 || height < 0 || width > 65535 || height > 65535 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SCROLL_SIZE, .ref=ref, .a=width, .b=height};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_native_hidden(void* u, struct ToriRS_WidgetRef ref, bool hidden)
{
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_NATIVE_HIDDEN, .ref=ref, .a=hidden ? 1 : 0};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_set_sprite(void* u, struct ToriRS_WidgetRef ref, int32_t sprite_id)
{
    if( sprite_id < 0 ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_SET_SPRITE, .ref=ref, .a=sprite_id};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_listener(void* u, struct ToriRS_WidgetRef ref, char const* name,
                                                  struct ToriRS_WidgetListenerArg* out, size_t cap, size_t* count)
{
    assert(name);
    assert(count);
    if( cap ) assert(out);
    *count = 0;
    if( !*name ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    struct PluginWidgetRequest r = {.kind=PLUGIN_WIDGET_LISTENER, .ref=ref, .name=name,
                                    .listener_args=out, .capacity=cap, .count=count};
    return plugin_widget_request(u, &r);
}
static enum ToriRS_ContractResult widget_remove(void* u, struct ToriRS_WidgetRef ref)
{
    struct PluginWidgetRequest r={.kind=PLUGIN_WIDGET_REMOVE,.ref=ref};
    return plugin_widget_request(u,&r);
}

static enum ToriRS_ContractResult
widget_subscribe(void* user, char const* role, ToriRS_WidgetListener listener, void* listener_user, bool wants_state)
{
    struct PluginV2Runtime* runtime = user;
    struct PluginContext* ctx = runtime ? runtime->context : NULL;
    if( !ctx || !ctx->running || ctx->host->dispatching != ctx->index ||
        plugin_ev_is_draw(ctx->host->dispatch_event) ) return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( ctx->tearing_down ) return listener ? TORIRS_CONTRACT_WRONG_CONTEXT : TORIRS_CONTRACT_OK;
    if( !role || !*role || strlen(role) >= TORIRS_UI_NAME_MAX ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( !ctx->host->engine.widget_request ) return TORIRS_CONTRACT_UNAVAILABLE;
    if( !ctx->widget_watches )
    {
        if( !listener ) return TORIRS_CONTRACT_OK;
        ctx->widget_watches = ToriMem_Calloc(
            ToriMem_Plugins(), PLUGIN_WIDGET_WATCH_MAX, sizeof(*ctx->widget_watches));
    }
    int at = -1;
    for( int i = 0; i < PLUGIN_WIDGET_WATCH_MAX; ++i )
    {
        if( ctx->widget_watches[i].serial && strcmp(ctx->widget_watches[i].role, role) == 0 )
        { at = i; break; }
        if( at < 0 && !ctx->widget_watches[i].serial ) at = i;
    }
    if( at < 0 ) return listener ? TORIRS_CONTRACT_BUDGET_EXCEEDED : TORIRS_CONTRACT_OK;
    if( listener && ctx->host->widget_watch_serial == UINT64_MAX ) return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    struct PluginWidgetWatch* watch = &ctx->widget_watches[at];
    memset(watch, 0, sizeof(*watch));
    if( listener )
    {
        snprintf(watch->role, sizeof(watch->role), "%s", role);
        watch->listener = listener;
        watch->user = listener_user;
        watch->serial = ++ctx->host->widget_watch_serial;
        watch->wants_state = wants_state;
        ctx->host->widget_watch_pending = true;
    }
    return TORIRS_CONTRACT_OK;
}

static enum ToriRS_ContractResult widget_watch_tree(void* u,ToriRS_WidgetListener listener,void* user)
{ return widget_subscribe(u,"@tree",listener,user,false); }
static enum ToriRS_ContractResult widget_watch(void* u,char const* role,ToriRS_WidgetListener listener,void* user)
{
    if( role && role[0]=='@' ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    return widget_subscribe(u,role,listener,user,false);
}
static enum ToriRS_ContractResult widget_watch_state(void* u,char const* role,ToriRS_WidgetListener listener,void* user)
{
    if( role && role[0]=='@' ) return TORIRS_CONTRACT_INVALID_ARGUMENT;
    return widget_subscribe(u,role,listener,user,true);
}

/*
 * The Porcelain verb table, or NULL. A pointer and not a link dependency:
 * Porcelain is a plugin-side library, and eight test binaries compile this
 * host without it. @see PluginHost_SetPorcelain
 */
static struct ToriRS_PorcelainApi const* g_plugin_porcelain_table;

void
PluginHost_SetPorcelain(struct ToriRS_PorcelainApi const* table)
{
    g_plugin_porcelain_table = table;
}

static bool
v2_runtime_init(
    struct PluginV2Runtime* runtime,
    struct PluginContext* context,
    bool preserve_resources)
{
    assert(runtime);
    assert(context);

    if( preserve_resources )
    {
        memset(&runtime->api, 0, sizeof(runtime->api));
        memset(&runtime->client_api, 0, sizeof(runtime->client_api));
        memset(&runtime->game_api, 0, sizeof(runtime->game_api));
        runtime->context = NULL;
    }
    else
        memset(runtime, 0, sizeof(*runtime));
    runtime->context = context;
    if( ((uint32_t)runtime->context->index) > V2_RESOURCE_NAMESPACE_MASK )
    {
        memset(&runtime->api, 0, sizeof(runtime->api));
        memset(&runtime->client_api, 0, sizeof(runtime->client_api));
        memset(&runtime->game_api, 0, sizeof(runtime->game_api));
        runtime->context = NULL;
        return false;
    }

    runtime->client_api = (struct ToriRS_ClientApi){
        .struct_size = sizeof(runtime->client_api),
        .display_get = v2_client_display_get,
        .display_set = v2_client_display_set,
        .feature_next = v2_client_feature_next,
        .feature_get = v2_client_feature_get,
        .feature_set = v2_client_feature_set,
        .world_cycle = v2_client_world_cycle,
        .datestamp = v2_client_datestamp,
        .setting_color = v2_client_setting_color,
        .memory_bytes = v2_client_memory_bytes,
        .disable_self = v2_client_disable_self,
        .open_url = v2_client_open_url,
        .worldmap_jump = v2_client_worldmap_jump,
        .monitor_arm = v2_client_monitor_arm,
        .monitor = v2_client_monitor,
        .frame_history = v2_client_frame_history,
        .telemetry = v2_client_telemetry,
        .telemetry_set = v2_client_telemetry_set,
    };
    runtime->game_api = (struct ToriRS_GameApi){
        .struct_size = sizeof(runtime->game_api),
        .skill = v2_game_skill,
        .run_energy = v2_game_run_energy,
        .inventory_size = v2_game_inventory_size,
        .inventory_slot = v2_game_inventory_slot,
        .item_info = v2_game_item_info,
        .item_image = v2_game_item_image,
        .highlight_next = v2_game_highlight_next,
        .loot_source_next = v2_game_loot_source_next,
        .loot_row_next = v2_game_loot_row_next,
        .entity_part = v2_game_entity_part,
        .entity_look = v2_game_entity_look,
        .entity_ops = v2_game_entity_ops,
        .loot_revision = v2_game_loot_revision,
        .loot_source_clear = v2_game_loot_source_clear,
        .chat_add = v2_game_chat_add,
        .hint_arrow_tile = v2_game_hint_arrow_tile,
        .hint_arrow_npc = v2_game_hint_arrow_npc,
        .hint_arrow_clear = v2_game_hint_arrow_clear,
        .hint_arrow = v2_game_hint_arrow,
        .sound = v2_game_sound,
        .weight = v2_game_weight,
        .world_types = v2_game_world_types,
        .tick = v2_game_tick,
        .container_size = v2_game_container_size,
        .container_slot = v2_game_container_slot,
        .world_entity_next = v2_game_world_entity_next,
        .world_entity_to_main = v2_game_world_entity_to_main,
        .world_entity_loc_next = v2_game_world_entity_loc_next,
    };

    runtime->api = (struct ToriRS_Api){
        .struct_size = sizeof(runtime->api),
        .major_version = TORIRS_PLUGIN_API_MAJOR,
        .minor_version = TORIRS_PLUGIN_API_MINOR,
        .instance = runtime,
        .scripts = {.context=runtime,.available=script_available,.invalidate=script_invalidate,.counts=script_counts,
            .get_int=script_get_int,.set_int=script_set_int,.get_string=script_get_string,.set_string=script_set_string,
            .run=script_run,.watch=script_watch},
        .widgets = {
            .context = runtime, .find = widget_find, .get_widget = widget_get,
            .find_all = widget_find_all, .set_hidden = widget_set_hidden, .watch_tree = widget_watch_tree,
            .set_on_op=widget_set_on_op,.create_image=widget_create_image,.set_image=widget_set_image,.set_opacity=widget_set_opacity,.set_anchor=widget_set_anchor,.set_mask=widget_set_mask,.visible=widget_visible,.actions=widget_actions,.invoke=widget_invoke,.parent=widget_parent,.set_projection_height=widget_projection_height,.set_text_outline=widget_text_outline,
            .children = widget_children, .bounds = widget_bounds, .get_text = widget_text,
            .state = widget_state,
            .position = widget_local_bounds,
            .set_position = widget_position, .set_canvas_position = widget_canvas_position, .move_after = widget_move_after, .set_size = widget_size,
            .revalidate = widget_revalidate, .reset = widget_reset, .watch = widget_watch, .watch_state = widget_watch_state,
            .create_text=widget_create_text,.set_text=widget_set_text,.set_text_color=widget_text_color,.set_text_align=widget_text_align,.remove=widget_remove,
            .detail=widget_detail,.dynamic_children=widget_dynamic_children,.static_children=widget_static_children,
            .nested_children=widget_nested_children,.set_native_text=widget_set_native_text,
            .set_native_text_color=widget_set_native_text_color,.create_item=widget_create_item,.set_item=widget_set_item,
            .set_sprite=widget_set_sprite,.listener=widget_listener,
            .create_rect=widget_create_rect,.set_rect=widget_set_rect,.create_model=widget_create_model,
            .set_model=widget_set_model,.set_model_pose=widget_set_model_pose,.set_model_anim=widget_set_model_anim,
            .set_scroll_size=widget_set_scroll_size,.set_native_hidden=widget_set_native_hidden,
        },
        .core = {
            .struct_size = sizeof(runtime->api.core),
            .log = v2_core_log,
            .notify = v2_core_notify,
            .screen = v2_core_screen,
            .frame_ms = v2_core_frame_ms,
            .frame_work_us = v2_core_frame_work_us,
            .lane = v2_core_lane,
            .capability = v2_core_capability,
            .plugin_id = v2_core_plugin_id,
        },
        .config = {
            .struct_size = sizeof(runtime->api.config),
            .has = v2_config_has,
            .get_bool = v2_config_get_bool,
            .get_int = v2_config_get_int,
            .get_color = v2_config_get_color,
            .get_string = v2_config_get_string,
            .set = v2_config_set,
        },
        .world = {
            .struct_size = sizeof(runtime->api.world),
            .scene_origin = v2_world_scene_origin,
            .local_player = v2_world_local_player,
            .npc_next = v2_world_npc_next,
            .npc_by_slot = v2_world_npc_by_slot,
            .player_next = v2_world_player_next,
            .item_next = v2_world_item_next,
            .scenery_next = v2_world_scenery_next,
            .instance_zone = v2_world_instance_zone,
            .loc_anim_next = v2_world_loc_anim_next,
        },
        .input = {
            .struct_size = sizeof(runtime->api.input),
            .key_held = v2_input_key_held,
            .pointer = v2_input_pointer,
            .hover_tile = v2_input_hover_tile,
            .hover_entity = v2_input_hover_entity,
            .text_input = v2_input_text_input,
            .chat_focus = v2_input_chat_focus,
        },
        .menu = {
            .struct_size = sizeof(runtime->api.menu),
            .add = v2_ui_menu_add,
            .set_order = v2_ui_menu_set_order,
            .set_text = v2_ui_menu_set_text,
            .shown = v2_ui_menu_shown,
        },
        .draw = {
            .struct_size = sizeof(runtime->api.draw),
            .project = v2_draw_project,
            .element_height = v2_draw_element_height,
            .hsl_from_rgb = v2_draw_hsl_from_rgb,
            .hsl_to_rgb = v2_draw_hsl_to_rgb,
        },
        .assets = {
            .struct_size = sizeof(runtime->api.assets),
            .request = v2_assets_request,
            .bytes = v2_assets_bytes,
            .save = v2_assets_save,
            .release = v2_assets_release,
            .image = v2_assets_image,
            .image_size = v2_assets_image_size,
            .image_release = v2_assets_image_release,
            .model = v2_assets_model,
            .model_release = v2_assets_model_release,
            .screenshot = v2_assets_screenshot,
            .image_pixels = v2_assets_image_pixels,
            .image_compose = v2_assets_image_compose,
            .capture_root = v2_assets_capture_root,
            .capture_list = v2_assets_capture_list,
            .capture_open = v2_assets_capture_open,
            .pick_folder = v2_assets_pick_folder,
            .capture_answer = v2_assets_capture_answer,
            .capture_image = v2_assets_capture_image,
        },
        .scene = {
            .struct_size = sizeof(runtime->api.scene),
            .mesh_create = v2_scene_mesh_create,
            .mesh_destroy = v2_scene_mesh_destroy,
            .mesh_vertex = v2_scene_mesh_vertex,
            .mesh_face = v2_scene_mesh_face,
            .instance_create = v2_scene_instance_create,
            .instance_destroy = v2_scene_instance_destroy,
            .instance_model = v2_scene_instance_model,
            .instance_position = v2_scene_instance_position,
            .instance_active = v2_scene_instance_active,
            .instance_mesh = v2_scene_instance_mesh,
            .instance_cache_model = v2_scene_instance_cache_model,
            .instance_recolor = v2_scene_instance_recolor,
            .instance_clear_recolors = v2_scene_instance_clear_recolors,
            .instance_animation = v2_scene_instance_animation,
            .instance_light = v2_scene_instance_light,
            .instance_ready = v2_scene_instance_ready,
            .instance_place = v2_scene_instance_place,
            .instance_element = v2_scene_instance_element,
            .instance_hit = v2_scene_instance_hit,
        },
        .panel = {
            .struct_size = sizeof(runtime->api.panel),
            .request = v2_panel_request,
            .invalidate = v2_panel_invalidate,
            .attention = v2_panel_attention,
            .show = v2_panel_show,
            .set_text = v2_panel_set_text,
            .set_label = v2_panel_set_label,
            .set_value = v2_panel_set_value,
            .set_height = v2_panel_set_height,
            .set_options = v2_panel_set_options,
            .redraw = v2_panel_redraw,
            .reidentify = v2_panel_reidentify,
            .scroll = v2_panel_scroll,
            .scroll_to = v2_panel_scroll_to,
        },
        .cache = {
            .struct_size = sizeof(runtime->api.cache),
            .varbit = v2_cache_varbit,
            .varp = v2_cache_varp,
            .component_rect = v2_cache_component_rect,
            .invoke = v2_cache_invoke,
            .named_id = v2_cache_named_id,
            .varc_int = v2_cache_varc_int,
            .varc_str = v2_cache_varc_str,
            .set_varc_int = v2_cache_set_varc_int,
            .set_varc_str = v2_cache_set_varc_str,
            .enum_def = v2_cache_enum_def,
            .npc_def = v2_cache_npc_def,
            .loc_def = v2_cache_loc_def,
            .sprite_image = v2_cache_sprite_image,
            .set_varbit = v2_cache_set_varbit,
            .seq_def = v2_cache_seq_def,
        },
        .client = &runtime->client_api,
        .game = &runtime->game_api,
        /* NULL until the client installs the layer. @see PluginHost_SetPorcelain */
        .porcelain = g_plugin_porcelain_table,
    };
    return true;
}

bool
plugin_v2_runtime_init(
    struct PluginV2Runtime* runtime,
    struct PluginContext* context)
{
    return v2_runtime_init(runtime, context, false);
}

bool
plugin_v2_runtime_reinit(
    struct PluginV2Runtime* runtime,
    struct PluginContext* context)
{
    return v2_runtime_init(runtime, context, true);
}

void
plugin_v2_runtime_reset(struct PluginV2Runtime* runtime)
{
    assert(runtime);
    v2_resource_reset(runtime->image_tokens, TORIRS_PLUGIN_V2_IMAGE_TOKENS_MAX);
    v2_resource_reset(runtime->model_tokens, TORIRS_PLUGIN_V2_MODEL_TOKENS_MAX);
    v2_resource_reset(runtime->mesh_tokens, TORIRS_PLUGIN_V2_MESH_TOKENS_MAX);
    v2_resource_reset(runtime->instance_tokens, TORIRS_PLUGIN_V2_INSTANCE_TOKENS_MAX);
    memset(&runtime->api, 0, sizeof(runtime->api));
    memset(&runtime->client_api, 0, sizeof(runtime->client_api));
    memset(&runtime->game_api, 0, sizeof(runtime->game_api));
    runtime->context = NULL;
}
