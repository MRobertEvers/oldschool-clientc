#ifndef V4_SCENE_RECIPE_H
#define V4_SCENE_RECIPE_H

/*
 * What a body is made of: a list of steps, plain numbers. GameCore makes it from the types of the
 * cache and from what the server said (game/recipes.h), and gives it to Scene_LockBody. The same
 * steps are the same body: twenty goblins of one kind have one.
 */

enum
{
    /* A server may name 255 models and 255 colours for an npc. */
    SCENE_RECIPE_WORDS = 2300
};

struct SceneRecipe
{
    int count;
    int words[SCENE_RECIPE_WORDS];
};

enum SceneIconBorder
{
    SCENE_ICON_PLAIN,
    SCENE_ICON_SHADOW, /* as in an inventory */
    SCENE_ICON_WHITE,  /* chosen to be used */
    SCENE_ICON_BLACK
};

/* ---- the steps ---- */

/* Each is followed by its numbers. A step is about the model that was made last, but for JOIN. */
enum SceneStep
{
    STEP_PART,        /* a model of the cache */
    STEP_PLAYER,      /* v3 makes him whole: slots, colours, gender */
    STEP_PLAYER_HEAD, /* the same, unlit */
    STEP_JOIN,        /* all parts are one. 1: a single one too, for that welds it */
    STEP_COLOUR,      /* from, to */
    STEP_TEXTURE,     /* from, to */
    STEP_ONE_COLOUR,
    STEP_MIRROR,
    STEP_TURN, /* quarters */
    STEP_SIZE, /* x, z, height; 128 is as it is */
    STEP_MOVE, /* x, y, z */
    /* After each pose, as the reference does it. */
    STEP_POSED_TURN,
    STEP_POSED_SIZE,
    STEP_REST,       /* it can be posed, and this is how it stands when it is not */
    STEP_LIGHT,      /* 1: as an actor, 0: as scenery; contrast, ambient */
    STEP_LIGHT_HEAD, /* ambient: as an actor, but that */
    STEP_FLAGS,      /* ToriDraw_Model::flags */
    STEP_ICON, /* zoom, x, y and z angle, x and y offset, border. An icon that was made before is
                  laid on it */
    STEPS
};

/* How many numbers each has. */
extern int const k_scene_step_numbers[STEPS];

#endif
