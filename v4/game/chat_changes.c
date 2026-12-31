#include "game/chat_changes.h"

#include "game/chat_lines_2004.h"
#include "game/core.h"
#include "game/player_names_2004.h"
#include "game/plugin_changes.h"
#include "game/private_messages_2004.h"
#include "game/revision_rules.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_social.h"
#include "interface/drawn_values.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "playerdata/friends.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "toridraw_font.h"
#include "world/actor_changes.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

enum
{
    CHAT_TYPE_HIDDEN = 255 /* of a line: v3's list shows none such */
};

/* Longer than v3 holds back who came or went, as Old School does; in 2004 it was said at once. */
#define NOTICE_WAITS (12 * RS_SOCIAL_CYCLES_PER_SECOND)

struct RS_ChatFilters
GameCore_GetChatFilters(struct GameCore const* core)
{
    assert(core);
    return (struct RS_ChatFilters){
        .public_mode = PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PUBLIC),
        .private_mode = PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PRIVATE),
        .trade_mode = PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_TRADE),
        .social = PlayerData_GetFriends(core->player_data),
    };
}

/* Private messages that stand over the world are not in the box. v3's filter lets those of a
 * moderator through in any mode, so they have no type while the box is asked. */
static struct RS_ChatFilters
begin_chat_box_filter(struct GameCore* core)
{
    struct RS_ChatFilters filters = GameCore_GetChatFilters(core);

    if( !GameCore_HasSplitPrivateChat(core) )
        return filters;
    filters.private_mode = CHAT_FILTER_OFF;
    for( int i = 0; i < core->chat_box.lines.message_count; i++ )
        if( core->chat_box.lines.messages[i].type == RS_CHAT_TYPE_PRIVATE_FROM_MOD )
            core->chat_box.lines.messages[i].type = CHAT_TYPE_HIDDEN;
    return filters;
}

static void
end_chat_box_filter(struct GameCore* core)
{
    for( int i = 0; i < core->chat_box.lines.message_count; i++ )
        if( core->chat_box.lines.messages[i].type == CHAT_TYPE_HIDDEN )
            core->chat_box.lines.messages[i].type = RS_CHAT_TYPE_PRIVATE_FROM_MOD;
}

static struct ChatRules2004 const*
get_chat_rules(struct GameCore const* core)
{
    return RevisionRules_GetChatRules2004(core->protocol ? core->protocol->number : 0);
}

static bool
get_chat_box_layout(
    struct GameCore const* core,
    struct ChatBoxLayout* place)
{
    struct ChatRules2004 const* const rules = get_chat_rules(core);
    struct GameframeChatBox box;

    if( !Interface_FindChatBox(core->interface, &box) )
        return false;
    *place = (struct ChatBoxLayout){
        .x = box.x,
        .y = box.y,
        .width = box.width,
        .height = box.height,
        .font = box.font,
        .prompt = box.prompt,
        .is_covered = Interface_IsChatCovered(core->interface),
        .effects = rules->prefixes,
        .effect_count = rules->count,
        .input_blocked = Interface_GroupInSlot(
                             core->interface, Interface_GetGameframeSlotId(FRAME_SLOT_CHAT)) >= 0,
    };
    return true;
}

void
GameCore_InvalidateChatBox(struct GameCore* core)
{
    assert(core);
    ChatBox_MarkChanged(&core->chat_box);
}

/* ---- who others are, and what they say ---- */

void
GameCore_AddChatLine(
    struct GameCore* core,
    int type,
    char const* shplayer_name,
    char const* sender,
    char const* text)
{
    assert(core);
    ChatBox_AddLine(&core->chat_box, type, shplayer_name, sender, text, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1; /* scripts listen for it */
}

void
GameCore_AddPlayerChat(
    struct GameCore* core,
    struct ActorNote const* n)
{
    GameCore_AddChatLine(core, n->chat_type, n->sender, n->sender_name, n->text);
}

void
GameCore_AddFriendLoginNotices(struct GameCore* core)
{
    int const clock = core->cs2->client_clock;
    char line[RS_CHAT_TEXT_LEN];

    if( !Interface_HasGameframe(core->interface) )
        return;
    while(
        PlayerData_TakeFriendNotice(core->player_data, clock + NOTICE_WAITS, line, sizeof(line)) )
        GameCore_AddChatLine(core, RS_CHAT_TYPE_PRIVATE_SYSTEM, "", NULL, line);
}

void
GameCore_SetPlayerName(
    struct GameCore* core,
    struct ActorNote const* n)
{
    char name[RS_SOCIAL_NAME_LEN];

    if( !Interface_HasGameframe(core->interface) || !n->text[0] )
        return;
    RS_Social_DisplayName(n->text, name, (int)sizeof(name));
    ChatBox_SetPlayerName(&core->chat_box, name);
}

/* ---- the filters ---- */

void
GameCore_SetChatFilter(
    struct GameCore* core,
    int filter,
    int mode)
{
    PlayerData_SetChatFilter(core->player_data, filter, mode);
    SESSION_SEND(
        core->session,
        net_out_chat_setmode(
            OUT,
            PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PUBLIC),
            PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PRIVATE),
            PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_TRADE)));
    GameCore_InvalidateChatBox(core);
    Interface_NotifyClientStateChanged(&core->tree_host);
}

void
GameCore_PressChatButton(
    struct GameCore* core,
    int button)
{
    assert(core);
    if( button == RS_UI_CHAT_FILTER_REPORT )
        GameCore_OpenReport(core, "");
    else
        GameCore_SetChatFilter(
            core, button, PlayerData_GetNextChatFilter(core->player_data, button));
}

/* ---- what was typed ---- */

static void
handle_chat_request(
    struct GameCore* core,
    struct ChatRequest const* said)
{
    switch( said->kind )
    {
    case CHAT_PUBLIC:
        GameCore_SendPublicChat(core, said);
        break;
    case CHAT_COMMAND:
        if( !GameCore_SendCommandToPlugins(core, said->text) )
            SESSION_SEND(core->session, net_out_client_cheat(OUT, said->text));
        break;
    case CHAT_AMOUNT:
        SESSION_SEND(core->session, net_out_resume_countdialog(OUT, atoi(said->text)));
        break;
    case CHAT_NAME:
        GameCore_HandleNamePrompt(core, said->name_for, said->text);
        break;
    case CHAT_PRIVATE_MESSAGE:
        GameCore_SendPrivateMessage(core, said);
        break;
    }
    GameCore_InvalidateChatBox(core);
}

void
GameCore_OpenAmountPrompt(struct GameCore* core)
{
    assert(core);
    ChatBox_OpenAmountPrompt(&core->chat_box);
}

/* A key that calls for a tab, while nobody types. */
static void
select_tab_by_key(struct GameCore* core)
{
    struct LibToriRS_Input const* const input = core->device.input;

    for( int i = 0; i < input->key_event_count; i++ )
    {
        int const tab = Interface_FindTabForKey(core->interface, input->key_events[i].key_typed);

        if( tab >= 0 )
            GameCore_SelectTab(core, tab);
    }
}

bool
GameCore_HandleChatBoxInput(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    struct RS_ChatFilters filters;
    struct ChatRequest said;
    struct ChatBoxLayout place;
    bool own;

    assert(core);
    if( !get_chat_box_layout(core, &place) )
        return false;
    if( GameCore_IsReportOpen(core) )
    {
        core->client_components_dirty |= Report_HandleKeys(&core->report, core->device.input);
        return true;
    }
    filters = begin_chat_box_filter(core);
    own = ChatBox_HandleInput(
        &core->chat_box, &filters, &place, core->device.input, !out->minimenu_consumed_pointer);
    end_chat_box_filter(core);
    while( ChatBox_TakeRequest(&core->chat_box, &said) )
        handle_chat_request(core, &said);
    if( !own )
        select_tab_by_key(core);
    return own;
}

bool
GameCore_RunChatFilterOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    if( row->action != RS_MINIMENU_ACTION_CHAT_FILTER )
        return false;
    GameCore_SetChatFilter(core, row->pick.secondary_id, row->pick.tertiary_id);
    return true;
}

bool
GameCore_FindSpeaker(
    struct GameCore* core,
    int x,
    int y,
    char* name,
    int* type)
{
    struct RS_ChatFilters filters;
    struct ChatBoxLayout place;
    bool found;

    if( !get_chat_box_layout(core, &place) )
        return false;
    filters = begin_chat_box_filter(core);
    found = ChatBox_FindSpeaker(&core->chat_box, &filters, &place, x, y, name, type);
    end_chat_box_filter(core);
    return found;
}

/* ---- what is seen ---- */

void
GameCore_UpdateChatBox(struct GameCore* core)
{
    struct RS_ChatFilters filters;
    struct ChatBoxLayout place;

    if( !core->chat_box.changed || !get_chat_box_layout(core, &place) )
        return;
    Interface_SetInputPromptOpen(
        core->interface,
        core->chat_box.lines.social_input_open || core->chat_box.lines.dialog_input_open);
    place.is_covered = Interface_IsChatCovered(core->interface);
    filters = begin_chat_box_filter(core);
    (void)ChatBox_BuildView(&core->chat_box, &filters, &place, &core->tree_host);
    end_chat_box_filter(core);
    Interface_NotifyClientStateChanged(&core->tree_host);
}

static int
measure_text(
    struct GameCore* core,
    int font,
    char const* text)
{
    union SceneData const* const data =
        font >= 0 && text ? Scene_GetAsset(core->scene, GameCore_LoadFont(core, font)) : NULL;

    return data ? ToriDraw2D_MeasureString(data->font, text) : 0;
}

bool
GameCore_AnswerTreeChatRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer)
{
    if( !Interface_HasGameframe(core->interface) )
        return false;
    switch( request->kind )
    {
    case UITREE_HOST_GET_CHAT_STATE:
        *request->u.get_chat_state.out = &core->chat_box.view;
        *answer = 1;
        return true;
    case UITREE_HOST_GET_CHAT_FILTER_MODE:
        *answer = PlayerData_GetChatFilter(core->player_data, request->u.chat_filter.filter);
        return true;
    case UITREE_HOST_MEASURE_TEXT:
        *answer = measure_text(core, request->u.measure_text.font_id, request->u.measure_text.text);
        return true;
    default:
        return false;
    }
}
