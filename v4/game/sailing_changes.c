#include "game/sailing_changes.h"

#include "game/core.h"
#include "game/paint.h"
#include "net/net_out.h"
#include "painter/world_painter.h"
#include "scene/scene.h"
#include "session/session.h"
#include "world/entities.h"
#include "world/game_world.h"

static bool
can_steer(struct GameCore* core)
{
    return SailingHelm_CanSteer(&core->sailing_helm, &core->varps, &core->world->boats);
}

bool
GameCore_FindHeadingAtPoint(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldPictureCamera eye;

    if( view->kind != UITREE_EMIT_WORLD || !can_steer(core) )
        return false;
    eye = GameCore_PictureCamera(core);
    return SailingHelm_FindHeading(
        &core->world->boats,
        &(struct SailingHelmView){ .camera = &eye.camera,
                                   .eye = &eye.pos,
                                   .x = view->x,
                                   .y = view->y,
                                   .width = view->w,
                                   .height = view->h,
                                   .corner_x = map->_base_tile_x * 128,
                                   .corner_z = map->_base_tile_z * 128 },
        x,
        y,
        out_heading);
}

void
GameCore_SendHeading(
    struct GameCore* core,
    int heading)
{
    if( !can_steer(core) )
        return;
    SESSION_SEND(
        core->session, net_out_set_heading(net->rev, net->random_out, buf, sizeof(buf), heading));
    SailingHelm_SetSelectedHeading(&core->sailing_helm, heading, core->steps);
    core->seen_changed = true;
}

static void
put_arrow(
    struct GameCore* core,
    struct WorldPainterView* view,
    struct SailingArrow const* arrow)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    int* const entity = &core->boats.arrows[arrow->which];
    struct WorldLook* look = *entity ? Looks_Find(&core->world->looks, *entity) : NULL;

    if( !look )
    {
        *entity = GameWorld_NewId(core->world);
        GameCore_SetLook(core, *entity, Scene_Lock(core->scene, SCENE_MODEL, arrow->model));
        look = Looks_Find(&core->world->looks, *entity);
    }
    look->x = arrow->x;
    look->y = arrow->y;
    look->z = arrow->z;
    look->yaw = arrow->yaw;
    view->arrows[view->arrow_count++] =
        (struct WorldPainterArrow){ .entity = *entity,
                                    .x = arrow->x - map->_base_tile_x * 128,
                                    .z = arrow->z - map->_base_tile_z * 128,
                                    .level = arrow->level };
}

void
GameCore_PutArrows(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    struct SailingArrow arrows[RS_SAILING_HUD_ARROWS];
    int const count = SailingHelm_ListArrows(
        &core->sailing_helm,
        &core->varps,
        &core->world->boats,
        &view->eye.camera,
        view->height,
        core->steps,
        arrows);

    for( int i = 0; i < count; i++ )
        put_arrow(core, view, &arrows[i]);
}
