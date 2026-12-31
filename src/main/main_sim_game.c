#include "main/main_internal.h"

/* Scheduled plugin settings edits use the normal validated config API. */
void
MainSim_PluginConfig(struct MainHost* host)
{
    assert(host);
    {
        static int initialized;
        static char const* cursor;
        if( !initialized )
        {
            cursor = getenv("TORIRS_SIM_PLUGIN_CONFIG");
            initialized = 1;
        }
        if( cursor && *cursor )
        {
            long at = -1;
            char id[64] = { 0 }, key[64] = { 0 }, value[192] = { 0 };
            if( sscanf(cursor, "%ld,%63[^,],%63[^,],%191[^;]", &at, id, key, value) != 4 ||
                at < 0 )
            {
                TORIRS_REPORT("sim_plugin_config: invalid input\n");
                cursor = NULL;
            }
            else if( host->harness.frame_count >= at && host->app.plugins )
            {
                int index = PluginHost_IndexOf(host->app.plugins, id);
                int applied =
                    index >= 0 && PluginHost_ConfigSet(host->app.plugins, index, key, value);
                TORIRS_REPORT(
                    "sim_plugin_config: frame=%ld id=%s key=%s applied=%d\n",
                    host->harness.frame_count,
                    id,
                    key,
                    applied);
                char const* next = strchr(cursor, ';');
                cursor = next ? next + 1 : NULL;
            }
        }
    }
}

/* Drive the same enable/disable operation used by plugin settings. */
void
MainSim_PluginToggle(struct MainHost* host)
{
    assert(host);
    {
        static int initialized;
        static char const* cursor;
        if( !initialized )
        {
            cursor = getenv("TORIRS_SIM_PLUGIN_TOGGLE");
            initialized = 1;
        }
        if( cursor && *cursor )
        {
            long at = -1;
            int enabled = -1;
            char id[64] = { 0 };
            if( sscanf(cursor, "%ld,%63[^,],%d", &at, id, &enabled) != 3 || at < 0 ||
                (enabled != 0 && enabled != 1) )
            {
                TORIRS_REPORT("sim_plugin_toggle: invalid input\n");
                cursor = NULL;
            }
            else if( host->harness.frame_count >= at && host->app.plugins )
            {
                int index = PluginHost_IndexOf(host->app.plugins, id);
                if( index >= 0 )
                    PluginHost_SetEnabled(host->app.plugins, index, enabled != 0);
                TORIRS_REPORT(
                    "sim_plugin_toggle: frame=%ld id=%s enabled=%d applied=%d\n",
                    host->harness.frame_count,
                    id,
                    enabled,
                    index >= 0);
                char const* next = strchr(cursor, ';');
                cursor = next ? next + 1 : NULL;
            }
        }
    }
}

/* TORIRS_SIM_HOOK="frame,com[;frame,com...]": dispatch a component's
 * onop (falling back to onclick) hook at that main-loop frame.
 *
 * The in-loop twin of the pre-loop TORIRS_SIM_CLICK, and it exists for
 * the same reason TORIRS_SIM_CLICK_AT does: the pre-loop block runs
 * before login completes, so it cannot reach anything the *server*
 * mounted — which at rev 230 is every side panel. Unlike SIM_CLICK_AT
 * this needs no coordinates and no visibility, so it can drive a
 * button on a panel whose tab is not selected. */
void
MainSim_Hook(struct MainHost* host)
{
    assert(host);
    {
        static char const* hook_cursor = NULL;
        static int hook_init = 0;
        static long hook_frame = -1;
        static long hook_com = 0;
        if( !hook_init )
        {
            hook_init = 1;
            hook_cursor = getenv("TORIRS_SIM_HOOK");
        }
        if( hook_frame < 0 && hook_cursor && *hook_cursor )
        {
            char* end = NULL;
            hook_frame = strtol(hook_cursor, &end, 0);
            if( end && *end == ',' )
            {
                hook_com = strtol(end + 1, &end, 0);
                hook_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                hook_cursor = NULL;
                hook_frame = -1;
            }
        }
        if( hook_frame >= 0 && host->harness.frame_count >= hook_frame && host->app.tree )
        {
            int32_t idx = UITree_FindByComponentId(host->app.tree, (int)hook_com);

            if( idx >= 0 )
            {
                struct UITreeRuntimeScriptHook hook =
                    UITree_Hook(host->app.tree, idx, UITREE_HOOK_ON_OP);
                if( hook.script_id <= 0 )
                    hook = UITree_Hook(host->app.tree, idx, UITREE_HOOK_ON_CLICK);
                TORIRS_LOG("sim_hook: com=0x%lx script=%d\n", hook_com, hook.script_id);
                /* A real op click latches which op it was; an onop script
                 * that switches on event_opindex (every list row does) is
                 * a no-op without it. 1 = the primary left-click op. */
                host->app.host.event_op_index = 1;
                RS_CS2_DispatchHook(&host->app.host, (int)hook_com, &hook);
            }
            else
                TORIRS_ERR("sim_hook: component 0x%lx not found\n", hook_com);
            hook_frame = -1;
        }
    }
}

/* TORIRS_SIM_OPLOC="frame,op,x,z,loc": send one normal object-menu
 * operation once the mock session is live. Unlike a server diagnostic,
 * this traverses the client's net_out_oploc encoder and the server's
 * regular OPLOC route. All values stay in the invoking test, not C. */
void
MainSim_OpLoc(struct MainHost* host)
{
    assert(host);
    {
        static int sim_oploc_init = 0;
        static long sim_oploc_frame = -1;
        static long sim_oploc_op;
        static long sim_oploc_x;
        static long sim_oploc_z;
        static long sim_oploc_id;
        if( !sim_oploc_init )
        {
            char const* spec = getenv("TORIRS_SIM_OPLOC");
            char* end = NULL;
            sim_oploc_init = 1;
            if( spec && *spec )
            {
                sim_oploc_frame = strtol(spec, &end, 0);
                if( end && *end == ',' )
                    sim_oploc_op = strtol(end + 1, &end, 0);
                if( end && *end == ',' )
                    sim_oploc_x = strtol(end + 1, &end, 0);
                if( end && *end == ',' )
                    sim_oploc_z = strtol(end + 1, &end, 0);
                if( end && *end == ',' )
                    sim_oploc_id = strtol(end + 1, &end, 0);
                else
                    sim_oploc_frame = -1;
            }
        }
        if( sim_oploc_frame >= 0 && host->harness.frame_count >= sim_oploc_frame )
        {
            /* TORIRS_REPORT and not TORIRS_LOG: @see the sim_varbit
             * receipt below for why a drive lever's only receipt may
             * not be compiled out of the build every capture uses. */
            TORIRS_REPORT(
                "sim_oploc: op=%ld tile=%ld,%ld loc=%ld\n",
                sim_oploc_op,
                sim_oploc_x,
                sim_oploc_z,
                sim_oploc_id);
            App_SimulateLocOp(
                &host->app,
                (int)sim_oploc_op,
                (int)sim_oploc_x,
                (int)sim_oploc_z,
                (int)sim_oploc_id);
            sim_oploc_frame = -1;
        }
    }
}

/* TORIRS_SIM_OPNPC="frame,op,npc": the npc counterpart of the above.
 * The npc is named by cache type, not by server slot — see
 * App_SimulateNpcOp for why that is the only stable handle a test has.
 * Same route as a world click: net_out_opnpc, then the server's
 * ordinary OPNPC trigger dispatch. */
void
MainSim_OpNpc(struct MainHost* host)
{
    assert(host);
    {
        static int sim_opnpc_init = 0;
        static long sim_opnpc_frame = -1;
        static long sim_opnpc_op;
        static long sim_opnpc_npc;
        if( !sim_opnpc_init )
        {
            char const* spec = getenv("TORIRS_SIM_OPNPC");
            char* end = NULL;
            sim_opnpc_init = 1;
            if( spec && *spec )
            {
                sim_opnpc_frame = strtol(spec, &end, 0);
                if( end && *end == ',' )
                    sim_opnpc_op = strtol(end + 1, &end, 0);
                if( end && *end == ',' )
                    sim_opnpc_npc = strtol(end + 1, &end, 0);
                else
                    sim_opnpc_frame = -1;
            }
        }
        if( sim_opnpc_frame >= 0 && host->harness.frame_count >= sim_opnpc_frame )
        {
            int slot = App_SimulateNpcOp(&host->app, (int)sim_opnpc_op, (int)sim_opnpc_npc);

            /* REPORT, not LOG: the harness reads this in the OPT build to
             * tell "the op was sent" from "no such npc was in the scene". */
            TORIRS_REPORT(
                "sim_opnpc: op=%ld npc=%ld slot=%d\n", sim_opnpc_op, sim_opnpc_npc, slot);
            /* Retry on the next frame while the npc has not arrived yet:
             * the caller picks a frame, the server picks the tick its spawn
             * lands on, and a one-shot would race that.
             *
             * TORIRS_SIM_OPNPC_EVERY=N re-issues the op every N frames
             * after it first lands — a target that walks away from the
             * player (a Nylocas Matomenos heading for the Maiden) is never
             * reached by a single click, and "the player chases it and
             * kills it" is the scenario a death-animation probe needs. */
            if( slot >= 0 )
            {
                static long every = -1;
                if( every < 0 )
                {
                    char const* e = getenv("TORIRS_SIM_OPNPC_EVERY");
                    every = (e && *e) ? strtol(e, NULL, 0) : 0;
                }
                sim_opnpc_frame = every > 0 ? host->harness.frame_count + every : -1;
            }
        }
    }
}

/* TORIRS_SIM_RUNSCRIPT="frame,script[,arg0[,arg1...]][;frame,...]":
 * run a clientscript by id at that main-loop frame, with up to four
 * int args.
 *
 * TORIRS_SIM_HOOK covers "click this component", which is the right
 * harness whenever the component exists and its binding is in the
 * tree. This covers the rest: a script reached through a dropdown or a
 * menu whose component is a chore to address, and a script with no
 * binder at all. Same shape as the RUNCLIENTSCRIPT packet path, which
 * is also "run this id with these ints, no component".
 *
 * `3967,12,<mode>` is [clientscript,settings_set_dropdown] on the
 * Display panel's layout row — the case-12 arm that calls 3998 and so
 * the whole Fixed/Classic/Modern remount, from the content's own entry
 * point rather than from 3998 forced by hand. It only reaches 3998 in a
 * cache baked from the tree (docs/archive/2026-08/gameframe_layout_resize.md §8.3);
 * pristine cache.osrs239 has the arm missing and nothing happens. */
void
MainSim_RunScript(struct MainHost* host)
{
    assert(host);
    {
        static char const* rs_cursor = NULL;
        static int rs_init = 0;
        static long rs_frame = -1;
        static long rs_script = 0;
        static int rs_argc = 0;
        static int rs_argv[4];
        if( !rs_init )
        {
            rs_init = 1;
            rs_cursor = getenv("TORIRS_SIM_RUNSCRIPT");
        }
        if( rs_frame < 0 && rs_cursor && *rs_cursor )
        {
            char* end = NULL;
            rs_frame = strtol(rs_cursor, &end, 0);
            rs_argc = 0;
            if( end && *end == ',' )
            {
                rs_script = strtol(end + 1, &end, 0);
                while( rs_argc < 4 && end && *end == ',' )
                    rs_argv[rs_argc++] = (int)strtol(end + 1, &end, 0);
                rs_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                rs_cursor = NULL;
                rs_frame = -1;
            }
        }
        /* TORIRS_SCREENSHOT=<name>: a picture of the frame from the
         * renderer that is ACTUALLY drawing it -- glReadPixels on the GL
         * lanes, GetRenderTargetData on D3D9, the canvas on soft3d.
         *
         * Distinct from TORIRS_EXIT_BMP, which re-renders through
         * App_Render into a plain buffer: that is the software rasteriser
         * no matter which renderer the run selected, so it cannot answer
         * any question about GPU state and quietly looks like it can.
         *
         * TORIRS_SCREENSHOT_FRAME picks when; the default is late enough
         * to be in the world rather than on the loading bar. */
        {
            static int shot_done = 0;
            /* Its own counter. frame_count only advances when
             * TORIRS_MAX_FRAMES is set -- the ++ sits behind that
             * short-circuit at the top of the loop -- so keying off it
             * made this silently never fire in a time-bounded run. */
            static long shot_frames = 0;
            char const* shot_name = torirs_env_screenshot();

            shot_frames++;
            if( !shot_done && shot_name && *shot_name )
            {
                char const* at = getenv("TORIRS_SCREENSHOT_FRAME");
                long shot_frame = at ? strtol(at, NULL, 0) : 400;
                if( shot_frames >= shot_frame )
                {
                    char path[512];
                    shot_done = 1;
                    if( App_RequestScreenshot(
                            &host->app,
                            getenv("TORIRS_SCREENSHOT_DIR"),
                            shot_name,
                            path,
                            (int)sizeof(path)) &&
                        path[0] )
                        TORIRS_REPORT("screenshot: queued %s\n", path);
                    else
                        TORIRS_REPORT("screenshot: refused\n");
                }
            }
        }
        /* TORIRS_CS2_HARNESS=<cases.json>: run the cross-client case list
         * once the client is far enough in to have a cache, a host and a
         * runner, then leave. TORIRS_CS2_HARNESS_FRAME picks how far in;
         * the default is late enough for login to have completed against
         * ToriRSServer, because a case that reads a varp needs the varps.
         * The run ends the way every other headless run here ends, with
         * TORIRS_MAX_FRAMES — the harness does not invent a second exit
         * path. */
        {
            static int harness_done = 0;
            char const* harness_cases = torirs_env_cs2_harness();
            if( !harness_done && harness_cases && *harness_cases )
            {
                char const* at = getenv("TORIRS_CS2_HARNESS_FRAME");
                long harness_frame = at ? strtol(at, NULL, 0) : 400;
                if( host->harness.frame_count >= harness_frame )
                {
                    char const* out = getenv("TORIRS_CS2_HARNESS_OUT");
                    harness_done = 1;
                    CS2Harness_Run(
                        &host->app.host,
                        MainSim_HarnessDrain,
                        &host->app,
                        harness_cases,
                        out && *out ? out : "/tmp/cs2_harness_c",
                        MainSim_HarnessShot,
                        &host->app);
                }
            }
        }

        if( rs_frame >= 0 && host->harness.frame_count >= rs_frame )
        {
            TORIRS_LOG("sim_runscript: script=%ld argc=%d\n", rs_script, rs_argc);
            RS_CS2_RunScript(
                &host->app.host,
                (int)rs_script,
                rs_argc > 0 ? rs_argv : NULL,
                rs_argc,
                0,
                NULL,
                0);
            rs_frame = -1;
        }
    }
}

/*
 * TORIRS_SIM_VARBIT="<frame>,<id>,<value>[;<frame>,<id>,<value>...]":
 * write a client varbit at a frame.
 *
 * The All Settings rows are varbits, and nothing in the cache writes
 * one -- the panel's own row does, through a path that needs a real
 * click on a real mounted panel. That makes every one of the seventy-four
 * Activities rows unverifiable from a headless run without either a
 * click script per row or this. See NXT_CLIENT_PLUGINS.md.
 *
 * Optimistic, i.e. exactly what the panel's write is: the value stands
 * until the server says otherwise, which offline it never does.
 */
void
MainSim_Varbit(struct MainHost* host)
{
    assert(host);
    {
        static char const* vb_cursor = NULL;
        static int vb_init = 0;
        static long vb_frame = -1;
        static long vb_id = 0;
        static long vb_value = 0;
        if( !vb_init )
        {
            vb_init = 1;
            vb_cursor = getenv("TORIRS_SIM_VARBIT");
        }
        if( vb_frame < 0 && vb_cursor && *vb_cursor )
        {
            char* end = NULL;
            vb_frame = strtol(vb_cursor, &end, 0);
            if( end && *end == ',' )
            {
                vb_id = strtol(end + 1, &end, 0);
                vb_value = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                vb_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                vb_cursor = NULL;
                vb_frame = -1;
            }
        }
        if( vb_frame >= 0 && host->harness.frame_count >= vb_frame )
        {
            VarPManager_SetVarbitOptimistic(&host->app.varps, (int)vb_id, (int)vb_value);
            RS_CS2Host_NotifyVarChanged(&host->app.host, -1);
            /*
             * Mirror it to the server too, exactly as a panel click would.
             *
             * Ten Activities rows are decided server-side, and this
             * variable is the only way to reach any row from a headless
             * run -- nothing in the cache writes these varbits. A simulated
             * write the server never heard about would leave every one of
             * those rows untestable, which is the state that made them look
             * unimplementable in the first place.
             */
            if( vb_id >= 0 )
                RS_CS2Host_QueueSettingsMirror(
                    &host->app.host, RS_CS2_SETTINGS_MIRROR_VARBIT, (int)vb_id, (int)vb_value);
            /*
             * TORIRS_REPORT, not TORIRS_LOG: this is the RECEIPT for a
             * lever, not narration.
             *
             * Every screenshot in tools/porcelain_gate/shots is taken
             * with an OPT=1 binary, which is -DNDEBUG, which compiles
             * TORIRS_LOG away -- so the one line that says whether the
             * write landed, and what the varbit read back as, was
             * absent from every capture log while `sim_cmd:` beside it
             * printed. A cannon capture whose threshold row was never
             * written therefore looked exactly like one whose write had
             * landed and done nothing, and the reads-back field is what
             * separates "the profile has no such varbit" from "the
             * value is too wide for its bits".
             *
             * It meets the channel's own test: it prints only because
             * someone set TORIRS_SIM_VARBIT.
             */
            TORIRS_REPORT(
                "sim_varbit: %ld = %ld (base varp %d, reads back %d)\n",
                vb_id,
                vb_value,
                VarPManager_VarbitBaseVar(&host->app.varps, (int)vb_id),
                VarPManager_GetVarbit(&host->app.varps, (int)vb_id));
            vb_frame = -1;
        }
    }
}

/* TORIRS_SIM_CMD="frame,text[;frame,text...]": send a `::` command at
 * the given main-loop frame.
 *
 * Content's debug procs are the only entry to an encounter that
 * no click can reach — the QBD arena is behind `[debugproc,rs2012qbd]`
 * — and a headless run has no chatbox to type into. The frame number
 * matters: the command is a server script call, so it has to land after
 * login, which SIM_CLICK_AT's own comment explains at length. */
void
MainSim_Cmd(struct MainHost* host)
{
    assert(host);
    {
        static char const* cmd_cursor = NULL;
        static int cmd_init = 0;
        if( !cmd_init )
        {
            cmd_init = 1;
            cmd_cursor = getenv("TORIRS_SIM_CMD");
        }
        while( cmd_cursor && *cmd_cursor )
        {
            char* end = NULL;
            long const at = strtol(cmd_cursor, &end, 0);
            char const* body;
            size_t len;

            if( !end || *end != ',' )
            {
                cmd_cursor = NULL;
                break;
            }
            if( host->harness.frame_count < at )
                break; /* not yet; re-checked next frame */

            body = end + 1;
            len = strcspn(body, ";");
            {
                char text[128];
                if( len >= sizeof(text) )
                    len = sizeof(text) - 1;
                memcpy(text, body, len);
                text[len] = '\0';
                App_SendCommand(&host->app, text);
                /* REPORT, not LOG: a harness that set TORIRS_SIM_CMD wants
                 * to see its commands go out, in the optimized build too. */
                TORIRS_REPORT("sim_cmd: frame %ld sent ::%s\n", (long)host->harness.frame_count, text);
            }
            cmd_cursor = body[len] == ';' ? body + len + 1 : NULL;
        }
    }
}

/*
 * TORIRS_SIM_SONG="frame,id": start a music track at that frame.
 *
 * A track is server-driven -- a content script's `midi_song` -- so
 * a lane whose scripts never reach that op plays nothing, and the
 * longest load chain in the client goes unexercised. That is a
 * measurement hole rather than a content one: the music loader's
 * cost is its round trips (runner telemetry, MusicLoad), and there
 * was no headless way to make it pay them. Same shape and same
 * reason as TORIRS_SIM_CMD above; the frame must land after login,
 * since the load needs the cache the session opened.
 */
void
MainSim_Song(struct MainHost* host)
{
    assert(host);
    {
        static int song_init = 0;
        static long song_frame = -1;
        static long song_id = -1;
        if( !song_init )
        {
            char const* spec = getenv("TORIRS_SIM_SONG");
            song_init = 1;
            if( spec && *spec )
            {
                char* end = NULL;
                song_frame = strtol(spec, &end, 0);
                if( end && *end == ',' )
                    song_id = strtol(end + 1, NULL, 0);
                else
                    song_frame = -1;
            }
        }
        if( song_id >= 0 && song_frame >= 0 && host->harness.frame_count >= song_frame &&
            RS_ClientPhase_Ready(&host->app.phase) )
        {
            TORIRS_REPORT("sim_song: play %ld\n", song_id);
            App_PlaySong(&host->app, (int)song_id, true, 0, 0);
            song_id = -1;
        }
    }
}

/* TORIRS_SIM_CLICK_NPC="frame,npc_type[,right]": click the first live
 * npc of that cache type (-1: any npc) where it is DRAWN, inside the
 * world viewport. The pointer moves to the
 * npc's projected body on the frame, presses three frames later and
 * releases the frame after, like TORIRS_SIM_CLICK_AT; the projection
 * is asked again every frame until the npc is in the scene and on
 * screen. Wandering npcs make a fixed coordinate a coin toss, and a
 * right-click with TORIRS_SIM_KEYHOLD's shift is the only headless
 * way to a plugin's rows on an npc's menu. */
void
MainSim_ClickNpc(struct MainHost* host)
{
    assert(host);
    {
        static int sim_npc_init = 0;
        static long npc_frame = -1, npc_type, npc_right, npc_step = -1;
        static int npc_x, npc_y, npc_followed_type = -1;
        if( !sim_npc_init )
        {
            char const* spec = getenv("TORIRS_SIM_CLICK_NPC");
            char* end = NULL;
            sim_npc_init = 1;
            if( spec && *spec )
            {
                npc_frame = strtol(spec, &end, 0);
                if( end && *end == ',' )
                {
                    npc_type = strtol(end + 1, &end, 0);
                    npc_right = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                }
                else
                    npc_frame = -1;
            }
        }
        if( npc_frame >= 0 && host->harness.frame_count >= npc_frame )
        {
            if( npc_step < 0 )
            {
                int found_type = -1;
                int slot =
                    App_NpcScreenPosition(&host->app, (int)npc_type, &npc_x, &npc_y, &found_type);
                if( slot >= 0 )
                {
                    npc_step = 0;
                    npc_followed_type = found_type;
                    CmdBus_PushMouseMove(&host->bus, npc_x, npc_y);
                    TORIRS_REPORT(
                        "sim_click_npc: frame=%ld type=%d slot=%d move %d,%d right=%ld\n",
                        host->harness.frame_count,
                        found_type,
                        slot,
                        npc_x,
                        npc_y,
                        npc_right);
                }
            }
            else
            {
                uint8_t btn = npc_right ? 3 : 1;
                npc_step++;
                /* Follow the body until the press: a wandering npc walks
                 * out from under a pointer parked three frames earlier,
                 * and the menu then belongs to the ground it stood on. */
                if( npc_step < 3 )
                {
                    int follow_type = -1;
                    int follow_x;
                    int follow_y;
                    if( App_NpcScreenPosition(
                            &host->app, (int)npc_type, &follow_x, &follow_y, &follow_type) >= 0 &&
                        (npc_type >= 0 || follow_type == npc_followed_type) )
                    {
                        npc_x = follow_x;
                        npc_y = follow_y;
                        CmdBus_PushMouseMove(&host->bus, npc_x, npc_y);
                    }
                }
                if( npc_step == 3 )
                    CmdBus_PushMouseButton(
                        &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, btn, npc_x, npc_y);
                else if( npc_step >= 4 )
                {
                    CmdBus_PushMouseButton(
                        &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, btn, npc_x, npc_y);
                    TORIRS_REPORT("sim_click_npc: released %d,%d\n", npc_x, npc_y);
                    npc_frame = -1;
                }
            }
        }
    }
}

void
MainSim_Renderer(struct MainHost* host)
{
    static int init = 0;
    static long at_frame = -1;
    static long value = -1;

    assert(host);
    if( !init )
    {
        char const* spec = getenv("TORIRS_SIM_RENDERER");
        init = 1;
        if( spec && *spec )
        {
            char* end = NULL;
            at_frame = strtol(spec, &end, 0);
            if( end && *end == ',' )
                value = strtol(end + 1, NULL, 0);
            else
                at_frame = -1;
        }
    }
    if( value >= 0 && at_frame >= 0 && host->harness.frame_count >= at_frame )
    {
        TORIRS_REPORT("sim_renderer: request %ld\n", value);
        host->app.host.renderer_picked = true;
        host->app.host.renderer_page_request = 0;
        RS_CS2Host_SetOption(&host->app.host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_RENDERER, (int)value);
        value = -1;
    }
}
