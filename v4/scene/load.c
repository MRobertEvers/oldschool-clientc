/* The two Tasks: an asset from the cache to its id, and what is not on the GPU onto it. */
#include "audio/torirs_music.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"
#include "engine/toridraw_font_from_torirs.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

/* ---- made from what v3's loaders left in the provider; false: there is none ---- */

/* As v3's interface has it (UITreeSceneBridge_EnsureModel). */
static bool
make_model(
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
make_sprite(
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
make_font(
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
make_texture(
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
make_animation(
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
make_sound(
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

static bool
make(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id,
    union SceneData* out)
{
    memset(out, 0, sizeof(*out));
    return kind == SCENE_MODEL       ? make_model(s->provider, cache_id, out)
           : kind == SCENE_SPRITE    ? make_sprite(s->provider, cache_id, out)
           : kind == SCENE_FONT      ? make_font(s->provider, cache_id, out)
           : kind == SCENE_TEXTURE   ? make_texture(s->provider, cache_id, out)
           : kind == SCENE_ANIMATION ? make_animation(s->drawn, cache_id, out)
                                     : make_sound(s->provider, cache_id, out);
}

/* ---- a song ---- */

/* v3's loader fills v3's player, which is told first what it is to have. One for each song: so its
 * thread plays one while another is loaded, and they share nothing. */
static struct ToriRS_MusicPlayer*
song_new(
    int cache_id,
    enum ToriRS_MusicSource source)
{
    struct ToriRS_MusicPlayer* const song = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*song));

    assert(song);
    ToriRS_Music_Init(song);
    ToriRS_Music_Request(song, cache_id, source, source == TORIRS_MUSIC_SOURCE_TRACK, 0, 0);
    return song;
}

void
SceneSong_Free(struct ToriRS_MusicPlayer* song)
{
    ToriRS_Music_Free(song);
    ToriMem_Free(ToriMem_Audio(), song);
}

size_t
SceneSong_Bytes(struct ToriRS_MusicPlayer const* song)
{
    return sizeof(*song) + (size_t)song->song->midi_size + (size_t)song->bank.sample_bytes;
}

/* ---- Load ---- */

struct Task_SceneLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
    SceneId id;
    enum SceneKind kind;
    int cache_id;
    bool is_body;
    struct StoreRead read;
    union SceneData made; /* a body's, a song's */
    bool is_made;
};

static struct AssetKey
v3_key(struct Task_SceneLoad const* self)
{
    static struct AssetKey const kinds[SCENE_KINDS] = {
        [SCENE_MODEL] = { ASSET_KIND_MODEL,   0, 0                 },
        [SCENE_SPRITE] = { ASSET_KIND_SPRITE,  0, 0                 },
        [SCENE_TEXTURE] = { ASSET_KIND_TEXTURE, 0, 0                 },
        [SCENE_FONT] = { ASSET_KIND_CONFIG,  0, ASSET_CONFIG_FONT },
        [SCENE_SOUND] = { ASSET_KIND_SOUND,   0, 0                 },
    };
    struct AssetKey key = kinds[self->kind];

    key.id = self->cache_id;
    return key;
}

static bool
needs_curves(struct Task_SceneLoad const* self)
{
    struct ToriDraw_Animation const* const animation =
        ToriDraw_SceneAnimationGet(self->s->drawn, self->cache_id);

    return animation && animation->is_skeletal;
}

/* v3's loader of the curves takes what they are listed in from its App's table of loads. */
static bool
has_curves_listing(struct Task_SceneLoad const* self)
{
    return dat2_buildcache_reference_table_has(
        (struct Dat2BuildCache*)self->s->provider, RSCACHE_DAT2_TABLE_ANIMAYAS);
}

static void
keep_curves_listing(struct Task_SceneLoad* self)
{
    struct RSCache_ReferenceTable* const listing =
        has_curves_listing(self) ? NULL : StoreRead_TakeListing(&self->read);

    if( listing )
        dat2_buildcache_reference_table_add(
            (struct Dat2BuildCache*)self->s->provider, RSCACHE_DAT2_TABLE_ANIMAYAS, listing);
    StoreRead_End(&self->read);
}

static bool
add(struct Task_SceneLoad* self)
{
    union SceneData data;

    bool const has = self->is_body || self->kind == SCENE_SONG || self->kind == SCENE_JINGLE;

    if( has ? !self->is_made : !make(self->s, self->kind, self->cache_id, &data) )
        return false;
    Scene_FillAsset(self->s, self->id, has ? &self->made : &data);
    self->made.song = NULL;
    return true;
}

static enum ToriRS_MusicSource
source_of(struct Task_SceneLoad const* self)
{
    return self->kind == SCENE_JINGLE ? TORIRS_MUSIC_SOURCE_JINGLE : TORIRS_MUSIC_SOURCE_TRACK;
}

static enum ToriRS_TaskStep
load_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneLoad* const self = (struct Task_SceneLoad*)task;
    struct Scene* const s = self->s;

    PT_BEGIN(&self->pt);
    if( self->is_body )
        TASK_AWAIT_TASK(self, CreateTask_SceneMakeBody(s, self->id, &self->made, &self->is_made));
    else if( self->kind == SCENE_SONG || self->kind == SCENE_JINGLE )
    {
        self->made.song = song_new(self->cache_id, source_of(self));
        TASK_AWAIT_TASK_IF(
            self,
            CreateTask_MusicLoad(
                s->provider, self->made.song, self->cache_id, (int)source_of(self)));
        self->is_made = self->made.song->state == TORIRS_MUSIC_PLAYING;
    }
    else if( self->kind == SCENE_ANIMATION )
    {
        TASK_AWAIT_TASK_IF(self, CreateTask_SequenceLoad(s->provider, s->drawn, self->cache_id));
        if( needs_curves(self) && !has_curves_listing(self) )
        {
            TASK_AWAIT_STORE_LISTING(self, s->provider, &self->read, RSCACHE_DAT2_TABLE_ANIMAYAS);
            keep_curves_listing(self);
        }
        if( needs_curves(self) && has_curves_listing(self) )
            TASK_AWAIT_TASK_IF(
                self, CreateTask_SkeletalLoad(s->provider, s->drawn, self->cache_id));
    }
    else
        do /* again when the provider was trimmed before this one's turn */
        {
            TASK_AWAIT_TASK_IF(self, AssetCache_LoadTask(s->provider, v3_key(self), NULL));
            if( !AssetCache_Resident(s->provider, v3_key(self)) )
                break;
            TASK_YIELD_BEFORE(self, self->kind == SCENE_MODEL ? LEDGER_BODY : LEDGER_SMALL, 1);
        } while( !AssetCache_Resident(s->provider, v3_key(self)) );
    if( add(self) )
        TASK_AWAIT_TASK(self, CreateTask_SceneUpload(s, self->id));
    Scene_LoadEnded(s, self->id);
    PT_END(&self->pt);
}

static void
load_free(struct ToriRS_Task* task)
{
    struct Task_SceneLoad* const self = (struct Task_SceneLoad*)task;

    StoreRead_End(&self->read);
    if( self->kind == SCENE_SONG || self->kind == SCENE_JINGLE )
        SceneSong_Free(self->made.song); /* the cache has it not, or the end came first */
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_load = { .step = load_step, .free = load_free };

struct ToriRS_Task*
CreateTask_SceneLoad(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);
    struct Task_SceneLoad* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(slot->use == SLOT_ASSET);
    self->task.vtable = &k_load;
    strcpy(self->task.name, "SceneLoad");
    self->s = s;
    self->id = id;
    self->kind = slot->u.asset.kind;
    self->cache_id = slot->u.asset.cache_id;
    self->is_body = slot->u.asset.recipe != NULL;
    PT_INIT(&self->pt);
    return &self->task;
}

/* ---- upload ---- */

struct Task_SceneUpload
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
    SceneId id; /* 0: all, the textures in a first round */
    SceneId at;
    bool textures;
    struct ToriRS_Unit piece;
};

/* The next one is its turn. False: there is none. */
static bool
next_upload(struct Task_SceneUpload* self)
{
    struct Scene const* const s = self->s;

    if( self->id )
        return self->at++ < self->id;
    while( ++self->at < s->slot_count || self->textures )
    {
        struct SceneSlot const* slot;

        if( self->at >= s->slot_count )
        {
            self->textures = false;
            self->at = 0;
            continue;
        }
        slot = SceneSlot_Get(s, self->at);
        if( self->textures == (slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_TEXTURE) )
            return true;
    }
    return false;
}

static enum ToriRS_TaskStep
upload_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneUpload* const self = (struct Task_SceneUpload*)task;

    PT_BEGIN(&self->pt);
    while( next_upload(self) )
        for( ;; )
        {
            if( Scene_WaitsForTextures(self->s, self->at) )
                TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->s->textures_here);
            else if( !Scene_UploadNext(self->s, self->at, &self->piece) )
                break;
            else if( self->piece.kind == LEDGER_NO_KIND )
                TASK_AWAIT_FRAME(self, TORIRS_RENDER_NONE, -1, "");
            else
                TASK_YIELD_BEFORE(self, self->piece.kind, self->piece.amount);
        }
    PT_END(&self->pt);
}

static void
upload_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_upload = { .step = upload_step, .free = upload_free };

static struct ToriRS_Task*
new_upload(
    struct Scene* s,
    SceneId id)
{
    struct Task_SceneUpload* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(s);
    self->task.vtable = &k_upload;
    strcpy(self->task.name, "SceneUpload");
    self->s = s;
    self->id = id;
    self->at = id ? id - 1 : 0;
    self->textures = !id;
    PT_INIT(&self->pt);
    return &self->task;
}

struct ToriRS_Task*
CreateTask_SceneUploadAll(struct Scene* s)
{
    return new_upload(s, 0);
}

struct ToriRS_Task*
CreateTask_SceneUpload(
    struct Scene* s,
    SceneId id)
{
    assert(id > 0);
    return new_upload(s, id);
}
