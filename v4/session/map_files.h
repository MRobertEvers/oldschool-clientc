#ifndef V4_SESSION_MAP_FILES_H
#define V4_SESSION_MAP_FILES_H

/*
 * THE MAPS THAT COME WITH THE GAME'S OWN PACKETS: before a server of 2004 had a connection for
 * files (225), it sent the maps on this one, each in pieces, and then a word that it is whole.
 * Here the pieces are put together. A part of Session.
 *
 *     MapFiles_AddPiece / _EndFile       as they come
 *     while( MapFiles_Next(m, &file) )   whole ones, once each; the bytes are the caller's then
 */
#include <stdbool.h>
#include <stdint.h>

struct MapFile
{
    int square;     /* x << 8 | z */
    bool locs;      /* or its ground */
    uint8_t* bytes; /* ToriMem_Net's */
    int size;
};

struct MapFiles
{
    struct ComingFile
    {
        struct MapFile file;
        bool whole;
    }* files;
    int count;
    int capacity;
};

void
MapFiles_AddPiece(
    struct MapFiles* m,
    int square,
    bool locs,
    int offset,
    int total,
    uint8_t const* bytes,
    int size);
void
MapFiles_EndFile(
    struct MapFiles* m,
    int square,
    bool locs);
bool
MapFiles_Next(
    struct MapFiles* m,
    struct MapFile* file);
/* The link is another one: what is not whole comes no more. */
void
MapFiles_Clear(struct MapFiles* m);

#endif
