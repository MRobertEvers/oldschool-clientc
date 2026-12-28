/*
 * The scene half of a world rebuild's parts (world/world_wire.c) read back by a
 * scene whose element ids are not the writer's: what a threaded swap does on
 * the game thread. Every live scenery entity must still be found by its own
 * (remapped) element -- the pick's lookup -- and the minimap's ground colours
 * must arrive as they were written (logs/taskq/painter_nocopy/WEB_MINIMAP_BLACK.md:
 * copied slot for slot, a threaded swap picked no scenery).
 */
#include "test_harness.h"

#include "engine/world_builder/scenery_element.h"
#include "world/map/minimap.h"
#include "mem/torirs_mem.h"
#include "toridraw_element_id.h"
#include "world/world_wire.h"

#include <stdio.h>
#include <string.h>

/* The reader's scene numbers the same elements 100 higher, the kind kept. */
enum
{
    WIRE_TEST_REMAP_LIMIT = 16
};

static void
wire_test_map(int* remap)
{
    for( int i = 0; i < WIRE_TEST_REMAP_LIMIT; i++ )
        remap[i] = i + 100;
}

void
test_scene_wire_reslots_scenery(void)
{
    static int const elements[3] = { 5, 9, 12 };
    char actions[5][32] = { "Examine", "Open", "", "", "" };
    struct World* writer;
    struct World* reader;
    struct ToriDraw_WireOut out;
    struct ToriDraw_WireIn in;
    struct World_SceneSummary wrote;
    struct World_SceneSummary read;
    uint8_t* bytes;
    size_t size;
    int remap[WIRE_TEST_REMAP_LIMIT];
    struct ToriDraw_WireMap const map = {
        remap, WIRE_TEST_REMAP_LIMIT, WIRE_TEST_REMAP_LIMIT + 100, TORIDRAW_ELEMENT_INDEX_MASK
    };
    struct World_WireReader reading;
    int reads = 0;

    printf("TEST: a world's scene half read into a scene with other element ids\n");
    writer = World_TestMakeReady(64);
    for( int i = 0; i < 3; i++ )
        TEST_ASSERT(
            World_SceneryRegister(writer, SceneryElement_Slot(elements[i]), elements[i], 900 + i, 4 + i, 5, 0, 1, 1, 10, 0, 0, "Door", actions, 1) >= 0,
            "scenery register");
    minimap_set_tile_color(writer->minimap, 3, 4, 0, 0x336633, MINIMAP_BACKGROUND);
    minimap_set_tile_color(writer->minimap, 6, 4, 0, 0x777777, MINIMAP_FOREGROUND);
    World_SceneSummaryOf(writer, &wrote);
    wrote.scenery_pickable = SceneryElement_PickableCount(writer);
    TEST_ASSERT(wrote.scenery == 3 && wrote.scenery_pickable == 3, "the writer's scenery is pickable");
    TEST_ASSERT(wrote.minimap_ground == 2 && wrote.minimap_underlay == 1, "the writer's minimap has ground");

    ToriDraw_WireOutCount(&out);
    World_WireScenePut(&out, writer);
    World_WireProvenancePut(&out, writer);
    size = out.at;
    bytes = ToriMem_Alloc(ToriMem_Scene(), size);
    ToriDraw_WireOutInto(&out, bytes, size);
    World_WireScenePut(&out, writer);
    World_WireProvenancePut(&out, writer);
    TEST_ASSERT(out.at == size, "the scene half's size");

    reader = World_New();
    World_ResetScene(reader, 50, 50, 64);
    World_SetFeatures(reader, ToriRS_Features_OSRS());
    ToriDraw_WireIn(&in, bytes, size);
    World_WireReader_Begin(&reading, &in);
    TEST_ASSERT(in.at == in.size, "the scene half looked over whole");
    wire_test_map(remap);
    for( uint32_t at = 0; at < World_WireReader_Units(&reading); at += 3, reads++ )
        World_WireReader_Read(&reading, reader, &map, 3);
    World_WireReader_End(&reading, reader);
    TEST_ASSERT(reads > 1, "it is read in parts");
    World_SceneSummaryOf(reader, &read);
    read.scenery_pickable = SceneryElement_PickableCount(reader);

    TEST_ASSERT(read.scenery == 3, "three scenery read");
    TEST_ASSERT(
        read.scenery_pickable == 3, "every scenery found by its element in the reader's scene");
    for( int i = 0; i < 3; i++ )
    {
        struct WorldEntity_Scenery const* sc =
            SceneryElement_Get(reader, ToriDraw_WireMapElement(&map, elements[i]));
        TEST_ASSERT(sc && sc->loc_id == 900 + i, "a loc picked by its remapped element");
        TEST_ASSERT(SceneryElement_Get(reader, elements[i]) == NULL, "not by the writer's element");
    }
    TEST_ASSERT(read.sum_scenery == wrote.sum_scenery, "the same scenery");
    TEST_ASSERT(read.minimap_ground == 2 && read.minimap_underlay == 1, "the minimap's ground arrived");
    TEST_ASSERT(read.sum_minimap == wrote.sum_minimap, "the same minimap");
    TEST_ASSERT(read.sum_heights == wrote.sum_heights && read.sum_collision == wrote.sum_collision &&
                    read.sum_tile_flags == wrote.sum_tile_flags,
        "the same heights, collision and tile flags");

    ToriMem_Free(ToriMem_Scene(), bytes);
    World_Free(reader);
    World_Free(writer);
}
