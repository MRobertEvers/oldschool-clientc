#ifndef V4_PLATFORM_WEB_CACHE_DAT1_H
#define V4_PLATFORM_WEB_CACHE_DAT1_H

/*
 * WHAT A SERVER OF 2004 SAYS OF ITS CACHE, for io_web.c: which file a read means, and the sum that
 * its bytes must have. The page brings the bytes (old_server.js) and keeps them (reads.js); a copy
 * is right for as long as its sum is the one that the server names. The desktop's is fetch_dat1.h.
 *
 * Two of its archives are asked for from here: the list of the archives' sums, and the version
 * list, which has those of all other files and says which file is which map. Reads that need them
 * wait for them.
 */
#include <stdbool.h>
#include <stdint.h>

struct CacheDat1;
struct ToriRS_IOItem;

/* The numbers of its own two requests (browser_reads.h). */
enum
{
    CACHE_DAT1_SUMS = 1,
    CACHE_DAT1_VERSION_LIST = 2
};

struct CacheDat1*
CacheDat1_New(void);
void
CacheDat1_Free(struct CacheDat1* c); /* NULL is fine */

/* An answer to one of those. `bytes` NULL: there is none. */
void
CacheDat1_TakeOwnAnswer(
    struct CacheDat1* c,
    int number,
    void const* bytes,
    int size);

enum CacheDat1Finding
{
    CACHE_DAT1_NOT_YET, /* what says it is on its way */
    CACHE_DAT1_NOWHERE, /* the server has no such file */
    CACHE_DAT1_FILE     /* `file` of `table`, with `sum`. Sum 0: nobody says it */
};
enum CacheDat1Finding
CacheDat1_Find(
    struct CacheDat1* c,
    struct ToriRS_IOItem const* item,
    int* table,
    int* file,
    uint32_t* sum);

/* `bytes` as the server sent them, for a read that was found. The read has its answer then. */
void
CacheDat1_Answer(
    struct CacheDat1* c,
    struct ToriRS_IOItem* item,
    void const* bytes,
    int size);

#endif
