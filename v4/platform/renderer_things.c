#include "platform/renderer_things.h"

#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "toridraw_math.h"

#include <assert.h>
#include <string.h>

void
RendererThings_Free(struct RendererThings* t)
{
    assert(t);
    ToriMem_Free(ToriMem_Renderer(), t->told);
    memset(t, 0, sizeof(*t));
}

static struct Told*
place_for(
    struct RendererThings* t,
    SceneId id)
{
    int count = t->count ? t->count : 4096;

    assert(id > 0);
    while( count <= id )
        count *= 2;
    if( count > t->count )
    {
        t->told = ToriMem_Realloc(ToriMem_Renderer(), t->told, (size_t)count * sizeof(*t->told));
        assert(t->told);
        memset(t->told + t->count, 0, (size_t)(count - t->count) * sizeof(*t->told));
        t->count = count;
    }
    return &t->told[id];
}

struct Told*
RendererThings_Group(
    struct RendererThings* t,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    struct Told* const g = place_for(t, group);

    *g = (struct Told){ .number = ++t->numbers, .kind = kind };
    if( kind == SCENE_MOVING )
        return g;
    assert(corner);
    g->zone_x = corner->x >> 10;
    g->zone_z = corner->z >> 10;
    g->tag = g->number;
    return g;
}

struct Told*
RendererThings_Add(
    struct RendererThings* t,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct Told* const thing = place_for(t, id);
    uint32_t const number = RendererThings_Get(t, group)->number;

    *thing = (struct Told){
        .number = number, .group = group, .model = model, .place = *place, .pose = ++t->poses
    };
    return thing;
}

bool
RendererThings_IsKnown(
    struct RendererThings const* t,
    SceneId id)
{
    struct Told const* const it = id < t->count ? &t->told[id] : NULL;

    return it && it->number > 0 && (it->group == 0 || t->told[it->group].number == it->number);
}

struct Told*
RendererThings_Get(
    struct RendererThings const* t,
    SceneId id)
{
    assert(id > 0);
    assert(id < t->count);
    assert(t->told[id].number > 0);
    return &t->told[id];
}

void
RendererThings_Remove(
    struct RendererThings* t,
    SceneId id)
{
    *RendererThings_Get(t, id) = (struct Told){ 0 };
}

void
RendererThings_RemoveWithGroup(struct RendererThings* t)
{
    assert(t);
    if( t->told )
        memset(t->told, 0, (size_t)t->count * sizeof(*t->told));
}

void
RendererThings_Handle(
    struct RendererThings* t,
    struct SceneCommand const* command)
{
    SceneId const id = command->id;
    struct Told* told;

    switch( command->kind )
    {
    case SCENE_BEGIN:
        RendererThings_RemoveWithGroup(t);
        break;
    case SCENE_GROUP:
        (void)RendererThings_Group(t, id, command->u.group.kind, &command->u.group.corner);
        for( int i = 0; i < command->u.group.thing_count; i++ )
        {
            struct SceneThing const* const thing = &command->u.group.things[i];

            (void)RendererThings_Add(t, id, thing->id, thing->model, &thing->place);
        }
        break;
    case SCENE_THING:
        (void)RendererThings_Add(
            t, command->u.thing.group, id, command->u.thing.model, &command->u.thing.place);
        break;
    case SCENE_POSE:
        told = RendererThings_Get(t, id);
        told->model = command->u.thing.model;
        told->place = command->u.thing.place;
        told->pose = ++t->poses;
        break;
    case SCENE_SHOW:
        RendererThings_Get(t, id)->shown = true;
        break;
    case SCENE_DROP:
    case SCENE_LET_GO:
    case SCENE_REMOVE:
        if( RendererThings_IsKnown(t, id) )
            RendererThings_Remove(t, id);
        break;
    case SCENE_ADD:
        break;
    }
}

bool
RendererThings_MakeDraw(
    struct RendererThings const* t,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out)
{
    struct PaintersElementCommand const* const command = &picture->world->commands[at];
    SceneId const id = command->_element_id;
    struct Told const* thing;
    struct Told const* group;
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
    thing = &t->told[id];
    group = &t->told[thing->group];
    if( thing->number == 0 || group->number != thing->number || !group->shown )
        return false;
    place = *deck ? PictureDeck_Place(&picture->decks[*deck], &thing->place) : thing->place;
    place.x -= picture->zone_x * 1024;
    place.z -= picture->zone_z * 1024;
    out->kind = TORIRSRC_DRAW_MODEL;
    out->u.model = (struct ToriRS_RenderCommand_Model){
        .model = thing->model,
        .position = place,
        .world_position = place,
        .element_id = id,
        .dynamic = group->kind == SCENE_MOVING || thing->loose,
        .pick_tile_x = -1,
        .pick_tile_z = -1,
        .pick_tile_level = -1,
    };
    out->u.model.position.x -= picture->frame.cam_x;
    out->u.model.position.y -= picture->frame.cam_y;
    out->u.model.position.z -= picture->frame.cam_z;
    return true;
}
