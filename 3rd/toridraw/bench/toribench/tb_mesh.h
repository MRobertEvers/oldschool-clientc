#ifndef TORIBENCH_MESH_H
#define TORIBENCH_MESH_H

/*
 * A small mesh builder for low-polygon, RuneScape-style models.
 *
 * Units are the game's: 128 to a tile, y up is negative, colours are HSL16.
 * Planar panels own their corners and are flat-shaded; lofts, tubes and clumps
 * share corners and are gouraud-shaded. That is how the game's models divide,
 * and it is what gives a scene the game's mix of face classes.
 */

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

#define TB_MESH_VERTICES_MAX 9000
#define TB_MESH_FACES_MAX 9000

/** Hue (0..63) and saturation (0..7), the upper nine bits of an HSL16. */
#define TB_HUE(hue, saturation) (((hue) << 3) | (saturation))

/* Texture ids every scene registers (tb_textures.c). */
enum TbTextureId
{
    TB_TEXTURE_STONE,
    TB_TEXTURE_PLANKS,
    TB_TEXTURE_WATER,
    TB_TEXTURE_ROOF,
    TB_TEXTURE_PAVING,
    /** Colour-keyed: RGB 0 is a hole. */
    TB_TEXTURE_LEAVES,
    TB_TEXTURE_LATTICE,
    /* Opaque again: for the scenes after real places. */
    TB_TEXTURE_RIVER,
    TB_TEXTURE_COBBLE,
    TB_TEXTURE_MOSAIC,
    TB_TEXTURE_MARSH,
    TB_TEXTURE_COUNT,
};

struct TbVec
{
    float x;
    float y;
    float z;
};

struct TbRing
{
    float y;
    float x;
    float z;
    float radius_x;
    float radius_z;
};

struct TbRandom
{
    uint32_t state;
};

uint32_t
tb_random(struct TbRandom* random);

float
tb_random_range(struct TbRandom* random, float low, float high);

struct TbMesh;

struct TbMesh*
tb_mesh_new(uint32_t seed);

void
tb_mesh_free(struct TbMesh* mesh);

struct TbRandom*
tb_mesh_random(struct TbMesh* mesh);

/* State the faces added next carry. */

/** -1 for none. */
void
tb_mesh_texture(struct TbMesh* mesh, int texture);

/** 0 opaque .. 255 invisible. */
void
tb_mesh_transparency(struct TbMesh* mesh, int transparency);

/** 0..11: a higher priority draws later within the model. */
void
tb_mesh_priority(struct TbMesh* mesh, int priority);

/** Textured faces added one by one take their picture from this frame: corner,
 *  the end of u, the end of v. Quads bring their own. Until the mesh is finished. */
void
tb_mesh_frame(struct TbMesh* mesh, int corner, int u_end, int v_end);

/** Texture render type of the quads added next: 0 plane, 1 cylinder, 2 cube,
 *  3 sphere. Only an HD render reads anything but 0. */
void
tb_mesh_mapping(struct TbMesh* mesh, int render_type);

int
tb_vertex(struct TbMesh* mesh, float x, float y, float z);

void
tb_face(struct TbMesh* mesh, int a, int b, int c, int hue, int light);

/** Corners clockwise as seen from outside, from the top left. */
void
tb_quad(struct TbMesh* mesh, int a, int b, int c, int d, int hue, int light);

/** A flat-shaded quad with corners of its own. Same corner order. */
void
tb_panel(
    struct TbMesh* mesh, struct TbVec a, struct TbVec b, struct TbVec c, struct TbVec d, int hue,
    int light);

/** The same, visible from behind as well: cloth, signs, leaves. */
void
tb_sheet(
    struct TbMesh* mesh, struct TbVec a, struct TbVec b, struct TbVec c, struct TbVec d, int hue,
    int light);

void
tb_box(
    struct TbMesh* mesh, struct TbVec low, struct TbVec high, int hue, int light);

/** Rings from top to bottom, joined. `cap` closes the top. */
void
tb_loft(
    struct TbMesh* mesh, int sides, int ring_count, const struct TbRing* rings, int hue, int light,
    bool cap);

void
tb_tube(
    struct TbMesh* mesh, struct TbVec from, struct TbVec to, float radius_from, float radius_to,
    int sides, int hue, int light);

/** An uneven ball: foliage, heads, fruit, rocks. */
void
tb_clump(
    struct TbMesh* mesh, struct TbVec centre, struct TbVec radius, int sides, int bands, int hue,
    int light, float unevenness, int light_variation);

/**
 * Light the mesh, turn it into a library model and empty the builder.
 * `hd` allocates the HD tail as well; tb_scene_build_mappings fills it in.
 */
struct ToriDraw_Model*
tb_mesh_finish(struct TbMesh* mesh, bool hd);

void
tb_model_free(struct ToriDraw_Model* model);

static inline struct TbVec
tb_vec(float x, float y, float z)
{
    struct TbVec v = { x, y, z };
    return v;
}

#endif
