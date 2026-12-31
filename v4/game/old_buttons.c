#include "game/old_buttons.h"

#include "configs/configs.h"
#include "game/core.h"
#include "game/frame_changes.h"
#include "game/interface_changes.h"
#include "game/old_music.h"
#include "game/rs_clientcode.h"
#include "game/rs_cs2_host.h"
#include "game/sound_changes.h"
#include "interface/cells.h"
#include "interface/client_rows.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/values.h"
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
    CARET_STEPS = 20, /* seen for half of it */
    NAMES_MOST = 100, /* in a list */
    FRIENDS_OF_A_MEMBER = 200,
    CYCLES_A_SECOND = 50,
    CODE_BANK = RS_CC_BANKMODE, /* its items can also be moved between two others */
    /* What a varp says to the client itself, by the cache's number for it. */
    VARP_MUSIC_VOLUME = 3,
    VARP_SOUND_VOLUME = 4,
    VARP_PLAIN_SPEECH = 6,
    VARP_BANK_INSERTS = 9,
    VOLUME_OFF = 4,
    LOUDEST = 100, /* of a hundred */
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

static void
send_report(
    struct GameCore* core,
    int rule)
{
    GameCore_CloseFrameModals(core);
    if( core->report.name[0] )
        SESSION_SEND(
            core->session,
            net_out_send_snapshot(OUT, core->report.name, rule, core->report.silences));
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

void
GameCore_AddChatRows(
    struct GameCore* core,
    int x,
    int y,
    struct UIMinimenu* menu)
{
    char name[RS_CHAT_SENDER_LEN];
    int type;

    if( !Interface_HasFrame(core->interface) || !GameCore_FindSpeaker(core, x, y, name, &type) ||
        RS_Social_SameName(name, core->chat.username) )
        return;
    if( type == RS_CHAT_TYPE_TRADEREQ )
        add_row(menu, "Accept trade", name, REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ);
    else if( type == RS_CHAT_TYPE_DUELREQ )
        add_row(menu, "Accept duel", name, REVCONFIG_MINIMENU_OPPLAYER_DUELREQ);
    else
    {
        /* Behind the row that closes the menu, so that a mere click does none of them. */
        if( Session_Player(core->session).staff_mod_level >= 1 )
            add_row(
                menu,
                "Report abuse",
                name,
                UIMinimenu_ActionDeprioritize(REVCONFIG_MINIMENU_REPORT_ABUSE));
        add_row(
            menu,
            "Add ignore",
            name,
            UIMinimenu_ActionDeprioritize(REVCONFIG_MINIMENU_IGNORELIST_ADD));
        add_row(
            menu,
            "Add friend",
            name,
            UIMinimenu_ActionDeprioritize(REVCONFIG_MINIMENU_FRIENDLIST_ADD));
    }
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

/* ---- the buttons that the client knows ---- */

static void
ask_name(
    struct GameCore* core,
    enum RS_ChatSocialInput name_for,
    char const* words)
{
    ChatBox_AskName(&core->chat_box, &core->chat, name_for, words);
}

/* True: the server is told of the click, too. */
static bool
press_known(
    struct GameCore* core,
    int code)
{
    bool const has_friends = core->friends.server_status == RS_SOCIAL_SERVER_CONNECTED;

    if( code >= RS_CC_CHANGE_HEAD_L && code <= RS_CC_SWITCH_TO_FEMALE )
    {
        GameCore_ChangeDesign(core, code);
        return false;
    }
    if( code >= RS_CC_REPORT_RULE1 && code <= RS_CC_REPORT_RULE12 )
    {
        send_report(core, code - RS_CC_REPORT_RULE1);
        return false;
    }
    switch( code )
    {
    case RS_CC_LOGOUT:
        return true;
    case RS_CC_ACCEPT_DESIGN:
        GameCore_SendDesign(core);
        return true;
    case RS_CC_ADD_FRIEND:
        if( has_friends )
            ask_name(core, RS_CHAT_SOCIAL_ADD_FRIEND, "Enter name of friend to add to list");
        return false;
    case RS_CC_DEL_FRIEND:
        if( has_friends )
            ask_name(core, RS_CHAT_SOCIAL_DEL_FRIEND, "Enter name of friend to delete from list");
        return false;
    case RS_CC_ADD_IGNORE:
        ask_name(core, RS_CHAT_SOCIAL_ADD_IGNORE, "Enter name of player to add to list");
        return false;
    case RS_CC_DEL_IGNORE:
        ask_name(core, RS_CHAT_SOCIAL_DEL_IGNORE, "Enter name of player to delete from list");
        return false;
    case RS_CC_MOD_MUTE:
        core->report.silences = !core->report.silences;
        core->client_rows_told = true;
        return false;
    default:
        return false;
    }
}

static void
set_varp_at_once(
    struct GameCore* core,
    int32_t node,
    bool toggles)
{
    struct ButtonVarp of;

    if( !Interface_FindButtonVarp(core->interface, node, toggles, &of) )
        return;
    GameCore_SetVarpAtOnce(
        core, of.varp, toggles ? 1 - VarPManager_GetVarp(&core->varps, of.varp) : of.target);
}

bool
GameCore_PressOldButton(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int32_t node)
{
    int const component = row->pick.id;
    int const code = Interface_ClientCode(core->interface, node);

    switch( row->action )
    {
    case REVCONFIG_MINIMENU_IF_BUTTON:
        if( code > 0 && !press_known(core, code) )
            return true;
        break;
    case REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE:
    case REVCONFIG_MINIMENU_IF_BUTTON_SELECT:
        break;
    case REVCONFIG_MINIMENU_CLOSE_MODAL:
        GameCore_CloseFrameModals(core);
        return true;
    default:
        return false;
    }
    SESSION_SEND(core->session, net_out_if_button(OUT, component));
    if( row->action != REVCONFIG_MINIMENU_IF_BUTTON )
        set_varp_at_once(core, node, row->action == REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE);
    else if( code == RS_CC_LOGOUT )
        Session_Logout(core->session);
    return true;
}

bool
GameCore_RunOldItemRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    struct UIMinimenuPick const* const pick = &row->pick;
    int const op = row->action_index + 1;

    switch( row->action )
    {
    case REVCONFIG_MINIMENU_OPHELD1:
    case REVCONFIG_MINIMENU_OPHELD2:
    case REVCONFIG_MINIMENU_OPHELD3:
    case REVCONFIG_MINIMENU_OPHELD4:
    case REVCONFIG_MINIMENU_OPHELD5:
        SESSION_SEND(
            core->session,
            net_out_opheld(OUT, op, pick->tertiary_id, pick->secondary_id, pick->id));
        return true;
    case REVCONFIG_MINIMENU_INV_BUTTON1:
    case REVCONFIG_MINIMENU_INV_BUTTON2:
    case REVCONFIG_MINIMENU_INV_BUTTON3:
    case REVCONFIG_MINIMENU_INV_BUTTON4:
    case REVCONFIG_MINIMENU_INV_BUTTON5:
        SESSION_SEND(
            core->session,
            net_out_inv_button(OUT, op, pick->tertiary_id, pick->secondary_id, pick->id));
        return true;
    default:
        return false;
    }
}

/* ---- an item is dropped ---- */

/* Each between the two makes room. */
static void
insert(
    struct GameCore* core,
    int grid,
    int from,
    int to)
{
    int const way = to > from ? 1 : -1;

    for( ; from != to; from += way )
        InvManager_SwapSlots(&core->invs, grid, from, from + way);
}

void
GameCore_MoveOldItem(
    struct GameCore* core,
    struct InterfaceCell const* from,
    struct InterfaceCell const* to)
{
    int const code =
        Interface_ClientCode(core->interface, Interface_FindNode(core->interface, from->component));
    bool const inserts = core->client_varps.bank_inserts && code == CODE_BANK && to->obj >= 0;

    if( to->component != from->component )
        return; /* the client of 2004 knows no such thing */
    if( inserts )
        insert(core, from->component, from->sub, to->sub);
    else
        InvManager_SwapSlots(&core->invs, from->component, from->sub, to->sub);
    GameCore_TellInventory(core, from->component);
    SESSION_SEND(
        core->session,
        net_out_inv_buttond(
            OUT, from->component, from->obj, from->sub, to->component, to->obj, to->sub, inserts));
}

/* ---- what v3's walk asks ---- */

static int
item_in(
    struct GameCore* core,
    int grid,
    int slot,
    struct UIInvSlotData* out)
{
    struct InvSlot in;

    if( !InvManager_GetSlot(&core->invs, grid, slot, &in) )
        return 0;
    *out = (struct UIInvSlotData){ .obj_id = in.obj_id, .obj_count = in.obj_count, .scene_id = -1 };
    if( in.obj_id >= 0 )
        out->scene_id = GameCore_LockItemIcon(core, in.obj_id, in.obj_count, SCENE_ICON_SHADOW);
    return 1;
}

bool
GameCore_AnswerTreeOld(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer)
{
    struct RS_SessionInfo* const said = &Session_Records(core->session)->info;
    int32_t node;

    switch( request->kind )
    {
    case UITREE_HOST_GET_INV_SOURCE_SLOT:
        *answer = item_in(
            core,
            request->u.get_inv_source_slot.source_id,
            request->u.get_inv_source_slot.slot,
            request->u.get_inv_source_slot.out);
        return true;
    case UITREE_HOST_SET_SELECTED_TAB:
        GameCore_SelectTab(core, request->u.set_selected_tab.tabno);
        *answer = 1;
        return true;
    /* Conditions_Update has written both into the node. */
    case UITREE_HOST_IS_ACTIVE:
        node = request->u.is_active.node;
        *answer = node >= 0 && UITree_CompCs1Active(request->u.is_active.tree, node);
        return true;
    case UITREE_HOST_EVAL_TEXT_PLACEHOLDER:
        node = request->u.eval_text_placeholder.node;
        assert(request->u.eval_text_placeholder.script_idx < UITREE_CS1_VALUE_MAX);
        *answer = UITree_CompCs1Values(
            request->u.eval_text_placeholder.tree,
            node)[request->u.eval_text_placeholder.script_idx];
        return true;
    case UITREE_HOST_GET_MULTIWAY:
        *answer = RS_SessionInfo_Multiway(said) == 1;
        return true;
    case UITREE_HOST_GET_REBOOT_TIMER:
        *request->u.get_reboot_timer.out_text =
            RS_SessionInfo_RebootTimerText(said, CYCLES_A_SECOND);
        *answer = *request->u.get_reboot_timer.out_text != NULL;
        return true;
    case UITREE_HOST_GET_HOVERTEXT_STATE:
        *request->u.get_hovertext_state.out = &core->hover_text;
        *answer = 1;
        return true;
    default:
        return GameCore_AnswerTreeChat(core, request, answer);
    }
}

/* 0 is the loudest; each step takes 4 decibels away, and 4 is nothing. */
static int
percent_of(int level)
{
    static int const k_percent[] = { 100, 63, 40, 25 };

    return level >= 0 && level < VOLUME_OFF ? k_percent[level] : 0;
}

/* They are the server's to keep, so they are not written into the settings of this machine. */
static void
apply_volumes(struct GameCore* core)
{
    GameCore_SetVolumes(
        core,
        &(struct SoundVolumes){
            .master = LOUDEST, /* the client of 2004 knows no such thing */
            .music = percent_of(core->client_varps.music),
            .effects = percent_of(core->client_varps.sounds),
            .area = percent_of(core->client_varps.sounds),
        });
    GameCore_SetOldMusicLevel(core, core->client_varps.music); /* in its own steps */
}

void
GameCore_BeginClientVarps(struct GameCore* core)
{
    memset(&core->client_varps, 0, sizeof(core->client_varps));
    apply_volumes(core);
}

void
GameCore_HandleClientVarp(
    struct GameCore* core,
    int varp)
{
    int const value = VarPManager_GetVarp(&core->varps, varp);

    switch( VarPManager_GetClientcode(&core->varps, varp) )
    {
    case VARP_MUSIC_VOLUME:
        core->client_varps.music = value;
        apply_volumes(core);
        break;
    case VARP_SOUND_VOLUME:
        core->client_varps.sounds = value;
        apply_volumes(core);
        break;
    case VARP_PLAIN_SPEECH:
        core->client_varps.plain_speech = value != 0;
        break;
    case VARP_BANK_INSERTS:
        core->client_varps.bank_inserts = value == 1;
        break;
    default:
        break;
    }
}

/* ---- what the client writes ---- */

void
GameCore_StepClientRows(struct GameCore* core)
{
    bool const caret = core->steps % CARET_STEPS < CARET_STEPS / 2;
    bool const all = core->client_rows_told || Interface_HasNewClientRows(core->interface);
    struct ClientRows const rows = {
        .friends = &core->friends,
        .welcome = &Session_Records(core->session)->info.welcome,
        .reported = core->report.name,
        .caret = caret,
        .is_staff = Session_Player(core->session).staff_mod_level >= 1,
        .silences = core->report.silences,
        .is_woman = core->design.gender != 0,
    };

    if( all )
        Interface_WriteClientRows(core->interface, &rows);
    else if( core->steps % (CARET_STEPS / 2) == 0 && GameCore_IsReporting(core) )
        Interface_WriteReported(core->interface, &rows);
    core->client_rows_told = false;
}
