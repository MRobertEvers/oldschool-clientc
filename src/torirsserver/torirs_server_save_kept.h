#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_SAVE_KEPT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_SAVE_KEPT_H
/*
 * The lines of a player's save this content could not place.
 *
 * A save names its objs, invs, varps and dbrows (docs/PACK_REVCONFIG.md,
 * "Names, not ids, on disk"). A name the content does not have -- a record
 * renamed by a cache upgrade, a lane this boot was built without -- used to
 * be reported and dropped, and the next logout wrote the file without it: the
 * item was gone for good. A line the load cannot place is held here instead,
 * as the text it was read as, and every save writes it back under
 * `[kept.<section>]`. A later load places each line the content can now
 * name once every regular section is read, wherever in the file those are.
 *
 * Two kinds of held line carry more than the line they were read as:
 *   - an item var (`[kept.inv_var] <slot> <key_obj> = <value> <owner_obj>`)
 *     names the item it belongs to, so it follows that item to wherever it
 *     comes back, and never lands on another item moved into its slot;
 *   - a house is held whole, and each held house has its own number:
 *     `[kept.poh_rooms]` / `[kept.poh_decorations]` the first,
 *     `[kept.poh_rooms.<n>]` / `[kept.poh_decorations.<n>]` the n+1th.
 *
 * Heap storage: ToriRSServer_SaveKeptFree must run before the player struct
 * is cleared, the same contract ToriRSServer_VarpsFree has. A zeroed struct
 * is an empty list.
 */

struct ToriRSServerSaveKeptLine
{
    /** The section the line belongs to, without `kept.`: `inv`, `varps`,
     *  `container.<inv>`, `poh_rooms.1`. */
    char* section;
    char* key;
    char* value;
};

struct ToriRSServerSaveKept
{
    struct ToriRSServerSaveKeptLine* lines;
    int count;
    int capacity;
};

/** Release every held line. NULL-safe on a zeroed struct; idempotent. */
void
ToriRSServer_SaveKeptFree(struct ToriRSServerSaveKept* kept);

#endif
