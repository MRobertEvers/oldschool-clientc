#ifndef SRC_TORIRSSERVER_WIRE_CORE_WIRE_IF_INBOUND_H
#define SRC_TORIRSSERVER_WIRE_CORE_WIRE_IF_INBOUND_H

#include <stddef.h>
#include <stdint.h>

/* "No item" in a canonical body: -1 at every revision. Each revision's form
 * reads its own sentinel as this (rsprot's IDN_ fields, the classic decoders
 * below: 0xffff in two bytes), so a wide revision's obj 65535 is an obj. */
#define WIRE_IF_OBJ_NONE (-1)
/* The two-byte "no item" the classic layouts below carry. */
#define WIRE_IF_OBJ_NONE_U16 0xffff
/* IF_SCRIPT_TRIGGER's canonical header: p2_21_add128 child, p4 obj,
 * p4_4321 component, p4_4321 crc; the typed arguments follow. */
#define WIRE_IF_SCRIPT_TRIGGER_HEADER 14

/** Exact, lossless decode of IF_BUTTONX / IF_SUBOP. */
struct WireIfButton
{
    int32_t component_id;
    int32_t sub;
    int32_t object_id;
    int32_t op;
    /** -1 for IF_BUTTONX; the actual trailing byte for IF_SUBOP. */
    int32_t subop;
};

int
wire_if_button_decode(
    const uint8_t* payload,
    int payload_len,
    int has_subop,
    struct WireIfButton* out);

enum WireIfButtonRoute
{
    WIRE_IF_ROUTE_OPHELD,
    WIRE_IF_ROUTE_COMPONENT,
};

/** Golden-family route after decoding: object ops stop at five; component ops
 * continue through ten even when the row itself contains an object. */
enum WireIfButtonRoute
wire_if_button_route(const struct WireIfButton* button);

/**
 * Translate a revision-239 backpack row number back to the classic OPHELD
 * trigger number used by content.
 *
 * The IF3 inventory inserts its generic Use row before ObjType inventory
 * actions. script_7779's enum_4303 consequently maps classic OPHELD1..5 to
 * IF_BUTTONX ops 2, 3, 4, 6, and 7 respectively. Wire op 5 is intentionally
 * absent from that mapping: it remains a component operation, not OPHELD4.
 * Returns zero for a row that is not a backpack ObjType action.
 */
int
wire_if_button_backpack_op(const struct WireIfButton* button);

enum WireIfScriptValueKind
{
    WIRE_IF_SCRIPT_INT,
    WIRE_IF_SCRIPT_STRING,
};

struct WireByteString
{
    /** Borrowed from the packet body; not NUL terminated. */
    const uint8_t* bytes;
    int len;
};

struct WireIfScriptValue
{
    enum WireIfScriptValueKind kind;
    union
    {
        int32_t integer;
        struct WireByteString string;
    } as;
};

#define WIRE_IF_SCRIPT_VALUE_MAX 32

/**
 * Golden IF_SCRIPT_TRIGGER representation.
 *
 * `payload` starts at the child field. The packet's leading p2 written by
 * Statics.method9637 is the IF_SCRIPT_TRIGGER VAR_SHORT frame length, and
 * ToriRSServer_Session consumes it before calling the inbound translator.
 *
 * The packet does not carry a type signature. The server is expected to look
 * it up from `crc`; consequently the raw tail is always retained. Passing a
 * non-NULL signature decodes that tail into `values` too: `i` is the client's
 * ZigZag/LEB128 integer and every other signature character is a CP-1252,
 * NUL-terminated string, exactly as CS2 opcode 2929 builds its Object[].
 *
 * This makes an unknown CRC lossless rather than guessed. A future script
 * signature registry can decode it later without changing the wire decoder.
 */
struct WireIfScriptTrigger
{
    int32_t crc;
    int32_t component_id;
    int32_t child;
    int32_t object_id;

    /** Borrowed byte-for-byte tail following the four fixed fields. */
    const uint8_t* typed_bytes;
    int typed_len;

    int value_count;
    struct WireIfScriptValue values[WIRE_IF_SCRIPT_VALUE_MAX];
};

int
wire_if_script_trigger_decode(
    const uint8_t* payload,
    int payload_len,
    const char* signature,
    struct WireIfScriptTrigger* out);

#define WIRE_SKILL_GUIDE_TRIGGER_CRC INT32_C(1707091816)

/** The jigsaw's piece report (interface 922, torirs_jigsaw_piece_drop.cs2 and
 * torirs_jigsaw_piece_rot.cs2): `if_script_trigger(-1829057600, jigsaw:pieces,
 * piece, piece, x, y, rotation, "iiii")` -- the child is the piece and the
 * four typed ints are piece, x, y, rotation. */
#define WIRE_JIGSAW_TRIGGER_CRC INT32_C(-1829057600)

/** Current typed consumer: script9189 declares signature `i`; its child of -1
 * means the typed quest id becomes IF_BUTTON1's sub. */
int
wire_if_script_trigger_skill_guide_sub(
    const uint8_t* payload,
    int payload_len,
    int32_t expected_component,
    int32_t* out_sub,
    int32_t* out_object_id);

/** Exact scalar decoders for the four additional rev-239 resume packets. */
int
wire_resume_text_decode(
    const uint8_t* payload,
    int payload_len,
    struct WireByteString* out);

int
wire_resume_count_long_decode(
    const uint8_t* payload,
    int payload_len,
    int64_t* out);

int
wire_resume_object_decode(
    const uint8_t* payload,
    int payload_len,
    int32_t* out);

/*
 * The canonical bodies the world handlers read (wire_in.h: the wire's
 * translate writes them, every content id four bytes). The two decoders above
 * read the classic 239 layouts a translate converts from.
 */

/** IF_BUTTONX / IF_SUBOP body: `p4 component, p2 sub, p4 obj, p1 op[, p1 subop]`. */
int
wire_if_button_read_body(
    const uint8_t* body,
    int body_len,
    int has_subop,
    struct WireIfButton* out);

/** RESUME_P_OBJDIALOG body: `p4 obj`. */
int
wire_resume_object_read_body(
    const uint8_t* body,
    int body_len,
    int32_t* out);

#endif /* SRC_TORIRSSERVER_WIRE_CORE_WIRE_IF_INBOUND_H */
