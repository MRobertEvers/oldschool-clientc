#include "mapmaking/zone_models.h"

#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"

#include <assert.h>

/* v3's words before each model (world_zone_wire.u.c), and the bits of a shared one's key that are
 * the writer's; above them is a generation, which v4 has one of. */
enum
{
    NO_MODEL,
    UNSHARED_MODEL,
    SHARED,
    SHARED_FACES
};
#define KEY_BITS (((int64_t)1 << 40) - 1)
#define GENERATION ((int64_t)1 << 40)

/* The bytes of something shared: they follow, or stand where the zone named it first (v3's
 * world_zone_shared). */
static struct ToriDraw_WireIn
read_shared_bytes(
    struct ToriDraw_WireIn* in,
    int32_t* size)
{
    struct ToriDraw_WireIn bytes;

    *size = ToriDraw_WireGetI32(in);
    bytes = *in;
    if( *size > 0 )
        (void)ToriDraw_WireTake(in, (size_t)*size);
    else
    {
        bytes.at = (size_t)-(int64_t)*size;
        assert(bytes.at < in->at);
        *size = ToriDraw_WireGetI32(&bytes);
        assert(*size > 0);
    }
    return bytes;
}

/* v3's world_zone_get_model, which its builder has for itself. */
struct ToriDraw_ModelHandle
ZoneModels_ReadNext(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_Scene* scene)
{
    struct ToriDraw_LitColoursStore* const colours = ToriDraw_SceneLitColours(scene);
    struct ToriDraw_SharedFacesStore* const faces = ToriDraw_SceneSharedFaces(scene);
    struct ToriDraw_SharedModelStore* const models = ToriDraw_SceneSharedModels(scene);
    struct ToriDraw_ModelHandle model = { 0 };
    struct ToriDraw_LitColours* lit = NULL;
    struct ToriDraw_WireIn shared;
    uint64_t name;
    int64_t key;
    int32_t size;
    int how;

    (void)ToriDraw_WireGetI32(in); /* the sequence: RegionBuild_GetAnimatedLoc */
    how = ToriDraw_WireGetI32(in);
    if( how == NO_MODEL )
        return model;
    if( how == UNSHARED_MODEL )
        return ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(in));
    key = (ToriDraw_WireGetI64(in) & KEY_BITS) | GENERATION;
    shared = read_shared_bytes(in, &size);
    if( how == SHARED )
    {
        model = ToriDraw_SharedModelStoreAcquire(models, key);
        return model.kind != TORIDRAWMK_NONE
                   ? model
                   : ToriDraw_SharedModelStorePublish(
                         models, key, ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(&shared)));
    }
    assert(how == SHARED_FACES);
    if( !ToriDraw_SharedFacesStoreHasTemplate(faces, key) )
        ToriDraw_WireSharedFacesGet(&shared, faces, key);
    name = (uint64_t)ToriDraw_WireGetI64(in);
    if( name )
    {
        shared = read_shared_bytes(in, &size);
        lit = ToriDraw_WireLitColoursGet(&shared, (size_t)size, colours, name, GENERATION);
    }
    return ToriDraw_WireLentGet(in, faces, key, lit);
}
