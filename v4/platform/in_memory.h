#ifndef V4_PLATFORM_IN_MEMORY_H
#define V4_PLATFORM_IN_MEMORY_H

/*
 * Is a group of a dat2 cache in the system's memory? Then reading it is a copy, and it is read at
 * once; else it is worth a way to the background thread, which waits for the disk instead
 * (GameHost.read_waits).
 */
#include <stdbool.h>

struct InMemory;

/* NULL: this cache cannot be mapped, so nobody can say. */
struct InMemory*
InMemory_New(char const* cache_dir);
void
InMemory_Free(struct InMemory* m); /* NULL is fine */

/* All of the groups [first, first + count) of a table, as the disk numbers it. */
bool
InMemory_Has(
    struct InMemory const* m,
    int table,
    int first,
    int count);

#endif
