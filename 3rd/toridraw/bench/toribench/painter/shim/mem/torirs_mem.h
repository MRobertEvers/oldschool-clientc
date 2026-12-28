#ifndef TORIBENCH_SHIM_TORIRS_MEM_H
#define TORIBENCH_SHIM_TORIRS_MEM_H

/* What the benchmark's copy of the world painter needs of src/mem/torirs_mem.h:
 * the same calls over the C heap, with the groups ignored. */

#include <assert.h>
#include <stdlib.h>

struct ToriMem_Group;

static inline struct ToriMem_Group*
ToriMem_Scene(void)
{
    return NULL;
}

static inline struct ToriMem_Group*
ToriMem_Render(void)
{
    return NULL;
}

static inline void*
ToriMem_Alloc(struct ToriMem_Group* group, size_t bytes)
{
    void* p = malloc(bytes ? bytes : 1);
    (void)group;
    assert(p);
    return p;
}

static inline void*
ToriMem_Calloc(struct ToriMem_Group* group, size_t count, size_t size)
{
    void* p = calloc(count ? count : 1, size ? size : 1);
    (void)group;
    assert(p);
    return p;
}

static inline void*
ToriMem_Realloc(struct ToriMem_Group* group, void* old, size_t bytes)
{
    void* p = realloc(old, bytes ? bytes : 1);
    (void)group;
    assert(p);
    return p;
}

static inline void
ToriMem_Free(struct ToriMem_Group* group, void* p)
{
    (void)group;
    free(p);
}

#endif
