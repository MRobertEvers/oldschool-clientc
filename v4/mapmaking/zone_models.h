#ifndef V4_MAPMAKING_ZONE_MODELS_H
#define V4_MAPMAKING_ZONE_MODELS_H

/*
 * The models of a zone that KIND_WORLD has made (world_kind.h), read from v3's bytes of it.
 */
#include "toridraw_types.h"
#include "toridraw_wire.h"

struct ToriDraw_Scene;

/* The next model in the bytes; kind NONE: that one has none. The caller's. What many share is kept
 * in the stores of `scene`. */
struct ToriDraw_ModelHandle
ZoneModels_ReadNext(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_Scene* scene);

#endif
