#ifndef V4_BODIES_STEPS_H
#define V4_BODIES_STEPS_H

/* The steps by which a body is built: a list of ints, each step its enum BodyStep and then its
 * arguments. GameCore writes the list (game/recipes.h), bodies/body.c follows it; everybody else
 * just passes it on. */

enum SceneIconBorder
{
    SCENE_ICON_PLAIN,
    SCENE_ICON_SHADOW, /* as in an inventory */
    SCENE_ICON_WHITE,  /* chosen to be used */
    SCENE_ICON_BLACK
};

/* A step works on the model that was added last; only STEP_JOIN works on all. */
enum BodyStep
{
    STEP_ADD_MODEL, /* its cache id */
    STEP_JOIN,      /* merges all models. 1: even a single one, whose vertices are welded by that */
    STEP_COLOUR,    /* from, to */
    STEP_TEXTURE,   /* from, to */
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

/* How many arguments each step has. */
extern int const k_body_step_numbers[STEPS];

#endif
