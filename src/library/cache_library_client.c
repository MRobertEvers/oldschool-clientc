/*
 * The client's library: the game's provider, for the sealed tasks that run on
 * this thread, and for what a worker's library has not got.
 */
#include "library/cache_library_internal.h"

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_io.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

/* Pumps a worker waits at most for the store to have written what was loaded for
 * it: a store that refuses writes never does, and then the
 * worker finds it missing again. */
#define STORE_WAITS_MAX 100
/* Materials are numbered from 0; none is past this. */
#define MATERIALS_MAX 8192

/* ---- what only the client knows ------------------------------------------- */

static struct CacheLibraryTexture
texture_of(
    struct CacheLibrary const* library,
    int id)
{
    struct ToriRS_Texture const* const texture = CacheProvider_TextureGet(library->provider, id);

    return (struct CacheLibraryTexture){ id, texture != NULL, texture ? texture->average_hsl : 0 };
}

/* As scenery_animation_binds asks (world_scenery.u.c). */
static struct CacheLibrarySequence
sequence_of(
    struct CacheLibrary const* library,
    int id)
{
    struct ToriDraw_Animation const* const anim =
        *library->scene ? ToriDraw_SceneAnimationGet(*library->scene, id) : NULL;

    if( !anim )
        return (struct CacheLibrarySequence){ .id = id };
    return (struct CacheLibrarySequence){
        .id = id,
        .present = anim->frame_count > 0 && ((anim->frames && anim->base) || anim->skeletal),
        .frame_count = anim->frame_count,
        .skeletal = anim->is_skeletal,
    };
}

static int
hd_materials(
    struct CacheLibrary const* library,
    int32_t* out)
{
    int count = 0;

    for( int id = 0; id < MATERIALS_MAX; id++ )
        if( !CacheProvider_TextureIsSd(library->provider, id) )
            out[count++] = id;
    return count;
}

/* What a worker is told of the records it asked for, those that ended: a square's
 * scenery that is here and has no key reads plain. */
static int
say(
    struct CacheLibraryTask const* self,
    struct CacheLibrarySaid* to)
{
    int count = 0;

    for( int i = 0; i < self->asked_count; i++ )
    {
        struct AssetKey const key = self->asked[i];
        struct CacheLibraryRecord const record = { key.kind, key.id, key.variant };

        /* Which it lists for what only the client knows. */
        if( key.kind == ASSET_KIND_TEXTURE )
            continue;
        if( self->outcomes[i] == ASSET_OUTCOME_FAILED )
            to[count++] = (struct CacheLibrarySaid){ record, CACHE_LIBRARY_NOWHERE };
        else if( self->keyless && self->keyless[i] )
            to[count++] = (struct CacheLibrarySaid){ record, CACHE_LIBRARY_NO_KEY };
    }
    return count;
}

/* The answer about `textures` and `sequences`, beside the records; for a window,
 * about the materials too. */
static struct TaskParcel*
answer(
    struct CacheLibraryTask const* self,
    int const* textures,
    int texture_count,
    int const* sequences,
    int sequence_count)
{
    struct CacheLibrary const* const library = self->library;
    /* A worker's library asks for a window's facts by record. */
    int const window =
        CacheLibraryTask_Need(self)->what == CACHE_LIBRARY_WINDOW || self->msg.loop != 0;
    size_t const said_max = self->msg.loop != 0 ? (size_t)self->asked_count : 0u;
    int32_t* const hd =
        window ? ToriMem_Alloc(ToriMem_Assets(), MATERIALS_MAX * sizeof(*hd)) : NULL;
    struct CacheLibraryHave head = { .texture_count = texture_count,
                                     .sequence_count = sequence_count,
                                     .loc_count = self->out.loc_count,
                                     .model_count = self->out.model_count,
                                     .failed = self->out.failed_count };
    struct CacheLibrarySaid* const said =
        ToriMem_Alloc(ToriMem_Assets(), (said_max + 1u) * sizeof(*said));
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* have;

    assert(hd || !window);
    assert(said);
    if( said_max > 0u )
        head.said_count = say(self, said);
    head.said = TaskLayout_Add(&layout, (size_t)head.said_count * sizeof(*said));
    if( window )
        head.hd_count = hd_materials(library, hd);
    head.textures =
        TaskLayout_Add(&layout, (size_t)texture_count * sizeof(struct CacheLibraryTexture));
    head.sequences =
        TaskLayout_Add(&layout, (size_t)sequence_count * sizeof(struct CacheLibrarySequence));
    head.hd = TaskLayout_Add(&layout, (size_t)head.hd_count * sizeof(*hd));
    head.locs = TaskLayout_Add(&layout, (size_t)head.loc_count * sizeof(int32_t));
    have = TaskParcel_New(&layout);
    TaskParcel_Write(have, at, &head, sizeof(head));
    TaskParcel_Write(have, head.said, said, (size_t)head.said_count * sizeof(*said));
    ToriMem_Free(ToriMem_Assets(), said);
    for( int i = 0; i < texture_count; i++ )
        TASK_PARCEL_AT(have, head.textures, struct CacheLibraryTexture)
    [i] = texture_of(library, textures[i]);
    for( int i = 0; i < sequence_count; i++ )
        TASK_PARCEL_AT(have, head.sequences, struct CacheLibrarySequence)
    [i] = sequence_of(library, sequences[i]);
    if( window )
        TaskParcel_Write(have, head.hd, hd, (size_t)head.hd_count * sizeof(*hd));
    for( int i = 0; i < head.loc_count; i++ )
        TASK_PARCEL_AT(have, head.locs, int32_t)[i] = self->out.locs[i];
    ToriMem_Free(ToriMem_Assets(), hd);
    return have;
}

/* The answer to a list of records: the textures and sequences among them. */
static struct TaskParcel*
answer_records(struct CacheLibraryTask const* self)
{
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    struct CacheLibraryRecord const* const records =
        TASK_PARCEL_READ_AT(self->msg.parcel, need->records, struct CacheLibraryRecord);
    size_t const n = (size_t)need->record_count + 1u;
    int* const textures = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(int));
    int* const sequences = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(int));
    int texture_count = 0;
    int sequence_count = 0;
    struct TaskParcel* have;

    assert(textures);
    assert(sequences);
    for( int i = 0; i < need->record_count; i++ )
    {
        if( records[i].kind == ASSET_KIND_TEXTURE )
            textures[texture_count++] = records[i].id;
        else if( records[i].kind == ASSET_KIND_SEQUENCE )
            sequences[sequence_count++] = records[i].id;
    }
    have = answer(self, textures, texture_count, sequences, sequence_count);
    ToriMem_Free(ToriMem_Assets(), textures);
    ToriMem_Free(ToriMem_Assets(), sequences);
    return have;
}

/* ---- the records ---------------------------------------------------------- */

/* A model that a worker's store has not got: only the worker decodes it. */
static void
touch_model(
    struct CacheLibraryTask* self,
    int id)
{
    struct CacheProvider* const provider = self->library->provider;

    (void)Task_SpawnOn(
        &self->task,
        provider->asset_queue,
        CreateTask_Dat2GroupTouch(provider, RSCACHE_DAT2_TABLE_MODELS, id),
        &self->gather_join);
}

/* Is it loaded as it is? A sequence is never loaded for a build. */
static int
loads(
    struct CacheLibraryTask const* self,
    struct CacheLibraryRecord const* record)
{
    if( record->kind == ASSET_KIND_SEQUENCE )
        return 0;
    if( record->kind == ASSET_KIND_TEXTURE )
        return CacheProvider_TextureIsSd(self->library->provider, record->id);
    return record->kind != ASSET_KIND_MODEL || self->msg.loop == 0;
}

/* The records listed: loaded, and so stored. */
static void
load_all(struct CacheLibraryTask* self)
{
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    struct CacheLibraryRecord const* const records =
        TASK_PARCEL_READ_AT(self->msg.parcel, need->records, struct CacheLibraryRecord);
    struct CacheLibraryRecord* const loaded =
        ToriMem_Alloc(ToriMem_Assets(), ((size_t)need->record_count + 1u) * sizeof(*loaded));
    int count = 0;

    assert(loaded);
    for( int i = 0; i < need->record_count; i++ )
    {
        if( loads(self, &records[i]) )
            loaded[count++] = records[i];
        else if( records[i].kind == ASSET_KIND_MODEL )
            touch_model(self, records[i].id);
    }
    CacheLibraryTask_Ask(self, self->library->provider->assets, loaded, count);
    ToriMem_Free(ToriMem_Assets(), loaded);
}

/* A square's locs are missing for a worker, too, when its key is not stored.
 * 1: `key_at` is the next square whose key is to be asked for; 0: there is none
 * (more), or this cache's maps are not encrypted. */
static int
find_next_encrypted_square(struct CacheLibraryTask* self)
{
    if( !RSCache_MapLocsEncrypted(CacheProvider_Profile(self->library->provider)) )
        return 0;
    if( !self->keyless )
    {
        self->keyless = ToriMem_Calloc(ToriMem_Assets(), 1, (size_t)self->asked_count + 1u);
        assert(self->keyless);
    }
    while( self->key_at < self->asked_count &&
           self->asked[self->key_at].kind != ASSET_KIND_MAP_SCENERY )
        self->key_at++;
    return self->key_at < self->asked_count;
}

/* ---- the task ------------------------------------------------------------- */

static enum ToriRS_TaskStep
client_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;
    struct CacheProvider* const provider = self->library->provider;

    PT_BEGIN(&self->pt);
    if( CacheLibraryTask_Need(self)->what == CACHE_LIBRARY_WINDOW )
    {
        assert(self->msg.loop == 0);
        CacheLibraryTask_Gather(self, provider, self->library->queue, 0);
        TASK_AWAIT_TASKS(self, self->gather_join);
        CacheLibrary_Answer(
            self,
            provider,
            answer(
                self,
                self->out.textures,
                self->out.texture_count,
                self->out.seqs,
                self->out.seq_count));
        PT_EXIT(&self->pt);
    }
    load_all(self);
    TASK_AWAIT_ASSETS(self, self->pending);
    TASK_AWAIT_TASKS(self, self->gather_join);
    if( self->msg.loop != 0 )
    {
        /* After the loads, which may bring a key or refuse one; before the mark,
         * which is to cover them. */
        while( find_next_encrypted_square(self) )
        {
            ToriRS_IO_QueueMapKeyPersist(
                pass->door,
                &self->key_ask,
                self->asked[self->key_at].id >> 16,
                self->asked[self->key_at].id & 0xFFFF);
            TASK_AWAIT_READ(self, &self->key_ask);
            self->keyless[self->key_at++] = self->key_ask.item.error_code != 0;
            ToriRS_IO_ClearItem(&self->key_ask.item);
        }
        self->store_serial = ToriPlatform_StoreWriteMark();
        if( !ToriPlatform_StoreWritesLanded(self->store_serial) )
            ToriPlatform_StoreFlushWrites();
        if( !ToriPlatform_StoreWritesLanded(self->store_serial) )
        {
            ToriRS_Trigger_Init(&self->stored, "the store has written it");
            ToriRS_Trigger_Prime(&self->stored, &self->library->client);
            TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->stored);
        }
    }
    CacheLibrary_Answer(self, provider, answer_records(self));
    PT_END(&self->pt);
}

static void
client_free(struct ToriRS_Task* task)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;

    ToriRS_Trigger_Retire(&self->stored);
    ToriRS_IO_Drop(&self->key_ask, task->completed);
    ToriMem_Free(ToriMem_Assets(), self->keyless);
    CacheLibraryTask_End(self, self->library->provider->assets);
}

static struct ToriRS_TaskVTable k_client_vtable = { .step = client_step, .free = client_free };

void
CacheLibrary_LookAtStore(struct CacheLibrary* library)
{
    assert(library);
    for( struct CacheLibraryTask* task = library->tasks; task; task = task->next )
        if( ToriRS_Trigger_Primed(&task->stored) &&
            (ToriPlatform_StoreWritesLanded(task->store_serial) || ++task->store_looks >= STORE_WAITS_MAX) )
            ToriRS_Trigger_Fire(&task->stored);
}

static void
client_meet(
    struct CacheLibrary* library,
    struct TaskMsg msg,
    int* join)
{
    (void)CacheLibraryTask_Add(library, library->queue, &k_client_vtable, msg, join);
}

struct CacheLibrary*
CacheLibrary_NewClient(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* const* scene,
    struct ToriRS_TaskQueue* queue)
{
    struct CacheLibrary* library;

    assert(provider);
    assert(scene);
    assert(queue);
    library = CacheLibrary_New();
    library->provider = provider;
    library->scene = scene;
    library->queue = queue;
    library->meet = client_meet;
    library->tasks_vtable = &k_client_vtable;
    return library;
}
