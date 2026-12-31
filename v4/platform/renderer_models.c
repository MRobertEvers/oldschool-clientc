#include "platform/renderer_models.h"

#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "toridraw_math.h"

#include <assert.h>
#include <string.h>

enum
{
    IDS_A_PAGE = 1024
};

/* Of one id. */
struct RendererRecord
{
    /* The group's; of a model, that of its group when it was added. 0: nothing is known. An id is
     * used again, so a model whose group has another number by now went with its group. */
    uint32_t group_number;
    SceneId group; /* of a model. 0: this is a group */
    union
    {
        struct RendererGroup* group;
        struct RendererModel model;
    } u;
};

static struct RendererRecord*
find_record(
    struct RendererModels const* m,
    SceneId id)
{
    int const page = id / IDS_A_PAGE;

    assert(id >= 0);
    return page < m->page_count && m->pages[page] ? &m->pages[page][id % IDS_A_PAGE] : NULL;
}

static void
clear_record(struct RendererRecord* record)
{
    if( record->group_number && !record->group )
        ToriMem_Free(ToriMem_Renderer(), record->u.group);
    *record = (struct RendererRecord){ 0 };
}

static void
clear_records(struct RendererModels* m)
{
    for( int page = 0; page < m->page_count; page++ )
        for( int i = 0; m->pages[page] && i < IDS_A_PAGE; i++ )
            clear_record(&m->pages[page][i]);
}

void
RendererModels_Free(struct RendererModels* m)
{
    assert(m);
    clear_records(m);
    for( int page = 0; page < m->page_count; page++ )
        ToriMem_Free(ToriMem_Renderer(), m->pages[page]);
    ToriMem_Free(ToriMem_Renderer(), m->pages);
    memset(m, 0, sizeof(*m));
}

/* The record of an id that is new or used again, empty. */
static struct RendererRecord*
make_record(
    struct RendererModels* m,
    SceneId id)
{
    int const page = id / IDS_A_PAGE;
    struct RendererRecord* record;

    assert(id > 0);
    if( page >= m->page_count )
    {
        m->pages =
            ToriMem_Realloc(ToriMem_Renderer(), m->pages, (size_t)(page + 1) * sizeof(*m->pages));
        assert(m->pages);
        memset(m->pages + m->page_count, 0, (size_t)(page + 1 - m->page_count) * sizeof(*m->pages));
        m->page_count = page + 1;
    }
    if( !m->pages[page] )
    {
        m->pages[page] = ToriMem_Calloc(ToriMem_Renderer(), IDS_A_PAGE, sizeof(**m->pages));
        assert(m->pages[page]);
    }
    record = &m->pages[page][id % IDS_A_PAGE];
    clear_record(record);
    return record;
}

struct RendererGroup*
RendererModels_AddGroup(
    struct RendererModels* m,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    struct RendererRecord* const record = make_record(m, group);
    struct RendererGroup* const g = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*g));

    assert(g);
    record->group_number = ++m->group_numbers;
    record->u.group = g;
    g->number = record->group_number;
    g->kind = kind;
    if( kind == SCENE_GROUP_DYNAMIC )
        return g;
    assert(corner);
    g->zone_x = corner->x >> 10;
    g->zone_z = corner->z >> 10;
    g->tag = g->number;
    return g;
}

struct RendererModel*
RendererModels_AddModel(
    struct RendererModels* m,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct RendererGroup const* const of = RendererModels_FindGroup(m, group);
    struct RendererRecord* const record = make_record(m, id);

    assert(of);
    record->group_number = of->number;
    record->group = group;
    record->u.model = (struct RendererModel){ .model = model, .place = *place, .pose = ++m->poses };
    return &record->u.model;
}

struct RendererGroup*
RendererModels_FindGroup(
    struct RendererModels const* m,
    SceneId id)
{
    struct RendererRecord const* const record = find_record(m, id);

    return record && record->group_number && !record->group ? record->u.group : NULL;
}

/* NULL: none, or it went with its group. */
static struct RendererModel*
find_model(
    struct RendererModels const* m,
    SceneId id,
    struct RendererGroup const** out_group)
{
    struct RendererRecord* const record = find_record(m, id);

    if( !record || !record->group )
        return NULL;
    *out_group = RendererModels_FindGroup(m, record->group);
    return *out_group && (*out_group)->number == record->group_number ? &record->u.model : NULL;
}

bool
RendererModels_IsKnown(
    struct RendererModels const* m,
    SceneId id)
{
    struct RendererGroup const* group;

    return RendererModels_FindGroup(m, id) || find_model(m, id, &group);
}

struct RendererModel*
RendererModels_GetModel(
    struct RendererModels const* m,
    SceneId id)
{
    struct RendererGroup const* group;
    struct RendererModel* const model = find_model(m, id, &group);

    assert(model);
    return model;
}

void
RendererModels_RemoveRecord(
    struct RendererModels* m,
    SceneId id)
{
    assert(RendererModels_IsKnown(m, id));
    clear_record(find_record(m, id));
}

void
RendererModels_ApplyCommand(
    struct RendererModels* m,
    struct SceneCommand const* command)
{
    SceneId const id = command->id;
    struct RendererModel* model;

    switch( command->kind )
    {
    case SCENE_RESET:
        clear_records(m);
        break;
    case SCENE_ADD_GROUP:
        (void)RendererModels_AddGroup(m, id, command->u.group.kind, &command->u.group.corner);
        for( int i = 0; i < command->u.group.instance_count; i++ )
        {
            struct ModelInstance const* const thing = &command->u.group.instances[i];

            (void)RendererModels_AddModel(m, id, thing->id, thing->model, &thing->place);
        }
        break;
    case SCENE_ADD_INSTANCE:
        (void)RendererModels_AddModel(
            m,
            command->u.instance.group,
            id,
            command->u.instance.model,
            &command->u.instance.place);
        break;
    case SCENE_UPDATE_INSTANCE:
        model = RendererModels_GetModel(m, id);
        model->model = command->u.instance.model;
        model->place = command->u.instance.place;
        model->pose = ++m->poses;
        break;
    case SCENE_SHOW_GROUP:
        assert(RendererModels_FindGroup(m, id));
        RendererModels_FindGroup(m, id)->shown = true;
        break;
    case SCENE_REMOVE_GROUP:
    case SCENE_RELEASE_GROUP:
    case SCENE_REMOVE:
        if( RendererModels_IsKnown(m, id) )
            RendererModels_RemoveRecord(m, id);
        break;
    case SCENE_ADD_SPRITE:
        break;
    }
}

bool
RendererModels_MakeDrawCommand(
    struct RendererModels const* m,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out)
{
    struct PaintersElementCommand const* const command = &picture->world_order->commands[at];
    SceneId const id = command->_element_id;
    struct RendererModel const* model;
    struct RendererGroup const* group;
    struct ToriDraw_Position place;

    if( command->_bf_kind == PNTR_CMD_BEGIN_WORLD )
        *deck = (int)command->_entity._bf_entity;
    else if( command->_bf_kind == PNTR_CMD_END_WORLD )
        *deck = picture->decks[command->_entity._bf_entity].parent;
    if( command->_bf_kind == PNTR_CMD_BEGIN_WORLD || command->_bf_kind == PNTR_CMD_END_WORLD )
        return false;
    /* step 8: one that is only to be picked */
    if( id <= 0 || command->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
        return false;
    model = find_model(m, id, &group);
    if( !model || !group->shown )
        return false;
    place =
        *deck ? PictureDeck_TransformPosition(&picture->decks[*deck], &model->place) : model->place;
    place.x -= picture->zone_x * 1024;
    place.z -= picture->zone_z * 1024;
    out->kind = TORIRSRC_DRAW_MODEL;
    out->u.model = (struct ToriRS_RenderCommand_Model){
        .model = model->model,
        .position = place,
        .world_position = place,
        .element_id = id,
        .dynamic = group->kind == SCENE_GROUP_DYNAMIC || model->drawn_loose,
        .pick_tile_x = -1,
        .pick_tile_z = -1,
        .pick_tile_level = -1,
    };
    out->u.model.position.x -= picture->v3_frame.cam_x;
    out->u.model.position.y -= picture->v3_frame.cam_y;
    out->u.model.position.z -= picture->v3_frame.cam_z;
    return true;
}
