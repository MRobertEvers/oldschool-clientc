/*
 * What the server core's tests link beside SERVER_TEST_CORE (src/makefile).
 *
 * The prelinked core keeps every function its objects define, where the
 * server's own whole-program LTO link drops what nothing calls. world/wev.c
 * (in the core for the worldview registry's bookkeeping) has a height lookup
 * that calls the client's World_HeightAt; the server never registers a view
 * with a World, so the server's link drops the call. In a relocatable object
 * the reference stays, and a test link needs a definition: this one says it
 * must never run.
 */

#include "world/world.h"

#include <stdio.h>
#include <stdlib.h>

int
World_HeightAt(
    struct World const* world,
    int world_x,
    int world_z,
    int level)
{
    (void)world;
    (void)world_x;
    (void)world_z;
    (void)level;
    fprintf(stderr, "server test core: World_HeightAt called: the server has no client World\n");
    abort();
}
