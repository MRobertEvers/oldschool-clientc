#ifndef V4_PLATFORM_FETCH_H
#define V4_PLATFORM_FETCH_H

/*
 * THE CACHE OVER THE NETWORK: v3's JS5 client (js5/js5.h) brings a group onto the disk when
 * somebody reads it and it is not there, or not as the server has it. After that it is read like
 * any other.
 *
 *     a read whose groups are not all here     is left waiting (IO_NOT_YET, scheduler/io_queue.h)
 *                                              and what it lacks is asked for, once
 *     Fetch_PumpDownload                               what came is tested against the server's
 *                                                      list
 *                                                     and
 *                                              written; what came wrong is asked again
 *     the same read, offered again             is let through
 *
 * So nobody is told of a network, and a read without one waits until there is one. It fails only if
 * the server's list has it not.
 *
 * THE LIST of each table comes first, tested against the server's: until all are here every read
 * waits. A group that another version of the list has otherwise is taken off the disk there and
 * then: the background thread reads the disk by itself and tests nothing.
 *
 * It is done on the game's thread, by a socket that never waits, for as long as Fetch_PumpDownload
 * is given.
 */
#include <stdbool.h>
#include <stdint.h>

struct Fetch;
struct RSCache_Dat2Disk;
struct ToriRS_IOItem;

struct FetchFrom
{
    char const* host;
    int port;
    int fallback_port; /* 0: none */
    int revision;
};

/* `disk` may be empty; it outlives this. */
struct Fetch*
Fetch_New(
    struct RSCache_Dat2Disk* disk,
    struct FetchFrom const* from);
void
Fetch_Free(struct Fetch* f); /* NULL is fine */

/* Everything that `item` reads is on the disk, or nowhere. Else what it lacks is on its way. */
bool
Fetch_Has(
    struct Fetch* f,
    struct ToriRS_IOItem const* item);
/* `us`: what it may take, about. */
void
Fetch_PumpDownload(
    struct Fetch* f,
    uint32_t us);

/* How many of the lists are tested. 100: all. */
int
Fetch_CheckedPercent(struct Fetch const* f);
/* The server has made this table anew: its list is asked for again. */
void
Fetch_TableChanged(
    struct Fetch* f,
    int table);

#endif
