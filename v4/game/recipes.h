#ifndef V4_GAME_RECIPES_H
#define V4_GAME_RECIPES_H

/*
 * The makers of recipes (scene/recipe.h): how something looks by its type in the cache and by what
 * the server said of it, in the steps of bodies/steps.h. A type is one of v3's, as Configs answers
 * it. Which npc or loc a varp makes of another is looked up before. Included by game/ alone.
 */
#include "bodies/steps.h"
#include "scene/recipe.h"

#include <stdbool.h>

struct Configs;
struct ToriRS_FeatureTable;
struct ToriRS_Location;
struct ToriRS_Npctype;
struct ToriRS_Objtype;
struct ToriRS_Spotanimtype;
struct WorldEntity_ObjStack;
struct WorldNpcOverride;

/* Each writes `out` anew. One that names no model is a body of which nothing is seen: an npc may be
 * so. */

/* `custom`: what the server changed of it, or NULL; not one that is drawn as a player
 * (Recipe_NpcLook). `for_player`: a player who is drawn as this npc. */
void
Recipe_Npc(
    struct SceneRecipe* out,
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom,
    struct ToriRS_FeatureTable const* features,
    bool for_player);
void
Recipe_NpcHead(
    struct SceneRecipe* out,
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom);

/* `slots` and `colours` as in struct PktPlayerAppearance, with what a sequence puts in his hands
 * already in them. */
void
Recipe_Player(
    struct SceneRecipe* out,
    struct Configs* configs,
    int const slots[12],
    int const colours[5],
    int gender);
void
Recipe_PlayerHead(
    struct SceneRecipe* out,
    struct Configs* configs,
    int const slots[12],
    int const colours[5],
    int gender,
    struct ToriRS_FeatureTable const* features);
/* An npc that the server gave a player's body (custom->player), as such. `kits`: what
 * custom->body_type wears when nothing is said (-1 none), by part of the body. */
void
Recipe_NpcLook(
    struct WorldNpcOverride const* custom,
    int const kits[7],
    int slots[12],
    int colours[5]);

/* `half`: a wall round a corner (shape 2) and a double wall decoration (8) are two bodies, 0 and 1;
 * all else is one, 0. `moves`: it plays a sequence, its type's or one that the server said.
 * `out_yaw`: it is to be placed turned by that. False: the type has nothing for this shape. */
bool
Recipe_Loc(
    struct SceneRecipe* out,
    struct ToriRS_Location const* type,
    int shape,
    int angle,
    int half,
    bool moves,
    int* out_yaw);

/* The obj that so many of it look like: itself, or a pile. */
int
Recipe_CountedObj(
    struct ToriRS_Objtype const* type,
    int count);

/* A note is drawn by two types: `obj` is the note, `paper` its cert_template; all else has none
 * (NULL). `custom`: the item, when the server changed how it looks, or NULL. */
void
Recipe_GroundObj(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj,
    struct ToriRS_Objtype const* paper,
    struct WorldEntity_ObjStack const* custom);

/* On a component of the kind "model": as large as in its icon. */
void
Recipe_ShownObj(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj);

/* A sprite of 36 x 32. `obj`: what is seen: of a note the obj it stands for, counted as 10, with
 * `paper` under it; of a placeholder the obj that it stands for. False: it has no picture. */
bool
Recipe_ObjIcon(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj,
    struct ToriRS_Objtype const* paper,
    enum SceneIconBorder border);

void
Recipe_Spotanim(
    struct SceneRecipe* out,
    struct ToriRS_Spotanimtype const* type);

/* What a plugin puts into the world: a model of the cache, or what a graphic of the cache shows
 * (`type`; `model` is not read), with colours of its own and lit more or less. */
struct RecipeOwn
{
    int const* from;
    int const* to;
    int colours;
    int contrast;
    int ambient;
};
void
Recipe_Object(
    struct SceneRecipe* out,
    int model,
    struct ToriRS_Spotanimtype const* type,
    struct RecipeOwn const* own);

#endif
