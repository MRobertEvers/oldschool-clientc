#ifndef ZONE_GEOMETRY_H
#define ZONE_GEOMETRY_H

/*
 * A finished zone's drawn locs and terrain, as bytes that name no address: two
 * blocks, each sized before it is written, offsets from its own start.
 *
 *   SHAPE  what a pick, a face sort and a raster read: positions, bounds,
 *          vertices, face indices, face types, priorities, alphas.
 *   LOOK   what only a raster or a bake reads: colours, textures, texture
 *          coordinates. The same models in the same order.
 *
 * No vertex format, no atlas, no renderer. What many placements share -- a
 * prototype drawn whole, or the faces and rest vertices of one lit from its
 * neighbours -- is a TEMPLATE, a pair of blocks of its own named by its key;
 * a zone lists the keys it uses and a model points into that list.
 *
 * An element that plays a sequence is posed every frame and is no part of the
 * static zone: the builder does not list it (WorldBuilder_ZoneElements), and
 * one that is listed is left out and counted (ZoneGeometry_Blocks::skipped).
 *
 * Depends on toridraw to read the models; on nothing of the builder.
 * Offsets are 32-bit and 0 is "absent". Resolve them once a model, before the
 * loop over its faces.
 */

#include "toridraw_types.h"

#include <stddef.h>
#include <stdint.h>

struct ToriDraw_Scene;

#define ZONE_GEOMETRY_SHAPE_MAGIC 0x31505A53u /* "SZP1" */
#define ZONE_GEOMETRY_LOOK_MAGIC 0x314B5A4Cu  /* "LZK1" */

struct ZoneGeometry_Element
{
    uint32_t model; /* ZoneGeometry_Shape in this block, 0: drawn from its template whole */
    int32_t ref;    /* the zone's reference it draws or borrows from, -1 none */
    int32_t x;      /* from the zone's corner */
    int32_t y;
    int32_t z;
    int32_t yaw;
    int32_t element_id;
    uint32_t look; /* ZoneGeometry_Look in the LOOK block, 0 as model */
};

/* ZoneGeometry_Shape::from_template: drawn from the referenced template. */
#define ZONE_GEOMETRY_VERTICES_FROM_TEMPLATE 1u
#define ZONE_GEOMETRY_INFOS_FROM_TEMPLATE 2u

struct ZoneGeometry_Shape
{
    uint8_t flags;
    uint8_t tile_sort_kernel;
    uint8_t model_priority;
    uint8_t has_bounds;
    uint32_t from_template;
    int32_t vertex_count;
    int32_t face_count;
    int32_t textured_face_count;
    struct ToriDraw_BoundsCylinder bounds;
    uint32_t info_flags;
    uint32_t vertices_x;
    uint32_t vertices_y;
    uint32_t vertices_z;
    uint32_t face_infos;
    /* Absent in a placement that borrows its faces: the template's. */
    uint32_t face_indices_a;
    uint32_t face_indices_b;
    uint32_t face_indices_c;
    uint32_t face_priorities;
    uint32_t face_alphas;
    uint32_t face_z_offsets;
};

struct ZoneGeometry_Look
{
    uint32_t face_colors_a;
    uint32_t face_colors_b;
    uint32_t face_colors_c;
    uint32_t face_colors;
    uint32_t face_textures;
    uint32_t textured_p_coordinate;
    uint32_t textured_m_coordinate;
    uint32_t textured_n_coordinate;
    uint32_t texture_render_types;
    uint32_t face_texture_coords;
};

/* The head of a zone's two blocks; a template's has no elements. */
struct ZoneGeometry_Head
{
    uint32_t magic;
    uint32_t bytes;
    int32_t zone_x;
    int32_t zone_z;
    int32_t element_count;
    uint32_t elements; /* SHAPE: ZoneGeometry_Element[] */
    int32_t ref_count;
    uint32_t refs;  /* SHAPE: int64_t[], template keys */
    uint32_t model; /* a template's one ZoneGeometry_Shape or _Look */
};

struct ZoneGeometry_Blocks
{
    void* shape;
    void* look;
    uint32_t shape_bytes;
    uint32_t look_bytes;
    int skipped;
};

/* Two 4-bit priorities a byte (ToriDraw_Model::face_priorities). */
static inline size_t
ZoneGeometry_PriorityBytes(int face_count)
{
    return (size_t)((face_count + 1) / 2);
}

static inline void const*
ZoneGeometry_At(
    void const* block,
    uint32_t offset)
{
    return offset ? (uint8_t const*)block + offset : 0;
}

/* Zone (zone_x, zone_z) of the window: `elements` in drawing order. Sizes
 * both blocks, then writes them. Release with ZoneGeometry_Free. */
struct ZoneGeometry_Blocks
ZoneGeometry_WriteZone(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z,
    int const* elements,
    int element_count);

/* The template of `element`'s model: false when it has none (it owns all it
 * draws). `*key` names it, whether or not it was written (`out` NULL). */
int
ZoneGeometry_WriteTemplate(
    struct ToriDraw_Scene* scene,
    int element,
    int64_t* key,
    struct ZoneGeometry_Blocks* out);

/* NULL blocks accepted. */
void
ZoneGeometry_Free(struct ZoneGeometry_Blocks* blocks);

#endif
