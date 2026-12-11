#ifndef RSPROT_EXEC_H
#define RSPROT_EXEC_H

/*
 * rsprot_exec — the vocabulary a packet codec speaks.
 *
 * **This header declares; it does not implement.** The implementation lives on
 * the server project side (`src/net/exec/pkt_exec.c`). That split is the point:
 * `3rd/rsprot` states *what the bytes are* — one file per packet, every layout
 * version colocated — and the project that links it decides *what to do about
 * them*. A library that also owned the doing would have to know about game
 * ticks, arenas and Tasks, none of which are protocol.
 *
 * ## What a codec is
 *
 * An ordinary C function that names its fields in order and does not know which
 * direction it is running in:
 *
 *     void
 *     packet_if_opensub_v13_out(RsprotExec* x, MsgIfOpenSub* m)
 *     {
 *         RSPROT_U2_21_ADD128(x, m->interface_id);
 *         RSPROT_COM_2143(x, m->dest_uid);
 *         RSPROT_U1(x, m->type);
 *     }
 *
 * The same function encodes, decodes, describes itself and fills itself. So the
 * server's writer and the client's reader are literally one function and cannot
 * drift — which is the failure this exists to remove:
 * `docs/RSPROT_OSRS239_PORT.md` §5a records three of the first six
 * hand-transcribed writers being wrong, caught only by someone checking bytes.
 *
 * The names say the bytes. Digits are the value's bytes in wire order, 1 = most
 * significant: `RSPROT_U2_21` is little-endian, `RSPROT_U4_3412` swaps the
 * halves. Width 1 has no order, so its name is the transform (`U1_ADD128`,
 * `U1_NEG`, `U1_SUB128`), and width 2 can carry both (`U2_12_ADD128`: high byte,
 * then the low byte + 128). `rsprot_buf.h` has the table, with the Kotlin `Alt`
 * each name replaces.
 *
 * ## The one rule
 *
 * **A codec may branch only on a field it has already transferred.**
 *
 * Decoding learns values in wire order, so a predicate over a field that has
 * not been read yet works while encoding and reads uninitialised memory while
 * decoding — a packet that encodes correctly and decodes garbage, with nothing
 * wrong at the frame level. Use `RSPROT_BRANCH`, which enforces it.
 *
 * Native `if`/`for`/`switch` are otherwise fully available and are the reason
 * this is C functions rather than a bytecode: a tagged-union payload is a
 * `switch`, and that construct is what blocks most of the code generator's
 * current skips.
 *
 * ## Four directions
 *
 *   RSPROT_ENCODE     fields -> bytes
 *   RSPROT_DECODE     bytes  -> fields
 *   RSPROT_DESCRIBE   records the field list; moves no bytes
 *   RSPROT_FILL       deterministic in-range values into every field
 *
 * The last two are what a data-driven design would have got for free by being
 * data, and are why this one does not need to be. DESCRIBE makes a codec emit
 * its own schema — a field-by-field trace beside the hex, and a diff of one
 * packet across two versions. FILL is the front half of the round-trip test, so
 * there is no per-packet test code to write or to forget.
 *
 * ## Strings borrow
 *
 * Decoding hands back a pointer into the payload, valid only while the buffer
 * is — `rsprot_buf.h`'s stated contract ("a copy per string per tick is a cost
 * with no payer"). A caller that stores a string copies it.
 */

#include "../src/rsprot_buf.h"
#include "rsprot_rev.h"

#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Primitives                                                          */
/* ------------------------------------------------------------------ */

/*
 * The scalar wire vocabulary, as one list: X(NAME, lower, bits, signed).
 *
 * `bits` is the value width the encoding preserves, which is what FILL masks to
 * so a generated value survives its own round trip.
 *
 * **This set is measured, not aspirational.** It is every `buffer.p*`/`g*` call
 * appearing in RSProt's complete revision-239 desktop encoder and decoder set —
 * all 194 encoders and 95 decoders, not just the ones that generate cleanly
 * today. Notably absent because nothing at 239 calls them: `pSmart1or2extended`,
 * `pMidiVarLen`, `pType`. Adding a row when a revision needs one is two lines;
 * a row nobody calls is a row nobody has checked.
 *
 * Also absent, and deliberately: `pModel`, `pIdentKit`, `pRecolour`, `pFlag`,
 * `pBodyType` and friends. Those are not buffer primitives — they are helper
 * methods on RSProt's appearance encoder, and they belong to the appearance
 * *stream reader* rather than here. Their absence from this list is what says
 * the packet/stream split falls where RSProt already put it.
 */
#define RSPROT_PRIM_LIST(X)                                                                        \
    X(U1, u1, 8, 0)                                                                                \
    X(U1_ADD128, u1_add128, 8, 0)                                                                      \
    X(U1_NEG, u1_neg, 8, 0)                                                                      \
    X(U1_SUB128, u1_sub128, 8, 0)                                                                      \
    X(I1, i1, 8, 1)                                                                                \
    X(U2_12, u2_12, 16, 0)                                                                               \
    X(U2_21, u2_21, 16, 0)                                                                     \
    X(U2_12_ADD128, u2_12_add128, 16, 0)                                                                     \
    X(U2_21_ADD128, u2_21_add128, 16, 0)                                                                     \
    X(I2_12, i2_12, 16, 1)                                                                               \
    X(U3_123, u3_123, 24, 0)                                                                               \
    X(U3_321, u3_321, 24, 0)                                                                     \
    X(U3_132, u3_132, 24, 0)                                                                     \
    X(U3_213, u3_213, 24, 0)                                                                     \
    X(U4_1234, u4_1234, 32, 1)                                                                               \
    X(U4_4321, u4_4321, 32, 1)                                                                     \
    X(U4_3412, u4_3412, 32, 1)                                                                     \
    X(U4_2143, u4_2143, 32, 1)                                                                     \
    /* A packed (interface << 16) | child uid. Byte-identical to U4 by                             \
     * construction — RSProt's pCombinedId IS p4 — but a distinct row so a                         \
     * DESCRIBE dump says which of the two a field is. Not cosmetic: rev 230                       \
     * addresses a component with a bare 2-byte id and 239 with this, and the                      \
     * inbound translation this design replaces truncates one to the other. */                     \
    X(COM_1234, com_1234, 32, 1)                                                                             \
    X(COM_4321, com_4321, 32, 1)                                                                   \
    X(COM_3412, com_3412, 32, 1)                                                                   \
    X(COM_2143, com_2143, 32, 1)                                                                   \
    /* Variable width. SMART is 1 byte over [0,127] and 2 over [0,32767];                          \
     * SMARTNULL adds a -1 encoding; SMART2OR4NULL is the wide form. FILL                          \
     * respects those ranges — the buffer latches a range error rather than                        \
     * truncating out of them. */                                                                  \
    X(SMART, smart, 15, 0)                                                                         \
    X(SMARTNULL, smartnull, 14, 0)                                                                 \
    X(SMART2OR4NULL, smart2or4null, 14, 0)                                                         \
    X(VARINT2, varint2, 20, 0)                                                                     \
    X(VARINT2S, varint2s, 20, 1)                                                                   \
    /* One byte, 0 or 1. */                                                                        \
    X(BOOL, boolean, 1, 0)

typedef enum RsprotPrim
{
#define RSPROT_PRIM_ENUM(NAME, lower, bits, sign) RSPROT_PRIM_##NAME,
    RSPROT_PRIM_LIST(RSPROT_PRIM_ENUM)
#undef RSPROT_PRIM_ENUM
        RSPROT_PRIM_COUNT
} RsprotPrim;

/** "u2_12_add128" etc., for traces and schema dumps. NULL on a bad index. */
const char *rsprot_prim_name(RsprotPrim prim);

/** Bytes this primitive always occupies, or 0 when the width depends on the
 *  value (the smart/varint forms). */
int rsprot_prim_width(RsprotPrim prim);

/* ------------------------------------------------------------------ */
/* Strings and blobs                                                   */
/* ------------------------------------------------------------------ */

typedef enum RsprotStrKind
{
    /** pjstr / gjstr — NUL-terminated. */
    RSPROT_STR_PLAIN = 0,
    /** pjstrnull / gjstrnull — a lone 0 byte means "absent", not "empty". */
    RSPROT_STR_NULLABLE,
    /** pjstr2 / gjstr2 — a leading 0 byte, then the string. */
    RSPROT_STR_PREFIXED
} RsprotStrKind;

typedef enum RsprotDataOrder
{
    RSPROT_DATA_PLAIN = 0,
    RSPROT_DATA_REV,
    RSPROT_DATA_ADD128
} RsprotDataOrder;

/* ------------------------------------------------------------------ */
/* Direction and schema                                                */
/* ------------------------------------------------------------------ */

typedef enum RsprotExecDir
{
    RSPROT_ENCODE = 0,
    RSPROT_DECODE,
    RSPROT_DESCRIBE,
    RSPROT_FILL
} RsprotExecDir;

typedef enum RsprotFieldKind
{
    RSPROT_FIELD_PRIM = 0,
    RSPROT_FIELD_BITS,
    RSPROT_FIELD_STR,
    RSPROT_FIELD_DATA
} RsprotFieldKind;

typedef struct RsprotField
{
    const char *name;
    RsprotFieldKind kind;
    RsprotPrim prim; /* RSPROT_FIELD_PRIM only */
    /**
     * Byte offset from the start of the payload, or **-1 when unknown** —
     * inside a bit section, at a variable-width field, or anywhere after one.
     * Unknown rather than approximate: an offset that is merely plausible is a
     * number someone would later trust.
     */
    int offset;
    int bit_width; /* RSPROT_FIELD_BITS only */
} RsprotField;

#define RSPROT_SCHEMA_MAX 192

/**
 * What a codec says about itself under RSPROT_DESCRIBE.
 *
 * `truncated` rather than a silent stop: a schema that quietly ended early
 * would read as a shorter packet, which is the class of lie this whole design
 * removes.
 */
typedef struct RsprotSchema
{
    RsprotField fields[RSPROT_SCHEMA_MAX];
    int count;
    int truncated;
} RsprotSchema;

/* ------------------------------------------------------------------ */
/* The executor                                                        */
/* ------------------------------------------------------------------ */

typedef struct RsprotExec
{
    RsprotExecDir dir;

    /** ENCODE/DECODE only; NULL in DESCRIBE and FILL. */
    RsprotBuf *buf;

    /** DESCRIBE only. */
    RsprotSchema *schema;

    /**
     * Sticky failure. Set by an out-of-range count, a malformed string, or the
     * branch rule. Never cleared by a later successful call — a codec that went
     * wrong halfway has produced a wrong packet whatever it does after.
     */
    int error;
    /** First error's reason. NULL until `error` is set. */
    const char *error_reason;

    /** FILL: LCG state, seeded so a failing case is reproducible from its seed
     *  alone. */
    uint32_t rng;

    /** DESCRIBE: fields transferred so far, so the branch rule can tell whether
     *  a codec had any business consulting one. */
    int transferred;

    /** DECODE, optional (rsprot_exec_trace): every value read, as read. */
    struct RsprotTrace *trace;
} RsprotExec;

/*
 * A decode's trace: each value the codec read, in wire order, AS READ -- the raw
 * value before an offset (RSPROT_XFORM) or a clamp, which is what a reader
 * calling JagByteBuf's own g* would have got -- under the codec's name for its
 * field (`m->interface_id`, `elem->value`, `m->members[k].rank`). Every entry
 * starts u8 tag, u8 name length, the name; then:
 *
 *   RSPROT_TRACE_PRIM  u8 RsprotPrim, i32 value (BE)
 *   RSPROT_TRACE_LONG  i64 value (BE)
 *   RSPROT_TRACE_STR   u8 RsprotStrKind, i32 length (-1: null), bytes
 *   RSPROT_TRACE_DATA  i32 length, bytes (as on the wire)
 *   RSPROT_TRACE_BITS  u8 width, i32 value
 *
 * What it is for: a host in another language (rsprox-c's Kotlin) decodes with
 * the C codecs and builds its own models from the values by field name, so the
 * wire -- every revision's layout -- is read in exactly one place.
 */
enum
{
    RSPROT_TRACE_PRIM = 1,
    RSPROT_TRACE_LONG,
    RSPROT_TRACE_STR,
    RSPROT_TRACE_DATA,
    RSPROT_TRACE_BITS,
};

typedef struct RsprotTrace
{
    uint8_t *out;
    int32_t cap;
    int32_t len;
    /** An entry did not fit; the decode carried on, the trace is incomplete. */
    int overflow;
    /** rsprot_exec_trace_final: each field's decoded value, not as read. */
    int final;
    /* final: the CLAMP source an escape read completes, and where its value is. */
    const int32_t *clamp_src;
    int32_t clamp_at;
} RsprotTrace;

/** Record `x`'s reads into `trace` (after rsprot_exec_decode). */
void rsprot_exec_trace(RsprotExec *x, RsprotTrace *trace);

/*
 * The same trace, of each field's DECODED value -- what the message struct holds
 * once the codec returns -- so a host builds its model from the fields without
 * knowing how the wire carried them:
 *
 *   - RSPROT_XFORM's entry is the field (the wire value less the offset);
 *   - RSPROT_CLAMP's entry is its source, under the source's name, with the full
 *     value: the escape field that follows at the cap completes that entry
 *     instead of adding one;
 *   - RSPROT_CONST has no entry: it is the layout's, not the message's.
 */
void rsprot_exec_trace_final(RsprotExec *x, RsprotTrace *trace);

/** The shape every generated codec has. `msg` is that packet's message struct. */
typedef void (*RsprotCodecFn)(RsprotExec *x, void *msg);

/* --- lifecycle (implemented by the host project) ------------------------ */

void rsprot_exec_encode(RsprotExec *x, RsprotBuf *buf);
void rsprot_exec_decode(RsprotExec *x, RsprotBuf *buf);
void rsprot_exec_describe(RsprotExec *x, RsprotSchema *schema);
void rsprot_exec_fill(RsprotExec *x, uint32_t seed);

static inline int rsprot_exec_ok(const RsprotExec *x) { return x->error == 0; }

/** Latch a failure from inside a codec — a discriminator with no case, a field
 *  this version cannot represent. Keeps the first reason. */
void rsprot_exec_fail(RsprotExec *x, const char *reason);

/* --- transfer ------------------------------------------------------------ */

/*
 * Codecs call the RSPROT_* macros, never these directly. The macro supplies the
 * field's source-level name from `#field`, so DESCRIBE and the trace report
 * real names with no separate field-name table to fall out of step.
 */

void rsprot_x(RsprotExec *x, RsprotPrim prim, int32_t *value, const char *name);
void rsprot_x8(RsprotExec *x, int64_t *value, const char *name);
void rsprot_xstr(RsprotExec *x, const char **value, RsprotStrKind kind, const char *name);
void rsprot_xdata(
    RsprotExec *x, const uint8_t **value, int32_t length, RsprotDataOrder order, const char *name);

/**
 * A field whose value the layout FIXES — a format byte, a reserved zero, a
 * discriminator a version pins to one value.
 *
 * RSProt spells these as a literal argument (`buffer.p1(1)`), which has no
 * field behind it and so nothing for the decode direction to read into. A
 * generated codec cannot express it with `rsprot_x`, and the two obvious
 * workarounds are both wrong: giving it a struct field lets a caller set it to
 * something the layout does not allow, and skipping it on decode silently
 * accepts a payload that says something else.
 *
 * So it is its own operation, with a direction-dependent meaning that is the
 * honest one in each case:
 *
 *   ENCODE    writes `value`
 *   DECODE    reads, and FAILS the exec if the byte is not `value` — a wire
 *             that disagrees about a format byte is a framing error, and
 *             finding out here beats finding out five fields later
 *   DESCRIBE  records the field with its fixed value
 *   FILL      moves the cursor; there is nothing to randomise
 */
void rsprot_xconst(RsprotExec *x, RsprotPrim prim, int32_t value, const char *name);

/**
 * A field the wire carries with an INVERTIBLE offset applied.
 *
 * RSProt writes `getId(obj) + 1` and `key.toInt() - 1`: the field and the wire
 * value differ by a constant, usually because 0 is reserved as "absent". That
 * is not a computed expression in the sense that refuses generation — the
 * inverse is exact, so both directions are well defined:
 *
 *   ENCODE    writes `*value + delta`
 *   DECODE    reads, then stores `read - delta`
 *   DESCRIBE  records the field and its offset
 *   FILL      picks a value that survives the round trip in `prim`'s range
 *
 * Only offsets. A clamp (`coerceAtMost`) is NOT invertible and must not be
 * routed here — the layout that clamps also carries an escape field holding
 * the real value, and that is an ordinary conditional on a transferred field.
 * Conflating the two would silently cap a stack size at 255.
 */
void rsprot_xform_add(
    RsprotExec *x, RsprotPrim prim, int32_t *value, int32_t delta, const char *name);

/**
 * A field whose ENCODE value is derived from another field, and whose DECODE
 * value is kept as read.
 *
 * The inventory packets write `count.coerceAtMost(0xFF)` and then, when that
 * saturates, the real count in four more bytes. The one-byte field is not
 * independent — a caller must not be able to set it inconsistently — but it is
 * also not recoverable from the wire alone, so it lives in the struct and is
 * recomputed on the way out.
 *
 *   ENCODE    writes `min(*source, cap)`, and stores that in `*value` too so a
 *             following branch on `*value` sees what went on the wire
 *   DECODE    reads into `*value`; `*source` is filled by the escape field, or
 *             by `*value` when the escape is absent
 *   FILL      sets both consistently
 */
void rsprot_xclamp(
    RsprotExec *x, RsprotPrim prim, int32_t *value, int32_t *source, int32_t cap,
    const char *name, const char *source_name);

/**
 * Loop condition for an array the wire carries with NO count.
 *
 * Some trailing arrays are delimited by the payload itself: the reader consumes
 * elements until the bytes run out. That is only decodable because the length
 * came from the frame, and it is the one place where the two directions
 * genuinely disagree about what bounds the loop — encoding knows the count,
 * decoding discovers it.
 *
 * Rather than emit two different loops (which would put direction-dependent
 * control flow in a codec, the thing this design forbids), both run:
 *
 *     for (int32_t i = 0; RSPROT_MORE(x, m->entries_count, i, CAP); i++) { ... }
 *
 * and this decides:
 *
 *   ENCODE / FILL   i < *count          -- the caller's count drives it
 *   DECODE          bytes remain, and i < cap; on the final call it WRITES
 *                   `*count = i`, so the caller learns how many arrived
 *   DESCRIBE        one element, so a schema dump shows the element's shape
 *                   without pretending to know a length
 *
 * `cap` is not optional. An unbounded loop over a length an attacker controls
 * is exactly what `rsprot_xcount` exists to prevent, and a count-less array has
 * no length field to bound it — so the bound is the caller's buffer, and
 * exceeding it fails the exec rather than writing past the end.
 */
int rsprot_more(RsprotExec *x, int32_t *count, int32_t i, int32_t cap);
/** rsprot_more for an array followed by `keep` bytes of fixed fields: on
 *  decode it ends where those begin. */
int rsprot_more_but(RsprotExec *x, int32_t *count, int32_t i, int32_t cap, int32_t keep);

/**
 * Loop guard for an array the wire DOES count.
 *
 * `for (i = 0; i < m->n && RSPROT_WITHIN(x, i, cap); i++)`. A count read off
 * the wire bounds the loop, but nothing bounds the count: IF_RESYNC's is two
 * bytes, and a payload that says 60000 would walk 60000 elements into storage
 * the caller sized for its real use. This fails the exec at `cap` instead --
 * in every direction, because an encoder handed more elements than a decoder
 * could hold is writing a packet nothing can read.
 */
int rsprot_within(RsprotExec *x, int32_t i, int32_t cap);

/** Bytes left unread in this payload. DECODE only; 0 in every other direction,
 *  where "what is left" is not a question the buffer can answer. */
int32_t rsprot_remaining(RsprotExec *x);

/**
 * A length-prefixed count, transferred as `prim` and then bounded.
 *
 * Returns the count to loop on. A decoded count above `max` is an error and
 * returns 0, so a corrupt length cannot drive a loop — today every inbound
 * handler hand-checks this, and the ones that forget are the interesting ones.
 * FILL clamps to `max` too, so a fill/encode/decode cycle stays bounded.
 */
int32_t rsprot_xcount(
    RsprotExec *x, RsprotPrim prim, int32_t *value, int32_t max, const char *name);

/**
 * A blob that runs to the end of the payload.
 *
 * GROUP_FULL and GROUP_VAR (RSProx osrs-239+) end an entry with
 * `ByteArray(buffer.readableBytes())`: no length on the wire, the frame is the
 * length. The two directions split the way they do for rsprot_more, because
 * encoding knows the length and decoding discovers it:
 *
 *   ENCODE    writes `*length` bytes from `*value`
 *   DECODE    borrows every remaining byte, and stores how many in `*length`
 *   DESCRIBE  records the field
 *   FILL      sets `*length` to 0 and leaves `*value` alone, as rsprot_xdata
 *             does: the caller owns the storage
 */
void rsprot_xrest(RsprotExec *x, const uint8_t **value, int32_t *length, const char *name);

/**
 * A newline-terminated string, the 2004 protocol's text: `*length` bytes
 * borrowed from the payload (no NUL after them -- the caller copies), the
 * terminator consumed on decode and written on encode. A '\n' inside the
 * value is the caller's bug on encode.
 */
void rsprot_xstrnl(RsprotExec *x, const uint8_t **value, int32_t *length, const char *name);

/**
 * rsprot_xrest, leaving the last `keep` bytes for the fields after it:
 * MESSAGE_PUBLIC's huffman text runs to one byte before the end when a clan
 * type follows it. DECODE fails when fewer than `keep` bytes remain.
 */
void rsprot_xrest_but(
    RsprotExec *x, const uint8_t **value, int32_t *length, int32_t keep, const char *name);

/* Bit mode, for packed property bytes. Whole bit *streams* are not codecs —
 * see 3rd/rsprot/streams/ — but a packed byte inside a flat packet is. */
void rsprot_xbits_begin(RsprotExec *x);
void rsprot_xbits_end(RsprotExec *x);
void rsprot_xbits(RsprotExec *x, int width, int32_t *value, const char *name);

/**
 * Read a field a codec is about to branch on.
 *
 * `switch (RSPROT_BRANCH(x, m->kind))` rather than `switch (m->kind)`. In
 * ENCODE, DECODE and FILL this is just the value. In DESCRIBE it is the
 * enforcement point for the rule at the top of this header.
 */
int32_t rsprot_branch(RsprotExec *x, const int32_t *value);

/* --- schema reporting ---------------------------------------------------- */

/** One field per line — the disassembler a bytecode design would have had.
 *  Diffing two versions' output for one packet shows a moved field directly. */
void rsprot_schema_print(const RsprotSchema *schema, const char *title);

/** Total fixed byte width, or -1 when the codec has a variable-width field.
 *  Cross-checks a codec against its revision's `{opcode, size}` table. */
int rsprot_schema_fixed_size(const RsprotSchema *schema);

/* ------------------------------------------------------------------ */
/* Call macros                                                         */
/* ------------------------------------------------------------------ */

#define RSPROT_PRIM_DECL(NAME, lower, bits, sign)                                                  \
    static inline void rsprot_x_##lower(RsprotExec *x, int32_t *v, const char *n)                  \
    {                                                                                              \
        rsprot_x(x, RSPROT_PRIM_##NAME, v, n);                                                     \
    }
RSPROT_PRIM_LIST(RSPROT_PRIM_DECL)
#undef RSPROT_PRIM_DECL

#define RSPROT_U1(x, f) rsprot_x_u1((x), &(f), #f)
#define RSPROT_U1_ADD128(x, f) rsprot_x_u1_add128((x), &(f), #f)
#define RSPROT_U1_NEG(x, f) rsprot_x_u1_neg((x), &(f), #f)
#define RSPROT_U1_SUB128(x, f) rsprot_x_u1_sub128((x), &(f), #f)
#define RSPROT_I1(x, f) rsprot_x_i1((x), &(f), #f)
#define RSPROT_U2_12(x, f) rsprot_x_u2_12((x), &(f), #f)
#define RSPROT_U2_21(x, f) rsprot_x_u2_21((x), &(f), #f)
#define RSPROT_U2_12_ADD128(x, f) rsprot_x_u2_12_add128((x), &(f), #f)
#define RSPROT_U2_21_ADD128(x, f) rsprot_x_u2_21_add128((x), &(f), #f)
#define RSPROT_I2_12(x, f) rsprot_x_i2_12((x), &(f), #f)
#define RSPROT_U3_123(x, f) rsprot_x_u3_123((x), &(f), #f)
#define RSPROT_U3_321(x, f) rsprot_x_u3_321((x), &(f), #f)
#define RSPROT_U3_132(x, f) rsprot_x_u3_132((x), &(f), #f)
#define RSPROT_U3_213(x, f) rsprot_x_u3_213((x), &(f), #f)
#define RSPROT_U4_1234(x, f) rsprot_x_u4_1234((x), &(f), #f)
#define RSPROT_U4_4321(x, f) rsprot_x_u4_4321((x), &(f), #f)
#define RSPROT_U4_3412(x, f) rsprot_x_u4_3412((x), &(f), #f)
#define RSPROT_U4_2143(x, f) rsprot_x_u4_2143((x), &(f), #f)
#define RSPROT_COM_1234(x, f) rsprot_x_com_1234((x), &(f), #f)
#define RSPROT_COM_4321(x, f) rsprot_x_com_4321((x), &(f), #f)
#define RSPROT_COM_3412(x, f) rsprot_x_com_3412((x), &(f), #f)
#define RSPROT_COM_2143(x, f) rsprot_x_com_2143((x), &(f), #f)
#define RSPROT_SMART(x, f) rsprot_x_smart((x), &(f), #f)
#define RSPROT_SMARTNULL(x, f) rsprot_x_smartnull((x), &(f), #f)
#define RSPROT_SMART2OR4NULL(x, f) rsprot_x_smart2or4null((x), &(f), #f)
#define RSPROT_VARINT2(x, f) rsprot_x_varint2((x), &(f), #f)
#define RSPROT_VARINT2S(x, f) rsprot_x_varint2s((x), &(f), #f)
#define RSPROT_BOOL(x, f) rsprot_x_boolean((x), &(f), #f)

#define RSPROT_U8_12345678(x, f) rsprot_x8((x), &(f), #f)
#define RSPROT_JSTR(x, f) rsprot_xstr((x), &(f), RSPROT_STR_PLAIN, #f)
#define RSPROT_JSTRNULL(x, f) rsprot_xstr((x), &(f), RSPROT_STR_NULLABLE, #f)
#define RSPROT_JSTR2(x, f) rsprot_xstr((x), &(f), RSPROT_STR_PREFIXED, #f)
#define RSPROT_DATA(x, f, len) rsprot_xdata((x), &(f), (len), RSPROT_DATA_PLAIN, #f)
#define RSPROT_DATA_REV(x, f, len) rsprot_xdata((x), &(f), (len), RSPROT_DATA_REV, #f)
#define RSPROT_DATA_ADD128(x, f, len) rsprot_xdata((x), &(f), (len), RSPROT_DATA_ADD128, #f)
/* A fixed value the layout pins. The name is the literal itself, since there is
 * no field to take one from: RSPROT_CONST(x, U1, 1) describes as "=1". */
#define RSPROT_CONST(x, prim, v) rsprot_xconst((x), RSPROT_PRIM_##prim, (v), "=" #v)
/* Wire carries `f + delta`. RSPROT_XFORM(x, U2_21, m->obj_id, 1). */
#define RSPROT_XFORM(x, prim, f, delta)                                                            \
    rsprot_xform_add((x), RSPROT_PRIM_##prim, &(f), (delta), #f)
/* Wire carries `min(src, cap)`; the full value lives in `src`. */
#define RSPROT_CLAMP(x, prim, f, src, cap)                                                         \
    rsprot_xclamp((x), RSPROT_PRIM_##prim, &(f), &(src), (cap), #f, #src)
/*
 * Wide ids (docs/PACK_REVCONFIG.md, "Wide ids on the client"). A pack
 * revconfig's `[ids] wide` makes a content type's ids four bytes on the wire
 * as in the cache; the process states its set once (the server from its
 * cache's stamp, the client from its revconfig, checked against the cache's
 * pack.stamp) and every codec reads it. Off -- the default, and every Jagex
 * revision -- each field is the revision's own primitive, byte for byte.
 * The bits are rscache's RSCACHE_WIDE_*.
 */
#define RSPROT_WIDE_LOC 1u
#define RSPROT_WIDE_NPC 2u
#define RSPROT_WIDE_OBJ 4u
void rsprot_wide_ids_set(uint32_t mask);
uint32_t rsprot_wide_ids(void);
/* An id of a type that can be wide: `prim` on the revision's wire, U4_1234
 * when the process's wide set names `bit`. In a spec: `code = RSPROT_ID(x,
 * RSPROT_WIDE_LOC, U2_21, m->id);`. */
#define RSPROT_ID(x, bit, prim, f)                                                                     do                                                                                                 {                                                                                                      if( rsprot_wide_ids() & (bit) )                                                                        RSPROT_U4_1234(x, f);                                                                          else                                                                                                   RSPROT_##prim(x, f);                                                                       } while( 0 )
/* RSPROT_XFORM's id form: the wire carries `f + delta` in `prim`, or in
 * U4_1234 when wide. */
#define RSPROT_XFORM_ID(x, bit, prim, f, delta)                                                        do                                                                                                 {                                                                                                      if( rsprot_wide_ids() & (bit) )                                                                        RSPROT_XFORM(x, U4_1234, f, delta);                                                            else                                                                                                   RSPROT_XFORM(x, prim, f, delta);                                                           } while( 0 )
/* Loop guard for a counted array. See rsprot_within(). */
#define RSPROT_WITHIN(x, i, cap) rsprot_within((x), (i), (cap))
/* Loop condition for a count-less trailing array. See rsprot_more(). */
#define RSPROT_MORE(x, f, i, cap) rsprot_more((x), &(f), (i), (cap))
#define RSPROT_MORE_BUT(x, f, i, cap, keep) rsprot_more_but((x), &(f), (i), (cap), (keep))
#define RSPROT_COUNT(x, f, max) rsprot_xcount((x), RSPROT_PRIM_U1, &(f), (max), #f)
#define RSPROT_COUNT2(x, f, max) rsprot_xcount((x), RSPROT_PRIM_U2_12, &(f), (max), #f)
/* A count the wire carries in a transformed byte or short:
 * RSPROT_COUNT_AS(x, U1_SUB128, m->retexture_count, 255). */
#define RSPROT_COUNT_AS(x, prim, f, max) rsprot_xcount((x), RSPROT_PRIM_##prim, &(f), (max), #f)
/* The rest of the payload, borrowed. See rsprot_xrest(). */
#define RSPROT_REST(x, f, len) rsprot_xrest((x), &(f), &(len), #f)
/* A newline-terminated string. See rsprot_xstrnl(). */
#define RSPROT_STRNL(x, f, len) rsprot_xstrnl((x), &(f), &(len), #f)
#define RSPROT_REST_BUT(x, f, len, keep) rsprot_xrest_but((x), &(f), &(len), (keep), #f)
#define RSPROT_BITS(x, width, f) rsprot_xbits((x), (width), &(f), #f)
#define RSPROT_BRANCH(x, f) rsprot_branch((x), &(f))

/* ------------------------------------------------------------------ */
/* Versioning                                                          */
/* ------------------------------------------------------------------ */

/**
 * Which layout version a revision speaks.
 *
 * A *version* is the identity of a layout, not its ordinal: 31 packet classes
 * have a layout that disappears and later reappears, and it keeps its number
 * (spec/packets/<file>.ini), because a number that silently renumbers is a
 * number that silently mismatches.
 *
 * Ranges rather than a row per revision because 207 of 238 packet classes have
 * contiguous version runs — most of these tables are two or three rows.
 */
typedef struct RsprotVersionRange
{
    /* RsprotRev ids (RSPROT_OSRS_ID / RSPROT_RS_ID): a range never spans two
     * families, since the family is the id's high byte. */
    uint32_t rev_lo;
    uint32_t rev_hi;
    RsprotCodecFn fn;
} RsprotVersionRange;

/** The codec for `rev`, or NULL when this revision has no such packet — a real
 *  answer, not an error. */
RsprotCodecFn rsprot_version_pick(const RsprotVersionRange *ranges, int count, RsprotRev rev);

#endif
