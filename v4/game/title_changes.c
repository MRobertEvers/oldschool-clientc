/* The title screen in the game: when it comes and goes, the login that the player asks for, its
 * list, and what it says of a login. */
#include "game/account_part.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/sound_part.h"
#include "game/title_fire.h"
#include "revision/revision.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>

#define VOLUME_MOST 100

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
        Title_Say(&core->title, said->screen, said->line[0], said->line[1], said->line[2]);
        return;
    }
    snprintf(unknown, sizeof(unknown), "The server refused: %d.", reply);
    Title_Say(&core->title, -1, unknown, NULL, NULL);
}

/* ---- it comes and goes ---- */

void
GameCore_ShowTitle(struct GameCore* core)
{
    if( Title_IsOpen(&core->title) )
        return;
    Title_Open(&core->title, words(core, "enter_credentials"));
    GameCore_StartTitleTask(core);
}

void
GameCore_CloseTitle(struct GameCore* core)
{
    if( !Title_IsOpen(&core->title) )
        return;
    core->picture.interface = NULL; /* its list */
    core->seen_changed = true;
    GameCore_PutOutTitleFire(core);
    Title_Close(&core->title);
    GameCore_AnswerTitle(core);
}

/* ---- its song ---- */

/* Is it on, and can it be heard? */
static bool
is_music_heard(struct RS_CS2Host const* host)
{
    return !RS_CS2Host_GetOption(
               host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED) &&
           RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) >
               0 &&
           RS_CS2Host_GetOption(host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) > 0;
}

/* As v3: who switches it on wants to hear it, and a new client has no volume. */
void
GameCore_ToggleTitleMusic(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    bool const off = is_music_heard(host);

    RS_CS2Host_SetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED, off);
    if( off )
        return;
    if( RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) <= 0 )
        RS_CS2Host_SetOption(
            host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME, VOLUME_MOST);
    if( RS_CS2Host_GetOption(host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) <= 0 )
        RS_CS2Host_SetOption(host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, VOLUME_MOST);
}

/* It goes on into the world, until the server's first song. */
void
GameCore_StepTitle(struct GameCore* core)
{
    enum RS_TitleMusicStep step;

    if( core->starting || !core->cs2 )
        return;
    GameCore_StepTitleFire(core);
    if( Title_IsOpen(&core->title) )
        Title_SetMusic(&core->title, is_music_heard(core->cs2));
    if( Title_Song(&core->title) >= 0 )
        RS_TitleMusic_SetSong(&core->title_music, Title_Song(&core->title));
    step = RS_TitleMusic_Step(
        &core->title_music,
        Title_IsOpen(&core->title),
        RS_CS2Host_GetOption(
            core->cs2, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED) != 0);
    if( step == RS_TITLE_MUSIC_PLAY )
        GameCore_PlaySong(core, RS_TitleMusic_Song(&core->title_music), -1, 0, 0);
    else if( step == RS_TITLE_MUSIC_STOP )
        GameCore_StopSong(core, 0);
}

/* ---- a frame ---- */

/* From the login on, until the title is let go. */
static bool
is_login_running(struct GameCore const* core)
{
    return GameCore_IsLoggingIn(core) || Session_IsInGame(core->session);
}

void
GameCore_HandlePlayerRequest(
    struct GameCore* core,
    struct TitleRequest const* asked)
{
    if( is_login_running(core) )
        return;
    if( core->accounts )
        GameCore_HandleAccountRequest(core, asked);
    else if( asked->kind == TITLE_LOG_IN )
    {
        Title_Say(&core->title, -1, NULL, words(core, "connecting"), NULL);
        GameCore_LogIn(core, asked->user, asked->password);
    }
}

void
GameCore_HandleTitleInput(struct GameCore* core)
{
    Title_HandleInput(&core->title, core->device.input, core->device.now_ms);
    GameCore_AnswerTitle(core);
}

void
GameCore_ListTitle(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct UITreeEmitBuffer* list;
    bool made;

    picture->view.kind = UITREE_EMIT_NONE;
    if( !Title_IsShown(&core->title) )
        return;
    list = Title_ListDrawn(
        &core->title,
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
    struct Title* const title = &core->title;
    char const* line[3];
    char name[48];

    switch( (enum SessionEvent)event )
    {
    case SESSION_LOST_REFUSED:
        say_reply(core, Session_LoginReply(core->session));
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
        Title_Say(&core->title, -1, NULL, words(core, "connecting"), NULL);
        return;
    }
    snprintf(line, sizeof(line), "Your profile will be transferred in: %d seconds.", seconds);
    Title_Say(&core->title, -1, "You have only just left another world.", line, NULL);
}
