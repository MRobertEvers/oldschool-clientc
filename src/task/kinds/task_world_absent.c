/*
 * The kinds table links two kinds that need the world builder. A program that
 * starts neither (a test of the runtime) links this in their
 * place, and cache_library_absent.c.
 */
#include "task/kinds/task_world.h"

#include <assert.h>

enum ToriRS_TaskStep
CoopWorldRegion_Begin(struct CoopSealed* self)
{
    assert(0 && "this program links no world builder");
    return CoopSealed_Fail(self);
}

enum ToriRS_TaskStep
CoopWorldRegion_Step(struct CoopSealed* self)
{
    return CoopWorldRegion_Begin(self);
}

enum ToriRS_TaskStep
CoopWorldZone_Begin(struct CoopSealed* self)
{
    return CoopWorldRegion_Begin(self);
}

enum ToriRS_TaskStep
CoopWorldZone_Step(struct CoopSealed* self)
{
    return CoopWorldRegion_Begin(self);
}

void
CoopWorld_Free(void* state)
{
    (void)state;
}

void
CoopWorld_Prepare(void)
{}
