#ifndef V4_PLATFORM_PAGE_CACHE_H
#define V4_PLATFORM_PAGE_CACHE_H

/*
 * Is a group of a dat2 cache in the system's memory? Then reading it is a copy, and it is read at
 * once; else it is worth a way to the background thread, which waits for the disk instead
 * (IO_WOULD_BLOCK, scheduler/io_queue.h).
 */
#include <stdbool.h>

struct PageCache;

/* Finds out whether reading a group would wait for the disk. NULL: this cache cannot be mapped. */
struct PageCache*
PageCache_New(char const* cache_dir);
void
PageCache_Free(struct PageCache* m); /* NULL is fine */

/* All of the groups [first, first + count) of a table, as the disk numbers it. */
bool
PageCache_HasGroups(
    struct PageCache const* m,
    int table,
    int first,
    int count);

#endif
