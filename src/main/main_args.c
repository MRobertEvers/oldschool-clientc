#include "main/main_internal.h"

/* TORIRS_ERR, not TORIRS_LOG: usage follows an invalid argument, and a release
 * build compiles TORIRS_LOG out -- build_windows.ps1's launch smoke reads it. */
static void
main_print_usage(char const* program)
{
    TORIRS_ERR(
        "usage: %s [cache_dir] [interface_id] [--manifest <boot.ini>] "
        "[--dat1|--dat2] [--revconfig <client_revconfig_<rev>_ui.ini>] [--revconfig-cache "
        "<client_revconfig_<rev>.ini>] "
        "[--bmp] [--connect host[:port]] [--port N] [--offline] [--user U] "
        "[--pass P] [--rev lc254|lc245_2|lc289|osrs230|osrs239|osrs241|osrs242|osrs243] "
        "[--js5|--no-js5] [--js5-host H] [--js5-port N] "
        "[--js5-fallback-port N] [--js5-revision N] [--uncapped] [--unlocked] [--replay-speed X] "
        "[--replay <rsprox.bin[.gz]>] [--replay-at <tick>[,<tick>...]] [--replay-from <tick>] "
        "[--replay-digest] "
        "[--editor-view] [--maped tcp://host:port] [--maped-group N] "
        "[--camera x,z,level,yaw,pitch,zoom] "
        "[--pacer gameshell|deadline] "
        "[--windowmode fixed|resizable] [--window WxH] "
        "[--agent-port N] [--agent-port-file <path>] [--renderer-check] [--low-memory] "
        "[--opengl3|--opengl3-zbuffer|--opengl3-os235sailing|--opengl3-os241tfa|--webgl1|--webgl1-"
        "zbuffer|"
        "--webgl2|--webgl2-zbuffer|--webgl2-os235sailing|--webgl2-os241tfa|--gles2|--gles2-zbuffer|"
        "--gles3|--gles3-zbuffer|"
        "--gles3-os235sailing|--gles3-os241tfa|"
        "--d3d9|--d3d9-zbuffer|--d3d9-os235sailing|--d3d9-os241tfa|--soft3d|--soft3d-zbuffer|--"
        "soft3d-rszbuffer]\n",
        program);
}

#if (defined(TORIRS_HAVE_GLES2) && !defined(TORIRS_HAVE_GLES2_DUALCORE)) ||                         \
    (defined(TORIRS_HAVE_GLES3) && !defined(TORIRS_HAVE_GLES3_DUALCORE))
/* A phone may still have one of these flags in its extra_args.txt: it gets the renderer
 * the flag names, on one core. */
static void
main_args_dualcore_deprecated(char const* flag)
{
    TORIRS_ERR("torirs: %s is deprecated: running the single-core renderer\n", flag);
}
#endif

/* Apply one argv layer. Manifest-provided tokens are applied first and the
 * process argv second; every layer gets fresh positional slots, so an explicit
 * cache/interface positional replaces rather than follows a manifest one. */
int
MainArgs_ParseLayer(
    struct MainHost* host,
    int argc,
    char* const* argv,
    int first,
    int from_manifest,
    char const* program,
    struct MainArgState* state)
{
    assert(host);
    int argi;
    int positional = 0;
    int saw_offline = 0;
    int saw_connect = 0;
    int saw_js5_enable = 0;

    for( argi = first; argi < argc; argi++ )
    {
        if( strcmp(argv[argi], "--manifest") == 0 )
        {
            if( from_manifest )
            {
                TORIRS_ERR("torirs: [client:args] cannot contain --manifest\n");
                return 0;
            }
            if( argi + 1 >= argc )
                goto invalid;
            argi++; /* consumed by main's manifest pre-scan */
            continue;
        }
        if( strcmp(argv[argi], "--offline") == 0 )
        {
            saw_offline = 1;
            continue;
        }
        if( strcmp(argv[argi], "--port") == 0 && argi + 1 < argc )
        {
            host->cfg.net.connect_port = atoi(argv[++argi]);
            continue;
        }
        if( strcmp(argv[argi], "--js5") == 0 )
        {
            host->executor_cfg.js5_enabled = 1;
            saw_js5_enable = 1;
            continue;
        }
        if( strcmp(argv[argi], "--no-js5") == 0 )
        {
            host->executor_cfg.js5_enabled = 0;
            continue;
        }
        if( strcmp(argv[argi], "--js5-host") == 0 && argi + 1 < argc )
        {
            if( MainExecutor_SetJs5Host(host, argv[++argi]) != 0 )
                return 0;
            continue;
        }
        if( strcmp(argv[argi], "--js5-port") == 0 && argi + 1 < argc )
        {
            if( MainExecutor_ParseCliInt(
                    "--js5-port", argv[++argi], 1, 65535, &host->executor_cfg.js5_port) != 0 )
                return 0;
            continue;
        }
        if( strcmp(argv[argi], "--js5-fallback-port") == 0 && argi + 1 < argc )
        {
            if( MainExecutor_ParseCliInt(
                    "--js5-fallback-port",
                    argv[++argi],
                    0,
                    65535,
                    &host->executor_cfg.js5_fallback_port) != 0 )
                return 0;
            host->executor_cfg.js5_fallback_port_set = 1;
            continue;
        }
        if( strcmp(argv[argi], "--js5-revision") == 0 && argi + 1 < argc )
        {
            if( MainExecutor_ParseCliInt(
                    "--js5-revision", argv[++argi], 1, 2147483647, &host->executor_cfg.js5_revision) !=
                0 )
                return 0;
            host->executor_cfg.js5_revision_explicit = 1;
            continue;
        }
        if( strcmp(argv[argi], "--bmp") == 0 )
        {
            state->write_bmp = 1;
            continue;
        }
        if( strcmp(argv[argi], "--dat1") == 0 )
        {
            host->cfg.cache_kind = APP_CACHE_DAT1;
            host->cfg.cache_epoch = 1; /* RSCACHE_EPOCH_DAT1: keep identity coherent */
            continue;
        }
        if( strcmp(argv[argi], "--dat2") == 0 )
        {
            host->cfg.cache_kind = APP_CACHE_DAT2;
            host->cfg.cache_epoch = 2; /* RSCACHE_EPOCH_DAT2 */
            continue;
        }
        if( strcmp(argv[argi], "--revconfig") == 0 && argi + 1 < argc )
        {
            host->cfg.revconfig_ui_ini = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--revconfig-cache") == 0 && argi + 1 < argc )
        {
            host->cfg.revconfig_cache_ini = argv[++argi];
            continue;
        }
        /* The editor session refuses every save and Submit (CLAUDE.md: an
         * agent that only looks). */
        if( strcmp(argv[argi], "--editor-read-only") == 0 )
        {
            host->cfg.map_editor.read_only = 1;
            continue;
        }
        if( strcmp(argv[argi], "--connect") == 0 && argi + 1 < argc )
        {
            host->cfg.net.connect_target = argv[++argi];
            saw_connect = 1;
            continue;
        }
        if( strcmp(argv[argi], "--user") == 0 && argi + 1 < argc )
        {
            host->cfg.net.connect_user = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--pass") == 0 && argi + 1 < argc )
        {
            host->cfg.net.connect_pass = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--resume") == 0 && argi + 1 < argc )
        {
            host->cfg.net.connect_resume = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--rev") == 0 && argi + 1 < argc )
        {
            host->cfg.net.rev_name = argv[++argi];
            continue;
        }
        /* The map editor's viewer boot (editor/editor_view.h). */
        if( strcmp(argv[argi], "--editor-view") == 0 )
        {
            host->editor_launch.view_flag = 1;
            host->cfg.map_editor.panel = BOOTMANIFEST_EDITOR_PANEL_VIEW;
            continue;
        }
        /* A popped-out editor panel: a viewer that shows ONE panel module
         * filling the window, "world" included (editor/editor_view.h
         * EditorView_BootPanel). */
        if( strcmp(argv[argi], "--editor-panel") == 0 && argi + 1 < argc )
        {
            char const* module = argv[++argi];
            size_t const length = strlen(module);
            if( length == 0 || length > 31 || strspn(module, "abcdefghijklmnopqrstuvwxyz0123456789_") != length )
            {
                TORIRS_ERR("torirs: --editor-panel takes an editor panel module name, got '%s'\n", module);
                return 0;
            }
            host->editor_launch.view_flag = 1;
            host->cfg.map_editor.panel = BOOTMANIFEST_EDITOR_PANEL_VIEW;
            EditorView_SetBootPanel(module);
            continue;
        }
        if( strcmp(argv[argi], "--maped") == 0 && argi + 1 < argc )
        {
            int port = 0;
            if( !MainEditorLaunch_ParseMapedUrl(host, argv[++argi], &port) )
            {
                TORIRS_ERR("torirs: --maped takes tcp://host:port (or ws://, wss://), got '%s'\n",
                    argv[argi]);
                return 0;
            }
            host->cfg.map_editor.server = BOOTMANIFEST_EDITOR_SERVER_TCP;
            host->cfg.map_editor.server_host = host->editor_launch.maped_host;
            host->cfg.map_editor.server_port = port;
            continue;
        }
        if( strcmp(argv[argi], "--maped-group") == 0 && argi + 1 < argc )
        {
            char* end = NULL;
            long group = strtol(argv[++argi], &end, 10);
            if( end == argv[argi] || *end != '\0' || group < 1 || group > 2147483647L )
            {
                TORIRS_ERR("torirs: --maped-group takes a ToriRSMapEd Client id (1..), got '%s'\n",
                    argv[argi]);
                return 0;
            }
            host->cfg.map_editor.client_id = (int)group;
            continue;
        }
        if( strcmp(argv[argi], "--camera") == 0 && argi + 1 < argc )
        {
            host->editor_launch.view_camera_text = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--uncapped") == 0 )
        {
            host->pacing.uncapped = 1;
            continue;
        }
        if( strcmp(argv[argi], "--unlocked") == 0 )
        {
            host->pacing.unlocked_opt = 1;
            continue;
        }
        if( strcmp(argv[argi], "--replay") == 0 && argi + 1 < argc )
        {
            host->rsprox_replay.path = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--replay-at") == 0 && argi + 1 < argc )
        {
            host->rsprox_replay.at = argv[++argi];
            continue;
        }
        if( strcmp(argv[argi], "--replay-from") == 0 && argi + 1 < argc )
        {
            host->rsprox_replay.at = argv[++argi];
            host->rsprox_replay.run_after_seek = 1;
            continue;
        }
        if( strcmp(argv[argi], "--replay-digest") == 0 )
        {
            host->rsprox_replay.digest.on = 1;
            continue;
        }
        if( strcmp(argv[argi], "--replay-speed") == 0 && argi + 1 < argc )
        {
            /* Refused at once, like --pacer: a typo would otherwise take a
             * full boot to surface. */
            double const x = atof(argv[++argi]);
            int const milli = (int)(x * 1000.0 + 0.5);

            if( milli < NET_TRANSPORT_REPLAY_SPEED_MIN || milli > NET_TRANSPORT_REPLAY_SPEED_MAX )
            {
                fprintf(stderr, "torirs: --replay-speed %s is not %.2f..%.0f\n", argv[argi],
                        NET_TRANSPORT_REPLAY_SPEED_MIN / 1000.0, NET_TRANSPORT_REPLAY_SPEED_MAX / 1000.0);
                exit(2);
            }
            host->rsprox_replay.speed_milli = milli;
            continue;
        }
        if( strcmp(argv[argi], "--pacer") == 0 && argi + 1 < argc )
        {
            /* Rejected here rather than at pacer init, which does not run until
             * the cache and manifest are up: a typo would otherwise take a full
             * boot to surface, and for a knob whose only purpose is A/B
             * measurement, silently running the other arm is the worst outcome
             * there is. TORIRS_PACER is checked again at init, because the
             * environment does not come through here. */
            int pacer_ok = 0;
            host->pacing.pacer_name_opt = argv[++argi];
            ToriRS_Pacer_KindFromName(host->pacing.pacer_name_opt, &pacer_ok);
            if( !pacer_ok )
            {
                fprintf(
                    stderr,
                    "torirs: --pacer takes gameshell|deadline (got '%s')\n",
                    host->pacing.pacer_name_opt);
                return 0;
            }
            continue;
        }
        if( strcmp(argv[argi], "--windowmode") == 0 && argi + 1 < argc )
        {
            host->cfg.window_mode = CS2VM_WindowModeFromName(argv[++argi]);
            if( !host->cfg.window_mode )
            {
                TORIRS_LOG("torirs: --windowmode takes fixed|resizable\n");
                return 0;
            }
            continue;
        }
        if( strcmp(argv[argi], "--window") == 0 && argi + 1 < argc )
        {
            char* sep = NULL;
            long w = strtol(argv[++argi], &sep, 10);
            long h = (sep && *sep) ? strtol(sep + 1, NULL, 10) : 0;
            if( w <= 0 || h <= 0 )
            {
                TORIRS_LOG("torirs: --window takes WxH\n");
                return 0;
            }
            host->cfg.window_w = (int)w;
            host->cfg.window_h = (int)h;
            host->editor_launch.window_from_cli = 1;
            continue;
        }
        /* The agent control server's port (0 picks a free one) and the file
         * it writes the port to (docs/AGENT_API.md). Refused here when it is
         * not a port, like a bad --window: a launcher waiting on a server
         * that never listens would wait out its whole timeout. */
        if( strcmp(argv[argi], "--agent-port") == 0 && argi + 1 < argc )
        {
            host->agent_port_text = argv[++argi];
            if( !AgentServer_PortTextOk(host->agent_port_text) )
                return 0;
            continue;
        }
        if( strcmp(argv[argi], "--agent-port-file") == 0 && argi + 1 < argc )
        {
            host->agent_port_file = argv[++argi];
            continue;
        }
        /*
         * The GPU renderer flags. One spelling per lane, and each build accepts
         * only the spelling it can honour and names the right one otherwise, so
         * a flag is never silently ignored:
         *
         *   --opengl3[-zbuffer]   desktop GL 3.2 (TORIRS_HAVE_GL3)
         *   --webgl1[-zbuffer]    the browser: the GLES2 renderer on a WebGL1
         *                         context (TORIRS_HAVE_GLES2 + TORIRS_PLATFORM_WEB)
         *   --webgl2[-zbuffer]    the browser: the WebGL2 renderer, OpenGL ES
         *                         3.0 (TORIRS_HAVE_WEBGL2)
         *   --gles2[-zbuffer]     Android: the same GLES2 renderer on EGL
         *                         (TORIRS_HAVE_GLES2, not web)
         *
         * --webgl1 and --gles2 select the same renderer; they are kept as two
         * names because a manifest carrying the browser's flag must not be
         * aliased onto a phone unnoticed, or the reverse. --webgl2 is a
         * DIFFERENT renderer from both (platform_web_renderer_webgl2_*.c), so it
         * is a third name and not a modifier of the first.
         */
        if( strcmp(argv[argi], "--opengl3") == 0 || strcmp(argv[argi], "--opengl3-zbuffer") == 0 ||
            strcmp(argv[argi], "--opengl3-os235sailing") == 0 ||
            strcmp(argv[argi], "--opengl3-os241tfa") == 0 )
        {
            /* 1 the depth renderer, 2 Sailing OSRS, 3 Post-TFA OSRS. */
            int const zbuffer = strcmp(argv[argi], "--opengl3-zbuffer") == 0         ? 1
                                : strcmp(argv[argi], "--opengl3-os235sailing") == 0 ? 2
                                : strcmp(argv[argi], "--opengl3-os241tfa") == 0     ? 3
                                                                                     : 0;
            /* Read in every branch below but the "not built here" one. */
            (void)zbuffer;
#if defined(TORIRS_HAVE_GL3)
            state->use_opengl3 = 1;
            state->renderer_flag = 1;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            state->gl3_zbuffer = zbuffer;
            state->use_gles2 = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            continue;
#elif defined(TORIRS_HAVE_GLES2) && defined(TORIRS_PLATFORM_WEB)
            TORIRS_ERR(
                "torirs: this build renders through WebGL1 — use --webgl1%s\n",
                zbuffer ? "-zbuffer" : "");
            return 0;
#elif defined(TORIRS_HAVE_GLES2)
            TORIRS_ERR(
                "torirs: this build renders through GLES2 — use --gles2%s\n",
                zbuffer ? "-zbuffer" : "");
            return 0;
#else
            TORIRS_LOG("torirs: %s is not available in this build\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--webgl1") == 0 || strcmp(argv[argi], "--webgl1-zbuffer") == 0 )
        {
            int const zbuffer = strcmp(argv[argi], "--webgl1-zbuffer") == 0;
            /* Read in every branch below but the "not built here" one. */
            (void)zbuffer;
#if defined(TORIRS_HAVE_WEBGL1)
            state->use_webgl1 = 1;
            state->renderer_flag = 1;
            state->webgl1_zbuffer = zbuffer;
            state->use_gles2 = 0;
            state->gles2_zbuffer = 0;
            state->use_gles3 = 0;
            state->gles3_zbuffer = 0;
            state->gles3_dualcore = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            continue;
#elif defined(TORIRS_HAVE_GLES2)
            /* WebGL1 is a browser API. The renderer is the same one, but the
             * flag is refused rather than aliased, so a manifest written for
             * the browser does not run on a phone unnoticed. */
            TORIRS_ERR(
                "torirs: %s is the browser build's flag — use --gles2%s\n",
                argv[argi],
                zbuffer ? "-zbuffer" : "");
            return 0;
#elif defined(TORIRS_HAVE_GL3)
            TORIRS_LOG(
                "torirs: %s is the browser build's flag — use --opengl3%s\n",
                argv[argi],
                zbuffer ? "-zbuffer" : "");
            return 0;
#else
            TORIRS_LOG(
                "torirs: %s is the browser build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--webgl2") == 0 || strcmp(argv[argi], "--webgl2-zbuffer") == 0 ||
            strcmp(argv[argi], "--webgl2-os235sailing") == 0 ||
            strcmp(argv[argi], "--webgl2-os241tfa") == 0 )
        {
            /* 1 the depth renderer, 2 Sailing OSRS, 3 Post-TFA OSRS. */
            int const zbuffer = strcmp(argv[argi], "--webgl2-zbuffer") == 0         ? 1
                                : strcmp(argv[argi], "--webgl2-os235sailing") == 0 ? 2
                                : strcmp(argv[argi], "--webgl2-os241tfa") == 0     ? 3
                                                                                    : 0;
            /* Read in every branch below but the "not built here" one. */
            (void)zbuffer;
#if defined(TORIRS_HAVE_WEBGL2)
            state->use_webgl2 = 1;
            state->renderer_flag = 1;
            state->webgl2_zbuffer = zbuffer;
            state->use_webgl1 = 0;
            state->webgl1_zbuffer = 0;
            state->use_gles3 = 0;
            state->gles3_zbuffer = 0;
            state->gles3_dualcore = 0;
            state->use_gles2 = 0;
            state->gles2_zbuffer = 0;
            state->gles2_dualcore = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            continue;
#elif defined(TORIRS_HAVE_GLES2) && defined(TORIRS_PLATFORM_WEB)
            TORIRS_ERR(
                "torirs: this build has no WebGL2 renderer — use --webgl1%s\n",
                zbuffer ? "-zbuffer" : "");
            return 0;
#else
            TORIRS_LOG(
                "torirs: %s is the browser build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        /* Deprecated (platform.mk, GLES_DUALCORE). */
        if( strcmp(argv[argi], "--gles2-dualcore") == 0 ||
            strcmp(argv[argi], "--gles2-dualcore-zbuffer") == 0 )
        {
            int const zbuffer = strcmp(argv[argi], "--gles2-dualcore-zbuffer") == 0;
            (void)zbuffer;
#if defined(TORIRS_HAVE_GLES2)
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
            state->gles2_dualcore = 1;
#else
            main_args_dualcore_deprecated(argv[argi]);
#endif
            state->use_gles2 = 1;
            state->renderer_flag = 1;
            state->gles2_zbuffer = zbuffer;
            /* The launch tries GLES3 before GLES2: a manifest's --gles3 must
             * not outrank the command line's --gles2-dualcore. */
            state->use_gles3 = 0;
            state->gles3_zbuffer = 0;
            state->gles3_dualcore = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            continue;
#else
            TORIRS_ERR(
                "torirs: %s is the Android build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--gles3-dualcore") == 0 )
        {
            /* Deprecated. The GLES3 PAINTER through the dual-core lane. The depth and OSRS
             * renderers have no adapter (platform_androidarmv7_renderer_opengles3_dualcore.h). */
#if defined(TORIRS_HAVE_GLES3)
#if defined(TORIRS_HAVE_GLES3_DUALCORE)
            state->gles3_dualcore = 1;
#else
            main_args_dualcore_deprecated(argv[argi]);
#endif
            state->use_gles3 = 1;
            state->renderer_flag = 1;
            state->gles3_zbuffer = 0;
            state->use_gles2 = 0;
            state->gles2_zbuffer = 0;
            state->gles2_dualcore = 0;
            state->use_webgl1 = 0;
            state->webgl1_zbuffer = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            continue;
#else
            TORIRS_ERR(
                "torirs: %s is the Android build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--gles3") == 0 || strcmp(argv[argi], "--gles3-zbuffer") == 0 ||
            strcmp(argv[argi], "--gles3-os235sailing") == 0 || strcmp(argv[argi], "--gles3-os241tfa") == 0 )
        {
            int const zbuffer = strcmp(argv[argi], "--gles3-zbuffer") == 0        ? 1
                                : strcmp(argv[argi], "--gles3-os235sailing") == 0 ? 2
                                : strcmp(argv[argi], "--gles3-os241tfa") == 0     ? 3
                                                                                  : 0;
            /* Read in every branch below but the "not built here" one. */
            (void)zbuffer;
#if defined(TORIRS_HAVE_GLES3)
            state->use_gles3 = 1;
            state->renderer_flag = 1;
            state->gles3_zbuffer = zbuffer;
            state->gles3_dualcore = 0;
            state->use_gles2 = 0;
            state->gles2_zbuffer = 0;
            state->gles2_dualcore = 0;
            state->use_webgl1 = 0;
            state->webgl1_zbuffer = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            continue;
#elif defined(TORIRS_HAVE_WEBGL2)
            TORIRS_ERR(
                "torirs: %s is the Android build's flag — use --webgl2%s\n",
                argv[argi],
                zbuffer == 3 ? "-os241tfa" : zbuffer == 2 ? "-os235sailing" : zbuffer ? "-zbuffer" : "");
            return 0;
#else
            TORIRS_ERR(
                "torirs: %s is the Android build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--gles2") == 0 || strcmp(argv[argi], "--gles2-zbuffer") == 0 )
        {
            int const zbuffer = strcmp(argv[argi], "--gles2-zbuffer") == 0;
            /* Read in every branch below but the "not built here" one. */
            (void)zbuffer;
#if defined(TORIRS_HAVE_GLES2) && !defined(TORIRS_PLATFORM_WEB)
            state->use_gles2 = 1;
            state->renderer_flag = 1;
            state->gles2_zbuffer = zbuffer;
            state->gles2_dualcore = 0;
            /* The launch tries GLES3 before GLES2: a manifest's --gles3 must
             * not outrank the command line's --gles2. */
            state->use_gles3 = 0;
            state->gles3_zbuffer = 0;
            state->gles3_dualcore = 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            continue;
#elif defined(TORIRS_HAVE_GLES2)
            TORIRS_ERR(
                "torirs: %s is the Android build's flag — use --webgl1%s\n",
                argv[argi],
                zbuffer ? "-zbuffer" : "");
            return 0;
#else
            TORIRS_ERR(
                "torirs: %s is the Android build's flag and is not available here\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--d3d9") == 0 )
        {
#if defined(TORIRS_HAVE_D3D9)
            state->use_d3d9 = 1;
            state->renderer_flag = 1;
            state->use_opengl3 = 0;
            state->d3d9_zbuffer = 0;
            state->use_gles2 = 0;
            continue;
#else
            TORIRS_LOG("torirs: --d3d9 is not available in this build\n");
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--d3d9-zbuffer") == 0 || strcmp(argv[argi], "--d3d9-os235sailing") == 0 ||
            strcmp(argv[argi], "--d3d9-os241tfa") == 0 )
        {
#if defined(TORIRS_HAVE_D3D9)
            state->use_d3d9 = 1;
            state->renderer_flag = 1;
            state->use_opengl3 = 0;
            state->use_gles2 = 0;
            state->d3d9_zbuffer = strcmp(argv[argi], "--d3d9-os235sailing") == 0 ? 2
                                  : strcmp(argv[argi], "--d3d9-os241tfa") == 0  ? 3
                                                                                : 1;
            continue;
#else
            TORIRS_LOG("torirs: %s is not available in this build\n", argv[argi]);
            return 0;
#endif
        }
        if( strcmp(argv[argi], "--low-memory") == 0 )
        {
            /* The page's and the app's switch, before a revconfig is read
             * (RevConfigLoad_IsLowMemory) and a renderer is chosen. */
            setenv("TORIRS_LOW_MEMORY", "1", 1);
            continue;
        }
        if( strcmp(argv[argi], "--soft3d-rszbuffer") == 0 && !TORIPIXEL_IS_XRGB8888 )
        {
            TORIRS_LOG("torirs: --soft3d-rszbuffer is not available in this build "
                       "(pixel format %s, needs xrgb8888)\n",
                       TORIPIXEL_FORMAT_NAME);
            return 0;
        }
        if( strcmp(argv[argi], "--soft3d") == 0 || strcmp(argv[argi], "--soft3d-zbuffer") == 0 ||
            strcmp(argv[argi], "--soft3d-rszbuffer") == 0 )
        {
            /* Built on every lane, so never refused. Clears every GPU flag an
             * earlier layer set: the launch selection tries those first, and a
             * manifest's --webgl2 must not outrank the command line's --soft3d. */
            state->renderer_flag = 1;
            state->soft3d_zbuffer = strcmp(argv[argi], "--soft3d-zbuffer") == 0;
            state->soft3d_rszbuffer = strcmp(argv[argi], "--soft3d-rszbuffer") == 0;
            state->use_opengl3 = 0;
            state->gl3_zbuffer = 0;
            state->use_d3d9 = 0;
            state->d3d9_zbuffer = 0;
            state->use_gles2 = 0;
            state->gles2_zbuffer = 0;
            state->gles2_dualcore = 0;
            state->use_webgl2 = 0;
            state->webgl2_zbuffer = 0;
            state->use_webgl1 = 0;
            state->webgl1_zbuffer = 0;
            state->use_gles3 = 0;
            state->gles3_zbuffer = 0;
            state->gles3_dualcore = 0;
            continue;
        }
        if( positional == 0 && argv[argi][0] != '-' )
        {
            host->cfg.cache_dir = argv[argi];
            positional++;
            continue;
        }
        if( positional == 1 && argv[argi][0] != '-' )
        {
            /* strtol with the end pointer, not atoi: 0 is a REAL interface
             * (100guide_eggs_overlay), and atoi's 0-on-garbage made it
             * indistinguishable from a typo. Only non-numeric input and
             * negative ids are invalid. */
            char* id_end = NULL;
            host->cfg.viewer.interface_id = (int)strtol(argv[argi], &id_end, 10);
            if( id_end == argv[argi] || *id_end != '\0' || host->cfg.viewer.interface_id < 0 )
            {
                TORIRS_ERR("invalid interface id: %s\n", argv[argi]);
                return 0;
            }
            positional++;
            continue;
        }

    invalid:
        TORIRS_ERR(
            "torirs: invalid %s argument '%s'\n",
            from_manifest ? "[client:args]" : "command-line",
            argv[argi]);
        main_print_usage(program);
        return 0;
    }

    /* Resolve connectivity per layer. This lets a real `--offline` clear a
     * manifest-provided --connect, while a real --connect overrides manifest
     * offline. Within one layer, connect wins just as it did before. */
    if( saw_offline && !saw_connect )
        host->cfg.net.connect_target = NULL;
    /* Offline also suppresses an inherited JS5 producer. An explicit --js5 in
     * this same layer opts back into cache networking without reconnecting the
     * game transport. Later layers can override either result. */
    if( saw_offline && !saw_js5_enable )
        host->executor_cfg.js5_enabled = 0;
    return 1;
}

/* Used only while locating the boot manifest. It must understand which
 * options consume a value so a literal value equal to `--manifest` is not
 * mistaken for the bootstrap option before the real parser sees it. */
int
MainArgs_TakesValue(char const* argument)
{
    return strcmp(argument, "--manifest") == 0 || strcmp(argument, "--port") == 0 ||
           strcmp(argument, "--revconfig") == 0 || strcmp(argument, "--revconfig-cache") == 0 ||
           strcmp(argument, "--connect") == 0 || strcmp(argument, "--user") == 0 ||
           strcmp(argument, "--pass") == 0 || strcmp(argument, "--resume") == 0 ||
           strcmp(argument, "--rev") == 0 ||
           strcmp(argument, "--js5-host") == 0 || strcmp(argument, "--js5-port") == 0 ||
           strcmp(argument, "--js5-fallback-port") == 0 ||
           strcmp(argument, "--js5-revision") == 0 || strcmp(argument, "--windowmode") == 0 ||
           strcmp(argument, "--window") == 0 || strcmp(argument, "--replay") == 0 ||
           strcmp(argument, "--replay-at") == 0 || strcmp(argument, "--replay-from") == 0 ||
           strcmp(argument, "--maped") == 0 ||
           strcmp(argument, "--maped-group") == 0 || strcmp(argument, "--camera") == 0 ||
           strcmp(argument, "--editor-panel") == 0 || strcmp(argument, "--agent-port") == 0 ||
           strcmp(argument, "--agent-port-file") == 0;
}

/*
 * The viewer boot, settled once every argv layer is in: the camera (CLI over
 * `[editor:boot] camera=`), and what a VIEW may not be -- a window with no
 * Client to join, or one that dials a game server. Returns 0 to stop the boot
 * with the reason already printed.
 */
int
MainArgs_SettleEditorView(struct MainHost* host, struct BootManifest const* boot_manifest)
{
    assert(host);
    char const* camera_text = host->editor_launch.view_camera_text;

    if( !camera_text && boot_manifest->editor_camera[0] )
        camera_text = boot_manifest->editor_camera;
    if( camera_text )
    {
        int32_t values[TORIRSMAPED_CAMERA_VALUES];
        struct EditorViewCamera camera;

        if( !ToriRSMapEd_CameraParse(camera_text, values) )
        {
            TORIRS_ERR("torirs: --camera takes x,z,level,yaw,pitch,zoom (x/z in tiles, "
                "level 0..3, yaw/pitch 0..2047, zoom 0..65535), got '%s'\n",
                camera_text);
            return 0;
        }
        EditorView_CameraFromValues(values, &camera);
        EditorView_SetBootCamera(&camera);
        /* The world loads around the square the camera looks at. */
        host->cfg.spawn_x = camera.x / (64 * 128);
        host->cfg.spawn_z = camera.z / (64 * 128);
    }

    if( host->cfg.map_editor.client_id > 0 && host->cfg.map_editor.server != BOOTMANIFEST_EDITOR_SERVER_TCP )
    {
        TORIRS_ERR("torirs: --maped-group joins a Client on a torirsmaped daemon; name it "
            "with --maped tcp://host:port\n");
        return 0;
    }
    if( host->cfg.map_editor.panel != BOOTMANIFEST_EDITOR_PANEL_VIEW )
        return 1;

    if( host->cfg.map_editor.server != BOOTMANIFEST_EDITOR_SERVER_TCP )
    {
        TORIRS_ERR("torirs: --editor-view joins another window's editor session: name its "
            "ToriRSMapEd with --maped tcp://host:port (an embedded server has no other "
            "window)\n");
        return 0;
    }
    /* A view opens NO game connection: it is a window onto the editor's
     * document, and a game server dialled beside it would be a second world. */
    if( host->cfg.net.connect_target && host->cfg.net.connect_target[0] )
    {
        TORIRS_LOG("torirs: an editor view opens no game connection; ignoring %s%s\n",
            host->editor_launch.view_flag ? "--connect/[net:boot] " : "", host->cfg.net.connect_target);
        host->cfg.net.connect_target = NULL;
    }
    return 1;
}

/* The command line, in order: --manifest first (its values seed cfg and its
 * client args are the first layer), then the manifest's client args, then
 * argv, so the command line wins; then the RSProx replay and the headless
 * preview, which the environment may also name. MAIN_CONTINUE, or the exit
 * code. */
int
MainArgs_Parse(
    struct MainHost* host,
    int argc,
    char** argv)
{
    assert(host);
    char* manifest_argv[BOOTMANIFEST_CLIENT_ARG_MAX];
    int argi;
    int i;
#if MAIN_LAUNCH_SERVICE
    char const* launch_manifest_path = NULL;
#endif
    /* Pre-scan for --manifest so its values seed cfg before the flag loop;
     * explicit CLI flags below then override (precedence CLI > manifest). */
    host->editor_launch.window_from_cli = 0;
    host->editor_launch.window_placed = 0;
    host->editor_launch.window_x = 0;
    host->editor_launch.window_y = 0;
    for( argi = 1; argi < argc; argi++ )
    {
        if( strcmp(argv[argi], "--manifest") == 0 && argi + 1 < argc )
        {
#if MAIN_LAUNCH_SERVICE
            launch_manifest_path = argv[argi + 1];
#endif
            if( BootManifest_LoadFile(&host->boot_manifest, argv[argi + 1]) != 0 )
                return 1;
            BootManifest_ApplyToConfig(&host->boot_manifest, &host->cfg);
            BootManifest_ApplyToExecutorConfig(&host->boot_manifest, &host->executor_cfg);
#if defined(TORIRS_PLATFORM_WEB)
            /* This host's sockets are WebSockets (emscripten maps connect() to
             * ws://host:port), so the manifest's tcp host:port is the wrong
             * endpoint whenever the server keeps its WebSocket somewhere else —
             * LostCity serves the game on 43594/tcp and upgrades / on its web
             * port. Still before the flag loop, so --connect/--port win. */
            BootManifest_ApplyWebEndpoint(&host->boot_manifest, &host->cfg);
#endif
            break;
        }
        if( MainArgs_TakesValue(argv[argi]) && argi + 1 < argc )
            argi++;
    }
#if MAIN_LAUNCH_SERVICE
    /* Raid seam37: the embedded IO server's launch service (above
     * MainFrame_Step). Created at boot, idle until a launch item comes. */
    MainLaunch_Init(argv[0], launch_manifest_path);
#endif
#if MAIN_MACOS_DIALOGS
    /* The executor's folder chooser (files/pick_folder) is AppKit's. */
    PlatformX_IO_SetFolderPicker(PlatformMacDialog_PickFolder);
#endif

    for( i = 0; i < host->boot_manifest.client_arg_count; i++ )
        manifest_argv[i] = host->boot_manifest.client_args[i];
    if( !MainArgs_ParseLayer(host, 
            host->boot_manifest.client_arg_count, manifest_argv, 0, 1, argv[0], &host->args) )
        return 1;
    if( !MainArgs_ParseLayer(host, argc, argv, 1, 0, argv[0], &host->args) )
        return 1;
    if( !MainArgs_SettleEditorView(host, &host->boot_manifest) )
        return 1;
    if( !host->rsprox_replay.path && getenv("TORIRS_RSPROX_REPLAY") && getenv("TORIRS_RSPROX_REPLAY")[0] )
        host->rsprox_replay.path = getenv("TORIRS_RSPROX_REPLAY");
    if( !host->rsprox_replay.at && getenv("TORIRS_REPLAY_AT") && getenv("TORIRS_REPLAY_AT")[0] )
        host->rsprox_replay.at = getenv("TORIRS_REPLAY_AT");
    if( getenv("TORIRS_REPLAY_DIGEST") && strcmp(getenv("TORIRS_REPLAY_DIGEST"), "1") == 0 )
        host->rsprox_replay.digest.on = 1;
    if( host->rsprox_replay.path && !MainReplay_Open(host) )
        return 2;
    /* The headless preview (TORIRS_PREVIEW_BMP / TORIRS_PREVIEW_STATE) is the
     * offline viewer's launch option, read from the environment once, here:
     * every later test in this file and in the boot task asks cfg.viewer. */
    host->cfg.viewer.preview_bmp = getenv("TORIRS_PREVIEW_BMP");
    host->cfg.viewer.preview_state = getenv("TORIRS_PREVIEW_STATE");
    return MAIN_CONTINUE;
}

