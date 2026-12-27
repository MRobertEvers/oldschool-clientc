#ifndef COOP_PARCEL_H
#define COOP_PARCEL_H

/*
 * PARCEL: one block of memory that can be read anywhere it is copied to. A
 * pointer inside it is an offset from its start. It is written by whoever made
 * it, then handed over and never written again.
 *
 * It is sized before it is made: a layout adds up what it will hold and says
 * where each piece goes, so nothing grows and nothing is moved.
 *
 *   struct CoopLayout layout = { 0 };
 *   CoopOffset head = CoopLayout_Add(&layout, sizeof(struct Head));
 *   CoopOffset text = CoopLayout_Add(&layout, text_size);
 *   struct CoopParcel* parcel = CoopParcel_New(&layout);
 *
 * One thread holds a parcel at a time. On that thread it may have several
 * holders (CoopParcel_Hold); only one with a single holder may cross to
 * another thread, and only one that nothing is lent to.
 *
 * Uses: mem.
 */

#include <stddef.h>
#include <stdint.h>

typedef uint32_t CoopOffset;

/* Memory outside a parcel that is part of what it says, and goes when it does:
 * it is lent, not copied in. A parcel with some stays on its thread. The same
 * size on every machine, as the parcel's own header is. */
struct CoopLent
{
    union
    {
        void* memory;
        uint64_t memory_space;
    };
    union
    {
        /* NULL: nothing is lent. */
        void (*free)(void* memory);
        uint64_t free_space;
    };
    uint64_t bytes;
};

struct CoopParcel
{
    /* In all, this header included, what is lent not. */
    uint32_t size;
    uint32_t holders;
    struct CoopLent lent;
};

/* Something made of a parcel's bytes and of nothing else -- a table parsed from
 * them -- that is kept beside them and freed with them. Empty: `value` NULL. */
struct CoopKept
{
    void* value;
    size_t bytes;
    void (*free)(void* value);
};

/* Room in front of every parcel for whoever carries it to another thread to
 * write its own header, so that a parcel is carried without being copied. */
#define COOP_PARCEL_HEADROOM 96u

struct CoopLayout
{
    uint32_t size;
};

/* Where the next `bytes` go, 8-aligned. The first is the root. */
CoopOffset
CoopLayout_Add(
    struct CoopLayout* layout,
    size_t bytes);

/* Not zeroed, but for the last piece's rounding: what is not written holds
 * whatever was there. */
struct CoopParcel*
CoopParcel_New(struct CoopLayout const* layout);

/* Copy `bytes` in at `at`, and zero up to the next piece. */
void
CoopParcel_Write(
    struct CoopParcel* parcel,
    CoopOffset at,
    void const* from,
    size_t bytes);

/* `memory`, of `bytes`, is freed with `parcel`. */
void
CoopParcel_Lend(
    struct CoopParcel* parcel,
    void* memory,
    size_t bytes,
    void (*free)(void* memory));

/* A copy with one holder, of one that nothing is lent to. */
struct CoopParcel*
CoopParcel_Copy(struct CoopParcel const* parcel);

/* One more holder; returns `parcel`. */
struct CoopParcel*
CoopParcel_Hold(struct CoopParcel* parcel);

/* One holder fewer; the last one frees it. Accepts NULL. */
void
CoopParcel_Free(struct CoopParcel* parcel);

/* The parcel as a block to post, its headroom first: `*bytes` in all. For one
 * with a single holder, who gives it up. */
void*
CoopParcel_ToBlock(
    struct CoopParcel* parcel,
    size_t* bytes);

/* A block that arrived, as the parcel in it. */
struct CoopParcel*
CoopParcel_FromBlock(
    void* block,
    size_t bytes);

#define COOP_PARCEL_AT(parcel, at, type) ((type*)((char*)(parcel) + (at)))
#define COOP_PARCEL_ROOT(parcel, type) COOP_PARCEL_AT(parcel, sizeof(struct CoopParcel), type)
/* The same, of a parcel that is only read. */
#define COOP_PARCEL_READ_AT(parcel, at, type) ((type const*)((char const*)(parcel) + (at)))
#define COOP_PARCEL_READ_ROOT(parcel, type) COOP_PARCEL_READ_AT(parcel, sizeof(struct CoopParcel), type)

#endif
