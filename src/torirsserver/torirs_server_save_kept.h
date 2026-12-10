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
 * `[kept.<section>]`. A later load reads those sections after the regular
 * ones and places each line the content can now name.
 *
 * Heap storage: ToriRSServer_SaveKeptFree must run before the player struct
 * is cleared, the same contract ToriRSServer_VarpsFree has. A zeroed struct
 * is an empty list.
 */

struct ToriRSServerSaveKeptLine
{
    /** The section the line belongs to, without `kept.`: `inv`, `varps`,
     *  `container.<inv>`. */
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
