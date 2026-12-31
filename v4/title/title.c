/* What is typed, pressed and said (title.h), and its picture. The components are v3's
 * (ui/uitree.h). */
#include "title/title.h"

#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---- it comes and goes ---- */

void
Title_Open(
    struct Title* t,
    char const* enter_credentials)
{
    assert(t);
    assert(!t->is_open);
    assert(!t->components.sprites);
    t->is_open = t->changed = true;
    t->enter_credentials = enter_credentials;
    RS_Title_Init(&t->form);
    UITree_EmitBufferInit(&t->list);
    t->interaction = ToriMem_Alloc(ToriMem_Ui(), sizeof(*t->interaction));
    assert(t->interaction);
    UIInteraction_Init(t->interaction);
}

void
Title_Close(struct Title* t)
{
    struct TitleComponents const had = t->components;

    assert(t->is_open);
    if( had.tree )
        UITree_Free(had.tree);
    UITree_EmitBufferFree(&t->list);
    ToriMem_Free(ToriMem_Ui(), t->interaction);
    memset(t, 0, sizeof(*t));
    t->components.sprites = had.sprites;
    t->components.sprite_count = had.sprite_count;
}

bool
Title_IsOpen(struct Title const* t)
{
    assert(t);
    return t->is_open;
}

bool
Title_IsShown(struct Title const* t)
{
    assert(t);
    return t->is_open && t->components.tree;
}

/* ---- what it asks for ---- */

static bool
next_unused_sprite(
    struct TitleComponents* c,
    int* sprite)
{
    if( c->sprite_count == 0 )
    {
        ToriMem_Free(ToriMem_Ui(), c->sprites);
        c->sprites = NULL;
        return false;
    }
    *sprite = c->sprites[--c->sprite_count];
    return true;
}

static bool
test_and_clear(bool* wanted)
{
    bool const was = *wanted;

    *wanted = false;
    return was;
}

bool
Title_NextRequest(
    struct Title* t,
    struct TitleRequest* request)
{
    assert(t);
    assert(request);
    *request = (struct TitleRequest){ .kind = TITLE_FREE_SPRITE };
    if( !t->is_open )
        return next_unused_sprite(&t->components, &request->sprite);
    if( test_and_clear(&t->keyboard_requested) )
        request->kind = TITLE_REPEAT_KEYBOARD;
    else if( test_and_clear(&t->cancel_requested) )
        request->kind = TITLE_CANCEL_LOGIN;
    else if( test_and_clear(&t->music_pressed) )
        request->kind = TITLE_TOGGLE_MUSIC;
    else if( test_and_clear(&t->has_player_request) )
        *request = t->player_request;
    else if( !t->components.tree )
        request->kind = TITLE_FIND_COMPONENTS;
    else if( !t->accounts_known )
        request->kind = TITLE_FIND_ACCOUNTS;
    else
        return false;
    return true;
}

/* How long a name and a password may be, and of which letters: the RevConfig says it. */
static void
set_field_limits(struct Title* t)
{
    for( int i = 0; i < RS_TITLE_FIELD_COUNT; i++ )
    {
        int32_t const node = t->components.nodes[TITLE_NODE_FIELD + i];
        struct UITreeLoginInputConfig const* look;

        if( node < 0 )
            continue;
        look = UITree_CompLoginInputPtr(t->components.tree, node);
        t->form.field_cfg[i].maxlen = look->maxlen;
        snprintf(
            t->form.field_cfg[i].charset,
            sizeof(t->form.field_cfg[i].charset),
            "%s",
            look->charset);
    }
}

void
Title_SetComponents(
    struct Title* t,
    struct TitleComponents const* components)
{
    assert(t);
    assert(components->tree);
    assert(!t->components.tree);
    t->components = *components;
    t->changed = true;
    if( t->is_open )
    {
        set_field_limits(t);
        return;
    }
    /* It was closed meanwhile. */
    UITree_Free(t->components.tree);
    t->components.tree = NULL;
}

/* ---- what it says ---- */

void
Title_ShowMessage(
    struct Title* t,
    int screen,
    char const* line1,
    char const* line2,
    char const* line3)
{
    assert(t->is_open);
    if( screen >= 0 )
        RS_Title_SetScreen(&t->form, (enum RS_TitleScreen)screen);
    RS_Title_SetMessages(&t->form, line1, line2, line3);
    t->changed = true;
}

void
Title_SetAccounts(
    struct Title* t,
    char const* const* names,
    int count,
    int chosen)
{
    assert(t->is_open);
    assert(count >= 0);
    assert(count <= TITLE_ACCOUNTS_MAX);
    for( int i = 0; i < count; i++ )
        snprintf(t->account_names[i], sizeof(t->account_names[i]), "%s", names[i]);
    t->account_count = count;
    if( chosen >= 0 )
        t->form.chosen_account = chosen;
    if( t->form.chosen_account >= count )
        t->form.chosen_account = 0;
    /* None to choose from. */
    if( count == 0 && t->form.screen == RS_TITLE_CHARACTERS )
        RS_Title_SetScreen(&t->form, RS_TITLE_ACCOUNTS);
    RS_Title_SetHome(&t->form, count > 0 ? RS_TITLE_ACCOUNTS : RS_TITLE_MAIN_MENU);
    t->accounts_known = t->changed = true;
}

void
Title_SetMusicOn(
    struct Title* t,
    bool on)
{
    assert(t);
    t->changed |= t->music_on != on;
    t->music_on = on;
}

int
Title_GetSong(struct Title const* t)
{
    assert(t);
    return t->song_plus1 - 1;
}

void
Title_SetFields(
    struct Title* t,
    char const* user,
    char const* password)
{
    assert(t->is_open);
    if( user )
        RS_Title_SetFieldText(&t->form, RS_TITLE_FIELD_USERNAME, user);
    RS_Title_SetFieldText(&t->form, RS_TITLE_FIELD_PASSWORD, password);
    t->changed = true;
}

/* ---- what its components ask ---- */

static void
handle_button(
    struct Title* t,
    enum RS_TitleAction action,
    int account)
{
    t->changed = t->keyboard_requested = true;
    switch( action )
    {
    case RS_TITLE_ACTION_PLAY_ACCOUNT:
        (void)RS_Title_PlayAccount(&t->form, account);
        break;
    case RS_TITLE_ACTION_PLAY_CHOSEN:
        (void)RS_Title_PlayAccount(&t->form, t->form.chosen_account);
        break;
    case RS_TITLE_ACTION_CHOOSE_ACCOUNT:
        (void)RS_Title_ChooseAccount(&t->form, account);
        break;
    case RS_TITLE_ACTION_SIGN_OUT:
        t->sign_out_pressed = true;
        break;
    case RS_TITLE_ACTION_TOGGLE_MUSIC:
        t->music_pressed = true;
        break;
    default:
        if( RS_Title_HandleAction(&t->form, action) && action == RS_TITLE_ACTION_EXISTING_USER )
            RS_Title_SetMessages(&t->form, t->enter_credentials, NULL, NULL);
        break;
    }
}

static bool
is_caret_visible(struct Title const* t)
{
    return (int)(t->now_ms / 20 % (uint64_t)t->caret_blink_steps) < t->caret_blink_steps / 2;
}

static int
format_field(
    struct Title* t,
    struct UITreeHostRequest* request)
{
    struct UITreeLoginInputConfig const* const look = request->u.get_title_field.config;
    bool const has_keys = t->form.focus == look->field;
    char value[RS_TITLE_FIELD_LEN];
    bool caret = has_keys;

    if( look->field < 0 || look->field >= RS_TITLE_FIELD_COUNT )
        return 0;
    snprintf(
        value, sizeof(value), "%s", RS_Title_FieldText(&t->form, (enum RS_TitleField)look->field));
    if( look->mask[0] )
        memset(value, look->mask[0], strlen(value));
    if( look->caret_blink > 0 && has_keys )
    {
        t->caret_blink_steps = look->caret_blink;
        t->caret_visible = caret = is_caret_visible(t);
    }
    snprintf(
        t->field_text[look->field],
        sizeof(t->field_text[look->field]),
        "%s%s%s",
        look->prefix,
        value,
        caret ? look->caret : "");
    if( request->u.get_title_field.out_focused )
        *request->u.get_title_field.out_focused = has_keys;
    *request->u.get_title_field.out_text = t->field_text[look->field];
    return 1;
}

static int
store_fire_position(
    struct Title* t,
    struct UITreeHostRequest const* request)
{
    int const side = request->u.get_title_flames.side;
    struct TitleFire* fire;

    if( side < 0 || side >= TITLE_FIRE_COUNT )
        return 0;
    fire = &t->fires[side];
    fire->is_placed = true;
    fire->bias = request->u.get_title_flames.bias;
    fire->sway = request->u.get_title_flames.sway;
    fire->run = request->u.get_title_flames.run;
    fire->row = request->u.get_title_flames.row;
    fire->blur = request->u.get_title_flames.blur;
    *request->u.get_title_flames.out_scene_id = fire->sprite;
    return fire->sprite > 0;
}

struct TitleFire const*
Title_GetFire(
    struct Title const* t,
    int side)
{
    assert(t);
    assert(side >= 0);
    assert(side < TITLE_FIRE_COUNT);
    return t->fires[side].is_placed ? &t->fires[side] : NULL;
}

int
Title_SetFireSprite(
    struct Title* t,
    int side,
    int sprite)
{
    int const was = t->fires[side].sprite;

    assert(side >= 0);
    assert(side < TITLE_FIRE_COUNT);
    t->fires[side].sprite = sprite;
    /* The first and the last make another list; in between only the picture is another. */
    if( !was || !sprite )
        t->changed = true;
    else
        for( int i = 0; i < t->list.count; i++ )
            if( t->list.cmds[i].kind == UITREE_EMIT_SPRITE && t->list.cmds[i].scene_id == was )
                t->list.cmds[i].scene_id = sprite;
    return was;
}

/* v3's tree asks by calling this. */
static int
answer_tree_request(
    void* user,
    struct UITreeHostRequest* request)
{
    struct Title* const t = user;
    int at;

    switch( request->kind )
    {
    case UITREE_HOST_GET_TITLE_SCREEN:
        return (int)t->form.screen;
    case UITREE_HOST_GET_TITLE_FIELD:
        return format_field(t, request);
    case UITREE_HOST_GET_TITLE_MESSAGE:
        at = request->u.get_title_message.index;
        if( at < 0 || at >= RS_TITLE_MESSAGE_LINES || !t->form.messages[at][0] )
            return 0;
        *request->u.get_title_message.out_text = t->form.messages[at];
        return 1;
    case UITREE_HOST_GET_TITLE_FLAMES:
        return store_fire_position(t, request);
    case UITREE_HOST_GET_TITLE_TOGGLE:
        at = request->u.get_title_toggle.toggle;
        if( at == RS_TITLE_TOGGLE_MUSIC )
        {
            t->song_plus1 = request->u.get_title_toggle.song + 1;
            return t->music_on;
        }
        return at >= 0 && at < RS_TITLE_TOGGLE_COUNT && t->form.toggles[at];
    case UITREE_HOST_TITLE_ACTION:
        handle_button(
            t, (enum RS_TitleAction)request->u.title_action.action, request->u.title_action.index);
        return 0;
    default:
        return 0; /* of plugins, items and menus: there are none here */
    }
}

/* ---- keys and clicks ---- */

/* What the form and its buttons have noted down, once. */
static void
store_player_request(struct Title* t)
{
    struct RS_Title* const form = &t->form;
    char const* const user = RS_Title_FieldText(form, RS_TITLE_FIELD_USERNAME);

    t->has_player_request = true;
    t->player_request = (struct TitleRequest){
        .user = user,
        .password = RS_Title_FieldText(form, RS_TITLE_FIELD_PASSWORD),
        .account = form->play_requested,
    };
    if( t->sign_out_pressed )
        t->player_request.kind = TITLE_SIGN_OUT;
    else if( form->play_requested >= 0 )
        t->player_request.kind = TITLE_PLAY_ACCOUNT;
    else if( form->link_choice == RS_TITLE_LINK_LINK )
        t->player_request.kind = TITLE_LINK_ACCOUNT;
    else if( form->link_choice != RS_TITLE_LINK_NONE )
        t->player_request.kind = TITLE_LOG_IN_UNLINKED;
    else if( form->submit_requested && user[0] )
        t->player_request.kind = TITLE_LOG_IN;
    else
        t->has_player_request = false;
    /* Back to the form, which still has both fields: what the server says is shown there. */
    if( form->link_choice != RS_TITLE_LINK_NONE )
        RS_Title_SetScreen(form, RS_TITLE_LOGIN_FORM);
    t->sign_out_pressed = false;
    form->play_requested = -1;
    form->link_choice = RS_TITLE_LINK_NONE;
    form->submit_requested = 0;
}

static bool
was_escape_typed(struct LibToriRS_Input const* input)
{
    for( int i = 0; i < input->key_event_count; i++ )
        if( input->key_events[i].key_typed == TORIRS_OSRSKEY_ESCAPE )
            return true;
    return false;
}

void
Title_HandleInput(
    struct Title* t,
    struct LibToriRS_Input* input,
    uint64_t now_ms)
{
    struct UITreeHost const host = { .request = answer_tree_request, .user = t };
    struct UIInteractOut out;

    assert(Title_IsShown(t));
    t->now_ms = now_ms;
    UITree_InteractFrame(t->interaction, t->components.tree, &host, input, now_ms, &out);
    for( int i = 0; i < input->key_event_count; i++ )
        (void)RS_Title_HandleKey(
            &t->form, input->key_events[i].key_typed, input->key_events[i].key_pressed);
    t->changed |= out.need_redraw || input->key_event_count > 0;
    t->cancel_requested |= was_escape_typed(input);
    store_player_request(t);
}

bool
Title_HasFocusedField(struct Title const* t)
{
    return Title_IsShown(t) && t->form.screen == RS_TITLE_LOGIN_FORM;
}

/* ---- the picture ---- */

static void
set_node_shown(
    struct Title* t,
    int node,
    bool shown)
{
    if( t->components.nodes[node] >= 0 )
        UITree_SetScreenHiddenAt(t->components.tree, t->components.nodes[node], !shown);
}

static void
set_node_text(
    struct Title* t,
    int node,
    char const* text)
{
    if( t->components.nodes[node] >= 0 )
        UITree_SetTextAt(t->components.tree, t->components.nodes[node], text);
}

/* One page is shown. While a login is on its way the form stays, without its buttons. */
static void
show_page(
    struct Title* t,
    bool connecting)
{
    static int const screens[] = {
        [TITLE_NODE_MENU_PAGE] = RS_TITLE_MAIN_MENU,
        [TITLE_NODE_FORM_PAGE] = RS_TITLE_LOGIN_FORM,
        [TITLE_NODE_INFO_PAGE] = RS_TITLE_INFO,
        [TITLE_NODE_ACCOUNTS_PAGE] = RS_TITLE_ACCOUNTS,
        [TITLE_NODE_CHARACTERS_PAGE] = RS_TITLE_CHARACTERS,
        [TITLE_NODE_LINK_PAGE] = RS_TITLE_LINK_PROMPT,
        [TITLE_NODE_PROGRESS_PAGE] = -1, /* the loading bar has a picture of its own */
        [TITLE_NODE_FORM_BUTTONS] = RS_TITLE_LOGIN_FORM,
    };

    for( int i = TITLE_NODE_MENU_PAGE; i <= TITLE_NODE_FORM_BUTTONS; i++ )
        set_node_shown(
            t,
            i,
            screens[i] == (int)t->form.screen && !(connecting && i == TITLE_NODE_FORM_BUTTONS));
}

/* v3's places (app_title_layout_accounts): one stands in the middle, two side by side, three or
 * four in two rows. */
static void
layout_accounts(struct Title* t)
{
    enum
    {
        LEFT = 229,
        MIDDLE = 309,
        RIGHT = 389,
        ONLY_ROW = 236,
        FIRST_ROW = 205,
        SECOND_ROW = 267
    };
    int const count = t->account_count;

    for( int i = 0; i < TITLE_ACCOUNTS_MAX; i++ )
    {
        bool const alone = i == count - 1 && i % 2 == 0;

        set_node_shown(t, TITLE_NODE_ACCOUNT + i, i < count);
        if( i >= count || t->components.nodes[TITLE_NODE_ACCOUNT + i] < 0 )
            continue;
        UITree_SetPositionAt(
            t->components.tree,
            t->components.nodes[TITLE_NODE_ACCOUNT + i],
            alone        ? MIDDLE
            : i % 2 == 0 ? LEFT
                         : RIGHT,
            count <= 2 ? ONLY_ROW
            : i < 2    ? FIRST_ROW
                       : SECOND_ROW);
        set_node_text(t, TITLE_NODE_ACCOUNT_NAME + i, t->account_names[i]);
    }
    set_node_text(
        t, TITLE_NODE_CHOSEN_NAME, count > 0 ? t->account_names[t->form.chosen_account] : "");
    set_node_shown(t, TITLE_NODE_ACCOUNTS_ICON, count > 0);
}

struct UITreeEmitBuffer*
Title_BuildDrawList(
    struct Title* t,
    int width,
    int height,
    bool connecting,
    bool* made)
{
    struct UITreeHost host = { .request = answer_tree_request, .user = t };

    assert(made);
    assert(Title_IsShown(t));
    *made = t->changed || width != t->width || height != t->height || connecting != t->connecting ||
            (t->caret_blink_steps > 0 && is_caret_visible(t) != t->caret_visible);
    if( !*made )
        return &t->list;
    t->form_changed |=
        t->changed || width != t->width || height != t->height || connecting != t->connecting;
    t->changed = false;
    t->width = width;
    t->height = height;
    t->connecting = connecting;
    t->caret_blink_steps = 0;
    show_page(t, connecting);
    layout_accounts(t);
    UITree_LayoutResolve(t->components.tree, 0, 0, width, height);
    t->list.count = 0;
    UITree_EmitWalk(t->components.tree, &host, &t->list, -1);
    return &t->list;
}

/* ---- the form, for a platform with fields of its own ---- */

bool
Title_TakeFormChange(struct Title* t)
{
    assert(t);
    return test_and_clear(&t->form_changed);
}

bool
Title_FindFieldLine(
    struct Title const* t,
    enum RS_TitleField field,
    struct TitleFieldLine* line)
{
    struct UITree const* const tree = t->components.tree;
    int32_t const node = t->components.nodes[TITLE_NODE_FIELD + field];
    int height;

    assert(line);
    if( !Title_HasFocusedField(t) || node < 0 )
        return false;
    line->font = UITree_LoginInput(tree, node)->font_id;
    /* Its y is where the letters stand. */
    UITree_LayoutGetBounds(tree, node, &line->x, &line->baseline, &line->width, &height);
    return true;
}

void
Title_SetFieldText(
    struct Title* t,
    enum RS_TitleField field,
    char const* text)
{
    assert(Title_HasFocusedField(t));
    assert(text);
    RS_Title_SetFieldText(&t->form, field, text);
    t->changed = true;
}

void
Title_FocusField(
    struct Title* t,
    enum RS_TitleField field)
{
    assert(Title_HasFocusedField(t));
    t->changed |= t->form.focus != (int)field;
    t->form.focus = field;
}

void
Title_SubmitForm(struct Title* t)
{
    assert(Title_HasFocusedField(t));
    t->form.submit_requested = 1;
}

void
Title_InvalidateLayout(struct Title* t)
{
    assert(t->is_open);
    t->changed = true;
}

/* A line of the form's font, with room. */
enum
{
    FIELD_LINE_HEIGHT = 16
};

bool
Title_FindFocusedFieldRows(
    struct Title const* t,
    int* top,
    int* bottom)
{
    struct UITree const* const tree = t->components.tree;
    int32_t node;
    int y;

    assert(top);
    assert(bottom);
    if( !Title_HasFocusedField(t) )
        return false;
    node = t->components.nodes[TITLE_NODE_FIELD + t->form.focus];
    if( node < 0 )
        return false;
    /* Its place is where the letters stand. */
    y = UITree_CompAbsY(tree, node) - tree->layout_resolved_root_y;
    *top = y - FIELD_LINE_HEIGHT;
    *bottom = y + UITree_CompAbsH(tree, node);
    return true;
}
