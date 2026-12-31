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
    FREED_AT_ONCE = 256
};

static int
count_models(
    struct Scene const* s,
    struct SceneGone const* gone)
{
    int count = 1;

    if( gone->id && gone->was == SLOT_GROUP )
        for( SceneId at = SceneSlot_Get(s, gone->id)->u.group.things.first; at;
             at = SceneSlot_Get(s, at)->next )
            count++;
    return count;
}

static void
free_one(
    struct Scene* s,
    struct SceneGone const* gone)
{
    if( gone->id )
        SceneSlot_Free(s, gone->id, gone->was);
    ToriDraw_ModelHandleFree(gone->model);
    ToriMem_Free(ToriMem_Scene(), gone->block);
    if( gone->body )
        ScenePosed_Free(s, gone->body, gone->posed, gone->colours);
}

static void
add(
    struct SceneGoneList* list,
    struct SceneGone const* gone)
{
    if( list->first == list->end )
        list->first = list->end = 0;
    if( list->end == list->capacity && list->first > 0 )
    {
        memmove(
            list->all,
            list->all + list->first,
            (size_t)(list->end - list->first) * sizeof(*list->all));
        list->end -= list->first;
        list->first = 0;
    }
    if( list->end == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 64;
        list->all = ToriMem_Realloc(
            ToriMem_Scene(), list->all, (size_t)list->capacity * sizeof(*list->all));
        assert(list->all);
    }
    list->all[list->end++] = *gone;
    list->models += gone->models;
}

/* `to` NULL: nobody reads. */
static void
let_go(
    struct Scene* s,
    struct SceneGoneList* list,
    struct CommandBuffer const* to,
    struct SceneGone* gone)
{
    if( !to || CommandBuffer_Unread(to) == 0 )
    {
        free_one(s, gone);
        return;
    }
    gone->models = count_models(s, gone);
    gone->after = CommandBuffer_Passed(to) + (uint64_t)CommandBuffer_Unread(to);
    add(list, gone);
}

void
Scene_LetGo(
    struct Scene* s,
    struct SceneGone gone)
{
    let_go(s, &s->gone_drawn, s->to_renderer && !s->asleep ? &s->to_renderer->buffer : NULL, &gone);
    if( s->gone_drawn.models > SCENE_WAITING_MOST && !s->asleep &&
        CommandBuffer_Unread(&s->to_renderer->buffer) > 0 )
        Scene_FallAsleep(s);
}

void
Scene_LetSoundGo(
    struct Scene* s,
    SceneId id)
{
    let_go(
        s,
        &s->gone_played,
        s->to_mixer ? &s->to_mixer->buffer : NULL,
        &(struct SceneGone){ .id = id, .was = SLOT_ASSET });
}

/* Its oldest, if the reader is past it. */
static struct SceneGone const*
next_free(
    struct SceneGoneList const* list,
    struct CommandBuffer const* to)
{
    if( list->first == list->end || CommandBuffer_Passed(to) < list->all[list->first].after )
        return NULL;
    return &list->all[list->first];
}

bool
Scene_CanFree(struct Scene const* s)
{
    return (s->to_renderer && next_free(&s->gone_drawn, &s->to_renderer->buffer)) ||
           (s->to_mixer && next_free(&s->gone_played, &s->to_mixer->buffer));
}

/* Freeing one may let others go, and add them to the list. */
static void
free_oldest(
    struct Scene* s,
    struct SceneGoneList* list,
    int* left)
{
    struct SceneGone const gone = list->all[list->first++];

    list->models -= gone.models;
    *left -= gone.models;
    free_one(s, &gone);
}

static void
free_some(struct Scene* s)
{
    int left = FREED_AT_ONCE;

    while( left > 0 && s->to_renderer && next_free(&s->gone_drawn, &s->to_renderer->buffer) )
        free_oldest(s, &s->gone_drawn, &left);
    while( left > 0 && s->to_mixer && next_free(&s->gone_played, &s->to_mixer->buffer) )
        free_oldest(s, &s->gone_played, &left);
}

void
Scene_FreeAllGone(struct Scene* s)
{
    int left = 0;

    while( s->gone_drawn.first < s->gone_drawn.end )
        free_oldest(s, &s->gone_drawn, &left);
    while( s->gone_played.first < s->gone_played.end )
        free_oldest(s, &s->gone_played, &left);
    ToriMem_Free(ToriMem_Scene(), s->gone_drawn.all);
    ToriMem_Free(ToriMem_Scene(), s->gone_played.all);
}

/* ---- the Task ---- */

struct Task_SceneFree
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
};

static enum ToriRS_TaskStep
free_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneFree* const self = (struct Task_SceneFree*)task;

    PT_BEGIN(&self->pt);
    while( Scene_CanFree(self->s) )
    {
        TASK_YIELD_BEFORE(self, LEDGER_FREE, FREED_AT_ONCE);
        free_some(self->s);
    }
    PT_END(&self->pt);
}

static void
free_free(struct ToriRS_Task* task)
{
    ((struct Task_SceneFree*)task)->s->frees = false;
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_free = { .step = free_step, .free = free_free };

struct ToriRS_Task*
CreateTask_SceneFree(struct Scene* s)
{
    struct Task_SceneFree* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_free;
    strcpy(self->task.name, "SceneFree");
    self->s = s;
    s->frees = true;
    PT_INIT(&self->pt);
    return &self->task;
}
