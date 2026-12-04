/*
 * A scene element's allocation serial (ToriDraw_SceneElementSerial).
 *
 * Element ids are recycled: a freed id is the next one handed out. Anything
 * that names an element across a wait -- a sequence bind parked until its
 * sequence loads -- keys on (id, serial), and the serial must therefore tell
 * the new holder of an id from the old one, and read 0 once it is freed.
 *
 * Run: make -C src test-scene-element-serial
 */

#include "toridraw_scene.h"

#include <stdio.h>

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

int
main(void)
{
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    int first;
    int second;
    uint32_t first_serial;

    TEST_ASSERT(scene != NULL, "a scene");
    first = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC);
    TEST_ASSERT(first >= 0, "an element");
    first_serial = ToriDraw_SceneElementSerial(scene, first);
    TEST_ASSERT(first_serial != 0, "a live element has a serial");

    ToriDraw_SceneElementRemove(scene, first);
    TEST_ASSERT(ToriDraw_SceneElementSerial(scene, first) == 0, "a freed id reads 0");

    second = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC);
    TEST_ASSERT(second == first, "the freed id is handed out again");
    TEST_ASSERT(ToriDraw_SceneElementSerial(scene, second) != first_serial,
        "and its new holder has a different serial");
    TEST_ASSERT(ToriDraw_SceneElementSerial(scene, second) != 0, "a live one");

    ToriDraw_SceneElementRemove(scene, second);

    /* A long session: 600 elements live, and 20,000 times one goes and one
     * comes (npcs walking in and out, locs changing). A freed slot is the
     * next one out (the intrusive list's free list), so no slab is added
     * after the first 600 and the id range stays at the live high-water. */
    {
        enum { LIVE = 600 };
        int live[LIVE];
        int slabs_before = 0;
        int slabs_after = 0;
        int high_water;

        for( int i = 0; i < LIVE; i++ )
        {
            live[i] = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC);
            TEST_ASSERT(live[i] >= 0, "an element");
        }
        /* The slab type is the scene's own; its first member is `next`. */
        for( struct ToriDraw_SceneElementSlab* s = scene->element_slabs; s; s = *(struct ToriDraw_SceneElementSlab**)s )
            slabs_before++;
        high_water = scene->elements.count;
        for( int n = 0; n < 20000; n++ )
        {
            int const at = (n * 7919) % LIVE;

            ToriDraw_SceneElementRemove(scene, live[at]);
            live[at] = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC);
            TEST_ASSERT(live[at] >= 0, "a replacement");
        }
        for( struct ToriDraw_SceneElementSlab* s = scene->element_slabs; s; s = *(struct ToriDraw_SceneElementSlab**)s )
            slabs_after++;
        TEST_ASSERT(scene->elements.count == high_water, "the ids stay at the live high-water");
        TEST_ASSERT(scene->elements.live == LIVE, "the live count is the live set");
        TEST_ASSERT(slabs_after == slabs_before, "no slab was added for a replacement");
        for( int i = 0; i < LIVE; i++ )
            ToriDraw_SceneElementRemove(scene, live[i]);
        TEST_ASSERT(scene->elements.live == 0, "all of them freed");
    }

    ToriDraw_SceneFree(scene);
    if( g_failures )
    {
        printf("scene_element_serial_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("scene_element_serial_test: all passed\n");
    return 0;
}
