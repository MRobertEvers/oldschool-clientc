#include "game/chat_changes.h"

#include "game/core.h"
#include "game/old_chat_lines.h"
#include "game/old_letters.h"
#include "game/old_names.h"
#include "game/plugin_changes.h"
#include "game/revision_rules.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_apply.h"
#include "game/rs_minimenu_build.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "toridraw_font.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT net->rev, net->random_out, buf, sizeof(buf)

enum
{
    NO_TYPE = 255 /* of a line: v3's list shows none such */
};

/* Longer than v3 holds back who came or went, as Old School does; in 2004 it was said at once. */
#define NOTICE_WAITS (12 * RS_SOCIAL_CYCLES_PER_SECOND)

struct RS_ChatFilters
GameCore_ChatFilters(struct GameCore const* core)
{
    assert(core);
    return (struct RS_ChatFilters){
        .public_mode = core->chat_filters[RS_UI_CHAT_FILTER_PUBLIC],
        .private_mode = core->chat_filters[RS_UI_CHAT_FILTER_PRIVATE],
        .trade_mode = core->chat_filters[RS_UI_CHAT_FILTER_TRADE],
        .social = &core->friends,
    };
}

/* Private messages that stand over the world are not in the box. v3's filter lets those of a
 * moderator through in any mode, so they have no type while the box is asked. */
static struct RS_ChatFilters
begin_box(struct GameCore* core)
{
    struct RS_ChatFilters filters = GameCore_ChatFilters(core);

    if( !GameCore_SplitsLetters(core) )
        return filters;
    filters.private_mode = CHAT_FILTER_OFF;
    for( int i = 0; i < core->chat.message_count; i++ )
        if( core->chat.messages[i].type == RS_CHAT_TYPE_PRIVATE_FROM_MOD )
            core->chat.messages[i].type = NO_TYPE;
    return filters;
}

static void
end_box(struct GameCore* core)
{
    for( int i = 0; i < core->chat.message_count; i++ )
        if( core->chat.messages[i].type == NO_TYPE )
            core->chat.messages[i].type = RS_CHAT_TYPE_PRIVATE_FROM_MOD;
}

static struct OldChatRules const*
chat_rules(struct GameCore const* core)
{
    return RevisionRules_OldChat(core->protocol ? core->protocol->number : 0);
}

static bool
find_place(
    struct GameCore const* core,
    struct ChatPlace* place)
{
    struct OldChatRules const* const rules = chat_rules(core);
    struct FrameChatBox box;

    if( !Interface_FindChatBox(core->interface, &box) )
        return false;
    *place = (struct ChatPlace){
        .x = box.x,
        .y = box.y,
        .width = box.width,
        .height = box.height,
        .font = box.font,
        .prompt = box.prompt,
        .covered = Interface_IsChatCovered(core->interface),
        .effects = rules->words,
        .effect_count = rules->count,
        .takes_no_line =
            Interface_GroupInSlot(core->interface, Interface_FrameSlot(FRAME_SLOT_CHAT)) >= 0,
    };
    return true;
}

void
GameCore_TellChatBox(struct GameCore* core)
{
    assert(core);
    ChatBox_Changed(&core->chat_box);
}

/* ---- who others are, and what they say ---- */

void
GameCore_HearPlayer(
    struct GameCore* core,
    struct RS_EntityNote const* n)
{
    RS_Chat_AddMessage(
        &core->chat, n->chat_type, n->sender, n->sender_key, n->text, core->cs2->client_clock);
}

void
GameCore_SayWhoCame(struct GameCore* core)
{
    int const clock = core->cs2->client_clock;
    char line[RS_CHAT_TEXT_LEN];

    if( !Interface_HasFrame(core->interface) )
        return;
    while( RS_Social_TakeDueNotice(&core->friends, clock + NOTICE_WAITS, line, (int)sizeof(line)) )
        RS_Chat_AddMessage(&core->chat, RS_CHAT_TYPE_PRIVATE_SYSTEM, "", NULL, line, clock);
}

void
GameCore_WritePlayerName(
    struct GameCore* core,
    struct RS_EntityNote const* n)
{
    struct World* const world = core->world->root;
    char name[RS_SOCIAL_NAME_LEN];

    if( !Interface_HasFrame(core->interface) || !n->appearance->name[0] )
        return;
    RS_Social_DisplayName(n->appearance->name, name, (int)sizeof(name));
    World_PlayerSetName(world, World_EntityPoolGet(&world->entities.player, n->idx), name);
    if( n->pid != GameWorld_LocalPid(core->world) )
        return;
    snprintf(core->chat.username, sizeof(core->chat.username), "%s", name);
    GameCore_TellChatBox(core);
}

/* ---- the filters ---- */

void
GameCore_SetChatFilter(
    struct GameCore* core,
    int filter,
    int mode)
{
    core->chat_filters[filter] = mode;
    SESSION_SEND(
        core->session,
        net_out_chat_setmode(
            OUT,
            core->chat_filters[RS_UI_CHAT_FILTER_PUBLIC],
            core->chat_filters[RS_UI_CHAT_FILTER_PRIVATE],
            core->chat_filters[RS_UI_CHAT_FILTER_TRADE]));
    GameCore_TellChatBox(core);
    UITree_HostInputsChanged(
        &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CLIENT_STATE));
}

void
GameCore_PressChatButton(
    struct GameCore* core,
    int button)
{
    static int const k_modes[RS_UI_CHAT_FILTER_COUNT] = { [RS_UI_CHAT_FILTER_PUBLIC] = 4,
                                                          [RS_UI_CHAT_FILTER_PRIVATE] = 3,
                                                          [RS_UI_CHAT_FILTER_TRADE] = 3 };

    assert(core);
    assert(button >= 0);
    assert(button < RS_UI_CHAT_FILTER_COUNT);
    if( button == RS_UI_CHAT_FILTER_REPORT )
        GameCore_OpenReport(core, "");
    else
        GameCore_SetChatFilter(core, button, (core->chat_filters[button] + 1) % k_modes[button]);
}

/* ---- what was typed ---- */

static void
handle_request(
    struct GameCore* core,
    struct ChatRequest const* said)
{
    switch( said->kind )
    {
    case CHAT_SAYS:
        GameCore_SendPublicChat(core, said);
        break;
    case CHAT_COMMAND:
        if( !GameCore_GivePluginsCommand(core, said->text) )
            SESSION_SEND(core->session, net_out_client_cheat(OUT, said->text));
        break;
    case CHAT_AMOUNT:
        SESSION_SEND(core->session, net_out_resume_countdialog(OUT, atoi(said->text)));
        break;
    case CHAT_NAMES:
        GameCore_ChangeNames(core, said->name_for, said->text);
        break;
    case CHAT_LETTER:
        GameCore_SendPrivateMessage(core, said);
        break;
    }
    GameCore_TellChatBox(core);
}

void
GameCore_AskAmount(struct GameCore* core)
{
    assert(core);
    ChatBox_AskAmount(&core->chat_box, &core->chat);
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
    struct ChatPlace place;
    bool own;

    assert(core);
    if( !find_place(core, &place) )
        return false;
    if( GameCore_IsReporting(core) )
    {
        core->client_rows_told |= Report_HandleKeys(&core->report, core->device.input);
        return true;
    }
    filters = begin_box(core);
    own = ChatBox_HandleInput(
        &core->chat_box,
        &core->chat,
        &filters,
        &place,
        core->device.input,
        !out->minimenu_consumed_pointer);
    end_box(core);
    while( ChatBox_NextRequest(&core->chat_box, &said) )
        handle_request(core, &said);
    if( !own )
        select_tab_by_key(core);
    return own;
}

bool
GameCore_RunChatButtonRow(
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
    struct ChatPlace place;
    bool found;

    if( !find_place(core, &place) )
        return false;
    filters = begin_box(core);
    found = ChatBox_FindSpeaker(&core->chat, &filters, &place, x, y, name, type);
    end_box(core);
    return found;
}

/* ---- what is seen ---- */

void
GameCore_ListChatBox(struct GameCore* core)
{
    struct RS_ChatFilters filters;
    struct ChatPlace place;

    if( !core->chat_box.changed || !find_place(core, &place) )
        return;
    Interface_SetChatAsking(
        core->interface, core->chat.social_input_open || core->chat.dialog_input_open);
    place.covered = Interface_IsChatCovered(core->interface);
    filters = begin_box(core);
    (void)ChatBox_MakeView(&core->chat_box, &core->chat, &filters, &place, &core->tree_asks);
    end_box(core);
    UITree_HostInputsChanged(
        &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CLIENT_STATE));
}

static int
measure(
    struct GameCore* core,
    int font,
    char const* text)
{
    union SceneData const* const data =
        font >= 0 && text ? Scene_Get(core->scene, GameCore_LoadFont(core, font)) : NULL;

    return data ? ToriDraw2D_MeasureString(data->font, text) : 0;
}

bool
GameCore_AnswerTreeChat(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer)
{
    if( !Interface_HasFrame(core->interface) )
        return false;
    switch( request->kind )
    {
    case UITREE_HOST_GET_CHAT_STATE:
        *request->u.get_chat_state.out = &core->chat_box.view;
        *answer = 1;
        return true;
    case UITREE_HOST_GET_CHAT_FILTER_MODE:
        *answer = core->chat_filters[request->u.chat_filter.filter];
        return true;
    case UITREE_HOST_MEASURE_TEXT:
        *answer = measure(core, request->u.measure_text.font_id, request->u.measure_text.text);
        return true;
    default:
        return false;
    }
}
