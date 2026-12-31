#include "game/sailing_changes.h"

#include "game/core.h"
#include "game/paint.h"
#include "net/net_out.h"
#include "painter/world_painter.h"
#include "scene/scene.h"
#include "session/session.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

/* The boat that the local player is on. NULL: none. */
static struct Wev const*
find_boarded_boat(struct GameCore* core)
{
    return GameWorld_GetBoat(core->world, GameWorld_GetPlayerBoat(core->world));
}

static bool
can_steer(struct GameCore* core)
{
    return SailingHelm_CanSteer(&core->sailing_helm, &core->varps, find_boarded_boat(core));
}

bool
GameCore_FindHeadingAtPoint(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldPictureCamera eye;

    if( view->kind != UITREE_EMIT_WORLD || !can_steer(core) )
        return false;
    eye = GameCore_GetPictureCamera(core);
    return SailingHelm_FindHeading(
        find_boarded_boat(core),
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
        core->session,
        net_out_set_heading(net->rev, net->opcode_cipher, buf, sizeof(buf), heading));
    SailingHelm_SetSelectedHeading(&core->sailing_helm, heading, core->step_count);
    core->picture_dirty = true;
}

static void
add_arrow(
    struct GameCore* core,
    struct WorldPainterView* view,
    struct SailingArrow const* arrow)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    int* const entity = &core->boats.arrows[arrow->which];
    struct EntityModel* look =
        *entity ? EntityModels_FindModel(&core->world->entity_models, *entity) : NULL;

    if( !look )
    {
        *entity = GameWorld_NewEntityId(core->world);
        GameCore_SetEntityModel(
            core, *entity, Scene_LockAsset(core->scene, SCENE_MODEL, arrow->model));
        look = EntityModels_FindModel(&core->world->entity_models, *entity);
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
GameCore_AddHelmArrows(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    struct SailingArrow arrows[RS_SAILING_HUD_ARROWS];
    int const count = SailingHelm_ListArrows(
        &core->sailing_helm,
        &core->varps,
        find_boarded_boat(core),
        &view->eye.camera,
        view->height,
        core->step_count,
        arrows);

    for( int i = 0; i < count; i++ )
        add_arrow(core, view, &arrows[i]);
}
