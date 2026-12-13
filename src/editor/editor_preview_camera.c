#include "editor/editor_preview_camera.h"

#include "editor/editor_pointer.h"

#include <assert.h>
#include <string.h>

void
EditorPreviewCamera_Reset(struct EditorPreviewCamera* camera)
{
    assert(camera);
    memset(camera, 0, sizeof(*camera));
    camera->pitch = EDITOR_PREVIEW_DEFAULT_PITCH;
    camera->yaw = EDITOR_PREVIEW_DEFAULT_YAW;
    camera->zoom = EDITOR_PREVIEW_FIT_ZOOM_MIN;
    camera->fit_pending = true;
}

void
EditorPreviewCamera_Invalidate(
    struct EditorPreviewCamera* camera,
    bool same_model)
{
    assert(camera);
    camera->dirty = true;
    if( same_model )
        return;
    camera->pitch = EDITOR_PREVIEW_DEFAULT_PITCH;
    camera->yaw = EDITOR_PREVIEW_DEFAULT_YAW;
    camera->pan_x = 0;
    camera->pan_y = 0;
    camera->fit_pending = true;
}

void
EditorPreviewCamera_Orbit(
    struct EditorPreviewCamera* camera,
    int pitch_step,
    int yaw_step)
{
    assert(camera);
    /* The yaw wraps: the well is a turntable and a model seen from behind
     * is a legitimate thing to want. The pitch stops short of the poles: a
     * middle-drag swept past straight down used to carry on over the top and
     * draw the model upside down, which reads as a broken model and has to
     * be swept all the way back. */
    camera->pitch = EditorPointer_PitchStep(camera->pitch, pitch_step);
    camera->yaw = (camera->yaw + yaw_step) & 2047;
    EditorPreviewCamera_Invalidate(camera, true);
}

void
EditorPreviewCamera_Pan(
    struct EditorPreviewCamera* camera,
    int dx,
    int dy)
{
    int x;
    int y;

    assert(camera);
    x = camera->pan_x + dx;
    y = camera->pan_y + dy;
    if( x > EDITOR_PREVIEW_PAN_MAX )
        x = EDITOR_PREVIEW_PAN_MAX;
    if( x < -EDITOR_PREVIEW_PAN_MAX )
        x = -EDITOR_PREVIEW_PAN_MAX;
    if( y > EDITOR_PREVIEW_PAN_MAX )
        y = EDITOR_PREVIEW_PAN_MAX;
    if( y < -EDITOR_PREVIEW_PAN_MAX )
        y = -EDITOR_PREVIEW_PAN_MAX;
    if( x == camera->pan_x && y == camera->pan_y )
        return;
    camera->pan_x = x;
    camera->pan_y = y;
    EditorPreviewCamera_Invalidate(camera, true);
}

void
EditorPreviewCamera_Zoom(
    struct EditorPreviewCamera* camera,
    int direction)
{
    assert(camera);
    if( direction == 0 )
        return;
    /* By fiftieths of where it is, so a step feels the same at either end --
     * a fixed step is imperceptible zoomed out and a lurch zoomed in. */
    if( direction < 0 )
        camera->zoom = camera->zoom * 49 / 50;
    else
        camera->zoom = camera->zoom * 51 / 50;
    if( camera->zoom < EDITOR_PREVIEW_ZOOM_MIN )
        camera->zoom = EDITOR_PREVIEW_ZOOM_MIN;
    if( camera->zoom > EDITOR_PREVIEW_ZOOM_MAX )
        camera->zoom = EDITOR_PREVIEW_ZOOM_MAX;
    EditorPreviewCamera_Invalidate(camera, true);
}

void
EditorPreviewCamera_ZoomBy(
    struct EditorPreviewCamera* camera,
    int ratio_q16)
{
    long long zoom;

    assert(camera);
    assert(ratio_q16 > 0);
    zoom = ((long long)camera->zoom * 65536 + ratio_q16 / 2) / ratio_q16;
    if( zoom < EDITOR_PREVIEW_ZOOM_MIN )
        zoom = EDITOR_PREVIEW_ZOOM_MIN;
    if( zoom > EDITOR_PREVIEW_ZOOM_MAX )
        zoom = EDITOR_PREVIEW_ZOOM_MAX;
    if( zoom == camera->zoom )
        return;
    camera->zoom = (int)zoom;
    EditorPreviewCamera_Invalidate(camera, true);
}

bool
EditorPreviewCamera_TakeRender(struct EditorPreviewCamera* camera)
{
    assert(camera);

    if( !camera->dirty )
        return false;
    camera->dirty = false;
    return true;
}

bool
EditorPreviewCamera_TakeFit(
    struct EditorPreviewCamera* camera,
    int radius,
    int min_y,
    int max_y)
{
    int height;
    int size;

    assert(camera);

    if( !camera->fit_pending )
        return false;
    camera->fit_pending = false;

    /* Whichever way the model is long. A gate is wide and short, a lamp post
     * is narrow and tall, and fitting on one dimension loses the other. */
    height = max_y - min_y;
    size = 2 * radius > height ? 2 * radius : height;
    camera->zoom = (size * 9) / 2;
    /* Clamped because a degenerate bounds -- a model with no faces, or one
     * that has not finished loading -- would otherwise zoom to nothing or to
     * infinity, and both render an empty well that looks like a missing
     * model rather than a bad number. */
    if( camera->zoom < EDITOR_PREVIEW_FIT_ZOOM_MIN )
        camera->zoom = EDITOR_PREVIEW_FIT_ZOOM_MIN;
    if( camera->zoom > EDITOR_PREVIEW_FIT_ZOOM_MAX )
        camera->zoom = EDITOR_PREVIEW_FIT_ZOOM_MAX;
    return true;
}

int
EditorPreviewCamera_ProjectionScale(
    int well_w,
    int well_h)
{
    assert(well_w > 0);
    assert(well_h > 0);
    /* Whichever ratio is smaller binds: w / REF_W against h / REF_H, compared
     * cross-multiplied so no ratio is rounded before it is chosen. */
    if( (long long)well_w * EDITOR_PREVIEW_REF_H <= (long long)well_h * EDITOR_PREVIEW_REF_W )
        return (int)((long long)EDITOR_PREVIEW_REF_PROJECTION * well_w / EDITOR_PREVIEW_REF_W);
    return (int)((long long)EDITOR_PREVIEW_REF_PROJECTION * well_h / EDITOR_PREVIEW_REF_H);
}
