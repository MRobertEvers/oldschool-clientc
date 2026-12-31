#ifndef V4_SCENE_RECIPE_H
#define V4_SCENE_RECIPE_H

/*
 * How a body is built, as a list of numbers. GameCore writes it from the types of the cache and
 * from what the server said (recipes/recipes.h) and gives it to Scene_LockRecipe; Scene hands it
 * back when the body has to be built (struct SceneRequest). Scene only compares the numbers: equal
 * recipes are the same body, so twenty goblins of one kind share one.
 */
#include <stdbool.h>

enum
{
    /* A server may name 255 models and 255 colours for an npc. */
    SCENE_RECIPE_WORDS = 2300
};

struct SceneRecipe
{
    bool is_icon; /* the result is a sprite and not a model */
    int count;
    int words[SCENE_RECIPE_WORDS];
};

#endif
