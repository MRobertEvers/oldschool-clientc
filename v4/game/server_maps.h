#ifndef V4_GAME_SERVER_MAPS_H
#define V4_GAME_SERVER_MAPS_H

/*
 * THE MAPS OF 225, which come with the game's own packets (session/map_files.h). A REBUILD_NORMAL
 * says of each square of the new map which ground and which locs it has, by their sums. What is not
 * here yet is asked for (Client.java of 225, read(), 237). When it has come it is given to the
 * platform (IO_STORE_SERVER_MAP), and whoever reads a map waits there until it was. Included by
 * game/ alone.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct PktMapRebuild;

struct ServerMapList
{
    struct ServerMapSquare
    {
        int square;
        int32_t sums[2];   /* of the ground and of the locs. 0: it has none */
        bool is_loaded[2]; /* with that sum */
    }* squares;            /* all that were ever named */
    int count;
    int capacity;
};

/* The server has named the map's files with their checksums: requests those that are missing. */
void
GameCore_RequestServerMaps(
    struct GameCore* core,
    struct PktMapRebuild const* map);
/* Those that have come since. */
void
GameCore_StoreServerMaps(struct GameCore* core);
void
ServerMapList_Free(struct ServerMapList* maps); /* its parts */

#endif
