/* "Press Enter to chat" (chat/enter_to_chat.h) in the game: where the line is, and when its keys
 * are read (chat_changes.h). */
#include "chat/enter_to_chat.h"
#include "game/chat_changes.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/plugin_changes.h"
#include "game/varc_ids.h"
#include "interface/component_roles.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/pointer_input.h"
#include "playerdata/variables.h"

#include <assert.h>

/* -1: nothing is to be done here. It is a desktop, or the client writes the chat box itself (2004),
 * or a dialogue is in its place, whose digits and space are its own. */
static int32_t
find_chat_line(struct GameCore* core)
{
    int32_t node;

    if( !core->features.keeps_function_keys || GameCore_Is2004Interface(core) )
        return -1;
    node = Interface_FindRegion(core->interface, "chat_input");
    return node >= 0 && Interface_IsNodeShown(core->interface, node) ? node : -1;
}

static void
set_chat_line_open(
    struct GameCore* core,
    int32_t node,
    bool is_open)
{
    char const* const covered =
        UIChatLine_CoveredText(&core->enter_to_chat.line, Interface_GetText(core->interface, node));

    if( is_open && covered )
        Interface_SetText(core->interface, node, covered);
    EnterToChat_SetOpen(&core->enter_to_chat, is_open);
}

bool
GameCore_IsTextFieldFocused(struct GameCore const* core)
{
    int const varc = varc_ids_for_revision(0)->interface_input_active; /* one for all */

    assert(core);
    /* A search field of the cache's scripts says so in a varc; a newer kind is known to the
     * tree. */
    return (varc >= 0 && PlayerData_GetVarc(core->player_data, varc) == 1) ||
           Interface_GetFocusedTextField(core->interface) >= 0 || GameCore_IsTypingToPlugins(core);
}

void
GameCore_TranslateKeysBesideChat(struct GameCore* core)
{
    struct LibToriRS_Input* const input = core->device.input;
    int32_t const node = find_chat_line(core);
    bool const was_open = UIChatLine_Open(&core->enter_to_chat.line) != 0;
    bool is_open;

    if( node < 0 || GameCore_IsTextFieldFocused(core) )
        return;
    if( !was_open && LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) &&
        !core->pointer.interaction.minimenu.visible &&
        Interface_IsPointInNode(core->interface, node, input->curr.mouse_x, input->curr.mouse_y) )
        set_chat_line_open(core, node, true);
    is_open = EnterToChat_TranslateKeys(&core->enter_to_chat, input);
    if( is_open != (UIChatLine_Open(&core->enter_to_chat.line) != 0) )
        set_chat_line_open(core, node, is_open);
}

/* A script writes the line each time that anything in it changes. */
void
GameCore_CoverClosedChatLine(struct GameCore* core)
{
    struct EnterToChat* const chat = &core->enter_to_chat;
    int32_t node;
    char const* prompt;

    if( UIChatLine_Open(&chat->line) || chat->covered_at_run == core->scripts.run_count )
        return;
    node = find_chat_line(core);
    if( node < 0 )
        return;
    chat->covered_at_run = core->scripts.run_count;
    prompt = UIChatLine_Cover(&chat->line, Interface_GetText(core->interface, node));
    if( prompt )
        Interface_SetText(core->interface, node, prompt);
}
