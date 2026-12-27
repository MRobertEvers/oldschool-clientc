#ifndef RSCACHE_UNPACK_H
#define RSCACHE_UNPACK_H

/*
 * UNPACK: a stored container's bytes, decrypted and decompressed as far at a
 * time as the caller likes. Every other call that unpacks an archive is this one
 * run to its end.
 *
 *     u = RSCache_UnpackBegin(container, size, key);
 *     while( (status = RSCache_UnpackStep(u, work)) == RSCACHE_UNPACK_MORE )
 *         ... something else ...
 *     if( status == RSCACHE_UNPACK_DONE )
 *         data = RSCache_UnpackTake(u, &data_size);
 *     RSCache_UnpackFree(u);
 *
 * WORK is what a step costs, in about nanoseconds of an Apple M4: only its
 * proportions mean anything on another machine. RSCache_UnpackWork tells the
 * whole of it before anything is done.
 *
 * A bzip2 block whose checksum is wrong ends the stream there without an error, and a
 * stream that makes less than its container says is accepted, with zeros for the
 * rest: both have always been read so. One that makes more is refused.
 *
 * It keeps no state of its own, so any number run at once and on any thread.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct RSCache_Unpack;

enum RSCache_UnpackStatus
{
    RSCACHE_UNPACK_MORE = 0,
    RSCACHE_UNPACK_DONE,
    /* The bytes are not a container, or not one under this key. */
    RSCACHE_UNPACK_FAIL,
};

/* No step does less, whatever it is given: this and a bzip2 block's tables
 * (about 20,000) are how far one goes past its work. */
#define RSCACHE_UNPACK_STEP_MIN 4096u
#define RSCACHE_UNPACK_ALL UINT64_MAX
/* A step that keeps every phase under half a millisecond there. */
#define RSCACHE_UNPACK_SLICE 160000u

/* What unpacking the dat2 container costs, from its head. 0: it has no sound
 * one. `xtea_key`: four words, or NULL for none. */
uint64_t
RSCache_UnpackWork(
    const uint8_t* container,
    size_t size,
    const uint32_t* xtea_key);

/* A dat2 container, with or without the revision that follows it. It is not copied:
 * it stays, unwritten, until the free. */
struct RSCache_Unpack*
RSCache_UnpackBegin(
    const uint8_t* container,
    size_t size,
    const uint32_t* xtea_key);

/* A dat1 file: gzip, whose size is known at its end. */
struct RSCache_Unpack*
RSCache_UnpackBeginDat(
    const uint8_t* data,
    size_t size);

/* Once it has said DONE or FAIL it says so again. */
enum RSCache_UnpackStatus
RSCache_UnpackStep(
    struct RSCache_Unpack* unpack,
    uint64_t work);

/* DONE: the bytes, the caller's from here (RSCACHE_FREE). Once. */
uint8_t*
RSCache_UnpackTake(
    struct RSCache_Unpack* unpack,
    int* out_size);

/* The revision that follows a dat2 container, 4 bytes of it or 2. False: none
 * does. */
bool
RSCache_UnpackRevision(
    const struct RSCache_Unpack* unpack,
    int* out_revision);

/* Wherever it stopped. Accepts NULL. */
void
RSCache_UnpackFree(struct RSCache_Unpack* unpack);

#endif
