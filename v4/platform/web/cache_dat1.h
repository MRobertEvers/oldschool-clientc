#ifndef V4_PLATFORM_WEB_CACHE_DAT1_H
#define V4_PLATFORM_WEB_CACHE_DAT1_H

/*
 * WHAT A SERVER OF 2004 SAYS OF ITS CACHE, for io_web.c: which file a read means, and the sum that
 * its bytes must have. The page brings the bytes (old_server.js) and keeps them (reads.js); a copy
 * is right for as long as its sum is the one that the server names. The desktop's is
 * download_dat1.h.
 *
 * Two of its archives are asked for from here: the list of the archives' sums, and the version
 * list, which has those of all other files and says which file is which map. Reads that need them
 * wait for them.
 *
 * A server of 225 gives out no single files. In place of the version list it has an archive
 * "models" with all models and animations in it: that stays in memory, and their reads are answered
 * from it. The maps come with the game's packets (CacheDat1_StoreServerMap).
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
CacheDat1_New(bool has_models_archive);
void
CacheDat1_Free(struct CacheDat1* c); /* NULL is fine */

/* The answer to one of its own two requests. */
void
CacheDat1_HandleListAnswer(
    struct CacheDat1* c,
    int number,
    void const* bytes,
    int size);

enum CacheDat1Finding
{
    CACHE_DAT1_NOT_YET,   /* what says it is on its way */
    CACHE_DAT1_MISSING,   /* the server has no such file */
    CACHE_DAT1_IN_MEMORY, /* of 225: CacheDat1_AnswerFromMemory */
    CACHE_DAT1_FILE       /* `file` of `table`, with `sum`. Sum 0: nobody says it */
};
enum CacheDat1Finding
CacheDat1_FindFile(
    struct CacheDat1* c,
    struct ToriRS_IOItem const* item,
    int* table,
    int* file,
    uint32_t* sum);

/* Fills in the answer to a read that was found in memory. */
void
CacheDat1_AnswerFromMemory(
    struct CacheDat1* c,
    struct ToriRS_IOItem* item);
/* IO_STORE_SERVER_MAP (scheduler/io_queue.h). `size` 0: the server has no map for this square. */
void
CacheDat1_StoreServerMap(
    struct CacheDat1* c,
    int square,
    bool locs,
    void const* bytes,
    int size);

/* `bytes`: the file as the server sent it. Fills in the answer. */
void
CacheDat1_AnswerRead(
    struct CacheDat1* c,
    struct ToriRS_IOItem* item,
    void const* bytes,
    int size);

#endif
