/* The title screen in the game: when it comes and goes, the login that the player asks for, its
 * list, and what it says of a login. */
#include "game/accounts.h"
#include "game/core.h"
#include "game/settings_changes.h"
#include "game/sound_changes.h"
#include "game/title_fire.h"
#include "revision/revision.h"
#include "session/session.h"
#include "settings/settings.h"

#include <assert.h>
#include <stdio.h>

/* By the revision's name for them. NULL: it has none. */
static char const*
get_revision_text(
    struct GameCore const* core,
    char const* name)
{
    return RS_LoginReplies_String(&core->revision->texts, name);
}

/* What the server answered to a login. */
static void
show_login_reply(
    struct GameCore* core,
    int reply)
{
    struct RS_LoginReply const* const said = RS_LoginReplies_Get(&core->revision->texts, reply);
    char unknown[64];

    if( said )
    {
        Title_ShowMessage(&core->title, said->screen, said->line[0], said->line[1], said->line[2]);
        return;
    }
    snprintf(unknown, sizeof(unknown), "The server refused: %d.", reply);
    Title_ShowMessage(&core->title, -1, unknown, NULL, NULL);
}

/* ---- it comes and goes ---- */

void
GameCore_ShowTitle(struct GameCore* core)
{
    if( Title_IsOpen(&core->title) )
        return;
    Title_Open(&core->title, get_revision_text(core, "enter_credentials"));
    GameCore_StartTitleTask(core);
}

void
GameCore_CloseTitle(struct GameCore* core)
{
    if( !Title_IsOpen(&core->title) )
        return;
    core->picture.interface_list = NULL; /* its list */
    core->picture_dirty = true;
    GameCore_FreeTitleFire(core);
    Title_Close(&core->title);
    GameCore_HandleTitleRequests(core);
}

/* ---- its song ---- */

void
GameCore_ToggleTitleMusic(struct GameCore* core)
{
    Settings_ToggleTitleMusic(core->settings);
    GameCore_HandleSettingsChanges(core);
}

/* It goes on into the world, until the server's first song. */
void
GameCore_StepTitle(struct GameCore* core)
{
    enum RS_TitleMusicStep step;

    if( core->starting )
        return;
    GameCore_StepTitleFire(core);
    if( Title_IsOpen(&core->title) )
        Title_SetMusicOn(&core->title, Settings_IsTitleMusicAudible(core->settings));
    if( Title_GetSong(&core->title) >= 0 )
        RS_TitleMusic_SetSong(&core->title_music, Title_GetSong(&core->title));
    step = RS_TitleMusic_Step(
        &core->title_music, Title_IsOpen(&core->title), !Settings_IsTitleMusicOn(core->settings));
    if( step == RS_TITLE_MUSIC_PLAY )
        GameCore_PlaySong(core, RS_TitleMusic_Song(&core->title_music), -1, 0, 0);
    else if( step == RS_TITLE_MUSIC_STOP )
        GameCore_StopSong(core, 0);
}

/* ---- a frame ---- */

/* From the login on, until the title is let go. */
static bool
is_login_or_session_active(struct GameCore const* core)
{
    return GameCore_IsLoggingIn(core) || Session_IsInGame(core->session);
}

void
GameCore_HandleTitlePlayerRequest(
    struct GameCore* core,
    struct TitleRequest const* asked)
{
    if( is_login_or_session_active(core) )
        return;
    if( core->accounts )
        GameCore_HandleAccountRequest(core, asked);
    else if( asked->kind == TITLE_LOG_IN )
    {
        Title_ShowMessage(&core->title, -1, NULL, get_revision_text(core, "connecting"), NULL);
        GameCore_LogIn(core, asked->user, asked->password);
    }
}

void
GameCore_HandleTitleInput(struct GameCore* core)
{
    Title_HandleInput(&core->title, core->device.input, core->device.now_ms);
    GameCore_HandleTitleRequests(core);
}

void
GameCore_BuildTitleList(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct UITreeEmitBuffer* list;
    bool made;

    picture->world_entry.kind = UITREE_EMIT_NONE;
    if( !Title_IsShown(&core->title) )
        return;
    list = Title_BuildDrawList(
        &core->title,
        core->config.canvas_width,
        core->config.canvas_height,
        GameCore_IsSigningIn(core) || is_login_or_session_active(core),
        &made);
    picture->interface_list = list;
    if( !made )
        return;
    core->picture_dirty = true;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].font_id >= 0 )
            list->cmds[i].font_id = GameCore_LoadFont(core, list->cmds[i].font_id);
}

void
GameCore_ShowLoginMessage(
    struct GameCore* core,
    int event)
{
    struct Title* const title = &core->title;
    char const* line[3];
    char name[48];

    switch( (enum SessionEvent)event )
    {
    case SESSION_LOGIN_FAILED:
        show_login_reply(core, Session_LoginReply(core->session));
        break;
    case SESSION_KICKED:
    case SESSION_SERVER_UPDATING:
        for( int i = 0; i < 3; i++ )
        {
            snprintf(
                name,
                sizeof(name),
                "logout_reason_%d_line%d",
                event == SESSION_KICKED ? 1 : 2,
                i + 1);
            line[i] = get_revision_text(core, name);
        }
        Title_ShowMessage(title, RS_TITLE_INFO, line[0], line[1], line[2]);
        break;
    case SESSION_RECONNECT_FAILED:
        Title_ShowMessage(title, -1, "Connection lost.", "Please log in again.", NULL);
        break;
    default:
        break;
    }
}

/* The words are the clients' own, 2004's and 2013's. */
void
GameCore_ShowLoginPause(
    struct GameCore* core,
    int seconds)
{
    char line[64];

    if( !Title_IsOpen(&core->title) )
        return;
    if( seconds < 0 )
    {
        Title_ShowMessage(&core->title, -1, NULL, get_revision_text(core, "connecting"), NULL);
        return;
    }
    snprintf(line, sizeof(line), "Your profile will be transferred in: %d seconds.", seconds);
    Title_ShowMessage(&core->title, -1, "You have only just left another world.", line, NULL);
}
