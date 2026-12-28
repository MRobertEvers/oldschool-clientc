/*
 * The zones of the static world, by version (toridraw_scene_zones.h): what an
 * element shows, the base that moves none, the events a renderer that keeps
 * zones is sent, withdrawn elements, the animated list.
 *
 * Run: make -C src test-scene-zones
 */

#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static void
give_model(
    struct ToriDraw_Scene* scene,
    int element)
{
    struct ToriDraw_ModelHandle model = { .kind = TORIDRAWMK_MODEL };

    model.u.model.model = ToriDraw_ModelNew(0, 0, 0);
    ToriDraw_SceneElementSetModel(scene, element, model);
}

static int
events(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind)
{
    struct ToriDraw_EventQueue const* const queue = ToriDraw_SceneEvents(scene);
    int n = 0;

    for( int i = 0; i < queue->count; i++ )
        n += queue->events[i].kind == kind;
    return n;
}

/* A version of zone (x, z), its elements named from `first`. */
static ToriDraw_ZoneId
version(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    int count,
    uint32_t first)
{
    ToriDraw_ZoneId const zone = ToriDraw_SceneZoneNew(scene, 0, x, z, count);

    for( int i = 0; i < count; i++ )
    {
        struct ToriDraw_Position const place = { .x = 64 + i * 128, .y = -8, .z = 192 };

        ToriDraw_SceneZoneElementAdd(scene, zone, first + (uint32_t)i, &place);
    }
    return zone;
}

static void
give_models(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone)
{
    for( int i = 0; i < ToriDraw_SceneZoneElementCount(scene, zone); i++ )
        give_model(scene, ToriDraw_SceneZoneElementAt(scene, zone, i));
}

static void
test_shown(struct ToriDraw_Scene* scene)
{
    ToriDraw_ZoneId const old = version(scene, 400, 401, 4, 10);
    /* 11, 12, 13, and one of its own. */
    ToriDraw_ZoneId const now = version(scene, 400, 401, 4, 11);
    int const old1 = ToriDraw_SceneZoneElementAt(scene, old, 1);
    int const now0 = ToriDraw_SceneZoneElementAt(scene, now, 0);
    int const now3 = ToriDraw_SceneZoneElementAt(scene, now, 3);

    TEST_ASSERT(ToriDraw_SceneElementShown(scene, old1) == -1, "nothing before it is shown");
    give_models(scene, old);
    ToriDraw_SceneZoneLanded(scene, old, 0);
    ToriDraw_SceneZoneShow(scene, old, TORIDRAW_ZONE_ID_NONE);
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, old1) == old1, "itself once it is");
    ToriDraw_SceneZonePair(scene, now, old);
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, now0) == -1, "paired is not standing in");
    ToriDraw_SceneZoneStandIn(scene, now, old);
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, now0) == old1, "the one of its name stands in");
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, now3) == -1, "for a new one nothing does");
    TEST_ASSERT(ToriDraw_SceneElementStandsFor(scene, old1) == now0, "a pick finds the new one");
    TEST_ASSERT(ToriDraw_SceneElementWaits(scene, now0), "which waits");
    give_models(scene, now);
    ToriDraw_SceneZoneLanded(scene, now, 0);
    ToriDraw_SceneZoneShow(scene, now, old);
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, now0) == now0, "itself from the show on");
    TEST_ASSERT(ToriDraw_SceneElementShown(scene, old1) == -1, "and the old one not");
    TEST_ASSERT(ToriDraw_SceneElementStandsFor(scene, now0) == now0, "it stands for itself");
    TEST_ASSERT(!ToriDraw_SceneZoneFree(scene, old, 3), "three of its four");
    TEST_ASSERT(ToriDraw_SceneZoneFree(scene, old, 3), "and the last");
    TEST_ASSERT(!ToriDraw_SceneZoneIsLive(scene, old), "its id is dead");
    TEST_ASSERT(ToriDraw_SceneZoneFree(scene, now, 100), "whole");
    TEST_ASSERT(ToriDraw_SceneElementLiveCount(scene) == 0, "nothing is left");
}

static void
test_base(struct ToriDraw_Scene* scene)
{
    ToriDraw_ZoneId const zone = version(scene, 402, 401, 1, 1);
    int const id = ToriDraw_SceneZoneElementAt(scene, zone, 0);
    struct ToriDraw_SceneElement const* const element = ToriDraw_SceneElementGet(scene, id);
    struct ToriDraw_Position place;

    ToriDraw_SceneZonesPresent(scene, 0, 400 * 8, 400 * 8, 104);
    place = ToriDraw_SceneElementPlace(scene, element);
    TEST_ASSERT(place.x == 2 * 1024 + 64 && place.z == 1024 + 192, "from the base");
    ToriDraw_SceneZonesPresent(scene, 0, 401 * 8, 399 * 8, 104);
    place = ToriDraw_SceneElementPlace(scene, element);
    TEST_ASSERT(place.x == 1024 + 64 && place.z == 2 * 1024 + 192, "from another");
    ToriDraw_SceneElementSetPosition(scene, id, 70, 1, 80, 0);
    place = ToriDraw_SceneElementPlace(scene, element);
    TEST_ASSERT(place.x == 70 && place.z == 80, "what is set is from the base too");
    ToriDraw_SceneZoneFree(scene, zone, 1);
}

static void
test_events(struct ToriDraw_Scene* scene)
{
    ToriDraw_ZoneId zone = version(scene, 400, 400, 3, 1);
    ToriDraw_ZoneId again;
    uint32_t tag;

    ToriDraw_SceneFrameEnd(scene);
    give_models(scene, zone);
    TEST_ASSERT(ToriDraw_SceneEvents(scene)->count == 0, "a model on its way is no load");
    ToriDraw_SceneZoneLanded(scene, zone, 0);
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_BEGIN) == 1, "it is sent once");
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_MODEL_ADD) == 3, "with its records");
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_END) == 1, "and ended");
    tag = ToriDraw_SceneZoneTag(scene, zone);
    TEST_ASSERT(tag != 0, "under a tag");

    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneZoneFree(scene, zone, 3);
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_UNBIND) == 1, "what is good still is unbound");
    TEST_ASSERT(ToriDraw_SceneEvents(scene)->count == 1, "and nothing is said of its elements");

    again = version(scene, 400, 400, 3, 1);
    give_models(scene, again);
    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneZoneLanded(scene, again, tag);
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_KEEP) == 1, "found again it is kept");
    TEST_ASSERT(ToriDraw_SceneEvents(scene)->count == 1, "and not sent");
    TEST_ASSERT(ToriDraw_SceneEvents(scene)->events[0].zone.keep_count == 3, "with its records");
    TEST_ASSERT(ToriDraw_SceneZoneTag(scene, again) == tag, "under the same tag");

    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneZoneShow(scene, again, TORIDRAW_ZONE_ID_NONE);
    TEST_ASSERT(!ToriDraw_SceneZoneChanged(scene, again), "as it was built");
    ToriDraw_SceneElementRemove(scene, ToriDraw_SceneZoneElementAt(scene, again, 1));
    TEST_ASSERT(ToriDraw_SceneZoneChanged(scene, again), "until the game takes one out");
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_MODEL_UNLOAD) == 1, "which the renderer hears");
    TEST_ASSERT(
        ToriDraw_SceneElementIsLive(scene, ToriDraw_SceneZoneElementAt(scene, again, 1)),
        "it stays with its zone");
    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneRendererGone(scene);
    ToriDraw_SceneReemitRendererLoads(scene);
    TEST_ASSERT(
        events(scene, TORIDRAW_EVENT_WORLD_PRESENT) == 1, "another renderer hears the window");
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_MODEL_ADD) == 2, "and is sent what is there");
    TEST_ASSERT(ToriDraw_SceneZoneTag(scene, again) != tag, "under a new tag");
    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneZoneFree(scene, again, 3);
    TEST_ASSERT(events(scene, TORIDRAW_EVENT_ZONE_DROP) == 1, "a changed one is dropped");
    ToriDraw_SceneFrameEnd(scene);
}

static int
animated(struct ToriDraw_Scene* scene)
{
    int count;

    ToriDraw_SceneAnimatedElements(scene, &count);
    return count;
}

static void
test_animated(struct ToriDraw_Scene* scene)
{
    ToriDraw_ZoneId const zone = version(scene, 400, 400, 3, 1);
    int const npc = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC);

    TEST_ASSERT(animated(scene) == 0, "none");
    give_models(scene, zone);
    ToriDraw_SceneElementSetAnimationSeq(scene, ToriDraw_SceneZoneElementAt(scene, zone, 0), 5);
    ToriDraw_SceneElementSetAnimationSeq(scene, ToriDraw_SceneZoneElementAt(scene, zone, 2), 5);
    ToriDraw_SceneElementSetAnimationSeq(scene, npc, 7);
    TEST_ASSERT(animated(scene) == 1, "a zone that is not shown does not tick");
    ToriDraw_SceneZoneLanded(scene, zone, 0);
    ToriDraw_SceneZoneShow(scene, zone, TORIDRAW_ZONE_ID_NONE);
    TEST_ASSERT(animated(scene) == 3, "from the show on it does");
    ToriDraw_SceneElementSetAnimExternal(scene, npc, true);
    TEST_ASSERT(animated(scene) == 2, "whose frames the world steps is not of them");
    ToriDraw_SceneElementRemove(scene, ToriDraw_SceneZoneElementAt(scene, zone, 0));
    TEST_ASSERT(animated(scene) == 1, "nor who was taken out");
    ToriDraw_SceneZoneFree(scene, zone, 1);
    TEST_ASSERT(animated(scene) == 0, "a zone that goes is still at once");
    ToriDraw_SceneZoneFree(scene, zone, 2);
    ToriDraw_SceneElementRemove(scene, npc);
    ToriDraw_SceneFrameEnd(scene);
}

int
main(void)
{
    struct ToriDraw_Scene* const scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);

    test_shown(scene);
    test_base(scene);
    test_events(scene);
    test_animated(scene);
    TEST_ASSERT(ToriDraw_SceneElementLiveCount(scene) == 0, "nothing is left at the end");
    ToriDraw_SceneFree(scene);
    printf("scene_zones_test: %s\n", g_failures ? "FAIL" : "PASS");
    return g_failures != 0;
}
