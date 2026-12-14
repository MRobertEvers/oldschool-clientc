#ifndef TASKWORKER_WORLDMAP_DECODE_H
#define TASKWORKER_WORLDMAP_DECODE_H

/*
 * TaskWorker_WorldMapDecode: the world map's composite half -- every area's
 * surface (the "compositemap" archive's region sources), its map element
 * icons, and its overview picture (the "compositetexture" archive's PNG) --
 * decoded as a worker pair (taskworker.h). The client is
 * Task_Dat2WorldMapDecode (engine/dat2/task_dat2_worldmap_load.c), detached
 * on the provider's compute queue and joined by the world map load; it fills
 * the areas the boot published, in place, in its last step. The areas
 * themselves ("details") are the boot's and are not part of this.
 *
 * The conversation, the same lines whichever implementation answers:
 *
 *   open     the profile and the two archives' ids in table 19 (-1: the
 *            table has no such archive), and -- only after the store missed --
 *            each archive as the game thread read it (which fetched and
 *            stored it).
 *   DECODE   TaskWorker_Threaded_WorldMapDecode reads what the start did not
 *            carry from the store (table 19's reference table, once per
 *            worker program, and the archives, asked together: one pooled
 *            read), splits each into its files, and answers DECODED: how many
 *            areas the two archives describe (an area is a file id either
 *            lists; the compositemap's order, then any id only the
 *            compositetexture lists) and how many files that is. MISSING
 *            when the store does not hold an archive or the table -- and
 *            always from TaskWorker_Inline_WorldMapDecode opened without the
 *            archives, as it has no store: the client closes, reads them on
 *            the game thread and opens again with them. A thread lost
 *            (TASKWORKER_REPLY_LOST) reads as MISSING.
 *   PART i   the areas from i on, decoded when asked for. A thread answers
 *            as many whole areas as fit in TASKWORKER_WORLDMAP_PART_BYTES (at
 *            least one), serialized; the inline decode answers ONE area, its
 *            record and pixels moved to the client, so the loading bar moves
 *            an area at a time as the decode job's did. Asked in order; the
 *            half ends with the part holding the last area. A thread lost
 *            between parts: TakePart says so (-1) and the client starts
 *            again with the archives, inline.
 *
 * Either implementation decodes an area only when a PART asks for it (an
 * area's surface and icons a step, its PNG in steps of
 * TASKWORKER_WORLDMAP_PNG_STEP_BYTES) and never holds more than the
 * archives' files and one part. The thread's half is STATEFUL: it keeps the
 * split files between messages; the messages are a few bytes, and the part
 * bound keeps their number small (osrs243's 52 areas are 3.7 MB of overview
 * pixels and 0.5 MB of regions, about three parts).
 *
 * Files: this facade (taskworker_worldmap_decode.c), the work both
 * implementations call (_work.c), the worker half (_threaded.c), the direct
 * decode (_inline.c).
 */

#include "taskworker/taskworker.h"
#include "taskworker/taskworker_profile.h"

#include <rscache.h>

#include <stdint.h>

struct PngDecodeSteps;

enum TaskWorker_WorldMapDecodeOp
{
    TASKWORKER_WORLDMAP_DECODE = 1,
    TASKWORKER_WORLDMAP_PART,
};

/* The reply's op. */
enum TaskWorker_WorldMapDecodeStatus
{
    /* DECODE's answer: a struct TaskWorker_WorldMapDecodeHead. */
    TASKWORKER_WORLDMAP_DECODED = 1,
    /* PART's answer: a struct TaskWorker_WorldMapDecodePart and its areas. */
    TASKWORKER_WORLDMAP_PART_AREAS,
    /* The store does not hold an archive or the table (yet), or the inline
     * decode was opened without the archives: open again with them. The
     * conversation has ended. */
    TASKWORKER_WORLDMAP_MISSING,
};

/* A thread's part stops once it holds this many bytes. Each part is a round
 * trip, and in the browser a round trip is at least a frame (a reply lands at
 * the game thread's next pump): 1 MB parts made osrs243's map five parts and
 * its load about 100 ms against the inline decode's 50; 2 MB makes it about
 * three, each copied in by the client in one step (about 2 MB). */
#define TASKWORKER_WORLDMAP_PART_BYTES (2 * 1024 * 1024)

/* The PNG budget of one step: about this many bytes of image rows (the decode
 * job's step before it was a pair). */
#define TASKWORKER_WORLDMAP_PNG_STEP_BYTES (256 * 1024)

/* A thread's start; the composite archive's bytes and file ids (int32), then
 * the texture archive's, follow, each only when the client read it. */
struct TaskWorker_WorldMapDecodeStart
{
    struct TaskWorker_WireProfile profile;
    int32_t composite_archive; /* -1: none */
    int32_t texture_archive;   /* -1: none */
    int32_t composite_size;    /* 0: the half reads it from the store */
    int32_t composite_files;
    int32_t texture_size;
    int32_t texture_files;
};

/* DECODED's answer. */
struct TaskWorker_WorldMapDecodeHead
{
    int32_t area_count;
    /* Files in all (the loading bar's share of the decode). */
    int32_t composite_files;
    int32_t texture_files;
    int32_t reserved;
};

/* A thread's PART reply head; `count` areas follow, each a struct
 * TaskWorker_WorldMapDecodeArea, then its regions, its icons and its
 * overview pixels. */
struct TaskWorker_WorldMapDecodePart
{
    int32_t first;
    int32_t count;
};

/* TaskWorker_WorldMapDecodeArea::flags */
#define TASKWORKER_WORLDMAP_AREA_COMPOSITE 1 /* a compositemap record follows */
#define TASKWORKER_WORLDMAP_AREA_TEXTURE 2   /* the compositetexture lists it */
#define TASKWORKER_WORLDMAP_AREA_OVERVIEW 4  /* ... and its PNG decoded: pixels follow */

struct TaskWorker_WorldMapDecodeArea
{
    int32_t id;
    int32_t flags;
    int32_t region_count;
    int32_t data0_count;
    int32_t icon_count;
    int32_t width;
    int32_t height;
    int32_t reserved;
};

/* One region source (struct RSCache_WorldMapRegion's fields, in order). */
struct TaskWorker_WorldMapDecodeRegion
{
    int32_t kind;
    int32_t min_plane;
    int32_t planes;
    int32_t src_region_x;
    int32_t src_region_y;
    int32_t src_chunk_x;
    int32_t src_chunk_y;
    int32_t dst_region_x;
    int32_t dst_region_y;
    int32_t dst_chunk_x;
    int32_t dst_chunk_y;
    int32_t group_id;
    int32_t file_id;
};

struct TaskWorker_WorldMapDecodeIcon
{
    int32_t element;
    int32_t coord;
    int32_t hidden;
};

/* One overview picture taken from a part: opaque ARGB in the Assets group,
 * the area's once attached. */
struct TaskWorker_WorldMapDecodeOverview
{
    int area_id;
    uint32_t* argb;
    int width;
    int height;
};

/* What a client assembles from the parts: the compositemap records (regions
 * and icons in the rscache allocator, as its decode makes them) and the
 * overviews, each in the order the parts gave them. */
struct TaskWorker_WorldMapDecodeResult
{
    struct TaskWorker_WorldMapDecodeHead head;
    struct RSCache_WorldMapArea* composites;
    int composite_count;
    struct TaskWorker_WorldMapDecodeOverview* overviews;
    int overview_count;
    /* Areas taken so far, and the files they were made from. */
    int areas_taken;
    int files_taken;
};

/* `composite` / `texture`: an archive the game thread read (borrowed: a
 * thread's start copies its data and file ids, the inline decode retains it
 * read-only), or NULL to have the half read it from the store. An archive
 * given lists its files. */
void
TaskWorker_WorldMapDecode_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache const* profile,
    int composite_archive,
    int texture_archive,
    struct RSCache_Dat2DiskArchive* composite,
    struct RSCache_Dat2DiskArchive* texture);

/* Asks DECODE. */
void
TaskWorker_WorldMapDecode_ClientDecode(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/* The answer's status (enum TaskWorker_WorldMapDecodeStatus). */
int
TaskWorker_WorldMapDecode_ClientStatus(struct TaskWorker_Client const* client);

/* Take a DECODED answer into `out` (its arrays sized here). Returns 1 when
 * there are areas to ask for. */
int
TaskWorker_WorldMapDecode_ClientTakeDecoded(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out);

/* Asks PART for the next areas `out` lacks. */
void
TaskWorker_WorldMapDecode_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct TaskWorker_WorldMapDecodeResult const* out);

/* Take a PART answer into `out`, calling `failed(user, area_id)` for each
 * area whose overview PNG did not decode. Returns 1 when more areas are to be
 * asked for, 0 when `out` is whole, -1 when the thread was lost before the
 * part came: the client releases `out`, closes, and starts again with the
 * archives. */
int
TaskWorker_WorldMapDecode_ClientTakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out,
    void (*failed)(void* user, int area_id),
    void* user);

/* Free what `out` still holds (accepts an empty one). */
void
TaskWorker_WorldMapDecode_ResultRelease(struct TaskWorker_WorldMapDecodeResult* out);

/* ---- the work both implementations call (_work.c) ------------------------- */

/* An area: a file id either archive lists, by its index in each (-1: not
 * listed there). */
struct TaskWorker_WorldMapDecodeEntry
{
    int id;
    int composite;
    int texture;
};

/* The two archives split into their files (0: compositemap, 1:
 * compositetexture), and the areas they describe. */
struct TaskWorker_WorldMapDecodeFiles
{
    struct RSCache_FileList* files[2];
    int* file_ids[2];
    int file_count[2];
    struct TaskWorker_WorldMapDecodeEntry* entries;
    int entry_count;
};

/* An archive holding a copy of `bytes` (already decompressed) and, when
 * `ids` is given, its `file_count` file ids. */
struct RSCache_Dat2DiskArchive*
TaskWorker_WorldMapDecode_ArchiveOfBytes(
    char const* bytes,
    int size,
    int32_t const* ids,
    int file_count);

/* Split archive `k` into its files, as the decode job did with the load's
 * archive: `ids` (or, NULL, the archive's own) name them. An archive that
 * lists no files, or whose list does not split, has none. Reads the archive;
 * the caller still owns it. */
void
TaskWorker_WorldMapDecode_Split(
    struct TaskWorker_WorldMapDecodeFiles* files,
    int k,
    struct RSCache_Dat2DiskArchive const* archive,
    int32_t const* ids);

/* The areas, once both are split: the compositemap's files in order (with
 * the texture of the same id), then each texture no compositemap file shares
 * an id with. */
void
TaskWorker_WorldMapDecode_Entries(struct TaskWorker_WorldMapDecodeFiles* files);

/* Entry `e`'s compositemap record (its surface and icons) into `out`
 * (zeroed here; freed with RSCache_WorldMapAreaFreeInplace). */
void
TaskWorker_WorldMapDecode_Composite(
    struct TaskWorker_WorldMapDecodeFiles const* files,
    struct TaskWorker_WorldMapDecodeEntry const* e,
    struct RSCache const* profile,
    struct RSCache_WorldMapArea* out);

/* Begin entry `e`'s overview PNG (opaque ARGB in the Assets group): 0 when it
 * will not decode. Run it with PngDecode_StepsRun and
 * TASKWORKER_WORLDMAP_PNG_STEP_BYTES. */
int
TaskWorker_WorldMapDecode_PngBegin(
    struct TaskWorker_WorldMapDecodeFiles const* files,
    struct TaskWorker_WorldMapDecodeEntry const* e,
    struct PngDecodeSteps* png);

/* Free what `files` holds (accepts an empty one). */
void
TaskWorker_WorldMapDecode_FilesFree(struct TaskWorker_WorldMapDecodeFiles* files);

/* ---- TaskWorker_Inline_WorldMapDecode (_inline.c): the facade's ----------- */

/* The inline start: the same facts, the archives borrowed until the create
 * returns (it retains them). */
struct TaskWorker_Inline_WorldMapDecodeStart
{
    struct RSCache profile;
    int composite_archive;
    int texture_archive;
    struct RSCache_Dat2DiskArchive* composite;
    struct RSCache_Dat2DiskArchive* texture;
};

/* The head of the DECODED answer in hand. */
void
TaskWorker_Inline_WorldMapDecode_Head(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeHead* out);

/* Set the area PART asks for (asked next with TaskWorker_Inline_Ask). */
void
TaskWorker_Inline_WorldMapDecode_AskPart(
    struct TaskWorker_Client* client,
    int first);

/* The PART answer in hand: its one area moved into `out` (record and pixels,
 * not copied), `failed` called as TaskWorker_WorldMapDecode_ClientTakePart
 * says. */
void
TaskWorker_Inline_WorldMapDecode_TakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out,
    void (*failed)(void* user, int area_id),
    void* user);

#endif
