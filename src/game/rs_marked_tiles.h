#ifndef SRC_GAME_RS_MARKED_TILES_H
#define SRC_GAME_RS_MARKED_TILES_H

/*
 * The tiles that the player has marked ("Mark tile"), from one launch to the next.
 *
 * The marks themselves are the cache's: clientscript 4762 puts a tile into highlight
 * group 6 (game/rs_highlight.h), whose flag 64 is the reference's "save to file". This
 * keeps the file. It is the machine's and not an account's, as RuneLite's Ground
 * Markers are: every account that plays here sees the same marks. (The reference keeps
 * a folder for each account.) A mark is a place of the world map; one made in an
 * instance is of the place that the instance is copied from (game/rs_shown_tiles.h).
 *
 * The file lies beside the preferences and is off when they are:
 *
 *   [region_12850]
 *   ; <number> = <highlight group>,<x>,<z>,<level>, x and z within the region
 *   1=6,22,18,0
 *
 *     boot        RS_MarkedTiles_SetFile, CreateTask_MarkedTilesLoad, RS_MarkedTiles_Restore
 *     each tick   RS_MarkedTiles_IsSaveDue, then CreateTask_MarkedTilesSave
 *     the end     RS_MarkedTiles_TakeUnsaved, then CreateTask_MarkedTilesSave
 *
 * Nothing is written before the file was read, so a save cannot empty it.
 */

#include "game/rs_save_debounce.h"
#include "io/io_item.h"
#include "task/asyncio.h"

#include <stdbool.h>
#include <stdint.h>

struct RS_HighlightState;

/** Logic cycles without another mark before the file is written. */
#define RS_MARKED_TILES_SAVE_SETTLE_TICKS 25

struct RS_MarkedTile
{
    int group;
    /** Packed as CS2's `coord`. */
    int coord;
};

struct RS_MarkedTiles
{
    /** "": nothing is kept. */
    char file[TORIRS_IOITEM_MAX_PATH];
    /** What the file held, from the load to RS_MarkedTiles_Restore. */
    struct RS_MarkedTile* loaded;
    int loaded_count;
    /** They are in the highlights: from here on a change is the player's. */
    bool is_restored;
    /** RS_HighlightState::saved_tiles_revision as it was last looked at. */
    int seen_revision;
    struct RS_SaveDebounce save;
};

/** `preferences_file`: RS_Prefs_File; NULL while persistence is off. */
void
RS_MarkedTiles_SetFile(
    struct RS_MarkedTiles* marks,
    char const* preferences_file);

/** Accepts one that holds nothing. */
void
RS_MarkedTiles_Cleanup(struct RS_MarkedTiles* marks);

/** Fills `loaded` from the file's bytes. A line that is no mark is skipped. */
void
RS_MarkedTiles_Decode(
    struct RS_MarkedTiles* marks,
    void const* data,
    int size);

/** The file's text for the tiles that are kept, from ToriMem_Process(). */
void
RS_MarkedTiles_Encode(
    struct RS_HighlightState const* highlights,
    void** out_data,
    int* out_size);

/** What was loaded goes into its highlight groups. Without a file, nothing. */
void
RS_MarkedTiles_Restore(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState* highlights);

/** Once a tick: whether the file has to be written now. */
bool
RS_MarkedTiles_IsSaveDue(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState const* highlights,
    uint64_t cycle);

/** At the end, when no later tick will say so. */
bool
RS_MarkedTiles_TakeUnsaved(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState const* highlights);

/* ---- through the IO queue (task_marked_tiles_io.c) ---- */

/** NULL without a file. No file on disk is a first launch and no failure. */
struct ToriRS_Task*
CreateTask_MarkedTilesLoad(struct RS_MarkedTiles* marks);

/** The text is made at once, so later changes are not in it. */
struct ToriRS_Task*
CreateTask_MarkedTilesSave(
    struct RS_MarkedTiles const* marks,
    struct RS_HighlightState const* highlights);

#endif /* SRC_GAME_RS_MARKED_TILES_H */
