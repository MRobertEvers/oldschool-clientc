#include "pkt_player_appearance.h"
#include <assert.h>

#include "net/jbase37.h"

#include <rsbuffer.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Reading primitives                                                   */
/* ------------------------------------------------------------------ */

/*
 * rsbuffer's getters return 0 at the end of the buffer instead of failing, so a
 * truncated block decodes into a plausible naked player rather than an error.
 * Every stage below asks for its bytes first.
 */
static int
need(
    struct RSCache_Buffer* rsbuf,
    uint32_t bytes)
{
    return RSCache_BufferRemaining(rsbuf) >= bytes;
}

/*
 * A signed byte field: 255 means -1 (no icon / no pronoun).
 *
 * Read with rsbuffer.h's own `g1s` (RSCache_BufferG1s, int8_t). This file used
 * to sign-extend g1() by hand, then carried a local `g1s` over rsbuffer's
 * signed-byte reader under its old name; both were the same bytes and a second
 * place for them to be written.
 */

/** An animation id; the wire's "none" is 65535. */
static int
anim_g2(struct RSCache_Buffer* rsbuf)
{
    int value = g2_12(rsbuf);
    return value == 65535 ? -1 : value;
}

/** An animation id four bytes wide (a wide set with `seq`, APPEARANCE_ENC_V6_WIDE):
 *  -1 is none. */
static int
anim_g4(struct RSCache_Buffer* rsbuf)
{
    return (int)g4_1234(rsbuf);
}

/**
 * A NUL-terminated string, bounded by both the buffer and the destination.
 *
 * Returns 0 when no terminator is found before the end of the block: that is a
 * malformed block, not a long name, and continuing would read every later field
 * at the wrong offset.
 */
static int
read_jstr(
    struct RSCache_Buffer* rsbuf,
    char* out,
    int cap)
{
    int written = 0;

    for( ;; )
    {
        int ch;

        if( !need(rsbuf, 1) )
            return 0;
        ch = g1(rsbuf);
        if( ch == 0 )
            break;
        if( written < cap - 1 )
            out[written++] = (char)ch;
    }
    out[written] = '\0';
    return 1;
}

/* ------------------------------------------------------------------ */
/* Op emission                                                          */
/* ------------------------------------------------------------------ */

struct OpWriter
{
    struct PktAppearanceOp* ops;
    int capacity;
    int count;
    int overflow;
};

static struct PktAppearanceOp*
op_push(
    struct OpWriter* w,
    enum PktAppearanceOpKind kind)
{
    struct PktAppearanceOp* op;

    if( w->count >= w->capacity )
    {
        w->overflow = 1;
        return NULL;
    }
    op = &w->ops[w->count++];
    memset(op, 0, sizeof(*op));
    op->kind = kind;
    return op;
}

static void
op_value(
    struct OpWriter* w,
    enum PktAppearanceOpKind kind,
    int value)
{
    struct PktAppearanceOp* op = op_push(w, kind);
    if( op )
        op->_value = value;
}

static void
op_indexed(
    struct OpWriter* w,
    enum PktAppearanceOpKind kind,
    int index,
    int value)
{
    struct PktAppearanceOp* op = op_push(w, kind);
    if( op )
    {
        op->_indexed.index = index;
        op->_indexed.value = value;
    }
}

static void
op_text(
    struct OpWriter* w,
    enum PktAppearanceOpKind kind,
    int index,
    char const* text)
{
    struct PktAppearanceOp* op = op_push(w, kind);
    if( op )
    {
        op->_text.index = index;
        snprintf(op->_text.text, sizeof(op->_text.text), "%s", text ? text : "");
    }
}

/** The one place a wire word becomes a slot op — both encodings, both layers. */
static void
op_slot_packed(
    struct OpWriter* w,
    enum AppearanceSlotLayer layer,
    int index,
    int packed);

static void
op_slot(
    struct OpWriter* w,
    enum AppearanceEncoding encoding,
    enum AppearanceSlotLayer layer,
    int index,
    int wire)
{
    op_slot_packed(w, layer, index, Appearance_WireUnpack(encoding, wire));
}

static void
op_slot_packed(
    struct OpWriter* w,
    enum AppearanceSlotLayer layer,
    int index,
    int packed)
{
    struct PktAppearanceOp* op = op_push(w, PKT_APPEARANCE_OP_SLOT);

    if( !op )
        return;
    op->_slot.index = (uint8_t)index;
    op->_slot.layer = (uint8_t)layer;
    op->_slot.kind = (uint8_t)Appearance_SlotKind(packed);
    op->_slot.packed = packed;
    switch( Appearance_SlotKind(packed) )
    {
    case APPEARANCE_SLOT_KIT:
        op->_slot.id = Appearance_SlotKit(packed);
        break;
    case APPEARANCE_SLOT_OBJ:
        op->_slot.id = Appearance_SlotObj(packed);
        break;
    case APPEARANCE_SLOT_EMPTY:
    default:
        op->_slot.id = -1;
        break;
    }
}

/**
 * One slot entry: a zero first byte is an empty slot and costs one byte,
 * anything else is the high byte of a two-byte word. Shared by both encodings
 * and both 239 arrays — the framing never changed, only the tags did.
 *
 * Returns the wire word, or -1 when the entry runs off the end.
 */
static int
read_slot_word(struct RSCache_Buffer* rsbuf)
{
    int msb;

    if( !need(rsbuf, 1) )
        return -1;
    msb = g1(rsbuf);
    if( msb == 0 )
        return 0;
    if( !need(rsbuf, 1) )
        return -1;
    return (msb << 8) | g1(rsbuf);
}

static void
read_colours_and_anims_with(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf,
    int (*anim)(struct RSCache_Buffer* rsbuf))
{
    for( int i = 0; i < APPEARANCE_COLOUR_COUNT; i++ )
        op_indexed(w, PKT_APPEARANCE_OP_COLOUR, i, g1(rsbuf));
    for( int i = 0; i < APPEARANCE_ANIM_COUNT; i++ )
        op_indexed(w, PKT_APPEARANCE_OP_BAS_ANIM, i, anim(rsbuf));
}

static void
read_colours_and_anims(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf)
{
    read_colours_and_anims_with(w, rsbuf, anim_g2);
}

/* ------------------------------------------------------------------ */
/* The classic block                                                    */
/* ------------------------------------------------------------------ */

/*
 * gender g1, overhead icons g1, 12 slots, 5 colours g1, 7 animations g2, name
 * g8 base-37, combat level g1. Minimum 42 bytes, with every slot empty.
 *
 * The icon byte is a BITMASK here, not an index: a real rev-230 appearance
 * carries a prayer index and a skull index, but this tree's classic pairing is
 * the older shape the client renders (app.c plots every set bit, stacked
 * upward). See docs/archive/2026-07/torirs_server_player_systems.md §4.
 */
static int
read_classic(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf)
{
    if( !need(rsbuf, 2) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_GENDER, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_HEAD_ICON, g1(rsbuf));

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int wire = read_slot_word(rsbuf);
        if( wire < 0 )
            return 0;
        if( i == 0 && wire == APPEARANCE_WIRE_TRANSMOG )
        {
            if( !need(rsbuf, 2) )
                return 0;
            op_value(w, PKT_APPEARANCE_OP_TRANSMOG, g2_12(rsbuf));
            break;
        }
        op_slot(w, APPEARANCE_ENC_CLASSIC, APPEARANCE_LAYER_VISIBLE, i, wire);
    }

    if( !need(rsbuf, APPEARANCE_COLOUR_COUNT + APPEARANCE_ANIM_COUNT * 2 + 8 + 1) )
        return 0;
    read_colours_and_anims(w, rsbuf);

    {
        char name[APPEARANCE_TEXT_MAX];
        base37tostr((uint64_t)g8_12345678(rsbuf), name, (int)sizeof(name));
        op_text(w, PKT_APPEARANCE_OP_NAME, 0, name);
    }
    op_value(w, PKT_APPEARANCE_OP_COMBAT_LEVEL, g1(rsbuf));
    return 1;
}

/*
 * The same block with LostCity's 289 tail.
 *
 * Written out rather than "read_classic then two more bytes", because
 * read_classic reports success and not where it stopped -- and a decoder that
 * resumed at a position it had to guess would be the one bug this whole file
 * is arranged to prevent. The shared field readers do the work either way; what
 * is duplicated is the FIELD ORDER, which is the thing that differs per build.
 */
static int
read_classic_lc289(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf)
{
    if( !need(rsbuf, 2) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_GENDER, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_HEAD_ICON, g1(rsbuf));

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int wire = read_slot_word(rsbuf);
        if( wire < 0 )
            return 0;
        if( i == 0 && wire == APPEARANCE_WIRE_TRANSMOG )
        {
            if( !need(rsbuf, 2) )
                return 0;
            op_value(w, PKT_APPEARANCE_OP_TRANSMOG, g2_12(rsbuf));
            break;
        }
        op_slot(w, APPEARANCE_ENC_CLASSIC, APPEARANCE_LAYER_VISIBLE, i, wire);
    }

    /* Two more than the classic block needs: the skill level below. */
    if( !need(rsbuf, APPEARANCE_COLOUR_COUNT + APPEARANCE_ANIM_COUNT * 2 + 8 + 1 + 2) )
        return 0;
    read_colours_and_anims(w, rsbuf);

    {
        char name[APPEARANCE_TEXT_MAX];
        base37tostr((uint64_t)g8_12345678(rsbuf), name, (int)sizeof(name));
        op_text(w, PKT_APPEARANCE_OP_NAME, 0, name);
    }
    op_value(w, PKT_APPEARANCE_OP_COMBAT_LEVEL, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_SKILL_LEVEL, g2_12(rsbuf));
    return 1;
}

/*
 * osrs1: gender g1, skull g1b, prayer g1b (each an index, -1 = none), the
 * classic 12 slots, 5 colours, 7 animations, name jstr, combat level g1,
 * skill level g2 (ClientPlayer.setAppearance).
 */
static int
read_os1(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf)
{
    int prayer;

    if( !need(rsbuf, 3) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_GENDER, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_SKULL_ICON, g1s(rsbuf));
    /* An index on the wire, a mask in the op (see read_v5). */
    prayer = g1s(rsbuf);
    op_value(w, PKT_APPEARANCE_OP_HEAD_ICON, (prayer < 0 || prayer > 30) ? 0 : (1 << prayer));

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int wire = read_slot_word(rsbuf);
        if( wire < 0 )
            return 0;
        if( i == 0 && wire == APPEARANCE_WIRE_TRANSMOG )
        {
            if( !need(rsbuf, 2) )
                return 0;
            op_value(w, PKT_APPEARANCE_OP_TRANSMOG, g2_12(rsbuf));
            break;
        }
        op_slot(w, APPEARANCE_ENC_OS1, APPEARANCE_LAYER_VISIBLE, i, wire);
    }

    if( !need(rsbuf, APPEARANCE_COLOUR_COUNT + APPEARANCE_ANIM_COUNT * 2) )
        return 0;
    read_colours_and_anims(w, rsbuf);
    {
        char name[APPEARANCE_TEXT_MAX];
        if( !read_jstr(rsbuf, name, (int)sizeof(name)) )
            return 0;
        op_text(w, PKT_APPEARANCE_OP_NAME, 0, name);
    }
    if( !need(rsbuf, 1 + 2) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_COMBAT_LEVEL, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_SKILL_LEVEL, g2_12(rsbuf));
    return 1;
}

/* ------------------------------------------------------------------ */
/* The 239 (v5) block                                                   */
/* ------------------------------------------------------------------ */

/*
 * Transcribed against RSProt's `PlayerAppearanceEncoder` (the encoder, not its
 * reference test decoder — the decoder stops after the three name extras and
 * misses the trailing pronoun byte, which shifts the whole block's length).
 */
/*
 * One worn slot's obj customisation at 241 (RSProx decodeAppearance): a slot
 * flag byte, then -- each behind its own bit -- 0x1 recolours and 0x2
 * retextures as `g1 count, count x (g1 index, g2 value)`, 0x10 a g1 override
 * flag and a g2 colour, 0x4 two g4 wear models, 0x8 two g4 head models. Read
 * and dropped: the client has no customised-obj model path yet, and stepping
 * over it is what keeps the name and the trailing fields aligned.
 */
static int
skip_obj_customisation_v6(struct RSCache_Buffer* rsbuf)
{
    int slot_flag;

    if( !need(rsbuf, 1) )
        return 0;
    slot_flag = g1(rsbuf);
    for( int bit = 0x1; bit <= 0x2; bit <<= 1 )
    {
        if( slot_flag & bit )
        {
            int count;

            if( !need(rsbuf, 1) )
                return 0;
            count = g1(rsbuf);
            if( !need(rsbuf, count * 3) )
                return 0;
            rsbuf->position += (uint32_t)(count * 3);
        }
    }
    if( slot_flag & 0x10 )
    {
        if( !need(rsbuf, 3) )
            return 0;
        rsbuf->position += 3;
    }
    if( slot_flag & 0x4 )
    {
        if( !need(rsbuf, 8) )
            return 0;
        rsbuf->position += 8;
    }
    if( slot_flag & 0x8 )
    {
        if( !need(rsbuf, 8) )
            return 0;
        rsbuf->position += 8;
    }
    return 1;
}

/*
 * One worn slot's obj customisation at 223-240 (RSProx decodeAppearance): a
 * slot flag byte; 0x1 recolours and 0x2 retextures, each a byte of two 4-bit
 * indices with a g2 replacement behind each index that is not 15; then 0x4 two
 * worn and 0x8 two head model ids, `model_bytes` wide (none below 226, 2 below
 * 237, 4 from it). Read and dropped, like v6's.
 */
/* The width of a worn or head model override: 223-225 have none. */
static int
model_override_bytes(enum AppearanceEncoding encoding)
{
    if( encoding == APPEARANCE_ENC_V2 || encoding == APPEARANCE_ENC_V3 )
        return 0;
    return encoding == APPEARANCE_ENC_V4 ? 2 : 4;
}

static int
skip_obj_customisation_v5(
    struct RSCache_Buffer* rsbuf,
    int model_bytes)
{
    int slot_flag;

    if( !need(rsbuf, 1) )
        return 0;
    slot_flag = g1(rsbuf);
    for( int bit = 0x1; bit <= 0x2; bit <<= 1 )
    {
        if( slot_flag & bit )
        {
            int indices;

            if( !need(rsbuf, 1) )
                return 0;
            indices = g1(rsbuf);
            for( int half = 0; half < 2; half++ )
            {
                if( ((indices >> (4 * half)) & 15) == 15 )
                    continue;
                if( !need(rsbuf, 2) )
                    return 0;
                rsbuf->position += 2;
            }
        }
    }
    for( int bit = 0x4; bit <= 0x8; bit <<= 1 )
    {
        if( slot_flag & bit )
        {
            if( !need(rsbuf, 2 * model_bytes) )
                return 0;
            rsbuf->position += (uint32_t)(2 * model_bytes);
        }
    }
    return 1;
}

/*
 * The 239+ block's forms: one per encoding, naming how each field that differs
 * between them is read -- as RSProt's stream constants do for a revision. The
 * block's shape is read_v5's; a form never changes it.
 */
struct V5Form
{
    /* The obj customisation blocks are v6's shape, not v5's. */
    int v6;
    /* The seven animations: anim_g2, or anim_g4 (4 bytes) in a set with seq. */
    int (*anim)(struct RSCache_Buffer* rsbuf);
    int anim_bytes;
    /* The transmog npc after APPEARANCE_WIRE_TRANSMOG. 0 when short. */
    int (*npc)(struct RSCache_Buffer* rsbuf, int* out);
    /* One slot, its first word already read, as a canonical slot. 0 when
     * short. */
    int (*slot)(
        struct RSCache_Buffer* rsbuf,
        enum AppearanceEncoding encoding,
        int wire,
        int* out);
};

static int
npc_u16(
    struct RSCache_Buffer* rsbuf,
    int* out)
{
    if( !need(rsbuf, 2) )
        return 0;
    *out = g2_12(rsbuf);
    return 1;
}

static int
npc_u32(
    struct RSCache_Buffer* rsbuf,
    int* out)
{
    if( !need(rsbuf, 4) )
        return 0;
    *out = (int)g4_1234(rsbuf);
    return 1;
}

/* The tagged word: `0x100 + kit` or `0x800 + obj` (Appearance_WireUnpack). */
static int
slot_tagged(
    struct RSCache_Buffer* rsbuf,
    enum AppearanceEncoding encoding,
    int wire,
    int* out)
{
    (void)rsbuf;
    *out = Appearance_WireUnpack(encoding, wire);
    return 1;
}

/* A worn obj as APPEARANCE_WIRE_OBJ_WIDE then `p4 obj`; a kit as tagged. */
static int
slot_wide_obj(
    struct RSCache_Buffer* rsbuf,
    enum AppearanceEncoding encoding,
    int wire,
    int* out)
{
    if( wire != APPEARANCE_WIRE_OBJ_WIDE )
        return slot_tagged(rsbuf, encoding, wire, out);
    if( !need(rsbuf, 4) )
        return 0;
    *out = Appearance_PackObj((int)g4_1234(rsbuf));
    return 1;
}

static const struct V5Form k_form_v5 = { 0, anim_g2, 2, npc_u16, slot_tagged };
static const struct V5Form k_form_v6 = { 1, anim_g2, 2, npc_u16, slot_tagged };
/* osrs243's client set (wide ids, src/net/rev/revisions.ini): worn objs, the
 * transmog npc and the seven animations four bytes. */
static const struct V5Form k_form_v6_wide = { 1, anim_g4, 4, npc_u32, slot_wide_obj };

/* The form of a 239+ encoding; NULL for the classic and osrs1 blocks. */
static const struct V5Form*
v5_form(enum AppearanceEncoding encoding)
{
    if( encoding == APPEARANCE_ENC_V2 || encoding == APPEARANCE_ENC_V3 ||
        encoding == APPEARANCE_ENC_V4 || encoding == APPEARANCE_ENC_V5 )
        return &k_form_v5;
    if( encoding == APPEARANCE_ENC_V6 )
        return &k_form_v6;
    if( encoding == APPEARANCE_ENC_V6_WIDE )
        return &k_form_v6_wide;
    return NULL;
}

static int
read_v5(
    struct OpWriter* w,
    struct RSCache_Buffer* rsbuf,
    enum AppearanceEncoding encoding,
    const struct V5Form* form)
{
    int v6 = form->v6;

    if( !need(rsbuf, 3) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_GENDER, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_SKULL_ICON, g1s(rsbuf));
    /*
     * 239 carries an overhead-icon INDEX (-1 = none) where the classic block
     * carries a mask. The op is defined as a mask, so the conversion happens
     * here rather than in every consumer — that is the whole point of the op
     * stream. One icon at a time is all the wire can express at this revision.
     */
    {
        int icon = g1s(rsbuf);
        /* The wire field is a byte, the op is a 32-bit mask, and a shift past
         * the width of an int is undefined rather than merely wrong — so an
         * index the mask cannot hold draws nothing instead of corrupting the
         * whole set. 0..30 covers every icon any cache in this tree ships
         * (`headicons_prayer` is 24 frames at rev 239, 30 with the Ancient
         * Curses icons of torirs_extras appended). */
        op_value(w, PKT_APPEARANCE_OP_HEAD_ICON,
                 (icon < 0 || icon > 30) ? 0 : (1 << icon));
    }

    /* `equipment` — what is actually drawn. */
    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int wire = read_slot_word(rsbuf);
        if( wire < 0 )
            return 0;
        /*
         * A first entry of 65535 is not a slot: the player is transmogged, an
         * npc id follows, and the equipment array ENDS there — the remaining
         * eleven entries are never written.
         */
        int packed;

        if( i == 0 && wire == APPEARANCE_WIRE_TRANSMOG )
        {
            int npc;

            if( !form->npc(rsbuf, &npc) )
                return 0;
            op_value(w, PKT_APPEARANCE_OP_TRANSMOG, npc);
            break;
        }
        if( !form->slot(rsbuf, encoding, wire, &packed) )
            return 0;
        op_slot_packed(w, APPEARANCE_LAYER_VISIBLE, i, packed);
    }

    /* `identKit` — the body underneath, written whether or not it shows. */
    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int wire = read_slot_word(rsbuf);
        if( wire < 0 )
            return 0;
        int packed;

        if( !form->slot(rsbuf, encoding, wire, &packed) )
            return 0;
        op_slot_packed(w, APPEARANCE_LAYER_IDENTKIT, i, packed);
    }

    if( !need(rsbuf, APPEARANCE_COLOUR_COUNT + APPEARANCE_ANIM_COUNT * form->anim_bytes) )
        return 0;
    read_colours_and_anims_with(w, rsbuf, form->anim);

    {
        char name[APPEARANCE_TEXT_MAX];
        if( !read_jstr(rsbuf, name, (int)sizeof(name)) )
            return 0;
        op_text(w, PKT_APPEARANCE_OP_NAME, 0, name);
    }

    if( !need(rsbuf, 1 + 2 + 1 + 2) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_COMBAT_LEVEL, g1(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_SKILL_LEVEL, g2_12(rsbuf));
    op_value(w, PKT_APPEARANCE_OP_HIDDEN, g1(rsbuf) == 1);

    /*
     * The obj-customisation flag.
     *
     * Bit 15 is `forceModelRefresh` and carries no payload. Bits 1..12 (one per
     * wear position, `1 << (12 - wearpos)`) each mean a VARIABLE-LENGTH
     * customisation block follows — recolour/retexture indices and replacement
     * model ids, each field optional behind its own flag byte. Skipping one
     * wrongly does not lose a field, it reads every later field at the wrong
     * offset, so an unrecognised block rejects the whole appearance rather than
     * guessing. The server writes 0 here until they are implemented.
     */
    {
        int flag = g2_12(rsbuf);
        if( flag & 0x1ffe )
        {
            /* `customisationFlag shr (12 - i) and 1` per wear position i, and
             * 32768 alone is the refresh bit with no blocks behind it. */
            for( int i = 0; i < 12; i++ )
            {
                int ok;

                if( !((flag >> (12 - i)) & 1) )
                    continue;
                ok = v6 ? skip_obj_customisation_v6(rsbuf)
                        : skip_obj_customisation_v5(rsbuf, model_override_bytes(encoding));
                if( !ok )
                    return 0;
            }
        }
    }

    for( int i = 0; i < 3; i++ )
    {
        char extra[APPEARANCE_TEXT_MAX];
        if( !read_jstr(rsbuf, extra, (int)sizeof(extra)) )
            return 0;
        op_text(w, PKT_APPEARANCE_OP_NAME_EXTRA, i, extra);
    }

    if( !need(rsbuf, 1) )
        return 0;
    op_value(w, PKT_APPEARANCE_OP_PRONOUN, g1s(rsbuf));
    return 1;
}

/* ------------------------------------------------------------------ */
/* Public entry points                                                  */
/* ------------------------------------------------------------------ */

int
pkt_appearance_read(
    enum AppearanceEncoding encoding,
    uint8_t const* data,
    int len,
    struct PktAppearanceOp* ops,
    int ops_capacity)
{
    struct RSCache_Buffer rsbuf;
    struct OpWriter w;
    int ok;

    assert(encoding != APPEARANCE_ENC_NONE);
    if( len <= 0 || ops_capacity <= 0 )
        return -1;
    assert(data);
    assert(ops);

    memset(&w, 0, sizeof(w));
    w.ops = ops;
    w.capacity = ops_capacity;
    RSCache_BufferInit(&rsbuf, (uint8_t*)data, (uint32_t)len);

    if( v5_form(encoding) )
        ok = read_v5(&w, &rsbuf, encoding, v5_form(encoding));
    else if( encoding == APPEARANCE_ENC_CLASSIC_LC289 )
        ok = read_classic_lc289(&w, &rsbuf);
    else if( encoding == APPEARANCE_ENC_OS1 )
        ok = read_os1(&w, &rsbuf);
    else
        ok = read_classic(&w, &rsbuf);
    /* A stream that did not fit is a silently wrong appearance, not a short
     * one — the dropped ops are whichever fields came last. */
    if( !ok || w.overflow )
        return -1;
    return w.count;
}

void
PktPlayerAppearance_Init(struct PktPlayerAppearance* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    out->skull_icon = -1;
    out->npc_id = -1;
    out->readyanim = -1;
    out->turnanim = -1;
    out->walkanim = -1;
    out->walkanim_b = -1;
    out->walkanim_l = -1;
    out->walkanim_r = -1;
    out->runanim = -1;
}

static void
apply_anim(
    struct PktPlayerAppearance* out,
    int which,
    int seq_id)
{
    switch( which )
    {
    case APPEARANCE_ANIM_READY:
        out->readyanim = seq_id;
        break;
    case APPEARANCE_ANIM_TURN:
        out->turnanim = seq_id;
        break;
    case APPEARANCE_ANIM_WALK:
        out->walkanim = seq_id;
        break;
    case APPEARANCE_ANIM_WALK_BACK:
        out->walkanim_b = seq_id;
        break;
    case APPEARANCE_ANIM_WALK_LEFT:
        out->walkanim_l = seq_id;
        break;
    case APPEARANCE_ANIM_WALK_RIGHT:
        out->walkanim_r = seq_id;
        break;
    case APPEARANCE_ANIM_RUN:
        out->runanim = seq_id;
        break;
    default:
        break;
    }
}

int
PktPlayerAppearance_ApplyOps(
    struct PktPlayerAppearance* out,
    struct PktAppearanceOp const* ops,
    int op_count)
{
    assert(out);
    assert(ops);

    for( int i = 0; i < op_count; i++ )
    {
        struct PktAppearanceOp const* op = &ops[i];

        switch( op->kind )
        {
        case PKT_APPEARANCE_OP_GENDER:
            out->gender = op->_value;
            break;
        case PKT_APPEARANCE_OP_HEAD_ICON:
            out->headicon = op->_value;
            break;
        case PKT_APPEARANCE_OP_SKULL_ICON:
            out->skull_icon = op->_value;
            break;
        case PKT_APPEARANCE_OP_SLOT:
            if( op->_slot.index < APPEARANCE_SLOT_COUNT )
            {
                if( op->_slot.layer == APPEARANCE_LAYER_IDENTKIT )
                    out->identkit[op->_slot.index] = op->_slot.packed;
                else
                    out->slots[op->_slot.index] = op->_slot.packed;
            }
            break;
        case PKT_APPEARANCE_OP_TRANSMOG:
            out->npc_id = op->_value;
            break;
        case PKT_APPEARANCE_OP_COLOUR:
            if( op->_indexed.index >= 0 && op->_indexed.index < APPEARANCE_COLOUR_COUNT )
                out->colors[op->_indexed.index] = op->_indexed.value;
            break;
        case PKT_APPEARANCE_OP_BAS_ANIM:
            apply_anim(out, op->_indexed.index, op->_indexed.value);
            break;
        case PKT_APPEARANCE_OP_NAME:
            snprintf(out->name, sizeof(out->name), "%s", op->_text.text);
            break;
        case PKT_APPEARANCE_OP_COMBAT_LEVEL:
            out->combat_level = op->_value;
            break;
        case PKT_APPEARANCE_OP_SKILL_LEVEL:
            out->skill_level = op->_value;
            break;
        case PKT_APPEARANCE_OP_HIDDEN:
            out->hidden = op->_value;
            break;
        case PKT_APPEARANCE_OP_NAME_EXTRA:
            if( op->_text.index >= 0 && op->_text.index < 3 )
                snprintf(
                    out->name_extra[op->_text.index],
                    sizeof(out->name_extra[op->_text.index]),
                    "%s",
                    op->_text.text);
            break;
        case PKT_APPEARANCE_OP_PRONOUN:
            out->pronoun = op->_value;
            break;
        case PKT_APPEARANCE_OP_NONE:
        default:
            break;
        }
    }
    return 1;
}

int
PktPlayerAppearance_DecodeAs(
    struct PktPlayerAppearance* out,
    enum AppearanceEncoding encoding,
    uint8_t const* buf,
    int len)
{
    struct PktAppearanceOp ops[PKT_APPEARANCE_OPS_MAX];
    int op_count;

    assert(out);

    op_count = pkt_appearance_read(encoding, buf, len, ops, PKT_APPEARANCE_OPS_MAX);
    if( op_count < 0 )
        return 0;

    PktPlayerAppearance_Init(out);
    return PktPlayerAppearance_ApplyOps(out, ops, op_count);
}

int
PktPlayerAppearance_Decode(
    struct PktPlayerAppearance* out,
    uint8_t const* buf,
    int len)
{
    return PktPlayerAppearance_DecodeAs(out, APPEARANCE_ENC_CLASSIC, buf, len);
}
