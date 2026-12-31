#ifndef V4_PLATFORM_IO_H
#define V4_PLATFORM_IO_H

/* The files and the cache of this machine: v3's native executor (platform/platform_io.h). */
#include "platform/platform_io.h"

#include <stdbool.h>
#include <stdint.h>

struct BootManifest;
struct IoQueue;
struct PlatformIo;

/* NULL: the manifest's cache is not there; it has said so. With [js5:boot] enabled what is missing
 * of it comes over the network (platform/cache_download.h), all of it if need be. */
/* `waits`: every frame of this run has to be the same, so a read waits for the network. */
struct PlatformIo*
PlatformIo_New(
    struct BootManifest const* manifest,
    bool waits);
/* Of a world whose players sign in there (platform/account_server.h). Without it there is none. */
void
PlatformIo_SetAccountServer(
    struct PlatformIo* io,
    char const* url,
    char const* ticket);
void
PlatformIo_Free(struct PlatformIo* io); /* NULL is fine */

/* Does what is in it (scheduler/io_queue.h). A disk read is answered here, unless it is to be fast
 * and is not in the system's memory (page_cache.h): IO_WOULD_BLOCK. What has to come over the
 * network first is IO_IN_PROGRESS, and is tried again after each PlatformIo_PumpCacheDownload. */
void
PlatformIo_PumpIO(
    struct PlatformIo* io,
    struct IoQueue* queue);
/* v3's executor of reads. */
Platform_IO*
PlatformIo_GetV3Io(struct PlatformIo* io);
/* Goes on downloading for about `us` microseconds, and writes what has come to the disk. */
void
PlatformIo_PumpCacheDownload(
    struct PlatformIo* io,
    uint32_t us);
/* How much of the cache was compared with the server's. */
int
PlatformIo_GetCheckedPercent(struct PlatformIo const* io);
/* The checksum of each table of the cache, for the login block. Returns how many. */
int
PlatformIo_ListChecksums(
    struct PlatformIo* io,
    uint32_t* out,
    int capacity);

#endif
