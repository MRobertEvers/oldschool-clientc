/*
 * A worker's library: a provider, an asset table and the client's own loaders,
 * on a queue of its own, over the persisted store (platform_worker_io.h, THE
 * LOAD EXECUTOR). It never fetches.
 */
#include "library/cache_library_internal.h"

#include "coop/bridge/coop_bridge.h"
#include "coop/coop_clock.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_io.h"

#include <assert.h>
#include <string.h>

/* Kept between windows, in entries; what a task holds is not trimmed. */
#define KEEP_MODELS 512
#define KEEP_SQUARES 8
#define KEEP_LOCS 1024
/* How often the client is asked for as much as the time before: its store
 * will not have it. */
#define STALE_ROUNDS_MAX 3

/* The cache, open. */
struct CacheLibraryRecords
{
    struct CacheLibraryCache cache;
    struct RSCache profile;
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_IOBatch* io;
    struct Assets* assets;
    struct Dat2BuildCache* buildcache;
    struct CacheProvider* provider;
    /* The loaders' own sealed decodes, on this thread. */
    struct CoopBridge* coop;
    struct ToriPlatform_WorkerIOExec* exec;
    /* Tasks that are being given records of it, or hold some. */
    int users;
    /* The cache is another now: closed with its last user. */
    int old;
    struct CacheLibraryRecords* next;
};

/* ---- the cache, opened and closed ----------------------------------------- */

static struct CacheLibraryRecords*
records_open(struct CacheLibraryCache const* cache)
{
    struct CacheLibraryRecords* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    struct CacheProviderBudgets budgets = CacheProvider_BudgetsDefault();

    assert(self);
    budgets.model_keep = KEEP_MODELS;
    budgets.sprite_keep = 0;
    budgets.map_square_keep = KEEP_SQUARES;
    budgets.location_keep = KEEP_LOCS;
    self->cache = *cache;
    self->profile = CoopProfile_Bind(&cache->profile);
    self->queue = ToriRS_TaskQueue_New();
    self->io = ToriRS_IOBatch_New();
    self->assets = Assets_New(ToriRS_TaskQueue_Triggers(self->queue));
    self->buildcache = dat2_buildcache_new();
    self->provider = dat2_buildcache_as_provider(self->buildcache);
    self->coop = CoopBridge_New(self->queue, self->queue, NULL);
    CacheProvider_SetAssetQueue(self->provider, self->queue);
    CacheProvider_SetCoop(self->provider, self->coop);
    CacheProvider_SetProfile(self->provider, &self->profile);
    CacheProvider_SetBudgets(self->provider, &budgets);
    Dat2BuildCache_AttachAssets(self->buildcache, self->assets);
    AssetCache_RegisterLoaders(self->assets, self->provider);
    self->exec = ToriPlatform_WorkerIOExec_New(self->cache.dir, &self->profile);
    return self;
}

static void
records_close(struct CacheLibraryRecords* self)
{
    /* The table first (no end of a freed task is counted), then the queue and
     * what is left on it, the table, the provider. */
    Assets_Close(self->assets);
    ToriRS_TaskQueue_Free(self->queue);
    CoopBridge_Free(self->coop);
    ToriRS_IOBatch_Free(self->io);
    Assets_Free(self->assets);
    dat2_buildcache_free(self->buildcache);
    ToriPlatform_WorkerIOExec_Free(self->exec);
    ToriMem_Free(ToriMem_Assets(), self);
}

static int
records_quiet(struct CacheLibraryRecords const* self)
{
    return self->users == 0 && !self->queue->head &&
           ToriPlatform_WorkerIOExec_InFlight(self->exec) == 0;
}

/* Close the old ones that nobody uses. */
static void
close_old(struct CacheLibrary* library)
{
    struct CacheLibraryRecords** at = &library->open;

    while( *at )
    {
        struct CacheLibraryRecords* const records = *at;

        if( !records->old || !records_quiet(records) )
        {
            at = &records->next;
            continue;
        }
        *at = records->next;
        records_close(records);
    }
}

/* The records of `cache`, opened now if they are not. */
static struct CacheLibraryRecords*
records_of(
    struct CacheLibrary* library,
    struct CacheLibraryCache const* cache)
{
    struct CacheLibraryRecords* records;

    for( records = library->open; records; records = records->next )
    {
        if( records->old )
            continue;
        if( memcmp(&records->cache.profile, &cache->profile, sizeof(cache->profile)) == 0 &&
            strcmp(records->cache.dir, cache->dir) == 0 )
            return records;
        records->old = 1;
    }
    records = records_open(cache);
    records->next = library->open;
    library->open = records;
    close_old(library);
    return records;
}

void
CacheLibraryWorker_LetGo(struct CacheLibraryRecords* records)
{
    assert(records);
    assert(records->users > 0);
    CacheProvider_TrimRelease(records->provider);
    records->users--;
}

void
CacheLibraryWorker_Close(struct CacheLibrary* library)
{
    while( library->open )
    {
        struct CacheLibraryRecords* const records = library->open;

        library->open = records->next;
        records_close(records);
    }
}

void
CacheLibrary_Forget(struct CacheLibrary* library)
{
    assert(library);
    if( library->provider )
        return;
    for( struct CacheLibraryRecords* records = library->open; records; records = records->next )
        records->old = 1;
    close_old(library);
}

void
CacheLibrary_StoreCounts(
    struct CacheLibrary const* library,
    int* reads,
    int* not_resident)
{
    assert(library);
    assert(reads);
    assert(not_resident);
    *reads = 0;
    *not_resident = 0;
    for( struct CacheLibraryRecords const* records = library->open; records; records = records->next )
    {
        struct ToriPlatform_WorkerIOExecStats const stats = ToriPlatform_WorkerIOExec_Stats(records->exec);

        *reads += (int)stats.reads;
        *not_resident += (int)stats.not_resident;
    }
}

/* ---- its loads ------------------------------------------------------------ */

static uint64_t
now_us(void* ud)
{
    (void)ud;
    return CoopClock_NowUs();
}

static int
can_run(struct CacheLibraryRecords const* self)
{
    for( struct ToriRS_Task const* task = self->queue->head; task; task = task->next )
        if( !task->parked && !task->io.pending )
            return 1;
    return 0;
}

/* Every task that can run, once; what one adds behind itself too: its read
 * goes out with the rest. 1: one ran. */
static int
pass(
    struct CacheLibraryRecords* self,
    uint64_t deadline_us)
{
    struct ToriRS_Task* next;
    int ran = 0;

    for( struct ToriRS_Task* task = self->queue->head; task; task = next )
    {
        next = task->next;
        if( task->parked || task->io.pending )
            continue;
        /* The first pass gives each its unit; after that the clock decides. */
        if( ran && deadline_us && CoopClock_NowUs() >= deadline_us )
            break;
        ran = 1;
        self->io->slice.grace = 1;
        if( ToriRS_TaskQueue_RunTask(self->queue, self->io, task) != TORIRS_ASYNCIO_STAT_DONE )
            next = task->next;
        self->io->slice.grace = 0;
    }
    ToriPlatform_WorkerIOExec_Process(self->exec, self->io);
    ToriRS_IOBatch_Reset(self->io);
    return ran;
}

static void
records_step(
    struct CacheLibraryRecords* self,
    uint64_t deadline_us)
{
    struct ToriRS_Slice* const slice = &self->io->slice;

    slice->now_us = now_us;
    slice->now_ud = NULL;
    slice->deadline_us = deadline_us;
    slice->spent = 0;
    slice->sliced = deadline_us != 0;
    while( pass(self, deadline_us) && self->queue->head &&
           !(deadline_us && CoopClock_NowUs() >= deadline_us) )
        continue;
    slice->deadline_us = 0;
    slice->spent = 0;
    slice->sliced = 0;
    /* The archives a burst's reads shared are not kept past it. */
    if( !self->queue->head && ToriPlatform_WorkerIOExec_InFlight(self->exec) == 0 )
        ToriPlatform_WorkerIOExec_Forget(self->exec);
}

int
CacheLibrary_Step(
    struct CacheLibrary* library,
    uint64_t deadline_us)
{
    int more = 0;

    assert(library);
    assert(!library->provider);
    for( struct CacheLibraryRecords* records = library->open; records; records = records->next )
    {
        if( records->queue->head )
            records_step(records, deadline_us);
        more |= can_run(records);
    }
    close_old(library);
    return more;
}

/* ---- what the client is asked --------------------------------------------- */

static int
put_records(
    struct CacheLibraryRecord* to,
    int kind,
    int const* ids,
    int count)
{
    for( int i = 0; i < count; i++ )
        to[i] = (struct CacheLibraryRecord){ kind, ids[i], 0 };
    return count;
}

/* Has the client said that it cannot have it either? */
static int
is_nowhere(
    struct CacheLibraryTask const* self,
    struct AssetKey key)
{
    for( int i = 0; i < self->nowhere_count; i++ )
        if( self->nowhere[i].kind == (int)key.kind && self->nowhere[i].id == key.id &&
            self->nowhere[i].variant == key.variant )
            return 1;
    return 0;
}

static int
put_lacking_keys(
    struct CacheLibraryTask const* self,
    struct AssetKey const* keys,
    int count,
    struct CacheLibraryRecord* to)
{
    int put = 0;

    for( int i = 0; i < count; i++ )
        if( !is_nowhere(self, keys[i]) )
            to[put++] = (struct CacheLibraryRecord){ keys[i].kind, keys[i].id, keys[i].variant };
    return put;
}

/* The records that are not here and may be with the client: those that ended not
 * resident, a gather's or of those asked, and a gather's that this store could not
 * read, which the client may have right (a square's key). */
static int
put_lacking(
    struct CacheLibraryTask const* self,
    struct CacheLibraryRecord* to)
{
    int count =
        put_lacking_keys(self, self->out.not_resident, self->out.not_resident_count, to);

    count += put_lacking_keys(self, self->out.failed, self->out.failed_count, to + count);
    for( int i = 0; i < self->asked_count; i++ )
        if( self->outcomes[i] == ASSET_OUTCOME_NOT_RESIDENT )
            count += put_lacking_keys(self, &self->asked[i], 1, to + count);
    return count;
}

/* The most put_lacking puts. */
static size_t
lacking_max(struct CacheLibraryTask const* self)
{
    return (size_t)(self->out.not_resident_count + self->out.failed_count + self->asked_count);
}

/* What is lacking, and the window's textures and sequences, asked of the client
 * in one message; the task parks until it has answered. */
static void
ask_client(struct CacheLibraryTask* self)
{
    size_t const n =
        lacking_max(self) + (size_t)(self->out.texture_count + self->out.seq_count);
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    struct CacheLibraryNeed ask = { .cache = need->cache, .what = CACHE_LIBRARY_RECORDS };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(ask));
    struct CoopMsg msg = self->msg;
    struct CacheLibraryRecord* records;
    int count;

    ask.records = CoopLayout_Add(&layout, n * sizeof(*records));
    msg.parcel = CoopParcel_New(&layout);
    records = COOP_PARCEL_AT(msg.parcel, ask.records, struct CacheLibraryRecord);
    count = put_lacking(self, records);
    self->stale = count > 0 && count >= self->lacking && self->rounds > 0 ? self->stale + 1 : 0;
    self->lacking = count;
    count += put_records(
        records + count, ASSET_KIND_TEXTURE, self->out.textures, self->out.texture_count);
    count += put_records(records + count, ASSET_KIND_SEQUENCE, self->out.seqs, self->out.seq_count);
    ask.record_count = count;
    CoopParcel_Write(msg.parcel, at, &ask, sizeof(ask));
    self->rounds++;
    CoopParcel_Free(self->told);
    self->told = NULL;
    ToriRS_Trigger_Prime(&self->answered, &self->library->client);
    CoopPort_Put(&self->library->needs, msg);
}

void
CacheLibraryWorker_Told(
    struct CacheLibrary* library,
    struct CoopMsg msg)
{
    struct CacheLibraryTask* self = library->tasks;

    while( self && (self->msg.owner != msg.owner || self->msg.id != msg.id ||
                    self->msg.run != msg.run || !ToriRS_Trigger_Primed(&self->answered)) )
        self = self->next;
    assert(self);
    self->told = msg.parcel;
    ToriRS_Trigger_Fire(&self->answered);
}

/* What the client said of the records it was asked for. */
static void
take_word(struct CacheLibraryTask* self)
{
    struct CacheLibraryHave const* const told =
        COOP_PARCEL_READ_ROOT(self->told, struct CacheLibraryHave);
    struct CacheLibrarySaid const* const said =
        COOP_PARCEL_READ_AT(self->told, told->said, struct CacheLibrarySaid);
    size_t const n = (size_t)(self->nowhere_count + told->said_count) + 1u;

    self->nowhere =
        ToriMem_Realloc(ToriMem_Assets(), self->nowhere, n * sizeof(*self->nowhere));
    assert(self->nowhere);
    for( int i = 0; i < told->said_count; i++ )
    {
        if( said[i].word == CACHE_LIBRARY_NO_KEY )
            ToriPlatform_WorkerIOExec_NoKey(
                self->records->exec, said[i].record.id >> 16, said[i].record.id & 0xFFFF);
        else
        {
            assert(said[i].word == CACHE_LIBRARY_NOWHERE);
            self->nowhere[self->nowhere_count++] = said[i].record;
            self->lacking--;
        }
    }
    assert(self->lacking >= 0);
}

/* How many are not here that the client has; `*kind`: the first's. */
static int
lacks(
    struct CacheLibraryTask const* self,
    int32_t* kind)
{
    struct CacheLibraryRecord* const records =
        ToriMem_Alloc(ToriMem_Assets(), (lacking_max(self) + 1u) * sizeof(*records));
    int count;

    assert(records);
    count = put_lacking(self, records);
    *kind = count > 0 ? records[0].kind : 0;
    ToriMem_Free(ToriMem_Assets(), records);
    return count;
}

/* What the client told, and the gather's own part. */
static struct CoopParcel*
answer(struct CacheLibraryTask const* self)
{
    struct CacheLibraryHave const none = { 0 };
    struct CacheLibraryHave const* const told =
        self->told ? COOP_PARCEL_READ_ROOT(self->told, struct CacheLibraryHave) : &none;
    struct CacheLibraryHave head = *told;
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* have;

    head.loc_count = self->out.loc_count;
    head.model_count = self->out.model_count;
    head.said_count = 0;
    head.said = 0;
    head.missing = lacks(self, &head.missing_kind);
    head.failed = self->nowhere_count;
    head.rounds = self->rounds;
    head.textures =
        CoopLayout_Add(&layout, (size_t)head.texture_count * sizeof(struct CacheLibraryTexture));
    head.sequences =
        CoopLayout_Add(&layout, (size_t)head.sequence_count * sizeof(struct CacheLibrarySequence));
    head.hd = CoopLayout_Add(&layout, (size_t)head.hd_count * sizeof(int32_t));
    head.locs = CoopLayout_Add(&layout, (size_t)head.loc_count * sizeof(int32_t));
    have = CoopParcel_New(&layout);
    CoopParcel_Write(have, at, &head, sizeof(head));
    if( self->told )
    {
        CoopParcel_Write(
            have,
            head.textures,
            COOP_PARCEL_READ_AT(self->told, told->textures, void),
            (size_t)head.texture_count * sizeof(struct CacheLibraryTexture));
        CoopParcel_Write(
            have,
            head.sequences,
            COOP_PARCEL_READ_AT(self->told, told->sequences, void),
            (size_t)head.sequence_count * sizeof(struct CacheLibrarySequence));
        CoopParcel_Write(
            have,
            head.hd,
            COOP_PARCEL_READ_AT(self->told, told->hd, void),
            (size_t)head.hd_count * sizeof(int32_t));
    }
    CoopParcel_Write(have, head.locs, self->out.locs, (size_t)head.loc_count * sizeof(int32_t));
    return have;
}

/* ---- the task ------------------------------------------------------------- */

static int
worker_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;
    struct CacheLibraryRecords* const records = self->records;

    (void)io;
    PT_BEGIN(&self->pt);
    for( ;; )
    {
        if( CacheLibraryTask_Need(self)->what == CACHE_LIBRARY_WINDOW )
        {
            CacheLibraryTask_Gather(self, records->provider, records->queue, 1);
            TASK_AWAIT_JOIN(&self->task, &self->pt, self->gather_join);
        }
        else
        {
            CacheLibraryTask_Ask(
                self,
                records->assets,
                COOP_PARCEL_READ_AT(
                    self->msg.parcel,
                    CacheLibraryTask_Need(self)->records,
                    struct CacheLibraryRecord),
                CacheLibraryTask_Need(self)->record_count);
            TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
        }
        /* A window's textures and sequences only the client knows. */
        if( lacks(self, &(int32_t){ 0 }) == 0 && CacheLibraryTask_Need(self)->what == CACHE_LIBRARY_RECORDS )
            break;
        ask_client(self);
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_WORKER, &self->answered);
        take_word(self);
        if( self->lacking == 0 || self->stale >= STALE_ROUNDS_MAX )
            break;
    }
    CacheLibrary_Answer(self, records->provider, answer(self));
    /* The task that was given them uses them now. */
    self->records->users++;
    PT_END(&self->pt);
}

static void
worker_free(struct ToriRS_Task* task)
{
    struct CacheLibraryTask* const self = (struct CacheLibraryTask*)task;

    self->records->users--;
    CacheLibraryTask_End(self, self->records->assets);
}

static struct ToriRS_TaskVTable k_worker_vtable = { .run = worker_run, .free = worker_free };

void
CacheLibraryWorker_Meet(
    struct CacheLibrary* library,
    struct CoopMsg msg)
{
    struct CacheLibraryRecords* const records =
        records_of(library, &COOP_PARCEL_READ_ROOT(msg.parcel, struct CacheLibraryNeed)->cache);
    struct CacheLibraryTask* const self =
        CacheLibraryTask_Add(library, records->queue, &k_worker_vtable, msg, NULL);

    self->records = records;
    records->users++;
}
