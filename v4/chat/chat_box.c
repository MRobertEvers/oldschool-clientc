#include "chat/chat_box.h"

#include "input/torirs_input.h"
#include "input/torirs_keymap.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void
ChatBox_Clear(struct ChatBox* box)
{
    assert(box);
    memset(box, 0, sizeof(*box));
    box->changed = true;
}

void
ChatBox_Changed(struct ChatBox* box)
{
    assert(box);
    box->changed = true;
}

static bool
is_asking(struct RS_Chat const* chat)
{
    return chat->social_input_open || chat->dialog_input_open;
}

void
ChatBox_AskAmount(
    struct ChatBox* box,
    struct RS_Chat* chat)
{
    assert(box);
    assert(chat);
    chat->social_input_open = 0;
    chat->dialog_input_open = 1;
    chat->dialog_input[0] = '\0';
    box->changed = true;
}

void
ChatBox_AskName(
    struct ChatBox* box,
    struct RS_Chat* chat,
    enum RS_ChatSocialInput name_for,
    char const* words)
{
    assert(box);
    assert(chat);
    assert(words);
    chat->dialog_input_open = 0;
    chat->social_input_open = 1;
    box->writes_letter = false;
    chat->social_input_type = name_for;
    chat->social_input[0] = '\0';
    snprintf(chat->social_header, sizeof(chat->social_header), "%s", words);
    box->changed = true;
}

void
ChatBox_WriteLetter(
    struct ChatBox* box,
    struct RS_Chat* chat,
    char const* to)
{
    char words[RS_CHAT_SENDER_LEN + 32];

    assert(to);
    snprintf(words, sizeof(words), "Enter message to send to %s", to);
    ChatBox_AskName(box, chat, RS_CHAT_SOCIAL_NONE, words);
    box->writes_letter = true;
    box->letter[0] = '\0';
    snprintf(box->letter_to, sizeof(box->letter_to), "%s", to);
}

void
ChatBox_StopAsking(
    struct ChatBox* box,
    struct RS_Chat* chat)
{
    assert(box);
    assert(chat);
    box->changed |= chat->dialog_input_open != 0;
    chat->dialog_input_open = 0;
}

/* ---- a line is done ---- */

/* `line` begins with one of the words: it is taken away, and its number is the answer. -1: with
 * none. */
static int
take_word(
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
say(
    struct ChatRequest* to,
    struct ChatPlace const* place,
    char* line)
{
    static char const* const k_colours[] = { "yellow:", "red:",   "green:",  "cyan:",
                                             "purple:", "white:", "flash1:", "flash2:",
                                             "flash3:", "glow1:", "glow2:",  "glow3:" };
    int const colour = take_word(&line, k_colours, (int)(sizeof(k_colours) / sizeof(k_colours[0])));

    to->kind = CHAT_SAYS;
    to->colour = colour < 0 ? 0 : colour;
    to->effect = 1 + take_word(&line, place->effects, place->effect_count);
    snprintf(to->text, sizeof(to->text), "%s", line);
}

/* Enter. An empty line closes what was asked for, and says nothing. */
static void
finish_line(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct ChatPlace const* place)
{
    struct ChatRequest* const to = &box->request;
    char* line = chat->input;

    if( chat->social_input_open && box->writes_letter )
    {
        line = box->letter;
        to->kind = CHAT_LETTER;
        snprintf(to->to, sizeof(to->to), "%s", box->letter_to);
        chat->social_input_open = 0;
    }
    else if( chat->social_input_open )
    {
        line = chat->social_input;
        to->kind = CHAT_NAMES;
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
        box->has_keys = false;
        to->kind = CHAT_COMMAND;
    }
    box->asks = line[0] != '\0';
    if( to->kind != CHAT_COMMAND )
        snprintf(to->text, sizeof(to->text), "%s", line);
    else if( strncmp(line, "::", 2) == 0 )
        snprintf(to->text, sizeof(to->text), "%s", line + 2);
    else
        say(to, place, line);
    line[0] = '\0';
}

bool
ChatBox_NextRequest(
    struct ChatBox* box,
    struct ChatRequest* request)
{
    assert(box);
    assert(request);
    if( !box->asks )
        return false;
    box->asks = false;
    *request = box->request;
    return true;
}

/* ---- input ---- */

static bool
is_in(
    struct ChatPlace const* place,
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
    struct ChatPlace const* place,
    struct LibToriRS_Input* input,
    bool pressed)
{
    int const x = input->curr.mouse_x;
    int const y = input->curr.mouse_y;

    if( pressed && LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) &&
        box->has_keys != (is_in(place, x, y) && !place->covered) )
    {
        box->has_keys = !box->has_keys;
        box->changed = true;
    }
    if( pressed && !place->covered && LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
        box->changed |=
            RS_Chat_ScrollbarHeld(chat, filters, place->height, x - place->x, y - place->y) != 0;
    else
        RS_Chat_ScrollbarRelease(chat);
    if( input->curr.mouse_wheel_y != 0 && !place->covered && is_in(place, x, y) )
    {
        RS_Chat_Scroll(chat, filters, place->height, input->curr.mouse_wheel_y);
        box->changed = true;
    }
}

/* False: it is no key for it. */
static bool
type(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct LibToriRS_KeyEvent const* key)
{
    size_t const length = strlen(box->letter);

    if( !chat->social_input_open || !box->writes_letter )
        return RS_Chat_HandleKey(chat, NULL, key->key_typed, key->key_pressed) != 0;
    if( key->key_typed == TORIRS_OSRSKEY_BACKSPACE && length > 0 )
        box->letter[length - 1] = '\0';
    else if(
        key->key_typed == -1 && key->key_pressed >= ' ' && key->key_pressed <= 'z' &&
        length + 1 < sizeof(box->letter) )
    {
        box->letter[length] = (char)key->key_pressed;
        box->letter[length + 1] = '\0';
    }
    else
        return false;
    return true;
}

bool
ChatBox_HandleInput(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    struct LibToriRS_Input* input,
    bool pressed)
{
    bool own;

    assert(box);
    assert(chat);
    assert(filters);
    assert(place);
    assert(input);
    handle_pointer(box, chat, filters, place, input, pressed);
    if( place->takes_no_line && !is_asking(chat) )
        return false;
    own = box->has_keys || is_asking(chat);
    for( int i = 0; i < input->key_event_count; i++ )
    {
        int const key = input->key_events[i].key_typed;

        if( key == TORIRS_OSRSKEY_ESCAPE )
            box->has_keys = false;
        else if( key == TORIRS_OSRSKEY_ENTER && !box->has_keys && !is_asking(chat) )
            box->has_keys = own = true;
        else if( key == TORIRS_OSRSKEY_ENTER )
            finish_line(box, chat, place);
        else if( !box->has_keys && !is_asking(chat) )
            continue;
        else if( !type(box, chat, &input->key_events[i]) )
            continue;
        box->changed = true;
    }
    return own;
}

/* ---- what is drawn ---- */

void
Chat_WriteSentence(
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

void
Chat_WritePlain(
    char const* text,
    char* shown,
    size_t size)
{
    size_t length = 0;

    assert(text);
    assert(shown);
    assert(size > 0);
    for( ; *text; text++ )
    {
        char const letter[2] = { *text };
        char const* const piece = *text == '<' ? "<lt>" : letter;
        size_t const more = strlen(piece);

        if( length + more >= size )
            break;
        memcpy(shown + length, piece, more);
        length += more;
    }
    shown[length] = '\0';
}

/* What is typed is the last piece of its line. */
static void
write_typed_plain(struct UIChatViewLine* line)
{
    char plain[UI_CHATVIEW_TEXT_LEN];
    struct UIChatViewSpan* const typed = &line->spans[line->span_count - 1];

    assert(line->span_count > 0);
    Chat_WritePlain(typed->text, plain, sizeof(plain));
    snprintf(typed->text, sizeof(typed->text), "%s", plain);
}

bool
ChatBox_FindSpeaker(
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    int x,
    int y,
    char name[RS_CHAT_SENDER_LEN],
    int* type)
{
    assert(chat);
    assert(filters);
    assert(place);
    assert(name);
    assert(type);
    return is_in(place, x, y) && !place->covered && !is_asking(chat) &&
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
ChatBox_MakeView(
    struct ChatBox* box,
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    struct UITreeHost const* measure)
{
    assert(box);
    assert(chat);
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
        place->covered,
        box->has_keys || is_asking(chat),
        place->prompt,
        &box->view);
    if( chat->social_input_open && box->writes_letter )
        snprintf(
            box->view.center_lines[1].spans[0].text,
            sizeof(box->view.center_lines[1].spans[0].text),
            "%s*",
            box->letter);
    if( box->view.has_input_line )
        write_typed_plain(&box->view.input_line);
    if( box->view.centered && is_asking(chat) )
        write_typed_plain(&box->view.center_lines[1]);
    return &box->view;
}
