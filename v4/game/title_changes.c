/* The title screen in the game: when it comes and goes, the login that the player asks for, its
 * list, and what it says of a login. */
#include "cmd/cmdbus.h"
#include "game/accounts.h"
#include "game/client_sprites.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/settings_changes.h"
#include "game/sound_changes.h"
#include "game/title_fire.h"
#include "log/torirs_log.h"
#include "platform/platform_credential_form.h"
#include "revision/revision.h"
#include "session/session.h"
#include "settings/settings.h"
#include "toridraw_font.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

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

/* A player who has loaded the page again has asked for no login: "wrong password" would speak of
 * one that they have not typed. What else a server says is of use to them. */
static void
show_session_refused(
    struct GameCore* core,
    int reply)
{
    enum
    {
        WRONG_PASSWORD = 3,
        BAD_SESSION_ID = 10
    };
    bool const says_more = reply >= 0 && reply != WRONG_PASSWORD && reply != BAD_SESSION_ID &&
                           RS_LoginReplies_Get(&core->revision->texts, reply);

    TORIRS_LOG("login: the server does not give the session back, reply %d\n", reply);
    if( says_more )
        show_login_reply(core, reply);
    else if( core->accounts ) /* theirs may have no password: Play Now, or the menu */
        Title_ShowMessage(
            &core->title,
            -1,
            get_revision_text(core, "session_expired"),
            get_revision_text(core, "choose_account"),
            NULL);
    else
        Title_ShowMessage(
            &core->title,
            RS_TITLE_LOGIN_FORM,
            get_revision_text(core, "session_expired"),
            get_revision_text(core, "enter_credentials"),
            NULL);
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
    core->picture_dirty = core->login_form_moved = true;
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

/* ---- fields of the platform over the form ---- */

/* False: its font is not here yet. */
static bool
find_field_boxes(
    struct GameCore* core,
    struct PlatformCredentialForm* form)
{
    struct TitleFieldLine line;

    for( int i = 0; i < RS_TITLE_FIELD_COUNT; i++ )
    {
        union SceneData const* data;

        if( !Title_FindFieldLine(&core->title, (enum RS_TitleField)i, &line) )
            return true;
        data = Scene_GetAsset(core->scene, GameCore_LoadFont(core, line.font));
        if( !data )
            return false;
        form->x[i] = line.x;
        form->y[i] = line.baseline - data->font->line_height;
        form->w[i] = line.width;
        form->h[i] = ToriDraw_FontLineBoxHeight(data->font);
    }
    form->showing = 1;
    return true;
}

bool
GameCore_TakeLoginForm(
    struct GameCore* core,
    struct PlatformCredentialForm* form)
{
    struct RS_Title const* const typed = &core->title.form;
    bool const changed = Title_TakeFormChange(&core->title);

    assert(form);
    if( !changed && !core->login_form_moved )
        return false;
    memset(form, 0, sizeof(*form));
    core->login_form_moved = false;
    if( !Title_IsOpen(&core->title) )
    {
        form->in_game = Session_IsInGame(core->session);
        return true;
    }
    if( Title_IsShown(&core->title) )
        core->login_form_moved = !find_field_boxes(core, form); /* then in the next frame again */
    form->connecting = core->title.connecting;
    form->focus = typed->focus;
    form->password_len = (int)strlen(RS_Title_FieldText(typed, RS_TITLE_FIELD_PASSWORD));
    snprintf(
        form->username,
        sizeof(form->username),
        "%s",
        RS_Title_FieldText(typed, RS_TITLE_FIELD_USERNAME));
    return true;
}

bool
GameCore_HandleLoginFieldCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length)
{
    enum RS_TitleField const field = length > 0 ? ((uint8_t const*)payload)[0] : 0;
    char text[TORIRS_CMD_MAX_PAYLOAD];

    if( type != TORIRS_CMD_INPUT_CREDENTIAL_TEXT && type != TORIRS_CMD_INPUT_CREDENTIAL_FOCUS &&
        type != TORIRS_CMD_INPUT_CREDENTIAL_SUBMIT )
        return false;
    /* What was said of a form that has gone since. */
    if( !Title_HasFocusedField(&core->title) )
        return true;
    if( type == TORIRS_CMD_INPUT_CREDENTIAL_SUBMIT )
    {
        Title_SubmitForm(&core->title);
        return true;
    }
    assert(length > 0);
    assert(field < RS_TITLE_FIELD_COUNT);
    if( type == TORIRS_CMD_INPUT_CREDENTIAL_FOCUS )
    {
        Title_FocusField(&core->title, field);
        return true;
    }
    memcpy(text, (char const*)payload + 1, (size_t)length - 1);
    text[length - 1] = '\0';
    Title_SetFieldText(&core->title, field, text);
    return true;
}

/* ---- what it says ---- */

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
    case SESSION_RECONNECT_REFUSED:
        show_session_refused(core, Session_LoginReply(core->session));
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
        /* The menu has no line for it. */
        Title_ShowMessage(
            title,
            core->accounts ? -1 : RS_TITLE_LOGIN_FORM,
            "Connection lost.",
            "Please log in again.",
            NULL);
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
