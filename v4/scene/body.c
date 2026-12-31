/* Makes a body: its parts from the cache, then the steps of its recipe, one after the other. */
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/entity_model_build.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_alloc.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_model_sprite.h"
#include "toridraw_model_transform.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <string.h>

enum
{
    /* Vertices, counted for each step they go through. 1 ms and more of it on a slow phone. */
    BODY_PIECE = 6000,
    PLAYER_MODELS = 64,
    ICON_WIDTH = 36,
    ICON_HEIGHT = 32
};

struct Task_SceneBody
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
    struct SceneRecipe const* recipe;
    union SceneData* out;
    bool* made;
    bool is_icon;
    int join;  /* loads */
    int tries; /* that are left */
    int at;    /* the next step */
    int piece; /* how much of one was done */
    struct ToriDraw_Model** parts;
    int part_count;
    struct ToriDraw_Sprite* icon;
};

int const k_scene_step_numbers[STEPS] = {
    [STEP_PART] = 1,   [STEP_PLAYER] = 18,    [STEP_PLAYER_HEAD] = 18, [STEP_JOIN] = 1,
    [STEP_COLOUR] = 2, [STEP_TEXTURE] = 2,    [STEP_ONE_COLOUR] = 1,   [STEP_TURN] = 1,
    [STEP_SIZE] = 3,   [STEP_MOVE] = 3,       [STEP_POSED_TURN] = 1,   [STEP_POSED_SIZE] = 3,
    [STEP_LIGHT] = 3,  [STEP_LIGHT_HEAD] = 1, [STEP_FLAGS] = 1,        [STEP_ICON] = 7,
};

/* ---- its models ---- */

static struct AssetKey
model_key(int id)
{
    return AssetKey_Make(ASSET_KIND_MODEL, id, 0);
}

/* That a step names. Of a player: his kits' and what he wears. */
static int
models_of(
    struct CacheProvider* p,
    int const* step,
    int out[PLAYER_MODELS])
{
    if( step[0] == STEP_PART )
    {
        out[0] = step[1];
        return 1;
    }
    if( step[0] == STEP_PLAYER )
        return PlayerModel_CollectAppearanceModelIds(p, step + 1, step[18], out, PLAYER_MODELS);
    if( step[0] == STEP_PLAYER_HEAD )
        return PlayerHeadModel_CollectHeadModelIds(p, step + 1, step[18], out, PLAYER_MODELS);
    return 0;
}

/* False: one is not here. `load`: then all of those are asked for at once. */
static bool
models_here(
    struct Task_SceneBody* self,
    bool load)
{
    struct CacheProvider* const p = self->s->provider;
    int const* const words = self->recipe->words;
    bool here = true;

    for( int at = 0; at < self->recipe->count; at += 1 + k_scene_step_numbers[words[at]] )
    {
        int ids[PLAYER_MODELS];
        int const count = models_of(p, words + at, ids);

        for( int i = 0; i < count; i++ )
        {
            if( CacheProvider_ModelHas(p, ids[i]) )
                continue;
            here = false;
            if( load )
                (void)Task_Spawn(
                    &self->task, AssetCache_LoadTask(p, model_key(ids[i]), NULL), &self->join);
        }
    }
    return here;
}

/* An icon is drawn now, with them. */
static void
lock_textures(struct Task_SceneBody* self)
{
    int const* const words = self->recipe->words;

    for( int at = 0; at < self->recipe->count; at += 1 + k_scene_step_numbers[words[at]] )
    {
        struct ToriRS_Model const* const model =
            words[at] == STEP_PART ? CacheProvider_ModelGet(self->s->provider, words[at + 1])
                                   : NULL;

        for( int i = 0; model && model->face_textures && i < model->face_count; i++ )
            Scene_LockTexture(self->s, (int)model->face_textures[i]);
    }
}

/* ---- the steps ---- */

static void
part_add(
    struct Task_SceneBody* self,
    struct ToriDraw_Model* model)
{
    self->parts = ToriMem_Realloc(
        ToriMem_Scene(), self->parts, (size_t)(self->part_count + 1) * sizeof(*self->parts));
    assert(self->parts);
    assert(model);
    self->parts[self->part_count++] = model;
}

static void
parts_free(struct Task_SceneBody* self)
{
    while( self->part_count > 0 )
        ToriDraw_ModelFree(self->parts[--self->part_count]);
}

/* He who wears nothing at all is not seen. */
static void
player_add(
    struct Task_SceneBody* self,
    int const* step)
{
    struct CacheProvider* const p = self->s->provider;
    int ids[PLAYER_MODELS];

    if( models_of(p, step, ids) == 0 )
        part_add(self, ToriDraw_ModelNew(0, 0, 0));
    else if( step[0] == STEP_PLAYER )
        part_add(self, PlayerModel_BuildFromAppearance(p, step + 1, step + 13, step[18]));
    else
        part_add(self, PlayerHeadModel_BuildFromAppearance(p, step + 1, step + 13, step[18]));
}

static void
join(
    struct Task_SceneBody* self,
    bool even_one)
{
    struct ToriDraw_Model* one;

    if( self->part_count == 1 && !even_one )
        return;
    one = ToriDraw_ModelMerge(self->parts, self->part_count);
    parts_free(self);
    part_add(self, one);
}

/* As it stands now. A texture that only a client of high detail has is taken off first. */
static void
light(
    struct Task_SceneBody* self,
    struct ToriDraw_Model* model,
    int const* step)
{
    struct ToriDraw_ModelHandle const handle = ToriDraw_ModelHandleOwned(model);
    struct ToriDraw_LightProfile const* const actor = ToriDraw_LightActorProfile();

    ToriDraw_ModelDropNonSdTextures(self->s->provider, model);
    if( !ToriDraw_ModelIsLightable(model) )
        return;
    if( step[0] == STEP_LIGHT_HEAD )
        ToriDraw_LightModelParams(
            handle, step[1], actor->attenuation, actor->src_x, actor->src_y, actor->src_z);
    else
        (step[1] ? ToriDraw_LightModelActor : ToriDraw_LightModelScene)(handle, step[2], step[3]);
    ToriDraw_ModelFreeNormals(model);
}

/* The one of before is laid over the new one: what a note is of, over its paper. */
static void
icon(
    struct Task_SceneBody* self,
    struct ToriDraw_Model* model,
    int const* step)
{
    enum SceneIconBorder const border = (enum SceneIconBorder)step[7];
    struct ToriDraw_Sprite* sprite;
    struct ToriDraw_Sprite* const over = self->icon;

    ToriDraw_ModelSetBoundsCylinder(model);
    sprite = ToriDraw_SpriteNewFromObjIconRaster(
        self->s->drawn,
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
    self->icon = sprite;
    parts_free(self);
}

/* It is moved by its frames from here, and then placed. */
static void
rest(struct ToriDraw_Model* model)
{
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelApplyPostTransforms(model);
}

/* Returns its size, for the piece. */
static int
do_step(
    struct Task_SceneBody* self,
    int const* step)
{
    struct ToriDraw_Model* const model =
        self->part_count > 0 ? self->parts[self->part_count - 1] : NULL;
    int const vertices = model ? model->vertex_count : 0;

    switch( (enum SceneStep)step[0] )
    {
    case STEP_PART:
        part_add(
            self,
            ToriDraw_ModelFromToriRSQuiet(CacheProvider_ModelGet(self->s->provider, step[1])));
        break;
    case STEP_PLAYER:
    case STEP_PLAYER_HEAD:
        player_add(self, step);
        break;
    case STEP_JOIN:
        join(self, step[1]);
        break;
    case STEP_COLOUR:
        ToriDraw_ModelRecolor(model, step[1], step[2]);
        break;
    case STEP_TEXTURE:
        ToriDraw_ModelRetexture(model, step[1], step[2]);
        break;
    case STEP_ONE_COLOUR:
        ToriDraw_ModelSetAllFaceColors(model, (hsl16_t)step[1]);
        break;
    case STEP_MIRROR:
        ToriDraw_ModelMirror(model);
        break;
    case STEP_TURN:
        ToriDraw_ModelOrient(model, step[1]);
        break;
    case STEP_SIZE:
        ToriDraw_ModelScale(model, step[1], step[2], step[3]);
        break;
    case STEP_MOVE:
        ToriDraw_ModelTranslate(model, step[1], step[2], step[3]);
        break;
    case STEP_POSED_TURN:
        ToriDraw_ModelSetPostOrient(model, step[1]);
        break;
    case STEP_POSED_SIZE:
        ToriDraw_ModelSetPostResize(model, step[1], step[2], step[3]);
        break;
    case STEP_REST:
        rest(model);
        break;
    case STEP_LIGHT:
    case STEP_LIGHT_HEAD:
        light(self, model, step);
        break;
    case STEP_FLAGS:
        model->flags |= (uint8_t)step[1];
        break;
    case STEP_ICON:
        icon(self, model, step);
        break;
    case STEPS:
        assert(0 && "not a step");
    }
    return vertices;
}

static void
finish(struct Task_SceneBody* self)
{
    struct ToriDraw_Model* model;

    memset(self->out, 0, sizeof(*self->out));
    *self->made = true;
    if( self->icon )
    {
        self->out->sprite.frames = TORIDRAW_MALLOC(sizeof(*self->out->sprite.frames));
        assert(self->out->sprite.frames);
        self->out->sprite.frames[0] = self->icon;
        self->out->sprite.count = 1;
        self->icon = NULL;
        return;
    }
    assert(self->part_count <= 1);
    model = self->part_count ? self->parts[--self->part_count] : ToriDraw_ModelNew(0, 0, 0);
    ToriDraw_ModelSetBoundsCylinder(model);
    self->out->model = ToriDraw_ModelHandleOwned(model);
}

/* ---- the Task ---- */

static enum ToriRS_TaskStep
body_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneBody* const self = (struct Task_SceneBody*)task;
    int const* const words = self->recipe->words;

    PT_BEGIN(&self->pt);
    /* The provider lets models go, seldom but at any time: so one that is missing may only have
     * been let go. */
    self->tries = 3;
    do
    {
        if( self->tries-- == 0 )
            PT_EXIT(&self->pt); /* the cache has not all of it */
        (void)models_here(self, true);
        TASK_AWAIT_TASKS(self, self->join);
        if( self->is_icon )
        {
            lock_textures(self);
            while( self->s->textures_coming > 0 )
                TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->s->textures_here);
        }
        TASK_YIELD_BEFORE(self, LEDGER_BODY, 1);
    } while( !models_here(self, false) );
    for( ; self->at < self->recipe->count; self->at += 1 + k_scene_step_numbers[words[self->at]] )
    {
        /* All parts in one piece: they are here now. */
        if( self->piece > BODY_PIECE && words[self->at] != STEP_PART )
        {
            self->piece = 0;
            TASK_YIELD_BEFORE(self, LEDGER_BODY, 1);
        }
        self->piece += do_step(self, words + self->at);
    }
    finish(self);
    PT_END(&self->pt);
}

static void
body_free(struct ToriRS_Task* task)
{
    struct Task_SceneBody* const self = (struct Task_SceneBody*)task;

    /* They go on, and what they bring is there for the next one. */
    if( self->join > 0 )
        Task_DropSpawned(&self->task, &self->join);
    parts_free(self);
    ToriMem_Free(ToriMem_Scene(), self->parts);
    ToriDraw_SpriteFree(self->icon);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_body = { .step = body_step, .free = body_free };

struct ToriRS_Task*
CreateTask_SceneMakeBody(
    struct Scene* s,
    SceneId id,
    union SceneData* out,
    bool* made)
{
    struct Task_SceneBody* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(s);
    assert(SceneSlot_Get(s, id)->u.asset.recipe);
    assert(out);
    assert(made);
    self->task.vtable = &k_body;
    strcpy(self->task.name, "SceneMakeBody");
    self->s = s;
    self->recipe = SceneSlot_Get(s, id)->u.asset.recipe;
    self->out = out;
    self->made = made;
    self->is_icon = SceneSlot_Get(s, id)->u.asset.kind == SCENE_SPRITE;
    *made = false;
    PT_INIT(&self->pt);
    return &self->task;
}
