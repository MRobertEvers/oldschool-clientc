/* What v3's op code wrote down for the server, the sounds and the platform (game/cs2_outbox.h). */
#include "duelisteners/due_listeners.h"
#include "game/core.h"
#include "game/cs2_outbox.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_social.h"
#include "game/scripts_changes.h"
#include "game/sound_changes.h"
#include "interface/component_values.h"
#include "interface/item_cells.h"
#include "net/isaac.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "net/rev/pktnames.h"
#include "net/torirs_control.h"
#include "revision/revision.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

/* A private line is shown at once: the server does not say it back to its sender. */
static void
send_private(
    struct GameCore* core,
    struct RS_CS2SocialSend const* s,
    int64_t name)
{
    char shown[RS_SOCIAL_NAME_LEN];

    SESSION_SEND(core->session, net_out_message_private(OUT, name, s->text));
    RS_Social_DisplayName(s->name, shown, (int)sizeof(shown));
    RS_Chat_AddMessage(
        &core->chat, RS_CHAT_TYPE_PRIVATE_TO, shown, s->name, s->text, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
}

static void
send_social_message(
    struct GameCore* core,
    struct RS_CS2SocialSend const* s)
{
    struct Session* const to = core->session;
    int64_t const name = (int64_t)strtobase37(s->name);
    int const* const v = s->values;

    switch( s->kind )
    {
    case RS_CS2_SOCIAL_SEND_FRIEND_ADD:
        SESSION_SEND(to, net_out_friendlist_add(OUT, name));
        break;
    case RS_CS2_SOCIAL_SEND_FRIEND_DEL:
        SESSION_SEND(to, net_out_friendlist_del(OUT, name));
        break;
    case RS_CS2_SOCIAL_SEND_IGNORE_ADD:
        SESSION_SEND(to, net_out_ignorelist_add(OUT, name));
        break;
    case RS_CS2_SOCIAL_SEND_IGNORE_DEL:
        SESSION_SEND(to, net_out_ignorelist_del(OUT, name));
        break;
    case RS_CS2_SOCIAL_SEND_CHAT_SETMODE:
        SESSION_SEND(to, net_out_chat_setmode(OUT, s->modes[0], s->modes[1], s->modes[2]));
        break;
    case RS_CS2_SOCIAL_SEND_MESSAGE_PRIVATE:
        send_private(core, s, name);
        break;
    case RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC: /* comes back in PLAYER_INFO */
        SESSION_SEND(to, net_out_message_public(OUT, s->text, s->colour_effect));
        break;
    case RS_CS2_SOCIAL_SEND_CHEAT:
        if( GameCore_SendCommandToPlugins(core, s->text) )
            break;
        SESSION_SEND(to, net_out_client_cheat(OUT, s->text));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG:
        SESSION_SEND(to, net_out_resume_countdialog(OUT, (int)atol(s->text)));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_NAMEDIALOG:
        SESSION_SEND(to, net_out_resume_namedialog(OUT, s->text));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_STRINGDIALOG:
        SESSION_SEND(to, net_out_resume_stringdialog(OUT, s->text));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG_LONG:
        SESSION_SEND(to, net_out_resume_countdialog_long(OUT, s->long_value));
        break;
    case RS_CS2_SOCIAL_SEND_RESUME_OBJDIALOG:
        SESSION_SEND(to, net_out_resume_objdialog(OUT, v[0]));
        break;
    case RS_CS2_SOCIAL_SEND_OPPLAYER:
        SESSION_SEND(to, net_out_opplayer(OUT, v[0], v[1]));
        break;
    case RS_CS2_SOCIAL_SEND_BUG_REPORT:
        SESSION_SEND(to, net_out_bug_report(OUT, s->text, s->text2, v[0]));
        break;
    case RS_CS2_SOCIAL_SEND_ABUSE_REPORT:
        SESSION_SEND(to, net_out_send_snapshot(OUT, s->name, v[0], v[1]));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_JOIN:
        SESSION_SEND(to, net_out_friendchat_join_leave(OUT, s->name));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_LEAVE:
        SESSION_SEND(to, net_out_friendchat_join_leave(OUT, NULL));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_KICK:
        SESSION_SEND(to, net_out_friendchat_kick(OUT, s->name));
        break;
    case RS_CS2_SOCIAL_SEND_FRIENDCHAT_SETRANK:
        SESSION_SEND(to, net_out_friendchat_setrank(OUT, s->name, v[2]));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_KICKUSER:
        SESSION_SEND(to, net_out_clanchannel_kickuser(OUT, v[0], v[1], s->name));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_ADDBANNED:
        SESSION_SEND(
            to, net_out_affinedclansettings_addbanned_fromchannel(OUT, v[0], v[1], s->name));
        break;
    case RS_CS2_SOCIAL_SEND_CLAN_SETMUTED:
        SESSION_SEND(
            to, net_out_affinedclansettings_setmuted_fromchannel(OUT, v[0], v[1], v[2], s->name));
        break;
    default:
        assert(0 && "v3 has no other kind");
        break;
    }
}

static void
send_script_trigger(
    struct GameCore* core,
    struct RS_CS2Out const* record)
{
    struct RS_CS2ScriptTrigger const* const t =
        RS_CS2_OutPayload(record, RS_CS2_OUT_SCRIPT_TRIGGER);
    char const* strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX];

    RS_CS2_OutTriggerStrings(record, strings);
    if( core->protocol->packetout_code(PKTOUT_NAME_IF_SCRIPT_TRIGGER) >= 0 )
        SESSION_SEND(
            core->session,
            net_out_if_script_trigger(
                OUT,
                t->crc,
                t->component_id,
                t->child,
                t->obj_id,
                t->signature,
                t->values,
                strings));
    else
        SESSION_SEND(core->session, net_out_if_button_op(OUT, 1, t->component_id, t->sub));
}

/* "Please wait..." stands on it until the server answers. */
static void
send_continue(
    struct GameCore* core,
    int component)
{
    struct InterfaceCell const on = Interface_FindItemCell(core->interface, component);

    SESSION_SEND(core->session, net_out_resume_pausebutton(OUT, on.component, on.sub));
    Interface_SetPausePending(core->interface, component);
}

/* At the volume that the same script may just have set. Its times are cycles. */
static void
play_script_sound(
    struct GameCore* core,
    struct RS_CS2Sound const* s)
{
    int const out_ms = s->fade_out_speed * 20;
    int const in_ms = s->fade_in_speed * 20;

    GameCore_ApplyVolumeSettings(core);
    if( s->kind == RS_CS2_SOUND_SYNTH )
        GameCore_PlaySound(core, s->id, s->loops, s->delay);
    else if( s->kind == RS_CS2_SOUND_JINGLE )
        GameCore_PlayJingle(core, s->id);
    else
        GameCore_PlaySong(
            core,
            s->id,
            s->kind == RS_CS2_SOUND_SONG_WITHSECONDARY ? s->secondary_id : -1,
            out_ms,
            in_ms);
}

void
GameCore_QueuePageToOpen(struct GameCore* core)
{
    char* const url = core->cs2->client.pending_open_url;

    if( !core->config.is_recording )
        snprintf(core->page_to_open, sizeof(core->page_to_open), "%s", url);
    url[0] = '\0';
}

void
GameCore_SendComponentOperation(
    struct GameCore* core,
    struct DueOperation const* picked)
{
    if( picked->obj >= 0 )
        SESSION_SEND(
            core->session,
            net_out_if_button_obj_op(OUT, picked->op, picked->target, picked->sub, picked->obj));
    else
        SESSION_SEND(
            core->session, net_out_if_button_op(OUT, picked->op, picked->target, picked->sub));
}

/* A change in the All Settings window: a server of ours keeps it, by a frame of its own that no
 * other server knows (net/torirs_control.h). A recording has no server. */
static void
send_setting(
    struct GameCore* core,
    struct RS_CS2SettingsVar const* setting)
{
    struct SessionWriter const* const net = Session_Writer(core->session);
    uint8_t payload[TORIRS_CONTROL_SETTINGS_VAR_BYTES];
    uint8_t frame[1 + TORIRS_CONTROL_HEADER_BYTES + TORIRS_CONTROL_CLIENT_PAYLOAD_MAX];
    int length;

    if( !Session_IsInGame(core->session) || !net->rev->opcode_smart2 ||
        net->rev->opcode_plaintext || core->config.is_recording )
        return;
    torirs_control_put_u32(
        payload,
        setting->kind == RS_CS2_SETTINGS_MIRROR_VARP ? TORIRS_CONTROL_SETTINGS_VARP
                                                     : TORIRS_CONTROL_SETTINGS_VARBIT);
    torirs_control_put_u32(payload + 4, (uint32_t)setting->id);
    torirs_control_put_u32(payload + 8, (uint32_t)setting->value);
    length = torirs_control_client_frame(
        (uint8_t)isaac_next(net->opcode_cipher),
        TORIRS_CONTROL_SETTINGS_VAR,
        payload,
        (int)sizeof(payload),
        frame);
    Session_SendPacket(core->session, frame, length);
}

void
GameCore_HandleScriptOutbox(struct GameCore* core)
{
    struct RS_CS2Records* const out = &core->cs2->outbox;

    while( out->count > 0 )
    {
        struct RS_CS2Out const* const record = RS_CS2Records_Head(out);

        switch( (enum RS_CS2OutKind)record->kind )
        {
        case RS_CS2_OUT_SEND:
            send_social_message(core, RS_CS2_OutPayload(record, RS_CS2_OUT_SEND));
            break;
        case RS_CS2_OUT_SCRIPT_TRIGGER:
            send_script_trigger(core, record);
            break;
        case RS_CS2_OUT_RESUME_PAUSEBUTTON:
            send_continue(
                core, *(int const*)RS_CS2_OutPayload(record, RS_CS2_OUT_RESUME_PAUSEBUTTON));
            break;
        case RS_CS2_OUT_LOGOUT:
            Session_Logout(core->session);
            break;
        case RS_CS2_OUT_SOUND:
            play_script_sound(core, RS_CS2_OutPayload(record, RS_CS2_OUT_SOUND));
            break;
        case RS_CS2_OUT_KEYBOARD:
            Phone_RequestKeyboard(
                &core->phone, *(int const*)RS_CS2_OutPayload(record, RS_CS2_OUT_KEYBOARD) != 0);
            break;
        case RS_CS2_OUT_SETTINGS_VAR:
            send_setting(core, RS_CS2_OutPayload(record, RS_CS2_OUT_SETTINGS_VAR));
            break;
        case RS_CS2_OUT_WIDGET_OP:   /* GameCore_SendComponentOperation */
        case RS_CS2_OUT_CLOSE_MODAL: /* GameCore_RunScriptAftermath */
        case RS_CS2_OUT_KIND_COUNT:
            assert(0 && "v3's own end of a script is not run here");
            break;
        }
        RS_CS2Records_Drop(out);
    }
}
