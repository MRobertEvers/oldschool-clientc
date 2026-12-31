#include "revconfig_load.h"
#include "revconfig_profile.h"
#include "test_harness.h"

#include <stdlib.h>
#include <string.h>

/** Build the items one INI body describes and merge them into `profile`. */
static void
merge_ini(
    struct RevConfigProfile* profile,
    char const* ini)
{
    struct RevConfigBuffer* fields = revconfig_buffer_new(64);
    struct RevConfigItemBuffer* items = revconfig_item_buffer_new(16);

    TEST_ASSERT(fields && items, "alloc");
    revconfig_load_fields_from_ini_bytes((const uint8_t*)ini, (uint32_t)strlen(ini), fields);
    revconfig_items_build(fields, items);
    RevConfigProfile_AddItems(profile, items);

    revconfig_item_buffer_free(items);
    revconfig_buffer_free(fields);
}

void
test_profile(void)
{
    printf("TEST: profile\n");

    /* A profile that states nothing is the camera this tree shipped with, and
     * no feature stated at all. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        TEST_ASSERT(profile.features.era[0] == '\0', "era unstated");
        TEST_ASSERT(profile.features.ground_click_unbounded == -1, "unbounded unstated");
        TEST_ASSERT(profile.features.ground_click_offmap == -1, "offmap unstated");
        TEST_ASSERT(
            profile.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE, "default zoom clamped");
        TEST_ASSERT(
            profile.camera.zoom_closest == REVCONFIG_CAMERA_ZOOM_CLOSEST_DEFAULT, "default zoom min");
        TEST_ASSERT(
            profile.camera.zoom_furthest == REVCONFIG_CAMERA_ZOOM_FURTHEST_DEFAULT, "default zoom max");
        TEST_ASSERT(
            profile.camera.controls ==
                (REVCONFIG_CAMERA_CONTROL_MMB | REVCONFIG_CAMERA_CONTROL_ARROW_KEYS),
            "default controls both");
        TEST_ASSERT(
            profile.camera.wheel_step == REVCONFIG_CAMERA_WHEEL_STEP_DEFAULT,
            "default wheel step");
        TEST_ASSERT(
            profile.camera.distance_scale == REVCONFIG_CAMERA_DISTANCE_SCALE_DEFAULT,
            "default distance scale");
        TEST_ASSERT(
            profile.camera.pitch_distance == REVCONFIG_CAMERA_PITCH_DISTANCE_DEFAULT,
            "default pitch distance");
        TEST_ASSERT(
            profile.camera.pitch_flattest == REVCONFIG_CAMERA_PITCH_FLATTEST_DEFAULT,
            "default pitch flattest");
        TEST_ASSERT(
            profile.camera.pitch_steepest == REVCONFIG_CAMERA_PITCH_STEEPEST_DEFAULT,
            "default pitch steepest");
    }

    /* `[frame]` work_slice_*: a default for each, each moved by itself, any list that goes
     * down, and what is none of that refused (RevConfigProfile_RequireFrame aborts). */
    {
        static char const* const refused[] = {
            "work_slice_fps=\n",
            "work_slice_fps=30,50\n",
            "work_slice_fps=50,50\n",
            "work_slice_fps=50,,12\n",
            "work_slice_fps=50,fast\n",
            "work_slice_fps=50,30,\n",
            "work_slice_fps=1001\n",
            "work_slice_fps=50,0\n",
            "work_slice_fps=9,8,7,6,5,4,3,2,1\n",
            "work_slice_loading_bar=2\n",
            "work_slice_free_percent=0\n",
            "work_slice_near_ms=soon\n",
        };
        struct RevConfigProfile profile;
        struct WorkSliceRule const* const rule = &profile.frame.work_slice;

        RevConfigProfile_Init(&profile);
        TEST_ASSERT(
            rule->step_count == 3 && rule->step_fps[0] == 50 && rule->step_fps[1] == 30 &&
                rule->step_fps[2] == 12,
            "50, 30, 12 when nothing is said");
        TEST_ASSERT(
            rule->loading_bar == 1 && rule->free_percent == 25 && rule->near_ms == 1000,
            "and the rest");
        merge_ini(&profile, "[frame]\nwork_slice_fps=60, 25\nwork_slice_near_ms=1500\n");
        merge_ini(&profile, "[frame]\nwork_slice_loading_bar=0\n");
        TEST_ASSERT(
            rule->step_count == 2 && rule->step_fps[0] == 60 && rule->step_fps[1] == 25,
            "another list");
        TEST_ASSERT(WorkSliceRule_StepUs(rule, 1) == 40000, "25 a second is 40 ms");
        TEST_ASSERT(
            rule->loading_bar == 0 && rule->free_percent == 25 && rule->near_ms == 1500,
            "each key by itself");
        merge_ini(&profile, "[frame]\nwork_slice_fps=40\n");
        TEST_ASSERT(rule->step_count == 1 && rule->step_fps[0] == 40, "one number, no steps");
        TEST_ASSERT(!profile.frame.work_slice_refused, "nothing of it refused");
        RevConfigProfile_RequireFrame(&profile);
        for( size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++ )
        {
            char ini[128];

            RevConfigProfile_Init(&profile);
            snprintf(ini, sizeof(ini), "[frame]\n%s", refused[i]);
            merge_ini(&profile, ini);
            TEST_ASSERT(profile.frame.work_slice_refused, refused[i]);
        }
    }

    /*
     * `[memory]`: per key, later wins, as every other section; a stated key
     * says so in its has_ flag, and nothing has a default (the section is
     * required -- RevConfigProfile_RequireMemory aborts on a gap, which a
     * test cannot survive, so the gap is checked through the flags).
     */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        TEST_ASSERT(profile.memory.has_heap_mb == 0, "memory unstated before any source");
        merge_ini(
            &profile,
            "[memory]\n"
            "heap_mb=512\n"
            "heap_mb_webgl1=640\n"
            "heap_mb_min=384\n"
            "worker_heap_mb=128\n"
            "archive_resident_mb=48\n"
            "world_ahead_mb=0\n"
            "chrome_widgets=512\n"
            "chrome_prims=4096\n"
            "cache_models=384\n"
            "cache_sprites=256\n"
            "cache_map_squares=9\n"
            "cache_locs=512\n"
            "cache_skeletal_mb=8\n"
            "cache_npc_bodies_kb=300\n"
            "keep_texture_archive=0\n"
            "debug=1\n"
            "debug_widgets=256\n"
            "debug_prims=2048\n"
            "model_scratch=4096\n"
            "working_map=104\n");
        /* A second source -- the manifest's [revconfig:memory] -- moves one. */
        merge_ini(&profile, "[memory]\nheap_mb=256\n");
        TEST_ASSERT(profile.memory.heap_mb == 256, "memory heap_mb, later source wins");
        TEST_ASSERT(profile.memory.heap_mb_webgl1 == 640, "memory heap_mb_webgl1 kept");
        TEST_ASSERT(profile.memory.heap_mb_min == 384, "memory heap_mb_min");
        TEST_ASSERT(profile.memory.worker_heap_mb == 128, "memory worker_heap_mb");
        TEST_ASSERT(profile.memory.archive_resident_mb == 48, "memory archive_resident_mb");
        TEST_ASSERT(
            profile.memory.has_world_ahead_mb && profile.memory.world_ahead_mb == 0,
            "memory world_ahead_mb=0 is stated, not absent");
        TEST_ASSERT(profile.memory.chrome_widgets == 512, "memory chrome_widgets");
        TEST_ASSERT(profile.memory.chrome_prims == 4096, "memory chrome_prims");
        TEST_ASSERT(profile.memory.cache_map_squares == 9, "memory cache_map_squares");
        TEST_ASSERT(profile.memory.cache_locs == 512, "memory cache_locs");
        TEST_ASSERT(RevConfigProfile_CacheSkeletalMb(&profile) == 8, "memory cache_skeletal_mb");
        TEST_ASSERT(
            RevConfigProfile_CacheNpcBodiesBytes(&profile) == 300 * 1024,
            "memory cache_npc_bodies_kb");
        TEST_ASSERT(!RevConfigProfile_KeepsTextureArchive(&profile), "memory keep_texture_archive");
        TEST_ASSERT(profile.memory.debug == 1, "memory debug");
        TEST_ASSERT(profile.memory.debug_widgets == 256, "memory debug_widgets");
        TEST_ASSERT(profile.memory.debug_prims == 2048, "memory debug_prims");
        TEST_ASSERT(profile.memory.model_scratch == 4096, "memory model_scratch");
        TEST_ASSERT(profile.memory.working_map == 104, "memory working_map");
        TEST_ASSERT(
            profile.memory.has_heap_mb && profile.memory.has_heap_mb_webgl1 &&
                profile.memory.has_heap_mb_min && profile.memory.has_worker_heap_mb &&
                profile.memory.has_archive_resident_mb,
            "memory: every key stated");
        /* Satisfied: returns. */
        RevConfigProfile_RequireMemory(&profile, "ui.ini", "cache.ini");
    }

    /* A size that is not one is refused and leaves the key unstated. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[memory]\nheap_mb=0\nheap_mb_min=lots\narchive_resident_mb=8\n");
        TEST_ASSERT(profile.memory.has_heap_mb == 0, "memory heap_mb=0 refused");
        TEST_ASSERT(profile.memory.has_heap_mb_min == 0, "memory heap_mb_min=lots refused");
        TEST_ASSERT(profile.memory.archive_resident_mb == 8, "memory archive_resident_mb beside them");
    }

    /*
     * The pitch keys: the third zoom lever and the range it acts over.
     *
     * `pitch_distance=` is what the follow distance multiplies the pitch by,
     * and the reference's 3 is now a default rather than a literal in app.c --
     * where it sat beside four copies of the 128..383 range and a fifth in
     * 256ths. All of it is one statement here.
     */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(
            &profile,
            "[camera]\n"
            "pitch_distance=2\n"
            "pitch_flattest=160\n"
            "pitch_steepest=400\n");
        TEST_ASSERT(profile.camera.pitch_distance == 2, "pitch distance stated");
        TEST_ASSERT(profile.camera.pitch_flattest == 160, "pitch flattest stated");
        TEST_ASSERT(profile.camera.pitch_steepest == 400, "pitch steepest stated");

        /* 0 is a real answer -- a camera that does not pull back as it tips. */
        merge_ini(&profile, "[camera]\npitch_distance=0\n");
        TEST_ASSERT(profile.camera.pitch_distance == 0, "a flat pitch term is allowed");

        /* Past a quarter turn the eye is placed under the anchor. */
        merge_ini(&profile, "[camera]\npitch_steepest=900\n");
        TEST_ASSERT(profile.camera.pitch_steepest == 400, "past a quarter turn is refused");
        merge_ini(&profile, "[camera]\npitch_distance=40\n");
        TEST_ASSERT(profile.camera.pitch_distance == 0, "an absurd coefficient is refused");

        /* Crossed ends would pin the camera at one angle, with the terrain
         * clamp driving it up and the drag driving it down. */
        merge_ini(&profile, "[camera]\npitch_flattest=300\npitch_steepest=200\n");
        TEST_ASSERT(
            profile.camera.pitch_flattest <= profile.camera.pitch_steepest,
            "a crossed pitch range is widened");

        /* And it is independent of the zoom keys, like every other key here. */
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[camera]\npitch_distance=2\n");
        TEST_ASSERT(profile.camera.rest == REVCONFIG_CAMERA_REST_DEFAULT, "rest untouched");
        TEST_ASSERT(
            profile.camera.pitch_flattest == REVCONFIG_CAMERA_PITCH_FLATTEST_DEFAULT,
            "the range is not implied by the coefficient");
    }

    /*
     * Every key states ONE number, and each is an expression.
     *
     * This is the whole point of the section's shape: `zoom=fixed:<h>` /
     * `zoom=clamped:[a,b]` stated the rest, both band ends and the camera
     * model together, so no profile could restate one without restating the
     * other three. Six keys, six statements.
     */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(
            &profile,
            "[camera]\n"
            "rest=0x200\n"
            "zoom_closest=0x100\n"
            "zoom_furthest=8 * 100\n"
            "wheel_step=25\n"
            "distance_scale=70\n"
            "viewport_zoom=no\n");
        TEST_ASSERT(profile.camera.rest == 0x200, "rest expression");
        TEST_ASSERT(profile.camera.zoom_closest == 0x100, "closest expression");
        TEST_ASSERT(profile.camera.zoom_furthest == 800, "furthest expression");
        TEST_ASSERT(profile.camera.wheel_step == 25, "wheel step");
        TEST_ASSERT(profile.camera.distance_scale == 70, "distance scale");
        TEST_ASSERT(profile.camera.viewport_zoom == 0, "viewport zoom off");
        /* The player's switch is not a key and no section may reach it. */
        TEST_ASSERT(profile.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE, "wheel is not an INI key");

        /* A leftover comma is somebody writing the old `clamped:[a,b]` into a
         * key that takes one number. Refused, not read as its prefix. */
        merge_ini(&profile, "[camera]\nzoom_closest=240,2160\n");
        TEST_ASSERT(profile.camera.zoom_closest == 0x100, "a band in one key is refused");
    }

    /* A band end left unstated is derived from the rest that SURVIVED the
     * merge, not from the one in scope when it was parsed -- and a stated end
     * keeps its number when a later source moves the rest under it. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[camera]\nrest=600\n");
        TEST_ASSERT(profile.camera.zoom_closest == 240, "derived closest at 600");
        TEST_ASSERT(profile.camera.zoom_furthest == 2160, "derived furthest at 600");
        merge_ini(&profile, "[camera]\nrest=1000\n");
        TEST_ASSERT(profile.camera.zoom_closest == 400, "derived band follows the new rest");
        TEST_ASSERT(profile.camera.zoom_furthest == 3600, "and its far end too");
        merge_ini(&profile, "[camera]\nzoom_closest=60\n");
        merge_ini(&profile, "[camera]\nrest=600\n");
        TEST_ASSERT(profile.camera.zoom_closest == 60, "a STATED end is not re-derived");
        TEST_ASSERT(profile.camera.zoom_furthest == 2160, "its unstated partner still is");
    }

    /* distance_scale= is the device's dolly and is independent of the band:
     * stating it must not disturb where the camera rests or how far the wheel
     * may travel. Out-of-range is refused rather than clamped -- a percentage
     * nobody meant would arrive as a black frame or a camera inside the
     * player's head. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile,
            "[camera]\nzoom_closest=300\nzoom_furthest=1200\ndistance_scale=70\n");
        TEST_ASSERT(profile.camera.distance_scale == 70, "distance scale stated");
        TEST_ASSERT(profile.camera.zoom_closest == 300, "band untouched by the scale");
        TEST_ASSERT(profile.camera.rest == 600, "rest untouched by the scale");
        merge_ini(&profile, "[camera]\nwheel_step=25\n");
        TEST_ASSERT(profile.camera.distance_scale == 70, "scale survives another key");
        merge_ini(&profile, "[camera]\ndistance_scale=5\n");
        TEST_ASSERT(profile.camera.distance_scale == 70, "below the range is refused");
        merge_ini(&profile, "[camera]\ndistance_scale=1000\n");
        TEST_ASSERT(profile.camera.distance_scale == 70, "above the range is refused");
        merge_ini(&profile, "[camera]\ndistance_scale=130\n");
        TEST_ASSERT(profile.camera.distance_scale == 130, "scale overridden");
    }

    /* wheel_step= is its own key: a section that states only it keeps the
     * default band, and a later source can override it alone. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile,
            "[camera]\nzoom_closest=300\nzoom_furthest=1200\nwheel_step=25\n");
        TEST_ASSERT(profile.camera.wheel_step == 25, "wheel step stated");
        TEST_ASSERT(profile.camera.zoom_closest == 300, "band stated beside it");
        merge_ini(&profile, "[camera]\nwheel_step=100\n");
        TEST_ASSERT(profile.camera.wheel_step == 100, "wheel step overridden");
        TEST_ASSERT(profile.camera.zoom_closest == 300, "band survives wheel step override");
        TEST_ASSERT(profile.camera.zoom_furthest == 1200, "band far end survives");
        merge_ini(&profile, "[camera]\nzoom_closest=240\nzoom_furthest=2160\n");
        TEST_ASSERT(profile.camera.wheel_step == 100, "wheel step survives a band override");
    }

    /* The 2004 camera, which is now three ordinary keys instead of one
     * spelling: it rests at 600, takes neither viewport term, and orbits on
     * the arrow keys. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(
            &profile,
            "[camera]\n"
            "rest=600\n"
            "viewport_zoom=no\n"
            "controls=arrow_keys\n");
        /* The wheel stays live -- it is this client's gesture, not the
         * revision's. Losing it was the old combined key's doing, and there is
         * no longer a spelling that could take it away. */
        TEST_ASSERT(
            profile.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE, "wheel still live");
        TEST_ASSERT(profile.camera.viewport_zoom == 0, "no viewport term");
        TEST_ASSERT(profile.camera.rest == 600, "rest stated");
        TEST_ASSERT(
            profile.camera.controls == REVCONFIG_CAMERA_CONTROL_ARROW_KEYS, "arrow keys only");
        /* A band comes with it, so switching the wheel on in the settings has
         * somewhere to go. 40%..360% of the stated 600. */
        TEST_ASSERT(profile.camera.zoom_closest == 240, "derived band floor");
        TEST_ASSERT(profile.camera.zoom_furthest == 2160, "derived band top");
        TEST_ASSERT(
            RevConfigProfile_CameraClampZoom(&profile, 2000) == 2000, "inside the band");
        TEST_ASSERT(
            RevConfigProfile_CameraClampZoom(&profile, 100) == 240, "clamped to the floor");
    }

    /* Later source wins PER KEY: overriding controls must not put the zoom back
     * to its default. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile,
            "[camera]\nrest=600\nviewport_zoom=no\ncontrols=arrow_keys\n");
        merge_ini(&profile, "[camera]\ncontrols=mmb,arrow_keys\n");
        /* Every other key survives a later source restating only `controls=`.
         * `wheel` is not among them: it is the player's, and no source states
         * it at all. */
        TEST_ASSERT(profile.camera.viewport_zoom == 0, "camera model survives");
        TEST_ASSERT(profile.camera.rest == 600, "rest survives");
        TEST_ASSERT(profile.camera.zoom_closest == 240, "band survives");
        TEST_ASSERT(
            profile.camera.controls ==
                (REVCONFIG_CAMERA_CONTROL_MMB | REVCONFIG_CAMERA_CONTROL_ARROW_KEYS),
            "controls overridden");
    }

    /* Same rule for [features], and an unstated key stays unstated. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[features]\nera=osrs\nmover=frame\npainter_draw_distance=32\nidle_logout_cycles=4500\n");
        merge_ini(&profile, "[features]\nera=server_routed\n");
        TEST_ASSERT(strcmp(profile.features.era, "server_routed") == 0, "era overridden");
        TEST_ASSERT(strcmp(profile.features.mover, "frame") == 0, "mover survives");
        TEST_ASSERT(profile.features.painter_draw_distance == 32, "draw distance survives");
        TEST_ASSERT(profile.features.idle_logout_cycles == 4500, "idle logout survives");
        TEST_ASSERT(
            profile.features.ground_click_nearest[0] == '\0', "nearest still unstated");
        TEST_ASSERT(profile.features.mouseover_text[0] == '\0', "mouseover_text unstated");
        merge_ini(&profile, "[features]\nmouseover_text=cache\n");
        merge_ini(&profile, "[features]\nera=osrs\n");
        TEST_ASSERT(
            strcmp(profile.features.mouseover_text, "cache") == 0, "mouseover_text survives");
    }

    /* A malformed value is reported and ignored, not applied as zero: resting
     * the eye at the player's feet is not a better answer than the default.
     * The old `zoom=` spelling is refused the same way -- named in the loader
     * so it says what to write instead, rather than booting a silent default. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[camera]\nrest=\n");
        merge_ini(&profile, "[camera]\nzoom_closest=none\n");
        merge_ini(&profile, "[camera]\nviewport_zoom=sometimes\n");
        merge_ini(&profile, "[camera]\nzoom=clamped:[2160,240]\n");
        merge_ini(&profile, "[camera]\ncontrols=mmb,trackball\n");
        TEST_ASSERT(profile.camera.rest == REVCONFIG_CAMERA_REST_DEFAULT, "bad rest ignored");
        TEST_ASSERT(
            profile.camera.zoom_closest == REVCONFIG_CAMERA_ZOOM_CLOSEST_DEFAULT,
            "bad band end kept");
        TEST_ASSERT(profile.camera.viewport_zoom == 1, "bad viewport_zoom ignored");
        TEST_ASSERT(
            profile.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE, "the wheel is untouched");
        TEST_ASSERT(
            profile.camera.controls ==
                (REVCONFIG_CAMERA_CONTROL_MMB | REVCONFIG_CAMERA_CONTROL_ARROW_KEYS),
            "bad controls ignored whole");
    }

    /* Crossed band ends are widened rather than left inverted:
     * app_world_camera_zooms reads `closest < furthest` as "this camera
     * zooms", so a crossed pair would take the wheel away entirely. */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(&profile, "[camera]\nzoom_closest=900\nzoom_furthest=400\n");
        TEST_ASSERT(
            profile.camera.zoom_closest < profile.camera.zoom_furthest,
            "a crossed band still zooms");
        TEST_ASSERT(profile.camera.zoom_closest == 900, "the stated near end is kept");
    }

    /*
     * `[detail]`: each rule a key, per key later wins, no defaults.
     */
    {
        struct RevConfigProfile profile;
        RevConfigProfile_Init(&profile);
        merge_ini(
            &profile,
            "[detail]\n"
            "texture_size=64\n"
            "texture_anim=0\n"
            "ground_untextured=1\n"
            "ground_colour=table\n"
            "ground_colour_table=41, 39248\n"
            "ground_colour_table=41\n"
            "ground_light_divisor=160\n"
            "ground_decor_keep=active,forcedecor\n"
            "floor_high_detail=skip\n"
            "loc_high_detail=skip\n"
            "loc_low_detail_models=1\n"
            "build_level=current\n"
            "full_build_squares=33_71,33_72\n"
            "loc_change_other_level=ignore\n"
            "unload_models=1\n"
            "unload_models_keep_use=0x79\n"
            "crowd_players=50\n"
            "crowd_idle_anim=0\n"
            "sound=0\n"
            "music=0\n"
            "stereo=1\n"
            "login_flag=1\n");
        TEST_ASSERT(profile.detail.texture_size == 64, "detail texture_size");
        TEST_ASSERT(
            profile.detail.has_texture_anim && profile.detail.texture_anim == 0,
            "detail texture_anim=0 is stated");
        TEST_ASSERT(
            profile.detail.ground_colour == REVCONFIG_DETAIL_GROUND_COLOUR_TABLE,
            "detail ground_colour");
        TEST_ASSERT(
            profile.detail.ground_colour_table_count == 3,
            "detail ground_colour_table: each line appends");
        TEST_ASSERT(
            profile.detail.ground_colour_table[1] == 39248, "detail ground_colour_table entry");
        TEST_ASSERT(profile.detail.ground_light_divisor == 160, "detail ground_light_divisor");
        TEST_ASSERT(
            profile.detail.ground_decor_keep ==
                (REVCONFIG_DETAIL_DECOR_ACTIVE | REVCONFIG_DETAIL_DECOR_FORCEDECOR),
            "detail ground_decor_keep");
        TEST_ASSERT(
            profile.detail.floor_high_detail == REVCONFIG_DETAIL_FLOOR_SKIP,
            "detail floor_high_detail");
        TEST_ASSERT(profile.detail.loc_high_detail_skip == 1, "detail loc_high_detail");
        TEST_ASSERT(profile.detail.loc_low_detail_models == 1, "detail loc_low_detail_models");
        TEST_ASSERT(profile.detail.build_current_level == 1, "detail build_level");
        TEST_ASSERT(profile.detail.full_build_square_count == 2, "detail full_build_squares count");
        TEST_ASSERT(
            profile.detail.full_build_squares[1] == ((33 << 8) | 72),
            "detail full_build_squares entry");
        TEST_ASSERT(
            profile.detail.loc_change_other_level_ignored == 1, "detail loc_change_other_level");
        TEST_ASSERT(
            profile.detail.unload_models_keep_use == 0x79, "detail unload_models_keep_use, hex");
        TEST_ASSERT(profile.detail.crowd_players == 50, "detail crowd_players");
        TEST_ASSERT(profile.detail.sound == 0 && profile.detail.has_sound, "detail sound");
        /* A later source moves one key and keeps the rest. */
        merge_ini(&profile, "[detail]\nbuild_level=all\nground_decor_keep=all\n");
        TEST_ASSERT(profile.detail.build_current_level == 0, "detail build_level, later wins");
        TEST_ASSERT(
            profile.detail.ground_decor_keep == REVCONFIG_DETAIL_DECOR_ALL,
            "detail ground_decor_keep=all");
        TEST_ASSERT(profile.detail.texture_size == 64, "detail texture_size kept");
        /* A value that is not one is refused and leaves the key unstated. */
        {
            struct RevConfigProfile bad;
            RevConfigProfile_Init(&bad);
            merge_ini(&bad, "[detail]\ntexture_size=96\nfloor_high_detail=maybe\nsound=yes\n");
            TEST_ASSERT(!bad.detail.has_texture_size, "detail texture_size=96 refused");
            TEST_ASSERT(
                !bad.detail.has_floor_high_detail, "detail floor_high_detail=maybe refused");
            TEST_ASSERT(!bad.detail.has_sound, "detail sound=yes refused");
        }
        /* Every rule stated: returns. */
        RevConfigProfile_RequireDetail(&profile, "ui.ini", "cache.ini");
    }

    /*
     * `[section@lowmemory]`: skipped but in low memory mode, and then over the
     * plain section and over `@mobile`, key by key, wherever it stands.
     */
    {
        static char const ini[] = "[memory@lowmemory]\n"
                                  "world_ahead_mb=0\n"
                                  "cache_locs=5\n"
                                  "[memory]\n"
                                  "world_ahead_mb=8\n"
                                  "cache_locs=4096\n"
                                  "cache_models=1536\n"
                                  "[memory@mobile]\n"
                                  "cache_locs=512\n"
                                  "cache_models=700\n";
        struct RevConfigProfile normal;
        struct RevConfigProfile low;

        setenv("TORIRS_REVCONFIG_PLATFORM", "mobile", 1);
        RevConfigProfile_Init(&normal);
        merge_ini(&normal, ini);
        setenv("TORIRS_LOW_MEMORY", "1", 1);
        TEST_ASSERT(RevConfigLoad_IsLowMemory(), "low memory: the flag");
        RevConfigProfile_Init(&low);
        merge_ini(&low, ini);
        TEST_ASSERT(
            normal.memory.world_ahead_mb == 8, "low memory off: [memory@lowmemory] skipped");
        TEST_ASSERT(
            normal.memory.cache_locs == 512, "low memory off: [memory@mobile] over [memory]");
        TEST_ASSERT(
            low.memory.has_world_ahead_mb && low.memory.world_ahead_mb == 0,
            "low memory on: over [memory], though it stands before it");
        TEST_ASSERT(low.memory.cache_locs == 5, "low memory on: over [memory@mobile]");
        TEST_ASSERT(
            low.memory.cache_models == 700, "low memory on: a key it leaves out is as it was");

        /* Between sources the later one wins as ever: a manifest's plain key
         * (tools/check_lowmemory_blocks.py asks that it is meant), and its own
         * `[revconfig:memory@lowmemory]`. */
        merge_ini(
            &low, "[memory]\nworld_ahead_mb=3\ncache_locs=6\n[memory@lowmemory]\ncache_locs=7\n");
        TEST_ASSERT(low.memory.world_ahead_mb == 3, "low memory on: a later source's plain key");
        TEST_ASSERT(low.memory.cache_locs == 7, "low memory on: a later source's own block");
        {
            static char const manifest[] = "[revconfig:memory@lowmemory]\ncache_locs=9\n"
                                           "[memory@lowmemory]\ncache_locs=10\n";
            struct RevConfigBuffer* fields = revconfig_buffer_new(16);
            struct RevConfigItemBuffer* items = revconfig_item_buffer_new(4);

            revconfig_load_fields_from_ini_bytes_prefixed(
                (const uint8_t*)manifest, (uint32_t)(sizeof(manifest) - 1), "revconfig", fields);
            revconfig_items_build(fields, items);
            RevConfigProfile_AddItems(&low, items);
            TEST_ASSERT(low.memory.cache_locs == 9, "low memory on: a manifest's block");
            revconfig_item_buffer_free(items);
            revconfig_buffer_free(fields);
        }
        unsetenv("TORIRS_LOW_MEMORY");
        unsetenv("TORIRS_REVCONFIG_PLATFORM");
        TEST_ASSERT(!RevConfigLoad_IsLowMemory(), "low memory: off again");
    }

    /*
     * Every revision profile leaves nothing out in [detail], and in
     * [detail@lowmemory] what its era does: the 2004 clients build one level
     * from the hard-coded colour table at 64 texels, silent; Old School keeps
     * 128 texels, every level and its sound, mono.
     */
    {
        static struct
        {
            char const* path;
            int era_2004;
        } const k_rows[] = {
            { "../revconfig/rs225lc/client_revconfig_rs225lc.ini", 1 },
            { "../revconfig/rs245_2lc/client_revconfig_rs245_2lc.ini", 1 },
            { "../revconfig/rs289lc/client_revconfig_rs289lc.ini", 1 },
            { "../revconfig/osrs217/client_revconfig_osrs217.ini", 0 },
            { "../revconfig/osrs239/client_revconfig_osrs239.ini", 0 },
            { "../revconfig/osrs242/client_revconfig_osrs242.ini", 0 },
            { "../revconfig/osrs243/client_revconfig_osrs243.ini", 0 },
            { "../revconfig/osrs_kronos/client_revconfig_osrs_kronos.ini", 0 },
            { "../revconfig/osrs_static/client_revconfig_osrs_static.ini", 0 },
        };
        for( size_t i = 0; i < sizeof(k_rows) / sizeof(k_rows[0]); i++ )
        {
            struct RevConfigProfile profile;
            struct RevConfigDetailItem const* row = &profile.detail;

            RevConfigProfile_Init(&profile);
            RevConfigProfile_LoadSources(&profile, NULL, k_rows[i].path, NULL);
            /* Aborts naming the gap if a rule is missing. */
            RevConfigProfile_RequireDetail(&profile, NULL, k_rows[i].path);
            TEST_ASSERT(
                row->texture_size == 128 && row->texture_anim && !row->ground_untextured &&
                    row->ground_decor_keep == REVCONFIG_DETAIL_DECOR_ALL &&
                    row->floor_high_detail == REVCONFIG_DETAIL_FLOOR_KEEP &&
                    !row->loc_high_detail_skip && !row->loc_low_detail_models &&
                    !row->build_current_level && !row->loc_change_other_level_ignored &&
                    !row->unload_models && !row->crowd_players && row->sound && row->music &&
                    row->stereo && !row->login_flag,
                k_rows[i].path);
            TEST_ASSERT(
                RevConfigProfile_KeepsTextureArchive(&profile), "the texture archive is kept");
            TEST_ASSERT(profile.memory.world_ahead_mb > 0, "room for a second map");
            setenv("TORIRS_LOW_MEMORY", "1", 1);
            RevConfigProfile_Init(&profile);
            RevConfigProfile_LoadSources(&profile, NULL, k_rows[i].path, NULL);
            unsetenv("TORIRS_LOW_MEMORY");
            RevConfigProfile_RequireDetail(&profile, NULL, k_rows[i].path);
            TEST_ASSERT(profile.memory.world_ahead_mb == 0, "low memory: one map");
            if( k_rows[i].era_2004 )
            {
                TEST_ASSERT(row->texture_size == 64, "2004: textures halved to 64");
                TEST_ASSERT(row->texture_anim == 0, "2004: no texture scrolls");
                TEST_ASSERT(
                    row->ground_colour == REVCONFIG_DETAIL_GROUND_COLOUR_TABLE,
                    "2004: table colour");
                TEST_ASSERT(row->ground_colour_table_count == 50, "2004: World.field330 has 50");
                TEST_ASSERT(row->ground_colour_table[1] == 39248, "2004: water's colour");
                TEST_ASSERT(row->ground_light_divisor == 160, "2004: World.method93 divides by 160");
                TEST_ASSERT(row->build_current_level == 1, "2004: the player's level only");
                TEST_ASSERT(row->full_build_square_count == 3, "2004: 33,71..73 build whole");
                TEST_ASSERT(row->loc_high_detail_skip == 1, "2004: 0x10 locs skipped");
                TEST_ASSERT(row->sound == 0 && row->music == 0, "2004: silent");
                TEST_ASSERT(row->crowd_idle_anim == 0, "2004: idle crowd unanimated");
            }
            else
            {
                TEST_ASSERT(row->texture_size == 128, "OSRS: 128 texels whatever the mode");
                TEST_ASSERT(row->texture_anim == 1, "OSRS: textures still scroll");
                TEST_ASSERT(
                    row->ground_colour == REVCONFIG_DETAIL_GROUND_COLOUR_TEXTURE,
                    "OSRS: texture average");
                TEST_ASSERT(row->ground_light_divisor == 128, "OSRS: method3919 shifts by 7");
                TEST_ASSERT(row->build_current_level == 0, "OSRS: every level");
                TEST_ASSERT(
                    row->floor_high_detail == REVCONFIG_DETAIL_FLOOR_SKIP_UNLESS_BRIDGE,
                    "OSRS: a bridge keeps its high-detail floor");
                TEST_ASSERT(row->loc_high_detail_skip == 0, "OSRS: every loc placed");
                TEST_ASSERT(
                    row->ground_decor_keep & REVCONFIG_DETAIL_DECOR_BLOCKWALK,
                    "OSRS: blockwalk decor kept");
                TEST_ASSERT(row->sound == 1 && row->music == 1 && row->stereo == 0, "OSRS: sound, mono");
                TEST_ASSERT(row->crowd_idle_anim == 1, "OSRS: idle crowd still animates");
            }
            TEST_ASSERT(row->loc_low_detail_models == 1, "every era: a later loc model table is the low-detail one");
        }
    }
}
