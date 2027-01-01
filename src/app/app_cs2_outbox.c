/*
 * The outbox (game/cs2_outbox.h) carried out: each thing the client scripts
 * asked of the server, the mixer or the window, in the order they asked.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "game/cs2_outbox.h"
#include "net/torirs_control.h"
#include "telemetry/telemetry.h"

/* ---- the packets of names, texts and numbers ----------------------------- */

static void
app_out_send(
    struct App* app,
    struct RS_CS2SocialSend const* send)
{
    int64_t const name37 = (int64_t)strtobase37(send->name);

    if( !app->net )
        return;
    switch( send->kind )
    {
    case RS_CS2_SOCIAL_SEND_FRIEND_ADD:
        APP_NET_SEND(
            app,
            net_out_friendlist_add(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), name37));
        break;
    case RS_CS2_SOCIAL_SEND_FRIEND_DEL:
        APP_NET_SEND(
            app,
            net_out_friendlist_del(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), name37));
        break;
    case RS_CS2_SOCIAL_SEND_IGNORE_ADD:
        APP_NET_SEND(
            app,
            net_out_ignorelist_add(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), name37));
        break;
    case RS_CS2_SOCIAL_SEND_IGNORE_DEL:
        APP_NET_SEND(
            app,
            net_out_ignorelist_del(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), name37));
        break;
    case RS_CS2_SOCIAL_SEND_CHAT_SETMODE:
        APP_NET_SEND(
            app,
            net_out_chat_setmode(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->modes[0],
                send->modes[1],
                send->modes[2]));
        break;
    case RS_CS2_SOCIAL_SEND_MESSAGE_PRIVATE:
        APP_NET_SEND(
            app,
            net_out_message_private(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                name37,
                send->text));
        /*
         * Local echo of the sent line, the reference's own behaviour
         * (Client.ts socialInputType 3): the "To Bob: ..." row appears
         * on send, not on a server round trip — the server never
         * echoes a private message back to its sender. The name as the
         * friends list or the line has it: "_Bob" is not "Bob", and the
         * line's own "Report" names whoever stands on it.
         */
        RS_CS2Host_ChatAdd(&app->host, RS_CHAT_TYPE_PRIVATE_TO, send->name, send->name, send->text);
        RedrawRequest_Raise(&app->redraw_request);
        break;
    /*
     * chat_sendpublic from the chatbox's own submit path (script 73 ->
     * ~script5517 at rev 230).
     *
     * No local echo, unlike the private send above: a public line comes
     * back in the sender's own PLAYER_INFO extended info, and
     * task_exec_entity_info's RSPROT_OP_CHAT arm is what adds
     * the chatbox row and the overhead bubble for it. Echoing here as
     * well would print every line the player says twice.
     */
    case RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC:
        APP_NET_SEND(
            app,
            net_out_chat_line(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->text,
                send->chat_type));
        break;
    case RS_CS2_SOCIAL_SEND_CHEAT:
        /* The chatbox's own "::" line: the plugins hear it first
         * (on_command), and a consumed one goes nowhere. */
        if( app_plugin_command(app, send->text) )
            break;
        if( strncmp(send->text, "lootkill ", 9) == 0 )
        {
            char lk_source[64] = { 0 };
            int lk_obj = 0;
            int lk_qty = 1;
            if( sscanf(send->text + 9, "%63s %d %d", lk_source, &lk_obj, &lk_qty) >= 2 )
            {
                if( lk_qty <= 0 )
                    lk_qty = 1;
                App_LootNotifyKill(app, lk_source, lk_obj, lk_qty);
            }
            break;
        }
        APP_NET_SEND(
            app,
            net_out_client_cheat(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), send->text));
        break;
    /* resume_countdialog(text) from a CS2 script — the bank PIN
     * keypad's fourth digit. Same packet the chatbox's own "Enter
     * amount" prompt sends below, and the same atol: the opcode pops
     * a string, the wire carries an int. */
    case RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG:
        APP_NET_SEND(
            app,
            net_out_resume_countdialog(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                (int)atol(send->text)));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_NAMEDIALOG:
        APP_NET_SEND(
            app,
            net_out_resume_namedialog(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), send->text));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_STRINGDIALOG:
        APP_NET_SEND(
            app,
            net_out_resume_stringdialog(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), send->text));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG_LONG:
        APP_NET_SEND(
            app,
            net_out_resume_countdialog_long(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->long_value));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_OBJDIALOG:
        APP_NET_SEND(
            app,
            net_out_resume_objdialog(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0]));
        break;
    case RS_CS2_SOCIAL_SEND_OPPLAYER:
        APP_NET_SEND(
            app,
            net_out_opplayer(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0],
                send->values[1]));
        break;
    case RS_CS2_SOCIAL_SEND_BUG_REPORT:
        APP_NET_SEND(
            app,
            net_out_bug_report(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->text,
                send->text2,
                send->values[0]));
        break;
    case RS_CS2_SOCIAL_SEND_ABUSE_REPORT:
        APP_NET_SEND(
            app,
            net_out_send_snapshot(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->name,
                send->values[0],
                send->values[1]));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_JOIN:
        APP_NET_SEND(
            app,
            net_out_friendchat_join_leave(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), send->name));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_LEAVE:
        /* The same packet with no name is the leave. */
        APP_NET_SEND(
            app,
            net_out_friendchat_join_leave(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), NULL));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_KICK:
        APP_NET_SEND(
            app,
            net_out_friendchat_kick(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), send->name));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_SETRANK:
        APP_NET_SEND(
            app,
            net_out_friendchat_setrank(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->name,
                send->values[2]));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_KICKUSER:
        APP_NET_SEND(
            app,
            net_out_clanchannel_kickuser(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0],
                send->values[1],
                send->name));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_ADDBANNED:
        APP_NET_SEND(
            app,
            net_out_affinedclansettings_addbanned_fromchannel(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0],
                send->values[1],
                send->name));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_SETMUTED:
        APP_NET_SEND(
            app,
            net_out_affinedclansettings_setmuted_fromchannel(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0],
                send->values[1],
                send->values[2],
                send->name));
        break;
    case RS_CS2_SOCIAL_SEND_CLANCHANNEL_FULL_REQUEST:
        APP_NET_SEND(
            app,
            net_out_clanchannel_full_request(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0]));
        break;
    case RS_CS2_SOCIAL_SEND_CLANSETTINGS_FULL_REQUEST:
        APP_NET_SEND(
            app,
            net_out_clansettings_full_request(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                send->values[0]));
        break;
    default:
        break;
    }
}

/* ---- the widgets' packets ------------------------------------------------ */

void
app_if_button_send(
    struct App* app,
    int op,
    int target,
    int sub,
    int obj_id)
{
    assert(app);
    if( obj_id >= 0 ) /* obj 0 is an item; UITREE_NO_OBJ is none */
        APP_NET_SEND(
            app,
            net_out_if_button_obj_op(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                op,
                target,
                sub,
                obj_id));
    else
        APP_NET_SEND(
            app,
            net_out_if_button_op(
                app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), op, target, sub));
}

struct Task_IfButtonSend
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    int op;
    int target;
    int sub;
    int obj_id;
};

static enum ToriRS_TaskStep
Task_IfButtonSend_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_IfButtonSend* self = (struct Task_IfButtonSend*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    app_if_button_send(self->app, self->op, self->target, self->sub, self->obj_id);
    PT_END(&self->pt);
}

static void
Task_IfButtonSend_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Ui(), base);
}

static struct ToriRS_TaskVTable Task_IfButtonSend_VTable = {
    .step = Task_IfButtonSend_Step,
    .free = Task_IfButtonSend_Free,
};

void
app_if_button_post(
    struct App* app,
    int op,
    int target,
    int sub,
    int obj_id)
{
    struct Task_IfButtonSend* task;

    assert(app);
    task = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_IfButtonSend_VTable;
    strncpy(task->task.name, "IfButtonSend", sizeof(task->task.name) - 1);
    task->app = app;
    task->op = op;
    task->target = target;
    task->sub = sub;
    task->obj_id = obj_id;
    PT_INIT(&task->pt);
    App_WorkBeforePicture(app, &task->task);
}

/* The server armed that op of the widget. */
static int
app_out_widget_op_armed(
    struct App const* app,
    struct RS_CS2WidgetOp const* op)
{
    unsigned const events = UIIfEventTable_EffectiveOf(
        &app->if_events, op->component_id, op->target, op->sub, op->click_mask);

    return (events & (1u << op->op_index)) != 0;
}

int
app_cs2_send_widget_op(
    struct App* app,
    int component_id,
    int op_index)
{
    struct RS_CS2WidgetOp op;
    int32_t node;

    assert(app);
    assert(app->tree);
    assert(op_index >= 1);
    assert(op_index <= 10);
    node = UITree_FindByComponentId(app->tree, component_id);
    assert(node >= 0);
    memset(&op, 0, sizeof(op));
    op.component_id = component_id;
    UIIfEventTable_ButtonTarget(app->tree, component_id, &op.target, &op.sub);
    op.obj_id = UITree_CompItemId(app->tree, node);
    op.click_mask = (unsigned)UITree_CompClickMask(app->tree, node);
    op.op_index = op_index;
    if( !app_out_widget_op_armed(app, &op) )
        return 0;
    app_if_button_post(app, op.op_index, op.target, op.sub, op.obj_id);
    return 1;
}

static void
app_out_script_trigger(
    struct App* app,
    struct RS_CS2Out const* record)
{
    struct RS_CS2ScriptTrigger const* trigger =
        (struct RS_CS2ScriptTrigger const*)RS_CS2_OutPayload(record, RS_CS2_OUT_SCRIPT_TRIGGER);
    char const* strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX];

    if( !app->net )
        return;
    RS_CS2_OutTriggerStrings(record, strings);
    if( app->net->rev->packetout_code(PKTOUT_NAME_IF_SCRIPT_TRIGGER) >= 0 )
        APP_NET_SEND(
            app,
            net_out_if_script_trigger(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                trigger->crc,
                trigger->component_id,
                trigger->child,
                trigger->obj_id,
                trigger->signature,
                trigger->values,
                strings));
    else
        APP_NET_SEND(
            app,
            net_out_if_button_op(
                app->net->rev,
                app->net->random_out,
                _nsbuf,
                sizeof(_nsbuf),
                1,
                trigger->component_id,
                trigger->sub));
}

static void
app_out_resume_pausebutton(
    struct App* app,
    int component_id)
{
    /* DRIVE_STAMP: resume_answered -- a=com_id. Scoped to the component
     * the verb armed (D6), never "a resume happened". */
    APP_DRIVE_EVENT(app, RS_EVENT_RESUME_ANSWERED, component_id, 0, 0, 0);
    if( app->button_sink.resume_pausebutton )
        app->button_sink.resume_pausebutton(app->button_sink.user, component_id);
    /* The component that carried the click says "Please wait..." until the
     * server answers, as after a menu row (RS_IF1_ApplyButtonClick). */
    if( app->tree )
        UITree_SetPausePending(app->tree, component_id);
}

/*
 * An interface asked to close itself: every framed interface's X runs
 * clientscript 29, whose whole body is if_close. The deob's method9167 sends
 * CLOSE_MODAL and unmounts every open modal and sidemodal sub (types 0 and 3);
 * overlays (type 1) stay.
 */
static void
app_out_close_modal(struct App* app)
{
    int uids[UITREE_INTERFACE_PARENT_MAX];
    int count = 0;

    if( !RS_UISlots_ClosingModalsBegin(&app->slots) )
        return;
    if( app->button_sink.close_modal )
        app->button_sink.close_modal(app->button_sink.user);
    /* Listed first: a close changes interface_parents. */
    for( int i = 0; app->tree && i < app->tree->interface_parent_count; i++ )
        if( app->tree->interface_parents[i].type == 0 || app->tree->interface_parents[i].type == 3 )
            uids[count++] = app->tree->interface_parents[i].container_uid;
    for( int i = 0; i < count; i++ )
        App_CloseModalSub(app, uids[i]);
    /* CS1 IF1 slots: 2004 closeModal() cleared these locally too. */
    if( App_UiLogic(app) == APP_UI_LOGIC_CS1 )
        RS_UISlots_CloseModal(app);
    RS_UISlots_ClosingModalsEnd(&app->slots);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * An All Settings row's write, as TORIRS_CONTROL_SETTINGS_VAR (rs_cs2_host.h
 * `settings_mirror_root_script` says why a control frame). Answers 0 while the
 * session cannot carry one YET -- mid-login, mid-reconnect -- and it is kept;
 * where it never will (a server that is not ours, a replay) it is dropped, with
 * a line.
 */
static int
app_out_settings_var(
    struct App* app,
    struct RS_CS2SettingsVar const* setting)
{
    char const* const what = setting->kind == RS_CS2_SETTINGS_MIRROR_VARP ? "varp" : "varbit";
    uint8_t payload[TORIRS_CONTROL_SETTINGS_VAR_BYTES];

    if( !app->net || app->net->state != TORIRS_NET_GAME )
        return 0;
    if( !App_ControlOnline(app) )
    {
        TORIRS_LOG(
            "settings: %s %d = %d stays in this client: the session carries no ToriRS control frames\n",
            what,
            setting->id,
            setting->value);
        return 1;
    }
    torirs_control_put_u32(
        payload,
        (uint32_t)(setting->kind == RS_CS2_SETTINGS_MIRROR_VARP ? TORIRS_CONTROL_SETTINGS_VARP
                                                                : TORIRS_CONTROL_SETTINGS_VARBIT));
    torirs_control_put_u32(payload + 4, (uint32_t)setting->id);
    torirs_control_put_u32(payload + 8, (uint32_t)setting->value);
    App_SendControl(app, TORIRS_CONTROL_SETTINGS_VAR, payload, (int)sizeof(payload));
    if( ToriTelemetry_DebugEnv("TORIRS_SETTINGS_DEBUG") )
        TORIRS_LOG("settings: mirror %s %d = %d -> server\n", what, setting->id, setting->value);
    return 1;
}

/* ---- this client's own --------------------------------------------------- */

/* The mobile scripts' soft keyboard: "Start chatting" shows it over the chat
 * line, its second press hides it. The platform's keyboard follows the chat
 * line's focus (app_wants_text_input), and it is pushed again even when that
 * did not change: the person may have put it away with the system's button. */
static void
app_out_keyboard(
    struct App* app,
    int show)
{
    TextInputGate_SetScriptRequest(&app->text_input_gate, show);
    TextInputGate_Invalidate(&app->text_input_gate);
    RedrawRequest_Raise(&app->redraw_request);
}

/* The audio panel's sliders, as the scripts' option writes leave them: the
 * latest whole snapshot, however many a drag wrote. Percentages are rounded
 * onto the mixer's 0..255, and RS_Audio multiplies the master into each bus. */
void
app_apply_audio_settings(struct App* app)
{
    struct RS_CS2AudioSettings settings;
    int master;
    int music;
    int sounds;
    int area;

    assert(app);
    if( !RS_CS2Host_TakeAudioSettings(&app->host, &settings) )
        return;
    /* Not of a 2004 world (RS_Audio_SetOldMusic): its two are the server's varps. */
    if( app->audio.old_music )
        return;
    master = (settings.master * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
    music = (settings.music * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
    sounds = (settings.sounds * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
    area = (settings.area_sounds * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
    if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_TRACE") || ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG(
            "audio settings: master %d%%, music %d%%, effects %d%%, area %d%% -> buses %d/%d/%d\n",
            settings.master,
            settings.music,
            settings.sounds,
            settings.area_sounds,
            music * master / TORIRS_AUDIO_VOLUME_MAX,
            sounds * master / TORIRS_AUDIO_VOLUME_MAX,
            area * master / TORIRS_AUDIO_VOLUME_MAX);
    RS_Audio_SetMasterVolume(&app->audio, master, &app->sound.out);
    RS_Audio_SetBusVolume(&app->audio, TORIRS_AUDIO_BUS_MUSIC, music, &app->sound.out);
    RS_Audio_SetBusVolume(&app->audio, TORIRS_AUDIO_BUS_EFFECTS, sounds, &app->sound.out);
    RS_Audio_SetBusVolume(&app->audio, TORIRS_AUDIO_BUS_AREA, area, &app->sound.out);
}

/* The item icons of another brightness that are drawn again in one tick: some
 * 30 us each on a desktop. */
#define APP_BRIGHTNESS_ICONS_A_TICK 24

/*
 * The player's brightness: the slider of the Display settings, or what was
 * saved. As the client does it (client.method10671): the palette is made anew
 * and the textures with it, and what was drawn with the old ones is drawn
 * again -- the item icons and the world map. The round map's ground has it
 * from the next scene on (world_region_wire.u.c).
 */
void
app_apply_brightness(struct App* app)
{
    int percent;

    assert(app);
    if( RS_CS2Host_TakeBrightness(&app->host, &percent) )
    {
        /* Not in a 2004 world, which has no such scripts: a brightness saved
         * elsewhere could not be changed there. */
        if( !app->host.tables )
            return;
        if( !ToriDraw_SetBrightness(percent) )
            return;
        if( app->scene )
            ToriDraw_SceneApplyBrightness(app->scene);
        App_WorldMapForgetBakes(app);
        UITreeSceneBridge_OutdateObjIcons(&app->bridge);
        RedrawRequest_Raise(&app->redraw_request);
    }
    if( UITreeSceneBridge_RedrawObjIcons(&app->bridge, APP_BRIGHTNESS_ICONS_A_TICK) )
        RedrawRequest_Raise(&app->redraw_request);
}

/* Fades arrive in client cycles, 20 ms each, as the MIDI packets' do: both
 * reach the same music player. */
static void
app_out_sound(
    struct App* app,
    struct RS_CS2Sound const* sound)
{
    int const fade_out_ms = sound->fade_out_speed * 20;
    int const fade_in_ms = sound->fade_in_speed * 20;

    /* A script that turns the volume and plays is heard at the new volume. */
    app_apply_audio_settings(app);
    if( sound->kind == RS_CS2_SOUND_SYNTH )
        RS_Audio_Synth(&app->audio, sound->id, sound->loops, sound->delay);
    else if( sound->kind == RS_CS2_SOUND_SONG )
        App_PlaySong(app, sound->id, true, fade_out_ms, fade_in_ms);
    else if( sound->kind == RS_CS2_SOUND_JINGLE )
        App_PlayJingle(app, sound->id, sound->delay * 20);
    else
    {
        assert(sound->kind == RS_CS2_SOUND_SONG_WITHSECONDARY);
        App_PlaySongWithSecondary(app, sound->id, sound->secondary_id, fade_out_ms, fade_in_ms);
    }
}

/* ---- the drain ----------------------------------------------------------- */

enum AppOutResult
{
    /** The session cannot carry it yet: it stays in the outbox. */
    APP_OUT_KEPT,
    /** Done, and nothing in the interface follows from it. */
    APP_OUT_DONE,
    /** Done, and a script or a widget may have more to do. */
    APP_OUT_DONE_MORE,
};

static enum AppOutResult
app_out_deliver(
    struct App* app,
    struct RS_CS2Out const* record)
{
    enum RS_CS2OutKind const kind = (enum RS_CS2OutKind)record->kind;
    void const* const payload = RS_CS2_OutPayload(record, kind);

    switch( kind )
    {
    case RS_CS2_OUT_SEND:
        app_out_send(app, (struct RS_CS2SocialSend const*)payload);
        return APP_OUT_DONE_MORE;
    case RS_CS2_OUT_SCRIPT_TRIGGER:
        app_out_script_trigger(app, record);
        return APP_OUT_DONE_MORE;
    case RS_CS2_OUT_WIDGET_OP:
    {
        struct RS_CS2WidgetOp const* const op = (struct RS_CS2WidgetOp const*)payload;

        /* Raised behind its on_op script: this is its turn. */
        if( app_out_widget_op_armed(app, op) )
            app_if_button_send(app, op->op_index, op->target, op->sub, op->obj_id);
        return APP_OUT_DONE_MORE;
    }
    case RS_CS2_OUT_RESUME_PAUSEBUTTON:
        app_out_resume_pausebutton(app, *(int const*)payload);
        return APP_OUT_DONE_MORE;
    case RS_CS2_OUT_CLOSE_MODAL:
        app_out_close_modal(app);
        return APP_OUT_DONE_MORE;
    case RS_CS2_OUT_LOGOUT:
        /* Asked for at the end of the tick, behind the packets it has queued;
         * the server's answer is what ends the session (app_logout_tick). */
        SessionEnd_RequestLogout(&app->session_end);
        return APP_OUT_DONE;
    case RS_CS2_OUT_KEYBOARD:
        app_out_keyboard(app, *(int const*)payload);
        return APP_OUT_DONE;
    case RS_CS2_OUT_SETTINGS_VAR:
        return app_out_settings_var(app, (struct RS_CS2SettingsVar const*)payload) ? APP_OUT_DONE_MORE
                                                                                   : APP_OUT_KEPT;
    case RS_CS2_OUT_SOUND:
        app_out_sound(app, (struct RS_CS2Sound const*)payload);
        return APP_OUT_DONE;
    case RS_CS2_OUT_KIND_COUNT:
        break;
    }
    assert(0 && "an outbox record of no kind");
    return APP_OUT_DONE;
}

int
app_cs2_deliver_outbox(struct App* app)
{
    struct RS_CS2Records batch;
    int more = 0;

    assert(app);
    if( app->host.outbox.count == 0 )
        return 0;
    /* The whole list is taken: what a delivery raises (a plugin's "::" command
     * that says a line) goes into the new one, for the next round. */
    batch = app->host.outbox;
    memset(&app->host.outbox, 0, sizeof(app->host.outbox));
    while( batch.count > 0 )
    {
        struct RS_CS2Out const* record = (struct RS_CS2Out const*)RS_CS2Records_Head(&batch);
        enum AppOutResult const result = app_out_deliver(app, record);

        if( result == APP_OUT_KEPT )
            RS_CS2_OutPushSettingsVar(
                &app->host.outbox,
                (struct RS_CS2SettingsVar const*)RS_CS2_OutPayload(record, RS_CS2_OUT_SETTINGS_VAR));
        more |= result == APP_OUT_DONE_MORE;
        RS_CS2Records_Drop(&batch);
    }
    /* The block goes back, so that a drain a frame allocates nothing. */
    if( !app->host.outbox.bytes )
    {
        RS_CS2Records_Clear(&batch);
        app->host.outbox = batch;
    }
    else
        RS_CS2Records_Free(&batch);
    return more;
}
