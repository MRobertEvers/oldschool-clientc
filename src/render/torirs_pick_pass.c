#include "render/torirs_pick_pass.h"

#include "render/torirs_frame.h"
#include "render/torirs_render.h"
#include "toridraw.h"
#include "toridraw_raster_kernel.h"

#include <assert.h>

/* The test a lane makes of a model it has just projected. */
static bool
pick_pass_hit(
    struct ToriDraw_Scene* scene,
    struct ToriRS_RenderCommand_Model const* model,
    struct ToriDraw_ViewPort* view_port,
    int const point[2])
{
    if( model->pick_aabb )
        return ToriDraw_ProjectedModelBoxHitTest(scene, model->model, view_port, point[0], point[1]);
    if( model->pick_terrain )
        return ToriDraw_ProjectedTileMouseHitTest(scene, model->model, view_port, point[0], point[1]);
    return ToriDraw_ProjectedModelMouseHitTest(scene, model->model, view_port, point[0], point[1]);
}

static void
pick_pass_model(
    struct ToriDraw_Scene* scene,
    struct ToriRS_RenderCommand_Begin3D* world,
    struct ToriRS_RenderCommand_Model const* model,
    int const point[2],
    struct ToriRS_PickHits* hits)
{
    struct ToriDraw_Position position = model->position;
    bool inside = false;

    if( !model->pickable || model->element_id < 0 || model->model.kind == TORIDRAWMK_NONE )
        return;
    if( ToriDraw_RenderModel1CullPoint(
            model->model, scene, &position, &world->view_port, &world->camera, point[0], point[1], &inside) !=
        TORIDRAW_CULL_VISIBLE )
        return;
    /* The box test is of a ray against a padded box, which may be hit from
     * outside the bounds the cull made. */
    if( !inside && !model->pick_aabb )
        return;
    if( ToriDraw_RenderModel1ProjectWithTable(
            model->model, scene, &position, &world->view_port, &world->camera, ToriDraw_KernelGetStock()) !=
        TORIDRAW_CULL_VISIBLE )
        return;
    if( pick_pass_hit(scene, model, &world->view_port, point) )
        ToriRS_PickHitsAdd(
            hits,
            model->element_id,
            model->pick_terrain,
            model->pick_tile_x,
            model->pick_tile_z,
            model->pick_tile_level,
            model->pick_view);
}

void
ToriRS_PickPass(
    struct ToriRS_Frame* frame,
    int const point[2],
    struct ToriRS_PickHits* hits)
{
    struct ToriRS_Frame walk;
    struct ToriRS_RenderCommand command;
    struct ToriRS_RenderCommand_Begin3D world;
    bool in_world = false;

    assert(frame);
    assert(hits);
    ToriRS_PickHitsReset(hits);
    ToriRS_FrameBegin(frame);
    walk = *frame;
    ToriRS_FrameBeginWorldOnly(&walk);
    /* The walk poses each model as it hands it over. */
    while( ToriRS_FrameNextCommand(&walk, &command) )
    {
        if( command.kind == TORIRSRC_BEGIN_3D )
        {
            world = command.u.begin_3d;
            ToriDraw_ScenePrepareProjectionCamera(frame->scene, &world.camera);
            in_world = true;
        }
        else if( command.kind == TORIRSRC_END_3D )
        {
            ToriDraw_SceneClearProjectionCamera(frame->scene);
            in_world = false;
        }
        else if( command.kind == TORIRSRC_DRAW_MODEL && in_world && point )
            pick_pass_model(frame->scene, &world, &command.u.model, point, hits);
    }
    assert(!in_world);
    ToriRS_FrameEnd(frame);
}
