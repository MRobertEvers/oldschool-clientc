#ifndef WORLD_SHARELIGHT_U_C
#define WORLD_SHARELIGHT_U_C

#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "world/map/heightmap.h"
#include "sharelight_map.h"
#include "toridraw_light_model.h"
#include "toridraw_lighting.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "world_builder.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Released with the builder's transient maps: it lives one build. */
static void
lit_scratch_release(struct WorldBuilderLitScratch* scratch)
{
    assert(scratch);
    ToriMem_Free(ToriMem_Scene(), scratch->colours);
    scratch->colours = NULL;
    scratch->colour_faces = 0;
}

/*
 * Before a lent placement's lighting: it writes the builder's scratch, not
 * the block it shares with its template (ToriDraw_LitColoursBeginWrite).
 */
static void
sharelight_colours_begin(
    struct WorldBuilder* builder,
    struct ToriDraw_SceneElement* scene_element)
{
    struct WorldBuilderLitScratch* scratch;
    int fc;

    assert(builder);
    assert(scene_element);
    if( scene_element->model.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    scratch = &builder->lit_scratch;
    fc = scene_element->model.u.lent->base.face_count;
    if( fc > scratch->colour_faces )
    {
        ToriMem_Free(ToriMem_Scene(), scratch->colours);
        scratch->colour_faces = fc * 2;
        scratch->colours =
            ToriMem_Alloc(ToriMem_Scene(), (size_t)scratch->colour_faces * 3u * sizeof(*scratch->colours));
        assert(scratch->colours);
    }
    ToriDraw_LitColoursBeginWrite(scene_element->model, scratch->colours, scratch->colour_faces);
}

/*
 * A lent placement is lit once, here or in the default pass, and nothing
 * writes its colours after: share them with every identical placement of the
 * same world (ToriDraw_LitColoursIntern). A lender's own arrays move into a
 * block in the world's arena, where the placement's memory is.
 */
static void
sharelight_intern_colours(
    struct WorldBuilder* builder,
    struct ToriDraw_SceneElement* scene_element)
{
    struct ToriDraw_LitColoursStore* store;
    struct WorldMemScope scope;

    assert(builder);
    assert(scene_element);
    if( scene_element->model.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    /* The store is the scene's: made outside the scope. */
    store = ToriDraw_SceneLitColours(builder->scene);
    scope = world_shared_scope();
    ToriDraw_LitColoursIntern(store, scene_element->model, world_shared_key(0));
    world_mem_scope_leave(scope);
}

#endif
