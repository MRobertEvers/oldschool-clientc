#include "game/private_messages_2004.h"

#include "game/chat_changes.h"
#include "game/client_sprites.h"
#include "game/core.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "overlays/overlays.h"
#include "playerdata/settings_2004.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "toridraw_font.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The newest is the lowest. All from the world's upper left corner. */
enum
{
    MAX_VISIBLE_MESSAGES = 5,
    LEFT = 4,
    LOWEST = 329, /* its baseline */
    ROW = 13,
    ABOVE = 10, /* of a row, over its baseline */
    BELOW = 3,
    CLICK_MARGIN_RIGHT = 25, /* right of its text */
    CLICK_MAX_WIDTH = 450,
    CYCLES_A_SECOND = 50,
    CYAN = 0xffff,
    BLACK = 0
};

struct PrivateMessageRow
{
    struct RS_ChatMessage const* message;
    int baseline;
};

bool
GameCore_HasSplitPrivateChat(struct GameCore const* core)
{
    assert(core);
    return Interface_HasGameframe(core->interface) &&
           PlayerData_GetSettings2004(core->player_data)->split_private_chat;
}

static bool
is_private_message(int type)
{
    return type == RS_CHAT_TYPE_PRIVATE_FROM || type == RS_CHAT_TYPE_PRIVATE_FROM_MOD ||
           type == RS_CHAT_TYPE_PRIVATE_SYSTEM || type == RS_CHAT_TYPE_PRIVATE_TO;
}

/* The next one that is seen, from the newest on. `at`, `row`: where it was, 0 at first. */
static bool
next_visible_message(
    struct GameCore const* core,
    int* at,
    int* row,
    struct PrivateMessageRow* out)
{
    struct RS_ChatFilters const filters = GameCore_GetChatFilters(core);
    bool const reboots = RS_SessionInfo_RebootTimerText(
                             &Session_GetServerInfo(core->session)->info, CYCLES_A_SECOND) != NULL;

    while( *at < core->chat_box.lines.message_count && *row < MAX_VISIBLE_MESSAGES - reboots )
    {
        struct RS_ChatMessage const* const said = &core->chat_box.lines.messages[(*at)++];

        if( !is_private_message(said->type) || !RS_Chat_MessagePasses(&filters, said) )
            continue;
        *out = (struct PrivateMessageRow){ said, LOWEST - (*row + reboots) * ROW };
        (*row)++;
        return true;
    }
    return false;
}

/* What stands before the text. */
static void
write_message_prefix(
    struct RS_ChatMessage const* said,
    char* head,
    size_t size)
{
    head[0] = '\0';
    if( said->type == RS_CHAT_TYPE_PRIVATE_TO )
        snprintf(head, size, "To %s: ", said->sender);
    else if( said->type != RS_CHAT_TYPE_PRIVATE_SYSTEM )
        snprintf(head, size, "From %s: ", said->sender);
}

/* `x`: its left edge; an overlay is placed by its middle. */
static int
add_shadowed_text(
    struct GameCore* core,
    int id,
    struct ToriDraw_Font* font,
    int x,
    int y,
    char const* text)
{
    int const width = ToriDraw2D_MeasureString(font, text);

    for( int under = 1; under >= 0; under-- )
    {
        struct UITreeEntityOverlay item = {
            .kind = UITREE_ENTITY_OVERLAY_TEXT,
            .x = x + width / 2,
            .y = y - 1 + under,
            .font_id = id,
            .color = under ? BLACK : CYAN,
        };

        snprintf(item.text, sizeof(item.text), "%s", text);
        Overlays_AddOnTop(&core->overlays, &item);
    }
    return x + width;
}

static struct ToriDraw_Font*
get_message_font(
    struct GameCore* core,
    int* id)
{
    int const name = Revision_FindFont(core->revision, "p12");
    union SceneData const* data;

    *id = name >= 0 ? GameCore_LoadFont(core, name) : 0;
    data = *id ? Scene_GetAsset(core->scene, *id) : NULL;
    return data ? data->font : NULL;
}

void
GameCore_PaintPrivateMessages(struct GameCore* core)
{
    struct UITreeEmitDesc const* const world = &core->picture.world_entry;
    struct PrivateMessageRow letter;
    struct ToriDraw_Font* font;
    int at = 0;
    int row = 0;
    int id;

    if( !GameCore_HasSplitPrivateChat(core) || !(font = get_message_font(core, &id)) )
        return;
    while( next_visible_message(core, &at, &row, &letter) )
    {
        char head[RS_CHAT_SENDER_LEN + 16];
        int x = world->x + LEFT;

        write_message_prefix(letter.message, head, sizeof(head));
        if( head[0] )
            x = add_shadowed_text(core, id, font, x, world->y + letter.baseline, head);
        (void)add_shadowed_text(
            core, id, font, x, world->y + letter.baseline, letter.message->text);
    }
}

bool
GameCore_FindMessageSender(
    struct GameCore* core,
    int x,
    int y,
    char* name)
{
    struct UITreeEmitDesc const* const world = &core->picture.world_entry;
    struct PrivateMessageRow letter;
    struct ToriDraw_Font* font;
    int at = 0;
    int row = 0;
    int id;

    assert(name);
    x -= world->x;
    y -= world->y;
    if( !GameCore_HasSplitPrivateChat(core) || x <= 0 || !(font = get_message_font(core, &id)) )
        return false;
    while( next_visible_message(core, &at, &row, &letter) )
    {
        char head[RS_CHAT_SENDER_LEN + 16];
        int width;

        if( (letter.message->type != RS_CHAT_TYPE_PRIVATE_FROM &&
             letter.message->type != RS_CHAT_TYPE_PRIVATE_FROM_MOD) ||
            y <= letter.baseline - ABOVE || y > letter.baseline + BELOW )
            continue;
        write_message_prefix(letter.message, head, sizeof(head));
        width = ToriDraw2D_MeasureString(font, head) +
                ToriDraw2D_MeasureString(font, letter.message->text) + CLICK_MARGIN_RIGHT;
        if( x >= (width < CLICK_MAX_WIDTH ? width : CLICK_MAX_WIDTH) )
            return false;
        snprintf(name, RS_CHAT_SENDER_LEN, "%s", letter.message->sender);
        return true;
    }
    return false;
}
