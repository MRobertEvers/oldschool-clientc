#ifndef DAT1_SOUNDFONT_H
#define DAT1_SOUNDFONT_H

/*
 * The SoundFont of a world of 2004 (engine/dat1/dat1_music.h says which), for one song.
 *
 * It is 3 MB, a client may have 64, and a song plays a tenth of it. So the file as a whole is
 * here once: when it comes from the server, at the title. It is kept beside the cache in
 * parts, its tables and its samples by 64 KB, and from then on a song reads the tables and
 * those parts that it plays. (One of this machine, `soundfont_file=`, is read whole each time.)
 *
 *     open       the tables, or the file
 *     samples    what the instruments put into the bank with ToriRS_Sf2_AddPreset need
 *     keep       a file that was fetched, for the next song
 */

#include "audio/torirs_sf2.h"

#include <stdbool.h>
#include <stdint.h>

struct Dat1Music;
struct ToriRS_Task;

struct Dat1SoundFont
{
    /* What `font` reads: the file or its tables. ToriMem_Net's. NULL: there is none. */
    uint8_t* bytes;
    int size;
    struct ToriRS_Sf2 font;
    /* The file is from the server, and not kept yet. */
    bool is_new;
    /* What its parts are called: this and a number. */
    char record[32];
};

/* `fetch`: do not look for the parts, which turned out not to be good. */
struct ToriRS_Task*
CreateTask_SoundFontOpen(
    struct Dat1SoundFont* sf,
    struct Dat1Music const* music,
    bool fetch);

/* Of `patch_ids`, entries of `bank`. `*missed`: a part was not there, so the bank lacks some. */
struct ToriRS_Task*
CreateTask_SoundFontSamples(
    struct Dat1SoundFont* sf,
    struct ToriRS_SoundBank* bank,
    int const* patch_ids,
    int patch_count,
    bool* missed);

struct ToriRS_Task*
CreateTask_SoundFontKeep(struct Dat1SoundFont* sf);

void
Dat1SoundFont_Clear(struct Dat1SoundFont* sf);

#endif
