#include "game/scene_loads.h"

#include "audio/torirs_music.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "task/asyncio.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

/* ---- a song ---- */

/* v3's loader fills v3's player, which is told first what it is to have. One for each song: so its
 * thread plays one while another is loaded, and they share nothing. */
static struct ToriRS_MusicPlayer*
create_song(
    int cache_id,
    enum ToriRS_MusicSource source)
{
    struct ToriRS_MusicPlayer* const song = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*song));

    assert(song);
    ToriRS_Music_Init(song);
    ToriRS_Music_Request(song, cache_id, source, source == TORIRS_MUSIC_SOURCE_TRACK, 0, 0);
    return song;
}

static void
free_song(struct ToriRS_MusicPlayer* song)
{
    ToriRS_Music_Free(song); /* NULL is fine for both */
    ToriMem_Free(ToriMem_Audio(), song);
}

/* ---- a request ---- */

struct Task_SceneLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* scene;
    struct CacheProvider* records;
    struct SceneRequest request;
    struct StoreRead read;
    union SceneData created;
    bool is_created;
};

static bool
is_song(struct Task_SceneLoad const* self)
{
    return self->request.kind == SCENE_SONG || self->request.kind == SCENE_JINGLE;
}

static enum ToriRS_MusicSource
get_music_source(struct Task_SceneLoad const* self)
{
    return self->request.kind == SCENE_JINGLE ? TORIRS_MUSIC_SOURCE_JINGLE
                                              : TORIRS_MUSIC_SOURCE_TRACK;
}

static struct AssetKey
get_asset_key(struct Task_SceneLoad const* self)
{
    static struct AssetKey const kinds[SCENE_KINDS] = {
        [SCENE_MODEL] = { ASSET_KIND_MODEL,   0, 0                 },
        [SCENE_SPRITE] = { ASSET_KIND_SPRITE,  0, 0                 },
        [SCENE_TEXTURE] = { ASSET_KIND_TEXTURE, 0, 0                 },
        [SCENE_FONT] = { ASSET_KIND_CONFIG,  0, ASSET_CONFIG_FONT },
        [SCENE_SOUND] = { ASSET_KIND_SOUND,   0, 0                 },
    };
    struct AssetKey key = kinds[self->request.kind];

    key.id = self->request.cache_id;
    return key;
}

static bool
needs_skeletal_curves(struct Task_SceneLoad const* self)
{
    struct ToriDraw_Animation const* const animation =
        ToriDraw_SceneAnimationGet(Scene_GetToriDrawScene(self->scene), self->request.cache_id);

    return animation && animation->is_skeletal;
}

/* v3's loader of the curves takes what they are listed in from its App's table of loads. */
static bool
has_curves_table(struct Task_SceneLoad const* self)
{
    return dat2_buildcache_reference_table_has(
        (struct Dat2BuildCache*)self->records, RSCACHE_DAT2_TABLE_ANIMAYAS);
}

static void
store_curves_table(struct Task_SceneLoad* self)
{
    struct RSCache_ReferenceTable* const listing =
        has_curves_table(self) ? NULL : StoreRead_TakeListing(&self->read);

    if( listing )
        dat2_buildcache_reference_table_add(
            (struct Dat2BuildCache*)self->records, RSCACHE_DAT2_TABLE_ANIMAYAS, listing);
    StoreRead_End(&self->read);
}

/* True: Scene has the asset now, and it still has to be uploaded. */
static bool
fill_scene_asset(struct Task_SceneLoad* self)
{
    bool is_filled;

    if( !self->request.recipe && !is_song(self) )
        self->is_created = SceneLoads_ConvertAsset(
            self->records,
            Scene_GetToriDrawScene(self->scene),
            self->request.kind,
            self->request.cache_id,
            &self->created);
    if( !self->is_created )
        return false;
    is_filled = Scene_SetAssetData(self->scene, self->request.id, &self->created);
    self->created.song = NULL;
    return !is_filled;
}

static enum ToriRS_TaskStep
load_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneLoad* const self = (struct Task_SceneLoad*)task;
    struct CacheProvider* const records = self->records;

    PT_BEGIN(&self->pt);
    if( self->request.recipe )
        TASK_AWAIT_TASK(
            self,
            CreateTask_BuildModel(
                self->scene, records, &self->request, &self->created, &self->is_created));
    else if( is_song(self) )
    {
        self->created.song = create_song(self->request.cache_id, get_music_source(self));
        TASK_AWAIT_TASK_IF(
            self,
            CreateTask_MusicLoad(
                records, self->created.song, self->request.cache_id, (int)get_music_source(self)));
        self->is_created = self->created.song->state == TORIRS_MUSIC_PLAYING;
    }
    else if( self->request.kind == SCENE_ANIMATION )
    {
        TASK_AWAIT_TASK_IF(
            self,
            CreateTask_SequenceLoad(
                records, Scene_GetToriDrawScene(self->scene), self->request.cache_id));
        if( needs_skeletal_curves(self) && !has_curves_table(self) )
        {
            TASK_AWAIT_STORE_LISTING(self, records, &self->read, RSCACHE_DAT2_TABLE_ANIMAYAS);
            store_curves_table(self);
        }
        if( needs_skeletal_curves(self) && has_curves_table(self) )
            TASK_AWAIT_TASK_IF(
                self,
                CreateTask_SkeletalLoad(
                    records, Scene_GetToriDrawScene(self->scene), self->request.cache_id));
    }
    else
        do /* again when the store was trimmed before this one's turn */
        {
            TASK_AWAIT_TASK_IF(self, AssetCache_LoadTask(records, get_asset_key(self), NULL));
            if( !AssetCache_Resident(records, get_asset_key(self)) )
                break;
            TASK_YIELD_BEFORE(
                self, self->request.kind == SCENE_MODEL ? LEDGER_BODY : LEDGER_SMALL, 1);
        } while( !AssetCache_Resident(records, get_asset_key(self)) );
    if( fill_scene_asset(self) )
        TASK_AWAIT_TASK(self, CreateTask_SceneUpload(self->scene, self->request.id));
    Scene_EndRequest(self->scene, self->request.id);
    PT_END(&self->pt);
}

static void
load_free(struct ToriRS_Task* task)
{
    struct Task_SceneLoad* const self = (struct Task_SceneLoad*)task;

    StoreRead_End(&self->read);
    if( is_song(self) )
        free_song(self->created.song); /* one that Scene did not take */
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_Task*
create_load(
    struct Scene* scene,
    struct CacheProvider* records,
    struct SceneRequest const* request)
{
    static struct ToriRS_TaskVTable const k_load = { .step = load_step, .free = load_free };
    struct Task_SceneLoad* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_load;
    strcpy(self->task.name, "SceneLoad");
    self->scene = scene;
    self->records = records;
    self->request = *request;
    PT_INIT(&self->pt);
    return &self->task;
}

/* ---- what GameCore calls ---- */

static void
free_unused_songs(struct Scene* scene)
{
    struct ToriRS_MusicPlayer* song;

    while( (song = Scene_TakeUnusedSong(scene)) )
        free_song(song);
}

struct ToriRS_Task*
SceneLoads_CreateNextTask(
    struct Scene* scene,
    struct CacheProvider* records)
{
    struct SceneRequest request;
    struct ToriRS_Task* own;

    assert(scene);
    assert(records);
    free_unused_songs(scene);
    own = Scene_NextMaintenanceTask(scene);
    if( own )
        return own;
    return Scene_NextRequest(scene, &request) ? create_load(scene, records, &request) : NULL;
}

void
SceneLoads_FreeScene(struct Scene* scene)
{
    if( !scene )
        return;
    Scene_FreeAssets(scene);
    free_unused_songs(scene);
    Scene_Free(scene);
}
