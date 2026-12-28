#ifndef TORIDRAW_KERNELS_FRAME_PER_MODEL_U_C
#define TORIDRAW_KERNELS_FRAME_PER_MODEL_U_C

/*
 * One model after another, farthest first, each over the last: the default.
 *
 * It keeps nothing between models, so a caller may pass a frame a model at a time, or
 * run the three stages itself where it needs something in between.
 */

static void
frame_draw_per_model(
    struct ToriDraw_FrameState* state, const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame)
{
    (void)state;
    assert((table->raster || table->raster_hd) && "a GPU table draws no frame");
    for( int i = 0; i < frame->model_count; i++ )
    {
        const struct ToriDraw_FrameModel* const model = &frame->models[i];
        struct ToriDraw_Position position = model->position;
        if( table->raster )
            ToriDraw_RenderModelWithTable(
                model->handle, frame->scene, &position, frame->view_port, frame->camera,
                frame->pixels, table);
        else if( table->raster_hd->flags & TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_ZBUFFER )
            hd_render_with_kernel_z(
                model->handle, frame->scene, &position, frame->view_port, frame->camera,
                frame->pixels, frame->hd_materials, NULL, table);
        else
            hd_render_with_kernel_painter(
                model->handle, frame->scene, &position, frame->view_port, frame->camera,
                frame->pixels, frame->hd_materials, NULL, table);
    }
}

static const struct ToriDraw_FrameKernel g_frame_per_model = {
    .name = "per-model",
    .draw = frame_draw_per_model,
    .flags = TORIDRAW_FRAME_KERNEL_FLAG_NONE,
};

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetPerModel(void)
{
    return &g_frame_per_model;
}

#endif /* TORIDRAW_KERNELS_FRAME_PER_MODEL_U_C */
