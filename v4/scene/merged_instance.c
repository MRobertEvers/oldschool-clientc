/* An actor and the graphics around them as one model (scene.h, Scene_MergePosedInstances). */
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <stddef.h>

static struct SceneSlot const*
get_posed_instance(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

    assert(slot->use == SLOT_INSTANCE);
    assert(slot->u.instance.is_shown);
    assert(slot->u.instance.model.kind != TORIDRAWMK_NONE);
    return slot;
}

static struct MergedModelSource
describe_source(
    struct SceneSlot const* body,
    struct SceneSlot const* source)
{
    struct ToriDraw_Position const* const at = &body->u.instance.place;
    struct ToriDraw_Position const* const place = &source->u.instance.place;

    assert(place->x == at->x);
    assert(place->z == at->z);
    assert(place->yaw == at->yaw);
    return (struct MergedModelSource){ source->u.instance.is_shown->pose_number, at->y - place->y };
}

/* A model of its own: the caller's. */
static struct ToriDraw_Model*
create_merged_model(
    struct Scene* s,
    struct MergedPosedModel const* merged,
    SceneId body,
    SceneId const* others)
{
    int const count = merged->count;
    struct ToriDraw_Model* const copies =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)count * (sizeof(*copies) + sizeof(copies)));
    struct ToriDraw_Model** const models = (struct ToriDraw_Model**)(copies + count);
    struct ToriDraw_Model* model;
    int vertex;

    assert(copies);
    for( int i = 0; i < count; i++ )
    {
        copies[i] =
            *ToriDraw_ModelRead(get_posed_instance(s, i ? others[i - 1] : body)->u.instance.model);
        /* Its bones and its rest pose: the merged model is never posed. */
        copies[i].cold = NULL;
        models[i] = &copies[i];
    }
    model = ToriDraw_ModelMergeLit(models, count);
    assert(model);
    vertex = copies[0].vertex_count;
    for( int i = 1; i < count; i++ )
        for( int end = vertex + copies[i].vertex_count; vertex < end; vertex++ )
            model->vertices_y[vertex] -= (vertexint_t)merged->sources[i].height;
    ToriDraw_ModelSetBoundsCylinder(model);
    ToriMem_Free(ToriMem_Scene(), copies);
    s->counts.merges++;
    return model;
}

void
ModelInstance_RemoveMerged(
    struct Scene* s,
    SceneId id)
{
    struct ModelInstancePose* const shown = SceneSlot_GetById(s, id)->u.instance.is_shown;

    assert(shown);
    if( !shown->merged )
        return;
    Scene_RemoveInstance(s, shown->merged->id);
    ToriMem_Free(ToriMem_Scene(), shown->merged);
    shown->merged = NULL;
}

SceneId
Scene_MergePosedInstances(
    struct Scene* s,
    SceneId body,
    SceneId const* others,
    int count)
{
    struct SceneSlot const* const slot = get_posed_instance(s, body);
    struct ModelInstancePose* const shown = slot->u.instance.is_shown;
    struct MergedPosedModel* merged = shown->merged;
    struct ToriDraw_Position const* const place = &slot->u.instance.place;
    struct ToriDraw_ModelHandle model;
    bool is_new = !merged || merged->count != count + 1;

    if( count == 0 )
    {
        ModelInstance_RemoveMerged(s, body);
        return body;
    }
    assert(others);
    if( is_new )
    {
        SceneId const id = merged ? merged->id : 0;

        merged = ToriMem_Realloc(
            ToriMem_Scene(),
            merged,
            offsetof(struct MergedPosedModel, sources) +
                (size_t)(count + 1) * sizeof(merged->sources[0]));
        assert(merged);
        merged->id = id;
        merged->count = count + 1;
        shown->merged = merged;
    }
    for( int i = 0; i <= count; i++ )
    {
        struct MergedModelSource const source =
            describe_source(slot, i ? get_posed_instance(s, others[i - 1]) : slot);

        is_new = is_new || source.pose_number != merged->sources[i].pose_number ||
                 source.height != merged->sources[i].height;
        merged->sources[i] = source;
    }
    if( !is_new )
    {
        (void)ModelInstance_SetModel(s, merged->id, NULL, place);
        return merged->id;
    }
    model = ToriDraw_ModelHandleOwned(create_merged_model(s, merged, body, others));
    if( merged->id )
        Scene_SetInstanceModel(s, merged->id, model, place);
    else
        merged->id = Scene_AddToGroup(s, slot->u.instance.group, model, place);
    return merged->id;
}
