#ifndef V4_PLATFORM_CACHE_DOWNLOAD_H
#define V4_PLATFORM_CACHE_DOWNLOAD_H

/*
 * THE CACHE OVER THE NETWORK: v3's JS5 client (js5/js5.h) brings a group onto the disk when
 * somebody reads it and it is not there, or not as the server has it. After that it is read like
 * any other.
 *
 *     a read whose groups are not all here     is left waiting (IO_IN_PROGRESS,
 *                                              scheduler/io_queue.h) and what it lacks is asked
 *                                              for, once
 *     CacheDownload_PumpNetwork                               what came is tested against the
 *                                                             server's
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
 * It is done on the game's thread, by a socket that never waits, for as long as
 * CacheDownload_PumpNetwork is given.
 */
#include <stdbool.h>
#include <stdint.h>

struct CacheDownload;
struct RSCache_Dat2Disk;
struct ToriRS_IOItem;

struct CacheDownloadSource
{
    char const* host;
    int port;
    int fallback_port; /* 0: none */
    int revision;
};

/* `disk` may be empty; it outlives this. */
struct CacheDownload*
CacheDownload_New(
    struct RSCache_Dat2Disk* disk,
    struct CacheDownloadSource const* from);
void
CacheDownload_Free(struct CacheDownload* f); /* NULL is fine */

/* Whether everything that this read needs is on the disk; requests what is missing. */
bool
CacheDownload_IsReady(
    struct CacheDownload* f,
    struct ToriRS_IOItem const* item);
/* Reads what has come over the network and writes it to the disk; takes about `us`. */
void
CacheDownload_PumpNetwork(
    struct CacheDownload* f,
    uint32_t us);

/* How many of the tables' lists were compared with the server's. 100: all. */
int
CacheDownload_GetCheckedPercent(struct CacheDownload const* f);
/* The server has changed this table: its list is requested again. */
void
CacheDownload_HandleTableChanged(
    struct CacheDownload* f,
    int table);

#endif
