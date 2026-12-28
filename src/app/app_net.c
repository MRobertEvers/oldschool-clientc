/*
 * The network session: link loss and reconnect, packet pumping, the outbound
 * packet helpers, and logout.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "app/app_internal.h"
#include "boot_telemetry.h"
#include "game/rs_server_state.h"
#include "net/isaac.h"
#include "net/rev/gameproto_revisions.h"
#include "net/torirs_control.h"

/* Private to this unit, declared up front so definition order is free. */
static bool
app_net_drop_requested(
    struct App const* app,
    uint64_t now_ms);
static void
app_net_tear_down_session(
    struct App* app,
    char const* why);

/*
 * The client-side cheats, in one place.
 *
 * `lootkill <source> <obj> [qty]` seeds the loot store as a kill would; it is
 * answered here because no server knows the client's loot store. Every path a
 * cheat can arrive by -- typed into the chat line, the login cheat list, or
 * the headless TORIRS_SIM_CMD sender -- asks this first, so a headless run and
 * a typed command reach the same code. True when the text was consumed.
 */
bool
app_client_cheat(
    struct App* app,
    char const* body)
{
    assert(app);
    assert(body);
    if( strncmp(body, "lootkill ", 9) == 0 )
    {
        char lk_source[64] = { 0 };
        int lk_obj = 0;
        int lk_qty = 1;
        if( sscanf(body + 9, "%63s %d %d", lk_source, &lk_obj, &lk_qty) >= 2 )
        {
            if( lk_qty <= 0 )
                lk_qty = 1;
            App_LootNotifyKill(app, lk_source, lk_obj, lk_qty);
        }
        return true;
    }
    return false;
}

bool
App_SendCommand(
    struct App* app,
    char const* text)
{
    assert(app);
    assert(text);
    if( !*text )
        return false;
    /* Reports whether it went out. The caller cannot know when login finishes
     * — the world renders before the connection reaches GAME — so a harness
     * that fires once at a chosen frame silently sends nothing. Returning the
     * verdict lets it retry until the send lands. */
    if( !app->net || app->net->state != TORIRS_NET_GAME )
        return false;
    /* The plugins hear it first, as they would a typed "::" line. */
    if( app_plugin_command(app, text) )
        return true;
    if( app_client_cheat(app, text) )
        return true;
    APP_NET_SEND(
        app,
        net_out_client_cheat(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), text));
    return true;
}

/* A game stream that can carry a client control frame: our login (the
 * ToriRS subVersion, sent on every opcode_smart2 revision -- login_osrs.c)
 * on a real connection, not the replay transport's recording. */
bool
App_ControlOnline(struct App const* app)
{
    struct ToriRS_Network const* net;

    assert(app);
    net = app->net;
    return net && net->state == TORIRS_NET_GAME && net->rev && net->rev->opcode_smart2 &&
           !net->rev->opcode_plaintext && net->random_out && !ToriRS_Network_IsReplay(net);
}

void
App_SendControl(
    struct App* app,
    int type,
    uint8_t const* payload,
    int len)
{
    uint8_t frame[1 + TORIRS_CONTROL_HEADER_BYTES + TORIRS_CONTROL_CLIENT_PAYLOAD_MAX];
    int n;

    assert(app);
    assert(App_ControlOnline(app));
    assert(len >= 0);
    assert(len <= TORIRS_CONTROL_CLIENT_PAYLOAD_MAX);
    assert(len == 0 || payload);
    n = torirs_control_client_frame((uint8_t)isaac_next(app->net->random_out), type, payload, len,
                                    frame);
    ToriRS_Network_SendRaw(app->net, frame, n);
}

/*
 * Boot / session-reset value for the two Attack options.
 *
 * Era-dependent, and the two answers are opposites. A settings-era client boots
 * both at Hidden and only leaves that state when varp clientcode 18/22 arrives
 * (rs_attack_option.h), so zeroing them there would left-click-attack against a
 * server that never sends the setting. A 2004-era client has no such setting to
 * send: Client-TS emits the Attack row unconditionally, so Hidden there hides
 * every Attack row on every NPC and player for the whole session.
 *
 * Called after the feature table is resolved, never from the memset above it.
 */
void
app_attack_options_reset(struct App* app)
{
    assert(app);
    assert(ToriRS_Features_Resolved(&app->features));
    if( app->features.attack_option_model == TORIRS_ATTACK_OPTION_MODEL_SETTINGS )
    {
        RS_PlayerOps_SetAttackOptions(
            &app->player_ops, RS_ATTACK_OPTION_DEFAULT, RS_ATTACK_OPTION_DEFAULT);
    }
    else
    {
        RS_PlayerOps_SetAttackOptions(
            &app->player_ops, RS_ATTACK_OPTION_DEPENDS, RS_ATTACK_OPTION_DEPENDS);
    }
}

/* --- connection loss and re-establishment -------------------------------
 *
 * The reference shape, from Client-TS `lostCon` (Client.ts:2734) and the deob's
 * gameState 40: forget the world, say so over the viewport, and ask for the
 * session back. An exhausted retry budget leaves that message up rather than
 * dropping the player on the title screen, which is the one place this path
 * departs from the reference -- the message names something the player can act
 * on, and the title screen would replace it with a form that says nothing.
 *
 * A logout is the other half of the same reference pair and is NOT this: it is
 * deliberate, it does return to the login screen, and it disarms everything
 * below rather than arming it. @see App_Logout.
 */

void
App_NetSessionReset(struct App* app)
{
    assert(app);
    /* A background rebuild was for this session's scene, and its held packets
     * go with the session. Before the entity clear, so nothing below runs
     * against a scene that is about to be committed under it. Every way a
     * session ends -- logout, a lost link, a reconnect -- comes through here. */
    App_WorldJobCancel(app, "session reset");
    RS_EntitySync_Clear(&app->esync, app->world);
    /* The next session's first REBUILD is the server's whole world arriving
     * again, and its MAP_BUILD_COMPLETE is what releases the login burst: it
     * must run even when it names the zone the client is already standing in
     * (task_gameproto_exec.c). A reconnect and a logout-then-login both end
     * here. */
    RS_RebuildRegion_Force(&app->rebuild_region);
    /* A replay seek's chase tile belongs to the session it was stated in. */
    ReplayChase_ClearCoord(&app->replay_chase);
    /* The reference's game-state reset puts both Attack options back to their
     * boot value rather than recomputing them from the varp table it is about
     * to clear (rs_attack_option.h): a re-established session onto an account
     * whose setting is the default 0 would otherwise keep the previous
     * session's choice until its own VARP arrived. */
    app_attack_options_reset(app);
    /* The reference drops the friends chat, both clans and the Grand Exchange
     * offers when the next login response arrives; doing it as the session
     * ends is the same state before that session's first packet, and cannot
     * race the login burst that refills them. */
    RS_CS2Host_ResetSocialForLogin(&app->host);
    /* The reference's logout reset (Statics.method11277 -> class61.method1386)
     * puts every interaction mode back, and the server's per-session choices
     * (ZBUF) end with the session. */
    App_InteractionModesReset(app);
    RenderMode_ForgetServerZbuf(&app->render_mode);
    /* The script debugger's rows were the last server's offer; the next one
     * (or the same one, reconnected) restates it with a DEBUG_STATE. */
    App_ScriptDebugReset(app);
    /* MINIMAP_TOGGLE is the session's: both of the reference's session resets
     * (fresh login Statics.method9200, reconnect method2968) zero it
     * (class46.field335 = 0). Kept, a player who minimised the map, logged out
     * and back in had no map under a server that had already restored it. */
    (void)MinimapView_SetToggleState(&app->minimap, 0);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * Zero the client's varp table before a FRESH login.
 *
 * The reference does it on every login it accepts (Statics.method9200 ->
 * method3487: Arrays.fill on both varp arrays), and the server relies on it:
 * a login sends only the account's non-zero varps (world_send_varps_full).
 * Kept, the last session's values stood for every varp the new one holds at
 * 0 -- a desktop "Minimise Minimap" (varbit 12986 in varp 1021, scope temp)
 * folded the minimap container again after a relog while the server mounted
 * the unminimised orbs. A reconnect is not this: the server re-attaches with
 * VARP_RESET of its own.
 */
static void
app_net_forget_session_varps(struct App* app)
{
    assert(app);
    VarPManager_ResetAll(&app->varps);
}

int
App_NetEnabled(struct App const* app)
{
    assert(app);
    return app->net && ToriRS_Network_Enabled(app->net);
}

void
App_InteractionModesReset(struct App* app)
{
    assert(app);
    RS_InteractionMode_Reset(&app->interaction_mode);
}

void
App_Logout(struct App* app)
{
    assert(app);

    /* The request and its wait are over; and a LOGOUT_TRANSFER behind which
     * the session logged out (a recording's appended LOGOUT) moves nowhere. */
    SessionEnd_Reset(&app->session_end);
    /* What the deob's logout reset clears (Statics.method5943's neighbours:
     * field1275, field3246, field1008, the group store). */
    CamScript_Logout(&app->cam_script);
    /* No pending continuation belongs to the screen we are going back to. */
    (void)RS_Pending_Cancel(app->pending, RS_PendingScope_All());
    App_PendingTrace(app, "at logout");
    /* Except what the scene bridge reserved, which outlives the session. */
    App_IfAssetsAfterLogout(app);
    /* Nor does a RUNCLIENTSCRIPT held for the tick the session never
     * finished: it would run against the title screen (U8). */
    RS_ClientScriptQueue_Reset(&app->pending_clientscripts);
    RS_WorldMapSurface_HeatmapOff(&app->worldmap);
    /* The objunlock bitset is a CS2 revision's packet (RS_CS2HostTables). */
    if( app->host.tables )
        app->host.tables->objunlock_present = false;
    RS_GroupStore_Free(&app->host.groups);
    App_SetSkybox(app, -1);
    /*
     * The DISCONNECT is QUEUED, not performed: it goes into the same outbound
     * ring the logout button's IF_BUTTON is already sitting in, and the
     * transport drains that ring in order -- bytes appended and flushed, then
     * the socket closed. Closing here instead would take the request with it.
     */
    if( app->net )
        ToriRS_Network_Logout(app->net);
    App_NetSessionReset(app);
    app_net_forget_session_varps(app);
    /* Reference `stopMidi(false)` plus the effect queue: nothing the world was
     * playing belongs to the screen we are going back to. */
    RS_Audio_StopAll(&app->audio, &app->sound.out);

    /*
     * Disarm the reconnect watch.
     *
     * Every detector in app_net_link_watch is armed off net_last_recv_ms -- a
     * session that was heard from and then went quiet. Leaving it set would
     * make the socket this function just closed read as a connection that was
     * lost, and the client would spend its way back to the title screen
     * redialling the world the player just left.
     */
    NetLinkWatch_Reset(&app->net_link);

    /*
     * And forget the session a reloaded page would have come back into.
     *
     * Before the title-screen branch below, not inside it: the socket is gone
     * either way, and a profile with nowhere to send the player is not a
     * profile whose next boot should log back in. @see app_session_resume.c.
     */
    app_session_resume_forget();

    if( !App_HasTitleScreen(app) )
    {
        /* Undeclared means absent (App_HasTitleScreen): this profile boots
         * straight into the gameframe and has nowhere to send the player. The
         * session has still ended -- the socket is gone and the world is
         * cleared -- so say so rather than pretending the click did nothing. */
        TORIRS_LOG("logout: no [layout:title] in this profile; staying on the gameframe\n");
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* Credentials cleared with the screen, the reference's own behaviour
     * (Client-TS logout clears loginUser/loginPass): a password left in a
     * buffer after the player has left is a password nobody asked us to keep.
     * Same reset RS_TITLE_ACTION_CANCEL performs. */
    RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_USERNAME, NULL);
    RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_PASSWORD, NULL);
    RS_Title_SetMessages(&app->title, NULL, NULL, NULL);
    /* Home, not the front menu: on an account-server world that is the
     * Play Now cards, with the account just left among them. */
    RS_Title_SetScreen(&app->title, app->title.home);
    /* The one automatic submit has already been spent on the session that just
     * ended; re-arming it here would dial straight back into the world the
     * player asked to leave. @see RS_TitleSession_Abandon. */
    RS_TitleSession_Abandon(&app->title_session);
    TORIRS_LOG("logout: session ended; back to the title screen\n");
    App_OpenTitleScreen(app);
    /*
     * And nothing is drawn until that tree is ready.
     *
     * The bake this just started clears the gameframe and puts the session
     * back into BOOTING, which is the loading screen -- a full, motionless bar
     * on a cleared canvas, because a post-boot bake is quiet and leaves the
     * bar at 100. Between a world that was on screen and a login form that is
     * about to be, that is a flicker and nothing else: neither screen was
     * waiting on anything the player can see. So the frames the bake takes
     * show the last one that was committed, and the next thing drawn is the
     * login screen. @see RS_ClientPhase_LogoutHold.
     *
     * After App_OpenTitleScreen, not before: app_open_tree clears this at the
     * head of every bake, so that the flag can never outlive the one it was
     * set for.
     */
    RS_ClientPhase_LogoutHold(&app->phase);
}

/*
 * The logout the player asked for: send it, then WAIT.
 *
 * The click does not end the session. The reference arms `logoutTimer = 250`
 * and keeps playing until the server answers (Statics.java:49303 and :53205, the CS2
 * logout op and CS1 clientCode 205, set client.field865), and everything
 * about the answer is the server's: LOGOUT_WITHREASON (what `p_logout` sends,
 * and Jagex's server after `if_button logout:logout`), a bare LOGOUT, or the
 * connection going away inside the window. Ending it here instead is what put the title
 * screen up while the server was still deciding whether the player was allowed
 * to leave, which is the one moment the two can disagree: ten seconds of
 * combat logout delay looked, from the client, exactly like a logout.
 *
 * The window running out ends nothing. This used to end the session locally
 * when the 250 cycles ran out, so a logout the server REFUSED (the 16-tick
 * combat rule) still put the title screen up about eight ticks later, with
 * the player's fight going on under it (CONTENT_BUGS ENG-29; waves seam pass
 * 5, build/quest_gate/sf_logout_before2: refused at server tick 12, title at
 * 20, hits still landing at 16 and 20). Then it stopped counting at all, and a
 * logout sent into a dead socket waited for good: the iPhone of 2026-12-09
 * pressed Logout fifteen times on a connection iOS had killed. The rev-239
 * client (src_osrs239_rl1_12_33) counts its logoutTimer (client.field865)
 * down one per in-game cycle (client.java:8873, method2036), sets it to 250 on
 * every click, and reads it once, on a lost connection (Statics.method6722:
 * above 0 -> back to the title, else connection lost and redial). That is
 * this: SessionEnd_Cycle every in-game cycle, and app_net_tear_down_session
 * asking SessionEnd_LogoutPending.
 *
 * Run once per logic tick. True when the screen changed.
 */
bool
app_logout_tick(struct App* app)
{
    enum SessionEndAction action;

    assert(app);

    /*
     * Nobody to wait for: an offline profile with no socket, or a session that
     * has already ended under the player. The request IS the ending, and
     * waiting five seconds to say so would be five seconds of a client that
     * looks like it ignored the button.
     *
     * A second click while the window is open opens it again from 250: its
     * IF_BUTTON goes out beside the first one's, and the server answers
     * whichever it likes -- a click after the combat delay has run out is the
     * one it says yes to.
     */
    /* The window closes by a cycle while in the game, before a click this
     * tick opens it again: 250 cycles from the click, as the reference's. */
    if( app->net && app->net->state == TORIRS_NET_GAME )
        SessionEnd_Cycle(&app->session_end);
    action = SessionEnd_Step(&app->session_end, app->net && app->net->state == TORIRS_NET_GAME);
    if( action == SESSION_END_LOGOUT )
    {
        App_Logout(app);
        return true;
    }
    if( action != SESSION_END_WAIT_ARMED )
        return false;

    /*
     * The IF_BUTTON is already in the outbound ring, which is the whole reason
     * the request is drained a tick late. Nothing more goes out; the answer
     * comes back.
     *
     * Both lanes put it there before the script that asks for the logout even
     * runs -- CS1 in the caller of the clientCode handler, CS2 in the numbered
     * op send (app_minimenu.c), which arms from the cache's own clickmask when
     * the server has declared no events for the component. `logout.if` gives
     * 182:8 clickmask=2, so op1 is armed and `[if_button,logout:logout]` is
     * what the server answers with.
     */
    TORIRS_LOG("logout: requested; waiting for the server\n");
    return false;
}

/*
 * TORIRS_NET_DROP_MS=<ms>: sever the connection this long after the first
 * packet of the session. The headless equivalent of the reference's
 * `::clientdrop` -- a harness has no chat box to type into, and the path it
 * exercises is otherwise reached only by genuinely losing a socket.
 *
 * Fires once. Read once, because this sits inside the per-frame watch.
 */
static bool
app_net_drop_requested(
    struct App const* app,
    uint64_t now_ms)
{
    static long drop_ms = -2;

    assert(app);
    if( drop_ms == -2 )
    {
        char const* value = getenv("TORIRS_NET_DROP_MS");
        drop_ms = value && *value ? strtol(value, NULL, 0) : -1;
    }
    if( drop_ms <= 0 || !app->net_link.first_recv_ms )
        return false;
    if( now_ms - app->net_link.first_recv_ms < (uint64_t)drop_ms )
        return false;
    drop_ms = -1;
    return true;
}

/*
 * What a lost session costs, once the watch has decided it is lost.
 *
 * Separate from the decision so that `::clientdrop` -- which severs the
 * connection from the chat handler, between frames -- pays the same price by
 * the same route.
 */
static void
app_net_tear_down_session(
    struct App* app,
    char const* why)
{
    assert(app);
    assert(app->net);

    /*
     * A session that goes away inside the logout window is the logout, not a
     * connection that was lost: the server answered by closing, or the
     * network took the socket the request went into. The reference draws the
     * same line (Statics.method6722): logoutTimer above 0, log out, do not
     * redial.
     * Redialling here would put the player back into the world they asked to
     * leave, and would do it automatically.
     *
     * The armed wait is not the whole of "asked to leave": a server that
     * answers PROMPTLY answers inside the same tick the click was sent in,
     * before `app_logout_tick` has drained the request into a wait at all.
     * That is the good case -- `[if_button,logout:logout]` running `p_logout`
     * -- and reading it as a lost link put "Connection lost" and a redial in
     * front of a logout that had already succeeded. The undrained request
     * counts too.
     */
    if( SessionEnd_LogoutPending(&app->session_end) )
    {
        TORIRS_LOG("logout: server closed the session (%s)\n", why);
        App_Logout(app);
        return;
    }

    TORIRS_LOG("net: connection lost (%s) — attempting to reestablish\n", why);
    /* The next REBUILD must run even if it names the zone the client is
     * already standing in: it is the server's whole world state arriving
     * again, and its acknowledgement is what releases the rest of the burst. */
    RS_RebuildRegion_Force(&app->rebuild_region);
    /* Pushes NET_OUT_DISCONNECT, so the peer sees the FIN before the
     * re-established session asks for the character back. */
    ToriRS_Network_Logout(app->net);
    App_PendingTrace(app, "at a lost link");
    App_NetSessionReset(app);
    App_PendingTrace(app, "after the lost link's reset");
}

/*
 * Out of attempts: back to the login screen, saying why.
 *
 * The reference retries once and falls back to the login screen. Staying on
 * the dead world with "please reload" left a phone that came back from the
 * background with no way on but reloading the page, and the server, having let
 * go of the session after its reclaim window, refuses every reconnect: on a
 * Play Now world there is no password to fall back on either. A profile with
 * no title screen has nowhere to go, and keeps the overlay.
 */
static void
app_net_give_up(struct App* app)
{
    assert(app);
    if( !App_HasTitleScreen(app) )
    {
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    App_Logout(app);
    RS_Title_SetMessages(&app->title, "Connection lost.", "Please log in again.", NULL);
}

/* Sever the session on demand, from outside the per-frame watch. */
void
app_net_lost(
    struct App* app,
    char const* why)
{
    assert(app);
    if( !app->net || !NetLinkWatch_Drop(&app->net_link) )
        return;
    app_net_tear_down_session(app, why);
}

/*
 * Watch a live session, and drive the re-establishment of a dead one.
 *
 * The policy is NetLinkWatch's. This is the half that has a socket: what the
 * transport can be seen to be doing, and what each answer costs.
 *
 * Called once per App_RunOnce with the wall clock, ahead of the logic ticks:
 * a frame that decides the backlog is stale must not first spend five ticks
 * draining it.
 */
void
app_net_link_watch(
    struct App* app,
    uint64_t now_ms)
{
    struct NetLinkSighting seen;
    char const* why = NULL;
    int hop_world;

    assert(app);
    if( !App_NetEnabled(app) )
        return;

    /*
     * A LOGOUT_TRANSFER: the server closed this session to move it (deob
     * gameState 45). The client closes its side, and the watch dials again
     * as for any lost link -- but as a FRESH login with the account's
     * credentials, which is what state 45 sends, not the GAMERECONNECT of a
     * lost connection (ToriRS_Network_Hop). The world's host is not dialled:
     * this client's transports name their server at boot.
     */
    if( SessionEnd_TakeHop(&app->session_end, &hop_world) )
    {
        if( NetLinkWatch_Drop(&app->net_link) )
        {
            TORIRS_LOG(
                "net: LOGOUT_TRANSFER: the session moves to world %d; logging in there\n",
                hop_world);
            ToriRS_Network_Hop(app->net);
            RS_RebuildRegion_Force(&app->rebuild_region);
            ToriRS_Network_Logout(app->net);
            App_NetSessionReset(app);
            app_net_forget_session_varps(app);
            return;
        }
    }

    /*
     * The server has spoken if a whole packet is waiting to be popped. The
     * silence bound is about the server: a client too busy to pop -- booting
     * the gameframe after IF_OPENTOP, a REBUILD holding the packet queue on
     * its reads -- is reading a backlog, not hearing nothing. The reference
     * resets its count on every packet read off the socket (deob client.java,
     * field709.field1553 > 750), which is this, not the later pop.
     */
    if( app->net_link.last_recv_ms && !NetLinkWatch_Lost(&app->net_link) &&
        ToriRS_Network_HasPacket(app->net) && now_ms > app->net_link.last_recv_ms )
        NetLinkWatch_NotePacket(&app->net_link, now_ms);

    memset(&seen, 0, sizeof(seen));
    seen.now_ms = now_ms;
    seen.asleep_total_ms = GameClock_AsleepTotalMs(app->game_clock);
    seen.in_game = app->net->state == TORIRS_NET_GAME;
    seen.logging_in = app->net->state == TORIRS_NET_LOGIN;
    seen.socket_closed = (app->net->conn_status == TORIRS_NET_STATUS_DISCONNECTED ||
                          app->net->conn_status == TORIRS_NET_STATUS_FAILED) &&
                         app->net->state == TORIRS_NET_DISCONNECTED;
    seen.peer_remote = app->net->peer_remote != 0;
    seen.drop_requested = app_net_drop_requested(app, now_ms);

    switch( NetLinkWatch_Step(&app->net_link, &seen, &why) )
    {
    case NET_LINK_LOST:
        app_net_tear_down_session(app, why);
        break;
    case NET_LINK_WOKE:
        /* The question the watch asks of a session back from sleep: anything
         * sent now meets either the server or a socket that is gone. The
         * keepalive is the packet that carries no meaning of its own. */
        TORIRS_LOG(
            "net: back after %llu ms away; asking the server (%d ms to answer)\n",
            (unsigned long long)app->net_link.woke_after_ms,
            NET_LINK_WAKE_ANSWER_MS);
        NetKeepalive_Reset(&app->net_upkeep.keepalive);
        break;
    case NET_LINK_REESTABLISHED:
        TORIRS_LOG(
            "net: session re-established after %d attempt(s)\n", app->net_link.reconnect_attempts);
        /* A new seed: the page's token named the session this one replaced. */
        app_session_resume_remember_net(app->net);
        RedrawRequest_Raise(&app->redraw_request);
        break;
    case NET_LINK_RECONNECT:
        TORIRS_LOG("net: reconnect attempt %d\n", app->net_link.reconnect_attempts);
        if( !ToriRS_Network_Reconnect(app->net) )
        {
            NetLinkWatch_NoteReconnectRefused(&app->net_link);
            TORIRS_LOG("net: the reconnect could not be dialled; giving up\n");
            app_net_give_up(app);
        }
        break;
    case NET_LINK_GAVE_UP:
        TORIRS_LOG(
            "net: giving up after %d reconnect attempts\n", app->net_link.reconnect_attempts);
        app_net_give_up(app);
        break;
    case NET_LINK_IDLE:
        break;
    }
}

/* Drain the main queue (App_DrainMain), then pop the next packet.  Wire
 * order is preserved because a packet and all of the mount/CS2 work it
 * awaits or posts behind itself finish before its successor is popped.  The
 * drain runs whatever is on the main queue, scripts that input or a timer
 * posted included; WHEN to pop (the boot hold, the tick fence, the world-job
 * hold, the pace) is decided here and only here.  Ready cooperative yields
 * are not spread over visual frames; only real external IO can pause the
 * transaction, and that pause is covered by the main queue's had_work latch.
 *
 * Called from two places, and the second is a frame-rate matter. Every 20ms
 * logic tick runs it as the tick's packet phase. But when the pipeline parks
 * mid-tick on an asynchronous read — on web every post-READY cache read is
 * one — its response lands between animation frames, long before the next
 * logic tick. Waiting for that tick meant each parked read held the visual
 * latch (the packet runner's had_work / an open server tick) for a full 20ms, and a
 * hitsplat whose sprite+sound chain was three reads deep froze the world for
 * three ticks every server cycle. App_RunOnce therefore also resumes a parked
 * pipeline once per frame; with nothing parked and nothing queued the call
 * settles an idle runner and pops nothing, so the extra call is free. */
int
app_pump_net_packets(struct App* app)
{
    int redraw = 0;

    /* What the login response said this account is; CS2 STAFFMODLEVEL. */
    app->host.staff_mod_level = app->net ? app->net->staff_mod_level : 0;
    app->host.member = app->net ? app->net->member : 0;

    int drained = 0;
    int fence_queued = 0;
    int last_exec_packet_type = -1;

    for( ;; )
    {
        enum TaskRunnerStat stat;

        /* A root remount (IF_OPENTOP) tears the tree down and rebuilds it
         * on app->frame_runner. Every packet behind it targets components that
         * do not exist yet, so hold the whole pipeline rather than feed it
         * a tree mid-rebuild. App_RunOnce's own boot check cannot cover
         * this: it runs at the top of the frame, and the rebuild starts
         * here, below it — including on a later catch-up tick in the same
         * App_RunOnce. */
        if( RS_ClientPhase_Booting(&app->phase) )
        {
            TaskRunner_SetHadWork(&app->packet_runner, 1);
            break;
        }

        {
            /* TORIRS_PKT_SLOW_MS=<n>: name the packet whose handler blew a
             * frame. The pipeline is serial, so this drain is the packet
             * queued by the previous iteration (and what it posted behind
             * itself) and nothing else. */
            static int slow_ms = -1;
            uint64_t t0;
            extern uint64_t PlatformWindow_TicksUs(void);

            if( slow_ms < 0 )
            {
                char const* v = getenv("TORIRS_PKT_SLOW_MS");
                slow_ms = (v && v[0]) ? atoi(v) : 0;
            }
            t0 = slow_ms > 0 ? PlatformWindow_TicksUs() : 0;
            /* The main queue's one drain (App_DrainMain): every task already
             * on it runs, in order -- the packet this loop posted last, the
             * scripts and follow-ups behind it, and any script input or a
             * timer posted before this pump -- and while the head is parked
             * on the parallel queue's loads (Task_NpcMultiLoad waiting for an
             * npc's body parts, Task_WorldLoad for a region's map squares)
             * the drain steps that queue until they land. It sets the main
             * queue's latch (had_work) when it leaves work, and clears it.
             *
             * A background rebuild's commit settles whole here, like any
             * packet's work. (App_WorldLoadFinish's loc re-place is not part
             * of it: each re-placed loc is a continuation,
             * app/app_tasks_locs.c.) */
            stat = App_DrainMain(app);
            if( slow_ms > 0 && last_exec_packet_type >= 0 )
            {
                uint64_t dt = PlatformWindow_TicksUs() - t0;
                if( dt >= (uint64_t)slow_ms * 1000u )
                    TORIRS_REPORT(
                        "pkt_slow: type=%d %.2f ms cycle=%llu\n",
                        last_exec_packet_type,
                        dt / 1000.0,
                        (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
            }
        }

        if( stat != TASK_RUNNER_IDLE )
        {
            if( getenv("TORIRS_FRAME_LATCH") )
            {
                struct ToriRS_Task* head = app->packet_runner.queue->head;
                /* The head's own read, when it has one: which table and
                 * which archive the pipeline is waiting on. That is the
                 * difference between "a packet parked" and knowing which
                 * loader to take off the FIFO next. */
                TORIRS_LOG(
                    "frame_latch: exec parked stat=%d head=%s parked=%d reads_out=%d "
                    "read=%d/%d/%d cycle=%d\n",
                    (int)stat,
                    head ? head->name : "(none)",
                    head ? head->parked : -1,
                    TaskRunner_ReadsOutstanding(&app->packet_runner),
                    head ? (int)head->io.kind : -1,
                    head && head->io.kind == TORIRS_IOK_CACHE ? head->io.u.cache.table_id : -1,
                    head && head->io.kind == TORIRS_IOK_CACHE ? head->io.u.cache.archive_id : -1,
                    (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
            }
            /* The drain has latched it (had_work). */
            break;
        }

        /* Do not cross a server-tick fence before that tick's newly
         * dispatched client scripts have settled against its final state. */
        if( fence_queued )
        {
            /* The tick is applied whole: the one point a digest of it is
             * comparable between runs (TORIRS_WORLD_DIGEST_EVERY, and the
             * rebuild-window rig's TORIRS_REBUILD_RIG_DIGEST/_TRACE). */
            app_world_digest_tick(app);
            app_rebuild_rig_tick(app);
            app_rebuild_rig_fence(app);
            break;
        }

        /*
         * A background rebuild (app_world_job.c) holds nothing: the packets
         * behind its REBUILD are popped and executed while its new scene is
         * gathered and built, onto the scene that is drawn through the
         * translating scene frame (app/app_scene_frame.c). Its commit runs
         * between two frames as the world stream says (app_world_stream.c); of
         * a frame-locked run, and of a client with no room for two worlds, HERE,
         * before this turn's pop, so everything after it applies to the new
         * scene as it comes.
         */
        if( App_WorldJobPending(app) && App_WorldJobPoll(app) )
        {
            redraw = 1;
            continue;
        }
        /* A window at its bound (App_WorldWindowFull) keeps nothing more: the
         * packets wait in the link until the job commits, between two frames. The
         * main queue is empty: its latch is not set, and the frames go on. The
         * packets behind the first REBUILD are the gameframe's too: they hold the
         * frame by a reason of their own (App_WorldFirstWaits), and the last
         * picture stands. A tick they stand in the middle of holds it as well. */
        if( App_WorldJobPending(app) && App_WorldWindowFull(app) )
        {
            /* The server is heard while its packets wait: the job has no
             * deadline (app_world_job.c NO DEADLINE), and a wait longer than
             * the link's silence bound (NET_LINK_TIMEOUT_MS) must not read as
             * a server gone quiet. */
            if( app->net && ToriRS_Network_HasPacket(app->net) )
                NetLinkWatch_NotePacket(&app->net_link, FrameClockSerial_LastFrameMs(&app->frame_clock.serial));
            assert(!TaskRunner_HadWork(&app->packet_runner));
            app->rebuild_window.pump_waits++;
            break;
        }

        {
            struct RevPacket packet;

            if( !app->net || !ToriRS_Network_PopPacket(app->net, &packet) )
            {
                /* The varp retypes this run of packets wanted. */
                App_EntityNpcRetypeFlush(app);
                drained = 1;
                break;
            }

            NetLinkWatch_NotePacket(
                &app->net_link, FrameClockSerial_LastFrameMs(&app->frame_clock.serial));
            if( App_WorldJobPending(app) )
                app->rebuild_window.packets++;

            /* Once a revision has demonstrated explicit tick fences,
             * retain only packets that participate in an atomic UI/CS2
             * transaction. World feedback is valid between those ticks.
             * SERVER_TICK_END clears this after its exec task has run. */
            /* LATCH and the plain-varp flag are the packet's row in the one
             * table of packet kinds (net/rev/revpacket.c); SERVER_TICK_END's
             * row latches nothing. */
            if( RS_ServerTick_FenceSeen(&app->server_tick) &&
                gameproto_packet_latches(packet.packet_type) )
            {
                if( RS_ServerTick_NotePacket(
                        &app->server_tick,
                        gameproto_packet_latches_varp_only(packet.packet_type),
                        FrameClockSerial_LogicCycle(&app->frame_clock.serial)) &&
                    getenv("TORIRS_FRAME_LATCH") )
                    TORIRS_LOG(
                        "frame_latch: tick opened by packet %d at cycle %d\n",
                        (int)packet.packet_type,
                        (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
            }
            if( packet.packet_type == PKT_NAME_SERVER_TICK_END )
                fence_queued = 1;
            /* TORIRS_REBUILD_TIMING: the state of the frame latch as a REBUILD
             * is popped, and the packets of its tick that came before it --
             * what decides whether it can be a background job
             * (App_WorldJobWanted). */
            if( WorldBuilder_TimingOn() )
            {
                static int tick_types[24];
                static int tick_count;

                if( packet.packet_type == PKT_NAME_REBUILD_NORMAL ||
                    packet.packet_type == PKT_NAME_REBUILD_REGION )
                {
                    char list[24 * 5] = { 0 };
                    int at = 0;

                    for( int i = 0; i < tick_count && i < 24; i++ )
                        at += snprintf(
                            list + at,
                            sizeof(list) - (size_t)at,
                            "%s%d",
                            i ? "," : "",
                            tick_types[i]);
                    TORI_TELEM_LINE(REBUILD_TIMING, 
                        "rebuild_pop: type=%d tick_open=%d nonvar=%d held_scripts=%d fence_seen=%d "
                        "world_active=%d cycle=%llu before=[%s]%s\n",
                        (int)packet.packet_type,
                        (int)RS_ServerTick_IsOpen(&app->server_tick),
                        (int)RS_ServerTick_OpenNonVar(&app->server_tick),
                        RS_ClientScriptQueue_Count(&app->pending_clientscripts),
                        (int)RS_ServerTick_FenceSeen(&app->server_tick),
                        WorldLoadState_Active(&app->world_load),
                        (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
                        list,
                        tick_count > 24 ? "..." : "");
                }
                if( packet.packet_type == PKT_NAME_SERVER_TICK_END )
                    tick_count = 0;
                else
                {
                    if( tick_count < 24 )
                        tick_types[tick_count] = (int)packet.packet_type;
                    tick_count++;
                }
            }
            LongFrame_Count(LONG_FRAME_PACKETS, 1);
            last_exec_packet_type = packet.packet_type;
            /* The first packet of the session, for the boot report: the
             * gap between login_ok and this is the server's, not ours. */
            if( NetOnce_TakeFirstPacket(&app->net_upkeep.once) )
                ToriRS_BootTelemetry_Markf("net:first_packet:%d", (int)packet.packet_type);
            /*
             * A held RUNCLIENTSCRIPT goes ahead of an interface mount change.
             *
             * The hold to SERVER_TICK_END is for packets that change what a
             * script READS (the price checker's UPDATE_INV_PARTIAL); it must
             * not carry a script past a packet that changes what is MOUNTED.
             * The reference runs the script inline, in wire order, so one the
             * server sent before an IF_CLOSESUB ran against the open
             * interface. Held past the close here, it found the group gone and
             * auto-loaded it back, and the closed interface stayed in the tree
             * (Scrambled!'s last jigsaw piece, b72). Released onto THIS
             * pipeline, ahead of the packet's own exec task: the pipeline is
             * serial, so the scripts settle before the mount task the packet
             * enqueues behind itself -- the CS2 runner would only reach them
             * after the close had already landed.
             *
             * Likewise ahead of a component property write (IF_SETTEXT, ...):
             * a script that writes the same component keeps its wire order.
             * Held past them, Jagex's `quest_journal_reset` ran after the
             * journal rows it precedes and blanked every subquest page of
             * Recipe for Disaster (RSProx index 4400 [2130]). And ahead of a
             * packet that runs component hooks (TRIGGER_ONDIALOGABORT). Which
             * packets those are is the FLUSH column of the packet kinds.
             */
            if( gameproto_packet_flushes_held_scripts(packet.packet_type) &&
                RS_ClientScriptQueue_Count(&app->pending_clientscripts) > 0 )
                App_FlushPendingClientScripts(app);
            /* Npc retypes the var writes before this packet wanted, applied
             * before it runs (app/app_varp_transforms.c). */
            App_EntityNpcRetypeBeforePacket(app, packet.packet_type);
            app_rebuild_rig_packet(app, (int)packet.packet_type);
            TaskRunner_Post(&app->packet_runner, CreateTask_GameProtoExec(app, &packet));
            redraw = 1;
        }
    }
    /*
     * The fence for revisions that send none, plus a bounded backstop.
     *
     * A dry pipeline is NOT a tick boundary on a revision that has one: a
     * tick's packets arrive over several reads, so the queue runs dry mid-
     * tick and flushing there is the early dispatch this whole mechanism
     * exists to prevent. Once a SERVER_TICK_END has been seen, only that
     * fence dispatches — except after APP_CLIENTSCRIPT_FENCE_MAX_CYCLES,
     * so a tick cut short by a disconnect cannot strand a script forever.
     */
    if( drained && RS_ClientScriptQueue_Count(&app->pending_clientscripts) &&
        (!RS_ServerTick_FenceSeen(&app->server_tick) ||
         RS_ClientScriptQueue_FenceOverdue(
             &app->pending_clientscripts,
             (uint32_t)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
             APP_CLIENTSCRIPT_FENCE_MAX_CYCLES)) )
    {
        /* Onto the packet pipeline, in wire order, as the fence does
         * (rs_gameproto_exec.c, PKT_NAME_SERVER_TICK_END). */
        App_FlushPendingClientScripts(app);
        /* Same recovery fence for a connection whose tick was cut short:
         * once we intentionally fall back to the held scripts, allow the
         * resulting fully-settled state to publish too. */
        RS_ServerTick_Close(&app->server_tick);
        redraw = 1;
    }
    else if(
        drained && RS_ServerTick_Overdue(
                       &app->server_tick,
                       FrameClockSerial_LogicCycle(&app->frame_clock.serial),
                       APP_CLIENTSCRIPT_FENCE_MAX_CYCLES) )
    {
        /* A fence can be lost without a RUNCLIENTSCRIPT in the tick.  The
         * same bounded disconnect recovery must release the visual latch
         * or the last committed frame would be retained forever. */
        RS_ServerTick_Close(&app->server_tick);
        redraw = 1;
    }

    return redraw;
}

void
App_SendIdkDesign(
    struct App* app,
    int gender,
    int const kits[RS_IDK_DESIGN_PARTS],
    int const colours[RS_IDK_DESIGN_COLOURS])
{
    assert(app && kits && colours);
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "idk_savedesign: gender=%d kits=[%d,%d,%d,%d,%d,%d,%d] colours=[%d,%d,%d,%d,%d]\n",
            gender,
            kits[0],
            kits[1],
            kits[2],
            kits[3],
            kits[4],
            kits[5],
            kits[6],
            colours[0],
            colours[1],
            colours[2],
            colours[3],
            colours[4]);
    APP_NET_SEND(
        app,
        net_out_idk_savedesign(
            app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), gender, kits, colours));
}

/*
 * The packet model's records are this App's modules. Bound per packet, so a
 * value that is read rather than pointed at (the revision's number) is the
 * one in force when the packet applies.
 */
void
App_ServerStateBind(
    struct App* app,
    struct RS_ServerState* out)
{
    assert(app);
    assert(out);
    *out = (struct RS_ServerState){
        .varps = &app->varps,
        .stats = &app->stats,
        .invs = &app->invs,
        .if_texts = &app->if_texts,
        .if_hides = &app->if_hides,
        .if_colours = &app->if_colours,
        .if_events = &app->if_events,
        .chat = &app->chat,
        .chat_clock = &app->host.client_clock,
        .social = &app->social,
        .chat_filter_mode = app->slots.chat_filter_mode,
        .session_info = &app->session_info,
        .session_end = &app->session_end,
        .server_tick = &app->server_tick,
        .player_ops = &app->player_ops,
        .hint_arrow = &app->hint_arrow,
        .npc_update_origin = &app->npc_update_origin,
        .interaction_mode = &app->interaction_mode,
        .rev_number = app->net && app->net->rev ? app->net->rev->number : -1,
        .inv_component_mirror = app->revconfig_profile.features.inv_component_mirror > 0,
        .staff_mod_level = app->net ? app->net->staff_mod_level : 0,
        .worldviews = &app->worldviews,
        .world = app->world,
        .esync = &app->esync,
        .provider = app->provider,
        .events = APP_DRIVE_EVENT_SINK(app),
    };
}

void
App_IfTextShow(
    struct App* app,
    int com_id,
    char const* text)
{
    assert(app);
    {
        bool applied = UITree_ApplyText(app->tree, com_id, text);
        if( torirs_env_net_debug() )
            TORIRS_LOG(
                "if_settext: com=%d text='%s' applied=%d\n",
                com_id,
                text ? text : "",
                (int)applied);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

void
App_IfTextSet(
    struct App* app,
    int com_id,
    char const* text)
{
    assert(app);
    UIIfTextStore_Set(&app->if_texts, com_id, text);
    App_IfTextShow(app, com_id, text);
}

void
App_IfColourShow(
    struct App* app,
    int com_id,
    int colour)
{
    assert(app);
    {
        bool applied = UITree_ApplyColour(app->tree, com_id, colour);
        if( torirs_env_net_debug() )
            TORIRS_LOG(
                "if_setcolour: com=%d colour=%06x applied=%d\n", com_id, colour, (int)applied);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

void
App_IfColourSet(
    struct App* app,
    int com_id,
    int colour)
{
    assert(app);
    UIIfIntStore_Set(&app->if_colours, com_id, colour);
    App_IfColourShow(app, com_id, colour);
}

void
App_IfHideShow(
    struct App* app,
    int com_id,
    int hide)
{
    assert(app);
    {
        int32_t const idx = app->tree ? UITree_FindByComponentId(app->tree, com_id) : -1;
        int const was_hidden = idx >= 0 && UITree_CompHide(app->tree, idx);
        bool applied = UITree_ApplyHide(app->tree, com_id, hide);
        if( torirs_env_net_debug() )
            TORIRS_REPORT("if_sethide: com=%d hide=%d applied=%d\n", com_id, hide, (int)applied);
        /* U4: an unhide resumes the transmit hooks that deferred while the
         * component was hidden -- the same flag a script's if_sethide unhide
         * raises (rs_cs2_host.c exec_widget_set_hide). Without it a hook that
         * missed an inventory or var change while hidden waited for some
         * unrelated unhide. */
        if( was_hidden && !hide )
            app->host.widgets_loaded_dirty = 1;
    }
    RedrawRequest_Raise(&app->redraw_request);
}

void
App_IfHideSet(
    struct App* app,
    int com_id,
    int hide)
{
    assert(app);
    UIIfIntStore_Set(&app->if_hides, com_id, hide ? 1 : 0);
    App_IfHideShow(app, com_id, hide);
}

/* RS_CS2Host.if_written: a script's write is the newer value of the field the
 * server's packet set, so it replaces the stored one the next generation bump
 * would otherwise re-apply over it. Components the server never set are left
 * out of the stores. */
void
app_cs2_if_written(
    void* user,
    enum RS_CS2IfWrite what,
    int com_id,
    int value,
    char const* text)
{
    struct App* app = (struct App*)user;

    assert(app);
    if( what == RS_CS2_IF_WRITE_HIDE )
        (void)UIIfIntStore_Update(&app->if_hides, com_id, value);
    else if( what == RS_CS2_IF_WRITE_TEXT )
        (void)UIIfTextStore_Update(&app->if_texts, com_id, text);
    else
    {
        assert(what == RS_CS2_IF_WRITE_COLOUR);
        (void)UIIfIntStore_Update(&app->if_colours, com_id, value);
    }
}

void
app_send_if_button(
    void* user,
    int com_id)
{
    struct App* app = (struct App*)user;
    int target;
    int sub;

    /* A dynamic child is addressed as (container, sub) on the wire — its own
     * runtime id is a client allocation the server has never heard of. EVENT_CLICK
     * on chatmenu rows (and any other IF_SETEVENTS-armed list) must use that
     * pair, which is IF_BUTTON1 with the sub-id, not plain IF_BUTTON. */
    UIIfEventTable_ButtonTarget(app->tree, com_id, &target, &sub);
    if( torirs_env_net_debug() )
        TORIRS_LOG("if_button: com=%d target=%d sub=%d\n", com_id, target, sub);
    if( sub >= 0 )
    {
        APP_NET_SEND(
            app,
            net_out_if_button_op(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), 1, target, sub));
        return;
    }
    APP_NET_SEND(
        app,
        net_out_if_button(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), com_id));
}

void
app_send_resume_pausebutton(
    void* user,
    int com_id)
{
    struct App* app = (struct App*)user;
    int target;
    int sub;

    /* Rev 239 action 30 and CC_RESUME_PAUSEBUTTON both write the static parent
     * uid plus the dynamic child's sub-id. The child runtime uid exists only
     * in this client, so resolve it at the wire boundary. */
    UIIfEventTable_ButtonTarget(app->tree, com_id, &target, &sub);
    if( torirs_env_net_debug() )
        TORIRS_LOG("resume_pausebutton: com=%d target=%d sub=%d\n", com_id, target, sub);
    APP_NET_SEND(
        app,
        net_out_resume_pausebutton(
            app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), target, sub));
}

void
app_send_close_modal(void* user)
{
    struct App* app = (struct App*)user;
    APP_NET_SEND(
        app, net_out_close_modal(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf)));
}

/* Leaving the free camera (deob Statics.method6646). */
void
App_SendExitFreecam(struct App* app)
{
    assert(app);
    if( !app->net )
        return;
    APP_NET_SEND(
        app, net_out_exit_freecam(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf)));
}

/* SEND_PING's answer (deob class243.field3049's handler). */
void
App_SendPingReply(
    struct App* app,
    int value1,
    int value2)
{
    APP_NET_SEND(
        app,
        net_out_send_ping_reply(
            app->net->rev,
            app->net->random_out,
            _nsbuf,
            sizeof(_nsbuf),
            value1,
            value2,
            FrameClockFps_Fps(&app->frame_clock.fps)));
}

/* Server ack after a REBUILD_NORMAL-driven world load finishes. */
void
App_SendMapBuildComplete(struct App* app)
{
    APP_NET_SEND(
        app,
        net_out_map_build_complete(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf)));
}
