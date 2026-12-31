#ifndef V4_PLATFORM_FILE_STORE_DAT1_H
#define V4_PLATFORM_FILE_STORE_DAT1_H

/*
 * WHAT A SERVER OF 2004 HAS HANDED OUT, kept on this machine, so that the next start need not
 * fetch it again. It is a dat1 cache like any other, but not all of it is there; and v3's client
 * keeps its own in the same place.
 *
 * Nothing says here that what is kept is still right: the server may have packed its content anew.
 * Whoever reads knows the sum that the server names for it, and compares (download_dat1.c), as the
 * client of 2004 does. So what has changed is fetched, and nothing else.
 */
#include <stdint.h>

struct FileStoreDat1;
struct ToriMem_Group;

/* `dir` is made if needed. NULL: it cannot be written, and nothing is stored. */
struct FileStoreDat1*
FileStoreDat1_Open(char const* dir);
void
FileStoreDat1_Close(struct FileStoreDat1* k); /* NULL is fine */

/* Other checksums than last time: removes v3's stamp, so that v3 checks its files again. */
void
FileStoreDat1_CheckChecksums(
    struct FileStoreDat1* k,
    int32_t const* sums);

/* A file as the server sent it, without the version at its end; in `group`, the caller's. NULL:
 * it is not stored. */
char*
FileStoreDat1_ReadFile(
    struct FileStoreDat1* k,
    int table,
    int file,
    struct ToriMem_Group* group,
    int* size);
void
FileStoreDat1_WriteFile(
    struct FileStoreDat1* k,
    int table,
    int file,
    void const* bytes,
    int size);

#endif
