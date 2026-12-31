/* What nobody shows any more, but the renderer or the mixer may still read: it is freed when they
 * have gone past the command that says so (scene/commands.h). */
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_model.h"

#include <assert.h>
#include <string.h>

enum
{
    /* Models freed in one piece: those of a zone, about. */
    MODELS_FREED_PER_STEP = 256
};

static int
count_freed_models(
    struct Scene const* s,
    struct SceneDeferredFree const* gone)
{
    int count = 1;

    if( gone->id && gone->slot_use == SLOT_GROUP )
        for( SceneId at = SceneSlot_GetById(s, gone->id)->u.group.instances.first; at;
             at = SceneSlot_GetById(s, at)->next )
            count++;
    return count;
}

static void
free_entry(
    struct Scene* s,
    struct SceneDeferredFree const* gone)
{
    if( gone->id )
        SceneSlot_FreeContents(s, gone->id, gone->slot_use);
    ToriDraw_ModelHandleFree(gone->model);
    ToriMem_Free(ToriMem_Scene(), gone->block);
    if( gone->shared_model )
        ScenePosedModel_Free(s, gone->shared_model, gone->posed, gone->colours);
}

static void
append_entry(
    struct SceneDeferredFreeList* list,
    struct SceneDeferredFree const* gone)
{
    if( list->first == list->end )
        list->first = list->end = 0;
    if( list->end == list->capacity && list->first > 0 )
    {
        memmove(
            list->entries,
            list->entries + list->first,
            (size_t)(list->end - list->first) * sizeof(*list->entries));
        list->end -= list->first;
        list->first = 0;
    }
    if( list->end == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 64;
        list->entries = ToriMem_Realloc(
            ToriMem_Scene(), list->entries, (size_t)list->capacity * sizeof(*list->entries));
        assert(list->entries);
    }
    list->entries[list->end++] = *gone;
    list->models += gone->models;
}

/* `to` NULL: nobody reads. */
static void
free_when_read(
    struct Scene* s,
    struct SceneDeferredFreeList* list,
    struct CommandBuffer const* to,
    struct SceneDeferredFree* gone)
{
    if( !to || CommandBuffer_CountUnread(to) == 0 )
    {
        free_entry(s, gone);
        return;
    }
    gone->models = count_freed_models(s, gone);
    gone->after = CommandBuffer_GetLastRead(to) + (uint64_t)CommandBuffer_CountUnread(to);
    append_entry(list, gone);
}

void
Scene_FreeWhenDrawn(
    struct Scene* s,
    struct SceneDeferredFree gone)
{
    free_when_read(
        s,
        &s->renderer_frees,
        s->to_renderer && !s->commands_suspended ? &s->to_renderer->buffer : NULL,
        &gone);
    if( s->renderer_frees.models > SCENE_MAX_DEFERRED_MODELS && !s->commands_suspended &&
        CommandBuffer_CountUnread(&s->to_renderer->buffer) > 0 )
        Scene_SuspendCommands(s);
}

void
Scene_FreeSoundWhenPlayed(
    struct Scene* s,
    SceneId id)
{
    free_when_read(
        s,
        &s->mixer_frees,
        s->to_mixer ? &s->to_mixer->buffer : NULL,
        &(struct SceneDeferredFree){ .id = id, .slot_use = SLOT_ASSET });
}

/* Its oldest, if the reader is past it. */
static struct SceneDeferredFree const*
find_freeable(
    struct SceneDeferredFreeList const* list,
    struct CommandBuffer const* to)
{
    if( list->first == list->end ||
        CommandBuffer_GetLastRead(to) < list->entries[list->first].after )
        return NULL;
    return &list->entries[list->first];
}

bool
Scene_HasFreeable(struct Scene const* s)
{
    return (s->to_renderer && find_freeable(&s->renderer_frees, &s->to_renderer->buffer)) ||
           (s->to_mixer && find_freeable(&s->mixer_frees, &s->to_mixer->buffer));
}

/* Freeing one may let others go, and add them to the list. */
static void
free_oldest(
    struct Scene* s,
    struct SceneDeferredFreeList* list,
    int* left)
{
    struct SceneDeferredFree const gone = list->entries[list->first++];

    list->models -= gone.models;
    *left -= gone.models;
    free_entry(s, &gone);
}

static void
free_some_entries(struct Scene* s)
{
    int left = MODELS_FREED_PER_STEP;

    while( left > 0 && s->to_renderer &&
           find_freeable(&s->renderer_frees, &s->to_renderer->buffer) )
        free_oldest(s, &s->renderer_frees, &left);
    while( left > 0 && s->to_mixer && find_freeable(&s->mixer_frees, &s->to_mixer->buffer) )
        free_oldest(s, &s->mixer_frees, &left);
}

void
Scene_FreeAllDeferred(struct Scene* s)
{
    int left = 0;

    while( s->renderer_frees.first < s->renderer_frees.end )
        free_oldest(s, &s->renderer_frees, &left);
    while( s->mixer_frees.first < s->mixer_frees.end )
        free_oldest(s, &s->mixer_frees, &left);
    ToriMem_Free(ToriMem_Scene(), s->renderer_frees.entries);
    ToriMem_Free(ToriMem_Scene(), s->mixer_frees.entries);
}

/* ---- the Task ---- */

struct Task_SceneDeferredFree
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
};

static enum ToriRS_TaskStep
deferred_free_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneDeferredFree* const self = (struct Task_SceneDeferredFree*)task;

    PT_BEGIN(&self->pt);
    while( Scene_HasFreeable(self->s) )
    {
        TASK_YIELD_BEFORE(self, LEDGER_FREE, MODELS_FREED_PER_STEP);
        free_some_entries(self->s);
    }
    PT_END(&self->pt);
}

static void
deferred_free_free(struct ToriRS_Task* task)
{
    ((struct Task_SceneDeferredFree*)task)->s->free_task_runs = false;
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_deferred_free = { .step = deferred_free_step,
                                                          .free = deferred_free_free };

struct ToriRS_Task*
CreateTask_SceneDeferredFree(struct Scene* s)
{
    struct Task_SceneDeferredFree* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_deferred_free;
    strcpy(self->task.name, "SceneFree");
    self->s = s;
    s->free_task_runs = true;
    PT_INIT(&self->pt);
    return &self->task;
}
