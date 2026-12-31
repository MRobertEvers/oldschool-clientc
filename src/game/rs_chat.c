#include "rs_chat.h"
#include "mem/torirs_mem.h"

#include "rs_social.h"
#include "input/torirs_keymap.h"
#include "ui/uitree_host.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Reference palette (Colour.*). */
enum
{
    CHAT_COLOR_BLACK = 0x000000,
    CHAT_COLOR_BLUE = 0x0000FF,
    CHAT_COLOR_DARKBLUE = 0x000080,
    CHAT_COLOR_DARKRED = 0x800000,
    CHAT_COLOR_TRADE = 0x800080,
    CHAT_COLOR_DUEL = 0x7E3200,
    /* Not a reference colour: the unfocused prompt, muted against the
     * chatbox's tan so it reads as chrome rather than as a message. The
     * WORDING is the profile's (revconfig `prompt=`, @see RS_Chat_BuildView);
     * the colour stays here because the span api carries a plain int and no
     * markup parser sits between the ini and this file. */
    CHAT_COLOR_PROMPT = 0x4A443A,
};

void
RS_Chat_Init(struct RS_Chat* chat, char const* username)
{
    assert(chat);
    memset(chat, 0, sizeof(*chat));
    snprintf(chat->username, sizeof(chat->username), "%s", username ? username : "Player");
}

void
RS_Chat_SetEventSink(struct RS_Chat* chat, struct RS_EventSink sink)
{
    assert(chat);
    assert(sink.ring);
    chat->events = sink;
}

/*
 * Push one node onto its type's ring and onto the global order.
 *
 * The ring recycles rather than allocates once it is full, which is the
 * reference's own shape (class55.method1052 takes line 99 back and shifts):
 * a client that runs for an hour reaches steady state and stops touching the
 * allocator entirely.
 */
static struct RS_ChatNode*
chat_ring_push(
    struct RS_Chat* chat,
    int type)
{
    struct RS_ChatTypeRing* ring;
    struct RS_ChatNode* node;
    int i;

    assert(chat);
    assert(type >= 0 && type < RS_CHAT_TYPE_MAX);

    if( !chat->rings[type] )
    {
        chat->rings[type] = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*chat->rings[type]));
        assert(chat->rings[type]);
    }
    ring = chat->rings[type];

    if( ring->count == RS_CHAT_TYPE_LINES )
    {
        /* Recycle the oldest of this type: unlink it from the global order
         * first, or the list keeps a node the ring is about to overwrite. */
        node = ring->lines[RS_CHAT_TYPE_LINES - 1];
        assert(node);
        if( node->newer )
            node->newer->older = node->older;
        else
            chat->newest = node->older;
        if( node->older )
            node->older->newer = node->newer;
        else
            chat->oldest = node->newer;
        if( chat->uid_memo == node )
            chat->uid_memo = NULL;
    }
    else
    {
        node = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*node));
        assert(node);
        ring->count++;
    }

    for( i = ring->count - 1; i > 0; i-- )
        ring->lines[i] = ring->lines[i - 1];
    ring->lines[0] = node;

    memset(node, 0, sizeof(*node));
    node->older = chat->newest;
    if( chat->newest )
        chat->newest->newer = node;
    else
        chat->oldest = node;
    chat->newest = node;
    return node;
}

void
RS_Chat_AddMessage(
    struct RS_Chat* chat,
    int type,
    char const* name,
    char const* sender,
    char const* text,
    int clock)
{
    struct RS_ChatNode* node;
    int serial;

    assert(chat);
    assert(type >= 0);
    assert(type < RS_CHAT_TYPE_MAX);

    serial = ++chat->next_message_serial;

    if( chat->message_count < RS_CHAT_MESSAGE_MAX )
        chat->message_count++;
    memmove(
        &chat->messages[1],
        &chat->messages[0],
        (size_t)(chat->message_count - 1) * sizeof(struct RS_ChatMessage));
    memset(&chat->messages[0], 0, sizeof(chat->messages[0]));
    chat->messages[0].type = type;
    chat->messages[0].serial = serial;
    if( name )
        snprintf(chat->messages[0].sender, sizeof(chat->messages[0].sender), "%s", name);
    if( text )
        snprintf(chat->messages[0].text, sizeof(chat->messages[0].text), "%s", text);

    node = chat_ring_push(chat, type);
    node->uid = chat->next_uid++;
    node->clock = clock;
    node->type = type;
    if( name )
        snprintf(node->name, sizeof(node->name), "%s", name);
    if( sender )
        snprintf(node->sender, sizeof(node->sender), "%s", sender);
    if( text )
        snprintf(node->text, sizeof(node->text), "%s", text);

    /* DRIVE_STAMP: chat_message -- a=type b=message serial.
     * HERE and not App_NotifyChatMessage, which misses clan chat and the
     * synthetic logout line: this is the one choke point every insertion
     * (rs_gameproto_exec.c, RS_CS2Host_ChatAdd, a clan-chat line) passes
     * through. `events` is unbound for a bare unit-test RS_Chat -- a
     * legitimate topology, not a contract violation, so the stamp is
     * skipped rather than asserted. */
    if( chat->events.ring )
        RS_EventSink_Stamp(&chat->events, RS_EVENT_CHAT_MESSAGE, type, serial, 0, 0);
}

/* deob class278: (index, field3451 image, field3430 staff, field3449
 * ignorable), in index order. */
static struct
{
    int image;
    int ignorable;
    int staff;
} const k_chat_crowns[] = {
    { -1, 1, 0 }, { 0, 1, 1 },  { 1, 0, 1 },  { 2, 1, 0 },  { 3, 1, 0 },  { 10, 1, 0 },
    { 22, 1, 0 }, { 41, 1, 0 }, { 42, 1, 0 }, { 43, 1, 0 }, { 44, 1, 0 }, { 45, 1, 0 },
    { 46, 1, 0 }, { 47, 1, 0 }, { 48, 1, 0 }, { 49, 1, 0 }, { 52, 1, 0 },
};

int
RS_Chat_CrownIsStaff(int crown)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));

    if( crown < 0 || crown >= count )
        return 0;
    return k_chat_crowns[crown].staff;
}

int
RS_Chat_InTutorialArea(
    int world_x,
    int world_z)
{
    int inside = 0;

    /* deob Statics.method6894, in its order: the island, the cave under it,
     * and then the mainland corner the island's box overlaps is taken out. */
    if( world_x >= 3053 && world_x <= 3156 && world_z >= 3056 && world_z <= 3136 )
        inside = 1;
    if( world_x >= 3072 && world_x <= 3118 && world_z >= 9492 && world_z <= 9535 )
        inside = 1;
    if( inside && world_x >= 3139 && world_x <= 3199 && world_z >= 3008 && world_z <= 3062 )
        inside = 0;
    return inside;
}

int
RS_Chat_CrownImage(
    int crown,
    int* out_ignorable)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));

    if( out_ignorable )
        *out_ignorable = 1;
    if( crown < 0 || crown >= count )
        return -1;
    if( out_ignorable )
        *out_ignorable = k_chat_crowns[crown].ignorable;
    return k_chat_crowns[crown].image;
}

void
RS_Chat_CrownedName(
    int crown,
    char const* name,
    char* out,
    size_t cap)
{
    int const image = RS_Chat_CrownImage(crown, NULL);

    assert(name);
    assert(out);
    assert(cap > 0);
    if( image >= 0 )
        snprintf(out, cap, "<img=%d>%s", image, name);
    else
        snprintf(out, cap, "%s", name);
}

int
RS_Chat_PublicType(
    int crown,
    int autotyper)
{
    if( RS_Chat_CrownIsStaff(crown) )
        return autotyper ? 91 : RS_CHAT_TYPE_PUBLIC_MOD;
    return autotyper ? 90 : RS_CHAT_TYPE_PUBLIC;
}

/* Java's Character tests over the cp1252 bytes a line is made of: ASCII, the
 * Latin-1 letters, and cp1252's own S/Z/OE/Y-diaeresis pairs and f-hook. */
static int
cp1252_is_upper(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) || c == 0x8a || c == 0x8c ||
           c == 0x8e || c == 0x9f;
}

static int
cp1252_is_lower(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 0xdf && c != 0xf7) || c == 0x9a || c == 0x9c || c == 0x9e ||
           c == 0x83 || c == 0xb5;
}

static int
cp1252_is_letter(unsigned char c)
{
    return cp1252_is_upper(c) || cp1252_is_lower(c) || c == 0xaa || c == 0xba;
}

static unsigned char
cp1252_lower(unsigned char c)
{
    if( (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) )
        return (unsigned char)(c + 0x20);
    if( c == 0x8a || c == 0x8c || c == 0x8e )
        return (unsigned char)(c + 0x10);
    if( c == 0x9f )
        return 0xff;
    return c;
}

/* Character.toTitleCase, less the two the reference leaves alone (181, the
 * micro sign, and 402, f-hook: cp1252 0x83). */
static unsigned char
cp1252_title(unsigned char c)
{
    if( (c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7) )
        return (unsigned char)(c - 0x20);
    if( c == 0x9a || c == 0x9c || c == 0x9e )
        return (unsigned char)(c - 0x10);
    if( c == 0xff )
        return 0x9f;
    return c;
}

void
RS_Chat_SentenceCase(
    char const* text,
    char* out,
    size_t cap)
{
    /* 2: a sentence starts; 1: after a space or symbol; 0: after a letter. */
    int state = 2;
    size_t i = 0;

    assert(text);
    assert(out);
    assert(cap > 0);
    for( ; text[i] != '\0' && i + 1 < cap; i++ )
    {
        unsigned char c = (unsigned char)text[i];

        if( state == 0 )
            c = cp1252_lower(c);
        else if( state == 2 || cp1252_is_upper(c) )
            c = cp1252_title(c);
        if( cp1252_is_letter(c) )
            state = 0;
        else if( c == '.' || c == '?' || c == '!' )
            state = 2;
        else if( c == ' ' || c == 0xa0 )
        {
            if( state != 2 )
                state = 1;
        }
        else
            state = 1;
        out[i] = (char)c;
    }
    out[i] = '\0';
}

char const*
RS_Chat_Uncrowned(char const* name)
{
    int const count = (int)(sizeof(k_chat_crowns) / sizeof(k_chat_crowns[0]));
    char prefix[16];

    assert(name);
    for( int i = 0; i < count; i++ )
    {
        int n;

        if( k_chat_crowns[i].image < 0 )
            continue;
        n = snprintf(prefix, sizeof(prefix), "<img=%d>", k_chat_crowns[i].image);
        if( strncmp(name, prefix, (size_t)n) == 0 )
            return name + n;
    }
    return name;
}

void
RS_Chat_Free(struct RS_Chat* chat)
{
    int t;
    int i;

    if( !chat )
        return;
    for( t = 0; t < RS_CHAT_TYPE_MAX; t++ )
    {
        struct RS_ChatTypeRing* ring = chat->rings[t];
        if( !ring )
            continue;
        for( i = 0; i < ring->count; i++ )
            ToriMem_Free(ToriMem_Session(), ring->lines[i]);
        ToriMem_Free(ToriMem_Session(), ring);
        chat->rings[t] = NULL;
    }
    chat->newest = NULL;
    chat->oldest = NULL;
    chat->uid_memo = NULL;
}

int
RS_Chat_TypeCount(
    struct RS_Chat const* chat,
    int type)
{
    assert(chat);
    /* A type outside the table is not a caller bug here: the opcode's argument
     * comes from a cache script sweeping a range, and script553 sweeps 0..118
     * whether or not this client has ever seen those types. */
    if( type < 0 || type >= RS_CHAT_TYPE_MAX || !chat->rings[type] )
        return 0;
    return chat->rings[type]->count;
}

struct RS_ChatNode const*
RS_Chat_NodeByTypeAndLine(
    struct RS_Chat const* chat,
    int type,
    int line)
{
    assert(chat);
    if( type < 0 || type >= RS_CHAT_TYPE_MAX || !chat->rings[type] )
        return NULL;
    if( line < 0 || line >= chat->rings[type]->count )
        return NULL;
    return chat->rings[type]->lines[line];
}

/* Find by uid, newest first, remembering the answer.
 *
 * The memo is not an optimisation looking for a problem: rebuildchatbox reads
 * a node by uid and then immediately asks for that node's previous uid, once
 * per line it draws, so without it every line pays a walk from the head and a
 * full chatbox is quadratic in the history length. */
static struct RS_ChatNode*
chat_find_uid(
    struct RS_Chat* chat,
    int uid)
{
    struct RS_ChatNode* n;

    assert(chat);
    if( uid < 0 )
        return NULL;
    if( chat->uid_memo && chat->uid_memo->uid == uid )
        return chat->uid_memo;
    for( n = chat->newest; n; n = n->older )
    {
        if( n->uid == uid )
        {
            chat->uid_memo = n;
            return n;
        }
        /* Ordered by uid, so once we are past it the message is gone. */
        if( n->uid < uid )
            break;
    }
    return NULL;
}

struct RS_ChatNode const*
RS_Chat_NodeByUid(
    struct RS_Chat* chat,
    int uid)
{
    return chat_find_uid(chat, uid);
}

int
RS_Chat_PrevUid(
    struct RS_Chat* chat,
    int uid)
{
    struct RS_ChatNode* n = chat_find_uid(chat, uid);
    if( !n || !n->older )
        return -1;
    chat->uid_memo = n->older;
    return n->older->uid;
}

int
RS_Chat_NextUid(
    struct RS_Chat* chat,
    int uid)
{
    struct RS_ChatNode* n = chat_find_uid(chat, uid);
    if( !n || !n->newer )
        return -1;
    chat->uid_memo = n->newer;
    return n->newer->uid;
}

int
RS_Chat_NodeFriendState(
    struct RS_ChatNode const* node,
    struct RS_Social const* social)
{
    assert(node);
    if( !node->sender[0] )
        return 0;
    assert(social);
    if( RS_Social_IsFriend(social, node->sender) )
        return 1;
    if( RS_Social_IsIgnored(social, node->sender) )
        return 2;
    return 0;
}

static int
is_friend(
    struct RS_ChatFilters const* filters,
    char const* name)
{
    assert(name);
    if( !filters->social || !name[0] )
        return 0;
    /* As the reference tests a line's speaker (class76.method2620): the name
     * without its crown, by the store's key, so "<img=22>eden_cosine" is the
     * friend the list spells "Eden\xa0Cosine". */
    return RS_Social_IsFriend(filters->social, RS_Chat_Uncrowned(name));
}

/* Does this message occupy a chat line under the current filters?
 * (The reference only advances `line` for messages that pass.)
 *
 * Exported as RS_Chat_MessagePasses because the layout and the scrollbar are
 * two readers of one rule; `message_passes` stays as the local spelling so the
 * call sites below read unchanged. */
int
RS_Chat_MessagePasses(
    struct RS_ChatFilters const* filters,
    struct RS_ChatMessage const* msg)
{
    switch( msg->type )
    {
    case RS_CHAT_TYPE_GAME:
    case RS_CHAT_TYPE_SPAM:
        return 1;
    case RS_CHAT_TYPE_PUBLIC_MOD:
        return 1;
    case RS_CHAT_TYPE_PUBLIC:
        return filters->public_mode == 0 ||
               (filters->public_mode == 1 && is_friend(filters, msg->sender));
    case RS_CHAT_TYPE_PRIVATE_FROM:
        return filters->private_mode == 0 ||
               (filters->private_mode == 1 && is_friend(filters, msg->sender));
    case RS_CHAT_TYPE_PRIVATE_FROM_MOD:
        return 1;
    case RS_CHAT_TYPE_TRADEREQ:
        return filters->trade_mode == 0 ||
               (filters->trade_mode == 1 && is_friend(filters, msg->sender));
    case RS_CHAT_TYPE_DUELREQ:
        return filters->trade_mode == 0 ||
               (filters->trade_mode == 1 && is_friend(filters, msg->sender));
    case RS_CHAT_TYPE_PRIVATE_SYSTEM:
    case RS_CHAT_TYPE_PRIVATE_TO:
        return filters->private_mode < 2;
    default:
        return 0;
    }
}

static int
message_passes(
    struct RS_ChatFilters const* filters,
    struct RS_ChatMessage const* msg)
{
    return RS_Chat_MessagePasses(filters, msg);
}

/* Total pixel height of the filtered message column (reference chatScrollHeight):
 * one 14px line per visible message + 7px, floored at the one message window
 * plus a pixel that the scrollbar math and the clamps assume. The floor moves
 * with the box: a 122-row chatbox whose extent was floored at a 96-row box's
 * 78 would report a grip with room to scroll where there is nothing to see. */
static int
scroll_height_of(
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    int box_height)
{
    int total_lines = 0;
    int scroll_height;
    int const floor = UI_CHATVIEW_SCROLL_FLOOR(box_height);
    for( int i = 0; i < chat->message_count; i++ )
    {
        if( message_passes(filters, &chat->messages[i]) )
            total_lines++;
    }
    scroll_height = total_lines * 14 + 7;
    return scroll_height < floor ? floor : scroll_height;
}

static int
measure(
    struct UITreeHost const* ui_host,
    int font_id,
    char const* text)
{
    struct UITreeHostRequest req = {
        .kind = UITREE_HOST_MEASURE_TEXT,
        .u.measure_text.font_id = font_id,
        .u.measure_text.text = text,
    };
    return UITree_Host(ui_host, &req);
}

static struct UIChatViewSpan*
line_add_span(
    struct UIChatViewLine* line,
    int x,
    int color,
    char const* text)
{
    struct UIChatViewSpan* span;
    if( line->span_count >= UI_CHATVIEW_SPAN_MAX )
        return NULL;
    span = &line->spans[line->span_count++];
    span->x = x;
    span->color = color;
    strncpy(span->text, text, UI_CHATVIEW_TEXT_LEN - 1);
    span->text[UI_CHATVIEW_TEXT_LEN - 1] = '\0';
    return span;
}

/* Lay one visible message out into spans (reference drawChat per-type
 * branches; mod-crown icons are skipped until their sprites are wired). */
static void
layout_message(
    struct UIChatViewLine* line,
    struct RS_ChatMessage const* msg,
    struct UITreeHost const* ui_host,
    int font_id)
{
    char buf[UI_CHATVIEW_TEXT_LEN];
    int x = 4;

    switch( msg->type )
    {
    case RS_CHAT_TYPE_GAME:
        line_add_span(line, 4, CHAT_COLOR_BLACK, msg->text);
        break;
    case RS_CHAT_TYPE_PUBLIC_MOD:
    case RS_CHAT_TYPE_PUBLIC:
        snprintf(buf, sizeof(buf), "%s:", msg->sender);
        line_add_span(line, x, CHAT_COLOR_BLACK, buf);
        x += measure(ui_host, font_id, msg->sender) + 8;
        line_add_span(line, x, CHAT_COLOR_BLUE, msg->text);
        break;
    case RS_CHAT_TYPE_PRIVATE_FROM:
    case RS_CHAT_TYPE_PRIVATE_FROM_MOD:
        snprintf(buf, sizeof(buf), "From %s:", msg->sender);
        line_add_span(line, x, CHAT_COLOR_BLACK, buf);
        x += measure(ui_host, font_id, buf) + 8;
        line_add_span(line, x, CHAT_COLOR_DARKRED, msg->text);
        break;
    case RS_CHAT_TYPE_TRADEREQ:
        snprintf(buf, sizeof(buf), "%s %s", msg->sender, msg->text);
        line_add_span(line, 4, CHAT_COLOR_TRADE, buf);
        break;
    case RS_CHAT_TYPE_PRIVATE_SYSTEM:
        line_add_span(line, 4, CHAT_COLOR_DARKRED, msg->text);
        break;
    case RS_CHAT_TYPE_PRIVATE_TO:
        snprintf(buf, sizeof(buf), "To %s:", msg->sender);
        line_add_span(line, 4, CHAT_COLOR_BLACK, buf);
        x = measure(ui_host, font_id, buf) + 12;
        line_add_span(line, x, CHAT_COLOR_DARKRED, msg->text);
        break;
    case RS_CHAT_TYPE_DUELREQ:
        snprintf(buf, sizeof(buf), "%s %s", msg->sender, msg->text);
        line_add_span(line, 4, CHAT_COLOR_DUEL, buf);
        break;
    default:
        break;
    }
}

void
RS_Chat_BuildView(
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct UITreeHost const* ui_host,
    int font_id,
    int height,
    int dialog_mounted,
    int focused,
    char const* prompt,
    struct UIChatView* out)
{
    assert(chat && filters && out);
    assert(height > 0);
    memset(out, 0, sizeof(*out));
    out->font_id = font_id;
    out->scroll_pos = chat->scroll_pos;

    if( dialog_mounted )
        return; /* the mounted pack draws; visible stays 0 */
    out->visible = 1;

    if( chat->social_input_open || chat->dialog_input_open )
    {
        char buf[128];
        /* The reference's 40 and 60 are the 96-row box's middle; a taller box
         * keeps the pair on its own. */
        int const middle = (height - UI_CHATVIEW_NATIVE_HEIGHT) / 2;
        out->centered = 1;
        out->center_count = 2;
        out->center_lines[0].baseline_y = middle + 40;
        line_add_span(
            &out->center_lines[0],
            0,
            CHAT_COLOR_BLACK,
            chat->social_input_open ? chat->social_header : "Enter amount:");
        out->center_lines[1].baseline_y = middle + 60;
        snprintf(
            buf,
            sizeof(buf),
            "%s*",
            chat->social_input_open ? chat->social_input : chat->dialog_input);
        line_add_span(&out->center_lines[1], 0, CHAT_COLOR_DARKBLUE, buf);
        return;
    }

    {
        int line = 0;
        int total_lines = 0;
        for( int i = 0; i < chat->message_count; i++ )
        {
            struct RS_ChatMessage const* msg = &chat->messages[i];
            int baseline;
            if( !message_passes(filters, msg) )
                continue;
            baseline = chat->scroll_pos + UI_CHATVIEW_LAST_BASELINE(height) - line * 14;
            line++;
            total_lines++;
            if( baseline <= 0 || baseline >= UI_CHATVIEW_BASELINE_LIMIT(height) )
                continue;
            if( out->line_count < UI_CHATVIEW_LINE_MAX )
            {
                struct UIChatViewLine* view_line = &out->lines[out->line_count++];
                view_line->baseline_y = baseline;
                layout_message(view_line, msg, ui_host, font_id);
            }
        }
        out->scroll_height = total_lines * 14 + 7;
        if( out->scroll_height < UI_CHATVIEW_SCROLL_FLOOR(height) )
            out->scroll_height = UI_CHATVIEW_SCROLL_FLOOR(height);
    }

    {
        char buf[128];
        out->has_input_line = 1;
        out->input_line.baseline_y = UI_CHATVIEW_INPUT_BASELINE(height);
        /* Unfocused, the line says how to start typing instead of showing a
         * name and a caret it is not collecting anything into. The wording is
         * the profile's (`prompt=` on the chat component, which a `@mobile`
         * override retells for a finger); NULL/empty is "no override", and
         * keeps the reference wording. */
        if( !focused )
        {
            line_add_span(
                &out->input_line,
                4,
                CHAT_COLOR_PROMPT,
                prompt && prompt[0] ? prompt : "Press Enter to chat...");
            return;
        }
        snprintf(buf, sizeof(buf), "%s:", chat->username);
        line_add_span(&out->input_line, 4, CHAT_COLOR_BLACK, buf);
        {
            char input_buf[RS_CHAT_INPUT_LEN + 2];
            int x;
            snprintf(buf, sizeof(buf), "%s: ", chat->username);
            x = measure(ui_host, out->font_id, buf) + 6;
            snprintf(input_buf, sizeof(input_buf), "%s*", chat->input);
            line_add_span(&out->input_line, x, CHAT_COLOR_BLUE, input_buf);
        }
    }
}

int
RS_Chat_LineAt(
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    int height,
    int local_x,
    int local_y,
    char* out_sender,
    int sender_cap,
    int* out_chat_type)
{
    assert(chat && filters);
    assert(height > 0);
    (void)local_x;

    if( chat->social_input_open || chat->dialog_input_open )
        return 0;

    {
        int line = 0;
        for( int i = 0; i < chat->message_count; i++ )
        {
            struct RS_ChatMessage const* msg = &chat->messages[i];
            int baseline;
            if( !message_passes(filters, msg) )
                continue;
            baseline = chat->scroll_pos + UI_CHATVIEW_LAST_BASELINE(height) - line * 14;
            line++;
            if( baseline <= 0 || baseline >= UI_CHATVIEW_BASELINE_LIMIT(height) )
                continue;
            /* Text band: baseline-13 .. baseline+1 (14px stride). */
            if( local_y < baseline - 13 || local_y > baseline + 1 )
                continue;
            if( !msg->sender[0] )
                return 0;
            switch( msg->type )
            {
            case RS_CHAT_TYPE_PUBLIC_MOD:
            case RS_CHAT_TYPE_PUBLIC:
            case RS_CHAT_TYPE_PRIVATE_FROM:
            case RS_CHAT_TYPE_PRIVATE_FROM_MOD:
            case RS_CHAT_TYPE_TRADEREQ:
            case RS_CHAT_TYPE_DUELREQ:
                if( out_sender )
                {
                    strncpy(out_sender, msg->sender, (size_t)sender_cap - 1);
                    out_sender[sender_cap - 1] = '\0';
                }
                if( out_chat_type )
                    *out_chat_type = msg->type;
                return 1;
            default:
                return 0;
            }
        }
    }
    return 0;
}

void
RS_Chat_Scroll(
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    int height,
    int wheel_y)
{
    int scroll_height;
    int const window = UI_CHATVIEW_WINDOW_H(height);

    assert(chat && filters);
    assert(height > 0);
    scroll_height = scroll_height_of(chat, filters, height);

    chat->scroll_pos += wheel_y * 14;
    if( chat->scroll_pos < 0 )
        chat->scroll_pos = 0;
    if( chat->scroll_pos > scroll_height - window )
        chat->scroll_pos = scroll_height - window;
}

int
RS_Chat_ScrollbarInput(
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    int box_height,
    int x,
    int y,
    int cycle)
{
    /* Reference doScrollbar (Client.ts:10525) with left=463, top=0 and the
     * message window's own height -- the chat scrollbar's local geometry.
     *
     * The chat scrollbar is INVERTED. scroll_pos counts pixels up from the
     * newest line (0 = pinned to the bottom, so a new message stays in view),
     * but the grip travels down the track toward the newest line. The reference
     * converts at both ends (Client.ts:4186 and :4192): it hands doScrollbar
     * the grip offset scroll_height - scroll_pos - window, and reads the moved
     * grip back the same way. The up arrow therefore walks toward OLDER lines,
     * and the grip sits at the bottom of the track at rest. */
    int const left = RS_CHAT_SCROLLBAR_LEFT;
    int const top = 0;
    int const height = UI_CHATVIEW_WINDOW_H(box_height);
    int scroll_height = scroll_height_of(chat, filters, box_height);
    int grip_offset = scroll_height - chat->scroll_pos - height;
    int padding = chat->scroll_grabbed ? 32 : 0;
    int handled = 0;

    assert(chat);
    assert(filters);
    assert(box_height > 0);
    chat->scroll_grabbed = 0;

    if( x >= left && x < left + 16 && y >= top && y < top + 16 )
    {
        grip_offset -= cycle * 4; /* up arrow */
        handled = 1;
    }
    else if( x >= left && x < left + 16 && y >= top + height - 16 && y < top + height )
    {
        grip_offset += cycle * 4; /* down arrow */
        handled = 1;
    }
    else if(
        x >= left - padding && x < left + padding + 16 && y >= top + 16 &&
        y < top + height - 16 && cycle > 0 )
    {
        /* Grip drag: place the grip centre under the cursor. */
        int grip_size = ((height - 32) * height) / scroll_height;
        int grip_y;
        int max_y;
        if( grip_size < 8 )
            grip_size = 8;
        grip_y = y - top - grip_size / 2 - 16;
        max_y = height - grip_size - 32;
        if( max_y > 0 )
            grip_offset = ((scroll_height - height) * grip_y) / max_y;
        chat->scroll_grabbed = 1;
        handled = 1;
    }

    if( grip_offset < 0 )
        grip_offset = 0;
    if( grip_offset > scroll_height - height )
        grip_offset = scroll_height - height;
    chat->scroll_pos = scroll_height - grip_offset - height;
    return handled;
}

int
RS_Chat_ScrollbarHeld(
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    int height,
    int local_x,
    int local_y)
{
    assert(chat);
    chat->scroll_cycle++;
    return RS_Chat_ScrollbarInput(chat, filters, height, local_x, local_y, chat->scroll_cycle);
}

void
RS_Chat_ScrollbarRelease(struct RS_Chat* chat)
{
    assert(chat);
    chat->scroll_cycle = 0;
    chat->scroll_grabbed = 0;
}

int
RS_Chat_ScrollCycle(struct RS_Chat const* chat)
{
    assert(chat);
    return chat->scroll_cycle;
}

/* Submit whichever input line is open. */
static int
chat_submit(
    struct RS_Chat* chat,
    struct RS_Social* social)
{
    if( chat->social_input_open )
    {
        if( chat->social_input[0] && social )
        {
            switch( chat->social_input_type )
            {
            case RS_CHAT_SOCIAL_ADD_FRIEND:
                RS_Social_AddFriend(social, chat->social_input, 0);
                break;
            case RS_CHAT_SOCIAL_DEL_FRIEND:
                RS_Social_DelFriend(social, chat->social_input);
                break;
            case RS_CHAT_SOCIAL_ADD_IGNORE:
                RS_Social_AddIgnore(social, chat->social_input);
                break;
            case RS_CHAT_SOCIAL_DEL_IGNORE:
                RS_Social_DelIgnore(social, chat->social_input);
                break;
            default:
                break;
            }
        }
        chat->social_input_open = 0;
        chat->social_input[0] = '\0';
        return 1;
    }
    if( chat->dialog_input_open )
    {
        /* Amount consumed by the pending server op once networking exists. */
        chat->dialog_input_open = 0;
        chat->dialog_input[0] = '\0';
        return 1;
    }
    if( chat->input[0] )
    {
        /* Local echo; the send hook (MESSAGE_PUBLIC) attaches with net.
         * This path is the dat1 surface chatbox, which has no CS2 host and so
         * no client clock to stamp -- the clock is only ever read back by the
         * cache's scripts, and a dat1 boot runs none. */
        RS_Chat_AddMessage(
            chat, RS_CHAT_TYPE_PUBLIC, chat->username, chat->username, chat->input, 0);
        chat->input[0] = '\0';
        chat->scroll_pos = 0;
        return 1;
    }
    return 0;
}

static int
append_char(
    char* buf,
    int cap,
    int ch)
{
    int len = (int)strlen(buf);
    if( len + 1 >= cap )
        return 0;
    buf[len] = (char)ch;
    buf[len + 1] = '\0';
    return 1;
}

int
RS_Chat_HandleKey(
    struct RS_Chat* chat,
    struct RS_Social* social,
    int key_typed,
    int key_pressed)
{
    char* target;
    int cap;

    assert(chat);

    if( chat->social_input_open )
    {
        target = chat->social_input;
        cap = (int)sizeof(chat->social_input);
    }
    else if( chat->dialog_input_open )
    {
        target = chat->dialog_input;
        cap = (int)sizeof(chat->dialog_input);
    }
    else
    {
        target = chat->input;
        cap = (int)sizeof(chat->input);
    }

    /* key_typed carries OSRS internal key codes (see torirs_keymap.c), not raw
     * VK/ASCII: Enter is 84 and Backspace 85, while 13 is Escape. */
    if( key_typed == TORIRS_OSRSKEY_ENTER )
        return chat_submit(chat, social);
    if( key_typed == TORIRS_OSRSKEY_BACKSPACE )
    {
        int len = (int)strlen(target);
        if( len == 0 )
            return 0;
        target[len - 1] = '\0';
        return 1;
    }
    if( key_typed == -1 && key_pressed >= 32 )
    {
        /*
         * The reference caps typed characters at 122 ('z') everywhere except a
         * line that already starts with "::", where it goes to 126:
         *
         *   key >= 32 && (key <= 122 || (chatTyped.startsWith('::') && key <= 126))
         *
         * That widening is the whole reason a client command can carry `~`
         * (126), `{`, `|` or `}` — without it `::~zuk` is untypeable, because
         * the tilde is silently dropped. Social and amount prompts keep the
         * narrow range, as they do in the reference.
         */
        int max_char = 122;
        if( target == chat->input && target[0] == ':' && target[1] == ':' )
            max_char = 126;
        if( key_pressed > max_char )
            return 0;
        /* Amount input takes digits only (reference dialogInput). */
        if( chat->dialog_input_open && (key_pressed < '0' || key_pressed > '9') )
            return 0;
        return append_char(target, cap, key_pressed);
    }
    return 0;
}

uint32_t
RS_Chat_EffectColourArgb(int chat_colour, int timer, int cycle)
{
    static const int CHAT_COLOURS[6] = {
        0xffff00, /* YELLOW */
        0xff0000, /* RED */
        0x00ff00, /* GREEN */
        0x00ffff, /* CYAN */
        0xff00ff, /* MAGENTA */
        0xffffff, /* WHITE */
    };
    int rgb = 0xffff00;
    /* How far through its 150-cycle life the message is. The glow effects ramp
     * on this rather than on the timer directly, so they run forwards. */
    int delta = 150 - timer;

    if( chat_colour >= 0 && chat_colour < 6 )
        rgb = CHAT_COLOURS[chat_colour];
    else if( chat_colour == 6 )
        rgb = (cycle % 20 < 10) ? 0xff0000 : 0xffff00;
    else if( chat_colour == 7 )
        rgb = (cycle % 20 < 10) ? 0x0000ff : 0x00ffff;
    else if( chat_colour == 8 )
        rgb = (cycle % 20 < 10) ? 0x00b000 : 0x80ff80;
    else if( chat_colour == 9 )
    {
        if( delta < 50 )
            rgb = delta * 1280 + 0xff0000;
        else if( delta < 100 )
            rgb = 0xffff00 - (delta - 50) * 327680;
        else if( delta < 150 )
            rgb = (delta - 100) * 5 + 0x00ff00;
    }
    else if( chat_colour == 10 )
    {
        if( delta < 50 )
            rgb = delta * 5 + 0xff0000;
        else if( delta < 100 )
            rgb = 0xff00ff - (delta - 50) * 327680;
        else if( delta < 150 )
            rgb = (delta - 100) * 327680 + 0x0000ff - (delta - 100) * 5;
    }
    else if( chat_colour == 11 )
    {
        if( delta < 50 )
            rgb = 0xffffff - delta * 327685;
        else if( delta < 100 )
            rgb = (delta - 50) * 327685 + 0x00ff00;
        else if( delta < 150 )
            rgb = 0xffffff - (delta - 100) * 327680;
    }
    /* No mask. Every leg of every effect lands inside 0x000000..0xffffff for
     * the only timer range a caller has -- the client sets 150 on arrival and
     * counts down -- so masking here would hide an overflowing ramp rather
     * than prevent one. The test sweeps the whole range and says so. */
    return 0xff000000u | (uint32_t)rgb;
}

/* --- session checkpoint (replay/replay_checkpoint.h) --------------------- */

#include "replay/replay_checkpoint_util.h"

struct rs_chat_ckpt_pair
{
    struct RS_ChatNode const* from;
    struct RS_ChatNode* to;
};

static int
rs_chat_ckpt_pair_cmp(
    void const* a,
    void const* b)
{
    uintptr_t const x = (uintptr_t)((struct rs_chat_ckpt_pair const*)a)->from;
    uintptr_t const y = (uintptr_t)((struct rs_chat_ckpt_pair const*)b)->from;

    return x < y ? -1 : x > y ? 1 : 0;
}

static struct RS_ChatNode*
rs_chat_ckpt_map(
    struct rs_chat_ckpt_pair const* pairs,
    int count,
    struct RS_ChatNode const* from)
{
    struct rs_chat_ckpt_pair key;
    struct rs_chat_ckpt_pair const* hit;

    /* null-sentinel: NULL maps to NULL */
    if( !from )
        return NULL;
    key.from = from;
    key.to = NULL;
    hit = bsearch(&key, pairs, (size_t)count, sizeof(*pairs), rs_chat_ckpt_pair_cmp);
    /* Every node on the global order is on exactly one type ring. */
    assert(hit);
    return hit->to;
}

/* Deep copy of `src`'s messages and rings into `dst`, whose own rings are
 * already gone. The global order's links are rebuilt through a map from each
 * source node to its copy. */
static void
rs_chat_checkpoint_copy(
    struct RS_Chat* dst,
    struct RS_Chat const* src)
{
    struct ToriMem_Group* g = ToriMem_Session();
    struct rs_chat_ckpt_pair* pairs;
    int count = 0;
    int t;
    int i;

    *dst = *src;
    for( t = 0; t < RS_CHAT_TYPE_MAX; t++ )
        count += src->rings[t] ? src->rings[t]->count : 0;
    pairs = count > 0 ? ToriMem_Alloc(g, (size_t)count * sizeof(*pairs)) : NULL;
    assert(count == 0 || pairs);
    count = 0;
    for( t = 0; t < RS_CHAT_TYPE_MAX; t++ )
    {
        struct RS_ChatTypeRing const* ring = src->rings[t];

        dst->rings[t] = NULL;
        if( !ring )
            continue;
        dst->rings[t] = ToriMem_Calloc(g, 1, sizeof(*dst->rings[t]));
        assert(dst->rings[t]);
        dst->rings[t]->count = ring->count;
        for( i = 0; i < ring->count; i++ )
        {
            struct RS_ChatNode* node = ToriMem_Memdup(g, ring->lines[i], sizeof(*node));

            assert(node);
            dst->rings[t]->lines[i] = node;
            pairs[count].from = ring->lines[i];
            pairs[count].to = node;
            count++;
        }
    }
    if( count > 0 )
        qsort(pairs, (size_t)count, sizeof(*pairs), rs_chat_ckpt_pair_cmp);
    for( i = 0; i < count; i++ )
    {
        pairs[i].to->newer = rs_chat_ckpt_map(pairs, count, pairs[i].from->newer);
        pairs[i].to->older = rs_chat_ckpt_map(pairs, count, pairs[i].from->older);
    }
    dst->newest = rs_chat_ckpt_map(pairs, count, src->newest);
    dst->oldest = rs_chat_ckpt_map(pairs, count, src->oldest);
    /* A lookup memo, not state. */
    dst->uid_memo = NULL;
    ToriMem_Free(g, pairs);
}

struct RS_Chat*
RS_Chat_CheckpointTake(struct RS_Chat const* chat)
{
    struct RS_Chat* cp;

    assert(chat);
    cp = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*cp));
    assert(cp);
    rs_chat_checkpoint_copy(cp, chat);
    memset(&cp->events, 0, sizeof(cp->events));
    return cp;
}

void
RS_Chat_CheckpointRestore(
    struct RS_Chat* chat,
    struct RS_Chat const* cp)
{
    struct RS_EventSink events;
    int scroll_cycle;

    assert(chat);
    assert(cp);
    events = chat->events;
    /* Not session state: the checkpoint never held it (RS_Chat.scroll_cycle). */
    scroll_cycle = chat->scroll_cycle;
    RS_Chat_Free(chat);
    rs_chat_checkpoint_copy(chat, cp);
    chat->events = events;
    chat->scroll_cycle = scroll_cycle;
}

void
RS_Chat_CheckpointFree(struct RS_Chat* cp)
{
    if( !cp )
        return;
    RS_Chat_Free(cp);
    ToriMem_Free(ToriMem_Session(), cp);
}

size_t
RS_Chat_CheckpointBytes(struct RS_Chat const* cp)
{
    size_t bytes;

    assert(cp);
    /* The struct up to scroll_cycle, which the checkpoint does not keep. */
    bytes = offsetof(struct RS_Chat, scroll_cycle);
    for( int t = 0; t < RS_CHAT_TYPE_MAX; t++ )
        if( cp->rings[t] )
            bytes += sizeof(*cp->rings[t]) + (size_t)cp->rings[t]->count * sizeof(struct RS_ChatNode);
    return bytes;
}

static int
rs_chat_node_equal(
    struct RS_ChatNode const* a,
    struct RS_ChatNode const* b)
{
    /* null-sentinel: two NULLs are equal */
    if( !a || !b )
        return a == b;
    return a->uid == b->uid && a->clock == b->clock && a->type == b->type &&
           strcmp(a->name, b->name) == 0 && strcmp(a->sender, b->sender) == 0 &&
           strcmp(a->text, b->text) == 0;
}

int
RS_Chat_CheckpointEqual(
    struct RS_Chat const* a,
    struct RS_Chat const* b,
    char* why,
    int why_cap)
{
    struct RS_ChatNode const* na;
    struct RS_ChatNode const* nb;
    int line = 0;

    assert(a);
    assert(b);
    CKPT_EQ_INT(a, b, message_count, why, why_cap);
    for( int i = 0; i < a->message_count; i++ )
    {
        struct RS_ChatMessage const* ma = &a->messages[i];
        struct RS_ChatMessage const* mb = &b->messages[i];

        if( ma->type != mb->type || ma->serial != mb->serial || strcmp(ma->sender, mb->sender) != 0 ||
            strcmp(ma->text, mb->text) != 0 )
        {
            Ckpt_Why(why, why_cap, "messages[%d] \"%s\" != \"%s\"", i, ma->text, mb->text);
            return 0;
        }
    }
    for( int t = 0; t < RS_CHAT_TYPE_MAX; t++ )
    {
        int const ca = a->rings[t] ? a->rings[t]->count : 0;
        int const cb = b->rings[t] ? b->rings[t]->count : 0;

        if( ca != cb )
        {
            Ckpt_Why(why, why_cap, "ring type %d: %d lines != %d", t, ca, cb);
            return 0;
        }
        for( int i = 0; i < ca; i++ )
        {
            if( !rs_chat_node_equal(a->rings[t]->lines[i], b->rings[t]->lines[i]) )
            {
                Ckpt_Why(why, why_cap, "ring type %d line %d: \"%s\" != \"%s\"", t, i,
                         a->rings[t]->lines[i]->text, b->rings[t]->lines[i]->text);
                return 0;
            }
        }
    }
    /* The global order, newest first. */
    for( na = a->newest, nb = b->newest; na || nb; na = na->older, nb = nb->older, line++ )
    {
        if( !rs_chat_node_equal(na, nb) )
        {
            Ckpt_Why(why, why_cap, "history line %d differs", line);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, next_uid, why, why_cap);
    CKPT_EQ_INT(a, b, next_message_serial, why, why_cap);
    CKPT_EQ_FIELD(a, b, message_filter, why, why_cap);
    CKPT_EQ_INT(a, b, timestamps, why, why_cap);
    CKPT_EQ_INT(a, b, scroll_pos, why, why_cap);
    CKPT_EQ_INT(a, b, social_input_open, why, why_cap);
    CKPT_EQ_INT(a, b, social_input_type, why, why_cap);
    CKPT_EQ_INT(a, b, dialog_input_open, why, why_cap);
    if( strcmp(a->input, b->input) != 0 || strcmp(a->social_input, b->social_input) != 0 ||
        strcmp(a->social_header, b->social_header) != 0 || strcmp(a->dialog_input, b->dialog_input) != 0 ||
        strcmp(a->username, b->username) != 0 )
    {
        Ckpt_Why(why, why_cap, "typed input or username");
        return 0;
    }
    return 1;
}
