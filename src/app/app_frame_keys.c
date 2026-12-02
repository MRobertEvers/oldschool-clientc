/*
 * The frame's keyboard phase (app_run_once_body, app/app_frame.c): who gets
 * this frame's keys, and the dat1 chat line's typing.
 *
 * One translation unit of the App layer; see app/app_frame_phases.h.
 */

#include "app/app_internal.h"
#include "app/app_frame_phases.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The plugins' key transitions (PluginHost_Key); returns 1 when one consumed them. */
static int
app_plugin_keys(
    struct App* app,
    struct LibToriRS_Input* input)
{
    assert(app);
    assert(input);
    int plugin_ate_keys = 0;
    if( app->plugins )
    {
        for( int k = 0; k < TORIRSK_COUNT; k++ )
        {
            if( LibToriRS_Input_IsKeyDown(input, (enum LibToriRS_KeyCode)k) )
                plugin_ate_keys |= PluginHost_Key(app->plugins, k, 0, true);
            if( LibToriRS_Input_IsKeyUp(input, (enum LibToriRS_KeyCode)k) )
                plugin_ate_keys |= PluginHost_Key(app->plugins, k, 0, false);
        }
    }
    return plugin_ate_keys;
}

/* The frame's keys into a focused IF3 text field (RS_CS2_InputKey); returns 1
 * when the field took them. */
static int
app_input_field_keys(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    int input_ate_keys = 0;
    if( RS_CS2_InputFocusId(&app->host) >= 0 )
    {
        for( int e = 0; e < f->out.key_event_count; e++ )
        {
            input_ate_keys |= RS_CS2_InputKey(
                &app->host,
                &app->ui_host,
                f->out.key_events[e].key_typed,
                f->out.key_events[e].key_pressed);
        }
        if( input_ate_keys )
        {
            RS_CS2_PumpTransmits(&app->host);
            f->ran_cs2 = 1;
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    return input_ate_keys;
}

/*
 * The node a key target names, re-resolved at dispatch: -1 when it was freed,
 * reclaimed for another component, or hidden since the interact walk
 * collected it.
 */
static int32_t
app_key_target_node(
    struct App* app,
    struct UIKeyTarget const* target)
{
    int32_t const idx = target->node_index;

    assert(app);
    assert(target);
    if( idx < 0 || (uint32_t)idx >= app->tree->component_count ||
        app->tree->components[idx].freed ||
        app->tree->components[idx].incarnation != target->node_incarnation ||
        app->tree->components[idx].component_id != target->component_id ||
        UITree_NodeOrAncestorDisplayHidden(app->tree, idx) )
        return -1;
    return idx;
}

/* The onKey broadcast: every key event to every live onKey target. */
static void
app_key_broadcast_typed(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    for( int e = 0; e < f->out.key_event_count; e++ )
    {
        for( int t = 0; t < f->out.key_target_count; t++ )
        {
            struct UIKeyTarget const* target = &f->out.key_targets[t];
            int32_t idx;
            if( !(target->hooks & UI_KEY_HOOK_TYPED) )
                continue;
            idx = app_key_target_node(app, target);
            if( idx < 0 )
                continue;
            /* Re-check the hook too: the id may have been reclaimed and handed
             * to a different node since collection. */
            if( UITree_Hooks(&app->tree->components[idx])->on_key.script_id <= 0 )
                continue;
            RS_CS2_SetEventMouse(
                &app->host, f->out.key_mouse_x - target->abs_x, f->out.key_mouse_y - target->abs_y);
            RS_CS2_SetEventKey(
                &app->host, f->out.key_events[e].key_typed, f->out.key_events[e].key_pressed);
            if( torirs_env_key_debug() )
                TORIRS_LOG(
                    "key_dispatch: com=0x%08x script=%d typed=%d pressed=%d\n",
                    target->component_id,
                    UITree_Hooks(&app->tree->components[idx])->on_key.script_id,
                    f->out.key_events[e].key_typed,
                    f->out.key_events[e].key_pressed);
            RS_CS2_DispatchHook(
                &app->host,
                target->component_id,
                &UITree_Hooks(&app->tree->components[idx])->on_key);
            f->ran_cs2 = 1;
        }
    }
}

/* The key-down and key-up broadcasts: every code to every live target. */
static void
app_key_broadcast_codes(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    for( int pass = 0; pass < 2; pass++ )
    {
        int const down = pass == 0;
        int const code_count = down ? f->out.key_down_count : f->out.key_up_count;
        int const* codes = down ? f->out.key_down_codes : f->out.key_up_codes;
        int const want = down ? UI_KEY_HOOK_DOWN : UI_KEY_HOOK_UP;

        for( int e = 0; e < code_count; e++ )
        {
            for( int t = 0; t < f->out.key_target_count; t++ )
            {
                struct UIKeyTarget const* target = &f->out.key_targets[t];
                struct UITreeRuntimeScriptHook const* hook;
                int32_t idx;
                if( !(target->hooks & want) )
                    continue;
                idx = app_key_target_node(app, target);
                if( idx < 0 )
                    continue;
                hook = down ? &UITree_Hooks(&app->tree->components[idx])->on_key_down
                            : &UITree_Hooks(&app->tree->components[idx])->on_key_up;
                if( hook->script_id <= 0 )
                    continue;
                RS_CS2_SetEventMouse(
                    &app->host, f->out.key_mouse_x - target->abs_x, f->out.key_mouse_y - target->abs_y);
                RS_CS2_SetEventKey(&app->host, codes[e], 0);
                if( torirs_env_key_debug() )
                    TORIRS_LOG(
                        "key_%s_dispatch: com=0x%08x script=%d key=%d\n",
                        down ? "down" : "up",
                        target->component_id,
                        hook->script_id,
                        codes[e]);
                RS_CS2_DispatchHook(&app->host, target->component_id, hook);
                f->ran_cs2 = 1;
            }
        }
    }
}

/* A social prompt submitted: the local store op already ran in
 * RS_Chat_HandleKey; this tells the friend server. */
static void
app_chat_send_social(
    struct App* app,
    int social_type,
    char const* social_copy)
{
    assert(app);
    assert(social_copy);
    int64_t name37 = (int64_t)strtobase37(social_copy);
    switch( social_type )
    {
    case RS_CHAT_SOCIAL_ADD_FRIEND:
        APP_NET_SEND(
            app,
            net_out_friendlist_add(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                name37));
        break;
    case RS_CHAT_SOCIAL_DEL_FRIEND:
        APP_NET_SEND(
            app,
            net_out_friendlist_del(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                name37));
        break;
    case RS_CHAT_SOCIAL_ADD_IGNORE:
        APP_NET_SEND(
            app,
            net_out_ignorelist_add(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                name37));
        break;
    case RS_CHAT_SOCIAL_DEL_IGNORE:
        APP_NET_SEND(
            app,
            net_out_ignorelist_del(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                name37));
        break;
    default:
        break;
    }
}

/* A chat line submitted: the client's own `::` commands, a plugin's, a cheat
 * for the server, or a public message. */
static void
app_chat_submit_line(
    struct App* app,
    char const* input_copy)
{
    assert(app);
    assert(input_copy);
    /*
     * The reference keeps one cheat for itself: `::clientdrop`
     * severs the connection locally so the lost-connection
     * path can be exercised on demand (Client-TS
     * Client.ts:3312). Without it the only way to reach that
     * code is to genuinely lose a socket.
     */
    if( strcmp(input_copy, "::clientdrop") == 0 )
        app_net_lost(app, "::clientdrop");
    /* And one of ours, beside it: `::renderskip` (toggle),
     * `::renderskip on|off` -- render skip (app_render.c),
     * the live-session switch for what TORIRS_RENDER_SKIP=1
     * starts with. The screen stops updating while it is on;
     * the chatbox still takes the line that turns it off. */
    else if(
        strcmp(input_copy, "::renderskip") == 0 ||
        strcmp(input_copy, "::renderskip on") == 0 ||
        strcmp(input_copy, "::renderskip off") == 0 )
    {
        int const on = input_copy[12] == '\0' ? !App_RenderSkipEnabled(app)
                                              : strcmp(input_copy + 13, "on") == 0;
        App_RenderSkipSet(app, on);
        RS_CS2Host_ChatAdd(
            &app->host,
            RS_CHAT_TYPE_GAME,
            NULL,
            NULL,
            on ? "Render skip on: only screenshots and picks draw a frame "
                 "(software renderer)."
               : "Render skip off.");
    }
    else if( input_copy[0] == ':' && input_copy[1] == ':' &&
             app_plugin_command(app, input_copy + 2) )
    {
        /* A plugin's command (on_command): never sent. */
    }
    else if( input_copy[0] == ':' && input_copy[1] == ':' )
        APP_NET_SEND(
            app,
            net_out_client_cheat(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                input_copy + 2));
    else if(
        app->chat.message_count > 0 &&
        app->chat.messages[0].type == RS_CHAT_TYPE_PUBLIC )
    {
        APP_NET_SEND(
            app,
            net_out_message_public(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                app->chat.messages[0].text,
                0));

        /* Reference sets localPlayer.chatMessage on submit
         * (Client.ts:3405) so our own overhead line shows
         * immediately, before the server echoes it back through
         * PLAYER_INFO. colour/effect default to 0/0 (no chat
         * style selector ported yet). */
        {
            int local_idx = -1;
            if( app->world &&
                RS_EntitySync_FindPlayer(
                    &app->esync,
                    app->esync.local_pid >= 0 ? app->esync.local_pid : 2047,
                    &local_idx,
                    NULL) )
                World_PlayerSetChat(
                    app->world, local_idx, app->chat.messages[0].text, 0, 0);
        }
    }
}

/* The dat1 chat region's mouse: the scrollbar held, the wheel over it. */
static void
app_chat_line_mouse(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /* Chat scrollbar: held left button over the scrollbar column drives the
     * arrows / grip (reference doScrollbar, gated on no chat dialog open —
     * the dialog pack replaces the message column + scrollbar). */
    {
        int rx = 0;
        int ry = 0;
        int rh = UI_CHATVIEW_NATIVE_HEIGHT;
        int left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
        if( left_held && !f->out.minimenu_consumed_pointer && app->slots.chat_com_id == -1 &&
            app_chat_region(app, &rx, &ry, &rh, NULL) )
        {
            struct RS_ChatFilters filters = app_chat_filters(app);
            if( RS_Chat_ScrollbarHeld(
                    &app->chat,
                    &filters,
                    rh,
                    input->curr.mouse_x - rx,
                    input->curr.mouse_y - ry) )
                RedrawRequest_Raise(&app->redraw_request);
        }
        else
        {
            RS_Chat_ScrollbarRelease(&app->chat);
        }
    }

    /* Wheel over the chat region scrolls the message history. */
    if( input->curr.mouse_wheel_y != 0 )
    {
        int rx = 0;
        int ry = 0;
        int rh = UI_CHATVIEW_NATIVE_HEIGHT;
        if( app_chat_region(app, &rx, &ry, &rh, NULL) )
        {
            int32_t const chat_idx = app_chat_node_index(app);
            int bx = 0, by = 0, bw = 0, bh = 0;
            if( chat_idx >= 0 )
            {
                struct UITreeComponent const* node = &app->tree->components[chat_idx];
                UITree_LayoutGetBounds(&node->position, &bx, &by, &bw, &bh);
                if( input->curr.mouse_x >= bx && input->curr.mouse_x < bx + bw &&
                    input->curr.mouse_y >= by && input->curr.mouse_y < by + bh )
                {
                    struct RS_ChatFilters filters = app_chat_filters(app);
                    RS_Chat_Scroll(&app->chat, &filters, rh, input->curr.mouse_wheel_y);
                    RedrawRequest_Raise(&app->redraw_request);
                }
            }
        }
    }
}

/* The dat1 chat line: its typing, its submits, and its mouse. */
static void
app_chat_line(
    struct App* app,
    struct AppFrame* f,
    int chat_keys_suppressed,
    int chrome_ate_keys)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    if( !f->title_captures_keys && app_chat_node_index(app) >= 0 &&
        !SideApps_AnyHoldsKeyboard(app->side_apps) )
    {
        int chat_captures =
            UIChatLine_InputActive(&app->chat_line) || app->chat.social_input_open ||
            app->chat.dialog_input_open;

        /* Straight from the input queue: f->out.key_events only fills when some
         * component carries an onKey hook, but chat typing must work without
         * any (the dat1 packs have none). A public-chat message submitted this
         * frame (input line empties, a new PUBLIC message from us appears at
         * the front) is forwarded to the server. */
        for( int e = 0; e < input->key_event_count; e++ )
        {
            /* Escape asks the server to close whatever modal is up — the same
             * CLOSE_MODAL the gameframe X's clientscript (29, if_close)
             * raises, so what actually closes stays the server's decision and
             * an idle Escape is a no-op there. Releasing the chat focus was
             * app_chat_focus_tick's, before the keys were routed. */
            if( input->key_events[e].key_typed == TORIRS_OSRSKEY_ESCAPE )
            {
                app->host.close_modal_requested = true;
                RedrawRequest_Raise(&app->redraw_request);
                continue;
            }
            /* A suppressed frame is one whose keys were focus commands (the
             * Enter that took focus, the Escape that dropped it); the line must
             * not type them as well. Nor may it type what a chrome field is
             * already taking. */
            if( chat_keys_suppressed || chrome_ate_keys || !chat_captures )
                continue;

            int had_input = app->chat.input[0] != '\0';
            /* Snapshot the input state a Return might submit, since HandleKey
             * clears it: a public line, a "::" cheat, a social prompt, or the
             * count/amount dialog. */
            char input_copy[sizeof(app->chat.input)];
            char social_copy[sizeof(app->chat.social_input)];
            char dialog_copy[sizeof(app->chat.dialog_input)];
            int was_social = app->chat.social_input_open;
            int social_type = app->chat.social_input_type;
            int was_dialog = app->chat.dialog_input_open;
            snprintf(input_copy, sizeof(input_copy), "%s", app->chat.input);
            snprintf(social_copy, sizeof(social_copy), "%s", app->chat.social_input);
            snprintf(dialog_copy, sizeof(dialog_copy), "%s", app->chat.dialog_input);

            if( RS_Chat_HandleKey(
                    &app->chat,
                    &app->social,
                    input->key_events[e].key_typed,
                    input->key_events[e].key_pressed) )
            {
                RedrawRequest_Raise(&app->redraw_request);

                /* Count/amount dialog submitted (was open, now closed). */
                if( was_dialog && !app->chat.dialog_input_open && dialog_copy[0] )
                    APP_NET_SEND(
                        app,
                        net_out_resume_countdialog(
                            app->net->rev,
                            app->net->random_out,
                            _nsbuf,
                            sizeof(_nsbuf),
                            (int)atol(dialog_copy)));
                /* Social prompt submitted: the local store op already ran in
                 * HandleKey; also notify the friend server. */
                else if( was_social && !app->chat.social_input_open && social_copy[0] )
                    app_chat_send_social(app, social_type, social_copy);
                /* Public chat line submitted (had text, now cleared). "::" is
                 * a client-cheat command (reference), not a public message. */
                else if( had_input && app->chat.input[0] == '\0' && input_copy[0] )
                    app_chat_submit_line(app, input_copy);
            }
        }

        app_chat_line_mouse(app, f);
    }
}

/*
 * Route the frame's keys: chat focus, the plugins and the chrome, a focused
 * text field, the onKey / key-down / key-up broadcasts, the title screen, and
 * the dat1 chat line's typing, submits and scrolling.
 */
void
app_frame_route_keys(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /* Chat input focus, before the keys are handed out: which onKey hooks may
     * see this frame's keys is a focus question, and the frame's own clicks and
     * Enter are part of the answer. */
    f->chat_submit_pending = 0;
    int const chat_keys_suppressed =
        app_chat_focus_tick(app, input, f->out.minimenu_consumed_pointer, &f->chat_submit_pending);

    /*
     * Plugins see the keyboard before the interface scripts do.
     *
     * Reported as transitions of the key_down/key_up arrays rather than from
     * the key-event stream, because those arrays are indexed by
     * LibToriRS_KeyCode -- the same space api->key_held answers in. The event
     * stream carries OSRS key codes instead, and handing a plugin two
     * different numbering schemes for "which key" is how a handler ends up
     * gating on the wrong one.
     *
     * CONSUME suppresses this frame's onKey broadcast, which is the whole of
     * what a key means to the interface layer. It deliberately does not reach
     * the chat focus decision above: that has already run, and a plugin
     * silently eating a keystroke the chat box was waiting for is a worse
     * failure than not being able to intercept it.
     */
    /*
     * A chrome field under the caret takes the keyboard from the game.
     *
     * The plugin window's text fields are the MODEL's -- the host routes keys
     * into them (app_chrome_route_keys) long before this point -- and nothing
     * downstream knew it. So typing a colour into a plugin's field also ran
     * every armed onKey script and typed the same characters into the chat
     * line, and an Enter meant to commit the field sent whatever was in the
     * chat box. Folded in beside the plugin-consume flag because it means the
     * same thing to everything below: these keys are already spoken for.
     */
    int const chrome_ate_keys = app_chrome_holds_keyboard(app);

    int const plugin_ate_keys = app_plugin_keys(app, f->input);

    /*
     * A focused IF3 text-entry field eats the keyboard.
     *
     * Before the broadcast and instead of it, which is the point: the cache's
     * onKey handlers are the chatbox's typed line and the gameframe's F-key tab
     * switches, and a panel search box that let them run would type a player's
     * name into the chat box and change sidebar tabs on every `f`. The
     * cache-authored search boxes take the keyboard by calling
     * `~chatdefault_stopinput`; a type-12 field has no such call because in the
     * reference the caret itself is the claim. This is that claim.
     *
     * Every key is consumed while a focused field is available, including ones the field
     * does nothing with -- see RS_CS2_InputKey.
     */
    int input_ate_keys = 0;
    if( !plugin_ate_keys && !chrome_ate_keys )
        input_ate_keys = app_input_field_keys(app, f);

    /* Keyboard broadcast: every event this frame times every visible onKey
     * handler, with nothing filtered out on the way -- which is the reference
     * client's dispatch exactly. Every registered hook gets every key and each
     * script decides for itself: the chatbox's takes the printable ones into
     * the typed line, the gameframe's takes the F-keys and switches tabs, and
     * a panel with a search box takes the keyboard by disarming the chatbox's
     * hook rather than by anything the client does. There is no client-side
     * chat focus at a cache revision to route them by, except the web's
     * closed chat line, which app_chat_lock_keys has already folded into the
     * queue. Unlike the intent loop above
     * this re-resolves each component id immediately before dispatching it
     * rather than snapshotting hooks up front -- a broadcast runs many scripts
     * in one frame, and an earlier one can CC_CREATE (realloc components[]) or
     * CC_DELETEALL (reclaim the slot), so a target collected during the scan may
     * be gone by its turn. Same reasoning as the on_timer loop. */
    if( !plugin_ate_keys && !chrome_ate_keys && !input_ate_keys )
        app_key_broadcast_typed(app, f);

    /* Key-down and key-up broadcasts, the same shape as the onKey loop above
     * (re-resolve the id, re-check the hook) over the frame's pressed and
     * released key codes. These are what the inventory registers to rebuild
     * itself while shift is held: script6007 arms both, script6008 filters to
     * key 81 (shift) and re-runs the slot builder with shift down or up, and
     * script6012 then promotes the shift-click op to op 1. Only the code is
     * reported — the reference passes no character here, so `event_key` is set
     * and the char left at 0. */
    app_key_broadcast_codes(app, f);

    /* Chat input: typed characters/backspace/return feed whichever chat
     * input line is open (reference handleInputKey — typing goes to the chat
     * line even while op-key bindings also fire). Only when a chat region
     * exists (dat1 gameframe), and not while the loc editor is open -- it
     * already forced every chat-focus flag off this frame, and W/A/S/D/R/
     * Space/Backspace are its keys while it's up, not chat's.
     *
     * Focus itself is not decided here: app_chat_focus_tick above owns it for
     * every revision, because a cache chatbox has a focus state too and only
     * its *typing* is a clientscript's. What is left below is the typing. */
    /*
     * The title screen takes every key, ahead of all the in-game routing.
     *
     * Ahead of it AND to the exclusion of it: the game's key passes are not
     * merely irrelevant on a login form, they are wrong. The chat branch below
     * would decline on its own (a title tree has no chat node), but the camera
     * keys and the hotkey passes further down would happily act on a keystroke
     * meant for a password.
     */
    f->title_captures_keys = RS_ClientPhase_OnTitle(&app->phase);
    if( f->title_captures_keys )
    {
        for( int e = 0; e < input->key_event_count; e++ )
        {
            if( RS_Title_HandleKey(
                    &app->title, input->key_events[e].key_typed, input->key_events[e].key_pressed) )
                app_title_state_changed(app);
        }
    }

    app_chat_line(app, f, chat_keys_suppressed, chrome_ate_keys);
}
