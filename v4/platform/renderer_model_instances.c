#include "platform/renderer_model_instances.h"

#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "toridraw_math.h"

#include <assert.h>
#include <string.h>

void
RendererModelInstances_Free(struct RendererModelInstances* t)
{
    assert(t);
    ToriMem_Free(ToriMem_Renderer(), t->rows);
    memset(t, 0, sizeof(*t));
}

static struct RendererModelInstance*
get_row(
    struct RendererModelInstances* t,
    SceneId id)
{
    int count = t->count ? t->count : 4096;

    assert(id > 0);
    while( count <= id )
        count *= 2;
    if( count > t->count )
    {
        t->rows = ToriMem_Realloc(ToriMem_Renderer(), t->rows, (size_t)count * sizeof(*t->rows));
        assert(t->rows);
        memset(t->rows + t->count, 0, (size_t)(count - t->count) * sizeof(*t->rows));
        t->count = count;
    }
    return &t->rows[id];
}

struct RendererModelInstance*
RendererModelInstances_AddGroup(
    struct RendererModelInstances* t,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    struct RendererModelInstance* const g = get_row(t, group);

    *g = (struct RendererModelInstance){ .group_number = ++t->group_count, .kind = kind };
    if( kind == SCENE_GROUP_DYNAMIC )
        return g;
    assert(corner);
    g->zone_x = corner->x >> 10;
    g->zone_z = corner->z >> 10;
    g->tag = g->group_number;
    return g;
}

struct RendererModelInstance*
RendererModelInstances_AddInstance(
    struct RendererModelInstances* t,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct RendererModelInstance* const thing = get_row(t, id);
    uint32_t const number = RendererModelInstances_GetInstance(t, group)->group_number;

    *thing = (struct RendererModelInstance){ .group_number = number,
                                             .group = group,
                                             .model = model,
                                             .place = *place,
                                             .pose = ++t->pose_count };
    return thing;
}

bool
RendererModelInstances_HasId(
    struct RendererModelInstances const* t,
    SceneId id)
{
    struct RendererModelInstance const* const it = id < t->count ? &t->rows[id] : NULL;

    return it && it->group_number > 0 &&
           (it->group == 0 || t->rows[it->group].group_number == it->group_number);
}

struct RendererModelInstance*
RendererModelInstances_GetInstance(
    struct RendererModelInstances const* t,
    SceneId id)
{
    assert(id > 0);
    assert(id < t->count);
    assert(t->rows[id].group_number > 0);
    return &t->rows[id];
}

void
RendererModelInstances_RemoveInstance(
    struct RendererModelInstances* t,
    SceneId id)
{
    *RendererModelInstances_GetInstance(t, id) = (struct RendererModelInstance){ 0 };
}

void
RendererModelInstances_RemoveAll(struct RendererModelInstances* t)
{
    assert(t);
    if( t->rows )
        memset(t->rows, 0, (size_t)t->count * sizeof(*t->rows));
}

void
RendererModelInstances_HandleCommand(
    struct RendererModelInstances* t,
    struct SceneCommand const* command)
{
    SceneId const id = command->id;
    struct RendererModelInstance* told;

    switch( command->kind )
    {
    case SCENE_RESET:
        RendererModelInstances_RemoveAll(t);
        break;
    case SCENE_ADD_GROUP:
        (void)RendererModelInstances_AddGroup(
            t, id, command->u.group.kind, &command->u.group.corner);
        for( int i = 0; i < command->u.group.instance_count; i++ )
        {
            struct ModelInstance const* const thing = &command->u.group.instances[i];

            (void)RendererModelInstances_AddInstance(t, id, thing->id, thing->model, &thing->place);
        }
        break;
    case SCENE_ADD_INSTANCE:
        (void)RendererModelInstances_AddInstance(
            t,
            command->u.instance.group,
            id,
            command->u.instance.model,
            &command->u.instance.place);
        break;
    case SCENE_UPDATE_INSTANCE:
        told = RendererModelInstances_GetInstance(t, id);
        told->model = command->u.instance.model;
        told->place = command->u.instance.place;
        told->pose = ++t->pose_count;
        break;
    case SCENE_SHOW_GROUP:
        RendererModelInstances_GetInstance(t, id)->is_shown = true;
        break;
    case SCENE_REMOVE_GROUP:
    case SCENE_RELEASE_GROUP:
    case SCENE_REMOVE:
        if( RendererModelInstances_HasId(t, id) )
            RendererModelInstances_RemoveInstance(t, id);
        break;
    case SCENE_ADD_SPRITE:
        break;
    }
}

bool
RendererModelInstances_MakeDrawCommand(
    struct RendererModelInstances const* t,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out)
{
    struct PaintersElementCommand const* const command = &picture->world_order->commands[at];
    SceneId const id = command->_element_id;
    struct RendererModelInstance const* thing;
    struct RendererModelInstance const* group;
    struct ToriDraw_Position place;

    if( command->_bf_kind == PNTR_CMD_BEGIN_WORLD )
        *deck = (int)command->_entity._bf_entity;
    else if( command->_bf_kind == PNTR_CMD_END_WORLD )
        *deck = picture->decks[command->_entity._bf_entity].parent;
    if( command->_bf_kind == PNTR_CMD_BEGIN_WORLD || command->_bf_kind == PNTR_CMD_END_WORLD )
        return false;
    /* step 8: one that is only to be picked */
    if( id <= 0 || id >= t->count || command->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
        return false;
    thing = &t->rows[id];
    group = &t->rows[thing->group];
    if( thing->group_number == 0 || group->group_number != thing->group_number || !group->is_shown )
        return false;
    place =
        *deck ? PictureDeck_TransformPosition(&picture->decks[*deck], &thing->place) : thing->place;
    place.x -= picture->zone_x * 1024;
    place.z -= picture->zone_z * 1024;
    out->kind = TORIRSRC_DRAW_MODEL;
    out->u.model = (struct ToriRS_RenderCommand_Model){
        .model = thing->model,
        .position = place,
        .world_position = place,
        .element_id = id,
        .dynamic = group->kind == SCENE_GROUP_DYNAMIC || thing->is_dynamic,
        .pick_tile_x = -1,
        .pick_tile_z = -1,
        .pick_tile_level = -1,
    };
    out->u.model.position.x -= picture->v3_frame.cam_x;
    out->u.model.position.y -= picture->v3_frame.cam_y;
    out->u.model.position.z -= picture->v3_frame.cam_z;
    return true;
}
