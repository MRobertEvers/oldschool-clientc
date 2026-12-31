#include "revconfig_profile.h"

#include "revconfig_load.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
RevConfigProfile_Init(struct RevConfigProfile* profile)
{
    assert(profile);
    memset(profile, 0, sizeof(*profile));

    /* Not stated, for the three names and the two permissive extensions.
     * painter_draw_distance's and idle_logout_cycles' own sentinel is the 0
     * memset already left. */
    profile->features.ground_click_unbounded = -1;
    profile->features.ground_click_offmap = -1;
    profile->features.clienttype = -1;
    profile->features.on_mobile = -1;
    profile->features.inv_component_mirror = -1;
    profile->features.rebuild_keys_skip_tutorial_squares = -1;
    profile->music.song_waits_for_jingle = -1;
    profile->music.songs_repeat = -1;

    /* One default per key, spelled the same way the INI spells it. The has_
     * flags stay 0: nothing has been STATED yet, which is what lets the band
     * ends stay derived from a rest a later source may still move. */
    /* No screen cap, owned by the profile: the pacer's own rate is the draw
     * rate until a `[frame]` section says otherwise. */
    profile->frame.cap_fps = 0;
    profile->frame.cap_source = REVCONFIG_FRAME_CAP_REVCONFIG;
    profile->frame.has_cap_fps = 0;
    profile->frame.has_cap_source = 0;
    profile->frame.canvas_w = REVCONFIG_FRAME_CANVAS_W_DEFAULT;
    profile->frame.canvas_h = REVCONFIG_FRAME_CANVAS_H_DEFAULT;
    profile->frame.has_canvas_w = 0;
    profile->frame.has_canvas_h = 0;
    profile->frame.work_slice = WorkSliceRule_Default();
    profile->camera.rest = REVCONFIG_CAMERA_REST_DEFAULT;
    profile->camera.zoom_closest = REVCONFIG_CAMERA_ZOOM_CLOSEST_DEFAULT;
    profile->camera.zoom_furthest = REVCONFIG_CAMERA_ZOOM_FURTHEST_DEFAULT;
    profile->camera.wheel_step = REVCONFIG_CAMERA_WHEEL_STEP_DEFAULT;
    profile->camera.distance_scale = REVCONFIG_CAMERA_DISTANCE_SCALE_DEFAULT;
    profile->camera.viewport_zoom = REVCONFIG_CAMERA_VIEWPORT_ZOOM_DEFAULT;
    profile->camera.pitch_distance = REVCONFIG_CAMERA_PITCH_DISTANCE_DEFAULT;
    profile->camera.pitch_flattest = REVCONFIG_CAMERA_PITCH_FLATTEST_DEFAULT;
    profile->camera.pitch_steepest = REVCONFIG_CAMERA_PITCH_STEEPEST_DEFAULT;
    profile->camera.controls =
        REVCONFIG_CAMERA_CONTROL_MMB | REVCONFIG_CAMERA_CONTROL_ARROW_KEYS;
    /* Not an INI key -- the player's switch. @see enum RevConfigCameraWheel. */
    profile->camera.wheel = REVCONFIG_CAMERA_WHEEL_LIVE;
}

static void
profile_merge_features(
    struct RevConfigFeaturesItem* dst,
    struct RevConfigFeaturesItem const* src)
{
    assert(dst);
    assert(src);

    if( src->era[0] )
        memcpy(dst->era, src->era, sizeof(dst->era));
    if( src->ground_click_nearest[0] )
        memcpy(
            dst->ground_click_nearest,
            src->ground_click_nearest,
            sizeof(dst->ground_click_nearest));
    if( src->mover[0] )
        memcpy(dst->mover, src->mover, sizeof(dst->mover));
    if( src->ground_click_unbounded >= 0 )
        dst->ground_click_unbounded = src->ground_click_unbounded;
    if( src->ground_click_offmap >= 0 )
        dst->ground_click_offmap = src->ground_click_offmap;
    if( src->painter_draw_distance > 0 )
        dst->painter_draw_distance = src->painter_draw_distance;
    if( src->idle_logout_cycles > 0 )
        dst->idle_logout_cycles = src->idle_logout_cycles;
    if( src->clienttype >= 0 )
        dst->clienttype = src->clienttype;
    if( src->on_mobile >= 0 )
        dst->on_mobile = src->on_mobile;
    if( src->mouseover_text[0] )
        memcpy(dst->mouseover_text, src->mouseover_text, sizeof(dst->mouseover_text));
    if( src->inv_component_mirror >= 0 )
        dst->inv_component_mirror = src->inv_component_mirror;
    if( src->rebuild_keys_skip_tutorial_squares >= 0 )
        dst->rebuild_keys_skip_tutorial_squares = src->rebuild_keys_skip_tutorial_squares;
    if( src->wide_ids[0] )
        memcpy(dst->wide_ids, src->wide_ids, sizeof(dst->wide_ids));
    if( src->actor_spotanims[0] )
        memcpy(dst->actor_spotanims, src->actor_spotanims, sizeof(dst->actor_spotanims));
}

/*
 * The band ends nobody stated, from the rest that survived the merge.
 *
 * Run after every merge rather than at parse time, because the rest a
 * derivation should follow is the FINAL one: a lane whose ui.ini says
 * `rest=600` and whose boot manifest says `rest=900` wants the default band
 * around 900, and deriving at parse time would have handed it the band around
 * 600 and then let the rest walk out from under it.
 *
 * An end that a section did state is left exactly as stated, which is the
 * whole point of the has_ flags: `zoom_closest=60` on a phone must not lose
 * its floor because some later source restated the rest.
 */
static void
profile_camera_resolve_band(struct RevConfigCameraItem* camera)
{
    int closest;
    int furthest;

    assert(camera);
    assert(camera->rest > 0);

    revconfig_camera_default_band(camera->rest, &closest, &furthest);
    if( !camera->has_zoom_closest )
        camera->zoom_closest = closest;
    if( !camera->has_zoom_furthest )
        camera->zoom_furthest = furthest;

    /* An inverted band is not a camera anybody meant: app_world_camera_zooms
     * reads `closest < furthest` as "this revision zooms at all", so the two
     * keys crossing would take the wheel away rather than narrow it. Report
     * and keep the wider of the two, since a stated end is a deliberate one
     * and the derived partner is not. */
    if( camera->zoom_closest >= camera->zoom_furthest )
    {
        TORIRS_ERR("revconfig: [camera] zoom_closest=%d is not nearer than "
            "zoom_furthest=%d; widening to keep the band\n",
            camera->zoom_closest,
            camera->zoom_furthest);
        if( camera->has_zoom_closest )
            camera->zoom_furthest = camera->zoom_closest + 1;
        else
            camera->zoom_closest = camera->zoom_furthest - 1;
    }
}

/*
 * The pitch range, same rule as the band: crossed ends are a camera nobody
 * meant. Every consumer clamps `flattest <= pitch <= steepest`, so a crossed
 * pair would pin the camera at one angle with no way out of it -- and the
 * terrain clamp, which drives pitch UP toward steepest, would fight the drag
 * driving it down.
 */
static void
profile_camera_resolve_pitch(struct RevConfigCameraItem* camera)
{
    assert(camera);

    if( camera->pitch_flattest <= camera->pitch_steepest )
        return;
    TORIRS_ERR("revconfig: [camera] pitch_flattest=%d is not flatter than "
        "pitch_steepest=%d; widening to keep the range\n",
        camera->pitch_flattest,
        camera->pitch_steepest);
    /* A stated end is deliberate and its partner may only be a default, so the
     * default is the one that moves. */
    if( camera->has_pitch_flattest )
        camera->pitch_steepest = camera->pitch_flattest;
    else
        camera->pitch_flattest = camera->pitch_steepest;
}

/*
 * One `if` per key, and every one of them the same shape.
 *
 * There is no compound case left: while `zoom=` stated the rest, both band
 * ends and the camera model together, this function had to special-case the
 * order they were applied in and `zoom_closest=` had to reach past it to a
 * single end. Each key now merges on its own has_ flag, so a later source
 * restating one of them cannot disturb the other five.
 *
 * `wheel` is absent on purpose: no INI states it, so no merge carries it.
 * A profile carrying it would put the player's switch back under revision
 * control by the back door. @see enum RevConfigCameraWheel.
 */
static void
profile_merge_camera(
    struct RevConfigCameraItem* dst,
    struct RevConfigCameraItem const* src)
{
    assert(dst);
    assert(src);

    if( src->has_rest )
    {
        dst->rest = src->rest;
        dst->has_rest = 1;
    }
    if( src->has_zoom_closest )
    {
        dst->zoom_closest = src->zoom_closest;
        dst->has_zoom_closest = 1;
    }
    if( src->has_zoom_furthest )
    {
        dst->zoom_furthest = src->zoom_furthest;
        dst->has_zoom_furthest = 1;
    }
    if( src->has_wheel_step )
    {
        dst->wheel_step = src->wheel_step;
        dst->has_wheel_step = 1;
    }
    if( src->has_distance_scale )
    {
        dst->distance_scale = src->distance_scale;
        dst->has_distance_scale = 1;
    }
    if( src->has_viewport_zoom )
    {
        dst->viewport_zoom = src->viewport_zoom;
        dst->has_viewport_zoom = 1;
    }
    if( src->has_pitch_distance )
    {
        dst->pitch_distance = src->pitch_distance;
        dst->has_pitch_distance = 1;
    }
    if( src->has_pitch_flattest )
    {
        dst->pitch_flattest = src->pitch_flattest;
        dst->has_pitch_flattest = 1;
    }
    if( src->has_pitch_steepest )
    {
        dst->pitch_steepest = src->pitch_steepest;
        dst->has_pitch_steepest = 1;
    }
    if( src->has_controls )
    {
        dst->controls = src->controls;
        dst->has_controls = 1;
    }
    profile_camera_resolve_band(dst);
    profile_camera_resolve_pitch(dst);
}

static void
profile_merge_memory(
    struct RevConfigMemoryItem* dst,
    struct RevConfigMemoryItem const* src)
{
    assert(dst);
    assert(src);
    if( src->has_heap_mb )
    {
        dst->heap_mb = src->heap_mb;
        dst->has_heap_mb = 1;
    }
    if( src->has_heap_mb_webgl1 )
    {
        dst->heap_mb_webgl1 = src->heap_mb_webgl1;
        dst->has_heap_mb_webgl1 = 1;
    }
    if( src->has_heap_mb_min )
    {
        dst->heap_mb_min = src->heap_mb_min;
        dst->has_heap_mb_min = 1;
    }
    if( src->has_worker_heap_mb )
    {
        dst->worker_heap_mb = src->worker_heap_mb;
        dst->has_worker_heap_mb = 1;
    }
    if( src->has_archive_resident_mb )
    {
        dst->archive_resident_mb = src->archive_resident_mb;
        dst->has_archive_resident_mb = 1;
    }
    if( src->has_world_ahead_mb )
    {
        dst->world_ahead_mb = src->world_ahead_mb;
        dst->has_world_ahead_mb = 1;
    }
    if( src->has_chrome_widgets )
    {
        dst->chrome_widgets = src->chrome_widgets;
        dst->has_chrome_widgets = 1;
    }
    if( src->has_chrome_prims )
    {
        dst->chrome_prims = src->chrome_prims;
        dst->has_chrome_prims = 1;
    }
    if( src->has_cache_models )
    {
        dst->cache_models = src->cache_models;
        dst->has_cache_models = 1;
    }
    if( src->has_cache_sprites )
    {
        dst->cache_sprites = src->cache_sprites;
        dst->has_cache_sprites = 1;
    }
    if( src->has_cache_map_squares )
    {
        dst->cache_map_squares = src->cache_map_squares;
        dst->has_cache_map_squares = 1;
    }
    if( src->has_cache_locs )
    {
        dst->cache_locs = src->cache_locs;
        dst->has_cache_locs = 1;
    }
    if( src->has_cache_skeletal_mb )
    {
        dst->cache_skeletal_mb = src->cache_skeletal_mb;
        dst->has_cache_skeletal_mb = 1;
    }
    if( src->has_cache_npc_bodies_kb )
    {
        dst->cache_npc_bodies_kb = src->cache_npc_bodies_kb;
        dst->has_cache_npc_bodies_kb = 1;
    }
    if( src->has_keep_texture_archive )
    {
        dst->keep_texture_archive = src->keep_texture_archive;
        dst->has_keep_texture_archive = 1;
    }
    if( src->has_debug )
    {
        dst->debug = src->debug;
        dst->has_debug = 1;
    }
    if( src->has_debug_widgets )
    {
        dst->debug_widgets = src->debug_widgets;
        dst->has_debug_widgets = 1;
    }
    if( src->has_debug_prims )
    {
        dst->debug_prims = src->debug_prims;
        dst->has_debug_prims = 1;
    }
    if( src->has_model_scratch )
    {
        dst->model_scratch = src->model_scratch;
        dst->has_model_scratch = 1;
    }
    if( src->has_working_map )
    {
        dst->working_map = src->working_map;
        dst->has_working_map = 1;
    }
}

static void
profile_merge_music(
    struct RevConfigMusicItem* dst,
    struct RevConfigMusicItem const* src)
{
    if( src->soundfont[0] )
        memcpy(dst->soundfont, src->soundfont, sizeof(dst->soundfont));
    if( src->soundfont_file[0] )
        memcpy(dst->soundfont_file, src->soundfont_file, sizeof(dst->soundfont_file));
    if( src->title_song[0] )
        memcpy(dst->title_song, src->title_song, sizeof(dst->title_song));
    if( src->song_waits_for_jingle >= 0 )
        dst->song_waits_for_jingle = src->song_waits_for_jingle;
    if( src->songs_repeat >= 0 )
        dst->songs_repeat = src->songs_repeat;
}

static void
profile_merge_detail(
    struct RevConfigDetailItem* dst,
    struct RevConfigDetailItem const* src)
{
    assert(dst);
    assert(src);
    if( src->has_texture_size )
    {
        dst->texture_size = src->texture_size;
        dst->has_texture_size = 1;
    }
    if( src->has_texture_anim )
    {
        dst->texture_anim = src->texture_anim;
        dst->has_texture_anim = 1;
    }
    if( src->has_ground_untextured )
    {
        dst->ground_untextured = src->ground_untextured;
        dst->has_ground_untextured = 1;
    }
    if( src->has_ground_colour )
    {
        dst->ground_colour = src->ground_colour;
        dst->has_ground_colour = 1;
    }
    if( src->has_ground_light_divisor )
    {
        dst->ground_light_divisor = src->ground_light_divisor;
        dst->has_ground_light_divisor = 1;
    }
    if( src->has_ground_decor_keep )
    {
        dst->ground_decor_keep = src->ground_decor_keep;
        dst->has_ground_decor_keep = 1;
    }
    if( src->has_floor_high_detail )
    {
        dst->floor_high_detail = src->floor_high_detail;
        dst->has_floor_high_detail = 1;
    }
    if( src->has_loc_high_detail )
    {
        dst->loc_high_detail_skip = src->loc_high_detail_skip;
        dst->has_loc_high_detail = 1;
    }
    if( src->has_loc_low_detail_models )
    {
        dst->loc_low_detail_models = src->loc_low_detail_models;
        dst->has_loc_low_detail_models = 1;
    }
    if( src->has_build_level )
    {
        dst->build_current_level = src->build_current_level;
        dst->has_build_level = 1;
    }
    if( src->has_loc_change_other_level )
    {
        dst->loc_change_other_level_ignored = src->loc_change_other_level_ignored;
        dst->has_loc_change_other_level = 1;
    }
    if( src->has_unload_models )
    {
        dst->unload_models = src->unload_models;
        dst->has_unload_models = 1;
    }
    if( src->has_unload_models_keep_use )
    {
        dst->unload_models_keep_use = src->unload_models_keep_use;
        dst->has_unload_models_keep_use = 1;
    }
    if( src->has_crowd_players )
    {
        dst->crowd_players = src->crowd_players;
        dst->has_crowd_players = 1;
    }
    if( src->has_crowd_idle_anim )
    {
        dst->crowd_idle_anim = src->crowd_idle_anim;
        dst->has_crowd_idle_anim = 1;
    }
    if( src->has_sound )
    {
        dst->sound = src->sound;
        dst->has_sound = 1;
    }
    if( src->has_music )
    {
        dst->music = src->music;
        dst->has_music = 1;
    }
    if( src->has_stereo )
    {
        dst->stereo = src->stereo;
        dst->has_stereo = 1;
    }
    if( src->has_login_flag )
    {
        dst->login_flag = src->login_flag;
        dst->has_login_flag = 1;
    }
    if( src->has_ground_colour_table )
    {
        dst->ground_colour_table_count = src->ground_colour_table_count;
        memcpy(dst->ground_colour_table, src->ground_colour_table, sizeof(dst->ground_colour_table));
        dst->has_ground_colour_table = 1;
    }
    if( src->has_full_build_squares )
    {
        dst->full_build_square_count = src->full_build_square_count;
        memcpy(dst->full_build_squares, src->full_build_squares, sizeof(dst->full_build_squares));
        dst->has_full_build_squares = 1;
    }
}

void
RevConfigProfile_RequireDetail(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini)
{
    struct RevConfigDetailItem const* detail;
    char const* missing[24];
    int count = 0;

    assert(profile);
    detail = &profile->detail;
    if( !detail->has_texture_size )
        missing[count++] = "texture_size";
    if( !detail->has_texture_anim )
        missing[count++] = "texture_anim";
    if( !detail->has_ground_untextured )
        missing[count++] = "ground_untextured";
    if( !detail->has_ground_decor_keep )
        missing[count++] = "ground_decor_keep";
    if( !detail->has_floor_high_detail )
        missing[count++] = "floor_high_detail";
    if( !detail->has_loc_high_detail )
        missing[count++] = "loc_high_detail";
    if( !detail->has_loc_low_detail_models )
        missing[count++] = "loc_low_detail_models";
    if( !detail->has_build_level )
        missing[count++] = "build_level";
    if( !detail->has_loc_change_other_level )
        missing[count++] = "loc_change_other_level";
    if( !detail->has_unload_models )
        missing[count++] = "unload_models";
    if( !detail->has_crowd_players )
        missing[count++] = "crowd_players";
    if( !detail->has_sound )
        missing[count++] = "sound";
    if( !detail->has_music )
        missing[count++] = "music";
    if( !detail->has_stereo )
        missing[count++] = "stereo";
    if( !detail->has_login_flag )
        missing[count++] = "login_flag";
    /* What says how a rule is done, where that rule is on. */
    if( detail->ground_untextured && !detail->has_ground_colour )
        missing[count++] = "ground_colour";
    if( detail->ground_untextured && !detail->has_ground_light_divisor )
        missing[count++] = "ground_light_divisor";
    if( detail->ground_untextured &&
        detail->ground_colour == REVCONFIG_DETAIL_GROUND_COLOUR_TABLE &&
        detail->ground_colour_table_count == 0 )
        missing[count++] = "ground_colour_table";
    if( detail->build_current_level && !detail->has_full_build_squares )
        missing[count++] = "full_build_squares";
    if( detail->unload_models && !detail->has_unload_models_keep_use )
        missing[count++] = "unload_models_keep_use";
    if( detail->crowd_players > 0 && !detail->has_crowd_idle_anim )
        missing[count++] = "crowd_idle_anim";
    if( count == 0 )
        return;
    for( int i = 0; i < count; i++ )
        TORIRS_ERR("revconfig: [detail] %s= is not stated\n", missing[i]);
    TORIRS_ERR(
        "revconfig: every boot states what it shows and plays in [detail]%s (the cache "
        "INI, %s; the ui INI, %s; or the manifest's [revconfig:detail]) -- see "
        "revconfig/README.md\n",
        RevConfigLoad_IsLowMemory() ? " and [detail@lowmemory]" : "",
        cache_ini && cache_ini[0] ? cache_ini : "(none)",
        ui_ini && ui_ini[0] ? ui_ini : "(none)");
    abort();
}

int
RevConfigProfile_KeepsTextureArchive(struct RevConfigProfile const* profile)
{
    assert(profile);
    return !profile->memory.has_keep_texture_archive || profile->memory.keep_texture_archive;
}

int
RevConfigProfile_CacheSkeletalMb(struct RevConfigProfile const* profile)
{
    assert(profile);
    return profile->memory.has_cache_skeletal_mb ? profile->memory.cache_skeletal_mb : REVCONFIG_CACHE_SKELETAL_MB;
}

size_t
RevConfigProfile_CacheNpcBodiesBytes(struct RevConfigProfile const* profile)
{
    int kb = REVCONFIG_CACHE_NPC_BODIES_KB;

    assert(profile);
    if( profile->memory.has_cache_npc_bodies_kb )
        kb = profile->memory.cache_npc_bodies_kb;
    return (size_t)kb * 1024u;
}

void
RevConfigProfile_RequireMemory(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini)
{
    struct RevConfigMemoryItem const* memory;
    char const* missing[18];
    int count = 0;

    assert(profile);
    memory = &profile->memory;
    if( !memory->has_heap_mb )
        missing[count++] = "heap_mb";
    if( !memory->has_heap_mb_webgl1 )
        missing[count++] = "heap_mb_webgl1";
    if( !memory->has_heap_mb_min )
        missing[count++] = "heap_mb_min";
    if( !memory->has_worker_heap_mb )
        missing[count++] = "worker_heap_mb";
    if( !memory->has_archive_resident_mb )
        missing[count++] = "archive_resident_mb";
    if( !memory->has_world_ahead_mb )
        missing[count++] = "world_ahead_mb";
    if( !memory->has_chrome_widgets )
        missing[count++] = "chrome_widgets";
    if( !memory->has_chrome_prims )
        missing[count++] = "chrome_prims";
    if( !memory->has_cache_models )
        missing[count++] = "cache_models";
    if( !memory->has_cache_sprites )
        missing[count++] = "cache_sprites";
    if( !memory->has_cache_map_squares )
        missing[count++] = "cache_map_squares";
    if( !memory->has_cache_locs )
        missing[count++] = "cache_locs";
    if( !memory->has_debug )
        missing[count++] = "debug";
    if( !memory->has_debug_widgets )
        missing[count++] = "debug_widgets";
    if( !memory->has_debug_prims )
        missing[count++] = "debug_prims";
    if( !memory->has_model_scratch )
        missing[count++] = "model_scratch";
    if( !memory->has_working_map )
        missing[count++] = "working_map";
    if( count == 0 )
    {
        /* Debug off means its buffers are 0, and on means they are not: a
         * profile that says both cannot be read one way. */
        if( !memory->debug && (memory->debug_widgets != 0 || memory->debug_prims != 0) )
        {
            TORIRS_ERR("revconfig: [memory] debug=0 but debug_widgets=%d debug_prims=%d: "
                "with no developer chrome its buffers are 0\n",
                memory->debug_widgets, memory->debug_prims);
            abort();
        }
        if( memory->debug && (memory->debug_widgets == 0 || memory->debug_prims == 0) )
        {
            TORIRS_ERR("revconfig: [memory] debug=1 but debug_widgets=%d debug_prims=%d: "
                "the developer chrome needs both tables\n",
                memory->debug_widgets, memory->debug_prims);
            abort();
        }
        return;
    }
    for( int i = 0; i < count; i++ )
        TORIRS_ERR("revconfig: [memory] %s= is not stated\n", missing[i]);
    TORIRS_ERR("revconfig: every boot states its memory in [memory] (the cache INI, %s; "
        "the ui INI, %s; or the manifest's [revconfig:memory]) -- see revconfig/README.md\n",
        cache_ini && cache_ini[0] ? cache_ini : "(none)",
        ui_ini && ui_ini[0] ? ui_ini : "(none)");
    abort();
}

void
RevConfigProfile_RequireFeatures(
    struct RevConfigProfile const* profile,
    char const* ui_ini,
    char const* cache_ini)
{
    assert(profile);
    if( profile->features.wide_ids[0] == '\0' )
    {
        TORIRS_ERR("revconfig: [features] wide_ids= is not stated (`none` or a set; the cache "
            "INI, %s; or the ui INI, %s) -- every client revconfig states it\n",
            cache_ini && cache_ini[0] ? cache_ini : "(none)",
            ui_ini && ui_ini[0] ? ui_ini : "(none)");
        abort();
    }
    if( profile->features.actor_spotanims[0] == '\0' )
    {
        TORIRS_ERR("revconfig: [features] actor_spotanims= is not stated (merged, separate or "
            "separate_with_depth; the cache INI, %s; or the ui INI, %s) -- every client "
            "revconfig states it, see revconfig/README.md\n",
            cache_ini && cache_ini[0] ? cache_ini : "(none)",
            ui_ini && ui_ini[0] ? ui_ini : "(none)");
        abort();
    }
    if( profile->features.inv_component_mirror >= 0 &&
        profile->features.rebuild_keys_skip_tutorial_squares >= 0 )
        return;
    TORIRS_ERR("revconfig: [features] %s= is not stated (0 or 1; the cache "
        "INI, %s; or the ui INI, %s) -- every client revconfig states it, see "
        "revconfig/README.md\n",
        profile->features.inv_component_mirror < 0 ? "inv_component_mirror"
                                                   : "rebuild_keys_skip_tutorial_squares",
        cache_ini && cache_ini[0] ? cache_ini : "(none)",
        ui_ini && ui_ini[0] ? ui_ini : "(none)");
    abort();
}

void
RevConfigProfile_RequireMusic(struct RevConfigProfile const* profile)
{
    struct RevConfigMusicItem const* music;

    assert(profile);
    music = &profile->music;
    if( (!music->soundfont[0] && !music->soundfont_file[0]) ||
        (music->song_waits_for_jingle >= 0 && music->songs_repeat >= 0) )
        return;
    TORIRS_ERR(
        "revconfig: [music] %s= is not stated (0 or 1), and there is a soundfont= -- see "
        "revconfig/README.md\n",
        music->songs_repeat < 0 ? "songs_repeat" : "song_waits_for_jingle");
    abort();
}

/* Each key by itself. */
static void
profile_merge_work_slice(
    struct RevConfigFrameItem* dst,
    struct RevConfigFrameItem const* src)
{
    if( src->has_work_slice_fps )
    {
        memcpy(dst->work_slice.step_fps, src->work_slice.step_fps, sizeof(dst->work_slice.step_fps));
        dst->work_slice.step_count = src->work_slice.step_count;
    }
    if( src->has_work_slice_loading_bar )
        dst->work_slice.loading_bar = src->work_slice.loading_bar;
    if( src->has_work_slice_free_percent )
        dst->work_slice.free_percent = src->work_slice.free_percent;
    if( src->has_work_slice_near_ms )
        dst->work_slice.near_ms = src->work_slice.near_ms;
    dst->work_slice_refused |= src->work_slice_refused;
}

void
RevConfigProfile_RequireFrame(struct RevConfigProfile* profile)
{
    char const* const steps = getenv("TORIRS_WORK_SLICE_FPS");

    assert(profile);
    if( steps && !WorkSliceRule_ReadSteps(&profile->frame.work_slice, steps) )
    {
        TORIRS_ERR("TORIRS_WORK_SLICE_FPS=%s is no list of rates, fastest first (50,30,12)\n", steps);
        profile->frame.work_slice_refused = 1;
    }
    if( !profile->frame.work_slice_refused )
        return;
    TORIRS_ERR("revconfig: a work_slice key is refused (above) -- see revconfig/README.md\n");
    abort();
}

void
RevConfigProfile_AddItems(
    struct RevConfigProfile* profile,
    struct RevConfigItemBuffer const* items)
{
    assert(profile);
    assert(items);

    for( uint32_t i = 0; i < items->item_count; i++ )
    {
        struct RevConfigItem const* item = &items->items[i];
        if( item->kind == RCITEM_FEATURES )
            profile_merge_features(&profile->features, &item->u.features);
        else if( item->kind == RCITEM_CAMERA )
            profile_merge_camera(&profile->camera, &item->u.camera);
        else if( item->kind == RCITEM_MEMORY )
            profile_merge_memory(&profile->memory, &item->u.memory);
        else if( item->kind == RCITEM_DETAIL )
            profile_merge_detail(&profile->detail, &item->u.detail);
        else if( item->kind == RCITEM_MUSIC )
            profile_merge_music(&profile->music, &item->u.music);
        else if( item->kind == RCITEM_FRAME )
        {
            if( item->u.frame.has_cap_fps )
            {
                profile->frame.cap_fps = item->u.frame.cap_fps;
                profile->frame.has_cap_fps = 1;
            }
            if( item->u.frame.has_cap_source )
            {
                profile->frame.cap_source = item->u.frame.cap_source;
                profile->frame.has_cap_source = 1;
            }
            if( item->u.frame.has_canvas_w )
            {
                profile->frame.canvas_w = item->u.frame.canvas_w;
                profile->frame.has_canvas_w = 1;
            }
            if( item->u.frame.has_canvas_h )
            {
                profile->frame.canvas_h = item->u.frame.canvas_h;
                profile->frame.has_canvas_h = 1;
            }
            profile_merge_work_slice(&profile->frame, &item->u.frame);
        }
    }
}

/** Parse one source into `profile`. `prefix` NULL/"" is the unprefixed dialect. */
static void
profile_load_one(
    struct RevConfigProfile* profile,
    char const* path,
    char const* prefix)
{
    struct RevConfigBuffer* fields;
    struct RevConfigItemBuffer* items;

    assert(profile);
    assert(path);
    if( path[0] == '\0' )
        return;

    fields = revconfig_buffer_new(256);
    assert(fields);
    items = revconfig_item_buffer_new(64);
    assert(items);

    revconfig_load_fields_from_ini_prefixed(path, prefix, fields);
    revconfig_items_build(fields, items);
    RevConfigProfile_AddItems(profile, items);

    revconfig_item_buffer_free(items);
    revconfig_buffer_free(fields);
}

static char*
profile_trim(char* s)
{
    char* end;
    while( *s == ' ' || *s == '\t' )
        s++;
    end = s + strlen(s);
    while( end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n') )
        *--end = '\0';
    return s;
}

/* `[pack] revconfig = <name>` of the entry file. A missing file is not this
 * reader's to judge (every revconfig reader no-ops on it); a malformed
 * `[pack]` is a configuration fault and aborts. */
static void
profile_read_pack(
    struct RevConfigProfile* profile,
    char const* path)
{
    char line[1024];
    int in_pack = 0;
    int lineno = 0;
    FILE* f;

    assert(profile);
    assert(path);
    if( path[0] == '\0' )
        return;
    f = fopen(path, "rb");
    if( !f )
        return;
    while( fgets(line, sizeof(line), f) )
    {
        char* text;
        char* eq;
        char* key;
        char* value;

        lineno++;
        text = line;
        if( strchr(text, ';') )
            *strchr(text, ';') = '\0';
        if( strchr(text, '#') )
            *strchr(text, '#') = '\0';
        text = profile_trim(text);
        if( text[0] == '\0' )
            continue;
        if( text[0] == '[' )
        {
            in_pack = strcmp(text, "[pack]") == 0;
            continue;
        }
        if( !in_pack )
            continue;
        eq = strchr(text, '=');
        if( !eq )
        {
            TORIRS_ERR("revconfig: %s:%d: [pack] line has no '=': %s\n", path, lineno, text);
            fflush(stderr);
            abort();
        }
        *eq = '\0';
        key = profile_trim(text);
        value = profile_trim(eq + 1);
        if( strcmp(key, "revconfig") != 0 )
        {
            TORIRS_ERR("revconfig: %s:%d: [pack] %s is not a key the client reads "
                       "(only `revconfig = pack_revconfig_<rev>.ini`)\n",
                path, lineno, key);
            fflush(stderr);
            abort();
        }
        if( value[0] == '\0' || strchr(value, '/') || strchr(value, '\\') ||
            strlen(value) >= sizeof(profile->pack_revconfig) )
        {
            TORIRS_ERR("revconfig: %s:%d: [pack] revconfig = '%s' must be the pack "
                       "revconfig's file name, not a path (e.g. pack_revconfig_osrs243.ini)\n",
                path, lineno, value);
            fflush(stderr);
            abort();
        }
        snprintf(profile->pack_revconfig, sizeof(profile->pack_revconfig), "%s", value);
    }
    fclose(f);
}

void
RevConfigProfile_LoadSources(
    struct RevConfigProfile* profile,
    char const* ui_ini,
    char const* cache_ini,
    char const* inline_ini)
{
    assert(profile);
    /* Same order as RevConfigRefs_LoadSources: shared files first, the boot
     * manifest's own inline sections last. */
    /* A source the manifest does not name is absent: the check is here, the
     * loader asserts its path. */
    if( ui_ini )
        profile_load_one(profile, ui_ini, NULL);
    if( cache_ini )
    {
        profile_load_one(profile, cache_ini, NULL);
        profile_read_pack(profile, cache_ini);
    }
    if( inline_ini )
        profile_load_one(profile, inline_ini, "revconfig");
}

int
RevConfigProfile_CameraClampZoom(
    struct RevConfigProfile const* profile,
    int zoom)
{
    assert(profile);
    if( zoom < profile->camera.zoom_closest )
        zoom = profile->camera.zoom_closest;
    if( zoom > profile->camera.zoom_furthest )
        zoom = profile->camera.zoom_furthest;
    return zoom;
}
