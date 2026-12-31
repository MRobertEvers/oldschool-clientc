#ifndef V4_PLATFORM_CACHE_DOWNLOAD_DAT1_H
#define V4_PLATFORM_CACHE_DOWNLOAD_DAT1_H

/*
 * THE CACHE OF A SERVER OF 2004 (dat1): the server hands out every file, and what it has handed out
 * is kept on this machine (file_store_dat1.h) for as long as its sum is the one that the server
 * names. Two ways lead to it, and each has a socket that never waits:
 *
 *     the archives (the title, the types, the interfaces ...) by HTTP, from its web port. The path
 *     has the sum of what is wanted in it, so the list of sums is fetched first (/crc). The login
 *     needs these sums too.
 *
 *     models, animations and maps from its game port, on a connection of their own: the first byte
 *     says that it is one for files. A file comes in pieces of 500 bytes, which may be mixed with
 *     those of others.
 *
 * A build from before that second way (225) has the models and the animations in one more archive,
 * and its maps come with the game's own packets: those are given to it (server_maps.h).
 *
 *     a read                          is answered, or left waiting and asked for, once
 *     CacheDownloadDat1_PumpNetwork          what came is kept until it is read
 *     the same read, offered again    is answered
 *
 * What is asked for first is sent for first, and only so many are on their way at once: so what is
 * near the player is not behind a whole map that was asked for in advance.
 *
 * File 0 of the archives, which no cache has, is THE LIST OF THEIR SUMS, nine numbers of four
 * bytes, the highest first. It is fetched anew each time: a server that has packed its content
 * again since takes no login with the old ones.
 *
 * As in cache_download.h a read without a network waits until there is one, and fails only if the
 * server says that it has it not.
 */
#include <stdbool.h>
#include <stdint.h>

struct CacheDownloadDat1;
struct ToriRS_IOItem;

struct CacheDownloadDat1Source
{
    char const* host;
    int game_port;
    int web_port;
    bool models_in_archive; /* a build from before the files' own connection */
    char const* keep_in;    /* a directory: what came is kept there. "": nowhere */
};

struct CacheDownloadDat1*
CacheDownloadDat1_New(struct CacheDownloadDat1Source const* from);
void
CacheDownloadDat1_Free(struct CacheDownloadDat1* f); /* NULL is fine */

/* Fills in the answer if the file is here; else requests it. True: it is answered. */
bool
CacheDownloadDat1_AnswerRead(
    struct CacheDownloadDat1* f,
    struct ToriRS_IOItem* item);
/* Revision 225: a map file that came with the game's packets. The bytes are copied. */
void
CacheDownloadDat1_StoreServerMap(
    struct CacheDownloadDat1* f,
    int square,
    bool locs,
    void const* bytes,
    int size);
void
CacheDownloadDat1_PumpNetwork(struct CacheDownloadDat1* f);

#endif
