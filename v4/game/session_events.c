/* A session begins or ends: what goes with it. */
#include "game/core.h"
#include "game/device_lock.h"
#include "game/game_core.h"
#include "game/paint.h"
#include "game/rs_cs2_host.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_social.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "playerdata/friends.h"
#include "playerdata/inventories.h"
#include "revision/revision.h"
#include "session/session.h"
#include "session/session_key.h"
#include "world/appearance_cache.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The real client does it as the next login is accepted (rev-239 Statics.method9200), but nothing
 * reads it in between. The stats stay: a login says every one of them. */
static void
reset_player_data(struct GameCore* core)
{
    GameCore_ResetVarps(core);
    PlayerData_ForgetFriends(core->player_data);
    AppearanceCache_Free(core->appearance_cache);
    core->appearance_cache = NULL;
    PlayerSpeeches_Clear(&core->player_speeches);
    ChatBox_ForgetLines(&core->chat_box);
    EnterToChat_SetOpen(&core->enter_to_chat, false);
    GameCore_ResetMenuOptions(core);
    WorldMap_SetHeatmapOn(&core->world_map, false);
    if( core->scene )
        GameCore_SetSky(core, -1); /* nobody says that there is none */
    GameCore_ResetInterface(core);
    GameCore_ResetScripts(core); /* and clans, chats, the exchange */
    if( core->interface )
    {
        GameCore_AddWorldLayer(core);
        GameCore_AddPointerNodes(core);
    }
}

static void
reset_world(struct GameCore* core)
{
    GameCore_ResetWorld(core); /* the map and the actors */
    GameCore_ResetMiniMap(core);
}

/* Who the local player is, and how they look, a server of 2004 has said at the login, and does not
 * say again: Client.java (login, reply 15) forgets nothing of it. A newer one says all anew. */
static void
reset_world_of_resumed_session(struct GameCore* core)
{
    int const local_pid = GameWorld_LocalPid(core->world);

    reset_world(core);
    if( !core->appearance_cache )
        return;
    GameWorld_SetLocalPid(core->world, local_pid);
    AppearanceCache_HandleWorldReset(core->appearance_cache);
}

/* ---- what the next run of the client needs ---- */

_Static_assert(
    sizeof(((struct SessionToKeep*)0)->key) == SESSION_KEY_TEXT_SIZE,
    "the platform sees this size alone");

static void
forget_kept_session(struct GameCore* core)
{
    core->session_to_keep = (struct SessionToKeep){ .user = "" };
    core->session_to_keep_changed = true;
}

/* In every login that the server accepts there is another key, and the one before opens nothing any
 * more. */
void
GameCore_KeepSessionKey(struct GameCore* core)
{
    struct SessionToKeep* const kept = &core->session_to_keep;
    struct SessionKey key;

    forget_kept_session(core);
    if( core->config.is_recording || !Session_FindKey(core->session, &key) )
        return;
    snprintf(kept->user, sizeof(kept->user), "%s", Session_GetUser(core->session));
    SessionKey_WriteText(&key, kept->key);
}

bool
GameCore_TakeSessionToKeep(
    struct GameCore* core,
    struct SessionToKeep* kept)
{
    assert(core);
    assert(kept);
    if( !core->session_to_keep_changed )
        return false;
    core->session_to_keep_changed = false;
    *kept = core->session_to_keep;
    return true;
}

/* ---- */

/* A recording that is over has nobody who would log in again. */
static void
show_title_screen(
    struct GameCore* core,
    enum SessionEvent event)
{
    bool const was_open = Title_IsOpen(&core->title);

    if( core->config.is_recording || !core->cs2 )
        return;
    GameCore_ShowTitle(core);
    /* Who came by --user has not seen the form, and most answers are lines on it: as if he had
     * typed it, as in v3. */
    if( event == SESSION_LOGIN_FAILED && !was_open )
    {
        Title_SetFields(&core->title, core->config.user, core->config.password);
        Title_ShowMessage(&core->title, RS_TITLE_LOGIN_FORM, NULL, NULL, NULL);
    }
    GameCore_ShowLoginMessage(core, event);
}

static void
handle_session_event(
    struct GameCore* core,
    enum SessionEvent event)
{
    switch( event )
    {
    case SESSION_NOTHING:
        break;
    case SESSION_LOGGED_IN:
        /* A login and a lost session taken up again (method9200, method2968): both are sent
         * anew. */
        PlayerData_ForgetInventories(core->player_data);
        if( core->connection_lost && !Session_IsNewLogin(core->session) )
            reset_world_of_resumed_session(core);
        else if( core->connection_lost )
            reset_world(core);
        if( core->connection_lost && Session_IsNewLogin(core->session) )
            reset_player_data(core); /* what was open is opened anew */
        core->connection_lost = false;
        GameCore_ReportDeviceScore(core);
        GameCore_KeepSessionKey(core);
        GameCore_SetLoadingPercent(core, -1); /* GameCore_ResumeEarlierSession */
        /* The servers of 225 to 245.2 never say that the list of friends is there: it always is. */
        if( core->protocol->packetin_wire(PKT_NAME_FRIENDLIST_LOADED) < 0 )
            PlayerData_MarkFriendListLoaded(core->player_data);
        GameCore_CloseTitle(core);
        GameCore_CreateGameframe(core);
        core->logging_in = !core->config.frame_locked && Interface_TopGroup(core->interface) < 0;
        if( core->logging_in )
            GameCore_ShowTextScreen(core, "Loading - please wait.");
        core->cs2->staff_mod_level = Session_Player(core->session).staff_mod_level;
        core->cs2->member = Session_Player(core->session).member;
        break;
    case SESSION_RECONNECT_NOW:
        GameCore_RetryLogin(core);
        break;
    case SESSION_LOGIN_FAILED:
        TORIRS_LOG("login: refused, reply %d\n", Session_LoginReply(core->session));
        show_title_screen(core, event);
        break;
    case SESSION_CONNECTION_LOST:
        core->connection_lost = true; /* what he saw last stays, under "Connection lost" */
        break;
    case SESSION_WORLD_HOP:
    case SESSION_LOGGED_OUT:
    case SESSION_KICKED:
    case SESSION_SERVER_UPDATING:
    case SESSION_RECONNECT_FAILED:
    case SESSION_RECONNECT_REFUSED:
        core->connection_lost = false; /* nobody dials any more */
        forget_kept_session(core);
        GameCore_SetLoadingPercent(core, -1);
        GameCore_CancelLogin(core);
        reset_world(core);
        reset_player_data(core);
        GameCore_StopAllSound(core); /* after a lost link the song goes on, as in v3 */
        if( event != SESSION_WORLD_HOP )
            show_title_screen(core, event);
        break;
    }
}

void
GameCore_HandleSessionEvents(struct GameCore* core)
{
    enum SessionEvent event;

    assert(core);
    while( (event = Session_TakeEvent(core->session)) != SESSION_NOTHING )
        handle_session_event(core, event);
}
