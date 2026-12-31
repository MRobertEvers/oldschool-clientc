#include "modelbuilder/model_build.h"

#include "mem/torirs_mem.h"
#include "modelbuilder/model_build_steps.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_model_sprite.h"
#include "toridraw_model_transform.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <string.h>

enum
{
    /* Each step counts the vertices of its model. So many take 1 ms and more on a slow phone. */
    VERTICES_PER_TURN = 6000,
    ICON_WIDTH = 36,
    ICON_HEIGHT = 32
};

struct ModelBuild
{
    int const* steps;
    int steps_size;
    struct ToriDraw_Scene* draw_scene;
    int next_step; /* the next step */
    int vertices_this_turn;
    /* One for each STEP_ADD_MODEL, in their order. */
    int* input_model_ids;
    struct ToriDraw_Model** input_models; /* NULL: not set yet, or already used */
    int input_model_count;
    int next_input_model;
    struct ToriDraw_Model** work_models; /* what the steps work on: room for all input models */
    int work_model_count;
    struct ToriDraw_Sprite* icon;
    bool is_taken;
    bool has_disabled_textures;
    /* A bit for each texture id: those that the models use, and those to be removed. */
    uint8_t textures[TORIDRAW_TEXTURE_ID_CAPACITY / 8];
    uint8_t disabled_textures[TORIDRAW_TEXTURE_ID_CAPACITY / 8];
};

int const k_body_step_numbers[STEPS] = {
    [STEP_ADD_MODEL] = 1,
    [STEP_MERGE] = 1,
    [STEP_REPLACE_COLOUR] = 2,
    [STEP_REPLACE_TEXTURE] = 2,
    [STEP_SET_COLOUR] = 1,
    [STEP_ROTATE] = 1,
    [STEP_SCALE] = 3,
    [STEP_MOVE] = 3,
    [STEP_ROTATE_AFTER_POSE] = 1,
    [STEP_SCALE_AFTER_POSE] = 3,
    [STEP_LIGHT] = 3,
    [STEP_LIGHT_HEAD] = 1,
    [STEP_FLAGS] = 1,
    [STEP_ICON] = 7,
};

static int
find_next_step(
    struct ModelBuild const* b,
    int step_at)
{
    return step_at + 1 + k_body_step_numbers[b->steps[step_at]];
}

static bool
is_texture_id(int id)
{
    return id >= 0 && id < TORIDRAW_TEXTURE_ID_CAPACITY;
}

static bool
has_bit(
    uint8_t const* bits,
    int index)
{
    return bits[index / 8] >> (index % 8) & 1u;
}

static void
set_bit(
    uint8_t* bits,
    int index)
{
    bits[index / 8] |= (uint8_t)(1u << (index % 8));
}

struct ModelBuild*
ModelBuild_New(
    int const* steps,
    int count,
    struct ToriDraw_Scene* drawn)
{
    struct ModelBuild* const b = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*b));
    size_t input_models = 0;

    assert(b);
    assert(steps);
    assert(drawn);
    b->steps = steps;
    b->steps_size = count;
    b->draw_scene = drawn;
    for( int step_at = 0; step_at < count; step_at = find_next_step(b, step_at) )
        input_models += steps[step_at] == STEP_ADD_MODEL;
    b->input_model_ids =
        ToriMem_Calloc(ToriMem_Scene(), input_models + 1, sizeof(*b->input_model_ids));
    b->input_models = ToriMem_Calloc(ToriMem_Scene(), input_models + 1, sizeof(*b->input_models));
    b->work_models = ToriMem_Calloc(ToriMem_Scene(), input_models + 1, sizeof(*b->work_models));
    assert(b->input_model_ids);
    assert(b->input_models);
    assert(b->work_models);
    for( int step_at = 0; step_at < count; step_at = find_next_step(b, step_at) )
        if( steps[step_at] == STEP_ADD_MODEL )
            b->input_model_ids[b->input_model_count++] = steps[step_at + 1];
        else if( steps[step_at] == STEP_REPLACE_TEXTURE && is_texture_id(steps[step_at + 2]) )
            set_bit(b->textures, steps[step_at + 2]);
    return b;
}

/* ---- models and textures ---- */

int
ModelBuild_GetModelId(
    struct ModelBuild const* b,
    int i)
{
    assert(b);
    assert(i >= 0);
    return i < b->input_model_count ? b->input_model_ids[i] : -1;
}

void
ModelBuild_SetModel(
    struct ModelBuild* b,
    int i,
    struct ToriDraw_Model* model)
{
    assert(b);
    assert(i >= 0);
    assert(i < b->input_model_count);
    assert(!b->input_models[i]);
    assert(model);
    b->input_models[i] = model;
    for( int face = 0; model->face_textures && face < model->face_count; face++ )
        if( is_texture_id((int)model->face_textures[face]) )
            set_bit(b->textures, (int)model->face_textures[face]);
}

int
ModelBuild_FindNextTexture(
    struct ModelBuild const* b,
    int after)
{
    assert(b);
    assert(after >= -1);
    for( int id = after + 1; id < TORIDRAW_TEXTURE_ID_CAPACITY; id++ )
        if( id % 8 == 0 && !b->textures[id / 8] )
            id += 7;
        else if( has_bit(b->textures, id) )
            return id;
    return -1;
}

void
ModelBuild_DisableTexture(
    struct ModelBuild* b,
    int texture)
{
    assert(b);
    assert(is_texture_id(texture));
    set_bit(b->disabled_textures, texture);
    b->has_disabled_textures = true;
}

/* ---- the steps ---- */

static void
add_work_model(
    struct ModelBuild* b,
    struct ToriDraw_Model* model)
{
    assert(model);
    b->work_models[b->work_model_count++] = model;
}

static void
free_work_models(struct ModelBuild* b)
{
    while( b->work_model_count > 0 )
        ToriDraw_ModelFree(b->work_models[--b->work_model_count]);
}

static void
remove_disabled_textures(
    struct ModelBuild const* b,
    struct ToriDraw_Model* model)
{
    for( int i = 0; b->has_disabled_textures && model->face_textures && i < model->face_count; i++ )
        if( is_texture_id((int)model->face_textures[i]) &&
            has_bit(b->disabled_textures, (int)model->face_textures[i]) )
            model->face_textures[i] = (faceint_t)-1;
}

static void
merge_models(
    struct ModelBuild* b,
    bool even_one)
{
    struct ToriDraw_Model* one;

    if( b->work_model_count == 1 && !even_one )
        return;
    one = ToriDraw_ModelMerge(b->work_models, b->work_model_count);
    free_work_models(b);
    add_work_model(b, one);
}

/* In its present pose. Disabled textures are removed first, because the light of a face depends on
 * whether it has a texture. */
static void
light_model(
    struct ModelBuild* b,
    struct ToriDraw_Model* model,
    int const* step)
{
    struct ToriDraw_ModelHandle const handle = ToriDraw_ModelHandleOwned(model);
    struct ToriDraw_LightProfile const* const actor = ToriDraw_LightActorProfile();

    remove_disabled_textures(b, model);
    if( !ToriDraw_ModelIsLightable(model) )
        return;
    if( step[0] == STEP_LIGHT_HEAD )
        ToriDraw_LightModelParams(
            handle, step[1], actor->attenuation, actor->src_x, actor->src_y, actor->src_z);
    else
        (step[1] ? ToriDraw_LightModelActor : ToriDraw_LightModelScene)(handle, step[2], step[3]);
    ToriDraw_ModelFreeNormals(model);
}

/* An icon that is there already is laid over the new one: a note shows its item over the paper. */
static void
draw_icon(
    struct ModelBuild* b,
    struct ToriDraw_Model* model,
    int const* step)
{
    enum SceneIconBorder const border = (enum SceneIconBorder)step[7];
    struct ToriDraw_Sprite* sprite;
    struct ToriDraw_Sprite* const over = b->icon;

    ToriDraw_ModelSetBoundsCylinder(model);
    sprite = ToriDraw_SpriteNewFromObjIconRaster(
        b->draw_scene,
        ToriDraw_ModelHandleOwned(model),
        step[1],
        step[2],
        step[3],
        step[4],
        step[5],
        step[6],
        ICON_WIDTH,
        ICON_HEIGHT,
        border == SCENE_ICON_SHADOW);
    assert(sprite);
    if( border == SCENE_ICON_WHITE )
        ToriDraw_SpritePostprocessObjIconOutlineColor(
            sprite->pixels_argb, ICON_WIDTH, ICON_HEIGHT, 0xFFFFFFFFu);
    if( border == SCENE_ICON_BLACK )
    {
        int width;
        int height;
        uint32_t* const pixels = ToriDraw_SpriteNewGraphicOutline(
            sprite->pixels_argb, ICON_WIDTH, ICON_HEIGHT, 1, &width, &height);

        assert(pixels);
        ToriDraw_SpriteFree(sprite);
        sprite = ToriDraw_SpriteNewFromArgbOwned(pixels, width, height);
        assert(sprite);
    }
    for( int i = 0; over && i < ICON_WIDTH * ICON_HEIGHT; i++ )
        if( over->pixels_argb[i] & 0xFFFFFFu )
            sprite->pixels_argb[i] = over->pixels_argb[i];
    ToriDraw_SpriteFree(over);
    b->icon = sprite;
    free_work_models(b);
}

/* Animation frames start from these vertices. */
static void
capture_rest_pose(struct ToriDraw_Model* model)
{
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelApplyPostTransforms(model);
}

/* Returns how many vertices the step has worked on. */
static int
run_step(
    struct ModelBuild* b,
    int const* step)
{
    struct ToriDraw_Model* const model =
        b->work_model_count > 0 ? b->work_models[b->work_model_count - 1] : NULL;
    int const vertices = model ? model->vertex_count : 0;

    switch( (enum ModelBuildStep)step[0] )
    {
    case STEP_ADD_MODEL:
        add_work_model(b, b->input_models[b->next_input_model]);
        b->input_models[b->next_input_model++] = NULL;
        break;
    case STEP_MERGE:
        merge_models(b, step[1]);
        break;
    case STEP_REPLACE_COLOUR:
        ToriDraw_ModelRecolor(model, step[1], step[2]);
        break;
    case STEP_REPLACE_TEXTURE:
        ToriDraw_ModelRetexture(model, step[1], step[2]);
        break;
    case STEP_SET_COLOUR:
        ToriDraw_ModelSetAllFaceColors(model, (hsl16_t)step[1]);
        break;
    case STEP_MIRROR:
        ToriDraw_ModelMirror(model);
        break;
    case STEP_ROTATE:
        ToriDraw_ModelOrient(model, step[1]);
        break;
    case STEP_SCALE:
        ToriDraw_ModelScale(model, step[1], step[2], step[3]);
        break;
    case STEP_MOVE:
        ToriDraw_ModelTranslate(model, step[1], step[2], step[3]);
        break;
    case STEP_ROTATE_AFTER_POSE:
        ToriDraw_ModelSetPostOrient(model, step[1]);
        break;
    case STEP_SCALE_AFTER_POSE:
        ToriDraw_ModelSetPostResize(model, step[1], step[2], step[3]);
        break;
    case STEP_SET_REST_POSE:
        capture_rest_pose(model);
        break;
    case STEP_LIGHT:
    case STEP_LIGHT_HEAD:
        light_model(b, model, step);
        break;
    case STEP_FLAGS:
        model->flags |= (uint8_t)step[1];
        break;
    case STEP_ICON:
        draw_icon(b, model, step);
        break;
    case STEPS:
        assert(0 && "not a step");
    }
    return vertices;
}

bool
ModelBuild_RunSteps(struct ModelBuild* b)
{
    assert(b);
    for( ; b->next_step < b->steps_size; b->next_step = find_next_step(b, b->next_step) )
    {
        if( b->vertices_this_turn > VERTICES_PER_TURN )
        {
            b->vertices_this_turn = 0;
            return true;
        }
        b->vertices_this_turn += run_step(b, b->steps + b->next_step);
    }
    return false;
}

struct ToriDraw_Model*
ModelBuild_TakeModel(struct ModelBuild* b)
{
    struct ToriDraw_Model* model;

    assert(b);
    assert(b->next_step == b->steps_size);
    assert(!b->is_taken);
    assert(!b->icon);
    assert(b->work_model_count <= 1);
    b->is_taken = true;
    model =
        b->work_model_count ? b->work_models[--b->work_model_count] : ToriDraw_ModelNew(0, 0, 0);
    ToriDraw_ModelSetBoundsCylinder(model);
    return model;
}

struct ToriDraw_Sprite*
ModelBuild_TakeIcon(struct ModelBuild* b)
{
    struct ToriDraw_Sprite* icon;

    assert(b);
    assert(b->next_step == b->steps_size);
    assert(b->icon);
    icon = b->icon;
    b->icon = NULL;
    return icon;
}

void
ModelBuild_Free(struct ModelBuild* b)
{
    if( !b )
        return;
    free_work_models(b);
    for( int i = 0; i < b->input_model_count; i++ )
        ToriDraw_ModelFree(b->input_models[i]);
    ToriMem_Free(ToriMem_Scene(), b->work_models);
    ToriMem_Free(ToriMem_Scene(), b->input_models);
    ToriMem_Free(ToriMem_Scene(), b->input_model_ids);
    ToriDraw_SpriteFree(b->icon);
    ToriMem_Free(ToriMem_Scene(), b);
}
