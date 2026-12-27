#ifndef LEDGER_KINDS_H
#define LEDGER_KINDS_H

/*
 * THE KINDS OF SLICED WORK this client asks its frame ledger for (ledger.h),
 * and what one unit's AMOUNT counts. A kind's cost is learned per amount, so
 * units of one kind must cost about the same per amount: a new sort of work is
 * a new row here, never a second meaning of an old one.
 *
 * What runs before what is the order in which the frame asks (the host's
 * sliced step, main/main_slice.c), not the order of this list.
 */
enum LedgerKindId
{
    /* Small work something is about to be heard or seen for: a sound's render
     * and decode, an icon, a continuation. The only kinds that may run before
     * the picture (LedgerKind::late is off). */
    LEDGER_SMALL = 0, /* a task's step whose kind is not said: 1 */
    LEDGER_SOUND,     /* a sound rendered or a sample decoded: 1 step of it */
    LEDGER_READ,      /* cache reads answered on this thread: KB as stored, at least 1 */
    /* The picture's own: zones sent to the GPU. */
    LEDGER_UPLOAD, /* bytes into a GPU buffer: KB */
    LEDGER_BUFFER, /* a GPU buffer made: 1 */
    LEDGER_BAKE,   /* static world baked: vertices */
    /* The next world. */
    LEDGER_PART,  /* elements read out of a worker's reply */
    LEDGER_SCENE, /* a step of the reply's scene half: 1 */
    LEDGER_BUILD, /* the inline builder's unit: 1 */
    LEDGER_FEED,  /* zone records handed to the renderer */
    /* The rest. */
    LEDGER_MAP,    /* the world map's decode: 1 step of it */
    LEDGER_MUSIC,  /* a song unpacked, its samples decoded: 1 step of it */
    LEDGER_CONFIG, /* config records decoded ahead of their use */
    LEDGER_FREE,   /* a swapped-out scene's models freed: models */
    LEDGER_KIND_COUNT
};

#endif
