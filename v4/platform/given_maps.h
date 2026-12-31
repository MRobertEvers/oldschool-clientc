#ifndef V4_PLATFORM_GIVEN_MAPS_H
#define V4_PLATFORM_GIVEN_MAPS_H

/*
 * The maps of a server of 225, as far as the game was sent them (IO_GIVE_MAP). They stay here
 * while the client runs: each may be read again.
 */
#include <stdbool.h>

struct RSCache_Dat1DiskArchive;

struct GivenMaps
{
    struct GivenMap
    {
        int square;
        bool locs;
        char* bytes; /* as the server packed it. NULL: it has none */
        int size;
    }* maps;
    int count;
    int capacity;
};

/* A copy is kept. One that was given before is forgotten. `size` 0: there is none. */
void
GivenMaps_Put(
    struct GivenMaps* g,
    int square,
    bool locs,
    void const* bytes,
    int size);
/* False: it was not given yet. `archive`: unpacked, and the caller's. NULL: the server has none. */
bool
GivenMaps_Read(
    struct GivenMaps const* g,
    int square,
    bool locs,
    struct RSCache_Dat1DiskArchive** archive);
void
GivenMaps_Free(struct GivenMaps* g); /* its parts */

#endif
