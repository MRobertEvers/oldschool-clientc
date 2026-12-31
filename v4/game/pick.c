/* What is under the pointer in the world: the last picture, for pointer/pick.h to look at. */
#include "pointer/pick.h"

#include "game/core.h"
#include "render/torirs_render.h"
#include "scene/scene.h"
#include "world/game_world.h"

/* Where the world is in the picture, and from where it is seen. False: it has none. */
static bool
find_world(
    struct GameCore* core,
    struct ToriRS_RenderCommand_Begin3D* world)
{
    struct ToriRS_Frame frame = core->picture.v3_frame; /* a walk moves its cursors */
    struct ToriRS_RenderCommand command;

    ToriRS_FrameSetScene(&frame, Scene_GetToriDrawScene(core->scene));
    ToriRS_FrameBegin(&frame);
    while( ToriRS_FrameNextCommand(&frame, &command) )
        if( command.kind == TORIRSRC_BEGIN_3D )
        {
            *world = command.u.begin_3d;
            return true;
        }
    return false;
}

void
GameCore_PickUnderPointer(struct GameCore* core)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct Picture const* const picture = &core->picture;
    struct LibToriRS_Input const* const in = core->device.input;
    /* The menu is of where the button went down, however far the mouse is by now (rev-239
     * class497.mousePressed, client.method1893). */
    bool const menu = in->curr.mouse_button_down[TORIRSM_RIGHT] != 0;
    int const x = menu ? in->press_origin_x[TORIRSM_RIGHT] : in->curr.mouse_x;
    int const y = menu ? in->press_origin_y[TORIRSM_RIGHT] : in->curr.mouse_y;
    struct ToriRS_RenderCommand_Begin3D world;

    PointerPicks_Clear(&core->pointer.picked);
    if( !core->interface || !picture->world_order || view->kind != UITREE_EMIT_WORLD ||
        !(Device_HasPointer(&core->device) || in->curr.mouse_button_up[TORIRSM_LEFT]) ||
        x < view->x || y < view->y || x >= view->x + view->w || y >= view->y + view->h ||
        !find_world(core, &world) )
        return;
    PointerPicks_HitTest(
        &core->pointer.picked,
        core->world,
        &(struct PickView){ .scene = core->scene,
                            .world = &world,
                            .listed = picture->world_order,
                            .painter = core->painter,
                            .drawn = core->painter_maps,
                            .decks = picture->decks,
                            .eye_x = picture->zone_x * 1024 + picture->v3_frame.cam_x,
                            .eye_y = picture->v3_frame.cam_y,
                            .eye_z = picture->zone_z * 1024 + picture->v3_frame.cam_z,
                            .in_no_order = core->features.renderer.has_depth_test },
        x,
        y);
}

struct WorldEntity_Scenery const*
GameCore_FindLoc(
    struct GameCore* core,
    int entity,
    int* view)
{
    return PointerPicks_FindLoc(&core->pointer.picked, core->world, entity, view);
}
