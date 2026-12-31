#ifndef V4_MODELBUILDER_MODEL_BUILD_STEPS_H
#define V4_MODELBUILDER_MODEL_BUILD_STEPS_H

/* The steps by which a body is built: a list of ints, each step its enum ModelBuildStep and then
 * its arguments. GameCore writes the list (recipes/recipes.h), modelbuilder/model_build.c follows
 * it; everybody else just passes it on. */

enum SceneIconBorder
{
    SCENE_ICON_PLAIN,
    SCENE_ICON_SHADOW, /* as in an inventory */
    SCENE_ICON_WHITE,  /* chosen to be used */
    SCENE_ICON_BLACK
};

/* A step works on the model that was added last; only STEP_MERGE works on all. */
enum ModelBuildStep
{
    STEP_ADD_MODEL, /* its cache id */
    STEP_MERGE,     /* merges all models. 1: even a single one, whose vertices are welded by that */
    STEP_REPLACE_COLOUR,  /* from, to */
    STEP_REPLACE_TEXTURE, /* from, to */
    STEP_SET_COLOUR,
    STEP_MIRROR,
    STEP_ROTATE, /* quarters */
    STEP_SCALE,  /* x, z, height; 128 is as it is */
    STEP_MOVE,   /* x, y, z */
    /* After each pose, as the reference does it. */
    STEP_ROTATE_AFTER_POSE,
    STEP_SCALE_AFTER_POSE,
    STEP_SET_REST_POSE, /* it can be posed, and this is how it stands when it is not */
    STEP_LIGHT,         /* 1: as an actor, 0: as scenery; contrast, ambient */
    STEP_LIGHT_HEAD,    /* ambient: as an actor, but that */
    STEP_FLAGS,         /* ToriDraw_Model::flags */
    STEP_ICON, /* zoom, x, y and z angle, x and y offset, border. An icon that was made before is
                  laid on it */
    STEPS
};

/* How many arguments each step has. */
extern int const k_body_step_numbers[STEPS];

#endif
