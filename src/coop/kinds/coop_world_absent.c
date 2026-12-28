/*
 * The kinds table links two kinds that need the world builder. A program that
 * starts neither (a test of the runtime, of the taskworker) links this in their
 * place, and cache_library_absent.c.
 */
#include "coop/kinds/coop_world.h"

#include <assert.h>

enum CoopStep
CoopWorldRegion_Step(struct CoopSealed* self)
{
    (void)self;
    assert(0 && "this program links no world builder");
    return COOP_STEP_FAIL;
}

enum CoopStep
CoopWorldZone_Step(struct CoopSealed* self)
{
    return CoopWorldRegion_Step(self);
}

void
CoopWorld_Drop(void* state)
{
    (void)state;
}

void
CoopWorld_Prepare(void)
{}
