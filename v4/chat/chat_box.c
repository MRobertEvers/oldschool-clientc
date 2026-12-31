#include "chat/chat_box.h"

#include "input/torirs_input.h"
#include "input/torirs_keymap.h"
#include "revision/text_markup.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void
ChatBox_Init(
    struct ChatBox* box,
    char const* player_name)
{
    assert(box);
    memset(box, 0, sizeof(*box));
    RS_Chat_Init(&box->lines, player_name);
    box->changed = true;
}

void
ChatBox_Free(struct ChatBox* box)
{
    if( box )
        RS_Chat_Free(&box->lines);
}

void
ChatBox_AddLine(
    struct ChatBox* box,
    int type,
    char const* shplayer_name,
    char const* sender,
    char const* text,
    int cycle)
{
    assert(box);
    RS_Chat_AddMessage(&box->lines, type, shplayer_name, sender, text, cycle);
    box->changed = true;
}

void
ChatBox_ForgetLines(struct ChatBox* box)
{
    assert(box);
    RS_Chat_Free(&box->lines);
    box->lines.message_count = 0;
    box->changed = true;
}

void
ChatBox_SetPlayerName(
    struct ChatBox* box,
    char const* name)
{
    assert(box);
    assert(name);
    snprintf(box->lines.username, sizeof(box->lines.username), "%s", name);
    box->changed = true;
}

void
ChatBox_MarkChanged(struct ChatBox* box)
{
    assert(box);
    box->changed = true;
}

static bool
is_prompt_open(struct RS_Chat const* chat)
{
    return chat->social_input_open || chat->dialog_input_open;
}

void
ChatBox_OpenAmountPrompt(struct ChatBox* box)
{
    struct RS_Chat* const chat = &box->lines;

    assert(box);
    chat->social_input_open = 0;
    chat->dialog_input_open = 1;
    chat->dialog_input[0] = '\0';
    box->changed = true;
}

void
ChatBox_OpenNamePrompt(
    struct ChatBox* box,
    enum RS_ChatSocialInput name_for,
    char const* words)
{
    struct RS_Chat* const chat = &box->lines;

    assert(box);
    assert(words);
    chat->dialog_input_open = 0;
    chat->social_input_open = 1;
    box->writes_message = false;
    chat->social_input_type = name_for;
    chat->social_input[0] = '\0';
    snprintf(chat->social_header, sizeof(chat->social_header), "%s", words);
    box->changed = true;
}

void
ChatBox_OpenMessagePrompt(
    struct ChatBox* box,
    char const* to)
{
    char words[RS_CHAT_SENDER_LEN + 32];

    assert(to);
    snprintf(words, sizeof(words), "Enter message to send to %s", to);
    ChatBox_OpenNamePrompt(box, RS_CHAT_SOCIAL_NONE, words);
    box->writes_message = true;
    box->message[0] = '\0';
    snprintf(box->message_to, sizeof(box->message_to), "%s", to);
}

void
ChatBox_CloseAmountPrompt(struct ChatBox* box)
{
    struct RS_Chat* const chat = &box->lines;

    assert(box);
    box->changed |= chat->dialog_input_open != 0;
    chat->dialog_input_open = 0;
}

/* ---- a line is done ---- */

/* `line` begins with one of the words: it is taken away, and its number is the answer. -1: with
 * none. */
static int
strip_prefix(
    char** line,
    char const* const* words,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( strncasecmp(*line, words[i], strlen(words[i])) == 0 )
        {
            *line += strlen(words[i]);
            return i;
        }
    return -1;
}

static void
make_public_chat(
    struct ChatRequest* to,
    struct ChatBoxLayout const* place,
    char* line)
{
    static char const* const k_colours[] = { "yellow:", "red:",   "green:",  "cyan:",
                                             "purple:", "white:", "flash1:", "flash2:",
                                             "flash3:", "glow1:", "glow2:",  "glow3:" };
    int const colour =
        strip_prefix(&line, k_colours, (int)(sizeof(k_colours) / sizeof(k_colours[0])));

    to->kind = CHAT_PUBLIC;
    to->colour = colour < 0 ? 0 : colour;
    to->effect = 1 + strip_prefix(&line, place->effects, place->effect_count);
    snprintf(to->text, sizeof(to->text), "%s", line);
}

/* Enter. An empty line closes what was asked for, and says nothing. */
static void
submit_line(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct ChatBoxLayout const* place)
{
    struct ChatRequest* const to = &box->request;
    char* line = chat->input;

    if( chat->social_input_open && box->writes_message )
    {
        line = box->message;
        to->kind = CHAT_PRIVATE_MESSAGE;
        snprintf(to->to, sizeof(to->to), "%s", box->message_to);
        chat->social_input_open = 0;
    }
    else if( chat->social_input_open )
    {
        line = chat->social_input;
        to->kind = CHAT_NAME;
        to->name_for = chat->social_input_type;
        chat->social_input_open = 0;
    }
    else if( chat->dialog_input_open )
    {
        line = chat->dialog_input;
        to->kind = CHAT_AMOUNT;
        chat->dialog_input_open = 0;
    }
    else
    {
        box->has_focus = false;
        to->kind = CHAT_COMMAND;
    }
    box->has_request = line[0] != '\0';
    if( to->kind != CHAT_COMMAND )
        snprintf(to->text, sizeof(to->text), "%s", line);
    else if( strncmp(line, "::", 2) == 0 )
        snprintf(to->text, sizeof(to->text), "%s", line + 2);
    else
        make_public_chat(to, place, line);
    line[0] = '\0';
}

bool
ChatBox_TakeRequest(
    struct ChatBox* box,
    struct ChatRequest* request)
{
    assert(box);
    assert(request);
    if( !box->has_request )
        return false;
    box->has_request = false;
    *request = box->request;
    return true;
}

/* ---- input ---- */

static bool
is_inside_chat(
    struct ChatBoxLayout const* place,
    int x,
    int y)
{
    return x >= place->x && x < place->x + place->width && y >= place->y &&
           y < place->y + place->height;
}

static void
handle_pointer(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct LibToriRS_Input* input,
    bool pressed)
{
    int const x = input->curr.mouse_x;
    int const y = input->curr.mouse_y;

    if( pressed && LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) &&
        box->has_focus != (is_inside_chat(place, x, y) && !place->is_covered) )
    {
        box->has_focus = !box->has_focus;
        box->changed = true;
    }
    if( pressed && !place->is_covered && LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
        box->changed |=
            RS_Chat_ScrollbarHeld(chat, filters, place->height, x - place->x, y - place->y) != 0;
    else
        RS_Chat_ScrollbarRelease(chat);
    if( input->curr.mouse_wheel_y != 0 && !place->is_covered && is_inside_chat(place, x, y) )
    {
        RS_Chat_Scroll(chat, filters, place->height, input->curr.mouse_wheel_y);
        box->changed = true;
    }
}

/* False: it is no key for it. */
static bool
handle_key(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct LibToriRS_KeyEvent const* key)
{
    size_t const length = strlen(box->message);

    if( !chat->social_input_open || !box->writes_message )
        return RS_Chat_HandleKey(chat, NULL, key->key_typed, key->key_pressed) != 0;
    if( key->key_typed == TORIRS_OSRSKEY_BACKSPACE && length > 0 )
        box->message[length - 1] = '\0';
    else if(
        key->key_typed == -1 && key->key_pressed >= ' ' && key->key_pressed <= 'z' &&
        length + 1 < sizeof(box->message) )
    {
        box->message[length] = (char)key->key_pressed;
        box->message[length + 1] = '\0';
    }
    else
        return false;
    return true;
}

bool
ChatBox_HandleInput(
    struct ChatBox* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct LibToriRS_Input* input,
    bool pressed)
{
    struct RS_Chat* const chat = &box->lines;
    bool own;

    assert(box);
    assert(filters);
    assert(place);
    assert(input);
    handle_pointer(box, chat, filters, place, input, pressed);
    if( place->input_blocked && !is_prompt_open(chat) )
        return false;
    own = box->has_focus || is_prompt_open(chat);
    for( int i = 0; i < input->key_event_count; i++ )
    {
        int const key = input->key_events[i].key_typed;

        if( key == TORIRS_OSRSKEY_ESCAPE )
            box->has_focus = false;
        else if( key == TORIRS_OSRSKEY_ENTER && !box->has_focus && !is_prompt_open(chat) )
            box->has_focus = own = true;
        else if( key == TORIRS_OSRSKEY_ENTER )
            submit_line(box, chat, place);
        else if( !box->has_focus && !is_prompt_open(chat) )
            continue;
        else if( !handle_key(box, chat, &input->key_events[i]) )
            continue;
        box->changed = true;
    }
    return own;
}

/* ---- what is drawn ---- */

void
Chat_FormatSentenceCase(
    char const* said,
    char const* ends,
    char* shown,
    size_t size)
{
    bool begins = true;
    size_t i = 0;

    assert(said);
    assert(ends);
    assert(shown);
    assert(size > 0);
    for( ; said[i] && i + 1 < size; i++ )
    {
        int const letter = tolower((unsigned char)said[i]);

        shown[i] = (char)(begins ? toupper(letter) : letter);
        begins = strchr(ends, letter) || (begins && !islower(letter));
    }
    shown[i] = '\0';
}

/* What is typed is the last piece of its line. */
static void
escape_typed_text(struct UIChatViewLine* line)
{
    char plain[UI_CHATVIEW_TEXT_LEN];
    struct UIChatViewSpan* const typed = &line->spans[line->span_count - 1];

    assert(line->span_count > 0);
    TextMarkup_EscapeAll(typed->text, plain, sizeof(plain));
    snprintf(typed->text, sizeof(typed->text), "%s", plain);
}

bool
ChatBox_FindSpeaker(
    struct ChatBox const* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    int x,
    int y,
    char name[RS_CHAT_SENDER_LEN],
    int* type)
{
    struct RS_Chat const* const chat = &box->lines;

    assert(box);
    assert(filters);
    assert(place);
    assert(name);
    assert(type);
    return is_inside_chat(place, x, y) && !place->is_covered && !is_prompt_open(chat) &&
           RS_Chat_LineAt(
               chat,
               filters,
               place->height,
               x - place->x,
               y - place->y,
               name,
               RS_CHAT_SENDER_LEN,
               type);
}

struct UIChatView const*
ChatBox_BuildView(
    struct ChatBox* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct UITreeHost const* measure)
{
    struct RS_Chat const* const chat = &box->lines;

    assert(box);
    assert(filters);
    assert(place);
    if( !box->changed )
        return &box->view;
    box->changed = false;
    RS_Chat_BuildView(
        chat,
        filters,
        measure,
        place->font,
        place->height,
        place->is_covered,
        box->has_focus || is_prompt_open(chat),
        place->prompt,
        &box->view);
    if( chat->social_input_open && box->writes_message )
        snprintf(
            box->view.center_lines[1].spans[0].text,
            sizeof(box->view.center_lines[1].spans[0].text),
            "%s*",
            box->message);
    if( box->view.has_input_line )
        escape_typed_text(&box->view.input_line);
    if( box->view.centered && is_prompt_open(chat) )
        escape_typed_text(&box->view.center_lines[1]);
    return &box->view;
}
