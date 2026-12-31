#include "main/main_internal.h"

/* What the arguments left open, settled before App_Init reads cfg: the
 * cache identity and directory, JS5, the RevConfig pair, the boot
 * interface, and the layout root (TORIRS_ROOT_SIZE, or the stated window).
 * A preview's requested size comes back through preview_width/height.
 * MAIN_CONTINUE, or the exit code. */
int
MainConfig_Settle(
    struct MainHost* host,
    int* preview_width,
    int* preview_height)
{
    assert(host);
    static char derived_cache_ini[512];
    /* Cache identity is required. Prefer the manifest; otherwise resolve --rev
     * through the named-profile registry. Bare --dat1/--dat2 is not enough. */
    if( !host->cfg.cache_identity_set )
    {
        char const* rev = host->cfg.net.rev_name;
        if( !rev || !rev[0] )
            rev = getenv("TORIRS_REV");
        struct RSCache named;
        if( rev && rev[0] && RSCache_ProfileByName(rev, &named) )
        {
            host->cfg.cache_game = named.game;
            host->cfg.cache_epoch = named.epoch;
            host->cfg.cache_revision = named.revision;
            host->cfg.cache_quirks = named.quirks;
            host->cfg.cache_identity_set = 1;
            host->cfg.cache_kind = named.epoch == 1 /* DAT1 */ ? APP_CACHE_DAT1 : APP_CACHE_DAT2;
        }
        else
        {
            TORIRS_LOG(
                "torirs: cache identity unset — pass --manifest <boot.ini> (with "
                "epoch/game/revision/quirks) or --rev <name>\n");
            return 1;
        }
    }

    /* Kind-specific defaults, applied only where the command line was silent.
     * A dat1 cache has no gameframe interface to open, so it always needs a
     * RevConfig; dat2 keeps opening interface_id unless one is given. */
    if( !host->cfg.cache_dir )
        host->cfg.cache_dir = host->cfg.cache_kind == APP_CACHE_DAT1 ? DAT1_CACHE_DIR : DAT2_CACHE_DIR;

    {
        char error[192];
        if( ToriRS_ExecutorConfig_ResolveJs5(&host->executor_cfg, &host->cfg, error, sizeof(error)) != 0 )
        {
            TORIRS_ERR("torirs: %s\n", error);
            return 1;
        }
        if( host->executor_cfg.js5_enabled )
            TORIRS_LOG(
                "torirs: js5 host=%s port=%d fallback=%d revision=%d cache=%s\n",
                host->executor_cfg.js5_host,
                host->executor_cfg.js5_port,
                host->executor_cfg.js5_fallback_port,
                host->executor_cfg.js5_revision,
                host->cfg.cache_dir);
    }
#if defined(TORIRS_PLATFORM_WEB)
    if( host->executor_cfg.js5_enabled )
    {
        TORIRS_LOG("torirs: JS5 incremental cache loading is native-only\n");
        return 1;
    }
#endif
    if( !host->cfg.revconfig_ui_ini && host->cfg.cache_kind == APP_CACHE_DAT1 )
    {
        host->cfg.revconfig_ui_ini = DEFAULT_REVCONFIG_UI;
        if( !host->cfg.revconfig_cache_ini )
            host->cfg.revconfig_cache_ini = DEFAULT_REVCONFIG_CACHE;
    }
    /* `--revconfig` / `--revconfig-cache` (and a manifest's keys, already held
     * to the same names by bootmanifest.c) must name client revconfig files
     * (docs/PACK_REVCONFIG.md, phase 8): an old name is refused with the new
     * one, never read as "no profile". */
    {
        char suggest[512];
        if( host->cfg.revconfig_ui_ini &&
            !BootManifest_ClientRevconfigName(host->cfg.revconfig_ui_ini, 1, suggest, sizeof(suggest)) )
        {
            TORIRS_ERR("torirs: --revconfig %s is not a client revconfig name; the file is now %s\n",
                host->cfg.revconfig_ui_ini, suggest);
            return 1;
        }
        if( host->cfg.revconfig_cache_ini &&
            !BootManifest_ClientRevconfigName(host->cfg.revconfig_cache_ini, 0, suggest, sizeof(suggest)) )
        {
            TORIRS_ERR("torirs: --revconfig-cache %s is not a client revconfig name; the file is now %s\n",
                host->cfg.revconfig_cache_ini, suggest);
            return 1;
        }
    }
    /* An explicit --revconfig (the layout half, client_revconfig_<rev>_ui.ini)
     * usually has its revision's entry beside it, client_revconfig_<rev>.ini.
     * Derive it, but only adopt it if it actually exists -- UITreeBuilder
     * treats an empty path as "no cache INI". */
    if( host->cfg.revconfig_ui_ini && !host->cfg.revconfig_cache_ini )
    {
        size_t len = strlen(host->cfg.revconfig_ui_ini);
        char const* suffix = "_ui.ini";
        size_t suffix_len = strlen(suffix);
        if( len > suffix_len && strcmp(host->cfg.revconfig_ui_ini + len - suffix_len, suffix) == 0 &&
            len - suffix_len + strlen(".ini") < sizeof(derived_cache_ini) )
        {
            FILE* probe;
            snprintf(
                derived_cache_ini,
                sizeof(derived_cache_ini),
                "%.*s.ini",
                (int)(len - suffix_len),
                host->cfg.revconfig_ui_ini);
            probe = fopen(derived_cache_ini, "rb");
            if( probe )
            {
                fclose(probe);
                host->cfg.revconfig_cache_ini = derived_cache_ini;
            }
        }
    }

    /*
     * The boot interface, when neither a positional argument nor a manifest
     * named one. It is a cache id like any other, so the resolved profile
     * answers it: `[iface:boot]` in the *_ui.ini (or the cache half, or the
     * manifest's own inline sections -- all three are read here, in load
     * order).
     *
     * Left unset if the profile does not state one. A dat1 boot then has no
     * gameframe to open and says so; a dat2 boot does not come through here at
     * all, because its manifest states `interface_id` in `[ui:boot]`.
     */
    if( host->cfg.viewer.interface_id == INTERFACE_ID_UNSET )
    {
        struct RevConfigRefs boot_refs;
        int declared;
        RevConfigRefs_Init(&boot_refs);
        RevConfigRefs_LoadSources(
            &boot_refs, host->cfg.revconfig_ui_ini, host->cfg.revconfig_cache_ini, host->cfg.revconfig_inline_ini);
        declared = RevConfigRefs_Get(&boot_refs, "iface", "boot");
        RevConfigRefs_Free(&boot_refs);
        if( declared > 0 )
            host->cfg.viewer.interface_id = declared;
    }

    {
        /* An on-demand boot opens no directory, so naming one here would be a
         * line of output pointing at a cache this run never reads -- the
         * DEFAULT_CACHE_DIR fallback at that, which is somebody else's world.
         * Say where the bytes actually come from instead. */
        char const* cache_label = host->cfg.cache_on_demand ? "(on demand)" : host->cfg.cache_dir;

        if( host->cfg.revconfig_ui_ini )
            TORIRS_LOG(
                "torirs: %s cache=%s revconfig=%s cache_ini=%s\n",
                host->cfg.cache_kind == APP_CACHE_DAT1 ? "dat1" : "dat2",
                cache_label,
                host->cfg.revconfig_ui_ini,
                host->cfg.revconfig_cache_ini ? host->cfg.revconfig_cache_ini : "(none)");
        else
            TORIRS_LOG(
                "torirs: %s cache=%s iface=%d\n",
                host->cfg.cache_kind == APP_CACHE_DAT1 ? "dat1" : "dat2",
                cache_label,
                host->cfg.viewer.interface_id);
    }

    /* TORIRS_ROOT_SIZE=WxH: host the interface at the gameframe slot the client
     * would give it instead of the full canvas. Interfaces size themselves from
     * if_getheight() on their own root, so e.g. bank 12's settings page only
     * lays out correctly at the fixed-mode modal slot (~334 tall) — at the full
     * 503 canvas its centred rows slide down onto its absolute-positioned
     * buttons. Must be set before App_Init: the open path lays out immediately. */
    if( getenv("TORIRS_ROOT_SIZE") )
    {
        char* root_size_sep = NULL;
        long root_w = strtol(getenv("TORIRS_ROOT_SIZE"), &root_size_sep, 10);
        long root_h = root_size_sep && *root_size_sep ? strtol(root_size_sep + 1, NULL, 10) : 0;
        if( host->cfg.viewer.preview_bmp &&
            (root_w <= 0 || root_h <= 0 || root_w > 4096 || root_h > 4096) )
        {
            TORIRS_LOG("native preview size must be 1..4096 on each axis\n");
            return 1;
        }
        UITree_LayoutSetRootSize((int)root_w, (int)root_h);
        /* The ordinary client canvas has a deliberate 765x503 floor. A native
         * interface preview is a host slot rather than a game window, so keep
         * the requested dimensions and restore them after App_Init publishes
         * the normal canvas through App_SetCanvasSize. This opt-in path is the
         * only place where a sub-minimum canvas is legal. */
        if( host->cfg.viewer.preview_bmp )
        {
            *preview_width = (int)root_w;
            *preview_height = (int)root_h;
        }
        TORIRS_LOG("root_size: %dx%d\n", UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    }
    /* `[ui:boot] window` / --window: the stated boot size. Same slot as the
     * debug knob above and deliberately after it, so TORIRS_ROOT_SIZE keeps
     * winning; the window is created from the layout root a few hundred lines
     * down, so setting it here is what makes the WINDOW that size too.
     *
     * The test is "not fixed", not "== resizable": `cfg.window_mode` is 0 when
     * nobody stated a mode, and unstated means the host's own default, which is
     * resizable. Testing for resizable here made a plain `--window 1440x900`
     * boot silently at 765x503 — the mode it would run in and the mode it was
     * checked against were not the same value. Fixed mode ignores the size
     * either way: the canvas is pinned back to the fixed frame when the mode is
     * applied to the platform. */
    else if( host->cfg.window_w > 0 && host->cfg.window_h > 0 && host->cfg.window_mode != CS2VM_WINDOW_MODE_FIXED )
    {
#if !defined(TORIRS_PLATFORM_WEB)
        /* The map editor's window comes back where it was: its layout file
         * (editor_layout.ini) keeps the box the last run ended with, over the
         * manifest's `window=`; an explicit --window still wins -- except in
         * the editor File > Open revconfig started again, which takes the box
         * the window it replaces just left (TORIRS_EDITOR_SWAP_RESTORE). */
        if( MapEditorConfig_StatesContentDir(&host->cfg.map_editor)
            && (!host->editor_launch.window_from_cli || getenv("TORIRS_EDITOR_SWAP_RESTORE"))
            && MainEditorLaunch_LayoutWindow(&host->cfg.window_w, &host->cfg.window_h, &host->editor_launch.window_x, &host->editor_launch.window_y) )
            host->editor_launch.window_placed = 1;
#endif
        UITree_LayoutSetRootSize(host->cfg.window_w, host->cfg.window_h);
    }
    return MAIN_CONTINUE;
}

