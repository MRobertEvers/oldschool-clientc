#ifndef V4_PLATFORM_SERVER_MAPS_H
#define V4_PLATFORM_SERVER_MAPS_H

/*
 * The maps of a server of 225, as far as the game was sent them (IO_STORE_SERVER_MAP). They stay
 * here while the client runs: each may be read again.
 */
#include <stdbool.h>

struct RSCache_Dat1DiskArchive;

struct ServerMaps
{
    struct ServerMap
    {
        int square;
        bool locs;
        char* bytes; /* as the server packed it. NULL: it has none */
        int size;
    }* maps;
    int count;
    int capacity;
};

/* Copies the file, in place of an older one. `size` 0: the server has none. */
void
ServerMaps_StoreFile(
    struct ServerMaps* g,
    int square,
    bool locs,
    void const* bytes,
    int size);
/* False: it was not sent yet. */
bool
ServerMaps_HasFile(
    struct ServerMaps const* g,
    int square,
    bool locs);
/* The file, unpacked; the caller's. NULL: the server has none. False: it was not sent yet. */
bool
ServerMaps_ReadFile(
    struct ServerMaps const* g,
    int square,
    bool locs,
    struct RSCache_Dat1DiskArchive** archive);
void
ServerMaps_Free(struct ServerMaps* g); /* its parts */

#endif
