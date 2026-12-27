#ifndef RSCACHE_BUFFER_H
#define RSCACHE_BUFFER_H

#include <stdbool.h>
#include <stdint.h>

/** Wire type byte for an embedded params map entry (opcode 249). */
enum RSCache_ParamKind
{
    RSCACHE_PARAM_INT = 0,
    RSCACHE_PARAM_STRING = 1,
    /** Rev 237+: 8-byte value. Pre-237 caches never emit this. */
    RSCACHE_PARAM_LONG = 2,
};

struct RSCache_Params
{
    int* keys;
    void** values;
    /** Per-entry `enum RSCache_ParamKind`. Replaces the old bool is_string. */
    uint8_t* kinds;
    int count;
    int capacity;
};

/**
 * A cursor over a byte range, used for both decode ("g", get) and encode
 * ("p", put).
 *
 * Two ownership modes:
 *
 *  - **Borrowed** (`RSCache_BufferInit`, or a designated initialiser naming
 *    only data/size/position). `data` belongs to the caller, `size` is a hard
 *    capacity, and a write past it is a bug — the "p" functions assert. Every
 *    decoder and the whole net stack use this mode.
 *  - **Owned** (`RSCache_BufferInitAlloc`). `data` is heap memory belonging to
 *    the buffer and `size` is the current allocation, which grows on demand as
 *    "p" functions run. Release with `RSCache_BufferRelease`, or hand the bytes
 *    off with `RSCache_BufferDetach`.
 *
 * For an owned buffer `position` is the number of bytes written so far — the
 * payload length — and `size` is only the allocation. Do not copy an owned
 * buffer by value; the copy would alias the same allocation.
 */
struct RSCache_Buffer
{
    uint8_t* data;
    uint32_t size;
    uint32_t position;
    /* Trailing so existing `{ .data = .., .size = .., .position = .. }`
     * initialisers keep working and default to borrowed. */
    bool owns_data;
    /** Sticky short-read latch — see "Short reads" below. Trailing for the
     *  same reason as owns_data: every existing initialiser zeroes it. */
    bool short_read;
    /** Fits probe (RSCache_BufferInitProbe): writers note a value that does
     *  not fit in `unfit` instead of asserting. See "Writers" below. */
    bool probe;
    bool unfit;
};

/*
 * ## Short reads
 *
 * A decoder ("form") may read a record straight through and test once at the
 * end, instead of checking the cursor before every field:
 *
 *     int a = g1(buf); int b = g2_12(buf); char* s = gjstr(buf); ...
 *     if( RSCache_BufferShortRead(buf) ) { ...record was truncated... }
 *
 * When a read below needs more bytes than remain it returns 0 (a NUL-terminated
 * read returns what it found), does NOT advance `position`, never touches memory
 * at or past `data[size]`, and sets `short_read`. The latch is sticky: only
 * RSCache_BufferInit / RSCache_BufferInitAlloc / RSCache_BufferRelease /
 * RSCache_BufferDetach / RSCache_BufferClearShortRead clear it. Rewinding
 * `position` by hand does NOT clear it, and a buffer built field-by-field
 * (`buf.data = ..; buf.size = ..;`) without a designated initialiser has an
 * indeterminate latch until one of those runs. Values read after the latch
 * has been set are meaningless (the cursor did not move, so later reads see
 * shifted bytes); discard the record.
 *
 * These reads LATCH (names as in "The names say the bytes" below):
 *   g1 g1s g2_12 g2s_12 g3_123 g4_1234, g8_12345678 and g4f_1234 (via g4_1234),
 *   gvarint2 (end reached before the final group),
 *   gsmart2or4 gsmart2or4null gsmart1or2 gsmart1or2s,
 *   gsmart1or2extended (via gsmart1or2),
 *   gjstr / gstrnl (end reached with no terminator; the bytes found are still
 *   returned, allocated),
 *   gparams (the map runs out part way: the partial map is freed, count 0),
 *   and the RSCache_Buffer* functions behind those macros.
 *
 * Every bound test is `size - position >= n` behind `position <= size`, never
 * `position + n <= size`: the sum wraps for a cursor near UINT32_MAX, which is
 * where a negative offset stored in the u32 lands.
 *
 * Before the latch existed every read in that list already returned 0 without
 * advancing at the end, except the four smart readers (gsmart2or4,
 * gsmart2or4null, gsmart1or2s, gsmart1or2), which peeked `data[position]`
 * unchecked -- an out-of-bounds read. They now stop at the end like the rest,
 * and gsmart1or2s / gsmart1or2, whose two-byte form used to return g2_12's 0
 * minus the bias (-0xC000 / -0x8000) when one byte was left, return 0 there.
 * No other behaviour changed: the latch is written only on the failure path and
 * read by nobody but RSCache_BufferShortRead.
 *
 * These do NOT latch (unchanged behaviour):
 *   gsmart2or4_assert -- asserts `position < size` (then latches like
 *                        gsmart2or4 if the 2 or 4 bytes run out);
 *   gdata             -- asserts the whole span is present and fits `out`
 *                        (a negative length reads nothing);
 *   the `*_at(data, offset)` raw-pointer readers -- no buffer, no bounds.
 * A form that must read straight through checks RSCache_BufferRemaining before
 * those, or uses a latching read.
 */

/** True once any latching read ran past the end since the last clear. */
static inline bool
RSCache_BufferShortRead(const struct RSCache_Buffer* buffer)
{
    return buffer->short_read;
}

/** Reset the latch, e.g. before decoding the next record from the same buffer. */
static inline void
RSCache_BufferClearShortRead(struct RSCache_Buffer* buffer)
{
    buffer->short_read = false;
}

/** Borrowed mode: wrap caller memory. `size` is a hard capacity. */
void
RSCache_BufferInit(
    struct RSCache_Buffer* buffer,
    uint8_t* data,
    uint32_t size);

/** Owned mode: allocate `initial_capacity` bytes (0 picks a small default) that
 *  grow as needed. Returns false if the allocation failed, leaving the buffer
 *  zeroed. */
bool
RSCache_BufferInitAlloc(
    struct RSCache_Buffer* buffer,
    uint32_t initial_capacity);

/** Free an owned buffer's memory and zero it. No-op when borrowed. */
void
RSCache_BufferRelease(struct RSCache_Buffer* buffer);

/** Hand the owned allocation to the caller, who must free() it. Writes the
 *  payload length (i.e. `position`) to *out_size. The buffer is left zeroed.
 *  Returns NULL when the buffer is borrowed or empty. */
uint8_t*
RSCache_BufferDetach(
    struct RSCache_Buffer* buffer,
    uint32_t* out_size);

/** Make room for `extra` more bytes at `position`. Grows an owned buffer;
 *  for a borrowed one, just reports whether the room already exists. */
bool
RSCache_BufferEnsure(
    struct RSCache_Buffer* buffer,
    uint32_t extra);

/** Bytes written so far — the payload length of an encode. */
static inline uint32_t
RSCache_BufferLength(const struct RSCache_Buffer* buffer)
{
    return buffer->position;
}

/*
 * ## Writers
 *
 * Every fixed-width writer asserts that the value fits its width and
 * signedness; a value that does not would be cut to its low bits, silently
 * writing another number. Writing one is a caller bug: an encoder refuses a
 * record it cannot carry (its fits / encode_check) before it writes anything.
 *
 *   p1 [0, 255]            p1s [-128, 127]
 *   p2_12 [0, 65535]       p2s_12 [-32768, 32767]
 *   p3_123 [0, 0xFFFFFF]   p4 / p8 / pvarint2: any value (all bits are kept)
 *   psmart1or2 [0, 32767]  psmart1or2s [-16384, 16383]
 *   psmart2or4 [0, INT_MAX]  psmart2or4null -1 or [0, INT_MAX]
 *   psmart1or2extended [0, INT_MAX]
 *   p1_at / p2_12_at / psmart1or2s_at: as their buffer twins.
 *
 * The protocol transforms (p1_add128, p1_neg, p1_sub128, p2_21, p2_12_add128,
 * p2_21_add128, p4_4321 ...) keep Java's writeByte semantics: they mask, by
 * definition of the transform.
 *
 * An encoder learns whether a record fits by writing it once into a fits
 * probe: an owned, growing buffer whose writers record a value that does not
 * fit (RSCache_BufferUnfit) instead of asserting. RSCache_OpStreamEncode does
 * this for every opcode-stream form, so no value a form's put writes can
 * assert for a record its encode accepts.
 */

/** Owned mode (as RSCache_BufferInitAlloc) with the fits probe on. Release
 *  with RSCache_BufferRelease. */
bool
RSCache_BufferInitProbe(struct RSCache_Buffer* buffer);

/** True once a writer was handed a value its width cannot carry, in a probe. */
static inline bool
RSCache_BufferUnfit(const struct RSCache_Buffer* buffer)
{
    return buffer->unfit;
}

/** Bytes left to read before `size`. */
static inline uint32_t
RSCache_BufferRemaining(const struct RSCache_Buffer* buffer)
{
    return buffer->position >= buffer->size ? 0u : buffer->size - buffer->position;
}

/*
 * ## The names say the bytes
 *
 * The same scheme as 3rd/rsprot/src/rsprot_buf.h, and the same names wherever
 * rsprot has the encoding, so a cache form and a packet codec spell one wire
 * format one way. `g` reads ("get"), `p` writes ("put"), the digit after it is
 * the width, `s` means signed. Then the suffix states what goes on the wire:
 *
 * - Width 2, 3, 4 and 8: the value's bytes in wire order, 1 = most significant.
 *   `g2_12` is big-endian, `p2_21` little-endian, `p4_3412` swaps the halves.
 *   The cache format itself is big-endian throughout; the other orders exist
 *   for the game protocol (src/net/net_out.c carries this buffer).
 * - Width 1 has no order; its suffix is the transform the wire carries:
 *   `p1_add128` sends v + 128, `p1_neg` -v, `p1_sub128` 128 - v.
 * - Width 2 can be both: `p2_12_add128` sends [v >> 8, v + 128], `p2_21_add128`
 *   sends [v + 128, v >> 8] -- the + 128 is always on the low byte.
 * - IEEE: `g4f_1234` is a big-endian float (Java's readFloat).
 * - Smarts name their widths: `gsmart1or2` is 1 byte below 128 else 2 with the
 *   top bit set, `gsmart1or2s` its signed (-64 / -0xC000 biased) twin,
 *   `gsmart1or2extended` sums 32767 escapes; `gsmart2or4` is 2 bytes when the
 *   top bit is clear else 4 with it masked off, `gsmart2or4null` the same with
 *   the 2-byte 32767 meaning -1. `gvarint2` is LEB128 (7 bits a byte, low group
 *   first), rsprot's name for it.
 * - Strings: `gjstr` / `pjstr` end in 0x00, `gstrnl` / `pstrnl` in 0x0A (the
 *   pre-dat2 form). Unlike rsprot's, gjstr / gstrnl return a malloc'd copy.
 * - Blobs: `gdata` / `pdata`, forward. `_at` readers and writers take a raw
 *   pointer and an offset cursor instead of a buffer.
 * - The function behind each macro is "RSCache_Buffer" + the macro with its
 *   first letter upper-cased: g2_12 is RSCache_BufferG2_12, gsmart2or4null is
 *   RSCache_BufferGsmart2or4null, g1_at is RSCache_BufferG1_at.
 *
 * One encoding has two readers that differ only in what they do with an empty
 * buffer: `gsmart2or4` latches short_read like every other reader;
 * `gsmart2or4_assert` asserts there is a byte to peek. They are kept apart (and
 * the suffix says so) because merging them would change one call site's
 * behaviour or the other's.
 *
 * Every "g" has a "p" that is its exact inverse (gsmart2or4 and
 * gsmart2or4_assert share psmart2or4): p(g(x)) reproduces the bytes and g(p(v))
 * reproduces the value, over the value range the encoding can represent. The
 * one documented exception is the string pair -- see RSCache_BufferPjstr.
 * test/test_buffer_names.c checks every name against its bytes.
 *
 * BEGIN OLD-NAME TABLE (rename_buffer_names.py leaves this region alone)
 *
 * These names replaced the deob client's (`g2`, `g1b`, `gusmart`, ...), which
 * said nothing about the bytes. 3rd/rscache/tools/rename_buffer_names.py made
 * the change and is re-runnable on code still written with the old names. For
 * porting notes:
 *
 *   old macro              old function                                   new macro
 *   g1b / p1b              RSCache_BufferG1b / P1b                        g1s / p1s
 *   g2 / p2 / p2_be        RSCache_BufferG2 / P2                          g2_12 / p2_12
 *   g2b / p2b              RSCache_BufferG2b / P2b                        g2s_12 / p2s_12
 *   p2_le                  RSCache_BufferP2Le                             p2_21
 *   p2_be_add128           RSCache_BufferP2Be_add128                      p2_12_add128
 *   p2_le_add128           RSCache_BufferP2Le_add128                      p2_21_add128
 *   g3 / p3                RSCache_BufferG3 / P3                          g3_123 / p3_123
 *   g4 / p4 / p4_be        RSCache_BufferG4 / P4                          g4_1234 / p4_1234
 *   p4_le                  RSCache_BufferP4Le                             p4_4321
 *   g8 / p8                RSCache_BufferG8 / P8                          g8_12345678 / p8_12345678
 *   gf / pf                RSCache_BufferReadFloat / WriteFloat           g4f_1234 / p4f_1234
 *   gushortsmart           RSCache_BufferReadUnsignedShortSmart           gsmart1or2
 *   pushortsmart           RSCache_BufferWriteUnsignedShortSmart          psmart1or2
 *   gshortsmart            RSCache_BufferReadShortSmart                   gsmart1or2s
 *   pshortsmart            RSCache_BufferWriteShortSmart                  psmart1or2s
 *   guintsmartshortcompat  RSCache_BufferReadUnsignedIntSmartShortCompat  gsmart1or2extended
 *   puintsmartshortcompat  RSCache_BufferWriteUnsignedIntSmartShortCompat psmart1or2extended
 *   gvaruint               RSCache_BufferReadVarUInt                      gsmart2or4
 *   gusmart                RSCache_BufferReadUsmart                       gsmart2or4_assert
 *   pusmart                RSCache_BufferWriteUsmart                      psmart2or4
 *   gbigsmart              RSCache_BufferReadBigSmart                     gsmart2or4null
 *   pbigsmart              RSCache_BufferWriteBigSmart                    psmart2or4null
 *   gvarint2 / pvarint2    RSCache_BufferReadVarInt2 / WriteVarInt2       gvarint2 / pvarint2
 *   gcstring               RSCache_BufferReadStringNullTerminated         gjstr
 *   gstringnewline         RSCache_BufferReadStringNewlineTerminated      gstrnl
 *   pjstr(b, s, NULL)      RSCache_BufferPjstr(b, s, NULL)                pjstr(b, s)
 *   pjstr(b, s, NEWLINE)   RSCache_BufferPjstr(b, s, NEWLINE)             pstrnl(b, s)
 *   gparams / pparams      RSCache_BufferReadParams / WriteParams         gparams / pparams
 *   greadto                RSCache_BufferReadto                           gdata
 *   pbuf                   RSCache_BufferPwrite                           pdata
 *   g1at g2at g4at         RSCache_BufferG1At / G2At / G4At               g1_at g2_12_at g4_1234_at
 *   p1at p2at p4at         RSCache_BufferP1At / P2At / P4At               p1_at p2_12_at p4_1234_at
 *   gshortsmartat          RSCache_BufferReadShortSmartAt                 gsmart1or2s_at
 *   pshortsmartat          RSCache_BufferWriteShortSmartAt                psmart1or2s_at
 *   (unchanged: g1 p1 p1_add128 p1_neg p1_sub128 p4_3412 p4_2143)
 * END OLD-NAME TABLE
 */

int
RSCache_BufferG1(struct RSCache_Buffer* buffer);
void
RSCache_BufferP1(
    struct RSCache_Buffer* buffer,
    int value);
// signed
int8_t
RSCache_BufferG1s(struct RSCache_Buffer* buffer);
void
RSCache_BufferP1s(
    struct RSCache_Buffer* buffer,
    int value);
int
RSCache_BufferG2_12(struct RSCache_Buffer* buffer);
void
RSCache_BufferP2_12(
    struct RSCache_Buffer* buffer,
    int value);
// signed
int
RSCache_BufferG2s_12(struct RSCache_Buffer* buffer);
void
RSCache_BufferP2s_12(
    struct RSCache_Buffer* buffer,
    int value);
int
RSCache_BufferG3_123(struct RSCache_Buffer* buffer);
void
RSCache_BufferP3_123(
    struct RSCache_Buffer* buffer,
    int value);
int
RSCache_BufferG4_1234(struct RSCache_Buffer* buffer);
void
RSCache_BufferP4_1234(
    struct RSCache_Buffer* buffer,
    int value);

int64_t
RSCache_BufferG8_12345678(struct RSCache_Buffer* buffer);
void
RSCache_BufferP8_12345678(
    struct RSCache_Buffer* buffer,
    int64_t value);

/**
 * Read a big-endian IEEE 754 single-precision float.
 * Equivalent to Java's DataInputStream.readFloat / ByteBuffer.readFloat.
 */
float
RSCache_BufferG4f_1234(struct RSCache_Buffer* buffer);
void
RSCache_BufferP4f_1234(
    struct RSCache_Buffer* buffer,
    float value);

int
RSCache_BufferGsmart2or4_assert(struct RSCache_Buffer* buffer);
/** u16 when the value fits in 15 bits, else u32 with the top bit set. */
void
RSCache_BufferPsmart2or4(
    struct RSCache_Buffer* buffer,
    int value);

/**
 * RS2 build-669+ "varuint": a u16 when the top bit of the first byte is clear,
 * otherwise a u32 with that bit masked off.
 *
 * Distinct from RSCache_BufferGsmart2or4null, which is the same width rule with a
 * reserved 32767 meaning -1. Model ids in the 727-era npc/obj records use this
 * form, where 32767 is an ordinary id and must not become a sentinel.
 */
int
RSCache_BufferGsmart2or4(struct RSCache_Buffer* buffer);

int
RSCache_BufferGsmart2or4null(struct RSCache_Buffer* buffer);
/** -1 encodes as the reserved 2-byte 32767. */
void
RSCache_BufferPsmart2or4null(
    struct RSCache_Buffer* buffer,
    int value);

char*
RSCache_BufferGjstr(struct RSCache_Buffer* buffer);
char*
RSCache_BufferGstrnl(struct RSCache_Buffer* buffer);

int
RSCache_BufferGsmart1or2extended(struct RSCache_Buffer* buffer);
/** Emits as many 32767 escapes as the magnitude needs, then the remainder.
 *  A value that is an exact multiple of 32767 still needs the trailing
 *  remainder byte(s) or the reader would keep consuming. */
void
RSCache_BufferPsmart1or2extended(
    struct RSCache_Buffer* buffer,
    int value);

int
RSCache_BufferGsmart1or2s(struct RSCache_Buffer* buffer);
/** 1 byte over [-64, 63], else 2 bytes over [-16384, 16383]. */
void
RSCache_BufferPsmart1or2s(
    struct RSCache_Buffer* buffer,
    int value);

int
RSCache_BufferGsmart1or2(struct RSCache_Buffer* buffer);
/** 1 byte over [0, 127], else 2 bytes over [0, 32767]. */
void
RSCache_BufferPsmart1or2(
    struct RSCache_Buffer* buffer,
    int value);

/* LEB128 little-endian base-128 varint (`readVarInt2` in the reference client):
 * 7 data bits per byte, low byte first, high bit set means "more bytes follow".
 * Used by the DBTABLEINDEX (cache table 21) and DBROW tableId (config kind 38). */
int
RSCache_BufferGvarint2(struct RSCache_Buffer* buffer);
void
RSCache_BufferPvarint2(
    struct RSCache_Buffer* buffer,
    int value);

/**
 * How many bytes a param entry's key takes, which is a property of the FORM the
 * caller decodes with, never of the data: 3 in every Jagex layout, 4 in the
 * forms of a revision whose wide-id set includes `param` and in the server's
 * bodies (docs/PACK_REVCONFIG.md). The kind byte is the same in both.
 */
enum RSCache_ParamKey
{
    RSCACHE_PARAM_KEY_U24 = 3,
    RSCACHE_PARAM_KEY_U32 = 4,
};

void
RSCache_BufferGparams(
    struct RSCache_Buffer* buffer,
    struct RSCache_Params* params,
    enum RSCache_ParamKey key_width);
/**
 * Exactly the bytes `RSCache_BufferPparams` will write.
 *
 * Derived from the writer rather than guessed: the count byte, then per entry a
 * kind byte, the form's key (3 or 4 bytes) and a payload of 4 (int), 8 (long) or `strlen + 1`
 * (string). Types carrying params used to allow a flat constant instead — `inv`
 * reserved 4096 — which is a bound that does not depend on what it bounds and
 * silently truncates the first record that outgrows it.
 */
uint32_t
RSCache_BufferParamsBound(
    const struct RSCache_Params* params,
    enum RSCache_ParamKey key_width);

/** Inverse of RSCache_BufferGparams. Param order is preserved, so a decode
 *  followed by an encode reproduces the original bytes. */
/* With RSCACHE_PARAM_KEY_U24, a key outside 0..0xFFFFFF aborts (every build). */
void
RSCache_BufferPparams(
    struct RSCache_Buffer* buffer,
    const struct RSCache_Params* params,
    enum RSCache_ParamKey key_width);

int
RSCache_BufferGdata(
    struct RSCache_Buffer* buffer,
    char* out,
    int out_size,
    int len);

/**
 * pjstr writes `str` then 0x00 (dat2 and later); pstrnl writes `str` then 0x0A
 * (the older revs' newline-terminated string). A NULL `str` writes only the
 * terminator.
 *
 * Byte-transparent: both this writer and the matching readers
 * (`RSCache_BufferGjstr` /
 * `RSCache_BufferGstrnl`) treat cache strings as
 * windows-1252 wire bytes and pass them through unchanged. Decode then encode
 * reproduces every byte in 0x01..0xFF. Unicode is a consumer concern — use
 * `RSCache_Cp1252ToUtf8` / `RSCache_Utf8ToCp1252` when a real Unicode string is
 * needed (tools, logs, display outside the client's byte-indexed font).
 */
void
RSCache_BufferPjstr(
    struct RSCache_Buffer* buffer,
    const char* str);
void
RSCache_BufferPstrnl(
    struct RSCache_Buffer* buffer,
    const char* str);

/**
 * Convert a NUL-terminated windows-1252 string to UTF-8.
 *
 * Returns the UTF-8 byte length needed excluding the NUL. Always NUL-terminates
 * `dst` when `dst_size > 0` (truncating if necessary). The five bytes
 * windows-1252 leaves undefined (0x81, 0x8D, 0x8F, 0x90, 0x9D) map to the C1
 * controls U+0081..U+009D so this and `RSCache_Utf8ToCp1252` form a bijection
 * over all 256 byte values.
 */
int
RSCache_Cp1252ToUtf8(
    const char* src,
    char* dst,
    int dst_size);

/**
 * Convert a NUL-terminated UTF-8 string to windows-1252.
 *
 * Returns the cp1252 byte length needed excluding the NUL. Always NUL-terminates
 * `dst` when `dst_size > 0`. Codepoints that windows-1252 cannot represent (and
 * malformed UTF-8) become `'?'`.
 */
int
RSCache_Utf8ToCp1252(
    const char* src,
    char* dst,
    int dst_size);

void
RSCache_BufferPdata(
    struct RSCache_Buffer* buffer,
    const uint8_t* data,
    int data_size);

/* Raw-pointer + offset readers (for multi-cursor decode, e.g. model format) */
int
RSCache_BufferG1_at(
    const uint8_t* data,
    int* offset);
int
RSCache_BufferG2_12_at(
    const uint8_t* data,
    int* offset);
int
RSCache_BufferG4_1234_at(
    const uint8_t* data,
    int* offset);
int
RSCache_BufferGsmart1or2s_at(
    const uint8_t* data,
    int* offset);

/* Raw-pointer + offset writers. Mirror the "At" readers for multi-cursor
 * encode; the caller owns the bounds check. */
void
RSCache_BufferP1_at(
    uint8_t* data,
    int* offset,
    int value);
void
RSCache_BufferP2_12_at(
    uint8_t* data,
    int* offset,
    int value);
void
RSCache_BufferP4_1234_at(
    uint8_t* data,
    int* offset,
    int value);
void
RSCache_BufferPsmart1or2s_at(
    uint8_t* data,
    int* offset,
    int value);

/* ------------------------------------------------------------------ */
/* Alternate byte orders, for the game protocol                        */
/* ------------------------------------------------------------------ */

/*
 * The cache format only ever writes big-endian, so these had no reason to exist
 * here -- and `src/net/net_out.c` grew its own ten (`out_p1_alt1` ... `out_p8`)
 * because the game protocol needs them and this buffer is what the outbound
 * path carries. See `docs/archive/2026-08/BUFFER_ACCESSOR_AUDIT.md`. Named by their bytes, as
 * "The names say the bytes" above describes.
 *
 * `static inline` rather than entries in rsbuffer.c: they are two lines each
 * over P1, and a caller that inlines them emits the same code the hand-written
 * copies did.
 */

static inline void
RSCache_BufferP1_add128(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (v + 128) & 0xff);
}

static inline void
RSCache_BufferP1_neg(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (-v) & 0xff);
}

static inline void
RSCache_BufferP1_sub128(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (128 - v) & 0xff);
}

static inline void
RSCache_BufferP2_21(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, v & 0xff);
    RSCache_BufferP1(b, (v >> 8) & 0xff);
}

static inline void
RSCache_BufferP2_12_add128(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (v >> 8) & 0xff);
    RSCache_BufferP1(b, (v + 128) & 0xff);
}

static inline void
RSCache_BufferP2_21_add128(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (v + 128) & 0xff);
    RSCache_BufferP1(b, (v >> 8) & 0xff);
}

static inline void
RSCache_BufferP4_4321(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, v & 0xff);
    RSCache_BufferP1(b, (v >> 8) & 0xff);
    RSCache_BufferP1(b, (v >> 16) & 0xff);
    RSCache_BufferP1(b, (v >> 24) & 0xff);
}

static inline void
RSCache_BufferP4_3412(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (v >> 8) & 0xff);
    RSCache_BufferP1(b, v & 0xff);
    RSCache_BufferP1(b, (v >> 24) & 0xff);
    RSCache_BufferP1(b, (v >> 16) & 0xff);
}

static inline void
RSCache_BufferP4_2143(struct RSCache_Buffer* b, int v)
{
    RSCache_BufferP1(b, (v >> 16) & 0xff);
    RSCache_BufferP1(b, (v >> 24) & 0xff);
    RSCache_BufferP1(b, v & 0xff);
    RSCache_BufferP1(b, (v >> 8) & 0xff);
}

#define p1_add128(buffer, value) RSCache_BufferP1_add128(buffer, value)
#define p1_neg(buffer, value) RSCache_BufferP1_neg(buffer, value)
#define p1_sub128(buffer, value) RSCache_BufferP1_sub128(buffer, value)
#define p2_21(buffer, value) RSCache_BufferP2_21(buffer, value)
#define p2_12_add128(buffer, value) RSCache_BufferP2_12_add128(buffer, value)
#define p2_21_add128(buffer, value) RSCache_BufferP2_21_add128(buffer, value)
#define p4_4321(buffer, value) RSCache_BufferP4_4321(buffer, value)
#define p4_3412(buffer, value) RSCache_BufferP4_3412(buffer, value)
#define p4_2143(buffer, value) RSCache_BufferP4_2143(buffer, value)

#define g1(buffer) RSCache_BufferG1(buffer)
#define g1s(buffer) RSCache_BufferG1s(buffer)
#define p1(buffer, value) RSCache_BufferP1(buffer, value)
#define p1s(buffer, value) RSCache_BufferP1s(buffer, value)

#define g2_12(buffer) RSCache_BufferG2_12(buffer)
#define g2s_12(buffer) RSCache_BufferG2s_12(buffer)
#define p2_12(buffer, value) RSCache_BufferP2_12(buffer, value)
#define p2s_12(buffer, value) RSCache_BufferP2s_12(buffer, value)

#define g3_123(buffer) RSCache_BufferG3_123(buffer)
#define p3_123(buffer, value) RSCache_BufferP3_123(buffer, value)
#define g4_1234(buffer) RSCache_BufferG4_1234(buffer)
#define p4_1234(buffer, value) RSCache_BufferP4_1234(buffer, value)
#define g8_12345678(buffer) RSCache_BufferG8_12345678(buffer)
#define p8_12345678(buffer, value) RSCache_BufferP8_12345678(buffer, value)
#define g4f_1234(buffer) RSCache_BufferG4f_1234(buffer)
#define p4f_1234(buffer, value) RSCache_BufferP4f_1234(buffer, value)
#define gsmart2or4_assert(buffer) RSCache_BufferGsmart2or4_assert(buffer)
#define psmart2or4(buffer, value) RSCache_BufferPsmart2or4(buffer, value)
#define gsmart2or4(buffer) RSCache_BufferGsmart2or4(buffer)
#define gsmart2or4null(buffer) RSCache_BufferGsmart2or4null(buffer)
#define psmart2or4null(buffer, value) RSCache_BufferPsmart2or4null(buffer, value)
#define gsmart1or2(buffer) RSCache_BufferGsmart1or2(buffer)
#define psmart1or2(buffer, value) RSCache_BufferPsmart1or2(buffer, value)
#define gsmart1or2s(buffer) RSCache_BufferGsmart1or2s(buffer)
#define psmart1or2s(buffer, value) RSCache_BufferPsmart1or2s(buffer, value)
#define gsmart1or2extended(buffer) RSCache_BufferGsmart1or2extended(buffer)
#define psmart1or2extended(buffer, value) RSCache_BufferPsmart1or2extended(buffer, value)
#define gvarint2(buffer) RSCache_BufferGvarint2(buffer)
#define pvarint2(buffer, value) RSCache_BufferPvarint2(buffer, value)

#define gjstr(buffer) RSCache_BufferGjstr(buffer)
#define gstrnl(buffer) RSCache_BufferGstrnl(buffer)
#define pjstr(buffer, str) RSCache_BufferPjstr(buffer, str)
#define pstrnl(buffer, str) RSCache_BufferPstrnl(buffer, str)

#define gparams(buffer, params, key_width) RSCache_BufferGparams(buffer, params, key_width)
#define pparams(buffer, params, key_width) RSCache_BufferPparams(buffer, params, key_width)
#define gdata(buffer, out, out_size, len) RSCache_BufferGdata(buffer, out, out_size, len)
#define pdata(buffer, data, data_size) RSCache_BufferPdata(buffer, data, data_size)

#define g1_at(data, offset) RSCache_BufferG1_at(data, offset)
#define g2_12_at(data, offset) RSCache_BufferG2_12_at(data, offset)
#define g4_1234_at(data, offset) RSCache_BufferG4_1234_at(data, offset)
#define gsmart1or2s_at(data, offset) RSCache_BufferGsmart1or2s_at(data, offset)
#define p1_at(data, offset, value) RSCache_BufferP1_at(data, offset, value)
#define p2_12_at(data, offset, value) RSCache_BufferP2_12_at(data, offset, value)
#define p4_1234_at(data, offset, value) RSCache_BufferP4_1234_at(data, offset, value)
#define psmart1or2s_at(data, offset, value) RSCache_BufferPsmart1or2s_at(data, offset, value)

#endif
