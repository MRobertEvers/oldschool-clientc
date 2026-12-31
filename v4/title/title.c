#include "title/title.h"

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/title_panel.h"
#include "engine/uitree_builder/uitree_builder.h"
#include "engine/uitree_builder/uitree_builder_bake.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_role.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define NODES_AT_FIRST 128

/* The nodes of the tree that are shown, moved or written, by what the revision calls them. */
enum
{
    MENU_PAGE,
    FORM_PAGE,
    INFO_PAGE,
    ACCOUNTS_PAGE,
    CHARACTERS_PAGE,
    LINK_PAGE,
    PROGRESS_PAGE,
    FORM_BUTTONS_NODE,
    CHOSEN_NAME_NODE,
    ACCOUNTS_ICON_NODE,
    ACCOUNT_NODE,
    ACCOUNT_NAME_NODE = ACCOUNT_NODE + TITLE_ACCOUNTS_MAX,
    NODE_COUNT = ACCOUNT_NAME_NODE + TITLE_ACCOUNTS_MAX
};
static char const* const k_node_roles[NODE_COUNT] = {
    [MENU_PAGE] = "title_menu_group",
    [FORM_PAGE] = "title_form_group",
    [INFO_PAGE] = "title_info_group",
    [ACCOUNTS_PAGE] = "title_accounts_group",
    [CHARACTERS_PAGE] = "title_characters_group",
    [LINK_PAGE] = "title_link_group",
    [PROGRESS_PAGE] = "title_progress_group",
    [FORM_BUTTONS_NODE] = "title_form_buttons",
    [CHOSEN_NAME_NODE] = "title_chosen_name",
    [ACCOUNTS_ICON_NODE] = "title_form_accounts_icon",
    [ACCOUNT_NODE] = "title_account_0",
    "title_account_1",
    "title_account_2",
    "title_account_3",
    [ACCOUNT_NAME_NODE] = "title_account_name_0",
    "title_account_name_1",
    "title_account_name_2",
    "title_account_name_3",
};

struct Title
{
    char const* enter_credentials;
    struct RS_Title form;
    struct UITree* tree;
    struct UITreeBuilder builder;
    struct InvManager nothing; /* the builder insists on one: the title shows no items */
    struct UITreeRoleTable roles;
    int32_t nodes[NODE_COUNT];         /* -1: the revision has none */
    struct UIBuilderManifest manifest; /* what the builder is to make */
    bool built;
    bool changed; /* the list is not what is to be seen any more */
    int width;    /* of the canvas of that list */
    int height;
    bool connecting;
    int blinks; /* steps of 20 ms from one caret to the next. 0: there is none in the list */
    bool caret;
    struct UIInteraction at;
    struct UITreeEmitBuffer list;
    char account_names[TITLE_ACCOUNTS_MAX][64];
    int account_count;
    bool sign_out_requested;
    char line[RS_TITLE_FIELD_COUNT][RS_TITLE_FIELD_LEN + 64]; /* a field as it is drawn */
    uint64_t now_ms;
};

struct Title*
Title_New(
    struct CacheProvider* provider,
    char const* enter_credentials,
    struct TitleFiles const* files)
{
    struct Title* const t = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*t));
    struct UIBuilderManifestSources const from = {
        .ui_ini_path = files->ui,
        .cache_ini_path = files->cache,
        .inline_ini_path = files->in_manifest,
        .root_interface_id = -1,
        .layout_group = APP_TITLE_LAYOUT_GROUP,
    };

    assert(t);
    t->enter_credentials = enter_credentials;
    RS_Title_Init(&t->form);
    UIInteraction_Init(&t->at);
    UITree_EmitBufferInit(&t->list);
    t->tree = UITree_New(NODES_AT_FIRST);
    /* It has no scripts of its own: so v3's other sort of builder, which needs no script host. */
    InvManager_Init(&t->nothing);
    UITreeBuilder_InitCS1(&t->builder, provider, t->tree, &t->nothing, files->ui, files->cache);
    t->builder.roles = &t->roles;
    uibuilder_manifest_init(&t->manifest);
    (void)uibuilder_manifest_from_sources(&t->manifest, &from);
    return t;
}

void
Title_Free(struct Title* t)
{
    if( !t )
        return;
    uibuilder_manifest_free(&t->manifest);
    UITree_RoleTableFree(&t->roles);
    UITreeBuilder_Free(&t->builder);
    InvManager_Free(&t->nothing);
    UITree_EmitBufferFree(&t->list);
    UITree_Free(t->tree);
    memset(&t->form, 0, sizeof(t->form)); /* the password */
    ToriMem_Free(ToriMem_Ui(), t);
}

/* ---- how it is made ---- */

static bool
is_own(struct UIBuilderSpriteReq const* wanted)
{
    return strcmp(wanted->group, APP_TITLE_LAYOUT_GROUP) == 0;
}

/* v3's loaders, each by the way in which the revision names a picture. NULL: it is here. */
static struct ToriRS_Task*
load(
    struct CacheProvider* provider,
    struct UIBuilderSpriteReq const* wanted)
{
    if( wanted->archive_id >= 0 )
        return CreateTask_SpriteLoad(provider, wanted->archive_id);
    if( wanted->defaults_slot >= 0 && strcmp(wanted->table, "defaults") == 0 )
        return CreateTask_DefaultsSpriteLoad(provider, wanted->defaults_slot, wanted->name);
    if( strcmp(wanted->format, TORIRS_TITLE_PANEL_FORMAT) == 0 )
        return CreateTask_Dat2TitlePanelLoad(provider, wanted->archive, wanted->name);
    if( strcmp(wanted->format, TORIRS_TITLE_WIDE_PANEL_FORMAT) == 0 )
        return CreateTask_Dat2TitleWidePanelLoad(provider, wanted->archive, wanted->name);
    return CreateTask_SpriteLoadByName(provider, wanted->archive);
}

/* A picture is known by the name of its section, or of its archive. */
static void
register_all(struct Title* t)
{
    struct CacheProvider* const provider = t->builder.provider;

    for( int i = 0; i < t->manifest.sprite_count; i++ )
    {
        struct UIBuilderSpriteReq const* const it = &t->manifest.sprites[i];
        int id =
            it->archive_id >= 0 ? it->archive_id : CacheProvider_SpriteIdByName(provider, it->name);

        if( id < 0 && it->archive[0] )
            id = CacheProvider_SpriteIdByName(provider, it->archive);
        UITreeBuilder_RegisterSprite(&t->builder, it->name, id, it->atlas_index, it->atlas_count);
    }
    for( int i = 0; i < t->manifest.font_count; i++ )
        UITreeBuilder_RegisterFont(
            &t->builder,
            t->manifest.fonts[i].name,
            t->manifest.fonts[i].archive_id,
            t->manifest.fonts[i].cache_font_id);
}

struct Task_TitleArt
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Title* title;
    int at;
};

static enum ToriRS_TaskStep
art_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_TitleArt* const self = (struct Task_TitleArt*)task;
    struct Title* const t = self->title;

    PT_BEGIN(&self->pt);
    for( self->at = 0; self->at < t->manifest.sprite_count; self->at++ )
        if( is_own(&t->manifest.sprites[self->at]) )
            TASK_AWAIT_TASK_IF(self, load(t->builder.provider, &t->manifest.sprites[self->at]));
    register_all(t);
    PT_END(&self->pt);
}

static void
art_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Ui(), task);
}

struct ToriRS_Task*
CreateTask_TitleArt(struct Title* t)
{
    static struct ToriRS_TaskVTable const k_art = { .step = art_step, .free = art_free };
    struct Task_TitleArt* const self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));

    assert(self);
    assert(t);
    self->task.vtable = &k_art;
    snprintf(self->task.name, sizeof(self->task.name), "TitleArt");
    self->title = t;
    PT_INIT(&self->pt);
    return &self->task;
}

int
Title_SpriteCount(struct Title const* t)
{
    assert(t);
    return t->builder.sprite_count;
}

char const*
Title_Sprite(
    struct Title const* t,
    int at,
    int* id,
    int* frame)
{
    struct UIBuilderSpriteEntry const* const entry = &t->builder.sprites[at];

    *id = entry->archive_id;
    *frame = entry->atlas_index;
    for( int i = 0; entry->archive_id >= 0 && i < t->manifest.sprite_count; i++ )
        if( strcmp(t->manifest.sprites[i].name, entry->name) == 0 )
            return is_own(&t->manifest.sprites[i]) ? entry->name : NULL;
    return NULL;
}

void
Title_SetSprite(
    struct Title* t,
    int at,
    int scene_id)
{
    assert(scene_id > 0);
    t->builder.sprites[at].archive_id = scene_id;
    t->builder.sprites[at].atlas_index = 0;
}

static void
find_nodes(struct Title* t)
{
    uint16_t roles[NODE_COUNT];

    for( int i = 0; i < NODE_COUNT; i++ )
    {
        roles[i] = UITree_RoleFind(&t->roles, k_node_roles[i]);
        t->nodes[i] = -1;
    }
    /* tree-walk-exempt: once, when the title is made; nothing is added to its tree later */
    for( int32_t node = (int32_t)t->tree->component_count - 1; node >= 0; node-- )
        for( int i = 0; i < NODE_COUNT && !UITree_CompFreed(t->tree, node); i++ )
            if( roles[i] && UITree_CompRoleId(t->tree, node) == roles[i] )
                t->nodes[i] = node;
}

void
Title_Build(struct Title* t)
{
    assert(t);
    assert(!t->built);
    uitree_builder_bake(t->tree, &t->builder, &t->manifest, &t->nothing);
    UITree_LayoutInvalidate(t->tree);
    find_nodes(t);
    t->built = t->changed = true;
}

bool
Title_IsBuilt(struct Title const* t)
{
    assert(t);
    return t->built;
}

/* ---- what it says ---- */

void
Title_Say(
    struct Title* t,
    int screen,
    char const* line1,
    char const* line2,
    char const* line3)
{
    assert(t);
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
    assert(t);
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
    t->changed = true;
}

void
Title_SetFields(
    struct Title* t,
    char const* user,
    char const* password)
{
    assert(t);
    if( user )
        RS_Title_SetFieldText(&t->form, RS_TITLE_FIELD_USERNAME, user);
    RS_Title_SetFieldText(&t->form, RS_TITLE_FIELD_PASSWORD, password);
    t->changed = true;
}

/* ---- the hands ---- */

/* Each request is returned once. */
static struct TitleRequest
take_request(struct Title* t)
{
    struct RS_Title* const form = &t->form;
    struct TitleRequest request = {
        .is = t->sign_out_requested                     ? TITLE_REQUEST_SIGN_OUT
              : form->play_requested >= 0               ? TITLE_REQUEST_PLAY_ACCOUNT
              : form->link_choice == RS_TITLE_LINK_LINK ? TITLE_REQUEST_LINK_ACCOUNT
              : form->link_choice != RS_TITLE_LINK_NONE ? TITLE_REQUEST_LOGIN_UNLINKED
              : form->submit_requested                  ? TITLE_REQUEST_LOGIN
                                                        : TITLE_REQUEST_NONE,
        .user = RS_Title_FieldText(form, RS_TITLE_FIELD_USERNAME),
        .password = RS_Title_FieldText(form, RS_TITLE_FIELD_PASSWORD),
        .card = form->play_requested,
    };

    /* Back to the form, which still has both fields: what the server says is shown there. */
    if( form->link_choice != RS_TITLE_LINK_NONE )
        RS_Title_SetScreen(form, RS_TITLE_LOGIN_FORM);
    if( request.is == TITLE_REQUEST_LOGIN && !request.user[0] )
        request.is = TITLE_REQUEST_NONE;
    t->sign_out_requested = false;
    form->play_requested = -1;
    form->link_choice = RS_TITLE_LINK_NONE;
    form->submit_requested = 0;
    return request;
}

struct TitleRequest
Title_HandleInput(
    struct Title* t,
    struct UITreeHost const* host,
    struct LibToriRS_Input* input,
    uint64_t now_ms)
{
    struct UIInteractOut out;

    assert(t);
    if( !t->built )
        return (struct TitleRequest){ .is = TITLE_REQUEST_NONE };
    t->now_ms = now_ms;
    UITree_InteractFrame(&t->at, t->tree, host, input, now_ms, &out); /* Title_AnswerTree does it */
    for( int i = 0; i < input->key_event_count; i++ )
        (void)RS_Title_HandleKey(
            &t->form, input->key_events[i].key_typed, input->key_events[i].key_pressed);
    t->changed |= out.need_redraw || input->key_event_count > 0;
    return take_request(t);
}

bool
Title_HasFocusedField(struct Title const* t)
{
    assert(t);
    return t->built && t->form.screen == RS_TITLE_LOGIN_FORM;
}

static void
act(
    struct Title* t,
    enum RS_TitleAction action,
    int card)
{
    t->changed = true;
    switch( action )
    {
    case RS_TITLE_ACTION_PLAY_ACCOUNT:
        (void)RS_Title_PlayAccount(&t->form, card);
        break;
    case RS_TITLE_ACTION_PLAY_CHOSEN:
        (void)RS_Title_PlayAccount(&t->form, t->form.chosen_account);
        break;
    case RS_TITLE_ACTION_CHOOSE_ACCOUNT:
        (void)RS_Title_ChooseAccount(&t->form, card);
        break;
    case RS_TITLE_ACTION_SIGN_OUT:
        t->sign_out_requested = true;
        break;
    default:
        if( RS_Title_HandleAction(&t->form, action) && action == RS_TITLE_ACTION_EXISTING_USER )
            RS_Title_SetMessages(&t->form, t->enter_credentials, NULL, NULL);
        break;
    }
}

/* ---- the picture ---- */

static bool
caret_shows(struct Title const* t)
{
    return (int)(t->now_ms / 20 % (uint64_t)t->blinks) < t->blinks / 2;
}

static int
field_line(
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
        t->blinks = look->caret_blink;
        t->caret = caret = caret_shows(t);
    }
    snprintf(
        t->line[look->field],
        sizeof(t->line[look->field]),
        "%s%s%s",
        look->prefix,
        value,
        caret ? look->caret : "");
    if( request->u.get_title_field.out_focused )
        *request->u.get_title_field.out_focused = has_keys;
    *request->u.get_title_field.out_text = t->line[look->field];
    return 1;
}

bool
Title_AnswerTree(
    struct Title* t,
    struct UITreeHostRequest* request,
    int* answer)
{
    int at;

    assert(t);
    switch( request->kind )
    {
    case UITREE_HOST_GET_TITLE_SCREEN:
        *answer = (int)t->form.screen;
        return true;
    case UITREE_HOST_GET_TITLE_FIELD:
        *answer = field_line(t, request);
        return true;
    case UITREE_HOST_GET_TITLE_MESSAGE:
        at = request->u.get_title_message.index;
        *answer = at >= 0 && at < RS_TITLE_MESSAGE_LINES && t->form.messages[at][0];
        if( *answer )
            *request->u.get_title_message.out_text = t->form.messages[at];
        return true;
    case UITREE_HOST_GET_TITLE_TOGGLE:
        at = request->u.get_title_toggle.toggle;
        *answer = at >= 0 && at < RS_TITLE_TOGGLE_COUNT && t->form.toggles[at];
        return true;
    case UITREE_HOST_GET_TITLE_PROGRESS:
    case UITREE_HOST_GET_TITLE_FLAMES:
        *answer = 0;
        return true;
    case UITREE_HOST_TITLE_ACTION:
        act(t, (enum RS_TitleAction)request->u.title_action.action, request->u.title_action.index);
        *answer = 0;
        return true;
    default:
        return false;
    }
}

static void
set_node_shown(
    struct Title* t,
    int node,
    bool shown)
{
    if( t->nodes[node] >= 0 )
        UITree_SetScreenHiddenAt(t->tree, t->nodes[node], !shown);
}

static void
set_node_text(
    struct Title* t,
    int node,
    char const* text)
{
    if( t->nodes[node] >= 0 )
        UITree_SetTextAt(t->tree, t->nodes[node], text);
}

/* One page is shown. While a login is on its way the form stays, without its buttons. */
static void
turn_to_page(
    struct Title* t,
    bool connecting)
{
    static int const screens[] = {
        [MENU_PAGE] = RS_TITLE_MAIN_MENU,
        [FORM_PAGE] = RS_TITLE_LOGIN_FORM,
        [INFO_PAGE] = RS_TITLE_INFO,
        [ACCOUNTS_PAGE] = RS_TITLE_ACCOUNTS,
        [CHARACTERS_PAGE] = RS_TITLE_CHARACTERS,
        [LINK_PAGE] = RS_TITLE_LINK_PROMPT,
        [PROGRESS_PAGE] = -1, /* the loading bar has a picture of its own */
        [FORM_BUTTONS_NODE] = RS_TITLE_LOGIN_FORM,
    };

    for( int i = MENU_PAGE; i <= FORM_BUTTONS_NODE; i++ )
        set_node_shown(
            t, i, screens[i] == (int)t->form.screen && !(connecting && i == FORM_BUTTONS_NODE));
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

        set_node_shown(t, ACCOUNT_NODE + i, i < count);
        if( i >= count || t->nodes[ACCOUNT_NODE + i] < 0 )
            continue;
        UITree_SetPositionAt(
            t->tree,
            t->nodes[ACCOUNT_NODE + i],
            alone        ? MIDDLE
            : i % 2 == 0 ? LEFT
                         : RIGHT,
            count <= 2 ? ONLY_ROW
            : i < 2    ? FIRST_ROW
                       : SECOND_ROW);
        set_node_text(t, ACCOUNT_NAME_NODE + i, t->account_names[i]);
    }
    set_node_text(t, CHOSEN_NAME_NODE, count > 0 ? t->account_names[t->form.chosen_account] : "");
    set_node_shown(t, ACCOUNTS_ICON_NODE, count > 0);
}

struct UITreeEmitBuffer*
Title_ListDrawn(
    struct Title* t,
    struct UITreeHost* host,
    int width,
    int height,
    bool connecting,
    bool* made)
{
    assert(t);
    assert(t->built);
    *made = t->changed || width != t->width || height != t->height || connecting != t->connecting ||
            (t->blinks > 0 && caret_shows(t) != t->caret);
    if( !*made )
        return &t->list;
    t->changed = false;
    t->width = width;
    t->height = height;
    t->connecting = connecting;
    t->blinks = 0;
    turn_to_page(t, connecting);
    layout_accounts(t);
    UITree_LayoutResolve(t->tree, 0, 0, width, height);
    t->list.count = 0;
    UITree_EmitWalk(t->tree, host, &t->list, -1);
    return &t->list;
}

/* A line of the form's font, with room. */
enum
{
    LINE_ROWS = 16
};

bool
Title_Field(
    struct Title const* t,
    int* top,
    int* bottom)
{
    struct UITree const* const tree = t->tree;

    assert(top);
    assert(bottom);
    if( !Title_HasFocusedField(t) )
        return false;
    UITREE_SCAN_METER(tree);
    for( int32_t i = 0; i < (int32_t)tree->component_count; i++ )
        if( !UITree_CompFreed(tree, i) && UITree_CompType(tree, i) == UIELEM_BUILTIN_LOGIN_INPUT &&
            UITree_LoginInput(tree, i)->field == t->form.focus )
        {
            /* Its place is where the letters stand. */
            *top = UITree_CompAbsY(tree, i) - LINE_ROWS;
            *bottom = UITree_CompAbsY(tree, i) + UITree_CompAbsH(tree, i);
            return true;
        }
    return false;
}
