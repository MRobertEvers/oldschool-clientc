#ifndef V4_PLATFORM_KEPT_DAT1_H
#define V4_PLATFORM_KEPT_DAT1_H

/*
 * WHAT A SERVER OF 2004 HAS HANDED OUT, kept on this machine, so that the next start need not
 * fetch it again. It is a dat1 cache like any other, but not all of it is there; and v3's client
 * keeps its own in the same place.
 *
 * Nothing says here that what is kept is still right: the server may have packed its content anew.
 * Whoever reads knows the sum that the server names for it, and compares (fetch_dat1.c), as the
 * client of 2004 does. So what has changed is fetched, and nothing else.
 */
#include <stdint.h>

struct KeptDat1;
struct ToriMem_Group;

/* `dir` is made if it is not there. NULL: it cannot be written in, and nothing is kept. */
struct KeptDat1*
KeptDat1_New(char const* dir);
void
KeptDat1_Free(struct KeptDat1* k); /* NULL is fine */

/* The server's nine sums. v3 trusts all that lies here if it was written under the same ones: when
 * they are others, it is told not to. */
void
KeptDat1_SetSums(
    struct KeptDat1* k,
    int32_t const* sums);

/* The bytes as the server sent them, but for a file's version behind them. In `group`, the
 * caller's. NULL: it is not here. */
char*
KeptDat1_Read(
    struct KeptDat1* k,
    int table,
    int file,
    struct ToriMem_Group* group,
    int* size);
void
KeptDat1_Write(
    struct KeptDat1* k,
    int table,
    int file,
    void const* bytes,
    int size);

#endif
