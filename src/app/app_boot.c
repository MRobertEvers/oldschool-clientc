/*
 * Boot sequencing: the warm gameframe bake, the title swap, boot-bar captions,
 * and the async polls that gate readiness.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "app/app_internal.h"
#include "torirs_env.h"
#include "game/rs_server_state.h"
#include "mem/torirs_mem.h"

#include "cs2vm2.h"
#include "boot_telemetry.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/dat2/dat2_buildcache.h"
#include "cache/cache_wide_ids.h"
#include "rscache_rev.h"

/* IF_OPENSUB wrapper: mount a cache interface pack under a component slot of an
 * already-open root, then relayout + re-request CS1 over the new subtree. Runs
 * on the serial main queue so a mount a packet triggers completes before the
 * next packet is popped (packet order holds), mirroring rs_ui_slots' slot mount.
 * type -1 means close (unmount via CreateTask_InterfaceOpenSub with iface<=0). */
struct Task_OpenSubRefresh
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    int target_uid;
    int interface_id;
    int type;
    /* IF_MOVESUB: the slot the group is moved OUT of (-1: an open or a
     * close). The group's nodes are relinked under target_uid, not closed
     * and re-baked (class415.method9481). */
    int move_from_uid;
};

/* Private to this unit, declared up front so definition order is free. */
static void
app_boot_apply_device_check(struct App* app);
static int
app_boot_bake_is_quiet(struct App const* app);
static int
app_boot_bar_font_scene_id(struct App* app);
static enum ToriRS_TaskStep
Task_AppBoot_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass);
static void
Task_AppBoot_Free(struct ToriRS_Task* base);
static void
app_open_tree(
    struct App* app,
    int interface_id,
    char const* layout_group,
    char const* layout_group_exclude,
    bool keep_unopened_groups);
static enum ToriRS_TaskStep
Task_OpenSubRefresh_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass);
static void
Task_OpenSubRefresh_Free(struct ToriRS_Task* base);
static void
app_enqueue_open_sub(
    struct App* app,
    int target_uid,
    int interface_id,
    int type);

/**
 * Seed one audio volume varp, when this revision has it.
 *
 * The four ids are the osrs243 gameframe's (RS_CS2_VARP_*). An older cache
 * does not declare them all -- OS1 has no 3796 -- and the strict varp table
 * logs a write to an undeclared varp as a fault and drops it. "Does this
 * cache have the varp?" is a question about the revision, asked here at the
 * one site that writes these before any server is heard from.
 */
static void
app_boot_seed_volume_varp(
    struct App* app,
    int id,
    int value)
{
    assert(app);
    if( VarPManager_Slot(&app->varps, id) < 0 )
        return;
    VarPManager_SetVarpOptimistic(&app->varps, id, value);
}

/**
 * Tell the provider which cache it is reading.
 *
 * The profile is what rscache's decoders consult instead of a bare revision number.
 * Resolving it here, once, is the point: era information used to reach decoders as
 * whichever JS5 archive counter the record happened to come from — a per-archive value
 * whose units differ between eras — or as a flag constant spelled out at the call site.
 *
 * The manifest states all four identity fields (game, epoch, revision, quirks).
 * RSCache_ProfileForIdentity returns them verbatim and borrows codec pins from the
 * revision registry on an exact match. There is no nearest-lower fallback and no
 * guessing from the container alone.
 */
void
app_provider_set_cache_profile(
    struct App* app,
    struct AppConfig const* cfg)
{
    assert(app);
    assert(app->provider);
    assert(cfg->cache_identity_set && "manifest must state [cache:boot] identity");

    /* The revision app_wide_ids_settle picked: the identity's table, or the
     * one derived from it for the cache's wide ids. An identity with no table
     * stops below, naming itself. */
    struct RSCache profile =
        app->revisions.cache ? RSCache_ProfileFromRev(app->revisions.cache)
                       : RSCache_ProfileForIdentity(cfg->cache_game, cfg->cache_epoch,
                                                    cfg->cache_revision, cfg->cache_quirks);

    char quirks_buf[32];
    RSCache_QuirksName(profile.quirks, quirks_buf, (int)sizeof(quirks_buf));
    TORIRS_LOG(
        "app: cache profile epoch=%s game=%s revision=%d quirks=%s\n",
        RSCache_EpochName(profile.epoch),
        RSCache_GameName(profile.game),
        profile.revision,
        quirks_buf);
    /* Every decoder reads its layouts from the revision table; an identity the
     * registry (3rd/rscache/include/rscache_revs.h) does not list cannot be
     * decoded, so it stops here, naming itself, rather than at the first record. */
    if( !profile.rev )
        TORIRS_ERR(
            "app: no rscache revision table for epoch=%s game=%s revision=%d quirks=%s\n",
            RSCache_EpochName(profile.epoch),
            RSCache_GameName(profile.game),
            profile.revision,
            quirks_buf);
    assert(profile.rev);
    if( ToriTelemetry_DebugEnv("TORIRS_TRACE_NATIVE_UI") )
        TORIRS_REPORT(
            "NATIVE_REVISION epoch=%s game=%s revision=%d\n",
            RSCache_EpochName(profile.epoch),
            RSCache_GameName(profile.game),
            profile.revision);

    /* The disk resolves logical table names to ids and decides map XTEA, so it
     * needs the same identity the decoders got. Without this it answers as
     * unset, which on a 643 cache means every logical table is ABSENT. */
    if( CacheMounts_Dat2Disk(&app->cache_mounts) )
        RSCache_Dat2DiskSetProfile(CacheMounts_Dat2Disk(&app->cache_mounts), &profile);

    CacheProvider_SetProfile(app->provider, &profile);
}

void
app_wide_ids_settle(
    struct App* app,
    struct AppConfig const* cfg)
{
    char const* flag = app->revconfig_profile.features.wide_ids;
    uint32_t mask = 0;
    char bad[64];
    char why[1024];

    assert(cfg);
    if( flag[0] && strcmp(flag, "none") != 0 && !RSCache_WideParse(flag, &mask, bad, sizeof(bad)) )
    {
        snprintf(why, sizeof(why),
                 "[features] wide_ids names `%s`, which has no wide form (wide types: loc npc "
                 "obj, or all)",
                 bad);
        app_boot_refuse(why);
    }
    /* A cache with no local directory (ondemand) has no pack.stamp to read:
     * it is a narrow cache unless the flag says otherwise, and then refused
     * by the same rule as a narrow cache on disk. */
    if( mask && !cfg->cache_dir )
        app_boot_refuse("[features] wide_ids is on, and this cache has no directory whose "
                        "pack.stamp could say it was built wide");
    {
        /* The pack revconfig this client revconfig names, by its stem: the
         * name a stamp records and the login states. */
        char pack_name[RSCACHE_PACKSTAMP_NAME_MAX] = "";
        const char* named = app->revconfig_profile.pack_revconfig;

        if( named[0] && !RSCache_PackStampNameOf(named, pack_name, sizeof(pack_name)) )
        {
            snprintf(why, sizeof(why), "[pack] revconfig = %s is not a pack revconfig's file name",
                     named);
            app_boot_refuse(why);
        }
        if( cfg->cache_dir && !CacheWide_Agree(mask, pack_name, cfg->cache_dir, why, sizeof(why)) )
            app_boot_refuse(why);
    }
    /* The revision the set picks: the identity's own for none. */
    app->revisions.cache = RSCache_RevForIdentity(cfg->cache_game, cfg->cache_epoch, cfg->cache_revision,
                                            cfg->cache_quirks);
    if( mask )
    {
        const struct RSCache_Rev* derived =
            app->revisions.cache ? RSCache_RevDerived(app->revisions.cache, mask) : NULL;

        if( !derived )
        {
            snprintf(why, sizeof(why),
                     "[features] wide_ids is on, and cache revision %d has no wide forms (only "
                     "osrs243 does)",
                     cfg->cache_revision);
            app_boot_refuse(why);
        }
        app->revisions.cache = derived;
    }
    /* The wide layouts are osrs243's derived revisions (osrs243_<set>,
     * 3rd/rsprot/spec/tables); a client of another revision has none. No
     * rev_name is a manifest with no server: nothing is sent. */
    if( mask && cfg->net.rev_name && cfg->net.rev_name[0] && strcmp(cfg->net.rev_name, "osrs243") != 0 )
    {
        snprintf(why, sizeof(why),
                 "[features] wide_ids is on, and this client speaks the %s protocol: wide ids "
                 "need osrs243",
                 cfg->net.rev_name);
        app_boot_refuse(why);
    }
#if defined(TORIRS_PLATFORM_WEB)
    if( mask )
        app_boot_refuse("[features] wide_ids is on, and the browser build reads no wide-id cache");
#endif
    /* The protocol revision of the same name: osrs243_<set> is RSProt's
     * derived revision too (3rd/rsprot/spec/tables). */
    app->revisions.net_name = mask ? app->revisions.cache->name : cfg->net.rev_name;
    if( mask )
    {
        char names[64];

        RSCache_WideName(mask, names, sizeof(names));
        TORIRS_LOG("app: wide ids: %s (the cache's pack.stamp agrees): revision %s\n", names,
                   app->revisions.cache->name);
    }
}

/*
 * The boot cannot proceed, for a reason the person running this can fix.
 *
 * A missing cache and a cache server that is not up are DEPLOYMENT states, not
 * contract violations: an assert would name the wrong culprit, and carrying on
 * is worse than either -- that is what this client used to do, limping past a
 * failed on-demand enable with no cache provider at all and taking SIGSEGV in
 * the first buildcache lookup, a mile from the cause.
 *
 * So it refuses, loudly, in one sentence addressed to whoever has to act on it.
 * WHERE that sentence has to land is the platform's business and not this
 * function's: a desktop run prints it to the terminal the command was typed in
 * and exits, and on Android there is no such terminal -- exit() there kills the
 * process, the activity vanishes to the launcher, and the diagnosis sits in
 * logcat where nobody holding a phone will read it. Which is to say it reads
 * exactly like a crash. @see PlatformAndroid_BootFailed.
 */
void
app_boot_refuse(char const* message)
{
    assert(message);
    TORIRS_ERR("app: %s\n", message);
#if defined(TORIRS_PLATFORM_ANDROID)
    /* Hands the message to the boot menu and ends the frame thread; the process
     * survives, so the gear can fix the profile and the next run is a new run
     * rather than a new launch. Does not return. */
    PlatformAndroid_BootFailed(message);
#endif
    exit(1);
}

/* A bake that must not replay the loading screen's staged captions or walk
 * the bar back: everything after the session's first. On a profile with a
 * title screen the loading ran once, at boot (App_BootGameframeThenTitle,
 * screen still APP_SCREEN_BOOT); the title bake that follows it, the
 * post-login gameframe rebake and any in-game display-mode remount all cross
 * caches that bake warmed, and replaying 10..100 with captions over them
 * would put a second loading sequence after the first -- or worse, after the
 * login screen. A quiet bake leaves the bar where the loud one parked it
 * (100) and App_Render's caption fallback says "loading" / "entering world".
 * The lanes with no title screen or no net keep announcing: their startup
 * bake is the only loading they have. */
static int
app_boot_bake_is_quiet(struct App const* app)
{
    assert(app);
    return App_NetEnabled(app) && App_HasTitleScreen(app) && RS_ClientPhase_Screen(&app->phase) != APP_SCREEN_BOOT;
}

int
App_BootTextOnly(struct App const* app)
{
    assert(app);
    /* GAME only: the startup title bake is also quiet, but it belongs to the
     * boot's loading screen and holds the bar at 100 instead -- text-only is
     * the POST-LOGIN picture. */
    return RS_ClientPhase_Booting(&app->phase) && RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME &&
           app_boot_bake_is_quiet(app);
}

/* Shared per-frame completion polls for async work (world load, textures,
 * deferred seq binds, tree refresh). Not run while BOOTING. */
void
app_async_polls(struct App* app)
{
    /* World-load completion is not polled here: the commit runs
     * App_WorldLoadFinish (app_world_job_commit). */
    app_assets_frame(app);
    if( app_tex_trace_enabled() )
        TORIRS_LOG("tex_trace: --- frame %d ---\n", ++g_tex_trace_frame);
    app_world_map_poll(app);

    if( UITreeRefresh_Take(&app->tree_refresh) )
    {
        UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        RedrawRequest_Raise(&app->redraw_request);
    }
}

void
App_BootWait(struct App* app)
{
    /* Headless harnesses/tests only: step the queues until the boot
     * task (on the main queue), every load it queued on the load queue
     * (world, anims, textures) and the work it detached settle. IO still runs exclusively inside the
     * platform pump; the interactive loop never calls this — it renders the
     * loading state instead, and a frame asked for here counts as shown. */
    long guard = 1000000;

    assert(app);
    while( guard-- > 0 )
    {
        enum TaskRunnerStat load_stat;
        enum TaskRunnerStat main_stat;
        enum TaskRunnerStat later_stat = TASK_RUNNER_IDLE;
        BootPumpStats_NoteBootSteps(&app->pump_stats, 2);
        load_stat = TaskRunner_Step(&app->load_queue);
        main_stat = App_MainQueueStep(app);
        TaskRunner_RenderShown(&app->main_queue);
        /* The later queue: a local world load gathers there and is built
         * where the frame would build it (app_world_local_load_poll), and the
         * boot's later work (continuations, saves) runs there. With no
         * frame loop here, this drain gives it its time, and the boot is not
         * settled while any of it can still run: only a queue whose every
         * task is parked (on a trigger, a cycle or another queue) is done. */
        if( !ToriRS_TaskQueue_Empty(app->later_queue.queue) )
            later_stat = TaskRunner_RunUntil(&app->later_queue, 0);
        App_ContinuationsAsk(app);
        App_ContinuationsLandAll(app);
        app_world_local_load_poll(app);
        app_title_swap_if_pending(app);
        if( RS_ClientPhase_Ready(&app->phase) )
            app_async_polls(app);
        if( load_stat == TASK_RUNNER_IDLE && main_stat == TASK_RUNNER_IDLE &&
            (later_stat == TASK_RUNNER_IDLE || later_stat == TASK_RUNNER_WAITING) &&
            !App_LandingWaitsOnWork(app) && RS_ClientPhase_Ready(&app->phase) &&
            !UITreeRefresh_Pending(&app->tree_refresh) &&
            !WorldLoadState_Inflight(&app->world_load) )
            break;
    }
    if( guard <= 0 )
        TORIRS_LOG("app: boot wait exceeded step guard\n");
}

/*
 * The face the boot bar's caption is drawn with, on every lane.
 *
 * ONE face for the whole boot, and a baked one: ToriRSChromeFont_Menu is cache
 * archive 496 (b12) baked into .rdata (engine/torirs_debug_font_baked.h),
 * needing no cache and no IO.
 *
 * The alternative -- resolve the profile's p12 when the cache has handed it
 * over and fall back to the baked face until then -- is what this used to do,
 * and it is wrong twice. It changes face mid-boot, so the same bar draws its
 * sentences in two or three different hands as the archives land; and it makes
 * the caption depend on cache state that the GPU lanes, which draw the bar
 * before any frame is built, have no path to wait for.
 *
 * The reference has neither problem because it has one face for the whole
 * screen and always has it: an AWT `java.awt.Font("Helvetica", BOLD, 13)`
 * (deob class510; Client-TS GameShell.messageBox draws `bold 13px helvetica`).
 * A software rasteriser has no system face, so a baked one is the same answer
 * to the same question -- and the BOLD one, for the same reason.
 *
 * At 1x, because this lands in canvas pixels on every lane: the boot bar is
 * placed in canvas coordinates, and a chrome-scaled face would paint
 * double-size text into them.
 *
 * The Ensure is what puts the font IN the scene -- ToriDraw_SceneFontAdd emits
 * TORIDRAW_EVENT_FONT_LOAD -- and the GPU backends resolve a font id by
 * looking it up there (d3d9_ui_ensure_font, gl3_ensure_font_slot). A lane that
 * never called this would find no font under the id and draw nothing, which is
 * exactly what the D3D9 boot screen did while the caption lived in App_Render.
 */
static int
app_boot_bar_font_scene_id(struct App* app)
{
    assert(app);
    return UITreeSceneBridge_EnsureDebugFont1x(&app->bridge, TORIRS_CHROME_FONT_MENU);
}

int
App_BootBarPercent(struct App const* app)
{
    struct ToriRS_FrameAsk const* asked;

    assert(app);
    asked = TaskRunner_FrameAsked(&app->main_queue);
    /* A request that states no position (-1) leaves the bar where the boot
     * state has it, as app_render.c draws it. */
    if( asked->intent == TORIRS_RENDER_BOOT_BAR && asked->percent >= 0 )
        return asked->percent;
    return RS_BootState_Progress(&app->boot);
}

char const*
App_BootBarCaption(
    struct App* app,
    int* out_font_scene_id)
{
    struct ToriRS_FrameAsk const* asked;
    char const* caption = NULL;
    int font_scene_id;

    assert(app);
    assert(out_font_scene_id);

    /*
     * What the boot task asked for, when it asked for anything; otherwise the
     * profile's own word for the phase.
     *
     * The render step does not decide what a load looks like: the task that
     * knows which stage it is at says so, and this obeys. A task which never
     * asks gets the standing sentence rather than silence.
     */
    asked = TaskRunner_FrameAsked(&app->main_queue);
    if( asked->intent == TORIRS_RENDER_BOOT_BAR && asked->caption[0] )
        caption = asked->caption;
    else
        caption = RS_LoginReplies_String(
            &app->title_profile.login_replies, RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME ? "entering_world" : "loading");
    if( !caption || !caption[0] )
        return NULL;

    font_scene_id = app_boot_bar_font_scene_id(app);
    if( font_scene_id < 0 )
        return NULL;
    *out_font_scene_id = font_scene_id;
    return caption;
}

/*
 * The bar's caption, centred on `center_x` with its baseline at `baseline_y`.
 *
 * The software lane's half of App_BootBarCaption: the GPU lanes draw the same
 * two facts (`text`, `font_scene_id`) through their own text paths.
 */
void
app_boot_bar_caption(
    struct App* app,
    int* pixels,
    int width,
    int height,
    int center_x,
    int baseline_y,
    char const* text,
    int font_scene_id)
{
    struct ToriDraw_Font* font;
    struct ToriDraw_ViewPort vp;

    assert(app);
    assert(pixels);
    assert(text);
    assert(font_scene_id >= 0);

    font = ToriDraw_SceneFontGet(app->scene, font_scene_id);
    if( !font )
        return;

    vp.width = width;
    vp.height = height;
    vp.stride = width;
    vp.x_center = width / 2;
    vp.y_center = height / 2;
    vp.clip_left = 0;
    vp.clip_top = 0;
    vp.clip_right = width;
    vp.clip_bottom = height;

    (void)ToriDraw2D_DrawString(
        font, &vp, center_x, baseline_y, text, 0xFFFFFF, true, false, pixels);
}

/* How long the boot spends on the config store's build before it lets a
 * frame be drawn (a real-time run only). Nothing on the screen moves but the
 * bar, and a frame costs the boot its present. */
#define APP_BOOT_CFGSTORE_SLICE_US 100000u

/* The store's build has finished: the provider takes the store, and what it
 * was built from goes. One line in the log: its size and digest, which are
 * the same every run on one cache (its times are the boot report's marks). */
static void
app_boot_cfgstore_finish(struct Task_AppBoot* self)
{
    struct CfgStore_BuildStats st;
    uint64_t stored, raw;
    struct CfgStore* store;

    assert(self);
    assert(self->cfgstore_staged);
    CfgStore_StagedBytes(self->cfgstore_staged, &stored, &raw);
    store = CfgStore_StagedFinish(self->cfgstore_staged, &st);
    self->cfgstore_staged = NULL;
    CacheProvider_SetCfgStore(self->app->provider, store);
    fprintf(stderr, "cfgstore: %u bytes from %d containers, %llu stored / %llu raw, digest %08x\n",
        st.bytes_total,
        self->cfgstore_containers.count,
        (unsigned long long)stored,
        (unsigned long long)raw,
        store->digest);
    CfgStore_ContainersFree(&self->cfgstore_containers);
    /* OC_OP answers a conditional ground op (one whose text depends on a
     * varp or varbit, deob class445.java 200-296) with its base text: the
     * store keeps no conditions. No obj of the caches built so far states
     * one; a cache that does is named here rather than answered wrong in
     * silence. */
    if( st.obj_cond_ops > 0 )
        fprintf(stderr,
            "cfgstore: %u objs state conditional ground ops; OC_OP answers their base text\n",
            st.obj_cond_ops);
}

/*
 * THE BUILT STORE, KEPT. The build above is the same work on every boot of
 * the same cache: on the web it is ~0.6 s of a 2 s warm boot (2026-12-13,
 * WP wb). So a browser keeps the finished block as a derived record
 * (asyncio.h TORIRS_IOK_DERIVED_*: scoped to the cache by the executor) and
 * a later boot takes it instead of building, when it was built from the same
 * containers by the same module:
 *
 *   name = cfgstore-<FNV-1a 64 of every gathered container (table, archive,
 *          bytes, file ids), the block's magic and version, and the page's
 *          module tag (TORIRS_MODULE_TAG, torirs.wasm's ETag)>.bin
 *
 * A Submit that changed a config changes its container, so the name, so the
 * store is built again; a rebuilt client changes the tag. A record that does
 * not read as a whole block of that build (magic, version, size, digest) is
 * ignored and the store is built. On by default where there is a module tag
 * (the web page sets it); TORIRS_BOOT_KEEP=0 is the off switch, =1 turns
 * it on without a tag (a desktop run, a test).
 */
static int
app_boot_cfgstore_cache_name(struct Task_AppBoot* self)
{
    char const* env = getenv("TORIRS_BOOT_KEEP");
    char const* tag = getenv("TORIRS_MODULE_TAG");
    uint64_t h = 1469598103934665603ull;
    struct CfgStore_Containers const* c = &self->cfgstore_containers;

    assert(self);
    self->cfgstore_cache_name[0] = '\0';
    if( env && env[0] == '0' )
        return 0;
    if( !(env && env[0] == '1') && !(tag && tag[0]) )
        return 0;
#define APP_FNV(byte) (h = (h ^ (uint8_t)(byte)) * 1099511628211ull)
    {
        uint32_t const head[2] = { CFGSTORE_MAGIC, CFGSTORE_VERSION };
        for( size_t i = 0; i < sizeof(head); i++ )
            APP_FNV(((uint8_t const*)head)[i]);
    }
    for( char const* t = tag ? tag : ""; *t; t++ )
        APP_FNV(*t);
    for( int i = 0; i < c->count; i++ )
    {
        struct CfgStore_Container const* it = &c->items[i];
        int32_t const fields[4] = { it->table, it->archive, it->size, it->file_count };
        for( size_t k = 0; k < sizeof(fields); k++ )
            APP_FNV(((uint8_t const*)fields)[k]);
        for( int k = 0; k < it->size; k++ )
            APP_FNV(it->bytes[k]);
        for( size_t k = 0; k < (size_t)it->file_count * sizeof(int); k++ )
            APP_FNV(((uint8_t const*)it->file_ids)[k]);
    }
#undef APP_FNV
    snprintf(self->cfgstore_cache_name, sizeof(self->cfgstore_cache_name), "cfgstore-%016llx.bin",
        (unsigned long long)h);
    return 1;
}

/* A kept block, if it reads as a whole one of this build: the provider takes
 * it (a page of its own, as the build's is) and the containers go. */
static int
app_boot_cfgstore_adopt(
    struct Task_AppBoot* self,
    void const* bytes,
    int size)
{
    struct CfgStore const* kept = bytes;
    size_t page_bytes;
    uint8_t* block;

    assert(self);
    assert(bytes);
    if( size < (int)sizeof(struct CfgStore) || kept->magic != CFGSTORE_MAGIC || kept->version != CFGSTORE_VERSION ||
        kept->total_bytes != (uint32_t)size || CfgStore_Digest(kept) != kept->digest )
        return 0;
    page_bytes = (size_t)size < (size_t)TORIMEM_PAGE_MIN_BYTES ? (size_t)TORIMEM_PAGE_MIN_BYTES : (size_t)size;
    block = ToriMem_PageAlloc(ToriMem_Assets(), page_bytes);
    assert(block);
    memset(block + size, 0, page_bytes - (size_t)size);
    memcpy(block, bytes, (size_t)size);
    CacheProvider_SetCfgStore(self->app->provider, (struct CfgStore*)block);
    fprintf(stderr, "cfgstore: %d bytes kept from an earlier boot (%s), digest %08x\n", size,
        self->cfgstore_cache_name, kept->digest);
    CfgStore_ContainersFree(&self->cfgstore_containers);
    return 1;
}

/* The preload, handed to the await once (TASK_AWAIT_TASK evaluates it only
 * while no child is held). */
static struct ToriRS_Task*
app_boot_take_preload(struct Task_AppBoot* self)
{
    struct ToriRS_Task* preload;

    assert(self);
    preload = self->preload;
    self->preload = NULL;
    return preload;
}

/*
 * THE LOGIN'S CONFIG GROUPS (logs/taskq/worker_archive_decode/NOTES.md): the
 * four every login reads (loc, seq, npc, obj; CreateTask_Dat2ConfigWarm) are
 * awaited by the boot behind its loading bar, so the title screen appearing
 * means they are split in the provider's parsed-group cache and the login
 * decompresses none of them. A dat2 cache only (a sharded layout has no such
 * groups: the task is NULL). TORIRS_LOGIN_WARM=0 is the off switch (A/B).
 */
/* TORIRS_LOGIN_WARM_TRACE=1: a line when the step ends and at each login. */
static int
app_login_warm_trace(void)
{
    static int on = -1;

    if( on < 0 )
    {
        char const* env = ToriTelemetry_DebugEnv("TORIRS_LOGIN_WARM_TRACE");

        on = env && env[0] == '1';
    }
    return on;
}

static int
app_login_warm_wanted(struct App* app)
{
    char const* env = getenv("TORIRS_LOGIN_WARM");

    if( env && env[0] == '0' )
        return 0;
    return app->provider && app->cfg.cache_kind != APP_CACHE_DAT1;
}

/* Ask for all of them (counted on `warm_join`): how many are not here yet. */
static int
app_login_warm_ask(struct Task_AppBoot* self)
{
    int asked = 0;

    for( int i = 0; i < DAT2_CONFIG_WARM_GROUPS; i++ )
        if( !Dat2_ConfigWarmIsResident(self->app->provider, i) &&
            Task_Spawn(&self->task, CreateTask_Dat2ConfigWarm(self->app->provider, i), &self->warm_join) )
            asked++;
    return asked;
}

static enum ToriRS_TaskStep
Task_AppBoot_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_AppBoot* self = (struct Task_AppBoot*)base;
    struct App* app = self->app;

    PT_BEGIN(&self->pt);

    /* The profile's loading screen runs to its end first; see app_open_tree.
     * Inline, so its requests for a frame are this task's, on the main queue;
     * the reads it fans out still overlap on the load queue. */
    TASK_AWAIT_TASK_IF(self, app_boot_take_preload(self));

    /* The clientscripts and the interfaces, whole and resident, before
     * anything can run a script: a client script never waits for one
     * (engine/dat2/task_dat2_resident_load.c). Once per process; dat1 has no
     * clientscripts, and its interfaces list is its own preload's. */
    if( app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2ResidentLoad(app->provider));

    /*
     * The CS2 config store, before anything can run a script: every value a
     * client script reads out of a config (an enum, an obj's name, a struct
     * or db field) is answered from it synchronously, as the reference
     * answers them from the config archive it holds from "Loading config"
     * (deob Statics.java 38485-38486). A script never waits for one.
     *
     * Its containers are gathered on every platform (the browser hands over
     * what its executor holds), then decompressed, split and built a bounded
     * step at a time (CfgStore_StagedStep: about 3 ms of decompression, 20,000
     * split entries or 2,000 records a step), with a frame drawn between
     * slices so the loading bar keeps moving. A frame-locked run (a test,
     * a replay) has no frame deadline and builds it in one go, so its boot
     * takes the same frames every run. Once per process: a root remount
     * boots again with the store already built.
     */
    if( app->cfg.cache_kind != APP_CACHE_DAT1 && !CacheProvider_HasCfgStore(app->provider) )
    {
        TASK_AWAIT_TASK(self, CreateTask_Dat2CfgStoreGather(app->provider, &self->cfgstore_containers));
        /* The block an earlier boot built from these same containers. */
        if( app_boot_cfgstore_cache_name(self) )
        {
            ToriRS_IO_QueueDerivedRead(pass->door, &self->ask, self->cfgstore_cache_name);
            TASK_AWAIT_READ(self, &self->ask);
            {
                struct ToriRS_IOItem* item = &self->ask.item;
                if( item->error_code == 0 && item->data )
                    (void)app_boot_cfgstore_adopt(self, item->data, item->data_size);
                ToriRS_IO_ClearItem(item);
            }
        }
    }
    if( app->cfg.cache_kind != APP_CACHE_DAT1 && !CacheProvider_HasCfgStore(app->provider) )
    {
        /* The login's config groups are the worker thread's to unpack while this
         * thread builds the store; the frame is what sends them there. (Awaited
         * below, at "Loading config".) */
        if( app_login_warm_wanted(app) && !App_FrameLocked(app) && app_login_warm_ask(self) > 0 )
            TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);
        ToriRS_BootTelemetry_Mark("cfgstore:build");
        self->cfgstore_staged =
            CfgStore_StagedNew(&self->cfgstore_containers, CacheProvider_Profile(app->provider));
        self->cfgstore_slice_t0 = TaskRunner_Now(&app->later_queue);
        while( !CfgStore_StagedStep(self->cfgstore_staged) )
        {
            if( !App_FrameLocked(app) &&
                TaskRunner_Now(&app->later_queue) - self->cfgstore_slice_t0 >= APP_BOOT_CFGSTORE_SLICE_US )
            {
                TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);
                self->cfgstore_slice_t0 = TaskRunner_Now(&app->later_queue);
            }
        }
        app_boot_cfgstore_finish(self);
        ToriRS_BootTelemetry_Mark("cfgstore:built");
        /* Kept for the next boot (an optimisation: a failed write is the
         * old state, a build next time). */
        if( self->cfgstore_cache_name[0] )
        {
            struct CfgStore const* built = CacheProvider_CfgStore(app->provider);
            ToriRS_IO_QueueDerivedWrite(pass->door, &self->ask, self->cfgstore_cache_name, (void*)built, (int)built->total_bytes);
            TASK_AWAIT_READ(self, &self->ask);
            ToriRS_IO_ClearItem(&self->ask.item);
            self->cfgstore_cache_name[0] = '\0';
        }
    }

    /* This stage's place in the profile's own list, where it declares
     * one. The modern lane's boot is numbered by the deob and continues
     * from where its cache-index steps left off; a lane that names no
     * such step keeps the client's own position. */
    if( !app_boot_bake_is_quiet(app) )
    {
        RS_BootState_SetProgress(&app->boot, 10);
        if( !app_preload_announce(app, "boot_config") )
            app_title_progress(app, 10, "loading_config");
    }
    /* Let the frame loop draw the bar where it now stands before the
     * next stretch of work begins. Without this the whole boot settles
     * inside one frame and the bar only ever appears at 100. */
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);

    /*
     * Varbit types, before anything that can run a script.
     *
     * A varbit read happens deep inside CS2 execution with nowhere to yield to a
     * load, so the table has to be resident first. Without it every varbit reads 0
     * and any script branching on one silently takes the zero path.
     *
     * Both eras, different storage: dat2 splits config group 14 into one file per id,
     * dat1 packs them into a single `varbit.dat` inside the config jagfile. CS1 reads
     * varbits through the same VarPManager as CS2, so both need it.
     */
    /*
     * Varplayer types first. They declare the ids a varp write may name
     * (VarPManager_Fault drops any other), so both eras need them.
     *
     * The client reads one field off a varplayer record — `clientcode`, the
     * marker that a varp drives behaviour baked into the client rather than a
     * script (sound volume; the Controls panel's two Attack options). Nothing
     * loaded this table before, so on an OldSchool cache every clientcode read
     * 0 and none of that behaviour could fire.
     *
     * Before the varbits because SetVarpTypes reallocates the var value arrays
     * and SetVarbitTypes does not: the other order works only for as long as
     * nothing has written a varp in between.
     *
     * dat1 keeps varplayers in `varp.dat` inside the config jagfile. Its one
     * clientcode the client acts on is 4, the sound effect volume, whose
     * values are the ones app_varp_server_update reads.
     */
    /*
     * Everything from here to `RS_BootState_MarkConfigReady` is ONCE PER SESSION, not
     * once per boot — and this task boots again on every root remount (the
     * Display panel's Fixed/Classic/Modern switch, App_OpenRootInterface).
     *
     * `VarPManager_SetVarpTypes` reallocates the varp *value* arrays, so a
     * second pass over the loads below calloc-zeroes every varp the server has
     * sent this session. Measured on a layout switch: varp 1737 went
     * -2147483648 -> 0 across the remount, which clears varbit 8119
     * (`has_displayname_transmitter`), and the chatbox's own onload then paints
     * "You must set a name before you can chat." over the input line. The name
     * bit is only the visible one; run/attack-style/prayer/bank/settings varps
     * go with it, and the server transmits a varp on WRITE, so nothing puts
     * them back until content happens to write each one again.
     *
     * The seeds further down are the same shape: they are what the client
     * believes before a server speaks, so re-running them mid-session would
     * overwrite what the server said with a boot-time default.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind == APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat1VarpLoad(app->provider, &app->varps));
    else if( !RS_BootState_ConfigReady(&app->boot) )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2VarpLoad(app->provider, &app->varps));
    app->plain_speech_varp =
        VarPManager_FindClientcode(&app->varps, APP_VARP_CLIENTCODE_PLAIN_SPEECH);

    /*
     * The clientscript index's reference table.
     *
     * Loaded once, for its group IDENTIFIERS: the cache binds a script to
     * "this npc appeared" / "this loc was placed" through the group NAME and
     * nothing else, so without this table 218 loc scripts and 23 npc scripts
     * in cache.osrs239 are unreachable. See game/rs_client_trigger.h.
     */
    /* The boot's loads (this table, the varbits, the prefs, the boot font, the
     * boot bake's manifest and static sprites) are awaited inline by the boot
     * on the main queue: each is required, named once, asked for by nothing
     * else, and the boot is their index (app->triggers.boot_built). Not the
     * assets table's. */
    if( !RS_BootState_ConfigReady(&app->boot) )
        TASK_AWAIT_TASK_IF(self, CreateTask_ClientScriptTableLoad(app->provider));

    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind == APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat1VarbitLoad(app->provider, &app->varps));
    else if( !RS_BootState_ConfigReady(&app->boot) )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2VarbitLoad(app->provider, &app->varps));

    /* Hitsplat types. dat1 has no such config group — it keeps the splat
     * graphics in a "hitmarks" sprite archive, which the static-sprite path
     * binds — so this is a dat2-only load and an absent group is not an error. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2HitsplatLoad(app->provider, &app->overheads.hitsplats));

    /* WorldEntityConfig types (sailing boats, config group 72). dat2 only and
     * OldSchool 239+ within that; an absent group leaves the table empty,
     * which is the pre-sailing world rather than an error. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2WevConfigLoad(app->provider, &app->hulls.configs));

    /* VarClanTypes (clan profile vars, config group 47): the type each VARCLAN
     * value is decoded as. dat2 only; an absent group leaves the table empty. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2VarClanTypeLoad(app->provider));

    /* Group configs (config group 75): the variables of each GROUP_FULL
     * record. dat2 only, once per boot, the same shape as VarClanTypes. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2GroupTypeLoad(app->provider));

    /* Healthbar types. dat2 only for the same reason as hitsplats -- dat1 has
     * no such config group, and the table's defaults are the reference's own
     * constructor, so an absent group draws exactly what the hardcoded 30-wide
     * bar used to. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2HealthbarLoad(app->provider, &app->overheads.healthbars));

    /*
     * Ambient soundscapes. dat2 only, and OldSchool 231+ within that -- an
     * absent group leaves the table empty, which the audio layer reads as the
     * pre-231 meaning of AMBIENTSOUND_START (the id is a sound effect). Binding
     * the table unconditionally is deliberate: the empty case is a supported
     * reading, not a failure to load.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
        TASK_AWAIT_TASK_IF(self, CreateTask_Dat2SoundscapeLoad(app->provider, &app->sound.soundscapes));
    RS_Audio_SetSoundscapes(&app->audio, &app->sound.soundscapes);

    /*
     * The world map's areas, as the reference's boot builds its world map
     * (load state class78.field658, Statics.java:38805-38823: every area
     * definition parsed in one call, class652.method13748). Every world map
     * script op then answers at once, as the reference's do. dat2 only: a
     * dat1 cache has no world map, and a branch whose table 19 is not the map
     * loads nothing (Task_Dat2WorldMapAreasLoad).
     *
     * Then the map's composite half (surface, icons, overview: about 20 MB,
     * a fifth of a second natively), through the assets table, awaited. The
     * reference's boot has its own "Loading world map - N%" step
     * (Statics.java:32258-32266), and a map loaded at boot is open the moment
     * a script first shows it: no loading bar on the first World Map, and
     * Show on Map's script 3331 finds it there to pan. The owner chose this
     * over loading it on first use (2026-12-18). The World Map continuation
     * stays for a host whose boot did not load it (the editor's own load, a
     * failed read): its await finds this one resident, or joins it.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.cache_kind != APP_CACHE_DAT1 )
    {
        TASK_AWAIT_TASK_IF(self, CreateTask_WorldMapAreasLoad(app->provider));
        (void)Assets_Await(
            app->assets, AssetKey_Make(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_WORLDMAP), &self->join);
        TASK_AWAIT_ASSETS(self, self->join);
    }

    /*
     * The settings the player chose last launch, before anything reads one.
     *
     * Volumes are device settings: no packet carries them to a server and none
     * carries them back, so the file this reads is the only thing standing
     * between "turn the music down" and a client that is loud again tomorrow.
     * Restoring into the option store (not the varps) is the right direction —
     * the store is what GAMEOPTION_GET answers with, and the four varps below
     * are then seeded from it, so both halves of interface 116 agree.
     */
    if( !RS_BootState_ConfigReady(&app->boot) )
    {
        RS_Prefs_SetFile(&app->prefs, RS_Prefs_Path());
        RS_Prefs_Defaults(&app->prefs);
    }
    if( !RS_BootState_ConfigReady(&app->boot) && RS_Prefs_File(&app->prefs) )
        TASK_AWAIT_TASK_IF(self, CreateTask_PrefsLoad(&app->prefs, RS_Prefs_File(&app->prefs)));
    if( !RS_BootState_ConfigReady(&app->boot) )
    {
        RS_Prefs_ApplyToHost(&app->prefs, &app->host);
        /* Now and not at the first tick: a background thread reads the default
         * palette, which the first call keeps aside. */
        app_apply_brightness(app);
    }
    /* The marked tiles go into the highlights before a script can mark another: a save
     * writes what is in there. Only a CS2 revision has highlights. */
    if( !RS_BootState_ConfigReady(&app->boot) && app->host.tables )
    {
        RS_MarkedTiles_SetFile(&app->marked_tiles, RS_Prefs_File(&app->prefs));
        TASK_AWAIT_TASK_IF(self, CreateTask_MarkedTilesLoad(&app->marked_tiles));
        RS_MarkedTiles_Restore(&app->marked_tiles, &app->host.tables->highlight);
    }
    /* The telemetry master as the player left it (the Client Settings
     * toggle), unless the environment set it for this run, which wins and is
     * not written back. @see RS_CS2_DEVICEOPTION_TELEMETRY_OFF. */
    if( !RS_BootState_ConfigReady(&app->boot) && !ToriTelemetry_MasterFromEnvironment() )
        ToriTelemetry_SetMaster(
            !RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF));
    /*
     * A phone has no fixed mode: the mobile toplevel lays itself out to the
     * canvas, and the cache's mobile scripts drawn under getwindowmode = fixed
     * put the chatbox's parchment, text and tabs at three different places.
     *
     * A saved fixed mode reaches a mobile identity from a file a desktop
     * session wrote: a phone's replay watched in a desktop browser shares the
     * site's preferences with the watcher's own fixed-mode play. The host
     * takes resizable; the file keeps the watcher's choice (not a script's,
     * so RS_Prefs_CaptureFromHost writes nothing back). A manifest or command
     * line mode below still wins.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->host.vms->on_mobile )
        app->host.default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    /*
     * And a phone's default frame cap, seeded only when nothing has chosen.
     *
     * AFTER the restore, so a player's saved choice wins: option 5 is zero
     * only when no dropdown row has ever been picked and no preferences file
     * carried one. Written INTO the option rather than applied beside it, so
     * App_FrameCapFps, the Display panel's read-back and the next
     * RS_Prefs_CaptureFromHost all see one value.
     * @see RS_CS2_MOBILE_DEFAULT_FPS_CAP.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->host.vms->on_mobile &&
        RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP) <= 0 )
    {
        RS_CS2Host_SetOption(
            &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP,
            RS_CS2_MOBILE_DEFAULT_FPS_CAP);
        RS_CS2Host_SetOption(
            &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND,
            RS_CS2_MOBILE_DEFAULT_FPS_CAP);
        TORIRS_REPORT(
            "frame: mobile default cap %d fps (device option %d)\n",
            RS_CS2_MOBILE_DEFAULT_FPS_CAP,
            RS_CS2_DEVICEOPTION_FPS_CAP);
    }
    /*
     * A window mode the manifest or command line stated wins over the saved
     * one. App_SetBootWindowMode has already run (it must, before the root's
     * scripts call getwindowmode), so the line above just overwrote it;
     * `cfg.window_mode` is 0 when nothing said anything, which is when the
     * saved default is the only opinion there is. Same precedence as a server
     * VARP over the seeded volumes: an explicit instruction for this run beats
     * what the last run happened to leave behind.
     *
     * Immediately after the clobber, and BEFORE the plugin boot below, because
     * the host's start is when App_SyncNativeWindowMode restates the lane's
     * mode, and its answer off CS1 IS `default_window_mode`. Restoring after
     * it would leave the saved default unapplied, since nothing calls that
     * function again.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->cfg.window_mode )
        app->host.default_window_mode = app->cfg.window_mode;

    /*
     * Plugins: read the script manifest, compile each script, apply saved
     * settings, then start everything. Awaited here, on the boot path, for the
     * same reason the settings above are -- a plugin that starts after the
     * first frame has already missed events, and one that starts before its
     * saved config arrives runs a frame on defaults and then jumps.
     *
     * Everything it touches goes through the IO queue, so this is the same
     * code on the native lanes and in the browser, where a synchronous read
     * does not exist.
     */
    if( !RS_BootState_ConfigReady(&app->boot) && app->plugins )
        TASK_AWAIT_TASK_IF(
            self,
            CreateTask_PluginBoot( app->plugins, PluginBootConfig_UserPlugins(&app->plugin_boot) ? PluginManifest_Path() : NULL, PluginPrefs_Path()));

    /*
     * Seed the four audio volumes.
     *
     * The option store holds the real volumes -- the restore above, or the
     * defaults -- but the varps those sliders actually read are whatever
     * SetVarpTypes left behind, which is zero. Interface 116 believes the
     * varps: script 7101 greys every bobble while %var3796 <= 0 and script 9254
     * shows the mute cross on all four icons, so a client playing at the
     * restored volume would come up looking muted, and the first click on
     * "Mute" would read the zero, take script 9255's unmute branch and turn the
     * volume *up*.
     *
     * A client that boots muted (RS_CS2Host_OptionDefault) is not that bug: the
     * master option really is zero, so the cross the panel draws is the truth
     * and the first click on it is a genuine unmute.
     *
     * These are ordinary player varps, so a server that sends VARP_SMALL/LARGE
     * for them overwrites this — which is the right precedence, and ToriRSServer
     * now exercises it: [proc,settings_audio_login] seeds and transmits all four
     * on every login, because a reference client has no seeding of its own and
     * the gameframe root's onload (clientscript 876 -> 4618) applies the varps
     * OVER the client's 127/127/127/100 defaults. An untransmitted zero there is
     * silence, and the rev-239 MIDI_SONG handler drops the packet outright while
     * the music volume is zero — the whole music path was unreachable in
     * RuneLite for exactly that reason. So what is seeded here is the
     * pre-login default and nothing more.
     *
     * Optimistic (not the server setter) so the ChangeFn runs and the host
     * snapshot stays in agreement with the varps; and before the tree is built,
     * so 116 constructs its bobbles green rather than needing a repaint.
     */
    if( !RS_BootState_ConfigReady(&app->boot) )
    {
        app_boot_seed_volume_varp(
            app,
            RS_CS2_VARP_MASTER_VOLUME,
            RS_CS2Host_GetOption(
                &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME));
        app_boot_seed_volume_varp(
            app,
            RS_CS2_VARP_MUSIC_VOLUME,
            RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME));
        app_boot_seed_volume_varp(
            app,
            RS_CS2_VARP_SOUND_VOLUME,
            RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_SOUND_VOLUME));
        app_boot_seed_volume_varp(
            app,
            RS_CS2_VARP_AREA_VOLUME,
            RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_AREA_VOLUME));
    }

    /* Baseline for the change detection below: what is in the host now is what
     * is on disk, so nothing written here counts as a change worth saving. */
    if( !RS_BootState_ConfigReady(&app->boot) )
    {
        RS_Prefs_CaptureFromHost(&app->prefs, &app->host);
        RS_SaveDebounce_Clear(&app->prefs.save);
    }
    /* The web page's device check, when the player just confirmed one.
     * AFTER that baseline, on purpose: it is a choice to save, like a row
     * picked in Settings, and the next tick's capture sees it as a change
     * and writes it (app_tick.c). Before the baseline it would be taken for
     * what is already on disk and lost at the next boot. It also lands after
     * the restore and the phone's default cap, both of which it overrides. */
    if( !RS_BootState_ConfigReady(&app->boot) )
    {
        app_boot_apply_device_check(app);
        /* The device lock's provisional half (app/app_device_lock.h): after
         * the check's picks, which a locked device's size overrides. */
        App_DeviceLockBoot(app);
    }
    if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_TRACE") || ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG(
            "audio: seeded volume varps master(%d)=%d music(%d)=%d "
            "sfx(%d)=%d area(%d)=%d\n",
            RS_CS2_VARP_MASTER_VOLUME,
            VarPManager_GetVarp(&app->varps, RS_CS2_VARP_MASTER_VOLUME),
            RS_CS2_VARP_MUSIC_VOLUME,
            VarPManager_GetVarp(&app->varps, RS_CS2_VARP_MUSIC_VOLUME),
            RS_CS2_VARP_SOUND_VOLUME,
            VarPManager_GetVarp(&app->varps, RS_CS2_VARP_SOUND_VOLUME),
            RS_CS2_VARP_AREA_VOLUME,
            VarPManager_GetVarp(&app->varps, RS_CS2_VARP_AREA_VOLUME));

    /*
     * No seed for `settings_interface_resizing` (varbit 17772). The C client
     * used to force it to 1 here, which took the cache's window helpers
     * (1898/1904) down their resizable branch and so hid a server bug the
     * real client showed: the skill guide and collection log were mounted on
     * the centred 512x334 `mainmodal`, and the branch the setting's default
     * selects places their window at `if_getx/if_gety(mainmodal)` *inside*
     * that slot -- offset twice, clipped right and bottom. The server mounts
     * them on the full-size `floater` now, where both branches are correct,
     * and this client starts from the same 0 as every other client.
     */

    /* End of the once-per-session half. A remount from here down rebuilds the
     * tree against the var state the session already has. */
    RS_BootState_MarkConfigReady(&app->boot);

    /* `[ui:varc]` — the var writes that accompany the login IF_OPENSUB burst.
     * Before the tree opens, because the root's onLoad scripts branch on them.
     * Skipped when networked, for the same reason [ui:gameframe] is. */
    if( app->cfg.viewer.varc_seed_count > 0 && !App_NetEnabled(app) )
    {
        for( int i = 0; i < app->cfg.viewer.varc_seed_count; i++ )
            VarCManager_SetInt(
                &app->varcs, app->cfg.viewer.varc_seeds[i].id, app->cfg.viewer.varc_seeds[i].value);
        TORIRS_LOG("varc: seeded %d client vars from the manifest\n", app->cfg.viewer.varc_seed_count);
    }

    /* A CS2Dom native preview seeds the actual client stores after cache types
     * and manifest defaults exist, but before UITree build/onLoad reads them.
     * The state path is an exact environment value supplied to a child process;
     * its contents are a bounded binary packet, never command-line or shell
     * syntax. Re-apply on a root remount so every preview build sees the same
     * declared host state. Ordinary client runs cannot enable this by setting a
     * state path alone: the headless preview output must also be requested. */
    if( app->cfg.viewer.preview_bmp && app->cfg.viewer.preview_state )
    {
        char state_error[192];
        int applied = 0;
        (void)ToriRSPreviewState_ApplyFileOutcome(
            app->cfg.viewer.preview_state,
            &app->varps,
            &app->varcs,
            &app->stats,
            &applied,
            &app->boot.preview,
            state_error,
            sizeof(state_error));
        if( ToriRSPreviewState_OutcomeFailed(&app->boot.preview) )
            TORIRS_ERR("preview_state: %s\n", state_error);
        else
            TORIRS_LOG("preview_state: applied %d records\n", applied);
    }

    /* The config tables are in; the tree build below is the long one, and the
     * references both name it while it runs rather than leaving the bar still
     * (Client-TS "Requesting interface", the deob "Loading interfaces"). */
    /* This stage's place in the profile's own list, where it declares
     * one. The modern lane's boot is numbered by the deob and continues
     * from where its cache-index steps left off; a lane that names no
     * such step keeps the client's own position. */
    if( !app_boot_bake_is_quiet(app) )
    {
        RS_BootState_SetProgress(&app->boot, 30);
        if( !app_preload_announce(app, "boot_tree") )
            app_title_progress(app, 30, "loaded_config");
    }
    /* Let the frame loop draw the bar where it now stands before the
     * next stretch of work begins. Without this the whole boot settles
     * inside one frame and the bar only ever appears at 100. */
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);

    /* One root-build path. A manifest that names no RevConfig at all still comes
     * through here: the builder synthesises the single rs_iface mount of
     * the boot interface id, which is what the old open-the-interface-directly
     * branch produced (TS parity: WidgetManager.setRootInterface(groupId) — any
     * group can be the root, no hardcoded 161 chrome required). */
    TASK_AWAIT_TASK(self, CreateTask_UITreeBuild(&app->builder));
    /* The build waited for what a later packet or script reads (packs,
     * sprites, fonts, configs); the models it shows, the default avatar and
     * the seed inventory icons are drawn when they arrive, by continuations
     * (builder.defer_visual, app_open_tree). */
    (void)App_RootVisualsContinuation(app);

    /* Root-build already performs the reference client's initial var-transmit
     * pass after onLoad, so preview varp/varbit seeds reach listeners without a
     * synthetic tick. Stats normally arrive later in UPDATE_STAT and therefore
     * have no equivalent build pass. A seeded preview stat is both the initial
     * value onLoad reads and one precise post-registration stat transmit. This
     * is preview-only and filtered to the supplied skills; unrelated hooks are
     * not made to run merely because a state packet exists. */
    if( ToriRSPreviewState_OutcomeStatMask(&app->boot.preview) )
    {
        int stat_ids[RS_PLAYER_STATS_SKILL_COUNT];
        int stat_count = 0;
        for( int stat_id = 0; stat_id < RS_PLAYER_STATS_SKILL_COUNT; stat_id++ )
        {
            if( ToriRSPreviewState_OutcomeStatMask(&app->boot.preview) & ((uint32_t)1u << stat_id) )
                stat_ids[stat_count++] = stat_id;
        }
        RS_CS2_TransmitPass(&app->host, RS_CS2_TRANSMIT_STAT, 0, stat_ids, stat_count);
        UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    }
    TORIRS_LOG(
        "RevConfigBuild done: iface=%d ui=%s inline=%s tree_components=%u sprites=%d "
        "fonts=%d onloads=%d inv_hooks=%d var_hooks=%d mounts=%d\n",
        RS_BootState_InterfaceId(&app->boot),
        app->cfg.revconfig_ui_ini ? app->cfg.revconfig_ui_ini : "-",
        app->cfg.revconfig_inline_ini ? app->cfg.revconfig_inline_ini : "-",
        app->tree->component_count,
        app->builder.sprite_count,
        app->builder.font_count,
        app->builder.onload_count,
        app->host.inv_transmit_hook_count,
        app->host.var_transmit_hook_count,
        app->tree->interface_parent_count);

    /* This stage's place in the profile's own list, where it declares
     * one. The modern lane's boot is numbered by the deob and continues
     * from where its cache-index steps left off; a lane that names no
     * such step keeps the client's own position. */
    if( !app_boot_bake_is_quiet(app) )
    {
        RS_BootState_SetProgress(&app->boot, 60);
        if( !app_preload_announce(app, "boot_interfaces") )
            app_title_progress(app, 60, "loading_interfaces");
    }
    /* Let the frame loop draw the bar where it now stands before the
     * next stretch of work begins. Without this the whole boot settles
     * inside one frame and the bar only ever appears at 100. */
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);

    /* Shared b12 fallback before configured overlay models are bound. Normally
     * already resident — the RevConfig assets pass loads every declared
     * [font:…] — so this only does work when the profile reaches b12 through a
     * different section. A profile that declares no b12 at all skips it, and
     * the minimenu falls back to a text node's font. */
    if( app_font_b12_cache_id(app) >= 0 )
        (void)Assets_Await(
            app->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, app_font_b12_cache_id(app), ASSET_CONFIG_FONT),
            &self->join);
    TASK_AWAIT_ASSETS(self, self->join);

    /* This stage's place in the profile's own list, where it declares
     * one. The modern lane's boot is numbered by the deob and continues
     * from where its cache-index steps left off; a lane that names no
     * such step keeps the client's own position. */
    if( !app_boot_bake_is_quiet(app) )
    {
        RS_BootState_SetProgress(&app->boot, 75);
        if( !app_preload_announce(app, "boot_media") )
            app_title_progress(app, 75, "loading_media");
    }
    /* Let the frame loop draw the bar where it now stands before the
     * next stretch of work begins. Without this the whole boot settles
     * inside one frame and the bar only ever appears at 100. */
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);

    if( torirs_env_anim_debug() )
    {
        /* tree-walk-exempt: boot, before the frame loop */
        for( uint32_t i = 0; i < app->tree->component_count; i++ )
        {
            if( UITree_CompFreed(app->tree, i) || UITree_CompType(app->tree, i) != UIELEM_RS_MODEL )
                continue;
            TORIRS_LOG(
                "anim_debug: com=0x%x model=%d seq=%d\n",
                UITree_CompComponentId(app->tree, i),
                UITree_CompRsModel(app->tree, i)->gamecache_model_id,
                UITree_CompRsModel(app->tree, i)->anim_seq_id);
        }
    }

    app_bind_configured_overlays(app);

    /*
     * `[ui:gameframe]` — the login IF_OPENSUB burst, from the manifest.
     *
     * A gameframe root is a frame of empty slots; every panel in it (chat box,
     * orbs, the sidebar tabs, the inventory) arrives as a separate IF_OPENSUB
     * once the server has the player. Offline there is no server, so the frame
     * renders as chrome around nothing. Listing the mounts in the manifest
     * reproduces the burst without inventing a client-side default: the values
     * are whatever the era's server actually sends (for rev 634 they are read
     * off Void's `openGamframe` — see docs/archive/2026-07/RS2_634_CLIENT_REFERENCES.md).
     *
     * Skipped when networked: the server sends the real sequence, and mounting
     * on top of it would fight whatever it opens.
     */
    if( app->cfg.viewer.gameframe_mount_count > 0 && !App_NetEnabled(app) )
    {
        for( int i = 0; i < app->cfg.viewer.gameframe_mount_count; i++ )
        {
            struct BootManifestGameframeMount const* mount = &app->cfg.viewer.gameframe_mounts[i];
            int parent = mount->parent_interface_id > 0 ? mount->parent_interface_id
                                                        : RS_BootState_InterfaceId(&app->boot);
            App_OpenSubInterface(
                app, (parent << 16) | (mount->component & 0xFFFF), mount->interface_id, 0);
        }
        TORIRS_LOG(
            "gameframe: queued %d sub-interface mounts under iface %d\n",
            app->cfg.viewer.gameframe_mount_count,
            RS_BootState_InterfaceId(&app->boot));
    }

    /* Tab/interface-slot state seeds from the baked tree (INI componentno= and
     * selected= drive it; nothing here is hardcoded). */
    RS_UISlots_RebindTree(&app->slots, app->tree);

    /* Queue model-widget sequences (they land through the frame pump and
     * render at rest pose meanwhile) and apply whatever is already loaded. */
    UITreeAnim_RequestMissing(app->tree, app->scene, app->assets);
    UITreeAnim_Advance(app->tree, app->scene, 0);

    app_sync_textures(app);

    /* What earlier runs learned of the models, before a world asks. Nothing
     * waits for it: what is not known yet is learned from the models. */
    if( app->cfg.cache_kind != APP_CACHE_DAT1 && !app->provider->model_facts_name[0] )
        App_WorkLater(app, CreateTask_Dat2ModelFacts(app->provider));

    /* No viewport component in the opened interface -> no map at all. Trees
     * that grow one later (a mounted interface) load lazily in App_RunOnce.
     * When networked, the server's REBUILD_NORMAL is the sole world-load driver
     * (its region + scene base match the entities); a default region 50,50 load
     * here would race it and clobber the rebuilt scene, so skip it. */
    if( App_WorldNodeIndex(app) >= 0 && !App_NetEnabled(app) && !EditorView_AppHoldsNoWorld(app) )
        app_world_load_begin(app, NULL, 0);

    /*
     * "Loading config": the login's four config groups: those asked for before
     * the store's build, then what is left, one at a time with a frame between
     * so the bar draws (app_login_warm_wanted). Each is read by
     * a child on the load queue: with a worker thread up and the run
     * unlocked it is unpacked there and the bar keeps animating; with none it is
     * unpacked here, a group per frame.
     * Either way the boot waits for it, and a group already split (a second
     * boot) is skipped.
     */
    if( app_login_warm_wanted(app) )
    {
        if( !app_boot_bake_is_quiet(app) )
        {
            RS_BootState_SetProgress(&app->boot, 85);
            app_title_progress(app, 85, "loading_config");
        }
        self->warm_t0_us = TaskRunner_Now(&app->later_queue);
        self->warm_split = 0;
        TASK_AWAIT_TASKS(self, self->warm_join);
        for( self->warm_at = 0; self->warm_at < DAT2_CONFIG_WARM_GROUPS; self->warm_at++ )
        {
            if( Dat2_ConfigWarmIsResident(app->provider, self->warm_at) )
                continue;
            if( !Task_Spawn(&self->task, CreateTask_Dat2ConfigWarm(app->provider, self->warm_at), &self->warm_join) )
                continue;
            TASK_AWAIT_TASKS(self, self->warm_join);
            self->warm_split++;
            TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);
        }
        {
            int resident = 0;

            for( int i = 0; i < DAT2_CONFIG_WARM_GROUPS; i++ )
                resident += Dat2_ConfigWarmIsResident(app->provider, i);
            if( app_login_warm_trace() )
                TORIRS_REPORT("login_warm: %d config group(s) split at boot in %.1f ms; %d/%d resident; group cache %.2f MB\n",
                self->warm_split, (double)(TaskRunner_Now(&app->later_queue) - self->warm_t0_us) / 1000.0, resident,
                DAT2_CONFIG_WARM_GROUPS,
                (double)Dat2GroupCache_Bytes(((struct Dat2BuildCache*)app->provider)->group_cache) / 1048576.0);
        }
    }

    /* This stage's place in the profile's own list, where it declares
     * one. The modern lane's boot is numbered by the deob and continues
     * from where its cache-index steps left off; a lane that names no
     * such step keeps the client's own position. */
    if( !app_boot_bake_is_quiet(app) )
    {
        RS_BootState_SetProgress(&app->boot, 90);
        if( !app_preload_announce(app, "boot_ready") )
            app_title_progress(app, 90, "preparing");
    }
    /* Let the frame loop draw the bar where it now stands before the
     * next stretch of work begins. Without this the whole boot settles
     * inside one frame and the bar only ever appears at 100. */
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, app->title.progress_percent, app->title.progress_text);

    app_chat_build_view(app);
    app->emit.count = 0;
    UITree_EmitWalk(app->tree, &app->ui_host, &app->emit, -1);
    /* Prime the viewport cache so the first App_Render can draw the world
     * without waiting for a App_RunOnce pass to latch it. */
    app_update_world_viewport(app);

    RS_BootState_SetProgress(&app->boot, 100);
    /* Cleared, or held for a reconnect: @see app_title_boot_settled. */
    app_title_boot_settled(app);
    /* READY, and the tree can draw now, so there is nothing left to hold. */
    RS_ClientPhase_BakeSettled(&app->phase);
    /* The boot's trigger mirrors the phase: whichever boot settles it fires
     * it, so a mount waiting out BOOTING goes on exactly when it ends. */
    ToriRS_Trigger_FireIfPrimed(App_BootBuilt(app));
    ToriRS_BootTelemetry_Mark(RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME ? "ready:game" : "ready:title");
    /* For the A/B of the "Loading config" step: when the boot was ready,
     * from its first mark. */
    if( app_login_warm_trace() && ToriRS_BootTelemetry_MarkCount() > 0 )
        TORIRS_REPORT("login_warm: boot ready %llu ms after its first mark\n",
            (unsigned long long)(ToriRS_BootTelemetry_MarkAt(ToriRS_BootTelemetry_MarkCount() - 1)->at_ms -
                                 ToriRS_BootTelemetry_MarkAt(0)->at_ms));
    /* A freshly baked title tree shows every screen's group at once until it is
     * told which one is current. */
    if( RS_ClientPhase_OnTitle(&app->phase) )
        app_title_sync_groups(app);
    /* What the scene makes once its art is resident -- the title's fire.
     * @see app/app_scene.c. */
    App_SceneReady(app);
    UITreeRefresh_Raise(&app->tree_refresh);
    RedrawRequest_Raise(&app->redraw_request);

    PT_END(&self->pt);
}

static void
Task_AppBoot_Free(struct ToriRS_Task* base)
{
    struct Task_AppBoot* self = (struct Task_AppBoot*)base;

    /* A boot freed before it finished (a queue freed at shutdown): the
     * preload it never started. The child it was awaiting is freed by
     * task_free (ToriRS_Task::inline_child). */
    if( self->preload )
        task_free(self->preload);
    if( self->join > 0 )
        Assets_Unjoin(self->app->assets, &self->join);
    CfgStore_StagedFree(self->cfgstore_staged);
    CfgStore_ContainersFree(&self->cfgstore_containers);
    ToriRS_IO_Drop(&self->ask, base->completed);
    ToriMem_Free(ToriMem_Process(), base);
}

static struct ToriRS_TaskVTable Task_AppBoot_VTable = {
    .step = Task_AppBoot_Step,
    .free = Task_AppBoot_Free,
};

/*
 * Rebuild the whole tree from RevConfig, taking one layout group.
 *
 * The body App_OpenRootInterface and App_OpenTitleScreen share. The only
 * things that differ between a gameframe bake and a title bake are which
 * [layout:] group is selected, which is refused, and whether there is a root
 * interface to mount -- the title screen has none, because no revision ships
 * one as interface data.
 */
static void
app_open_tree(
    struct App* app,
    int interface_id,
    char const* layout_group,
    char const* layout_group_exclude,
    bool keep_unopened_groups)
{
    struct Task_AppBoot* task;

    assert(app);
    memset(&app->open_stats, 0, sizeof(app->open_stats));

    if( ToriTelemetry_DebugEnv("TORIRS_CS2_TRACE") )
        app->host.vms->trace_mode = 2;

    /* Display Fixed/Classic/Modern remount: drop the live gameframe before the
     * new root bakes. Without this, InterfaceOpen would add 548/164 beside the
     * old 161 forest, and IF_OPENSUB targets for the new top race the boot. */
    /* The models the outgoing tree's mounts still wait for go with it. */
    App_MountsTreeCleared(app);
    if( app->tree && app->tree->root_index >= 0 )
    {
        /* An IF_OPENTOP keeps the groups a script loaded that are not open
         * yet: the reference's IF_OPENTOP unloads no group, and the welcome
         * screen's model is posed by motw_setmodel before the IF_OPENTOP
         * that precedes its IF_OPENSUB (UITree_ClearKeepingUnopenedGroups). */
        if( keep_unopened_groups )
            UITree_ClearKeepingUnopenedGroups(app->tree);
        else
            UITree_Clear(app->tree);
        app->host.inv_transmit_hook_count = 0;
        app->host.var_transmit_hook_count = 0;
        app->host.stat_transmit_hook_count = 0;
    }

    /* RevConfig build, always: the config names the whole gameframe (chrome
     * widgets plus the cache interface packs mounted under them), and a manifest
     * that declares none of it still gets the plain `interface_id` mount
     * synthesised for it. That is what keeps declared sibling order meaningful —
     * a pack is baked *under* the rs_iface node its layout record placed, so
     * whatever the CS2 scripts then do to it stays inside that subtree.
     *
     * Only a dat2 bake runs CS2 -- dat1 interface packs carry IF1 scripts,
     * which the CS1 host evaluates on the tick instead. */
    if( UITreeBuilder_Active(&app->builder) )
        UITreeBuilder_Free(&app->builder); /* display-mode remount: re-Init below */
    if( App_UiLogic(app) == APP_UI_LOGIC_CS1 )
        UITreeBuilder_InitCS1(
            &app->builder,
            app->provider,
            app->tree,
            &app->invs,
            app->cfg.revconfig_ui_ini,
            app->cfg.revconfig_cache_ini);
    else
        UITreeBuilder_InitCS2(
            &app->builder,
            app->provider,
            app->tree,
            &app->invs,
            &app->host,
            app->cfg.revconfig_ui_ini,
            app->cfg.revconfig_cache_ini);
    if( app->cfg.revconfig_inline_ini )
        strncpy(
            app->builder.inline_ini_path,
            app->cfg.revconfig_inline_ini,
            sizeof(app->builder.inline_ini_path) - 1);
    /* A componentno-less rs_iface means "the root", which is whatever we are
     * being asked to root to — the manifest's boot interface on the first call,
     * the server's IF_SETTOPLEVEL group on a display-mode remount. */
    app->builder.root_interface_id = interface_id;
    /* Which [layout:] group this bake takes, and which it refuses. The
     * gameframe refuses the title group so the title screen's widgets -- and
     * their every-frame repaint -- never enter the in-game tree. */
    app->builder.layout_group[0] = '\0';
    app->builder.layout_group_exclude[0] = '\0';
    if( layout_group )
        strncpy(app->builder.layout_group, layout_group, sizeof(app->builder.layout_group) - 1);
    if( layout_group_exclude )
        strncpy(
            app->builder.layout_group_exclude,
            layout_group_exclude,
            sizeof(app->builder.layout_group_exclude) - 1);
    /* Bake remaps sprite/font ids to scene ids so the tree renders directly. */
    app->builder.bridge = &app->bridge;
    /* The bake waits only for what is read; App_RootVisualsContinuation binds the
     * models when they come. */
    app->builder.defer_visual = 1;
    /* Where a component's `role=` is interned. The table outlives the tree, so
     * a remount re-stamps the same ids onto the new nodes rather than handing
     * out fresh ones. */
    app->builder.roles = &app->ui_roles;
    UITreeBuilder_SetActive(&app->builder);

    /* Every bake decides for itself whether it may paint; the default is that
     * it may. Only App_Logout says otherwise, and it says so after this. */
    RS_ClientPhase_BakeStarted(&app->phase);
    /* A quiet bake leaves the bar where the loud one parked it (100) instead
     * of walking it back to zero for work the first bake already narrated.
     * @see app_boot_bake_is_quiet. */
    RS_BootState_BakeStarted(&app->boot, interface_id, app_boot_bake_is_quiet(app));
    /* The booted gameframe root is what IF_GETTOP reports: this client mounts
     * every server sub-interface into it and treats a differing server
     * IF_OPENTOP as informational (see rs_gameproto_exec), so the two agree. */
    app->host.top_interface_id = interface_id;

    /*
     * The profile's own preload list first, as the boot's first CHILD.
     *
     * The boot runs on the MAIN queue (app->main_queue): before login
     * there are no packets, so the boot is the main thread's job, and the
     * main queue is the one queue on which a task may ask for a frame -- the
     * whole point of a preload is to show the bar moving, and the boot's own
     * stages ask too (frame contract, app_work.h). The preload runs inline in the
     * boot, so its requests are the boot's; what it fans out (index opens,
     * prefetch waves) still goes on the load queue, where the reads
     * overlap as they always have.
     *
     * NULL on a profile that names no cache indices, which is every dat1
     * lane: their list is jag archives, loaded by other machinery.
     */
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_AppBoot_VTable;
    strncpy(task->task.name, "AppBoot", sizeof(task->task.name) - 1);
    task->app = app;
    PT_INIT(&task->pt);

    if( app->provider )
    {
        /* One of the two answers, never both: a profile lists cache indices
         * or jag archives, and each constructor returns NULL for the list
         * that is not its own. The epoch is not tested here because the
         * profile already decides it by what it declares. */
        struct ToriRS_Task* preload =
            CreateTask_Dat2Preload(app->provider, &app->title_profile.preload, &app->title_profile.login_replies);

        if( !preload )
        {
            preload = CreateTask_Dat1Preload(
                app->provider,
                &app->title_profile.preload,
                &app->title_profile.login_replies,
                CacheMounts_TakeDat1Prefetch(&app->cache_mounts));
        }
        /*
         * Awaited, not merely queued ahead: the boot waits for the loading
         * screen to end before it starts its own work (Task_AppBoot_Step), as
         * the deob's does. It used to run on regardless, which was harmless
         * while a preload was eight index reads that finished within the
         * frame -- and a use-after-free once a `groups=all` fill took
         * seconds: a second boot pass created a second preload task, both
         * found the same index absent, and the second one's decode replaced
         * (freed) the table the first one's fill was still walking. On the
         * main queue that cannot happen at all: a second boot is queued
         * behind the first, and the FIFO does not start it, or its preload,
         * until the first has ended.
         */
        task->preload = preload;
    }

    /* On the main queue, as every root of work the frame waits for is. While
     * the client boots App_PumpAsync drains it. */
    App_WorkBeforePicture(app, &task->task);
    /* The phase is BOOTING from here until a boot settles it, and this boot
     * commits to that: a mount queued behind it waits on the trigger. An
     * earlier boot still queued held it; this prime replaces that one. */
    ToriRS_Trigger_Prime(App_BootBuilt(app), ToriRS_TaskOwner(&task->task));
}

static void
app_reopen_detached_under(
    struct App* app,
    int group_id);

static struct UITreeInterfaceParent
app_take_detached(
    struct App* app,
    int container_uid);

/*
 * The tree's mounts join the kept ones as the tree is replaced.
 *
 * A kept record a re-root did not move stays kept: the reference keys a mount
 * by its component and its open-top touches none of them (rev 239
 * class415.method9502), so a sub in a slot only the old top has is still open
 * and is drawn again when that top returns. The phone's hotkey column is the
 * recorded case: opened in toplevel_osm:hotkeys once, never closed and never
 * opened again across the world map's switch to toplevel_display and back
 * (RSProx index 4398 [36], [44], [73]).
 *
 * The tree's record wins a slot both name; the tree's own always fit, and a
 * kept one is dropped only when the table is full.
 */
void
App_RootMountsDetach(struct App* app)
{
    struct UITreeInterfaceParent forgotten[UITREE_INTERFACE_PARENT_MAX];
    int forgotten_count;

    assert(app);
    assert(app->tree);
    forgotten_count = UITreeKeptMounts_Detach(
        &app->kept_mounts, app->tree->interface_parents, app->tree->interface_parent_count, forgotten);
    for( int i = 0; i < forgotten_count; i++ )
        TORIRS_ERR(
            "if-opentop: kept mount table full; iface=%d at 0x%08x is forgotten\n",
            forgotten[i].group_id,
            (unsigned)forgotten[i].container_uid);
}

void
App_OpenRootInterface(
    struct App* app,
    int interface_id)
{
    assert(app);
    /* The mounts go with the tree, but not out of the game: the IF_MOVESUBs
     * after an IF_OPENTOP move them into the new top (kept_mounts). */
    if( RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME && app->tree )
        App_RootMountsDetach(app);
    else
        UITreeKeptMounts_Clear(&app->kept_mounts);
    LongFrame_NoteLogin(RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME);
    /* The boot's config groups (app_login_warm_wanted): still split at the
     * login, or evicted since (the login then reads them itself). */
    if( RS_ClientPhase_Screen(&app->phase) != APP_SCREEN_GAME && app_login_warm_wanted(app) )
    {
        int resident = 0;

        for( int i = 0; i < DAT2_CONFIG_WARM_GROUPS; i++ )
            resident += Dat2_ConfigWarmIsResident(app->provider, i);
        if( app_login_warm_trace() )
            TORIRS_REPORT("login_warm: at the login %d/%d config groups resident; group cache %.2f MB\n", resident,
            DAT2_CONFIG_WARM_GROUPS,
            (double)Dat2GroupCache_Bytes(((struct Dat2BuildCache*)app->provider)->group_cache) / 1048576.0);
    }
    RS_ClientPhase_GameRooted(&app->phase);
    /* Leaving the title releases what only it drew -- its art and its fire
     * (app/app_scene.c) -- before the gameframe's bake clears the tree that
     * drew them. A re-root inside the game is not a scene change. */
    App_SceneEnter(app, APP_SCENE_GAME);
    app_open_tree(app, interface_id, NULL, APP_TITLE_LAYOUT_GROUP, true);
    /* The toplevel's mount, for on_interface: the tree was just cleared (which
     * announced the old top closed); this is the new one. */
    if( app->tree && interface_id > 0 )
        UITree_MountNotifyRoot(app->tree, interface_id);
    /* What was kept in this top's own slots comes back with it. Queued behind
     * the boot like any IF_OPENSUB that follows an IF_OPENTOP. */
    App_RootMountsReturn(app, interface_id);
}

void
App_RootMountsReturn(
    struct App* app,
    int interface_id)
{
    assert(app);
    app_reopen_detached_under(app, interface_id);
}

int
App_HasTitleScreen(struct App const* app)
{
    assert(app);
    /* Undeclared means absent, the whole revconfig contract: a profile that
     * names no [layout:title] has no title screen and must boot straight into
     * the game, the way every offline and bench manifest here already does. */
    return app->cfg.revconfig_ui_ini && app->cfg.revconfig_ui_ini[0] &&
           revconfig_ini_has_layout_group(app->cfg.revconfig_ui_ini, APP_TITLE_LAYOUT_GROUP);
}

void
App_OpenTitleScreen(struct App* app)
{
    assert(app);
    /* No root interface: the title screen is client widgets over a cache
     * background, and the gameframe the server will re-root to does not exist
     * until a login succeeds. */
    RS_ClientPhase_ShowTitle(&app->phase);
    UITreeKeptMounts_Clear(&app->kept_mounts);
    /* The title scene, from the boot or back from the game: the bake below
     * loads its art again if a login released it. @see app/app_scene.c. */
    App_SceneEnter(app, APP_SCENE_TITLE);
    app_open_tree(app, -1, APP_TITLE_LAYOUT_GROUP, NULL, false);
}

void
App_BootGameframeThenTitle(struct App* app)
{
    assert(app);
    ToriRS_BootTelemetry_Mark("boot_bake");
    /* The loading half of the boot, run FIRST: the same gameframe bake the
     * login used to pay for. Everything it fetches -- interface packs, media,
     * fonts, the profile's preload list -- lands in the provider's caches
     * before the login screen is offered, which is the reference's own order
     * (its bar walks "Loading interfaces"/"Loaded media" to 100 before the
     * title appears). The tree itself is baked to be thrown away: the swap in
     * app_title_swap_if_pending replaces it with the title tree the moment it
     * settles, and the post-login rebake redoes only the CPU half against
     * warm caches. */
    RS_ClientPhase_BootBake(&app->phase);
    App_SceneEnter(app, APP_SCENE_BOOT);
    app->title_session.pending_after_boot = true;
    app_open_tree(app, -1, NULL, APP_TITLE_LAYOUT_GROUP, false);
}

/* The warm gameframe bake settled: swap to the title screen. Called from the
 * two places that observe the bake finishing -- App_RunOnce before it can
 * render a frame of the gameframe, and App_BootWait so headless harnesses
 * return with the title (not the warm-up tree) as the settled state. */
void
app_title_swap_if_pending(struct App* app)
{
    assert(app);
    if( !app->title_session.pending_after_boot || !RS_ClientPhase_Ready(&app->phase) )
        return;
    app->title_session.pending_after_boot = false;
    App_OpenTitleScreen(app);
}

/* The mount task for an open, given the server's stored values to apply to
 * the group before its load scripts run (U3). */
static struct ToriRS_Task*
app_open_sub_task(
    struct App* app,
    struct Task_OpenSubRefresh const* self)
{
    struct ToriRS_Task* task = CreateTask_InterfaceOpenSub(
        app->provider,
        app->tree,
        &app->host,
        &app->invs,
        &app->bridge,
        self->target_uid,
        self->interface_id,
        self->type,
        &app->open_stats);
    assert(task);
    InterfaceOpen_SetStores(task, &app->if_texts, &app->if_hides, &app->if_colours);
    return task;
}

/* Does the tree record `group` mounted at `target_uid`? */
static int
app_slot_holds(
    struct App const* app,
    int target_uid,
    int group)
{
    int rec = UITree_InterfaceParentFind(app->tree, target_uid);
    return rec >= 0 && app->tree->interface_parents[rec].group_id == group;
}

/*
 * Close what the tree has mounted at `target_uid`: unload its group and drop
 * the record.
 *
 * This is the reference client's rule, and it has no per-slot cases in it:
 * `method9520` closes a sub-interface by unloading the whole widget group
 * (class304.method7206 nulls every Widget and clears the loaded flag), and
 * the single exemption lives on the OPEN side -- a group being moved to
 * another slot is not unloaded.
 */
static void
app_slot_reclaim(
    struct App* app,
    int target_uid)
{
    int rec = UITree_InterfaceParentFind(app->tree, target_uid);
    if( rec >= 0 )
    {
        int old_group = app->tree->interface_parents[rec].group_id;
        /* DRIVE_STAMP: sub_closed -- a=target_uid b=old_group.
         * Stamp while old_group is still in scope; App_CloseSubInterface
         * itself has no interface_id or type to carry. */
        APP_DRIVE_EVENT(app, RS_EVENT_SUB_CLOSED, target_uid, old_group, 0, 0);
        UITree_ReclaimInterfaceGroup(app->tree, old_group);
        RS_CS2Host_ClearHooksForInterfaceGroup(&app->host, old_group);
        App_MountsGroupClosed(app, old_group);
    }
    UITree_InterfaceParentClear(app->tree, target_uid);
}

/* Unmount what is at `target_uid` and tell the tree a sub-interface went away,
 * as the mount path does (task_interface_open step 8): the gameframe's
 * `on_sub_change` is what decides whether the sidebar shows the tab strip or
 * whatever replaced it. */
static void
app_slot_unmount(
    struct App* app,
    int target_uid)
{
    app_slot_reclaim(app, target_uid);
    RS_CS2_CallSubChangeHooks(&app->host);
}

/* The moved group is still where the move found it, and the destination
 * exists. */
static int
app_move_sub_relinkable(
    struct App const* app,
    struct Task_OpenSubRefresh const* self)
{
    return app_slot_holds(app, self->move_from_uid, self->interface_id) &&
           UITree_FindByComponentId(app->tree, self->target_uid) >= 0;
}

/*
 * IF_MOVESUB (class415.method9481): close what the destination holds
 * (unloading it unless it is the moved group), unlink the source's record and
 * put it at the destination, and lay the destination out. The moved group is
 * NOT unloaded: its nodes, what its scripts built and the subs open inside it
 * stay, and its load scripts do not run again. Then the sub-change hooks, as
 * for any mount change (method9490).
 */
static void
app_move_sub_relink(
    struct App* app,
    struct Task_OpenSubRefresh const* self)
{
    if( !app_slot_holds(app, self->target_uid, self->interface_id) )
        app_slot_reclaim(app, self->target_uid);
    UITree_InterfaceParentClear(app->tree, self->move_from_uid);
    APP_DRIVE_EVENT(app, RS_EVENT_SUB_CLOSED, self->move_from_uid, self->interface_id, 0, 0);
    InterfaceOpen_MountGroupUnder(app->tree, self->target_uid, self->interface_id, self->type);
    UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

static enum ToriRS_TaskStep
Task_OpenSubRefresh_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_OpenSubRefresh* self = (struct Task_OpenSubRefresh*)base;
    struct App* app = self->app;

    PT_BEGIN(&self->pt);
    /* IF_OPENTOP's boot and this mount both ride the main queue, the boot
     * ahead (App_RootMountsReturn queues these behind it), so the FIFO has
     * normally finished the boot by now. Wait out APP_STATE_BOOTING all the
     * same, so the new root's slots exist before mount_pack_under_target
     * asserts, whoever queued this.
     *
     * Parked on the boot's trigger, which the boot primes for exactly as
     * long as the phase is BOOTING (app_open_tree) and fires when it settles:
     * not a poll, and not a bare PT_YIELD loop, which spun a tick's
     * exec drain at 100% CPU while whatever was booting waited for the frame
     * loop's turn -- measured on every Display-panel layout switch, back when
     * the boot ran on the load queue. */
    while( RS_ClientPhase_Booting(&app->phase) )
        TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, App_BootBuilt(app));
    if( self->interface_id > 0 && UITree_FindByComponentId(app->tree, self->target_uid) < 0 )
    {
        TORIRS_ERR(
            "if-opensub: target 0x%08x missing after boot (iface=%d); skip\n",
            (unsigned)self->target_uid,
            self->interface_id);
        PT_EXIT(&self->pt);
    }
    /* IF_MOVESUB: relink the group where it is still mounted at the source;
     * otherwise (it was closed or moved meanwhile) the move is an open. */
    if( self->move_from_uid >= 0 && !app_move_sub_relinkable(app, self) )
        self->move_from_uid = -1;
    if( self->move_from_uid >= 0 )
    {
        app_move_sub_relink(app, self);
        RS_CS2_CallSubChangeHooks(&app->host);
    }
    else if( self->interface_id > 0 )
    {
        TASK_AWAIT_TASK(self, app_open_sub_task(app, self));
        /* U6: the pack is not in the cache, so nothing was mounted. The
         * slot's outgoing group closes all the same -- the reference closes
         * it before it opens (class415.method9520 from the IF_OPENSUB arm) --
         * and there is no mount to report. */
        if( !app_slot_holds(app, self->target_uid, self->interface_id) )
        {
            TORIRS_ERR(
                "if-opensub: iface=%d not mounted at 0x%08x; the slot is closed\n",
                self->interface_id,
                (unsigned)self->target_uid);
            app_slot_reclaim(app, self->target_uid);
            self->interface_id = -1;
        }
        else
            (void)App_MountVisualsContinuation(app, self->interface_id);
    }
    else
    {
        /* IF_CLOSESUB: reclaim the outgoing group, then drop the mount record.
         *
         * This is the reference client's rule, and it has no per-slot cases in
         * it: `method9520` closes a sub-interface by unloading the whole widget
         * group (class304.method7206 nulls every Widget and clears the loaded
         * flag), and the single exemption lives on the OPEN side — a group
         * being moved to another slot is not unloaded. So a close always
         * reclaims here.
         *
         * The version before this hid the group instead (hide +
         * mount_hidden on its roots) so the next mount could reuse the bake,
         * with `chatbox:chatmodal` carved out because alternating
         * chat_left/chat_right left shadowed text that IF_SETTEXT then
         * updated instead of the live copy. That carve-out was the
         * optimisation admitting it was wrong; reclaiming everywhere is both
         * the parity behaviour and one rule instead of two.
         *
         * Hiding the SLOT here was wrong in an earlier version still: nothing
         * ever un-hides a slot, so after one close every later mount into it
         * laid out and never drew. The mount task asserts interface_id>0, so
         * a close never routes through it. */
        app_slot_unmount(app, self->target_uid);
    }
    App_RefreshAfterTreeMutation(app);
    /* DRIVE_STAMP: sub_mounted -- a=target_uid b=interface_id c=type.
     * HERE, at the end of the mount task and after the refresh, not at the
     * enqueue: an await that fires at the enqueue hands a test a target_uid
     * it cannot yet query. A same-group remount is the normal dialogue
     * paging case and is a real edge (D5) -- do not suppress it. Gated on
     * interface_id > 0: this join point is shared with the close branch
     * above, which reaches here with no mount to report. */
    if( self->interface_id > 0 )
        APP_DRIVE_EVENT(
            app, RS_EVENT_SUB_MOUNTED, self->target_uid, self->interface_id, self->type, 0);
    PT_END(&self->pt);
}

static void
Task_OpenSubRefresh_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Process(), base);
}

static struct ToriRS_TaskVTable Task_OpenSubRefresh_VTable = {
    .step = Task_OpenSubRefresh_Step,
    .free = Task_OpenSubRefresh_Free,
};

/*
 * The group in a slot once every mount change already asked for has landed.
 *
 * A mount change is a task on the main queue, and one caller can queue
 * several before any of them runs: IF_RESYNC closes what the snapshot does not
 * restate and reopens the rest, the close-modals sweep closes every modal
 * slot, IF_MOVESUB closes one slot and opens another. The tree has not seen
 * those yet, so the newest mount task still queued for the slot is the answer
 * (a queued close answers 0), and the tree's record only when none is.
 */
static int
app_queued_slot_group(
    struct App const* app,
    int target_uid,
    int* out_queued)
{
    struct ToriRS_Task const* task;
    int group = 0;
    int queued = 0;
    int idx;

    assert(app);
    assert(app->main_queue.queue);
    for( task = app->main_queue.queue->head; task; task = task->next )
    {
        struct Task_OpenSubRefresh const* mount;

        if( task->vtable != &Task_OpenSubRefresh_VTable )
            continue;
        mount = (struct Task_OpenSubRefresh const*)task;
        if( mount->target_uid == target_uid )
        {
            group = mount->interface_id > 0 ? mount->interface_id : 0;
            queued = 1;
        }
        else if( mount->move_from_uid == target_uid )
        {
            /* A queued move empties its source. */
            group = 0;
            queued = 1;
        }
    }
    *out_queued = queued;
    if( queued || !app->tree )
        return group;
    idx = UITree_InterfaceParentFind(app->tree, target_uid);
    return idx >= 0 ? app->tree->interface_parents[idx].group_id : 0;
}

/*
 * Closing a group out of a slot disarms it, in wire order, and unloads it
 * unless `incoming_group` is the same group going straight back in.
 *
 * The reference's one close, class415.method9520, ends in
 * Statics.method12095: every IF_SETEVENTS node on the closed group's
 * components is unlinked. IF_CLOSESUB, an IF_OPENSUB onto an occupied slot --
 * the SAME group included, the unload flag is the only thing that differs --
 * and the destination of an IF_MOVESUB all go through it. So a server that
 * arms a list once at login and later remounts it has a dead list in the real
 * client (the quest list after a journal tab switch). This client kept the
 * arming and was kinder than the client the server has to satisfy.
 *
 * The unload flag (Statics.method7193) drops the group's IfType.list, and the
 * hides, texts and colours the server set on it with it. IF_CLOSESUB passes
 * true; IF_OPENSUB passes "the slot held a different group"; IF_MOVESUB
 * (class415.method9481) "the moved group is not the one already there". Pass
 * 0 for no incoming group.
 *
 * At the call, where the reference does it -- inside the packet's own
 * handler, before the next packet (the server's re-arm for the incoming
 * group) applies.
 */
static void
app_close_slot(
    struct App* app,
    int target_uid,
    int incoming_group)
{
    int queued;
    int group = app_queued_slot_group(app, target_uid, &queued);
    struct RS_ServerState state;
    int unloaded;

    if( group <= 0 )
        return;
    /* The rule is the packet model's (RS_ServerState_SlotGroupLeaves), which
     * the headless client applies to its own records; which group the slot
     * held is this client's to know. */
    App_ServerStateBind(app, &state);
    unloaded = RS_ServerState_SlotGroupLeaves(&state, group, incoming_group);
    if( torirs_env_net_debug() )
    {
        TORIRS_LOG("if_setevents: group %d closed, its arming dropped\n", group);
        if( unloaded )
            TORIRS_LOG("if_set*: group %d unloaded, its stored values dropped\n", group);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

static void
app_enqueue_mount(
    struct App* app,
    int target_uid,
    int interface_id,
    int type,
    int move_from_uid)
{
    struct Task_OpenSubRefresh* task;

    assert(app);
    /*
     * Any mount change drops the "Please wait..." latch — the reference clears
     * it on if_opentop, if_opensub and if_closesub alike, because whatever the
     * pausebutton was waiting for has now arrived.
     *
     * It has to be spelled out here rather than left to the node ref going
     * stale: re-opening the SAME group into the same slot deliberately does
     * not reclaim the group (see Task_OpenSubRefresh_Step), and a dialogue pack
     * is exactly that — page after page of interface 231 — so the latched
     * node survives the remount that answered it.
     */
    if( app->tree )
        UITree_SetPausePending(app->tree, -1);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_OpenSubRefresh_VTable;
    strncpy(task->task.name, "OpenSubRefresh", sizeof(task->task.name) - 1);
    task->app = app;
    task->target_uid = target_uid;
    task->interface_id = interface_id;
    task->type = type;
    task->move_from_uid = move_from_uid;
    PT_INIT(&task->pt);
    App_WorkBeforePicture(app, &task->task);
}

static void
app_enqueue_open_sub(
    struct App* app,
    int target_uid,
    int interface_id,
    int type)
{
    app_enqueue_mount(app, target_uid, interface_id, type, -1);
}

int
App_SlotMountQueued(
    struct App const* app,
    int target_uid,
    int interface_id,
    int type)
{
    struct ToriRS_Task const* task;
    int found = 0;

    assert(app);
    assert(app->main_queue.queue);
    for( task = app->main_queue.queue->head; task; task = task->next )
    {
        struct Task_OpenSubRefresh const* mount;

        if( task->vtable != &Task_OpenSubRefresh_VTable )
            continue;
        mount = (struct Task_OpenSubRefresh const*)task;
        if( mount->target_uid == target_uid )
            found = mount->interface_id == interface_id && mount->type == type;
        else if( mount->move_from_uid == target_uid )
            found = 0;
    }
    return found;
}

static void
app_open_sub(
    struct App* app,
    int target_uid,
    int interface_id,
    int type)
{
    assert(app);
    /* DRIVE_STAMP: sub_opened -- a=target_uid b=interface_id c=type.
     * The QUEUED edge, not the mounted one: ui.await_open uses it to know a
     * mount is coming, and nothing may query the tree off it. */
    APP_DRIVE_EVENT(app, RS_EVENT_SUB_OPENED, target_uid, interface_id, type, 0);
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "if-opensub: mount iface=%d under uid=0x%08x (%d<<16|%d) type=%d\n",
            interface_id,
            (unsigned)target_uid,
            (target_uid >> 16) & 0xffff,
            target_uid & 0xffff,
            type);
    /* Type 0 is the modal mount. Recorded on the OPEN and not on the close --
     * App_CloseSubInterface reaches app_enqueue_open_sub directly with
     * iface -1, so an unmount cannot erase the frame's answer. */
    if( type == 0 && interface_id > 0 )
        RS_UISlots_SetModalHost(&app->slots, target_uid);
    app_enqueue_open_sub(app, target_uid, interface_id, type);
}

static void
app_close_sub(
    struct App* app,
    int target_uid)
{
    assert(app);
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "if-closesub: unmount uid=0x%08x (%d<<16|%d)\n",
            (unsigned)target_uid,
            (target_uid >> 16) & 0xffff,
            target_uid & 0xffff);
    /* iface_id <= 0 makes the mount task just clear the slot. */
    app_enqueue_open_sub(app, target_uid, -1, 0);
}

void
App_OpenSubInterface(
    struct App* app,
    int target_uid,
    int interface_id,
    int type)
{
    assert(app);
    app_close_slot(app, target_uid, interface_id);
    app_open_sub(app, target_uid, interface_id, type);
}

void
App_CloseSubInterface(
    struct App* app,
    int target_uid)
{
    assert(app);
    /* A mount kept for a top that is not the live one closes too: the
     * reference's table is one table. */
    (void)app_take_detached(app, target_uid);
    app_close_slot(app, target_uid, 0);
    app_close_sub(app, target_uid);
}

void
App_CloseModalSub(
    struct App* app,
    int target_uid)
{
    int queued;

    assert(app);
    assert(app->tree);
    (void)app_queued_slot_group(app, target_uid, &queued);
    if( queued || RS_ClientPhase_Booting(&app->phase) )
    {
        App_CloseSubInterface(app, target_uid);
        return;
    }
    (void)app_take_detached(app, target_uid);
    app_close_slot(app, target_uid, 0);
    UITree_SetPausePending(app->tree, -1);
    app_slot_unmount(app, target_uid);
    App_RefreshAfterTreeMutation(app);
}

void
App_KeptMountsClear(struct App* app)
{
    assert(app);
    UITreeKeptMounts_Clear(&app->kept_mounts);
}

void
App_KeptMountAdd(
    struct App* app,
    int target_uid,
    int interface_id,
    int type)
{
    assert(app);
    assert(interface_id > 0);
    /* The table's size is this client's; how many the server states is not. */
    if( !UITreeKeptMounts_Add(&app->kept_mounts, target_uid, interface_id, type) )
        TORIRS_ERR(
            "if-resync: kept mount table full; iface=%d at 0x%08x is forgotten\n",
            interface_id,
            (unsigned)target_uid);
}

/* Take the kept mount at `container_uid` out of kept_mounts: its record, or a
 * group of 0 when none is kept there. */
static struct UITreeInterfaceParent
app_take_detached(
    struct App* app,
    int container_uid)
{
    return UITreeKeptMounts_Take(&app->kept_mounts, container_uid);
}

/* A kept group moved into the new top brings what was open inside it: the
 * quest list in the journal's tab_container, the chat channel in its side
 * panel. Their slots are the group's own components, so their uids do not
 * change; each reopens where it was, after the group it lives in. A top that
 * returns brings back what was kept in its own slots the same way. */
static void
app_reopen_detached_under(
    struct App* app,
    int group_id)
{
    int i = 0;

    while( i < UITreeKeptMounts_Count(&app->kept_mounts) )
    {
        struct UITreeInterfaceParent inner = *UITreeKeptMounts_At(&app->kept_mounts, i);

        if( (inner.container_uid >> 16) != group_id )
        {
            i++;
            continue;
        }
        app_take_detached(app, inner.container_uid);
        app_open_sub(app, inner.container_uid, inner.group_id, inner.type);
        app_reopen_detached_under(app, inner.group_id);
        i = 0;
    }
}

void
App_MoveSubInterface(
    struct App* app,
    int source_uid,
    int dest_uid)
{
    int idx;
    int group_id;
    int type;
    int queued;

    assert(app);
    assert(app->tree);
    /* The executor refuses a negative uid off the wire (IF_MOVESUB). */
    assert(source_uid >= 0);
    assert(dest_uid >= 0);
    idx = UITree_InterfaceParentFind(app->tree, source_uid);
    if( idx < 0 )
    {
        /*
         * Not in this tree: either a sub of the top an IF_OPENTOP just
         * replaced (relinked, as the deob does, by reopening it in the new top
         * with everything that was open inside it), or an empty slot, whose
         * move still closes what it lands on (class415.method9481 closes the
         * destination before it looks at the source).
         */
        struct UITreeInterfaceParent kept = app_take_detached(app, source_uid);

        app_close_slot(app, dest_uid, kept.group_id);
        if( kept.group_id > 0 )
        {
            app_open_sub(app, dest_uid, kept.group_id, kept.type);
            app_reopen_detached_under(app, kept.group_id);
        }
        else if( app_queued_slot_group(app, dest_uid, &queued) > 0 )
            app_close_sub(app, dest_uid);
        return;
    }
    group_id = app->tree->interface_parents[idx].group_id;
    type = app->tree->interface_parents[idx].type;
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "if-movesub: group=%d type=%d src=0x%08x dest=0x%08x\n",
            group_id,
            type,
            (unsigned)source_uid,
            (unsigned)dest_uid);
    /* The reference (class415.method9481) closes only what the move lands
     * on; the moved group is relinked, not closed, and keeps its arming, its
     * nodes and everything its scripts built (U7: this used to close the
     * source, which unloaded the group, and re-bake it from the pack at the
     * destination). */
    app_close_slot(app, dest_uid, group_id);
    APP_DRIVE_EVENT(app, RS_EVENT_SUB_OPENED, dest_uid, group_id, type, 0);
    if( type == 0 )
        RS_UISlots_SetModalHost(&app->slots, dest_uid);
    app_enqueue_mount(app, dest_uid, group_id, type, source_uid);
}


/*
 * What the web page's device check chose, confirmed by the player with OK
 * (src/web/torirs_devicecheck.js; the page sets these for that boot alone).
 *
 * Written INTO the option store, exactly as the Limit Framerate row and
 * Client Settings write them, so the pacer, the Settings panel's read-back
 * and preferences.ini all hold the one value -- and a later boot with no
 * check (the player ticked "Don't ask again") keeps it. The renderer: this
 * boot already runs it (the page put its flag on the command line, so the
 * launch is flagged and the stored pick does not move it); storing it makes
 * it the renderer an unflagged launch starts with next time.
 *
 * A value the page cannot produce is reported and left alone: the check is
 * a suggestion the player accepted, not a reason to stop the client.
 */
static void
app_boot_apply_device_check(struct App* app)
{
    char const* fps_text = torirs_env_device_check_fps();
    char const* renderer_text = torirs_env_device_check_renderer();

    assert(app);
    if( fps_text )
    {
        long const fps = strtol(fps_text, NULL, 10);
        if( fps == 5 || fps == 15 || fps == 20 || fps == 30 || fps == 60 || fps == 999 )
        {
            RS_CS2Host_SetOption(
                &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP, (int)fps);
            RS_CS2Host_SetOption(
                &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND,
                (int)fps);
            TORIRS_REPORT("frame: device check cap %ld fps\n", fps);
        }
        else
            TORIRS_ERR("frame: TORIRS_DEVICE_CHECK_FPS=%s is not a Limit Framerate row\n", fps_text);
    }
    if( renderer_text )
    {
        long const value = strtol(renderer_text, NULL, 10);
        if( value > RS_CS2_RENDERER_LAUNCH_DEFAULT && value <= RS_CS2_RENDERER_MAX )
        {
            RS_CS2Host_SetOption(
                &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_RENDERER, (int)value);
            TORIRS_REPORT("renderer: device check pick %ld stored\n", value - 1);
        }
        else
            TORIRS_ERR("renderer: TORIRS_DEVICE_CHECK_RENDERER=%s is out of range\n", renderer_text);
    }
}
