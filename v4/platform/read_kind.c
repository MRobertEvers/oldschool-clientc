/* KIND_READ: v3's executor for a worker reads each group, as it is stored, by handles of its own;
 * and the bytes are let go. They stay in the system's memory, from where the game's thread reads
 * them. So how a group is read is written once, and nothing large is sent. */
#include "platform/read_kind.h"

#include "io/io_door.h"
#include "library/cache_library_words.h"
#include "platform/platform_worker_io.h"
#include "worker/kinds.h"

#include <rscache.h>

static void
close_cache(void* store)
{
    ToriPlatform_WorkerIOExec_Free(store);
}

/* Open for as long as the cache is on the shelf. */
static struct ToriPlatform_WorkerIOExec*
open_cache(struct TaskSealed* self)
{
    struct TaskKept* const kept = self->answers[0].kept;

    if( !kept->value )
    {
        struct CacheLibraryCache const* const cache =
            TASK_PARCEL_READ_ROOT(self->answers[0].parcel, struct CacheLibraryCache);
        struct RSCache const profile = TaskCacheProfile_Bind(&cache->profile);

        *kept = (struct TaskKept){ .value = ToriPlatform_WorkerIOExec_New(cache->dir, &profile),
                                   .free = close_cache };
    }
    return kept->value;
}

enum ToriRS_TaskStep
ReadKind_Begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, SHELF_CACHE);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
ReadKind_Step(struct TaskSealed* self)
{
    struct ReadKindIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct ReadKindIn);
    struct ReadKindState* const state = self->state;
    struct ToriRS_IOItem item = { .kind = TORIRS_IOK_CACHE };
    struct ToriRS_IOItem* asked = &item;
    struct ToriRS_IODoor door = { .active = &asked, .active_count = 1 };

    if( self->answers[0].status != TASK_OK )
        return TaskSealed_Fail(self);
    item.u.cache.table_id = in->table;
    item.u.cache.archive_id = in->first + state->done;
    item.u.cache.flags = TORIRS_IO_CACHE_DAT2;
    ToriPlatform_WorkerIOExec_Process(open_cache(self), &door);
    /* It may not be there: whoever reads it next is told so. */
    if( item.data )
        RSCache_Dat2DiskArchiveFree(item.data);
    return ++state->done < in->count ? TORIRS_STEP_MORE : TORIRS_STEP_DONE;
}
