#include "game/old_letters.h"

#include "game/chat_changes.h"
#include "game/client_sprites.h"
#include "game/core.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "overlays/overlays.h"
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
    LETTERS = 5,
    LEFT = 4,
    LOWEST = 329, /* its baseline */
    ROW = 13,
    ABOVE = 10, /* of a row, over its baseline */
    BELOW = 3,
    CLICKED_MORE = 25, /* right of its text */
    CLICKED_MOST = 450,
    CYCLES_A_SECOND = 50,
    CYAN = 0xffff,
    BLACK = 0
};

struct Letter
{
    struct RS_ChatMessage const* said;
    int baseline;
};

bool
GameCore_SplitsLetters(struct GameCore const* core)
{
    assert(core);
    return Interface_HasFrame(core->interface) && core->client_varps.split_letters;
}

static bool
is_letter(int type)
{
    return type == RS_CHAT_TYPE_PRIVATE_FROM || type == RS_CHAT_TYPE_PRIVATE_FROM_MOD ||
           type == RS_CHAT_TYPE_PRIVATE_SYSTEM || type == RS_CHAT_TYPE_PRIVATE_TO;
}

/* The next one that is seen, from the newest on. `at`, `row`: where it was, 0 at first. */
static bool
next_letter(
    struct GameCore const* core,
    int* at,
    int* row,
    struct Letter* out)
{
    struct RS_ChatFilters const filters = GameCore_ChatFilters(core);
    bool const reboots = RS_SessionInfo_RebootTimerText(
                             &Session_Records(core->session)->info, CYCLES_A_SECOND) != NULL;

    while( *at < core->chat.message_count && *row < LETTERS - reboots )
    {
        struct RS_ChatMessage const* const said = &core->chat.messages[(*at)++];

        if( !is_letter(said->type) || !RS_Chat_MessagePasses(&filters, said) )
            continue;
        *out = (struct Letter){ said, LOWEST - (*row + reboots) * ROW };
        (*row)++;
        return true;
    }
    return false;
}

/* What stands before the text. */
static void
write_head(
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
put(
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
font_of(
    struct GameCore* core,
    int* id)
{
    int const name = Revision_FindFont(core->revision, "p12");
    union SceneData const* data;

    *id = name >= 0 ? GameCore_LoadFont(core, name) : 0;
    data = *id ? Scene_Get(core->scene, *id) : NULL;
    return data ? data->font : NULL;
}

void
GameCore_PaintLetters(struct GameCore* core)
{
    struct UITreeEmitDesc const* const world = &core->picture.view;
    struct Letter letter;
    struct ToriDraw_Font* font;
    int at = 0;
    int row = 0;
    int id;

    if( !GameCore_SplitsLetters(core) || !(font = font_of(core, &id)) )
        return;
    while( next_letter(core, &at, &row, &letter) )
    {
        char head[RS_CHAT_SENDER_LEN + 16];
        int x = world->x + LEFT;

        write_head(letter.said, head, sizeof(head));
        if( head[0] )
            x = put(core, id, font, x, world->y + letter.baseline, head);
        (void)put(core, id, font, x, world->y + letter.baseline, letter.said->text);
    }
}

bool
GameCore_FindWriter(
    struct GameCore* core,
    int x,
    int y,
    char* name)
{
    struct UITreeEmitDesc const* const world = &core->picture.view;
    struct Letter letter;
    struct ToriDraw_Font* font;
    int at = 0;
    int row = 0;
    int id;

    assert(name);
    x -= world->x;
    y -= world->y;
    if( !GameCore_SplitsLetters(core) || x <= 0 || !(font = font_of(core, &id)) )
        return false;
    while( next_letter(core, &at, &row, &letter) )
    {
        char head[RS_CHAT_SENDER_LEN + 16];
        int width;

        if( (letter.said->type != RS_CHAT_TYPE_PRIVATE_FROM &&
             letter.said->type != RS_CHAT_TYPE_PRIVATE_FROM_MOD) ||
            y <= letter.baseline - ABOVE || y > letter.baseline + BELOW )
            continue;
        write_head(letter.said, head, sizeof(head));
        width = ToriDraw2D_MeasureString(font, head) +
                ToriDraw2D_MeasureString(font, letter.said->text) + CLICKED_MORE;
        if( x >= (width < CLICKED_MOST ? width : CLICKED_MOST) )
            return false;
        snprintf(name, RS_CHAT_SENDER_LEN, "%s", letter.said->sender);
        return true;
    }
    return false;
}
