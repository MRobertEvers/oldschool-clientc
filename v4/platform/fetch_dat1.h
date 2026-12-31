#ifndef V4_PLATFORM_FETCH_DAT1_H
#define V4_PLATFORM_FETCH_DAT1_H

/*
 * THE CACHE OF A SERVER OF 2004 (dat1): the server hands out every file, and what it has handed out
 * is kept on this machine (kept_dat1.h) for as long as its sum is the one that the server names.
 * Two ways lead to it, and each has a socket that never waits:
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
 * and its maps come with the game's own packets: those are given to it (given_maps.h).
 *
 *     a read                          is answered, or left waiting and asked for, once
 *     FetchDat1_PumpDownload          what came is kept until it is read
 *     the same read, offered again    is answered
 *
 * What is asked for first is sent for first, and only so many are on their way at once: so what is
 * near the player is not behind a whole map that was asked for in advance.
 *
 * File 0 of the archives, which no cache has, is THE LIST OF THEIR SUMS, nine numbers of four
 * bytes, the highest first. It is fetched anew each time: a server that has packed its content
 * again since takes no login with the old ones.
 *
 * As in fetch.h a read without a network waits until there is one, and fails only if the server
 * says that it has it not.
 */
#include <stdbool.h>
#include <stdint.h>

struct FetchDat1;
struct ToriRS_IOItem;

struct FetchDat1From
{
    char const* host;
    int game_port;
    int web_port;
    bool models_in_archive; /* a build from before the files' own connection */
    char const* keep_in;    /* a directory: what came is kept there. "": nowhere */
};

struct FetchDat1*
FetchDat1_New(struct FetchDat1From const* from);
void
FetchDat1_Free(struct FetchDat1* f); /* NULL is fine */

/* `item` reads a dat1 cache. True: it has its answer. */
bool
FetchDat1_AnswerItem(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item);
/* Of 225: the ground of a square, or its locs. The bytes are copied. */
void
FetchDat1_GiveMap(
    struct FetchDat1* f,
    int square,
    bool locs,
    void const* bytes,
    int size);
void
FetchDat1_PumpDownload(struct FetchDat1* f);

#endif
