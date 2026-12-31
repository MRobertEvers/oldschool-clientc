/* platform/page_cache.h on Windows: nobody can say. mincore has no counterpart (QueryWorkingSetEx
 * speaks of this process's pages, not of the system's copy of a file), and to map a cache of 300 MB
 * takes a sixth of what a 32-bit process can address. So every group is read at once, as v3 does it
 * (V4-WINDOWS-001). */
#include "platform/page_cache.h"

#include <assert.h>
#include <stddef.h>

struct PageCache*
PageCache_New(char const* cache_dir)
{
    assert(cache_dir);
    return NULL;
}

void
PageCache_Free(struct PageCache* m)
{
    assert(!m); /* there is never one */
}

bool
PageCache_HasGroups(
    struct PageCache const* m,
    int table,
    int first,
    int count)
{
    assert(m);
    return true;
}
