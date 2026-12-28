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

/* Passes of its queue a worker waits at most for the store to have written
 * what was loaded for it: a store that refuses writes never does, and then the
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
        .skeletal = anim->skeletal != NULL,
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

/* The answer about `textures` and `sequences`, beside the records; for a window,
 * about the materials too. */
static struct CoopParcel*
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
    int32_t* const hd =
        window ? ToriMem_Alloc(ToriMem_Assets(), MATERIALS_MAX * sizeof(*hd)) : NULL;
    struct CacheLibraryHave head = { .texture_count = texture_count,
                                     .sequence_count = sequence_count,
                                     .loc_count = self->out.loc_count,
                                     .model_count = self->out.model_count,
                                     .failed = self->out.failed_count };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* have;

    assert(hd || !window);
    if( window )
        head.hd_count = hd_materials(library, hd);
    head.textures =
        CoopLayout_Add(&layout, (size_t)texture_count * sizeof(struct CacheLibraryTexture));
    head.sequences =
        CoopLayout_Add(&layout, (size_t)sequence_count * sizeof(struct CacheLibrarySequence));
    head.hd = CoopLayout_Add(&layout, (size_t)head.hd_count * sizeof(*hd));
    head.locs = CoopLayout_Add(&layout, (size_t)head.loc_count * sizeof(int32_t));
    have = CoopParcel_New(&layout);
    CoopParcel_Write(have, at, &head, sizeof(head));
    for( int i = 0; i < texture_count; i++ )
        COOP_PARCEL_AT(have, head.textures, struct CacheLibraryTexture)
    [i] = texture_of(library, textures[i]);
    for( int i = 0; i < sequence_count; i++ )
        COOP_PARCEL_AT(have, head.sequences, struct CacheLibrarySequence)
    [i] = sequence_of(library, sequences[i]);
    if( window )
        CoopParcel_Write(have, head.hd, hd, (size_t)head.hd_count * sizeof(*hd));
    for( int i = 0; i < head.loc_count; i++ )
        COOP_PARCEL_AT(have, head.locs, int32_t)[i] = self->out.locs[i];
    ToriMem_Free(ToriMem_Assets(), hd);
    return have;
}

/* The answer to a list of records: the textures and sequences among them. */
static struct CoopParcel*
answer_records(struct CacheLibraryTask const* self)
{
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    struct CacheLibraryRecord const* const records =
        COOP_PARCEL_READ_AT(self->msg.parcel, need->records, struct CacheLibraryRecord);
    size_t const n = (size_t)need->record_count + 1u;
    int* const textures = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(int));
    int* const sequences = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(int));
    int texture_count = 0;
    int sequence_count = 0;
    struct CoopParcel* have;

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

/* One record a worker's store has not got: loaded, and so stored. A sequence
 * is never loaded for a build. */
static void
load(
    struct CacheLibraryTask* self,
    struct CacheLibraryRecord const* record)
{
    struct CacheProvider* const provider = self->library->provider;

    if( record->kind == ASSET_KIND_SEQUENCE ||
        (record->kind == ASSET_KIND_TEXTURE && !CacheProvider_TextureIsSd(provider, record->id)) )
        return;
    if( self->msg.loop != 0 && record->kind == ASSET_KIND_MODEL )
    {
        /* Only the worker decodes it. */
        (void)Task_SpawnOn(
            &self->task,
            provider->asset_queue,
            CreateTask_Dat2GroupTouch(provider, RSCACHE_DAT2_TABLE_MODELS, record->id),
            &self->gather_join);
        return;
    }
    /* A square's locs are missing, too, when its key is not stored. */
    if( self->msg.loop != 0 && record->kind == ASSET_KIND_MAP_SCENERY )
        (void)Platform_IO_MapKeyPersist(self->library->px, record->id >> 16, record->id & 0xFFFF);
    (void)Assets_Await(
        provider->assets, AssetKey_Make(record->kind, record->id, record->variant), &self->pending);
}

static void
load_all(struct CacheLibraryTask* self)
{
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    struct CacheLibraryRecord const* const records =
        COOP_PARCEL_READ_AT(self->msg.parcel, need->records, struct CacheLibraryRecord);

    for( int i = 0; i < need->record_count; i++ )
        load(self, &records[i]);
}

/* ---- the task ------------------------------------------------------------- */

static int
client_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;
    struct CacheProvider* const provider = self->library->provider;

    (void)io;
    PT_BEGIN(&self->pt);
    if( CacheLibraryTask_Need(self)->what == CACHE_LIBRARY_WINDOW )
    {
        assert(self->msg.loop == 0);
        CacheLibraryTask_Gather(self, provider, self->library->queue, 0);
        TASK_AWAIT_JOIN(&self->task, &self->pt, self->gather_join);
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
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    TASK_AWAIT_JOIN(&self->task, &self->pt, self->gather_join);
    if( self->msg.loop != 0 )
    {
        self->store_serial = ToriPlatform_StoreWriteMark();
        if( !ToriPlatform_StoreWritesLanded(self->store_serial) )
            ToriPlatform_StoreFlushWrites();
        for( ; !ToriPlatform_StoreWritesLanded(self->store_serial) && self->waits < STORE_WAITS_MAX;
             self->waits++ )
            PT_YIELD(&self->pt);
    }
    CacheLibrary_Answer(self, provider, answer_records(self));
    PT_END(&self->pt);
}

static void
client_free(struct ToriRS_Task* task)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;

    CacheLibraryTask_End(self, self->library->provider->assets);
}

static struct ToriRS_TaskVTable k_client_vtable = { .run = client_run, .free = client_free };

static void
client_meet(
    struct CacheLibrary* library,
    struct CoopMsg msg,
    int* join)
{
    (void)CacheLibraryTask_Add(library, library->queue, &k_client_vtable, msg, join);
}

struct CacheLibrary*
CacheLibrary_NewClient(
    struct CacheProvider* provider,
    Platform_IO* px,
    struct ToriDraw_Scene* const* scene,
    struct ToriRS_TaskQueue* queue)
{
    struct CacheLibrary* library;

    assert(provider);
    assert(px);
    assert(scene);
    assert(queue);
    library = CacheLibrary_New();
    library->provider = provider;
    library->px = px;
    library->scene = scene;
    library->queue = queue;
    library->meet = client_meet;
    library->tasks_vtable = &k_client_vtable;
    return library;
}
