#include "game/player_names_2004.h"

#include "configs/configs.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/private_messages_2004.h"
#include "game/rs_cs2_host.h"
#include "game/rs_social.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "session/session.h"
#include "ui/uitree_minimenu.h"
#include "world/entities.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

/* A name in a row of the menu has this before it. */
static char const k_name[] = "@whi@";

enum
{
    CODE_REPORTED = 600,
    MAX_NAMES = 100, /* in a list */
    FRIENDS_OF_A_MEMBER = 200,
    OP_DUEL = 1,
    OP_TRADE = 4
};

static void
add_game_message(
    struct GameCore* core,
    char const* line)
{
    RS_Chat_AddMessage(&core->chat, RS_CHAT_TYPE_GAME, NULL, NULL, line, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
    GameCore_InvalidateChatBox(core);
}

/* ---- friends ---- */

static void
add_name_message(
    struct GameCore* core,
    char const* before,
    char const* name,
    char const* behind)
{
    char line[RS_CHAT_TEXT_LEN];

    snprintf(line, sizeof(line), "%s%s%s", before, name, behind);
    add_game_message(core, line);
}

static void
add_friend(
    struct GameCore* core,
    char const* name)
{
    int const most = Session_Player(core->session).member ? FRIENDS_OF_A_MEMBER : MAX_NAMES;

    if( core->friends.friend_count >= most )
        add_game_message(
            core, "Your friendlist is full. Max of 100 for free users, and 200 for members");
    else if( RS_Social_IsFriend(&core->friends, name) )
        add_name_message(core, "", name, " is already on your friend list");
    else if( RS_Social_IsIgnored(&core->friends, name) )
        add_name_message(core, "Please remove ", name, " from your ignore list first");
    else if( !RS_Social_SameName(name, core->chat.username) )
    {
        RS_Social_AddFriend(&core->friends, name, 0);
        SESSION_SEND(core->session, net_out_friendlist_add(OUT, (int64_t)strtobase37(name)));
    }
}

static void
add_ignore(
    struct GameCore* core,
    char const* name)
{
    if( core->friends.ignore_count >= MAX_NAMES )
        add_game_message(core, "Your ignore list is full. Max of 100 hit");
    else if( RS_Social_IsIgnored(&core->friends, name) )
        add_name_message(core, "", name, " is already on your ignore list");
    else if( RS_Social_IsFriend(&core->friends, name) )
        add_name_message(core, "Please remove ", name, " from your friend list first");
    else
    {
        RS_Social_AddIgnore(&core->friends, name);
        SESSION_SEND(core->session, net_out_ignorelist_add(OUT, (int64_t)strtobase37(name)));
    }
}

void
GameCore_HandleNamePrompt(
    struct GameCore* core,
    int name_for,
    char const* text)
{
    char name[RS_SOCIAL_NAME_LEN];

    assert(core);
    assert(text);
    RS_Social_DisplayName(text, name, (int)sizeof(name));
    switch( name_for )
    {
    case RS_CHAT_SOCIAL_ADD_FRIEND:
        add_friend(core, name);
        break;
    case RS_CHAT_SOCIAL_DEL_FRIEND:
        if( RS_Social_DelFriend(&core->friends, name) )
            SESSION_SEND(core->session, net_out_friendlist_del(OUT, (int64_t)strtobase37(name)));
        break;
    case RS_CHAT_SOCIAL_ADD_IGNORE:
        add_ignore(core, name);
        break;
    case RS_CHAT_SOCIAL_DEL_IGNORE:
        if( RS_Social_DelIgnore(&core->friends, name) )
            SESSION_SEND(core->session, net_out_ignorelist_del(OUT, (int64_t)strtobase37(name)));
        break;
    default:
        assert(0 && "a list of names has no other change");
        break;
    }
    core->client_components_dirty = true;
    GameCore_InvalidateChatBox(core);
}

static void
open_message_prompt(
    struct GameCore* core,
    char const* name)
{
    int const friend = RS_Social_FriendIndex(&core->friends, name);

    if( friend >= 0 && RS_Social_FriendWorld(&core->friends, friend) > 0 )
        ChatBox_OpenMessagePrompt(&core->chat_box, &core->chat, core->friends.friend_name[friend]);
}

/* ---- a player by his name ---- */

static void
accept_player_request(
    struct GameCore* core,
    char const* name,
    int op)
{
    struct WorldEntity_Player const* player;

    for( int at = -1; (player = GameWorld_NextPlayer(core->world, &at)); )
    {
        if( player->server_pid >= 0 && player->server_pid != GameWorld_LocalPid(core->world) &&
            RS_Social_SameName(GameWorld_GetPlayerName(core->world, player), name) )
        {
            GameCore_WalkToPlayer2004(core, player);
            SESSION_SEND(core->session, net_out_opplayer(OUT, op, player->server_pid));
            return;
        }
    }
    add_name_message(core, "Unable to find ", name, "");
}

/* ---- a report ---- */

void
GameCore_OpenReport(
    struct GameCore* core,
    char const* name)
{
    int const group = Configs_FindInterfaceWithClientCode(core->configs, CODE_REPORTED);

    assert(name);
    if( group < 0 )
        return;
    GameCore_CloseGameframeModals(core);
    Report_Open(&core->report, name);
    core->report_group = group;
    GameCore_OpenInterface(core, Interface_GetGameframeSlotId(FRAME_SLOT_MAIN), group, 0);
    core->client_components_dirty = true;
}

bool
GameCore_IsReportOpen(struct GameCore const* core)
{
    assert(core);
    return core->report_group > 0 &&
           Interface_GroupInSlot(core->interface, Interface_GetGameframeSlotId(FRAME_SLOT_MAIN)) ==
               core->report_group;
}

void
GameCore_SendReport(
    struct GameCore* core,
    int rule)
{
    assert(core);
    assert(rule >= 0);
    GameCore_CloseGameframeModals(core);
    if( core->report.name[0] )
        SESSION_SEND(
            core->session,
            net_out_report_abuse(
                OUT, (int64_t)strtobase37(core->report.name), rule, core->report.mute_selected));
}

/* ---- the rows that name one ---- */

static void
add_name_option(
    struct UIMinimenu* menu,
    char const* words,
    char const* name,
    int action)
{
    char text[UITREE_MINIMENU_OPTION_LEN];

    snprintf(text, sizeof(text), "%s %s%s", words, k_name, name);
    UIMinimenu_AddOption(
        menu, text, action, -1, (struct UIMinimenuPick){ .kind = UI_MINIMENU_PICK_NONE });
}

/* `last`: behind what the world offers there. */
static void
add_name_options(
    struct GameCore* core,
    struct UIMinimenu* menu,
    char const* name,
    bool last)
{
    struct
    {
        char const* words;
        int action;
    } const rows[] = {
        { "Report abuse", REVCONFIG_MINIMENU_REPORT_ABUSE   },
        { "Add ignore",   REVCONFIG_MINIMENU_IGNORELIST_ADD },
        { "Add friend",   REVCONFIG_MINIMENU_FRIENDLIST_ADD },
    };
    bool const is_staff = Session_Player(core->session).staff_mod_level >= 1;

    for( size_t i = is_staff ? 0 : 1; i < sizeof(rows) / sizeof(rows[0]); i++ )
        add_name_option(
            menu,
            rows[i].words,
            name,
            last ? UIMinimenu_ActionDeprioritize(rows[i].action) : rows[i].action);
}

void
GameCore_AddSpeakerOptions(
    struct GameCore* core,
    int x,
    int y,
    struct UIMinimenu* menu)
{
    char shown[RS_CHAT_SENDER_LEN];
    char const* name;
    int type;

    if( !Interface_HasGameframe(core->interface) )
        return;
    if( GameCore_FindMessageSender(core, x, y, shown) )
    {
        add_name_options(core, menu, RS_Chat_Uncrowned(shown), true);
        UIMinimenu_SortPriorityActions(menu);
        return;
    }
    if( !GameCore_FindSpeaker(core, x, y, shown, &type) )
        return;
    name = RS_Chat_Uncrowned(shown);
    if( RS_Social_SameName(name, core->chat.username) )
        return;
    if( type == RS_CHAT_TYPE_TRADEREQ )
        add_name_option(menu, "Accept trade", name, REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ);
    else if( type == RS_CHAT_TYPE_DUELREQ )
        add_name_option(menu, "Accept duel", name, REVCONFIG_MINIMENU_OPPLAYER_DUELREQ);
    else
        add_name_options(core, menu, name, false);
}

bool
GameCore_RunNameOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    char const* const tag = strstr(row->text, k_name);
    char const* const name = tag ? tag + sizeof(k_name) - 1 : NULL;

    if( !name )
        return false;
    switch( row->action )
    {
    case REVCONFIG_MINIMENU_FRIENDLIST_ADD:
        GameCore_HandleNamePrompt(core, RS_CHAT_SOCIAL_ADD_FRIEND, name);
        return true;
    case REVCONFIG_MINIMENU_FRIENDLIST_DEL:
        GameCore_HandleNamePrompt(core, RS_CHAT_SOCIAL_DEL_FRIEND, name);
        return true;
    case REVCONFIG_MINIMENU_IGNORELIST_ADD:
        GameCore_HandleNamePrompt(core, RS_CHAT_SOCIAL_ADD_IGNORE, name);
        return true;
    case REVCONFIG_MINIMENU_IGNORELIST_DEL:
        GameCore_HandleNamePrompt(core, RS_CHAT_SOCIAL_DEL_IGNORE, name);
        return true;
    case REVCONFIG_MINIMENU_MESSAGE_PRIVATE:
        open_message_prompt(core, name);
        return true;
    case REVCONFIG_MINIMENU_REPORT_ABUSE:
        GameCore_OpenReport(core, name);
        return true;
    case REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ:
        accept_player_request(core, name, OP_TRADE);
        return true;
    case REVCONFIG_MINIMENU_OPPLAYER_DUELREQ:
        accept_player_request(core, name, OP_DUEL);
        return true;
    default:
        return false;
    }
}
