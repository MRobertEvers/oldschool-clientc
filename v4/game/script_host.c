/*
 * HostExec: what a running script asks for, and gets there and then.
 *
 * v3's op code (game/rs_cs2_host.c and its three parts) carries most of it out: it is given
 * GameCore's own varps, stats, inventories, chat, friends and tree. Taken here, before v3 sees
 * them, are
 *   what is shown          v3 loads it; here it gets a Scene id, which is filled later
 *   what the interface is asked: opening one that is only named, its top, what the server lets one
 *   do
 *   an operation picked    it is done at the script's end
 * And what v3's code wants sent or played it writes down (cs2_outbox.h); that is done behind each
 * op, so in the script's own order.
 */
#include "cs2vm2/cs2vm2.h"
#include "duelisteners/due_listeners.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/cs2_outbox.h"
#include "game/interface_changes.h"
#include "game/rs_cs2_host.h"
#include "game/scripts_changes.h"
#include "game/settings_changes.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "settings/settings.h"

#include <assert.h>
#include <stddef.h>

/* The ops of these kinds begin with the component that they are about. A script's own nodes
 * (cc_...) are there; one of a file may be in an interface that nobody has opened. */
static bool
is_component_request(enum CS2VM_HostRequestKind kind)
{
    if( kind >= CS2VM_HOST_REQUEST_IF_SETPOSITION && kind <= CS2VM_HOST_REQUEST_IF_SCRIPT_TRIGGER )
        return kind != CS2VM_HOST_REQUEST_IF_GETTOP;
    switch( kind )
    {
    case CS2VM_HOST_REQUEST_CC_CREATE:
    case CS2VM_HOST_REQUEST_CC_CREATE_CHILD:
    case CS2VM_HOST_REQUEST_CC_DELETEALL:
    case CS2VM_HOST_REQUEST_CC_COPY:
    case CS2VM_HOST_REQUEST_CC_FIND:
    case CS2VM_HOST_REQUEST_CC_FIND_PARAM:
    case CS2VM_HOST_REQUEST_CC_QUERY:
    case CS2VM_HOST_REQUEST_IF_FIND:
    case CS2VM_HOST_REQUEST_IF_QUERY:
        return true;
    default:
        return false;
    }
}
_Static_assert(
    offsetof(
        struct CS2VM_HostRequest_CC_CREATE,
        parent_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_CC_COPY,
            parent_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_CC_FIND,
            parent_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_CC_FIND_PARAM,
            layer_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_CC_QUERY,
            parent_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_IF_QUERY,
            uid) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_IF_SETPOSITION,
            component_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_IF_SETONVARTRANSMIT,
            component_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_IF_SETOBJECT,
            component_id) == 0 &&
        offsetof(
            struct CS2VM_HostRequest_IF_SCRIPT_TRIGGER,
            component_id) == 0,
    "the component is the first field");

/* ---- what is shown ---- */

static void
set_model(
    struct GameCore* core,
    int component,
    enum CS2VM_ModelKind kind,
    int id)
{
    int32_t const node = Interface_FindNode(core->interface, component);

    if( node < 0 )
        return;
    switch( kind )
    {
    case CS2VM_MODEL_KIND_PLAIN:
        GameCore_ShowModelOnComponent(core, node, COMPONENT_MODEL_CACHE, id);
        break;
    case CS2VM_MODEL_KIND_LOC:
        GameCore_ShowModelOnComponent(core, node, COMPONENT_MODEL_LOC, id);
        break;
    case CS2VM_MODEL_KIND_NPC_HEAD:
        if( id >= 0 )
            GameCore_ShowModelOnComponent(core, node, COMPONENT_MODEL_NPC_HEAD, id);
        break;
    case CS2VM_MODEL_KIND_PLAYER_HEAD:
    case CS2VM_MODEL_KIND_PLAYER_SELF:
    case CS2VM_MODEL_KIND_PLAYER_CHATHEAD:
        GameCore_ShowModelOnComponent(core, node, COMPONENT_MODEL_PLAYER_HEAD, 0);
        break;
    default:
        break;
    }
}

static void
set_object(
    struct GameCore* core,
    int component,
    int obj,
    int count,
    int number)
{
    int32_t const node = Interface_FindNode(core->interface, component);

    if( node >= 0 )
        GameCore_SetComponentObj(core, node, obj, count, number);
}

static void
set_anim(
    struct GameCore* core,
    int component,
    int sequence)
{
    int32_t const node = Interface_FindNode(core->interface, component);

    if( node >= 0 )
        GameCore_SetComponentAnim(core, node, sequence);
}

static void
set_sprite(
    struct GameCore* core,
    int component,
    int graphic)
{
    int32_t const node = Interface_FindNode(core->interface, component);
    int const sprite = GameCore_LockComponentSprite(core, graphic);

    if( node >= 0 )
        Interface_SetSprite(core->interface, node, sprite);
}

static void
set_font(
    struct GameCore* core,
    int component,
    int font)
{
    int32_t const node = Interface_FindNode(core->interface, component);
    int const name = GameCore_LockComponentFont(core, font);

    if( node >= 0 )
        Interface_SetFont(core->interface, node, name);
}

/* ---- an operation that a script picks ---- */

static int
queue_component_operation(
    struct GameCore* core,
    int32_t node,
    int op)
{
    if( node < 0 )
        return CS2VM_EXECNO_ERROR; /* as the reference: the script ends there */
    DueListeners_AddOperation(core->due_listeners, node, op);
    return CS2VM_EXECNO_OK;
}

/* ---- HostExec ---- */

static bool
writes_label_list(struct CS2VM_HostRequest const* request)
{
    int const list =
        request->u.STRINGVECTOR_ADD.int_args[0]; /* every one of them has the same fields */

    return (list == 3 || list == 4) && request->kind != CS2VM_HOST_REQUEST_STRINGVECTOR_GET &&
           request->kind != CS2VM_HOST_REQUEST_STRINGVECTOR_SIZE &&
           request->kind != CS2VM_HOST_REQUEST_STRINGVECTOR_CONTAINS;
}

static int
target_mask(
    struct GameCore* core,
    struct CS2VM2_Thread* thread,
    int component)
{
    int const events = (int)Interface_GetEvents(core->interface, component);

    return CS2VM2_PushInt(
        thread, (events >> TORIRS_TARGET_MASK_IF3_SHIFT) & TORIRS_TARGET_MASK_IF3_BITS);
}

int
GameCore_HandleScriptRequest(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    struct RS_CS2Host* const host = CS2VM_USER(thread);
    struct GameCore* const core = host->world_user;
    int answer;

    if( is_component_request(request->kind) )
        (void)GameCore_FindComponent(core, request->u.IF_FIND.component_id);

#define SET_OBJECT(name)                                                                           \
    case CS2VM_HOST_REQUEST_##name:                                                                \
        set_object(                                                                                \
            core,                                                                                  \
            request->u.name.component_id,                                                          \
            request->u.name.obj_id,                                                                \
            request->u.name.count,                                                                 \
            request->u.name.num_mode);                                                             \
        return CS2VM_EXECNO_OK
#define SET_MODEL(name)                                                                            \
    case CS2VM_HOST_REQUEST_##name:                                                                \
        set_model(                                                                                 \
            core,                                                                                  \
            request->u.name.component_id,                                                          \
            request->u.name.model_kind,                                                            \
            request->u.name.model_id);                                                             \
        return CS2VM_EXECNO_OK
    switch( request->kind )
    {
    case CS2VM_HOST_REQUEST_CC_SETGRAPHIC:
    case CS2VM_HOST_REQUEST_IF_SETGRAPHIC:
        /* The IF_ form has the same fields. */
        set_sprite(
            core, request->u.CC_SETGRAPHIC.component_id, request->u.CC_SETGRAPHIC.graphic_id);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_CC_SETTEXTFONT:
    case CS2VM_HOST_REQUEST_IF_SETTEXTFONT:
        set_font(core, request->u.CC_SETTEXTFONT.component_id, request->u.CC_SETTEXTFONT.font_id);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_CC_SETMODEL:
        set_model(
            core,
            request->u.CC_SETMODEL.component_id,
            CS2VM_MODEL_KIND_PLAIN,
            request->u.CC_SETMODEL.model_id);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_IF_SETMODEL:
        set_model(
            core,
            request->u.IF_SETMODEL.component_id,
            CS2VM_MODEL_KIND_PLAIN,
            request->u.IF_SETMODEL.model_id);
        return CS2VM_EXECNO_OK;
        SET_MODEL(CC_SETNPCHEAD);
        SET_MODEL(CC_SETPLAYERHEAD_SELF);
        SET_MODEL(_1203);
        SET_MODEL(_1204);
        SET_MODEL(CC_SETLOCMODEL);
        SET_MODEL(IF_SETNPCHEAD);
        SET_MODEL(IF_SETPLAYERHEAD_SELF);
        SET_MODEL(_2203);
        SET_MODEL(IF_SETLOCMODEL);
        SET_OBJECT(CC_SETOBJECT);
        SET_OBJECT(CC_SETOBJECT_NONUM);
        SET_OBJECT(CC_SETOBJECT_ALWAYSNUM);
        SET_OBJECT(IF_SETOBJECT);
        SET_OBJECT(IF_SETOBJECT_NONUM);
        SET_OBJECT(IF_SETOBJECT_ALWAYSNUM);
    case CS2VM_HOST_REQUEST_CC_SETMODELANIM:
        set_anim(core, request->u.CC_SETMODELANIM.component_id, request->u.CC_SETMODELANIM.value);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_IF_SETMODELANIM:
        set_anim(core, request->u.IF_SETMODELANIM.component_id, request->u.IF_SETMODELANIM.value);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_SETFEEDBACKSPRITE:
        host->client.feedback_sprite = request->u.SETFEEDBACKSPRITE.args.ints[0];
        host->client.feedback_fade = request->u.SETFEEDBACKSPRITE.args.ints[1] == 1;
        /* step 8: its Scene id, by who draws the mark of a click */
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_CC_TRIGGEROP:
        return queue_component_operation(
            core,
            Interface_FindNode(core->interface, request->u.CC_TRIGGEROP.component_id),
            request->u.CC_TRIGGEROP.op_index);
    case CS2VM_HOST_REQUEST_IF_TRIGGEROP:
        return queue_component_operation(
            core,
            Interface_FindChild(
                core->interface,
                request->u.IF_TRIGGEROP.component_id,
                request->u.IF_TRIGGEROP.sub_id),
            request->u.IF_TRIGGEROP.op_index);

    case CS2VM_HOST_REQUEST_IF_GETTOP:
        return CS2VM2_PushInt(thread, Interface_TopGroup(core->interface));
    case CS2VM_HOST_REQUEST_CC_GETTARGETMASK:
        return target_mask(core, thread, request->u.CC_GETTARGETMASK.component_id);
    case CS2VM_HOST_REQUEST_IF_GETTARGETMASK:
        return target_mask(core, thread, request->u.IF_GETTARGETMASK.component_id);
    default:
        break;
    }
#undef SET_OBJECT
#undef SET_MODEL
    answer = RS_CS2Host_Exec(thread, request);
    GameCore_HandleVarpChanges(core);
    Settings_NoteScriptRequest(core->settings, request->kind);
    GameCore_HandleSettingsChanges(core); /* before its own sound, which is in the outbox */
    if( host->outbox.count > 0 )
        GameCore_HandleScriptOutbox(core);
    if( host->client.pending_open_url[0] )
        GameCore_QueuePageToOpen(core);
    /* The player's own lists of items to leave out and to show: the labels on the ground go by
     * them. */
    if( request->kind >= CS2VM_HOST_REQUEST_STRINGVECTOR_ADD &&
        request->kind <= CS2VM_HOST_REQUEST_STRINGVECTOR_CLEAR && writes_label_list(request) )
        GameCore_InvalidateGroundLabels(core);
    if( request->kind >= CS2VM_HOST_REQUEST_HIGHLIGHT_NPC_SETUP &&
        request->kind <= CS2VM_HOST_REQUEST_HIGHLIGHT_TILE_CLEAR )
        GameCore_NoteHighlightChange(core);
    return answer;
}
