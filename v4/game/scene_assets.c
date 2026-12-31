/* An asset of the cache as Scene has it, made of what v3's loaders have left in the store of
 * records, or for a sequence in v3's scene. */
#include "engine/cache_provider.h"
#include "engine/toridraw_font_from_torirs.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/torirs_types.h"
#include "game/scene_loads.h"
#include "scene/scene.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

/* As v3's interface has it (UITreeSceneBridge_EnsureModel). */
static bool
create_model(
    struct CacheProvider* p,
    int cache_id,
    union SceneData* out)
{
    struct ToriRS_Model const* const from = CacheProvider_ModelGet(p, cache_id);
    struct ToriDraw_Model* const model = from ? ToriDraw_ModelFromToriRSQuiet(from) : NULL;

    if( !model )
        return false;
    ToriDraw_ModelDropNonSdTextures(p, model);
    out->model.kind = TORIDRAWMK_MODEL;
    out->model.u.model.model = model;
    ToriDraw_LightModelScene(out->model, 0, 0);
    ToriDraw_ModelCaptureOriginalVertices(model); /* to be posed from */
    return true;
}

static bool
create_sprite(
    struct CacheProvider* p,
    int cache_id,
    union SceneData* out)
{
    struct ToriRS_Sprite* const from = CacheProvider_SpriteGet(p, cache_id);

    if( !from )
        return false;
    out->sprite.frames = ToriDraw_SpritesFromToriRS(from, &out->sprite.count);
    /* That took its pixels: a later Load has to find none, not an empty one. */
    CacheProvider_SpriteRemove(p, cache_id);
    return out->sprite.frames != NULL;
}

static bool
create_font(
    struct CacheProvider* p,
    int cache_id,
    union SceneData* out)
{
    struct ToriRS_Font const* const from = CacheProvider_FontGet(p, cache_id);

    if( from )
        out->font = ToriDraw_FontFromToriRS(from);
    return from != NULL;
}

/* The pixels stay the provider's, which keeps them for good. */
static bool
create_texture(
    struct CacheProvider* p,
    int cache_id,
    union SceneData* out)
{
    struct ToriRS_Texture const* const from = CacheProvider_TextureGet(p, cache_id);
    struct ToriDraw_Texture* texture;

    if( !from || !from->texels || cache_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return false;
    texture = TORIDRAW_CALLOC(1, sizeof(*texture));
    assert(texture);
    *texture = (struct ToriDraw_Texture){
        .texels = from->texels,
        .borrowed_texels = true,
        .width = from->width,
        .height = from->height,
        .opaque = from->opaque,
        .animation_direction = from->animation_direction,
        .animation_speed = from->animation_speed,
    };
    out->texture.pixels = texture;
    out->texture.name = cache_id;
    return true;
}

/* v3's loader puts an empty one for what the cache has not. */
static bool
find_animation(
    struct ToriDraw_Scene* drawn,
    int cache_id,
    union SceneData* out)
{
    struct ToriDraw_Animation* const animation = ToriDraw_SceneAnimationGet(drawn, cache_id);

    if( !animation || animation->frame_count == 0 ||
        (animation->is_skeletal && !animation->skeletal) )
        return false;
    out->animation = animation;
    return true;
}

static bool
create_sound(
    struct CacheProvider* p,
    int cache_id,
    union SceneData* out)
{
    struct ToriRS_Sound const* const from = CacheProvider_SoundGet(p, cache_id);
    int16_t* samples;

    if( !from || from->sample_count <= 0 || (!from->pcm && !from->pcm16) )
        return false;
    samples = TORIDRAW_MALLOC((size_t)from->sample_count * sizeof(*samples));
    assert(samples);
    if( from->pcm16 )
        memcpy(samples, from->pcm16, (size_t)from->sample_count * sizeof(*samples));
    else
        for( int i = 0; i < from->sample_count; i++ )
            samples[i] = (int16_t)(((int)from->pcm[i] - 128) * 256);
    out->sound = ToriDraw_SoundNew(
        samples,
        from->sample_count,
        from->sample_rate,
        from->loop_start,
        from->loop_end,
        from->ping_pong,
        from->queue_delay);
    return true;
}

bool
SceneLoads_ConvertAsset(
    struct CacheProvider* records,
    struct ToriDraw_Scene* drawn,
    enum SceneKind kind,
    int cache_id,
    union SceneData* out)
{
    assert(records);
    assert(drawn);
    assert(kind < SCENE_SONG);
    assert(out);
    memset(out, 0, sizeof(*out));
    return kind == SCENE_MODEL       ? create_model(records, cache_id, out)
           : kind == SCENE_SPRITE    ? create_sprite(records, cache_id, out)
           : kind == SCENE_FONT      ? create_font(records, cache_id, out)
           : kind == SCENE_TEXTURE   ? create_texture(records, cache_id, out)
           : kind == SCENE_ANIMATION ? find_animation(drawn, cache_id, out)
                                     : create_sound(records, cache_id, out);
}
