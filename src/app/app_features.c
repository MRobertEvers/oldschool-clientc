/*
 * What this client behaves as: the revision's low-memory rules, and the
 * client-behaviour era with everything the revconfig, the manifest and the
 * environment state on top of it.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "log/torirs_log.h"
#include "torirs_env.h"
#if defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_window.h"
#endif

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * [memory] lowmem and the revision's [lowmem] row, as the subsystems read
 * them (struct ToriRS_LowMem): every rule the row states, or nothing at all
 * when the mode is off. RevConfigProfile_RequireLowmem has already refused a
 * row with a key missing.
 */
void
app_lowmem_resolve(
    struct RevConfigProfile const* profile,
    struct ToriRS_LowMem* out)
{
    struct RevConfigLowmemItem const* row;

    assert(profile);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->texture_size_max = 128;
    if( !profile->memory.lowmem )
        return;
    row = &profile->lowmem;
    _Static_assert(
        REVCONFIG_LOWMEM_GROUND_TABLE_MAX == TORIRS_LOWMEM_GROUND_TABLE_MAX,
        "the ground colour table travels whole");
    _Static_assert(
        REVCONFIG_LOWMEM_FULL_BUILD_SQUARES_MAX == TORIRS_LOWMEM_FULL_BUILD_SQUARES_MAX,
        "the full-build squares travel whole");
    out->on = 1;
    out->texture_size_max = (int16_t)row->texture_size;
    out->texture_anim_off = !row->texture_anim;
    out->ground_untextured = (uint8_t)row->ground_untextured;
    out->ground_colour_from_table = row->ground_colour == REVCONFIG_LOWMEM_GROUND_COLOUR_TABLE;
    out->ground_light_divisor = (uint16_t)row->ground_light_divisor;
    out->ground_colour_table_count = (uint8_t)row->ground_colour_table_count;
    memcpy(out->ground_colour_table, row->ground_colour_table, sizeof(out->ground_colour_table));
    out->ground_decor_filter = (row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_ALL) == 0;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_ACTIVE )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_ACTIVE;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_FORCEDECOR )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_FORCEDECOR;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_BLOCKWALK )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_BLOCKWALK;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_HIDDEN_OVERLAY )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_HIDDEN_OVERLAY;
    if( row->floor_high_detail == REVCONFIG_LOWMEM_FLOOR_SKIP )
        out->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP;
    else if( row->floor_high_detail == REVCONFIG_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE )
        out->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE;
    out->loc_high_detail_skip = (uint8_t)row->loc_high_detail_skip;
    out->loc_low_detail_models = (uint8_t)row->loc_low_detail_models;
    out->build_current_level = (uint8_t)row->build_current_level;
    out->full_build_square_count = (uint8_t)row->full_build_square_count;
    memcpy(out->full_build_squares, row->full_build_squares, sizeof(out->full_build_squares));
    out->loc_change_other_level_ignored = (uint8_t)row->loc_change_other_level_ignored;
    out->unload_models = (uint8_t)row->unload_models;
    out->unload_models_keep_use = (uint8_t)row->unload_models_keep_use;
    out->crowd_players = (uint16_t)row->crowd_players;
    out->crowd_idle_static = !row->crowd_idle_anim;
    out->no_sound = !row->sound;
    out->no_music = !row->music;
    out->mono = !row->stereo;
    out->login_flag = (uint8_t)row->login_flag;
}

/*
 * Client-behaviour era. Resolved unconditionally — an offline boot still
 * clicks locs, so it still needs an approach model.
 *
 * Precedence: manifest > env > revconfig `[features]` > derived from the
 * cache. The revconfig sits under the manifest and not over it because the
 * two answer different questions. `[features]` is a statement about the
 * REVISION, shared by every world that boots that profile; a manifest's
 * `[features:boot]` is a statement about one WORLD, and some of what it has
 * to say is not derivable from the cache at all — era=server_routed is a
 * property of the server, which a manifest can state over a cache whose
 * own profile would say osrs.
 */
void
app_features_init(
    struct App* app,
    struct AppConfig const* cfg)
{
    assert(app);
    assert(cfg);
    struct RevConfigFeaturesItem const* rc_features = &app->revconfig_profile.features;
    char const* era_name = cfg->features_era;

    /*
     * What the scripts are told this client is. Precedence, most specific
     * first: TORIRS_CLIENTTYPE / TORIRS_ON_MOBILE, the manifest's
     * `[ui:boot]` (which a profile's `[override:ui:boot]` writes), the
     * revconfig `[features]`, then the platform: a phone is the mobile
     * client (7, on_mobile -- the pair the cache's own script 1972 reads
     * as the mobile layout), everything else the desktop enhanced one.
     * In a browser the page says which (PlatformWeb_MobileDevice), and an iOS
     * browser is Jagex's iOS client, 8.
     */
    {
#if defined(TORIRS_PLATFORM_ANDROID)
        int clienttype = 7;
        int on_mobile = 1;
#elif defined(TORIRS_PLATFORM_WEB)
        int const device = PlatformWeb_MobileDevice();
        int clienttype = device == 2 ? 8 : device == 1 ? 7 : 10;
        int on_mobile = device != 0;
#else
        int clienttype = 10;
        int on_mobile = 0;
#endif
        char const* env_clienttype = getenv("TORIRS_CLIENTTYPE");
        char const* env_on_mobile = getenv("TORIRS_ON_MOBILE");
        if( rc_features->clienttype >= 0 )
            clienttype = rc_features->clienttype;
        if( rc_features->on_mobile >= 0 )
            on_mobile = rc_features->on_mobile;
        if( cfg->clienttype > 0 )
            clienttype = cfg->clienttype;
        if( cfg->on_mobile )
            on_mobile = cfg->on_mobile > 0;
        if( env_clienttype && env_clienttype[0] )
            clienttype = atoi(env_clienttype);
        if( env_on_mobile && env_on_mobile[0] )
            on_mobile = atoi(env_on_mobile) != 0;
        app->host.vms->client_type = clienttype;
        app->host.vms->on_mobile = on_mobile;
        TORIRS_REPORT(
            "app: clientscript identity: clienttype %d, on_mobile %d\n", clienttype, on_mobile);
        /*
         * The touch UI/input policy, resolved HERE and not in the frame
         * loop.
         *
         * It is what core.capability("touch") answers, and the frame loop
         * runs after PluginHost_Start: a plugin asking at on_start -- the
         * only place a key declaration can be made -- was told false on
         * every lane, measured, and then told true at frame 60 where
         * nothing was listening. A statement about the BOOT belongs at
         * boot.
         *
         * It follows the client IDENTITY, not just the platform: a run
         * that has told the cache's scripts it is the mobile client
         * (clienttype 7, or on_mobile) is running the phone's interface,
         * and a `touch` capability that answered false there made every
         * rule written against that lane measure nothing.
         *
         * TORIRS_TOUCH_UI is read as a NUMBER and outranks all of it, so
         * `=0` can take a mobile-identity run back to the desktop popup;
         * as a presence test it could only ever turn the policy on, which
         * left no way to say no.
         */
        {
#if defined(TORIRS_PLATFORM_ANDROID)
            int const touch_platform = 1;
#else
            int const touch_platform = 0;
#endif
            DeviceCaps_SetTouchUi(&app->device_caps, DeviceCaps_TouchUiRule(
                clienttype, on_mobile, touch_platform, torirs_env_touch_ui()));
            app->interact.touch_scroll = DeviceCaps_TouchUi(&app->device_caps);
        }
    }
    /* Who draws the mouseover line: on a cache whose own clientscripts
     * draw it for this identity, the native node stands down or both lines
     * paint. Unstated is the client. */
    if( !ToriRS_FeatureFacts_SetMouseoverText(&app->feature_facts, rc_features->mouseover_text) )
        TORIRS_ERR(
            "app: [features] mouseover_text must be client|cache, got '%s'\n",
            rc_features->mouseover_text);
    if( !era_name || !era_name[0] )
        era_name = getenv("TORIRS_FEATURES_ERA");
    if( !era_name || !era_name[0] )
    {
        era_name = rc_features->era;
        if( era_name[0] && !ToriRS_Features_ByName(era_name) )
            TORIRS_LOG(
                "app: [features] era must be lostcity|osrs|server_routed|osrs1, got '%s'\n",
                era_name);
    }
    struct ToriRS_FeatureTable const* era =
        era_name && era_name[0] ? ToriRS_Features_ByName(era_name) : NULL;
    if( era_name && era_name[0] && !era )
        TORIRS_ERR("app: unknown features era '%s', deriving from cache\n", era_name);
    /* Audio behaviour is era-dependent too: monophonic effects are a 2004
     * client property, not a general one. */
    if( !era )
        era = ToriRS_Features_ForCache(cfg->cache_game, cfg->cache_epoch, cfg->cache_revision);
    assert(era);

    /*
     * Per-item overrides on top of the era.
     *
     * The era getters hand back shared static singletons, so an override
     * has to be written into the app's own copy — otherwise one manifest
     * key would move the table every other boot in the process reads. This
     * is the copy app->features holds from here on; the singleton stays
     * the pristine statement of what the era is.
     */
    app->features = *era;
    /* The era is now known, so the two Attack options can take their boot
     * value; see app_attack_options_reset. */
    app_attack_options_reset(app);
    {
        char const* env = getenv("TORIRS_GROUND_CLICK_NEAREST");
        int model = -1;
        if( rc_features->ground_click_nearest[0] )
        {
            model = ToriRS_Features_NearestModelByName(rc_features->ground_click_nearest);
            if( model < 0 )
                TORIRS_LOG(
                    "app: [features] ground_click_nearest must be "
                    "ring3|box10_rect|none, got '%s'\n",
                    rc_features->ground_click_nearest);
        }
        if( cfg->features_ground_click_nearest_set )
            model = cfg->features_ground_click_nearest;
        if( env && env[0] )
        {
            int from_env = ToriRS_Features_NearestModelByName(env);
            if( from_env < 0 )
                TORIRS_LOG(
                    "app: TORIRS_GROUND_CLICK_NEAREST must be "
                    "ring3|box10_rect|none, got '%s'\n",
                    env);
            else
                model = from_env;
        }
        if( model >= 0 )
            app->features.ground_click_nearest_model = model;
    }
    /*
     * The two permissive ground-click extensions. Every era table leaves
     * them off — the client is deob-exact unless a boot asks otherwise —
     * so this is the only place either can be turned on.
     */
    if( rc_features->ground_click_unbounded >= 0 )
        app->features.ground_click_nearest_unbounded =
            rc_features->ground_click_unbounded;
    if( rc_features->ground_click_offmap >= 0 )
        app->features.ground_click_offmap_nearest = rc_features->ground_click_offmap;
    if( cfg->features_ground_click_unbounded )
        app->features.ground_click_nearest_unbounded = 1;
    if( cfg->features_ground_click_offmap )
        app->features.ground_click_offmap_nearest = 1;
    {
        char const* env = getenv("TORIRS_GROUND_CLICK_UNBOUNDED");
        if( env && env[0] )
            app->features.ground_click_nearest_unbounded = env[0] != '0';
        env = getenv("TORIRS_GROUND_CLICK_OFFMAP");
        if( env && env[0] )
            app->features.ground_click_offmap_nearest = env[0] != '0';
    }
    if( rc_features->painter_draw_distance > 0 )
    {
        if( rc_features->painter_draw_distance < TORIRS_PAINTER_DRAW_DISTANCE_MIN ||
            rc_features->painter_draw_distance > TORIRS_PAINTER_DRAW_DISTANCE_MAX )
            TORIRS_LOG(
                "app: [features] painter_draw_distance must be %d..%d, got %d\n",
                TORIRS_PAINTER_DRAW_DISTANCE_MIN,
                TORIRS_PAINTER_DRAW_DISTANCE_MAX,
                rc_features->painter_draw_distance);
        else
            app->features.painter_draw_distance = rc_features->painter_draw_distance;
    }
    if( cfg->features_painter_draw_distance_set )
        app->features.painter_draw_distance = cfg->features_painter_draw_distance;
    if( rc_features->idle_logout_cycles > 0 )
    {
        if( rc_features->idle_logout_cycles > TORIRS_IDLE_LOGOUT_CYCLES_MAX )
            TORIRS_LOG(
                "app: [features] idle_logout_cycles must be 1..%d, got %d\n",
                TORIRS_IDLE_LOGOUT_CYCLES_MAX,
                rc_features->idle_logout_cycles);
        else
            app->features.idle_logout_cycles = rc_features->idle_logout_cycles;
    }

    /*
     * The mover model, on top of the era.
     *
     * It needs an override where the other era fields do not, because
     * ToriRS_Features_ForCache decides the era from cache *lineage* and has
     * exactly one table for everything that is not dat2+oldschool -- so a
     * rev-377 or rev-634 boot lands on the lostcity table and inherits its
     * 2004 per-cycle mover. Those lanes are not reproducing the 2004
     * client, and `[features:boot] mover=frame` in their manifests is how
     * they say so. TORIRS_MOVER_MODEL is the same switch for an A/B without
     * editing a manifest.
     */
    {
        int model = -1;

        if( rc_features->mover[0] )
        {
            model = ToriRS_Features_MoverModelByName(rc_features->mover);
            if( model < 0 )
                TORIRS_LOG(
                    "app: [features] mover must be cycle|frame, got '%s'\n",
                    rc_features->mover);
        }
        if( cfg->features_mover_model_set )
            model = cfg->features_mover_model;
        {
            char const* env = getenv("TORIRS_MOVER_MODEL");
            if( env && env[0] )
            {
                int from_env = ToriRS_Features_MoverModelByName(env);
                if( from_env < 0 )
                    TORIRS_ERR(
                        "app: unknown TORIRS_MOVER_MODEL '%s' "
                        "(cycle|frame)\n",
                        env);
                else
                    model = from_env;
            }
        }
        if( model >= 0 )
            app->features.mover_model = model;
    }

    /* How a server REBUILD replaces the scene, on top of the era: the
     * manifest's `[features:boot] world_rebuild`, then the launch's
     * TORIRS_WORLD_REBUILD and the runs that must block whatever is said,
     * both inside App_WorldRebuildModeInit. */
    if( cfg->features_world_rebuild_model_set )
        app->features.world_rebuild_model = cfg->features_world_rebuild_model;
    App_WorldRebuildModeInit(app);

    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "app: features era=%s ground_click_nearest=%s "
            "unbounded=%d offmap=%d painter_draw_distance=%d\n",
            app->features.name,
            ToriRS_Features_NearestModelName(app->features.ground_click_nearest_model),
            app->features.ground_click_nearest_unbounded,
            app->features.ground_click_offmap_nearest,
            ToriRS_Features_PainterDrawDistance(&app->features));
    RS_Audio_SetFeatures(&app->audio, &app->features);
    /* And the world sim: the actor mover is era-dependent too (rev-239
     * integrates movement per rendered frame, the 2004 client per 20ms
     * cycle -- enum ToriRS_MoverModel). Pointed at app->features
     * rather than the singleton so a manifest override reaches it, and set
     * after the overrides above for the same reason. */
    World_SetFeatures(app->world, &app->features);
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "app: world mover=%s\n",
            ToriRS_Features_MoverModelName(World_MoverModel(app->world)));

    /* Model lighting: era defaults for the two xrsps-vs-Client-TS
     * divergences, then [render:light] overrides, then push the regimes
     * into toridraw (compiled-in actor/scene profiles unless overridden). */
    ToriRS_FeatureFacts_ResolveLight(
        &app->feature_facts, &app->features,
        cfg->light_npc_type_ambient_contrast_set, cfg->light_npc_type_ambient_contrast,
        cfg->light_player_head_ambient_set, cfg->light_player_head_ambient);

    {
        struct ToriDraw_LightProfile actor = *ToriDraw_LightActorProfile();
        struct ToriDraw_LightProfile scene = *ToriDraw_LightSceneProfile();
        int actor_override = 0;
        int scene_override = 0;

        if( cfg->light_actor_ambient_set )
        {
            actor.ambient = cfg->light_actor_ambient;
            actor_override = 1;
        }
        if( cfg->light_actor_attenuation_set )
        {
            actor.attenuation = cfg->light_actor_attenuation;
            actor_override = 1;
        }
        if( cfg->light_actor_set )
        {
            actor.src_x = cfg->light_actor_x;
            actor.src_y = cfg->light_actor_y;
            actor.src_z = cfg->light_actor_z;
            actor_override = 1;
        }
        if( cfg->light_scene_ambient_set )
        {
            scene.ambient = cfg->light_scene_ambient;
            scene_override = 1;
        }
        if( cfg->light_scene_attenuation_set )
        {
            scene.attenuation = cfg->light_scene_attenuation;
            scene_override = 1;
        }
        if( cfg->light_scene_set )
        {
            scene.src_x = cfg->light_scene_x;
            scene.src_y = cfg->light_scene_y;
            scene.src_z = cfg->light_scene_z;
            scene_override = 1;
        }
        if( actor_override || scene_override )
            ToriDraw_LightSetProfiles(
                actor_override ? &actor : NULL, scene_override ? &scene : NULL);
    }
    app->bridge.npc_light_uses_type_ambient_contrast =
        ToriRS_FeatureFacts_NpcTypeAmbientContrast(&app->feature_facts);
    app->bridge.player_head_light_ambient =
        ToriRS_FeatureFacts_PlayerHeadAmbient(&app->feature_facts);
}
