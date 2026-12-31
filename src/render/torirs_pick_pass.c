#include "render/torirs_pick_pass.h"

#include "render/torirs_frame.h"
#include "render/torirs_render.h"
#include "toridraw.h"
#include "toridraw_raster_kernel.h"

#include <assert.h>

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
            ToriRS_PickHitsTestModel(
                hits, frame->scene, &command.u.model, &world.view_port, &world.camera, point,
                ToriDraw_KernelGetStock());
    }
    assert(!in_world);
    ToriRS_FrameEnd(frame);
}
