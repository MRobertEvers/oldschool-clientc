#include "interface/client_components.h"

#include "cs1vm/cs1_opcode.h"
#include "game/rs_clientcode.h"
#include "game/rs_session_info.h"
#include "game/rs_social.h"
#include "interface/interface_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    CODE_REPORTED = 600,
    BEFORE_FIRST_WORLD = 9, /* world 1 is node 10 */
    ROW_HEIGHT = 15,
    LIST_REST = 20,
    BUTTON_NONE = 0,
    BUTTON_OK = 1,
    WHITE = 0xffffff,
    RED = 0xff0000
};

static void
write_text(
    struct UITree* tree,
    int32_t node,
    char const* text)
{
    char const* const was =
        UITree_CompType(tree, node) == UIELEM_RS_TEXT ? UITree_CompRsText(tree, node)->text : text;

    if( strcmp(was ? was : "", text) != 0 )
        (void)UITree_SetTextAt(tree, node, text);
}

static void
write_colour(
    struct UITree* tree,
    int32_t node,
    int colour)
{
    if( UITree_CompType(tree, node) == UIELEM_RS_TEXT &&
        UITree_CompRsText(tree, node)->color != colour )
        (void)UITree_SetColourAt(tree, node, colour);
}

/* A row can be clicked while somebody is in it. */
static void
write_row(
    struct UITree* tree,
    int32_t node,
    char const* text,
    bool clicked)
{
    int const button = clicked ? BUTTON_OK : BUTTON_NONE;

    write_text(tree, node, text);
    if( UITree_CompButtonType(tree, node) != button )
        (void)UITree_SetButtonTypeAt(tree, node, button);
}

static void
write_list_height(
    struct UITree* tree,
    int32_t node,
    int rows)
{
    int const box = UITree_CompHeight(tree, node);
    int height = rows * ROW_HEIGHT + LIST_REST;

    if( height <= box )
        height = box + 1;
    if( UITree_CompType(tree, node) == UIELEM_RS_LAYER &&
        UITree_CompRsLayer(tree, node)->scroll_height != height )
        (void)UITree_SetScrollSizeAt(
            tree, node, UITree_CompRsLayer(tree, node)->scroll_width, height);
}

/* ---- friends ---- */

static bool
has_friend_list(struct RS_Social const* friends)
{
    return friends->server_status == RS_SOCIAL_SERVER_CONNECTED;
}

static void
write_friend(
    struct UITree* tree,
    int32_t node,
    struct RS_Social const* friends,
    int code,
    int row)
{
    if( code == RS_CC_FRIENDS_START && friends->server_status == RS_SOCIAL_SERVER_LOADING )
        write_row(tree, node, "Loading friend list", false);
    else if( code == RS_CC_FRIENDS_START && friends->server_status == RS_SOCIAL_SERVER_CONNECTING )
        write_row(tree, node, "Connecting to friendserver", false);
    else if( has_friend_list(friends) && row < friends->friend_count )
        write_row(tree, node, friends->friend_name[row], true);
    else
        write_row(tree, node, "", false);
}

static void
write_world(
    struct UITree* tree,
    int32_t node,
    struct RS_Social const* friends,
    int row)
{
    char text[32] = "";
    bool const known = has_friend_list(friends) && row < friends->friend_count;
    int const world = known ? friends->friend_world[row] : 0;

    if( known && world <= 0 )
        snprintf(text, sizeof(text), "@red@Offline");
    else if( known )
        snprintf(
            text,
            sizeof(text),
            "%s@World-%d",
            world == friends->node_id ? "@gre" : "@yel",
            world - BEFORE_FIRST_WORLD);
    write_row(tree, node, text, known);
}

static void
write_ignored(
    struct UITree* tree,
    int32_t node,
    struct RS_Social const* friends,
    int row)
{
    bool const known = row < friends->ignore_count;

    write_row(tree, node, known ? friends->ignore_name[row] : "", known);
}

/* ---- the screen after a login ---- */

static void
format_days_ago(
    char* text,
    size_t size,
    int days,
    char const* today,
    char const* yesterday)
{
    if( days > 1 )
        snprintf(text, size, "%d days ago", days);
    else
        snprintf(text, size, "%s", days == 1 ? yesterday : today);
}

/* The address of this machine itself says nothing. */
static void
write_last_login(
    struct UITree* tree,
    int32_t node,
    struct RS_SessionWelcome const* said)
{
    uint32_t const from = (uint32_t)said->last_ip;
    char text[96] = "";
    char when[32];

    format_days_ago(when, sizeof(when), said->days_since_login, "earlier today", "yesterday");
    if( from == 0x7f000001u )
        snprintf(text, sizeof(text), "You last logged in %s.", when);
    else if( from != 0 )
        snprintf(
            text,
            sizeof(text),
            "You last logged in %s from: %u.%u.%u.%u",
            when,
            from >> 24,
            from >> 16 & 0xff,
            from >> 8 & 0xff,
            from & 0xff);
    write_text(tree, node, text);
}

static void
write_unread(
    struct UITree* tree,
    int32_t node,
    int unread)
{
    char text[48];

    snprintf(text, sizeof(text), "%d unread message%s", unread, unread == 1 ? "" : "s");
    write_text(tree, node, text);
    write_colour(tree, node, unread > 0 ? RS_CC_WELCOME_COLOUR_GREEN : RS_CC_WELCOME_COLOUR_YELLOW);
}

/* One paragraph of three rows, of three that there are. */
static void
write_recovery(
    struct UITree* tree,
    int32_t node,
    struct RS_SessionWelcome const* said,
    int row)
{
    static char const* const k_members[] = {
        "@yel@This is a non-members world: @whi@Since you are a member we",
        "@whi@recommend you use a members world instead. You may use",
        "@whi@this world but member benefits are unavailable whilst here.",
    };
    static char const* const k_never_set[] = {
        "You have not yet set any password recovery questions.",
        "We strongly recommend you do so now to secure your account.",
        "Do this from the 'account management' area on our front webpage",
    };
    static char const* const k_changed[] = {
        "",
        "If you do not remember making this change then cancel it immediately",
        "Do this from the 'account management' area on our front webpage",
    };
    char text[96];
    char when[32];

    if( said->days_since_recovery == RS_CC_RECOVERY_DAYS_SILENT )
        write_text(tree, node, said->member_warning == 1 ? k_members[row] : "");
    else if( said->days_since_recovery == RS_CC_RECOVERY_DAYS_NEVER_SET )
        write_text(tree, node, k_never_set[row]);
    else if( row > 0 )
        write_text(tree, node, k_changed[row]);
    else
    {
        format_days_ago(
            when, sizeof(when), said->days_since_recovery, "Earlier today", "Yesterday");
        snprintf(text, sizeof(text), "%s you changed your recovery questions", when);
        write_text(tree, node, text);
    }
}

/* ---- a report, and the design screen ---- */

static void
write_reported(
    struct UITree* tree,
    int32_t node,
    struct ClientComponentValues const* rows)
{
    char text[64];

    snprintf(text, sizeof(text), "%s%c", rows->report_name, rows->caret_visible ? '|' : ' ');
    write_text(tree, node, text);
}

static void
write_mute_option(
    struct UITree* tree,
    int32_t node,
    struct ClientComponentValues const* rows)
{
    write_colour(tree, node, rows->mute_selected ? RED : WHITE);
    write_text(
        tree,
        node,
        !rows->is_staff       ? ""
        : rows->mute_selected ? "Moderator option: Mute player for 48 hours: <lt>ON>"
                              : "Moderator option: Mute player for 48 hours: <lt>OFF>");
}

/* Both buttons have the same two pictures: the second is of the one that is chosen. */
static void
write_gender(
    struct Interface* ui,
    int32_t node,
    bool lit)
{
    struct UITree* const tree = ui->tree;
    struct UITreeArmRsGraphic const* graphic;

    if( UITree_CompType(tree, node) != UIELEM_RS_GRAPHIC )
        return;
    graphic = UITree_CompRsGraphic(tree, node);
    if( ui->gameframe.gender_sprites[0] <= 0 )
    {
        ui->gameframe.gender_sprites[0] = graphic->scene_id;
        ui->gameframe.gender_sprites[1] = graphic->scene_id_active;
    }
    if( ui->gameframe.gender_sprites[0] > 0 && ui->gameframe.gender_sprites[1] > 0 &&
        graphic->scene_id != ui->gameframe.gender_sprites[lit] )
        (void)UITree_SetGraphicAt(
            tree, node, ui->gameframe.gender_sprites[lit], graphic->atlas_index);
}

/* ---- */

static bool
is_in_range(
    int code,
    int first,
    int last)
{
    return code >= first && code <= last;
}

static void
write_component(
    struct Interface* ui,
    int32_t node,
    int code,
    struct ClientComponentValues const* rows)
{
    struct UITree* const tree = ui->tree;

    if( is_in_range(code, RS_CC_FRIENDS_START, RS_CC_FRIENDS_END) )
        write_friend(tree, node, rows->friends, code, code - RS_CC_FRIENDS_START);
    else if( is_in_range(code, RS_CC_FRIENDS2_START, RS_CC_FRIENDS2_END) )
        write_friend(tree, node, rows->friends, code, code - RS_CC_FRIENDS2_START + 100);
    else if( is_in_range(code, RS_CC_FRIENDS_UPDATE_START, RS_CC_FRIENDS_UPDATE_END) )
        write_world(tree, node, rows->friends, code - RS_CC_FRIENDS_UPDATE_START);
    else if( is_in_range(code, RS_CC_FRIENDS2_UPDATE_START, RS_CC_FRIENDS2_UPDATE_END) )
        write_world(tree, node, rows->friends, code - RS_CC_FRIENDS2_UPDATE_START + 100);
    else if( is_in_range(code, RS_CC_IGNORES_START, RS_CC_IGNORES_END) )
        write_ignored(tree, node, rows->friends, code - RS_CC_IGNORES_START);
    else if( is_in_range(code, RS_CC_RECOVERY1, RS_CC_RECOVERY3) )
        write_recovery(tree, node, rows->welcome, code - RS_CC_RECOVERY1);
    else
        switch( code )
        {
        case RS_CC_FRIENDS_SIZE:
            write_list_height(
                tree, node, has_friend_list(rows->friends) ? rows->friends->friend_count : 0);
            break;
        case RS_CC_IGNORES_SIZE:
            write_list_height(tree, node, rows->friends->ignore_count);
            break;
        case RS_CC_SWITCH_TO_MALE:
        case RS_CC_SWITCH_TO_FEMALE:
            write_gender(ui, node, (code == RS_CC_SWITCH_TO_FEMALE) == rows->is_woman);
            break;
        case RS_CC_MOD_MUTE:
            write_mute_option(tree, node, rows);
            break;
        case RS_CC_LAST_LOGIN_INFO:
        case RS_CC_LAST_LOGIN_INFO2:
            write_last_login(tree, node, rows->welcome);
            break;
        case RS_CC_UNREAD_MESSAGES:
            write_unread(tree, node, rows->welcome->unread_messages);
            break;
        case CODE_REPORTED:
            write_reported(tree, node, rows);
            break;
        default:
            break;
        }
}

bool
Interface_HasNewClientComponents(struct Interface const* ui)
{
    assert(ui);
    return ui->tree->client_code.count != ui->gameframe.client_component_count;
}

/* `code` 0: all of them. */
static void
write_components(
    struct Interface* ui,
    struct ClientComponentValues const* rows,
    int code)
{
    struct UITreeNodeSet const* const all = &ui->tree->client_code;

    for( int i = 0; i < all->count; i++ )
    {
        int const is = UITree_CompClientCode(ui->tree, all->slots[i]);

        if( code == 0 || is == code )
            write_component(ui, all->slots[i], is, rows);
    }
}

void
Interface_WriteClientComponents(
    struct Interface* ui,
    struct ClientComponentValues const* rows)
{
    assert(ui);
    assert(rows);
    ui->gameframe.client_component_count = ui->tree->client_code.count;
    write_components(ui, rows, 0);
}

void
Interface_WriteReportName(
    struct Interface* ui,
    struct ClientComponentValues const* rows)
{
    assert(ui);
    assert(rows);
    write_components(ui, rows, CODE_REPORTED);
}

int
Interface_GetClientCode(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_CompClientCode(ui->tree, node);
}

/* ---- */

bool
Interface_FindButtonVarp(
    struct Interface const* ui,
    int32_t node,
    bool toggles,
    struct ButtonVarp* varp)
{
    struct UITree const* const tree = ui->tree;
    int* const* const scripts = UITree_CompScripts(tree, node);

    assert(varp);
    if( UITree_CompScriptsCount(tree, node) <= 0 || !scripts[0] ||
        UITree_CompScriptsLengths(tree, node)[0] < 2 || scripts[0][0] != CS1_OP_PUSH_VARP )
        return false;
    *varp = (struct ButtonVarp){ .varp = scripts[0][1], .target = -1 };
    if( toggles )
        return true;
    if( UITree_CompComparatorCount(tree, node) <= 0 )
        return false;
    varp->target = UITree_CompScriptOperand(tree, node)[0];
    return true;
}
