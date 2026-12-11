#include "rs_if1_buttons.h"

#include "app.h"
#include "revconfig/revconfig.h"
#include "rs_clientcode.h"
#include "rs_ui_slots.h"
#include "ui/uitree.h"
#include "varp/varp_manager.h"

#include <assert.h>
#include <stdio.h>

/* IF1 value-script opcode 5 = "read varp"; a button whose first script starts
 * with it toggles/selects that varp (reference TOGGLE_BUTTON/SELECT_BUTTON). */
static int
button_varp_id(struct UITree const* tree, int c)
{
    int* const* const scripts = UITree_CompScripts(tree, c);
    int const* const lengths = UITree_CompScriptsLengths(tree, c);
    if( UITree_CompScriptsCount(tree, c) <= 0 || !scripts || !scripts[0] )
        return -1;
    if( !lengths || lengths[0] < 2 )
        return -1;
    if( scripts[0][0] != 5 )
        return -1;
    return scripts[0][1];
}

static void
sink_if_button(
    struct App* app,
    int com_id)
{
    if( app->button_sink.if_button )
        app->button_sink.if_button(app->button_sink.user, com_id);
}

int
RS_IF1_ApplyButtonClick(
    struct App* app,
    int com_id,
    int action)
{
    int32_t idx;
    int c;

    assert(app);
    idx = UITree_FindByComponentId(app->tree, com_id);
    if( idx < 0 )
        return 0;
    c = idx;

    switch( action )
    {
    case REVCONFIG_MINIMENU_IF_BUTTON:
    {
        int notify = 1;
        /* client_code is an old-gen (IF1) baked behavior; modern components
         * never carry one. An IF1 component keeps it under the cs2 VM too:
         * OS1 (rev 1) runs cs2 with IF1 panels, and its design panel's Accept
         * (326) is what sends IDK_SAVEDESIGN. */
        if( UITree_CompClientCode(app->tree, c) > 0 )
            notify = RS_ClientCode_Button(app, app->tree, c);
        if( notify )
            sink_if_button(app, com_id);
        RedrawRequest_Raise(&app->redraw_request);
        return 1;
    }

    case REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE:
    {
        int varp = button_varp_id(app->tree, c);
        sink_if_button(app, com_id);
        if( varp >= 0 )
        {
            int value = VarPManager_GetVarp(&app->varps, varp);
            VarPManager_SetVarpOptimistic(&app->varps, varp, 1 - value);
        }
        RedrawRequest_Raise(&app->redraw_request);
        return 1;
    }

    case REVCONFIG_MINIMENU_IF_BUTTON_SELECT:
    {
        int varp = button_varp_id(app->tree, c);
        sink_if_button(app, com_id);
        if( varp >= 0 && UITree_CompScriptOperand(app->tree, c) && UITree_CompComparatorCount(app->tree, c) > 0 )
        {
            int target = UITree_CompScriptOperand(app->tree, c)[0];
            if( VarPManager_GetVarp(&app->varps, varp) != target )
                VarPManager_SetVarpOptimistic(&app->varps, varp, target);
        }
        RedrawRequest_Raise(&app->redraw_request);
        return 1;
    }

    case REVCONFIG_MINIMENU_RESUME_PAUSEBUTTON:
        /* One resume per pause. The reference gates the whole of action 30 on
         * having no answer outstanding, so a second click on a prompt that is
         * already saying "Please wait..." sends nothing — two resumes for one
         * p_pausebutton would otherwise skip the page after next. */
        if( UITree_PausePendingActive(app->tree) )
            return 1;
        if( app->button_sink.resume_pausebutton )
            app->button_sink.resume_pausebutton(app->button_sink.user, com_id);
        /* The click has gone; the prompt now says "Please wait..." until the
         * server's next page (or its close) lands. */
        UITree_SetPausePending(app->tree, com_id);
        /* Reference waits for the server's next dialog page; offline, clear
         * the dialog so "Click here to continue" still does something. */
        if( !app->button_sink.resume_pausebutton && app->slots.chat_com_id != -1 )
            RS_UISlots_CloseModal(app);
        RedrawRequest_Raise(&app->redraw_request);
        return 1;

    case REVCONFIG_MINIMENU_CLOSE_MODAL:
        RS_UISlots_CloseModal(app);
        /* A local close click notifies the server (reference CLOSE_MODAL);
         * server-initiated IF_CLOSE does not echo. Reuses the pausebutton
         * sink slot's App so app.c can route it. */
        if( app->button_sink.close_modal )
            app->button_sink.close_modal(app->button_sink.user);
        return 1;

    default:
        return 0;
    }
}
