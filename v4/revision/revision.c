#include "revision/revision.h"

#include "cache/cache_wide_ids.h"
#include "engine/uitree_role_load.h"
#include "game/rs_title.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "revconfig/revconfig_load.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The person who starts the client can mend it. */
static void
exit_with_error(
    char const* why,
    char const* what)
{
    TORIRS_ERR("revision: %s: %s\n", why, what);
    exit(1);
}

/* What was recorded names the types of its own revision's cache, which the manifest says where to
 * find. False: the manifest's cache is it. */
static bool
use_recorded_cache(
    struct BootManifest* manifest,
    int revision)
{
    char const* const dir = manifest->cache_dir_for_revision;
    char const* const hole = strstr(dir, "{revision}");
    char why[128];

    if( revision <= 0 || revision == manifest->cache_revision )
        return false;
    if( !hole )
    {
        snprintf(
            why,
            sizeof(why),
            "the recording is of %d, the manifest's cache is of %d",
            revision,
            manifest->cache_revision);
        exit_with_error("[cache:boot] has no dir_for_revision", why);
    }
    snprintf(
        manifest->cache_dir,
        sizeof(manifest->cache_dir),
        "%.*s%d%s",
        (int)(hole - dir),
        dir,
        revision,
        hole + strlen("{revision}"));
    manifest->cache_revision = revision;
    return true;
}

/* False: the cache is another than the manifest's own. */
static bool
read_manifest(
    struct Revision* r,
    struct RevisionSource const* from)
{
    struct BootManifest const* const bm = &r->manifest;
    bool is_own;

    if( BootManifest_LoadFile(&r->manifest, from->manifest_path) != 0 )
        exit_with_error("the manifest does not load", from->manifest_path);
    if( from->recorded_protocol )
    {
        snprintf(r->manifest.rev_name, sizeof(r->manifest.rev_name), "%s", from->recorded_protocol);
        r->manifest.client_version = 0; /* its table's own */
    }
    is_own = !use_recorded_cache(&r->manifest, from->recorded_revision);
    r->cache = RSCache_ProfileForIdentity(
        bm->cache_game, bm->cache_epoch, bm->cache_revision, bm->cache_quirks);
    if( !r->cache.rev )
        exit_with_error(
            "[cache:boot] names a revision that no table describes", from->manifest_path);
    snprintf(r->protocol, sizeof(r->protocol), "%s", bm->rev_name);
    return is_own;
}

/* A manifest's [client:args] are v3's command line. This one of them turns low memory mode on in v4
 * too, as config.c does for its own: before RevConfig is read, which has blocks for it. */
static void
apply_low_memory_option(struct BootManifest const* manifest)
{
    for( int i = 0; i < manifest->client_arg_count; i++ )
        if( strcmp(manifest->client_args[i], "--low-memory") == 0 )
            setenv("TORIRS_LOW_MEMORY", "1", 1);
}

int
Revision_FindFont(
    struct Revision const* r,
    char const* name)
{
    assert(r);
    return RevConfigRefs_FontCacheId(&r->refs, name, r->cache.epoch == RSCACHE_EPOCH_DAT1);
}

/* [detail] says how much of the world and its sound is made; ToriRS_LowMem is what those who leave
 * something out read. */
static void
apply_detail_settings(struct Revision* r)
{
    struct RevConfigDetailItem const* const row = &r->profile.detail;
    struct ToriRS_LowMem* const to = &r->lowmem;
    int const decor = row->ground_decor_keep;

    _Static_assert(
        sizeof(to->ground_colour_table) == sizeof(row->ground_colour_table), "copied whole");
    _Static_assert(
        sizeof(to->full_build_squares) == sizeof(row->full_build_squares), "copied whole");
    to->texture_size_max = (int16_t)row->texture_size;
    to->texture_anim_off = !row->texture_anim;
    to->ground_untextured = (uint8_t)row->ground_untextured;
    to->ground_colour_from_table = row->ground_colour == REVCONFIG_DETAIL_GROUND_COLOUR_TABLE;
    to->ground_light_divisor = (uint16_t)row->ground_light_divisor;
    to->ground_colour_table_count = (uint8_t)row->ground_colour_table_count;
    memcpy(to->ground_colour_table, row->ground_colour_table, sizeof(to->ground_colour_table));
    to->ground_decor_filter = !(decor & REVCONFIG_DETAIL_DECOR_ALL);
    to->ground_decor_keep =
        (uint8_t)((decor & REVCONFIG_DETAIL_DECOR_ACTIVE ? TORIRS_LOWMEM_DECOR_KEEP_ACTIVE : 0) |
                  (decor & REVCONFIG_DETAIL_DECOR_FORCEDECOR ? TORIRS_LOWMEM_DECOR_KEEP_FORCEDECOR
                                                             : 0) |
                  (decor & REVCONFIG_DETAIL_DECOR_BLOCKWALK ? TORIRS_LOWMEM_DECOR_KEEP_BLOCKWALK
                                                            : 0) |
                  (decor & REVCONFIG_DETAIL_DECOR_HIDDEN_OVERLAY
                       ? TORIRS_LOWMEM_DECOR_KEEP_HIDDEN_OVERLAY
                       : 0));
    if( row->floor_high_detail == REVCONFIG_DETAIL_FLOOR_SKIP )
        to->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP;
    else if( row->floor_high_detail == REVCONFIG_DETAIL_FLOOR_SKIP_UNLESS_BRIDGE )
        to->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE;
    to->loc_high_detail_skip = (uint8_t)row->loc_high_detail_skip;
    to->loc_low_detail_models = (uint8_t)row->loc_low_detail_models;
    to->build_current_level = (uint8_t)row->build_current_level;
    to->full_build_square_count = (uint8_t)row->full_build_square_count;
    memcpy(to->full_build_squares, row->full_build_squares, sizeof(to->full_build_squares));
    to->loc_change_other_level_ignored = (uint8_t)row->loc_change_other_level_ignored;
    to->unload_models = (uint8_t)row->unload_models;
    to->unload_models_keep_use = (uint8_t)row->unload_models_keep_use;
    to->crowd_players = (uint16_t)row->crowd_players;
    to->crowd_idle_static = row->crowd_players > 0 && !row->crowd_idle_anim;
    to->no_sound = !row->sound;
    to->no_music = !row->music;
    to->mono = !row->stereo;
    to->login_flag = (uint8_t)row->login_flag;
}

static void
check_profile(struct Revision* r)
{
    char const* const ui = r->manifest.revconfig_ui;
    char const* const cache = r->manifest.revconfig_cache;

    if( RevConfigLoad_UnknownKeys() > 0 )
        exit_with_error("a RevConfig section does not read the keys named above", cache);
    RevConfigProfile_RequireMemory(&r->profile, ui, cache);
    RevConfigProfile_RequireFeatures(&r->profile, ui, cache);
    RevConfigProfile_RequireDetail(&r->profile, ui, cache);
    RevConfigProfile_RequireFrame(&r->profile);
    r->actor_spotanims = ToriRS_Features_ActorSpotanimsByName(r->profile.features.actor_spotanims);
    if( r->actor_spotanims == TORIRS_ACTOR_SPOTANIMS_UNSTATED )
        exit_with_error(
            "[features] actor_spotanims is none that there is",
            r->profile.features.actor_spotanims);
}

/* A world of ours may have a cache that packs were built into, and in it ids that are wider than
 * Jagex's: a revision derived from his, of the cache and of the protocol. RevConfig says which, and
 * the cache's own stamp has to agree (cache/cache_wide_ids.h). As v3. */
static void
apply_pack_format(struct Revision* r)
{
    char const* const said = r->profile.features.wide_ids;
    char const* const pack = r->profile.pack_revconfig;
    struct RSCache_Rev const* const base = r->cache.rev;
    struct RSCache_Rev const* wide;
    uint32_t mask = 0;
    char why[1024];
    char bad[64];

    if( said[0] && strcmp(said, "none") != 0 && !RSCache_WideParse(said, &mask, bad, sizeof(bad)) )
        exit_with_error("[features] wide_ids names what has no wide form", bad);
    if( pack[0] && !RSCache_PackStampNameOf(pack, r->pack, sizeof(r->pack)) )
        exit_with_error("[pack] revconfig is not a pack revconfig's file name", pack);
    if( !CacheWide_Agree(mask, r->pack, r->manifest.cache_dir, why, sizeof(why)) )
        exit_with_error("the cache is not the one that RevConfig is for", why);
    if( mask == 0 )
        return;
    wide = RSCache_RevDerivedClient(base, mask);
    if( !wide )
        exit_with_error("[features] wide_ids: this revision has no such form", said);
    r->cache = RSCache_ProfileFromRev(wide);
    if( !r->protocol[0] )
        return;
    if( strcmp(r->protocol, base->name) != 0 )
        exit_with_error("[features] wide_ids: this protocol has no such form", r->protocol);
    snprintf(r->protocol, sizeof(r->protocol), "%s", wide->name);
}

/* The era's table, then what RevConfig says of the revision, then what the manifest says of the one
 * world. */
static void
choose_features(struct Revision* r)
{
    struct RevConfigFeaturesItem const* const rc = &r->profile.features;
    struct BootManifest const* const bm = &r->manifest;
    char const* const era = bm->features_era[0] ? bm->features_era : rc->era;
    struct ToriRS_FeatureTable const* const table =
        era[0] ? ToriRS_Features_ByName(era)
               : ToriRS_Features_ForCache(bm->cache_game, bm->cache_epoch, bm->cache_revision);
    struct ToriRS_FeatureTable* const f = &r->features;

    if( !table )
        exit_with_error("[features] era is none that there is", era);
    *f = *table;
    if( rc->ground_click_nearest[0] )
        f->ground_click_nearest_model =
            ToriRS_Features_NearestModelByName(rc->ground_click_nearest);
    if( bm->features_ground_click_nearest >= 0 )
        f->ground_click_nearest_model = bm->features_ground_click_nearest;
    if( f->ground_click_nearest_model < 0 )
        exit_with_error(
            "[features] ground_click_nearest is none that there is", rc->ground_click_nearest);
    if( rc->ground_click_unbounded >= 0 )
        f->ground_click_nearest_unbounded = rc->ground_click_unbounded;
    if( bm->features_ground_click_unbounded >= 0 )
        f->ground_click_nearest_unbounded = bm->features_ground_click_unbounded;
    if( rc->ground_click_offmap >= 0 )
        f->ground_click_offmap_nearest = rc->ground_click_offmap;
    if( bm->features_ground_click_offmap >= 0 )
        f->ground_click_offmap_nearest = bm->features_ground_click_offmap;
    if( rc->painter_draw_distance > 0 )
        f->painter_draw_distance = rc->painter_draw_distance;
    if( bm->features_painter_draw_distance > 0 )
        f->painter_draw_distance = bm->features_painter_draw_distance;
    if( rc->idle_logout_cycles > 0 )
        f->idle_logout_cycles = rc->idle_logout_cycles;
    if( rc->mover[0] )
        f->mover_model = ToriRS_Features_MoverModelByName(rc->mover);
    if( bm->features_mover_model >= 0 )
        f->mover_model = bm->features_mover_model;
    if( (int)f->mover_model < 0 )
        exit_with_error("[features] mover is none that there is", rc->mover);

    ToriRS_FeatureFacts_ResolveLight(
        &r->facts,
        f,
        bm->npc_type_ambient_contrast_set,
        bm->npc_type_ambient_contrast,
        bm->player_head_ambient_set,
        bm->player_head_ambient);
    if( !ToriRS_FeatureFacts_SetMouseoverText(&r->facts, rc->mouseover_text) )
        exit_with_error("[features] mouseover_text is not client or cache", rc->mouseover_text);
}

static void*
shrink_array(
    void* array,
    int count,
    size_t entry_size)
{
    void* const exact =
        count > 0 ? ToriMem_Realloc(ToriMem_Ui(), array, (size_t)count * entry_size) : array;

    assert(exact || count == 0);
    return exact;
}

/* v3 doubles its arrays while it reads. From now on they are only read: 300 KB less. */
static void
shrink_manifest(struct UIBuilderManifest* m)
{
    m->sprites = shrink_array(m->sprites, m->sprite_count, sizeof(*m->sprites));
    m->fonts = shrink_array(m->fonts, m->font_count, sizeof(*m->fonts));
    m->components = shrink_array(m->components, m->component_count, sizeof(*m->components));
    m->invs = shrink_array(m->invs, m->inv_count, sizeof(*m->invs));
    m->ops = shrink_array(m->ops, m->op_count, sizeof(*m->ops));
    m->hotkeys = shrink_array(m->hotkeys, m->hotkey_count, sizeof(*m->hotkeys));
}

/* The frame that the client makes for a cache which has none. */
static void
read_gameframe(struct Revision* r)
{
    enum
    {
        LOGIC_CS1 = 1 /* app.h's: the cache's interfaces have conditions, and no scripts */
    };
    struct UIBuilderManifestSources const from = {
        .ui_ini_path = r->manifest.revconfig_ui,
        .cache_ini_path = r->manifest.revconfig_cache,
        .inline_ini_path = r->manifest.revconfig_inline,
        .root_interface_id = -1,
        .layout_group = "fixed",
    };

    uibuilder_manifest_init(&r->gameframe);
    if( r->manifest.ui_logic == LOGIC_CS1 )
        (void)uibuilder_manifest_from_sources(&r->gameframe, &from);
    shrink_manifest(&r->gameframe);
}

/* The title is a group of its own among RevConfig's components. */
static void
read_title(struct Revision* r)
{
    struct UIBuilderManifestSources const from = {
        .ui_ini_path = r->manifest.revconfig_ui,
        .cache_ini_path = r->manifest.revconfig_cache,
        .inline_ini_path = r->manifest.revconfig_inline,
        .root_interface_id = -1,
        .layout_group = APP_TITLE_LAYOUT_GROUP,
    };

    uibuilder_manifest_init(&r->title);
    (void)uibuilder_manifest_from_sources(&r->title, &from);
    shrink_manifest(&r->title);
}

/* One reader after the other: each opens and parses the files for itself. */
static void
read_revconfig(struct Revision* r)
{
    char const* const ui = r->manifest.revconfig_ui;
    char const* const cache = r->manifest.revconfig_cache;
    char const* const in_manifest = r->manifest.revconfig_inline;

    RevConfigRefs_Init(&r->refs);
    RevConfigRefs_LoadSources(&r->refs, ui, cache, in_manifest);
    RS_LoginReplies_Init(&r->texts);
    RS_LoginReplies_LoadSources(&r->texts, ui, cache, in_manifest);
    RS_Preload_Init(&r->preload);
    RS_Preload_LoadSources(&r->preload, ui, cache, in_manifest);
    RevConfigProfile_Init(&r->profile);
    RevConfigProfile_LoadSources(&r->profile, ui, cache, in_manifest);
    /* After the refs: a role may name an interface by its name. */
    UITreeRoleLoad_LoadSources(&r->component_roles, &r->refs, ui, cache, in_manifest);
    read_title(r);
    read_gameframe(r);
}

struct Revision*
Revision_Load(struct RevisionSource from)
{
    struct Revision* const r = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*r));
    bool has_own_cache;

    assert(r);
    assert(from.manifest_path);
    has_own_cache = read_manifest(r, &from);
    apply_low_memory_option(&r->manifest);
    r->low_memory = RevConfigLoad_IsLowMemory();
    read_revconfig(r);
    check_profile(r);
    if( has_own_cache ) /* another is Jagex's, and no pack is in it */
        apply_pack_format(r);
    apply_detail_settings(r);
    choose_features(r);
    return r;
}

void
Revision_Free(struct Revision* r)
{
    if( !r )
        return;
    uibuilder_manifest_free(&r->title);
    uibuilder_manifest_free(&r->gameframe);
    UITree_RoleTableFree(&r->component_roles);
    RS_Preload_Free(&r->preload);
    RS_LoginReplies_Free(&r->texts);
    RevConfigRefs_Free(&r->refs);
    ToriMem_Free(ToriMem_Process(), r);
}
