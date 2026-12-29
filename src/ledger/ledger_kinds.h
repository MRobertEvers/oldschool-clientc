#ifndef LEDGER_KINDS_H
#define LEDGER_KINDS_H

/*
 * THE KINDS OF SLICED WORK this client asks its frame ledger for (ledger.h),
 * and what one unit's AMOUNT counts. A kind's cost is learned per amount, so
 * the units of one kind must cost about the same per amount: a new sort of
 * work is a new row here, never a second meaning of an old one.
 *
 * What goes before what is the order in which the frame asks (the host's
 * sliced step, main/main_slice.c), not the order of this list.
 */
enum LedgerKindId
{
    /* Small work that something is about to be heard or seen for. These alone
     * may run before the picture; every kind from LEDGER_UPLOAD on is late. */
    LEDGER_SMALL = 0, /* a continuation applied, and any unit of no kind of its own: 1 */
    LEDGER_BODY,      /* an npc's or a player's model put together: 1 */
    LEDGER_SOUND,     /* a step of an effect's render: 1 */
    LEDGER_SAMPLE,    /* a step of a sample's decode: 1 */
    LEDGER_DECODE,    /* a step of a model's, a sprite's or a sequence's decode: 1 */
    LEDGER_SKELETAL,  /* a step of a skeletal animation's making: thousands of rscache's units of
                         work */
    LEDGER_CONFIG,    /* a step of a config group's split: 1 */
    LEDGER_READ,      /* a cache read answered on this thread, less its unpacking: 1 */
    LEDGER_UNPACK,    /* a step of an archive's unpacking: thousands of rscache's units of work */
    /* The picture's own: the static world to the GPU. */
    LEDGER_UPLOAD, /* a piece sent to the GPU: KB, and 64 for the call */
    LEDGER_BUFFER, /* a GPU buffer made: 1 (a browser waits for its GPU process) */
    LEDGER_BAKE,   /* the static world baked: vertices */
    /* The next world. */
    LEDGER_SCAN,  /* map squares walked for what they name */
    LEDGER_FACES, /* models walked for their textures */
    LEDGER_BUILD, /* a unit of the build on this thread: 1 */
    LEDGER_BIND,  /* a sequence given to the locs that play it: 1 */
    /* The world stream's own (worldstream/worldstream.h), with UPLOAD, BUFFER,
     * BAKE and FREE. */
    LEDGER_START,   /* a maker started or let go: 1 */
    LEDGER_PLACE,   /* the made region read into the next world: its units */
    LEDGER_COMMIT,  /* the next world made the world: 1 */
    LEDGER_PACKETS, /* packets held for it, run: packets */
    LEDGER_LAND,    /* a zone read onto its elements: its units (KB) */
    LEDGER_SHOW,    /* zones whose version changes in the picture: zones */
    /* The rest. */
    LEDGER_MAP,    /* a step of the world map's decode: 1 */
    LEDGER_REGION, /* a region of it decoded: 1 */
    LEDGER_MUSIC,  /* a step of a song's unpacking: 1 */
    LEDGER_JIT,    /* scripts written into the script store */
    LEDGER_REGION_FREE, /* a part of a region the world has left: its units */
    LEDGER_MAKER_FREE,  /* what made a whole window let go, a message to the workers: 1 */
    LEDGER_FREE,   /* its models freed: models */
    LEDGER_DROP,   /* models only a build read dropped: models */
    LEDGER_TRIM,   /* free chunks of the worlds' pool given back to malloc: chunks */
    LEDGER_KIND_COUNT,

    LEDGER_FIRST_LATE = LEDGER_UPLOAD
};

static inline char const*
LedgerKindId_Name(int kind)
{
    static char const* const names[LEDGER_KIND_COUNT] = {
        [LEDGER_SMALL] = "small",       [LEDGER_BODY] = "body",       [LEDGER_BIND] = "bind",
        [LEDGER_SOUND] = "sound",       [LEDGER_SAMPLE] = "sample",   [LEDGER_DECODE] = "decode",
        [LEDGER_SKELETAL] = "skeletal", [LEDGER_CONFIG] = "config",   [LEDGER_READ] = "read",
        [LEDGER_UNPACK] = "unpack",     [LEDGER_UPLOAD] = "upload",   [LEDGER_BUFFER] = "buffer",
        [LEDGER_BAKE] = "bake",         [LEDGER_SCAN] = "scan",       [LEDGER_FACES] = "faces",
        [LEDGER_BUILD] = "build",       [LEDGER_START] = "start",     [LEDGER_PLACE] = "place",
        [LEDGER_COMMIT] = "commit",     [LEDGER_PACKETS] = "packets", [LEDGER_LAND] = "land",
        [LEDGER_SHOW] = "show",         [LEDGER_MAP] = "map",         [LEDGER_REGION] = "region",
        [LEDGER_MUSIC] = "music",       [LEDGER_JIT] = "jit",         [LEDGER_REGION_FREE] = "region_free",
        [LEDGER_MAKER_FREE] = "maker_free",
        [LEDGER_FREE] = "free",
        [LEDGER_DROP] = "drop",
        [LEDGER_TRIM] = "trim",
    };
    return kind >= 0 && kind < LEDGER_KIND_COUNT ? names[kind] : "none";
}

#endif
