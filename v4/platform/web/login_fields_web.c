/*
 * The page's own fields over the login form of the title screen (login_fields.js): where they are,
 * and what was typed or filled into them. That is a command on the bus, as in v3, and nothing of it
 * is kept here.
 */
#include "platform/web/login_fields_web.h"

#include "cmd/cmdbus.h"
#include "game/game_core.h"
#include "log/torirs_log.h"
#include "platform/platform_credential_form.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "platform/web/client_bus.h"

#include <assert.h>
#include <emscripten.h>

void
LoginFields_PlaceOverForm(
    struct PlatformX* px,
    struct GameCore* core)
{
    struct PlatformCredentialForm form;

    if( GameCore_TakeLoginForm(core, &form) )
        PlatformWindow_SetCredentialForm(PlatformX_GetWindow(px), &form);
}

/* `field`: 0 the name, 1 the password. */
EMSCRIPTEN_KEEPALIVE void
WebClient_SetLoginField(
    int field,
    char const* text)
{
    if( !CmdBus_PushCredentialText(WebClient_GetPageBus(), field, text) )
        TORIRS_ERR("login: what was put into field %d is too long\n", field);
}

EMSCRIPTEN_KEEPALIVE void
WebClient_FocusLoginField(int field)
{
    (void)CmdBus_PushCredentialFocus(WebClient_GetPageBus(), field);
}

EMSCRIPTEN_KEEPALIVE void
WebClient_SubmitLoginForm(void)
{
    (void)CmdBus_PushCredentialSubmit(WebClient_GetPageBus());
}
