#ifndef WORLD_WHOLE_H
#define WORLD_WHOLE_H

/*
 * A WORLD FOR A PROGRAM WITH NO CLIENT: a test, a viewer, a benchmark. The window an
 * ask says, made by the sealed tasks that make the client's (task/kinds/task_world.h)
 * and read by its readers (world_wire_parts.h), the region and then every zone. What
 * the client has the world stream decide -- when, and what first -- is nothing here:
 * all of it is wanted at once, by one task.
 */

#include "engine/world_builder/world_ask.h"
#include "toridraw_scene_zones.h"

struct CacheProvider;
struct ToriRS_Task;
struct WorldBuilder;

/* What is made, by place (x + z * window.side) the scene's zone. Zeroed before the
 * first; one is made in the place of another. */
struct WorldWhole
{
    struct WorldStreamWindow window;
    ToriDraw_ZoneId* zones;
    /* Records nobody could read. */
    int failed;
};

/* `ask`'s world into `builder`'s, whose World has it when the task ends; takes the
 * ask. `whole`, `builder` and the provider, with its bridge and that one's library,
 * outlive the task. */
struct ToriRS_Task*
CreateTask_WorldWhole(
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct WorldAsk* ask,
    struct WorldWhole* whole);

/* Its zones leave the scene. Before the builder goes. */
void
WorldWhole_Clear(
    struct WorldWhole* whole,
    struct ToriDraw_Scene* scene);

/* An ask by the rules a builder has: a centre and a side, or (`zone_x` < 0) the
 * squares alone. */
struct WorldAsk
WorldWhole_Ask(
    struct WorldBuilder const* builder,
    int const* squares_xz,
    int square_count,
    int zone_x,
    int zone_z,
    int scene_size,
    int32_t const* templates);

#endif
