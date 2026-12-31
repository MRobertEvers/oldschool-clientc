/* A session begins or ends: what goes with it. */
#include "game/core.h"
#include "game/paint.h"
#include "game/rs_cs2_host.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "revision/revision.h"
#include "session/session.h"
#include "world/old_players.h"

#include <assert.h>
#include <string.h>

/* The real client does it as the next login is accepted (rev-239 Statics.method9200), but nothing
 * reads it in between. The stats stay: a login says every one of them. */
static void
forget_player(struct GameCore* core)
{
    GameCore_ResetVarps(core);
    RS_Social_ResetForLogin(&core->friends);
    OldPlayers_Free(core->old_players);
    core->old_players = NULL;
    RS_Chat_Free(&core->chat);
    core->chat.message_count = 0;
    GameCore_ForgetPlayerOps(core);
    WorldMap_SetHeat(&core->world_map, false);
    if( core->scene )
        GameCore_SetSky(core, -1); /* nobody says that there is none */
    RS_InteractionMode_Reset(&core->interaction_modes);
    memset(&core->hidden_ops, 0, sizeof(core->hidden_ops));
    GameCore_ForgetInterface(core);
    GameCore_ForgetScripts(core); /* and clans, chats, the exchange */
    if( core->interface )
    {
        GameCore_OpenOverlays(core);
        GameCore_InitPointerInput(core);
    }
}

static void
forget_world(struct GameCore* core)
{
    GameCore_ClearWorld(core); /* the map and the actors */
    GameCore_ForgetMiniMap(core);
}

/* A recording that is over has nobody who would log in again. */
static void
show_title(
    struct GameCore* core,
    enum SessionEvent event)
{
    bool const was_open = Title_IsOpen(&core->title);

    if( core->config.is_recording || !core->cs2 )
        return;
    GameCore_ShowTitle(core);
    /* Who came by --user has not seen the form, and most answers are lines on it: as if he had
     * typed it, as in v3. */
    if( event == SESSION_LOST_REFUSED && !was_open )
    {
        Title_SetFields(&core->title, core->config.user, core->config.password);
        Title_Say(&core->title, RS_TITLE_LOGIN_FORM, NULL, NULL, NULL);
    }
    GameCore_ShowLoginMessage(core, event);
}

static void
session_event(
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
        InvManager_Free(&core->invs);
        if( core->link_lost )
            forget_world(core);
        if( core->link_lost && Session_IsNewLogin(core->session) )
            forget_player(core); /* what was open is opened anew */
        core->link_lost = false;
        /* The servers of 225 to 245.2 never say that the list of friends is there: it always is. */
        if( core->revision->protocol->packetin_wire(PKT_NAME_FRIENDLIST_LOADED) < 0 )
            core->friends.server_status = RS_SOCIAL_SERVER_CONNECTED;
        GameCore_CloseTitle(core);
        GameCore_OpenFrame(core);
        core->logging_in = !core->config.frame_locked && Interface_TopGroup(core->interface) < 0;
        if( core->logging_in )
            GameCore_ShowTextScreen(core, "Loading - please wait.");
        core->cs2->staff_mod_level = Session_Player(core->session).staff_mod_level;
        core->cs2->member = Session_Player(core->session).member;
        break;
    case SESSION_DIAL_AGAIN:
        GameCore_LogInAgain(core);
        break;
    case SESSION_LOST_REFUSED:
        TORIRS_LOG("login: refused, reply %d\n", Session_LoginReply(core->session));
        show_title(core, event);
        break;
    case SESSION_LOST_LINK:
        core->link_lost = true; /* what he saw last stays, under "Connection lost" */
        break;
    case SESSION_LOST_HOP:
    case SESSION_LOST_LOGGED_OUT:
    case SESSION_LOST_KICKED:
    case SESSION_LOST_UPDATING:
    case SESSION_LOST_GAVE_UP:
        core->link_lost = false; /* nobody dials any more */
        GameCore_CancelLogin(core);
        forget_world(core);
        forget_player(core);
        GameCore_StopAllSound(core); /* after a lost link the song goes on, as in v3 */
        if( event != SESSION_LOST_HOP )
            show_title(core, event);
        break;
    }
}

void
GameCore_SessionEvents(struct GameCore* core)
{
    enum SessionEvent event;

    assert(core);
    while( (event = Session_TakeEvent(core->session)) != SESSION_NOTHING )
        session_event(core, event);
}
