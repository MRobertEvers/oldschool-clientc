#include "game/old_names.h"

#include "configs/configs.h"
#include "game/core.h"
#include "game/frame_changes.h"
#include "game/interface_changes.h"
#include "game/old_letters.h"
#include "game/rs_cs2_host.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "session/session.h"
#include "ui/uitree_minimenu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define OUT net->rev, net->random_out, buf, sizeof(buf)

/* A name in a row of the menu has this before it. */
static char const k_name[] = "@whi@";

enum
{
    CODE_REPORTED = 600,
    NAMES_MOST = 100, /* in a list */
    FRIENDS_OF_A_MEMBER = 200,
    OP_DUEL = 1,
    OP_TRADE = 4
};

static void
say(
    struct GameCore* core,
    char const* line)
{
    RS_Chat_AddMessage(&core->chat, RS_CHAT_TYPE_GAME, NULL, NULL, line, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
    GameCore_TellChatBox(core);
}

/* ---- friends ---- */

static void
say_of(
    struct GameCore* core,
    char const* before,
    char const* name,
    char const* behind)
{
    char line[RS_CHAT_TEXT_LEN];

    snprintf(line, sizeof(line), "%s%s%s", before, name, behind);
    say(core, line);
}

static void
add_friend(
    struct GameCore* core,
    char const* name)
{
    int const most = Session_Player(core->session).member ? FRIENDS_OF_A_MEMBER : NAMES_MOST;

    if( core->friends.friend_count >= most )
        say(core, "Your friendlist is full. Max of 100 for free users, and 200 for members");
    else if( RS_Social_IsFriend(&core->friends, name) )
        say_of(core, "", name, " is already on your friend list");
    else if( RS_Social_IsIgnored(&core->friends, name) )
        say_of(core, "Please remove ", name, " from your ignore list first");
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
    if( core->friends.ignore_count >= NAMES_MOST )
        say(core, "Your ignore list is full. Max of 100 hit");
    else if( RS_Social_IsIgnored(&core->friends, name) )
        say_of(core, "", name, " is already on your ignore list");
    else if( RS_Social_IsFriend(&core->friends, name) )
        say_of(core, "Please remove ", name, " from your friend list first");
    else
    {
        RS_Social_AddIgnore(&core->friends, name);
        SESSION_SEND(core->session, net_out_ignorelist_add(OUT, (int64_t)strtobase37(name)));
    }
}

void
GameCore_ChangeNames(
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
    core->client_rows_told = true;
    GameCore_TellChatBox(core);
}

static void
write_letter(
    struct GameCore* core,
    char const* name)
{
    int const friend = RS_Social_FriendIndex(&core->friends, name);

    if( friend >= 0 && RS_Social_FriendWorld(&core->friends, friend) > 0 )
        ChatBox_WriteLetter(&core->chat_box, &core->chat, core->friends.friend_name[friend]);
}

/* ---- a player by his name ---- */

static void
answer_player(
    struct GameCore* core,
    char const* name,
    int op)
{
    struct World const* const world = core->world->root;
    struct World_EntityPool const* const all = &world->entities.player;

    for( int i = World_EntityPoolHead(all); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(all, i) )
    {
        struct WorldEntity_Player const* const player = World_EntityPoolGet(all, i);

        if( player->server_pid >= 0 && player->server_pid != GameWorld_LocalPid(core->world) &&
            RS_Social_SameName(World_PlayerName(world, player), name) )
        {
            GameCore_WalkToPlayer(core, player);
            SESSION_SEND(core->session, net_out_opplayer(OUT, op, player->server_pid));
            return;
        }
    }
    say_of(core, "Unable to find ", name, "");
}

/* ---- a report ---- */

void
GameCore_OpenReport(
    struct GameCore* core,
    char const* name)
{
    int const group = Configs_FindInterfaceFor(core->configs, CODE_REPORTED);

    assert(name);
    if( group < 0 )
        return;
    GameCore_CloseFrameModals(core);
    Report_Begin(&core->report, name);
    core->report_group = group;
    GameCore_OpenInterface(core, Interface_FrameSlot(FRAME_SLOT_MAIN), group, 0);
    core->client_rows_told = true;
}

bool
GameCore_IsReporting(struct GameCore const* core)
{
    assert(core);
    return core->report_group > 0 &&
           Interface_GroupInSlot(core->interface, Interface_FrameSlot(FRAME_SLOT_MAIN)) ==
               core->report_group;
}

void
GameCore_SendReport(
    struct GameCore* core,
    int rule)
{
    assert(core);
    assert(rule >= 0);
    GameCore_CloseFrameModals(core);
    if( core->report.name[0] )
        SESSION_SEND(
            core->session,
            net_out_report_abuse(
                OUT, (int64_t)strtobase37(core->report.name), rule, core->report.silences));
}

/* ---- the rows that name one ---- */

static void
add_row(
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
add_rows_about(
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
        add_row(
            menu,
            rows[i].words,
            name,
            last ? UIMinimenu_ActionDeprioritize(rows[i].action) : rows[i].action);
}

void
GameCore_AddChatRows(
    struct GameCore* core,
    int x,
    int y,
    struct UIMinimenu* menu)
{
    char shown[RS_CHAT_SENDER_LEN];
    char const* name;
    int type;

    if( !Interface_HasFrame(core->interface) )
        return;
    if( GameCore_FindWriter(core, x, y, shown) )
    {
        add_rows_about(core, menu, RS_Chat_Uncrowned(shown), true);
        UIMinimenu_SortPriorityActions(menu);
        return;
    }
    if( !GameCore_FindSpeaker(core, x, y, shown, &type) )
        return;
    name = RS_Chat_Uncrowned(shown);
    if( RS_Social_SameName(name, core->chat.username) )
        return;
    if( type == RS_CHAT_TYPE_TRADEREQ )
        add_row(menu, "Accept trade", name, REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ);
    else if( type == RS_CHAT_TYPE_DUELREQ )
        add_row(menu, "Accept duel", name, REVCONFIG_MINIMENU_OPPLAYER_DUELREQ);
    else
        add_rows_about(core, menu, name, false);
}

bool
GameCore_RunNameRow(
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
        GameCore_ChangeNames(core, RS_CHAT_SOCIAL_ADD_FRIEND, name);
        return true;
    case REVCONFIG_MINIMENU_FRIENDLIST_DEL:
        GameCore_ChangeNames(core, RS_CHAT_SOCIAL_DEL_FRIEND, name);
        return true;
    case REVCONFIG_MINIMENU_IGNORELIST_ADD:
        GameCore_ChangeNames(core, RS_CHAT_SOCIAL_ADD_IGNORE, name);
        return true;
    case REVCONFIG_MINIMENU_IGNORELIST_DEL:
        GameCore_ChangeNames(core, RS_CHAT_SOCIAL_DEL_IGNORE, name);
        return true;
    case REVCONFIG_MINIMENU_MESSAGE_PRIVATE:
        write_letter(core, name);
        return true;
    case REVCONFIG_MINIMENU_REPORT_ABUSE:
        GameCore_OpenReport(core, name);
        return true;
    case REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ:
        answer_player(core, name, OP_TRADE);
        return true;
    case REVCONFIG_MINIMENU_OPPLAYER_DUELREQ:
        answer_player(core, name, OP_DUEL);
        return true;
    default:
        return false;
    }
}
