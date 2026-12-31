/*
 * PluginExec, of the client's own settings and of what is measured of it.
 *
 * THE FEATURES are what the revision says this client does (Revision), and a player may want it
 * otherwise. Such a wish is written into the game's own copy (GameCore.rules), where everybody
 * reads them; the Revision keeps its word, to go back to. Only those that the server need not agree
 * to are here.
 *
 * THE DISPLAY's are options that scripts have too (RS_CS2Host_SetOption, v3's): each is one option,
 * whoever sets it.
 */
#include "game/core.h"
#include "game/paint.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
#include "revision/revision.h"
#include "sound/sound.h"
#include "telemetry/telemetry.h"
#include "ui/canvas_scale.h"

#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---- features ---- */

enum
{
    MIN_ZOOM = 64,
    MAX_ZOOM = 16384
};

enum FeatureLocation
{
    FEATURE_IN_TABLE,           /* struct ToriRS_FeatureTable */
    FEATURE_IN_CAMERA,          /* struct RevConfigCameraItem */
    FEATURE_CAMERA_CONTROL_BIT, /* of its `controls`; `offset` is the bit */
    FEATURE_ZOOM_RANGE          /* its two ends together, one of `zoom_ranges` */
};

#define FEATURE(field) FEATURE_IN_TABLE, offsetof(struct ToriRS_FeatureTable, field)
#define CAMERA(field) FEATURE_IN_CAMERA, offsetof(struct RevConfigCameraItem, field)

/* v3's list, word for word: settings are kept under these keys. */
static struct Feature
{
    char const* key;
    char const* label;
    char const* section;
    enum FeatureLocation at;
    size_t offset;
    int min; /* 0, 0: only one of `values` */
    int max;
    char const* choices;
    int values[TORIRS_FEATURE_VALUES_MAX];
    int count;
} const k_features[] = {
    { "camera_zoom",
     "Zoom", "Camera",
     CAMERA(wheel),
     0, 0,
     "Mouse wheel|Fixed", { REVCONFIG_CAMERA_WHEEL_LIVE, REVCONFIG_CAMERA_WHEEL_PINNED },
     2 },
    { "camera_zoom_band",
     "Zoom range", "",
     FEATURE_ZOOM_RANGE, 0,
     0, 0,
     "Standard|Close|Unlimited", { 1, 2, 3 },
     3 },
    { "camera_wheel_step",
     "Wheel step", "",
     CAMERA(wheel_step),
     1, 1024,
     "Fine (20)|Small (40)|Normal (60)|Large (120)|Fastest (240)", { 20, 40, 60, 120, 240 },
     5 },
    { "camera_distance_scale",
     "Camera distance", "",
     CAMERA(distance_scale),
     10, 400,
     "Reference (100)|Closer (85)|Close (70)|Closest (55)|Further (130)", { 100, 85, 70, 55, 130 },
     5 },
    { "camera_pitch_distance",
     "Overhead distance", "",
     CAMERA(pitch_distance),
     0, 16,
     "Reference (3)|Closer overhead (2)|Closest overhead (1)|Flat (0)", { 3, 2, 1, 0 },
     4 },
    { "camera_arrow_keys",
     "Arrow keys orbit", "",
     FEATURE_CAMERA_CONTROL_BIT, REVCONFIG_CAMERA_CONTROL_ARROW_KEYS,
     0, 0,
     "Off|On", { 0, 1 },
     2 },
    { "camera_mmb",
     "Middle-button drag", "",
     FEATURE_CAMERA_CONTROL_BIT, REVCONFIG_CAMERA_CONTROL_MMB,
     0, 0,
     "Off|On", { 0, 1 },
     2 },
    { "ground_click_offmap",
     "Click off the map", "Clicking",
     FEATURE(ground_click_offmap_nearest),
     0, 0,
     "Does nothing|Nearest tile", { 0, 1 },
     2 },
    { "ground_click_clamp",
     "Click reach", "",
     FEATURE(ground_click_clamp_tiles),
     0, 104,
     "No limit|25 tiles|50 tiles|70 tiles (deob)|104 tiles", { 0, 25, 50, 70, 104 },
     5 },
    { "attack_options",
     "Attack options", "",
     FEATURE(attack_option_model),
     0, 0,
     "Level bump (2004)|Dropdowns (OSRS)", { TORIRS_ATTACK_OPTION_MODEL_CLASSIC, TORIRS_ATTACK_OPTION_MODEL_SETTINGS },
     2 },
    { "target_mask_held",
     "Held-item spell bit", "",
     FEATURE(target_mask_held),
     0, 0,
     "0x10 (2004)|0x20 (OSRS)", { 0x10, 0x20 },
     2 },
    { "mover",
     "Movement", "Scene",
     FEATURE(mover_model),
     0, 0,
     "Per cycle (2004)|Per frame (OSRS)", { TORIRS_MOVER_CYCLE_INTEGER, TORIRS_MOVER_FRAME_DELTA },
     2 },
    { "draw_distance",
     "Draw distance", "",
     FEATURE(painter_draw_distance),
     TORIRS_PAINTER_DRAW_DISTANCE_MIN, TORIRS_PAINTER_DRAW_DISTANCE_MAX,
     "25 tiles|32 tiles|40 tiles|50 tiles|60 tiles|70 tiles|80 tiles|90 tiles", { 25, 32, 40, 50, 60, 70, 80, 90 },
     8 },
    { "npc_light_type",
     "NPC type lighting", "",
     FEATURE(npc_light_uses_type_ambient_contrast),
     0, 0,
     "Ignored (2004)|Applied (xrsps)", { 0, 1 },
     2 },
    { "player_head_ambient",
     "Chathead light", "",
     FEATURE(player_head_light_ambient),
     0, 255,
     "Scene regime|96|128 (xrsps)|160|192", { 0, 96, 128, 160, 192 },
     5 },
    { "effects_monophonic",
     "Sound effects", "Sound",
     FEATURE(effects_monophonic),
     0, 0,
     "Mix freely|One at a time (2004)", { 0, 1 },
     2 },
};
#define FEATURES ((int)(sizeof(k_features) / sizeof(k_features[0])))

/* The camera's nearest and farthest, in hundredths of where it rests; 0: as far as it goes. Of the
 * feature's values 1, 2, 3; 0 is the revision's own. */
static int const k_zoom_ranges[3][2] = {
    { REVCONFIG_CAMERA_ZOOM_CLOSEST_PCT, REVCONFIG_CAMERA_ZOOM_FURTHEST_PCT },
    { 60,                                267                                },
    { 0,                                 0                                  }
};

static void
calculate_zoom_range(
    int which,
    int rest,
    int* out_near,
    int* out_far)
{
    int const near = k_zoom_ranges[which - 1][0] ? rest * k_zoom_ranges[which - 1][0] / 100 : 0;
    int const far =
        k_zoom_ranges[which - 1][1] ? rest * k_zoom_ranges[which - 1][1] / 100 : INT_MAX;

    *out_near = near < MIN_ZOOM ? MIN_ZOOM : near;
    *out_far = far > MAX_ZOOM ? MAX_ZOOM : far;
    if( *out_far <= *out_near )
        *out_far = *out_near + 1;
}

/* What the revision says, or what holds now. */
struct FeatureSource
{
    struct ToriRS_FeatureTable const* features;
    struct RevConfigCameraItem const* camera;
};

static struct FeatureSource
get_current_features(struct GameCore const* core)
{
    return (struct FeatureSource){ &core->rules.features, &core->rules.camera };
}

static struct FeatureSource
get_revision_features(struct GameCore const* core)
{
    return (struct FeatureSource){ &core->revision->features, &core->revision->profile.camera };
}

static int
get_feature_value(
    struct FeatureSource said,
    struct Feature const* f)
{
    if( f->at == FEATURE_CAMERA_CONTROL_BIT )
        return (said.camera->controls & (int)f->offset) != 0;
    if( f->at == FEATURE_IN_TABLE )
        return *(int const*)((char const*)said.features + f->offset);
    if( f->at == FEATURE_IN_CAMERA )
        return *(int const*)((char const*)said.camera + f->offset);
    for( int which = 1; which <= 3; which++ )
    {
        int near;
        int far;

        calculate_zoom_range(which, said.camera->rest, &near, &far);
        if( said.camera->zoom_closest == near && said.camera->zoom_furthest == far )
            return which;
    }
    return 0;
}

static struct Feature const*
find_feature(char const* key)
{
    for( int i = 0; i < FEATURES; i++ )
        if( strcmp(k_features[i].key, key) == 0 )
            return &k_features[i];
    return NULL;
}

static int
feature_next(
    void* user,
    int iterator,
    struct ToriRS_FeatureInfo* out)
{
    struct GameCore* const core = user;
    int const at = iterator < 0 ? 0 : iterator + 1;
    struct Feature const* const f = &k_features[at < FEATURES ? at : 0];
    struct FeatureSource const was = get_revision_features(core);

    if( at >= FEATURES )
        return -1;
    *out = (struct ToriRS_FeatureInfo){
        .kind = f->max > 0 ? TORIRS_FEATURE_INT : TORIRS_FEATURE_ENUM,
        .min = f->min,
        .max = f->max,
        .value_count = f->count,
        .value = get_feature_value(get_current_features(core), f),
    };
    snprintf(out->key, sizeof(out->key), "%s", f->key);
    snprintf(out->label, sizeof(out->label), "%s", f->label);
    snprintf(out->section, sizeof(out->section), "%s", f->section);
    snprintf(out->choices, sizeof(out->choices), "%s", f->choices);
    memcpy(out->values, f->values, sizeof(out->values));
    out->effective = strcmp(f->key, "draw_distance") == 0
                         ? ToriRS_Features_PainterDrawDistanceOf(out->value)
                         : out->value;
    out->is_default = out->value == get_feature_value(was, f);
    return at;
}

static int
feature_get(
    void* user,
    char const* key)
{
    struct Feature const* const f = find_feature(key);

    return f ? get_feature_value(get_current_features(user), f) : TORIRS_FEATURE_UNSET;
}

static bool
is_allowed_value(
    struct Feature const* f,
    int value)
{
    if( f->max > 0 )
        return value >= f->min && value <= f->max;
    for( int i = 0; i < f->count; i++ )
        if( f->values[i] == value )
            return true;
    return false;
}

static int
feature_set(
    void* user,
    char const* key,
    int value)
{
    struct GameCore* const core = user;
    struct Feature const* const f = find_feature(key);
    struct FeatureSource const was = get_revision_features(core);
    struct RevConfigCameraItem* const camera = &core->rules.camera;

    if( !f || (value != TORIRS_FEATURE_UNSET && !is_allowed_value(f, value)) )
        return 0;
    if( value == TORIRS_FEATURE_UNSET )
        value = get_feature_value(was, f);
    if( f->at == FEATURE_ZOOM_RANGE && value > 0 )
        calculate_zoom_range(value, camera->rest, &camera->zoom_closest, &camera->zoom_furthest);
    else if( f->at == FEATURE_ZOOM_RANGE )
    {
        camera->zoom_closest = was.camera->zoom_closest;
        camera->zoom_furthest = was.camera->zoom_furthest;
    }
    else if( f->at == FEATURE_CAMERA_CONTROL_BIT )
        camera->controls =
            value ? camera->controls | (int)f->offset : camera->controls & ~(int)f->offset;
    else if( f->at == FEATURE_IN_CAMERA )
        *(int*)((char*)camera + f->offset) = value;
    else
        *(int*)((char*)&core->rules.features + f->offset) = value;
    if( strcmp(key, "camera_zoom") == 0 && value == REVCONFIG_CAMERA_WHEEL_PINNED )
        core->camera.zoom = camera->rest;
    if( f->at != FEATURE_IN_TABLE )
    {
        struct CameraRules const rules = GameCore_MakeCameraRules(camera);

        core->camera.zoom = Camera_ClampZoom(&rules, core->camera.zoom);
    }
    core->picture_dirty = true;
    return 1;
}

/* ---- the display ---- */

/* Those that are one of the device's options. `least` > `most`: any number may be set. */
static struct DisplayOption
{
    int setting;
    int option;
    int min;
    int max;
} const k_options[] = {
    { TORIRS_DISPLAY_UI_SCALE,
     RS_CS2_DEVICEOPTION_UI_SCALE,                                        RS_CS2_UI_SCALE_MIN,
     RS_CS2_UI_SCALE_MAX                                                                                                         },
    { TORIRS_DISPLAY_UI_SCALE_FILTER,
     RS_CS2_DEVICEOPTION_UI_SCALE_MODE,                                   RS_CS2_UI_SCALE_MODE_NEAREST,
     RS_CS2_UI_SCALE_MODE_BICUBIC                                                                                                },
    { TORIRS_DISPLAY_STRETCH_MODE,     RS_CS2_DEVICEOPTION_CLIENT_FIT,    0,                            RS_CS2_CLIENT_FIT_MAX    },
    { TORIRS_DISPLAY_MAX_PIXEL_HEIGHT,
     RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT,                                0,
     RS_CS2_MAX_PIXEL_HEIGHT_MAX                                                                                                 },
    { TORIRS_DISPLAY_MAX_PIXEL_WIDTH,
     RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH,                                 0,
     RS_CS2_MAX_PIXEL_WIDTH_MAX                                                                                                  },
    { TORIRS_DISPLAY_FRAME_FILTER,     RS_CS2_DEVICEOPTION_OUTPUT_FILTER, 0,                            RS_CS2_OUTPUT_FILTER_MAX },
    { TORIRS_DISPLAY_HIGH_DPI,
     RS_CS2_DEVICEOPTION_HIGH_DPI,                                        RS_CS2_HIGH_DPI_AUTO,
     RS_CS2_HIGH_DPI_MAX                                                                                                         },
};

static struct DisplayOption const*
find_display_option(int setting)
{
    for( size_t i = 0; i < sizeof(k_options) / sizeof(k_options[0]); i++ )
        if( k_options[i].setting == setting )
            return &k_options[i];
    return NULL;
}

/* What the settings show of the renderer. False: not one of these. */
static bool
renderer_setting(
    struct RS_CS2Host const* host,
    int setting,
    int* value,
    int* max)
{
    *max = TORIRS_RENDERER_COUNT - 1;
    if( setting == TORIRS_DISPLAY_RENDERER_ACTIVE )
        *value = host->renderer_active;
    else if( setting == TORIRS_DISPLAY_RENDERER_DEFAULT )
        *value = host->renderer_default;
    else if( setting == TORIRS_DISPLAY_RENDERERS_AVAILABLE )
    {
        *value = (int)host->renderer_available;
        *max = (1 << TORIRS_RENDERER_COUNT) - 1;
    }
    else if( setting == TORIRS_DISPLAY_RENDERER || setting == TORIRS_DISPLAY_RENDERER_REFUSED )
    {
        *value = setting == TORIRS_DISPLAY_RENDERER ? RS_CS2Host_RendererRequest(host)
                                                    : host->renderer_refused;
        *max = RS_CS2_RENDERER_MAX;
    }
    else
        return false;
    return host->renderer_active >= 0;
}

/* What the settings show of the canvas. False: not one of these. */
static bool
size_setting(
    struct GameCore const* core,
    int setting,
    int* value)
{
    struct Canvas const* const canvas = &core->canvas;
    /* A fixed window follows the picture, and nobody tells its size. */
    int const density = core->features.density_percent > 0 ? core->features.density_percent : 100;
    bool const fixed = core->picture.window_is_fixed;
    struct ClientScalePresent placed;

    if( canvas->width == 0 )
        return false; /* nothing was laid out yet */
    placed = Canvas_PlaceInWindow(
        canvas,
        fixed ? canvas->window_width * density / 100 : core->window_width,
        fixed ? canvas->window_height * density / 100 : core->window_height);
    switch( setting )
    {
    case TORIRS_DISPLAY_EFFECTIVE_UI_SCALE:
        *value = canvas->actual_percent > 0 ? canvas->actual_percent : 100;
        return true;
    case TORIRS_DISPLAY_LAYOUT_WIDTH:
        *value = canvas->width;
        return true;
    case TORIRS_DISPLAY_LAYOUT_HEIGHT:
        *value = canvas->height;
        return true;
    case TORIRS_DISPLAY_RENDER_WIDTH:
        *value = placed.render_w;
        return true;
    case TORIRS_DISPLAY_RENDER_HEIGHT:
        *value = placed.render_h;
        return true;
    case TORIRS_DISPLAY_OUTPUT_WIDTH:
        *value = placed.output.w;
        return true;
    case TORIRS_DISPLAY_OUTPUT_HEIGHT:
        *value = placed.output.h;
        return true;
    case TORIRS_DISPLAY_SCALE_ADJUSTED:
        *value = (canvas->rounded_to_whole ? TORIRS_DISPLAY_ADJUSTED_INTEGER_ROUNDED : 0) |
                 (canvas->lowered_to_max_size ? TORIRS_DISPLAY_ADJUSTED_LIMIT_RAISED : 0) |
                 (canvas->lowered_to_fit ? TORIRS_DISPLAY_ADJUSTED_LOWERED_TO_FIT : 0) |
                 (placed.integer_fell_back ? TORIRS_DISPLAY_ADJUSTED_INTEGER_FELL_BACK : 0);
        return true;
    default:
        return false;
    }
}

/* That another thread helps is the platform's own affair here: a plugin is told that there is no
 * such setting, and leaves its row out. */
static int
display_setting(
    void* user,
    int setting,
    int* out_value,
    int* out_min,
    int* out_max)
{
    struct GameCore* const core = user;
    struct RS_CS2Host* const host = core->cs2;
    struct DisplayOption const* const option = find_display_option(setting);
    int min = 0;
    int max = INT32_MAX;
    int value;

    if( option )
    {
        value = setting == TORIRS_DISPLAY_UI_SCALE ? RS_CS2Host_UiScalePercent(host)
                : setting == TORIRS_DISPLAY_UI_SCALE_FILTER
                    ? RS_CS2Host_UiScaleMode(host)
                    : RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, option->option);
        min = option->min;
        max = option->max;
    }
    else if( setting == TORIRS_DISPLAY_DENSITY )
        value = core->features.density_percent > 0 ? core->features.density_percent : 100;
    else if( setting == TORIRS_DISPLAY_WINDOW_FIXED )
    {
        value = host->window_mode == CS2VM_WINDOW_MODE_FIXED;
        max = 1;
    }
    else if(
        !size_setting(core, setting, &value) && !renderer_setting(host, setting, &value, &max) )
        return 0;
    if( out_value )
        *out_value = value;
    if( out_min )
        *out_min = min;
    if( out_max )
        *out_max = max;
    return 1;
}

static int
display_setting_set(
    void* user,
    int setting,
    int value)
{
    struct DisplayOption const* const option = find_display_option(setting);
    struct RS_CS2Host* const host = ((struct GameCore*)user)->cs2;

    if( setting == TORIRS_DISPLAY_RENDERER )
    {
        /* Only one that this client has: another would be kept, and refused at every start. */
        if( host->renderer_active < 0 || value < 0 || value > RS_CS2_RENDERER_MAX ||
            (value > 0 && !(host->renderer_available & 1u << (value - 1))) )
            return 0;
        host->renderer_picked = true;
    }
    else if( !option )
        return 0;
    RS_CS2Host_SetOption(
        host, RS_CS2_OPTION_DEVICE, option ? option->option : RS_CS2_DEVICEOPTION_RENDERER, value);
    return 1;
}

/* ---- telemetry ---- */

static void
client_telemetry(
    void* user,
    struct ToriRS_Telemetry* out)
{
    struct Plugins* const p = ((struct GameCore*)user)->plugins;
    struct ToriTelemetrySnapshot at;
    struct ToriTelemetryRates rates = { 0 };

    *out = (struct ToriRS_Telemetry){ .struct_size = sizeof(*out),
                                      .compiled = ToriTelemetry_Compiled() != 0,
                                      .on = ToriTelemetry_Master() != 0,
                                      .sample_serial = ++p->telemetry_requests };
    if( !out->compiled )
        return;
    ToriTelemetry_Snapshot(&at);
    /* A rate is between two askings, if they are not too far apart. */
    if( p->telemetry_at_us > 0 && at.at_us > p->telemetry_at_us &&
        at.at_us - p->telemetry_at_us <= 2000000u )
    {
        ToriTelemetry_Calibrate();
        ToriTelemetry_Rates(p->telemetry, &at, &rates);
        out->rated = true;
    }
    if( !p->telemetry )
        p->telemetry = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*p->telemetry));
    assert(p->telemetry);
    *p->telemetry = at;
    p->telemetry_at_us = at.at_us;
    out->us_per_frame = rates.us_per_frame;
    out->hooks_per_frame = rates.hooks_per_frame;
    out->events_per_min = rates.events_per_min;
    out->bytes_per_min = rates.bytes_per_min;
    out->upload_bytes_per_min = rates.upload_bytes_per_min;
    ToriTelemetry_FormatCost(&rates, out->cost, sizeof(out->cost));
    ToriTelemetry_FormatHeaviest(&rates, out->heaviest, 60);
    for( int i = 0; i < TORI_TELEM_SRC_COUNT && out->source_count < TORIRS_TELEMETRY_SOURCES_MAX;
         i++ )
    {
        enum ToriTelemetrySource const source = (enum ToriTelemetrySource)i;
        struct ToriRS_TelemetrySource* row;

        if( ToriTelemetry_SourceRetired(source) )
            continue;
        row = &out->sources[out->source_count++];
        snprintf(row->name, sizeof(row->name), "%s", ToriTelemetry_SourceName(source));
        row->on = ToriTelemetry_On(source) != 0;
        row->us_per_frame = rates.src[i].us_per_frame;
        row->hooks_per_frame = rates.src[i].hooks_per_frame;
        row->events_per_min = rates.src[i].events_per_min;
    }
}

/* `row`: of those above; -1: all of it. */
static int
client_telemetry_set(
    void* user,
    int row,
    bool on)
{
    if( !ToriTelemetry_Compiled() )
        return TORIRS_RESULT_UNSUPPORTED;
    if( row == -1 )
    {
        ToriTelemetry_SetMaster(on);
        RS_CS2Host_SetOption(
            ((struct GameCore*)user)->cs2,
            RS_CS2_OPTION_DEVICE,
            RS_CS2_DEVICEOPTION_TELEMETRY_OFF,
            !on);
        return TORIRS_RESULT_OK;
    }
    for( int i = 0; row >= 0 && i < TORI_TELEM_SRC_COUNT; i++ )
        if( !ToriTelemetry_SourceRetired((enum ToriTelemetrySource)i) && row-- == 0 )
        {
            ToriTelemetry_SetSource((enum ToriTelemetrySource)i, on);
            return TORIRS_RESULT_OK;
        }
    return TORIRS_RESULT_INVALID;
}

void
PluginExec_Settings(struct ToriRS_PluginEngine* t)
{
    t->feature_next = feature_next;
    t->feature_get = feature_get;
    t->feature_set = feature_set;
    t->display_setting = display_setting;
    t->display_setting_set = display_setting_set;
    t->client_telemetry = client_telemetry;
    t->client_telemetry_set = client_telemetry_set;
}
