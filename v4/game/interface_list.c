/* The interface's part of the CommandList, and what v3's walk over the tree asks for it. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/chat_changes.h"
#include "game/component_buttons_2004.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "torirs_viewport_letterbox.h"
#include "ui/uitree_host.h"

#include <assert.h>
#include <stdio.h>

/* ---- what the tree does not know ---- */

static int
answer_obj_name(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct ToriRS_Objtype const* type;

    if( request->u.get_obj_name.obj_id < 0 )
        return 0;
    type = Configs_Obj(core->configs, request->u.get_obj_name.obj_id);
    snprintf(request->u.get_obj_name.out, (size_t)request->u.get_obj_name.cap, "%s", type->name);
    if( request->u.get_obj_name.out_stackable )
        *request->u.get_obj_name.out_stackable = type->stackable ? 1 : 0;
    return 1;
}

/* A script said how far the view may be stretched; the rest of the box is black. */
static int
answer_letterbox(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct RS_CS2Host const* const said = core->cs2;
    struct ToriRS_ViewportClamp const clamp = { said->viewport_fov_min,
                                                said->viewport_fov_max_clamp,
                                                said->viewport_aspect_min,
                                                said->viewport_aspect_max };
    int const width = request->u.get_world_letterbox.box_w;
    int const height = request->u.get_world_letterbox.box_h;
    struct ToriRS_ViewportLetterbox box;

    ToriRS_ViewportLetterboxCompute(
        0, 0, width, height, said->viewport_zoom_near, said->viewport_zoom_far, &clamp, &box);
    *request->u.get_world_letterbox.out_x = box.x;
    *request->u.get_world_letterbox.out_y = box.y;
    *request->u.get_world_letterbox.out_w = box.w;
    *request->u.get_world_letterbox.out_h = box.h;
    return box.w != width || box.h != height;
}

/* 0: another one is armed, or none. */
static int
answer_selected_icon(
    struct GameCore* core,
    struct UITreeHostRequest const* request)
{
    struct UITargetSelectObj const* const armed = &core->pointer.armed.obj;

    if( !armed->active || armed->component_id != request->u.get_inv_select_icon.com_id ||
        armed->slot != request->u.get_inv_select_icon.slot )
        return 0;
    return GameCore_LockItemIcon(
        core,
        request->u.get_inv_select_icon.obj_id,
        request->u.get_inv_select_icon.count,
        SCENE_ICON_WHITE);
}

int
GameCore_AnswerTreeRequest(
    void* user,
    struct UITreeHostRequest* request)
{
    struct GameCore* const core = user;
    int answer;

    if( Pointer_AnswerTree(&core->pointer, request, &answer) ||
        GameCore_AnswerTreeRequest2004(core, request, &answer) ||
        Interface_AnswerGameframeRequest(core->interface, request, &answer) )
        return answer;
    switch( request->kind )
    {
    case UITREE_HOST_GET_OBJ_NAME:
        return answer_obj_name(core, request);
    case UITREE_HOST_GET_OBJ_ICON_PLAIN:
        return GameCore_LockItemIcon(
            core,
            request->u.get_obj_icon_plain.obj_id,
            request->u.get_obj_icon_plain.count,
            SCENE_ICON_PLAIN);
    case UITREE_HOST_GET_OBJ_ICON_BORDERED:
        return GameCore_LockItemIcon(
            core,
            request->u.get_obj_icon_bordered.obj_id,
            request->u.get_obj_icon_bordered.count,
            SCENE_ICON_BLACK);
    case UITREE_HOST_GET_INV_COUNT_FONT:
        return GameCore_LockComponentFont(core, Revision_FindFont(core->revision, "p11"));
    case UITREE_HOST_GET_IF_EVENTS:
        return (int)Interface_GetEvents(core->interface, request->u.get_if_events.com_id);
    case UITREE_HOST_GET_WORLD_LETTERBOX:
        return answer_letterbox(core, request);
    case UITREE_HOST_GET_INV_SELECT_ICON:
        return answer_selected_icon(core, request);
    case UITREE_HOST_GET_MINIMAP_STATE:
    case UITREE_HOST_GET_MINIMAP_HIDDEN:
    case UITREE_HOST_GET_COMPASS_HIDDEN:
        return GameCore_AnswerTreeMinimapRequest(core, request);
    case UITREE_HOST_GET_ENTITY_OVERLAYS:
        return GameCore_AnswerTreeOverlaysRequest(core, request);
    case UITREE_HOST_GET_INKWELL:
        return GameCore_AnswerTreeTapRequest(core, request);
    case UITREE_HOST_GET_DEBUG_OVERLAY: /* v3 keeps its own windows in the same list */
        return GameCore_AnswerTreeSettingsPickers(core, request);
    case UITREE_HOST_GET_CANVAS_OVERLAYS:
        return GameCore_AnswerTreePluginsRequest(core, request);
    case UITREE_HOST_GET_STATIC_SPRITE_SCENE:
        return GameCore_GetClientSprite(core, (enum StaticSpriteSlot)request->u.static_sprite.slot);
    case UITREE_HOST_GET_SCROLLBAR_SCENE:
        return GameCore_GetClientSprite(core, STATIC_SPRITE_SCROLLBAR);
    case UITREE_HOST_GET_TITLE_SCREEN:
        return -1;
    case UITREE_HOST_GET_WORLDMAP_TILES:
    case UITREE_HOST_GET_WORLDMAP_OVERVIEW:
        return 0; /* its entry is filled at Paint */
    default:
        return 0;
    }
}

/* ---- the list ---- */

/* The world alone, as large as the canvas. */
static void
list_world_only(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;

    picture->world_entry = (struct UITreeEmitDesc){ .kind = UITREE_EMIT_WORLD,
                                                    .w = core->config.canvas_width,
                                                    .h = core->config.canvas_height };
    picture->world_entry.clip.w = picture->world_entry.w;
    picture->world_entry.clip.h = picture->world_entry.h;
    GameCore_BindWorldMapEntry(core, NULL);
}

void
GameCore_BuildInterfaceList(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct Interface* const ui = core->interface;
    bool const title = Title_IsOpen(&core->title);
    enum InterfaceListChange change;
    struct UITreeEmitBuffer* list;

    assert(core);
    GameCore_UpdateReadyInterfaceAssets(core);
    picture->interface_list = NULL;
    if( title || core->logging_in || !ui || Interface_TopGroup(ui) < 0 )
    {
        core->strip_width = 0;
        if( ui )
            Interface_SkipList(ui);
        if( title )
            GameCore_BuildTitleList(core);
        else
            list_world_only(core);
        return;
    }
    GameCore_UpdateChatBox(core);
    GameCore_CoverClosedChatLine(core);
    Interface_PrepareList(ui);
    GameCore_HandleInterfaceRequests(core);
    list = Interface_BuildDrawList(
        ui, &core->tree_host, core->pointer.interaction.published_hover_com_id, &change);
    picture->interface_list = list;
    core->picture_dirty |= change != INTERFACE_LIST_SAME;
    if( change != INTERFACE_LIST_NEW )
        return;
    picture->interface_version++;
    picture->world_entry.kind = UITREE_EMIT_NONE; /* its size stays: the camera has it */
    if( Interface_GetWorldEntry(ui) )
        picture->world_entry = *Interface_GetWorldEntry(ui);
    core->strip_width = Interface_MeasureRightStrip(ui);
    GameCore_BindMiniMapEntries(core, list);
    GameCore_BindOverlaysEntry(core, list);
    GameCore_BindPluginEntries(core, list);
    GameCore_BindWorldMapEntry(core, list);
}
