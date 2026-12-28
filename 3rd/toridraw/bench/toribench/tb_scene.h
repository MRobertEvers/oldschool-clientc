#ifndef TORIBENCH_SCENE_H
#define TORIBENCH_SCENE_H

/*
 * The test scenes. All are generated from a fixed seed and need no game
 * files. A scene is a grid of tiles with models standing on them, which is what
 * the world painter orders, plus the camera stations it is timed from.
 */

#include "tb_mesh.h"
#include "tb_textures.h"

#include "toridraw_render_hd.h"

#include <stdbool.h>
#include <stdint.h>

#define TB_CAMERAS_MAX 8
#define TB_SCENE_LEVELS 4

enum TbItemKind
{
    TB_ITEM_GROUND,
    TB_ITEM_WALL,
    TB_ITEM_SCENERY,
    /** Registered with the painter again every frame, as characters are. */
    TB_ITEM_MOVER,
};

struct TbItem
{
    struct ToriDraw_Model* model;
    enum TbItemKind kind;
    int x;
    int y;
    int z;
    int yaw;
    int tile_x;
    int tile_z;
    int size;
    int level;
    /** A WallSide bit, and whether it is the tile's second wall. */
    int wall_side;
    bool second_wall;
    /** Resolves its own faces per pixel in the mixed painter. */
    bool depth_tested;
};

struct TbCamera
{
    int x;
    int y;
    int z;
    int pitch;
    int yaw;
    int tile_x;
    int tile_z;
};

enum TbSceneMode
{
    TB_SCENE_WORLD,
    /** A world seen in parallel projection, as the map editor draws it. */
    TB_SCENE_PARALLEL,
    /** Drawn through the HD pipeline. */
    TB_SCENE_HD,
    /** One model per cell of a grid of icons; no world. */
    TB_SCENE_ICONS,
};

struct TbScene
{
    const char* name;
    const char* stresses;
    enum TbSceneMode mode;
    /** Held near the real game's proportions. A full run counts it double. */
    bool realistic;

    int tiles;
    /** What the client projects with at this size, 0 for the library's default. */
    int projection_scale;
    /** What shows past the edge of the world, 0 for TB_BACKGROUND. */
    int background;
    /** (tiles + 1)^2 corner heights per level, for the painter's occlusion. */
    int16_t* heights;

    struct TbItem* items;
    int item_count;
    int item_capacity;
    struct ToriDraw_Model** models;
    int model_count;
    int model_capacity;

    struct TbCamera cameras[TB_CAMERAS_MAX];
    int camera_count;

    struct ToriDraw_HDMaterial materials[TB_TEXTURE_COUNT];
};

#define TB_SCENE_COUNT 17

const char*
tb_scene_name(int index);

/** -1 when no scene has that name. */
int
tb_scene_find(const char* name);

struct TbScene*
tb_scene_new(int index, const struct TbTextures* textures);

void
tb_scene_free(struct TbScene* scene);

struct TbSceneStats
{
    int models;
    int faces;
    int four_vertex_models;
    int gouraud_faces;
    int flat_faces;
    int textured_faces;
    int translucent_faces;
    int median_vertices;
    int p99_vertices;
};

void
tb_scene_stats(const struct TbScene* scene, struct TbSceneStats* out);

/** A hash of every coordinate, colour and placement: equal on two machines
 *  exactly when they are drawing the same scene. */
uint64_t
tb_scene_fingerprint(const struct TbScene* scene);

#endif
