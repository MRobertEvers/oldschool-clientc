/*
 * The kinds table links two kinds that need the world builder. A program that
 * starts neither (a test of the runtime) links this in their
 * place, and cache_library_absent.c.
 */
#include "task/kinds/task_world.h"

#include <assert.h>

enum ToriRS_TaskStep
TaskWorldRegion_Begin(struct TaskSealed* self)
{
    assert(0 && "this program links no world builder");
    return TaskSealed_Fail(self);
}

enum ToriRS_TaskStep
TaskWorldRegion_Step(struct TaskSealed* self)
{
    return TaskWorldRegion_Begin(self);
}

enum ToriRS_TaskStep
TaskWorldZone_Begin(struct TaskSealed* self)
{
    return TaskWorldRegion_Begin(self);
}

enum ToriRS_TaskStep
TaskWorldZone_Step(struct TaskSealed* self)
{
    return TaskWorldRegion_Begin(self);
}

void
TaskWorld_Free(void* state)
{
    (void)state;
}

void
TaskWorld_Prepare(void)
{}
