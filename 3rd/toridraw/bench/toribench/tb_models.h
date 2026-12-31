#ifndef TORIBENCH_MODELS_H
#define TORIBENCH_MODELS_H

/* The model kit the scenes are built from. Every function empties the mesh it
 * is given and returns a model the caller owns. */

#include "tb_mesh.h"

enum TbPerson
{
    TB_PERSON_GUARD,
    TB_PERSON_WIZARD,
    TB_PERSON_FARMHAND,
    TB_PERSON_TOWNSWOMAN,
    TB_PERSON_KNIGHT,
    TB_PERSON_MONK,
    TB_PERSON_COUNT,
};

/** One-tile wall pieces along the south edge, outside facing -z. */
enum TbWall
{
    TB_WALL_BEAM,
    TB_WALL_BRACE,
    TB_WALL_WINDOW,
    TB_WALL_DOOR,
    TB_WALL_STONE,
    TB_WALL_STONE_WINDOW,
    TB_WALL_STONE_DOOR,
    TB_WALL_COUNT,
};

enum TbCastleWall
{
    TB_CASTLE_SLIT,
    TB_CASTLE_GATE,
    TB_CASTLE_BANNER,
    TB_CASTLE_COUNT,
};

enum TbFortisWall
{
    TB_FORTIS_BRICK,
    TB_FORTIS_WINDOW,
    TB_FORTIS_DOOR,
    TB_FORTIS_PLASTER,
    TB_FORTIS_COUNT,
};

struct ToriDraw_Model* tb_model_person(struct TbMesh* mesh, enum TbPerson kind);
struct ToriDraw_Model* tb_model_cow(struct TbMesh* mesh, bool brown);
struct ToriDraw_Model* tb_model_chicken(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_dragon(struct TbMesh* mesh);

struct ToriDraw_Model* tb_model_oak(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_pine(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_bush(struct TbMesh* mesh);
struct ToriDraw_Model*
tb_model_fronds(struct TbMesh* mesh, int hue, int count, float height, int light);
struct ToriDraw_Model* tb_model_flowers(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_rock(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_cabbages(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_crystal(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_mist(struct TbMesh* mesh);

struct ToriDraw_Model* tb_model_barrel(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_crate(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_hay(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_fence(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_lattice(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_lamp(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_signpost(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_bench(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_fountain(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_stall(struct TbMesh* mesh, int goods);
/** `rail` -1 or 1 puts a handrail on that side, 0 none. */
struct ToriDraw_Model* tb_model_bridge(struct TbMesh* mesh, int rail);

struct ToriDraw_Model* tb_model_wall(struct TbMesh* mesh, enum TbWall kind);
/** One tile of a ridge roof over a house `depth` tiles deep. */
struct ToriDraw_Model* tb_model_roof(
    struct TbMesh* mesh, int tile, int depth, bool west_end, bool east_end, bool thatched);
struct ToriDraw_Model* tb_model_gable(struct TbMesh* mesh, int tile, int depth, bool west);
struct ToriDraw_Model* tb_model_chimney(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_castle_wall(struct TbMesh* mesh, enum TbCastleWall kind);
struct ToriDraw_Model* tb_model_tower(struct TbMesh* mesh, bool roofed);
struct ToriDraw_Model* tb_model_pillar(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_hall_wall(struct TbMesh* mesh, bool window);
struct ToriDraw_Model* tb_model_banquet_table(struct TbMesh* mesh);
/* For the scenes after real places (tb_models_places.c). */
struct ToriDraw_Model* tb_model_fortis_wall(struct TbMesh* mesh, enum TbFortisWall kind);
struct ToriDraw_Model* tb_model_fortis_roof(struct TbMesh* mesh, bool garden);
struct ToriDraw_Model* tb_model_awning(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_wares(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_cypress(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_column(struct TbMesh* mesh, float height);
struct ToriDraw_Model* tb_model_balustrade(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_crystal_tree(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_elven_wall(struct TbMesh* mesh, bool arch);
struct ToriDraw_Model* tb_model_elven_banner(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_elven_tower(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_planter(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_battlement(struct TbMesh* mesh, bool door);
struct ToriDraw_Model* tb_model_gravestone(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_swamp_tree(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_swamp_roots(struct TbMesh* mesh, int variant);
struct ToriDraw_Model* tb_model_lilies(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_frog(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_rat(struct TbMesh* mesh);
struct ToriDraw_Model* tb_model_foam(struct TbMesh* mesh, int count);
struct ToriDraw_Model* tb_model_falls(struct TbMesh* mesh, float height, int variant);
struct ToriDraw_Model* tb_model_scuffs(struct TbMesh* mesh, int hue, int light);
struct ToriDraw_Model* tb_model_grass(struct TbMesh* mesh, int hue, int light);
struct ToriDraw_Model* tb_model_wall_banner(struct TbMesh* mesh, int hue);
struct ToriDraw_Model* tb_model_boulders(struct TbMesh* mesh, int count, float reach);

/** An altar whose parts use all four texture mappings. An HD model. */
struct ToriDraw_Model* tb_model_shrine(struct TbMesh* mesh, int variant);

#endif
