/* The title screen: when it comes and goes, its pictures, and the login that it asks for. */
#include "title/title.h"

#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "game/account_part.h"
#include "game/core.h"
#include "game/interface_part.h"
#include "game/title_part.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>

/* By the revision's name for them. NULL: it has none. */
static char const*
words(
    struct GameCore const* core,
    char const* name)
{
    return RS_LoginReplies_String(&core->revision->words, name);
}

/* What the server answered to a login. */
static void
say_reply(
    struct GameCore* core,
    int reply)
{
    struct RS_LoginReply const* const said = RS_LoginReplies_Get(&core->revision->words, reply);
    char unknown[64];

    if( said )
    {
        Title_Say(core->title.title, said->screen, said->line[0], said->line[1], said->line[2]);
        return;
    }
    snprintf(unknown, sizeof(unknown), "The server refused: %d.", reply);
    Title_Say(core->title.title, -1, unknown, NULL, NULL);
}

static int
answer_title(
    void* user,
    struct UITreeHostRequest* request)
{
    struct GameCore* const core = user;
    int answer;

    if( request->kind == UITREE_HOST_TITLE_ACTION )
        GameCore_RepeatKeyboardRequest(core);
    return Title_AnswerTree(core->title.title, request, &answer)
               ? answer
               : GameCore_AnswerTreeRequest(core, request);
}

/* ---- it comes ---- */

struct Task_Title
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
};

/* What v3's builder has loaded is Scene's from here on. */
static void
take_pictures(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    struct Title* const title = core->title.title;
    int const count = Title_SpriteCount(title);

    core->title.pictures = ToriMem_Calloc(ToriMem_Ui(), (size_t)count + 1, sizeof(SceneId));
    assert(core->title.pictures);
    for( int i = 0; i < count; i++ )
    {
        int id;
        int frame;
        char const* const name = Title_Sprite(title, i, &id, &frame);
        struct ToriRS_Sprite* const from = name ? CacheProvider_SpriteGet(provider, id) : NULL;
        SceneId picture;

        if( !from || frame >= from->frame_count )
            continue;
        picture = Scene_LockMade(core->scene, ToriDraw_SpriteFromToriRSFrame(&from->frames[frame]));
        core->title.pictures[core->title.picture_count++] = picture;
        Title_SetSprite(title, i, picture);
        CacheProvider_SpriteRemove(provider, id);
        CacheProvider_SpriteNameMapRemove(provider, name);
    }
}

static enum ToriRS_TaskStep
title_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Title* const self = (struct Task_Title*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_TitleArt(self->core->title.title));
    take_pictures(self->core);
    Title_Build(self->core->title.title);
    TASK_AWAIT_TASK_IF(self, CreateTask_LoadAccounts(self->core));
    PT_END(&self->pt);
}

static void
title_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Ui(), task);
}

void
GameCore_ShowTitle(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_title = { .step = title_step, .free = title_free };
    struct BootManifest const* const manifest = &core->revision->manifest;
    struct TitleFiles const files = { manifest->revconfig_ui,
                                      manifest->revconfig_cache,
                                      manifest->revconfig_inline };
    struct Task_Title* self;

    if( core->title.title )
        return;
    core->title.title =
        Title_New(Configs_Provider(core->configs), words(core, "enter_credentials"), &files);
    core->title.asks = (struct UITreeHost){ .request = answer_title, .user = core };
    self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_title;
    snprintf(self->task.name, sizeof(self->task.name), "Title");
    self->core = core;
    PT_INIT(&self->pt);
    Strand_Post(core->startup, &self->task);
}

void
GameCore_CloseTitle(struct GameCore* core)
{
    struct TitlePart* const part = &core->title;

    if( !part->title )
        return;
    core->picture.interface = NULL; /* its list */
    core->seen_changed = true;
    Title_Free(part->title);
    for( int i = 0; i < part->picture_count; i++ )
        Scene_Unlock(core->scene, part->pictures[i]);
    ToriMem_Free(ToriMem_Ui(), part->pictures);
    *part = (struct TitlePart){ .title = NULL };
}

/* ---- */

static bool
was_escape_typed(struct LibToriRS_Input const* input)
{
    for( int i = 0; i < input->key_event_count; i++ )
        if( input->key_events[i].key_typed == TORIRS_OSRSKEY_ESCAPE )
            return true;
    return false;
}

/* From the login on, until the title is let go. */
static bool
is_login_running(struct GameCore const* core)
{
    return GameCore_IsLoggingIn(core) || Session_IsInGame(core->session);
}

void
GameCore_TitleInput(struct GameCore* core)
{
    struct TitleRequest const request = Title_HandleInput(
        core->title.title, &core->title.asks, core->device.input, core->device.now_ms);

    if( GameCore_IsLoggingIn(core) && was_escape_typed(core->device.input) )
    {
        GameCore_CancelLogin(core);
        Title_Say(core->title.title, -1, NULL, NULL, NULL);
    }
    if( is_login_running(core) )
        return;
    if( core->accounts )
        GameCore_HandleAccountRequest(core, &request);
    if( core->accounts || request.is != TITLE_REQUEST_LOGIN )
        return;
    Title_Say(core->title.title, -1, NULL, words(core, "connecting"), NULL);
    GameCore_LogIn(core, request.user, request.password);
}

void
GameCore_ListTitle(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct UITreeEmitBuffer* list;
    bool made;

    picture->view.kind = UITREE_EMIT_NONE;
    if( !Title_IsBuilt(core->title.title) )
        return;
    list = Title_ListDrawn(
        core->title.title,
        &core->title.asks,
        core->config.canvas_width,
        core->config.canvas_height,
        GameCore_IsSigningIn(core) || is_login_running(core),
        &made);
    picture->interface = list;
    if( !made )
        return;
    core->seen_changed = true;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].font_id >= 0 )
            list->cmds[i].font_id = GameCore_LoadFont(core, list->cmds[i].font_id);
}

void
GameCore_ShowLoginMessage(
    struct GameCore* core,
    int event)
{
    struct Title* const title = core->title.title;
    char const* line[3];
    char name[48];

    switch( (enum SessionEvent)event )
    {
    case SESSION_LOST_REFUSED:
        say_reply(core, Session_Network(core->session)->login_reply);
        break;
    case SESSION_LOST_KICKED:
    case SESSION_LOST_UPDATING:
        for( int i = 0; i < 3; i++ )
        {
            snprintf(
                name,
                sizeof(name),
                "logout_reason_%d_line%d",
                event == SESSION_LOST_KICKED ? 1 : 2,
                i + 1);
            line[i] = words(core, name);
        }
        Title_Say(title, RS_TITLE_INFO, line[0], line[1], line[2]);
        break;
    case SESSION_LOST_GAVE_UP:
        Title_Say(title, -1, "Connection lost.", "Please log in again.", NULL);
        break;
    default:
        break;
    }
}
