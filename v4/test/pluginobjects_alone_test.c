/*
 * What plugins put into the world, without a game: `make -C v4 test-pluginobjects_alone`. When an
 * object's asset must be built again, where it stands, and what a mesh becomes.
 */
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "plugin/plugin_geometry.h"
#include "pluginobjects/plugin_objects.h"
#include "toridraw.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* Lumbridge's castle. */
static struct PluginObjectArea const k_area = { .x = 3168, .z = 3168, .size = 104 };
enum
{
    TILE_X = 3222,
    TILE_Z = 3218
};

static void
says_when_the_asset_must_be_built_again(void)
{
    struct PluginObjects* const o = PluginObjects_New();
    int const handle = PluginObjects_CreateObject(o);

    CHECK(handle >= 0);
    CHECK(PluginObjects_SetModel(o, handle, TORIRS_HOST_MODEL_CACHE, 1000));
    CHECK(!PluginObjects_SetModel(o, handle, TORIRS_HOST_MODEL_CACHE, 1000));
    CHECK(PluginObjects_SetLight(o, handle, 10, 20));
    CHECK(!PluginObjects_SetLight(o, handle, 10, 20));
    CHECK(!PluginObjects_ClearRecolors(o, handle));
    for( int i = 0; i < TORIRS_PLUGIN_OBJECT_RECOLORS_MAX; i++ )
        CHECK(PluginObjects_AddRecolor(o, handle, i, i + 1));
    CHECK(!PluginObjects_AddRecolor(o, handle, 100, 101));
    CHECK(PluginObjects_ClearRecolors(o, handle));

    /* A sequence begins with the first entity, or when it is set. */
    PluginObjects_SetAsset(o, handle, 77, 5, 300);
    PluginObjects_SetAsset(o, handle, 77, 6, 400);
    CHECK(PluginObjects_GetAsset(o, handle) == 6);
    CHECK(PluginObjects_GetSequenceStart(o, handle) == 300);
    CHECK(PluginObjects_SetSequence(o, handle, 808, true, 500));
    CHECK(!PluginObjects_SetSequence(o, handle, 808, true, 600));
    CHECK(PluginObjects_GetSequenceStart(o, handle) == 500);
    CHECK(PluginObjects_FindByEntity(o, 77) == handle);
    CHECK(PluginObjects_FindByEntity(o, 78) == -1);
    PluginObjects_Free(o);
}

static void
says_where_an_object_stands(void)
{
    struct PluginObjects* const o = PluginObjects_New();
    int const handle = PluginObjects_CreateObject(o);
    int const outside = PluginObjects_CreateObject(o);
    struct PluginObjectPlace place = { .handle = -1 };
    int entity = 0;

    PluginObjects_SetPosition(o, handle, TILE_X * 128 + 10, TILE_Z * 128 + 20, 1, 30, 512);
    PluginObjects_SetPosition(o, outside, (k_area.x + k_area.size) * 128, TILE_Z * 128, 0, 0, 0);
    PluginObjects_SetActive(o, handle, true);
    PluginObjects_SetActive(o, outside, true);
    CHECK(!PluginObjects_NextPlace(o, k_area, &place)); /* they have no entity */
    PluginObjects_SetAsset(o, handle, 77, 5, 0);
    PluginObjects_SetAsset(o, outside, 78, 5, 0);
    CHECK(PluginObjects_NextPlace(o, k_area, &place));
    CHECK(place.handle == handle && place.entity == 77);
    CHECK(place.x == (TILE_X - k_area.x) * 128 + 10 && place.z == (TILE_Z - k_area.z) * 128 + 20);
    CHECK(place.level == 1 && place.height == 30 && place.yaw == 512);
    CHECK(!PluginObjects_NextPlace(o, k_area, &place));

    CHECK(PluginObjects_DestroyObject(o, handle));
    CHECK(!PluginObjects_DestroyObject(o, handle));
    CHECK(PluginObjects_NextRemoved(o, &entity) && entity == 77);
    CHECK(!PluginObjects_NextRemoved(o, &entity));
    /* What is asked of one that is gone does nothing. */
    CHECK(!PluginObjects_FindObject(o, handle));
    CHECK(!PluginObjects_SetActive(o, handle, true));
    PluginObjects_Free(o);
}

static void
builds_a_mesh(void)
{
    struct PluginObjects* const o = PluginObjects_New();
    int const mesh = PluginObjects_CreateMesh(o);
    int const handle = PluginObjects_CreateObject(o);
    struct ToriDraw_Model* model;

    CHECK(PluginObjects_NextOutdated(o, -1) == -1);
    CHECK(PluginObjects_SetModel(o, handle, TORIRS_HOST_MODEL_MESH, mesh));
    CHECK(!PluginObjects_BuildMeshModel(o, handle)); /* it has no face yet */
    CHECK(PluginObjects_AddVertex(o, mesh, 0, 0, 0) == 0);
    CHECK(PluginObjects_AddVertex(o, mesh, 128, 0, 0) == 1);
    CHECK(PluginObjects_AddVertex(o, mesh, 0, -100, 128) == 2);
    CHECK(PluginObjects_AddFace(o, mesh, 0, 1, 2, 5000, 0) == 0);
    CHECK(PluginObjects_NextOutdated(o, -1) == handle);
    CHECK(PluginObjects_NextOutdated(o, handle) == -1);
    model = PluginObjects_BuildMeshModel(o, handle);
    CHECK(model);
    CHECK(model->vertex_count == 3 && model->face_count == 1);
    PluginObjects_LightModel(o, handle, model);
    ToriDraw_ModelFree(model);

    /* Built from the mesh as it is now: outdated again only when the mesh changes. */
    PluginObjects_SetAsset(o, handle, 77, 5, 0);
    CHECK(PluginObjects_NextOutdated(o, -1) == -1);
    PluginObjects_AddVertex(o, mesh, 1, 1, 1);
    CHECK(PluginObjects_NextOutdated(o, -1) == handle);
    PluginObjects_SetAsset(o, handle, 77, 6, 0);
    PluginObjects_DestroyMesh(o, mesh);
    CHECK(PluginObjects_NextOutdated(o, -1) == handle);
    CHECK(!PluginObjects_BuildMeshModel(o, handle));
    CHECK(PluginObjects_AddVertex(o, mesh, 0, 0, 0) == -1);
    PluginObjects_Free(o);
}

static void
keeps_a_shipped_model(void)
{
    struct PluginObjects* const o = PluginObjects_New();
    int const handle = PluginObjects_CreateObject(o);
    struct ToriRS_Model* const first = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*first));
    struct ToriRS_Model* const second = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*second));

    CHECK(PluginObjects_SetModel(o, handle, TORIRS_HOST_MODEL_ASSET, 2));
    CHECK(!PluginObjects_FindShippedModel(o, handle));
    PluginObjects_SetShippedModel(o, 2, first);
    CHECK(PluginObjects_FindShippedModel(o, handle) == first);
    CHECK(PluginObjects_NextOutdated(o, -1) == handle);
    PluginObjects_SetShippedModel(o, 2, second);
    CHECK(PluginObjects_FindShippedModel(o, handle) == second);
    PluginObjects_RemoveShippedModel(o, 2);
    PluginObjects_RemoveShippedModel(o, 2);
    CHECK(!PluginObjects_FindShippedModel(o, handle));
    PluginObjects_Free(o);
}

int
main(void)
{
    says_when_the_asset_must_be_built_again();
    says_where_an_object_stands();
    builds_a_mesh();
    keeps_a_shipped_model();
    printf("pluginobjects_alone: PASS\n");
    return 0;
}
