/* What the title asks for (title/title.h, enum TitleRequestKind), and the answers: what takes no
 * time at once; its components and the accounts by a Task.
 *
 * What it is made of the revision says ([layout:title], and the [sprite:] sections of that group),
 * and v3's builder makes the tree of it. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/title_panel.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/uitree_builder/uitree_builder.h"
#include "engine/uitree_builder/uitree_builder_bake.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "game/accounts.h"
#include "game/core.h"
#include "game/title_fire.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "task/asyncio.h"
#include "ui/uitree.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_role.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define NODES_AT_FIRST 128

static void
handle_title_request(
    struct GameCore* core,
    struct TitleRequest const* asked)
{
    switch( asked->kind )
    {
    case TITLE_FREE_SPRITE:
        Scene_UnlockAsset(core->scene, asked->sprite);
        break;
    case TITLE_REPEAT_KEYBOARD:
        Phone_RepeatKeyboardRequest(&core->phone);
        break;
    case TITLE_CANCEL_LOGIN:
        if( !GameCore_IsLoggingIn(core) )
            break;
        GameCore_CancelLogin(core);
        Title_ShowMessage(&core->title, -1, NULL, NULL, NULL);
        break;
    case TITLE_TOGGLE_MUSIC:
        GameCore_ToggleTitleMusic(core);
        break;
    case TITLE_LOG_IN:
    case TITLE_LINK_ACCOUNT:
    case TITLE_LOG_IN_UNLINKED:
    case TITLE_PLAY_ACCOUNT:
    case TITLE_SIGN_OUT:
        GameCore_HandleTitlePlayerRequest(core, asked);
        break;
    case TITLE_FIND_COMPONENTS:
    case TITLE_FIND_ACCOUNTS:
        assert(!"the Task's");
        break;
    }
}

void
GameCore_HandleTitleRequests(struct GameCore* core)
{
    struct TitleRequest asked;

    while( Title_NextRequest(&core->title, &asked) && asked.kind < TITLE_FIND_COMPONENTS )
        handle_title_request(core, &asked);
}

/* ---- its components ---- */

/* While they are made. */
struct TitleBuild
{
    struct UIBuilderManifest const* manifest; /* what the revision says */
    struct UITreeBuilder builder;
    struct InvManager nothing; /* the builder insists on one: the title shows no items */
    struct UITreeRoleTable roles;
    struct TitleComponents components;
};

static struct TitleBuild*
begin_build(struct GameCore* core)
{
    struct TitleBuild* const b = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*b));

    assert(b);
    b->components.tree = UITree_New(NODES_AT_FIRST);
    InvManager_Init(&b->nothing);
    /* It has no scripts of its own: so v3's other sort of builder, which needs no script host. */
    UITreeBuilder_InitCS1(
        &b->builder,
        Configs_Provider(core->configs),
        b->components.tree,
        &b->nothing,
        NULL, /* it is told what is in the files */
        NULL);
    b->builder.roles = &b->roles;
    b->manifest = &core->revision->title;
    b->components.sprites =
        ToriMem_Calloc(ToriMem_Ui(), (size_t)b->manifest->sprite_count + 1, sizeof(int));
    assert(b->components.sprites);
    return b;
}

/* What the title has got is not freed. */
static void
free_build(struct TitleBuild* b)
{
    UITree_RoleTableFree(&b->roles);
    UITreeBuilder_Free(&b->builder);
    InvManager_Free(&b->nothing);
    ToriMem_Free(ToriMem_Ui(), b);
}

static bool
is_title_sprite(struct UIBuilderSpriteReq const* wanted)
{
    return strcmp(wanted->group, APP_TITLE_LAYOUT_GROUP) == 0;
}

/* The names of the pictures that the fires need (title_fire.h). */
static char const k_background_name[] = "title_background";
static char const k_runes_name[] = "runes";

/* v3's loaders, each by the way in which the revision names a picture. NULL: it is here. */
static struct ToriRS_Task*
create_sprite_load(
    struct GameCore* core,
    struct UIBuilderSpriteReq const* wanted)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);

    if( !is_title_sprite(wanted) && strcmp(wanted->name, k_runes_name) != 0 )
        return NULL;
    if( wanted->data_filename[0] )
        return CreateTask_NamedSprite(core, wanted);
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

/* `from`'s frame alone, or all of them where the revision names none: then a component says which
 * ("title_mute[1]"). */
static SceneId
lock_frames(
    struct GameCore* core,
    struct ToriRS_Sprite* from,
    int frame)
{
    int const first = frame > 0 ? frame : 0;
    int const count = frame > 0 ? 1 : from->frame_count;
    struct ToriDraw_Sprite** const frames =
        ToriMem_Calloc(ToriMem_Ui(), (size_t)count, sizeof(*frames));
    SceneId picture;

    assert(frames);
    for( int i = 0; i < count; i++ )
        frames[i] = ToriDraw_SpriteFromToriRSFrame(&from->frames[first + i]);
    picture = Scene_AddLockedSpriteFrames(core->scene, frames, count);
    ToriMem_Free(ToriMem_Ui(), frames);
    return picture;
}

/* What was loaded is Scene's from here on, and the builder is told its number there. A picture is
 * known by the name of its section, or of its archive. */
static void
register_sprite(
    struct GameCore* core,
    struct TitleBuild* b,
    struct UIBuilderSpriteReq const* wanted)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int id = wanted->archive_id;
    int frame = wanted->atlas_index;
    struct ToriRS_Sprite* from;
    SceneId picture;

    if( id < 0 )
        id = CacheProvider_SpriteIdByName(provider, wanted->name);
    if( id < 0 && wanted->archive[0] )
        id = CacheProvider_SpriteIdByName(provider, wanted->archive);
    from = id >= 0 && is_title_sprite(wanted) ? CacheProvider_SpriteGet(provider, id) : NULL;
    if( from && frame < from->frame_count )
    {
        picture = lock_frames(core, from, frame);
        b->components.sprites[b->components.sprite_count++] = picture;
        CacheProvider_SpriteRemove(provider, id);
        CacheProvider_SpriteNameMapRemove(provider, wanted->name);
        id = picture;
        frame = 0;
    }
    UITreeBuilder_RegisterSprite(&b->builder, wanted->name, id, frame, wanted->atlas_count);
}

/* By what the revision calls them; the fields by what they are. */
static void
find_title_nodes(struct TitleBuild* b)
{
    static char const* const k_roles[TITLE_NODE_COUNT] = {
        [TITLE_NODE_MENU_PAGE] = "title_menu_group",
        [TITLE_NODE_FORM_PAGE] = "title_form_group",
        [TITLE_NODE_INFO_PAGE] = "title_info_group",
        [TITLE_NODE_ACCOUNTS_PAGE] = "title_accounts_group",
        [TITLE_NODE_CHARACTERS_PAGE] = "title_characters_group",
        [TITLE_NODE_LINK_PAGE] = "title_link_group",
        [TITLE_NODE_PROGRESS_PAGE] = "title_progress_group",
        [TITLE_NODE_FORM_BUTTONS] = "title_form_buttons",
        [TITLE_NODE_CHOSEN_NAME] = "title_chosen_name",
        [TITLE_NODE_ACCOUNTS_ICON] = "title_form_accounts_icon",
        [TITLE_NODE_ACCOUNT] = "title_account_0",
        "title_account_1",
        "title_account_2",
        "title_account_3",
        [TITLE_NODE_ACCOUNT_NAME] = "title_account_name_0",
        "title_account_name_1",
        "title_account_name_2",
        "title_account_name_3",
    };
    struct UITree const* const tree = b->components.tree;
    int32_t* const nodes = b->components.nodes;
    uint16_t roles[TITLE_NODE_FIELD];

    for( int i = 0; i < TITLE_NODE_COUNT; i++ )
        nodes[i] = -1;
    for( int i = 0; i < TITLE_NODE_FIELD; i++ )
        roles[i] = UITree_RoleFind(&b->roles, k_roles[i]);
    /* tree-walk-exempt: once, when the title is made; nothing is added to its tree later */
    for( int32_t node = (int32_t)tree->component_count - 1; node >= 0; node-- )
    {
        if( UITree_CompFreed(tree, node) )
            continue;
        if( UITree_CompType(tree, node) == UIELEM_BUILTIN_LOGIN_INPUT )
            nodes[TITLE_NODE_FIELD + UITree_LoginInput(tree, node)->field] = node;
        for( int i = 0; i < TITLE_NODE_FIELD; i++ )
            if( roles[i] && UITree_CompRoleId(tree, node) == roles[i] )
                nodes[i] = node;
    }
}

/* Before the pictures are Scene's. */
static void
create_fire(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int const behind = CacheProvider_SpriteIdByName(provider, k_background_name);
    int const runes = CacheProvider_SpriteIdByName(provider, k_runes_name);
    struct ToriRS_Sprite* const picture =
        behind >= 0 ? CacheProvider_SpriteGet(provider, behind) : NULL;

    if( picture && picture->frame_count > 0 )
        GameCore_CreateTitleFire(
            core,
            &picture->frames[0],
            runes >= 0 ? CacheProvider_SpriteGet(provider, runes) : NULL);
}

static void
finish_build(
    struct GameCore* core,
    struct TitleBuild* b)
{
    create_fire(core);
    for( int i = 0; i < b->manifest->sprite_count; i++ )
        register_sprite(core, b, &b->manifest->sprites[i]);
    for( int i = 0; i < b->manifest->font_count; i++ )
        UITreeBuilder_RegisterFont(
            &b->builder,
            b->manifest->fonts[i].name,
            b->manifest->fonts[i].archive_id,
            b->manifest->fonts[i].cache_font_id);
    uitree_builder_bake(b->components.tree, &b->builder, b->manifest, &b->nothing);
    UITree_LayoutInvalidate(b->components.tree);
    find_title_nodes(b);
    Title_SetComponents(&core->title, &b->components);
    b->components = (struct TitleComponents){ .tree = NULL };
}

/* ---- the Task ---- */

struct Task_Title
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct TitleRequest request;
    struct TitleBuild* build; /* NULL: not now */
    int at;                   /* its picture */
};

static enum ToriRS_TaskStep
title_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Title* const self = (struct Task_Title*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    while( Title_NextRequest(&core->title, &self->request) )
    {
        if( self->request.kind == TITLE_FIND_COMPONENTS )
        {
            self->build = begin_build(core);
            for( self->at = 0; self->at < self->build->manifest->sprite_count; self->at++ )
                TASK_AWAIT_TASK_IF(
                    self, create_sprite_load(core, &self->build->manifest->sprites[self->at]));
            finish_build(core, self->build);
            free_build(self->build);
            self->build = NULL;
        }
        else if( self->request.kind == TITLE_FIND_ACCOUNTS && core->accounts )
            TASK_AWAIT_TASK(self, CreateTask_LoadAccounts(core));
        else if( self->request.kind == TITLE_FIND_ACCOUNTS )
            Title_SetAccounts(&core->title, NULL, 0, -1);
        else
            handle_title_request(core, &self->request);
    }
    PT_END(&self->pt);
}

static void
title_free(struct ToriRS_Task* task)
{
    struct Task_Title* const self = (struct Task_Title*)task;

    if( self->build )
    {
        UITree_Free(self->build->components.tree);
        ToriMem_Free(ToriMem_Ui(), self->build->components.sprites); /* none is locked yet */
        free_build(self->build);
    }
    ToriMem_Free(ToriMem_Ui(), self);
}

void
GameCore_StartTitleTask(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_title = { .step = title_step, .free = title_free };
    struct Task_Title* const self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_title;
    snprintf(self->task.name, sizeof(self->task.name), "Title");
    self->core = core;
    PT_INIT(&self->pt);
    Strand_PostTask(core->startup_strand, &self->task);
}
