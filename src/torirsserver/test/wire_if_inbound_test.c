/*
 * Focused golden-byte tests for revision-239 interface callbacks.
 *
 * These arrays are the bytes written by the authoritative deob's class617
 * primitives, not round trips through a second implementation. In particular,
 * IF_SCRIPT_TRIGGER's frame and fixed fields come from Statics.method9637:
 *
 *   p2(VAR_SHORT length), p2Alt3(child), p2(object), p4LE(component),
 *   p4LE(crc), then ZigZag/LEB128 ints or NUL strings selected by crc's
 *   signature.
 *
 * The live session consumes that first p2 before translation. Fixtures retain
 * it as `*_frame`, assert it, then hand only `frame + 2` to the decoder. This
 * prevents a direct-decoder test from accidentally exercising a boundary the
 * real server can never present.
 */

#include "torirsserver/wire/osrs239/osrs239_inbound.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "torirsserver/wire/osrs239/osrs239_prots.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int checks;
static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        checks++;                                                                                  \
        if( !(cond) )                                                                              \
        {                                                                                          \
            failures++;                                                                            \
            fprintf(stderr, "FAIL: ");                                                             \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fprintf(stderr, "\n");                                                                 \
        }                                                                                          \
    } while( 0 )

static void
check_table(void)
{
    struct Expected
    {
        int code;
        int name;
        int length;
    } expected[] = {
        { 56, PKTOUT_NAME_IF_SCRIPT_TRIGGER,         RSPROT_VARU16 },
        { 26, PKTOUT_NAME_RESUME_P_NAMEDIALOG,       RSPROT_VARU8  },
        { 64, PKTOUT_NAME_RESUME_P_STRINGDIALOG,     RSPROT_VARU8  },
        { 63, PKTOUT_NAME_RESUME_P_COUNTDIALOG_LONG, 8                    },
        { 32, PKTOUT_NAME_RESUME_P_OBJDIALOG,        2                    },
    };

    for( size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++ )
    {
        int const name = wire_prot_out_name(&g_osrs239_prots, expected[i].code);
        int const length = wire_prot_out_size(&g_osrs239_prots, expected[i].code);

        CHECK(
            wire_prot_out_protname(&g_osrs239_prots, expected[i].code) != NULL,
            "opcode %d has a table row",
            expected[i].code);
        CHECK(
            name == expected[i].name,
            "opcode %d canonical name is %d (got %d)",
            expected[i].code,
            expected[i].name,
            name);
        CHECK(
            length == expected[i].length,
            "opcode %d length is %d (got %d)",
            expected[i].code,
            expected[i].length,
            length);
    }
}

static void
check_buttons(void)
{
    /* 860:17, slot 27, item 314, component op 10. This is the case the old
     * OPHELD1..5 fan-out discarded solely because an object was present. */
    static const uint8_t item_op10[] = {
        0x03, 0x5c, 0x00, 0x11, 0x00, 0x1b, 0x01, 0x3a, 0x0a,
    };
    /* The same endpoint selecting submenu entry 9 of op 3. */
    static const uint8_t subop[] = {
        0x03, 0x5c, 0x00, 0x11, 0x00, 0x07, 0x10, 0x37, 0x03, 0x09,
    };
    /* inventory:items (149:0), slot 5, shortbow 841. Generic Use occupies op
     * 1, so Wield is modern op 3 but classic OPHELD2. */
    static const uint8_t backpack_wield[] = {
        0x00, 0x95, 0x00, 0x00, 0x00, 0x05, 0x03, 0x49, 0x03,
    };
    /* Dreadfowl pouch (46000), backpack slot 0, its cache iop4 Summon. The
     * scripted rev239 backpack maps iop4 to wire op 6, which must fan back
     * out to the content's classic OPHELD4 trigger. */
    static const uint8_t backpack_dreadfowl_summon[] = {
        0x00, 0x95, 0x00, 0x00, 0x00, 0x00, 0xb3, 0xb0, 0x06,
    };
    static const int backpack_objtype_ops[] = { 2, 3, 4, 6, 7 };
    struct WireIfButton got;
    uint8_t translated[32];
    int translated_len = -1;
    int name;

    CHECK(
        wire_if_button_decode(item_op10, sizeof(item_op10), 0, &got),
        "IF_BUTTONX golden bytes decode");
    CHECK(
        got.component_id == 0x035c0011 && got.sub == 27 && got.object_id == 314 && got.op == 10 &&
            got.subop == -1,
        "IF_BUTTONX retains uid/sub/object/op and no synthetic subop");
    CHECK(
        wire_if_button_route(&got) == WIRE_IF_ROUTE_COMPONENT,
        "item-backed op 10 routes as IF_BUTTON10, not nonexistent OPHELD10");
    name = osrs239_inbound_translate(
        47,
        PKTOUT_NAME_IF_BUTTONX,
        item_op10,
        sizeof(item_op10),
        translated,
        sizeof(translated),
        &translated_len);
    CHECK(name == PKTOUT_NAME_IF_BUTTONX, "item-backed op 10 routes through the unified callback");
    {
        struct WireIfButton body;

        /* The canonical body (wire_in_if_button): the obj four bytes. */
        CHECK(
            translated_len == 11 && wire_if_button_read_body(translated, translated_len, 0, &body) &&
                body.component_id == got.component_id && body.sub == got.sub &&
                body.object_id == got.object_id && body.op == got.op,
            "item-backed op 10 remains lossless");
    }

    CHECK(wire_if_button_decode(subop, sizeof(subop), 1, &got), "IF_SUBOP golden bytes decode");
    CHECK(
        got.object_id == 4151 && got.op == 3 && got.subop == 9,
        "IF_SUBOP preserves its trailing submenu index");
    CHECK(
        wire_if_button_route(&got) == WIRE_IF_ROUTE_OPHELD,
        "item submenu op 3 takes the object-backed route");
    name = osrs239_inbound_translate(
        40,
        PKTOUT_NAME_IF_SUBOP,
        subop,
        sizeof(subop),
        translated,
        sizeof(translated),
        &translated_len);
    {
        struct WireIfButton body;

        CHECK(
            name == PKTOUT_NAME_IF_SUBOP && translated_len == 12 &&
                wire_if_button_read_body(translated, translated_len, 1, &body) &&
                body.object_id == 4151 && body.op == 3 && body.subop == 9,
            "IF_SUBOP routes without dropping byte 10");
    }

    CHECK(
        wire_if_button_decode(backpack_wield, sizeof(backpack_wield), 0, &got) &&
            wire_if_button_backpack_op(&got) == 2,
        "backpack Wield modern op 3 normalizes to classic OPHELD2");
    for( size_t i = 0; i < sizeof(backpack_objtype_ops) / sizeof(backpack_objtype_ops[0]); i++ )
    {
        got.op = backpack_objtype_ops[i];
        CHECK(
            wire_if_button_backpack_op(&got) == (int)i + 1,
            "backpack modern op %d normalizes to classic OPHELD%zu",
            backpack_objtype_ops[i],
            i + 1);
    }
    got.op = 5;
    CHECK(
        wire_if_button_backpack_op(&got) == 0,
        "backpack component op 5 is not misrouted as classic OPHELD4");
    CHECK(
        wire_if_button_decode(
            backpack_dreadfowl_summon, sizeof(backpack_dreadfowl_summon), 0, &got) &&
            got.object_id == 46000 && got.op == 6 && wire_if_button_backpack_op(&got) == 4,
        "Dreadfowl iop4 Summon wire op 6 normalizes to classic OPHELD4");
    got.op = 10;
    CHECK(
        wire_if_button_backpack_op(&got) == 0,
        "backpack Examine is not misrouted as a classic OPHELD action");

    {
        uint8_t bad[sizeof(item_op10)];
        memcpy(bad, item_op10, sizeof(bad));
        bad[8] = 11;
        CHECK(
            osrs239_inbound_translate(
                47,
                PKTOUT_NAME_IF_BUTTONX,
                bad,
                sizeof(bad),
                translated,
                sizeof(translated),
                &translated_len) == PKTOUT_NAME_NONE,
            "out-of-range component op is rejected");
    }
}

/*
 * A revision-239 IF_SCRIPT_TRIGGER payload as the world reads it: through
 * 239's translate into the canonical body (a four-byte obj), then decoded.
 * The canonical body is held until the next call, as `typed_bytes` points
 * into it.
 */
static int
decode_239(
    const uint8_t* raw,
    int raw_len,
    const char* signature,
    struct WireIfScriptTrigger* out)
{
    static uint8_t canonical[256];
    int canonical_len = -1;

    if( osrs239_inbound_translate(56, PKTOUT_NAME_IF_SCRIPT_TRIGGER, raw, raw_len, canonical,
                                  (int)sizeof(canonical), &canonical_len) !=
        PKTOUT_NAME_IF_SCRIPT_TRIGGER )
        return 0;
    return wire_if_script_trigger_decode(canonical, canonical_len, signature, out);
}

static void
check_script_trigger(void)
{
    /* script9189: _2929(1707091816, 860:17, -1, quest=300, "i").
     * inner=12 fixed + 2 typed; child -1 under p2Alt3 is 7f ff; component and
     * crc are little-endian; 300 -> ZigZag 600 -> d8 04. */
    static const uint8_t skill_guide_frame[] = {
        0x00, 0x0e, 0x7f, 0xff, 0xff, 0xff, 0x11, 0x00,
        0x5c, 0x03, 0x68, 0x27, 0xc0, 0x65, 0xd8, 0x04,
    };
    /* A second golden primitive fixture for typed ordering: child=42,
     * object=314, component=0x12345678, crc=0x89abcdef,
     * values (-65, "Rune", 42) under signature "isi". */
    static const uint8_t mixed_frame[] = {
        0x00, 0x14, 0xaa, 0x00, 0x01, 0x3a, 0x78, 0x56, 0x34, 0x12, 0xef,
        0xcd, 0xab, 0x89, 0x81, 0x01, 0x52, 0x75, 0x6e, 0x65, 0x00, 0x54,
    };
    const uint8_t* skill_guide = skill_guide_frame + 2;
    int skill_guide_len = (int)sizeof(skill_guide_frame) - 2;
    const uint8_t* mixed = mixed_frame + 2;
    int mixed_len = (int)sizeof(mixed_frame) - 2;
    struct WireIfScriptTrigger got;
    uint8_t translated[64];
    int translated_len = -1;

    CHECK(
        ((int)skill_guide_frame[0] << 8 | skill_guide_frame[1]) == skill_guide_len &&
            ((int)mixed_frame[0] << 8 | mixed_frame[1]) == mixed_len,
        "golden VAR_SHORT frames state the payload lengths consumed by the session");
    CHECK(
        decode_239(skill_guide, skill_guide_len, NULL, &got),
        "IF_SCRIPT_TRIGGER fixed fields decode without guessing a signature");
    CHECK(
        got.component_id == 56360977 && got.child == -1 && got.object_id == WIRE_IF_OBJ_NONE &&
            got.crc == 1707091816 && got.typed_len == 2 && got.typed_bytes[0] == 0xd8 &&
            got.typed_bytes[1] == 0x04,
        "unknown-signature representation retains all fixed fields and typed bytes");
    CHECK(
        decode_239(skill_guide, skill_guide_len, "i", &got) &&
            got.value_count == 1 && got.values[0].kind == WIRE_IF_SCRIPT_INT &&
            got.values[0].as.integer == 300,
        "known skill-guide signature decodes quest id 300");
    {
        int32_t sub;
        int32_t object_id;
        uint8_t canonical[64];
        int canonical_len = -1;

        CHECK(
            osrs239_inbound_translate(56, PKTOUT_NAME_IF_SCRIPT_TRIGGER, skill_guide,
                                      skill_guide_len, canonical, (int)sizeof(canonical),
                                      &canonical_len) == PKTOUT_NAME_IF_SCRIPT_TRIGGER &&
                wire_if_script_trigger_skill_guide_sub(canonical, canonical_len, 56360977, &sub,
                                                       &object_id) &&
                sub == 300 && object_id == WIRE_IF_OBJ_NONE,
            "script9189 routes typed quest id as IF_BUTTON1 sub");
    }
    CHECK(
        osrs239_inbound_translate(
            56,
            PKTOUT_NAME_IF_SCRIPT_TRIGGER,
            skill_guide,
            skill_guide_len,
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_IF_SCRIPT_TRIGGER &&
            translated_len == skill_guide_len + 2 &&
            memcmp(translated + 6, skill_guide + 4, (size_t)skill_guide_len - 4) == 0 &&
            translated[2] == 0xff && translated[3] == 0xff && translated[4] == 0xff &&
            translated[5] == 0xff,
        "IF_SCRIPT_TRIGGER reaches its canonical router, its obj four bytes (-1)");

    CHECK(
        decode_239(mixed, mixed_len, "isi", &got),
        "mixed typed values decode under their crc-selected signature");
    CHECK(
        got.child == 42 && got.object_id == 314 && got.component_id == 0x12345678 &&
            (uint32_t)got.crc == 0x89abcdefu,
        "mixed fixture fixed fields preserve every golden byte order");
    CHECK(
        got.value_count == 3 && got.values[0].as.integer == -65 &&
            got.values[1].kind == WIRE_IF_SCRIPT_STRING && got.values[1].as.string.len == 4 &&
            memcmp(got.values[1].as.string.bytes, "Rune", 4) == 0 && got.values[2].as.integer == 42,
        "ZigZag ints and NUL string retain typed order");

    {
        uint8_t truncated[sizeof(skill_guide_frame) - 3];
        memcpy(truncated, skill_guide, sizeof(truncated));
        CHECK(
            !decode_239(truncated, sizeof(truncated), "i", &got),
            "truncated typed integer is rejected after real framing");
    }
    CHECK(
        !decode_239(skill_guide, skill_guide_len, "s", &got),
        "wrong signature cannot silently consume an integer tail");

    {
        /* torirs_jigsaw_piece_drop.cs2: if_script_trigger(-1829057600,
         * interface_922:7, 5, 5, 194, 121, 0, "iiii") -- piece 5 dropped at
         * 194,121 unturned. Child 5 under p2Alt3 is 85 00; no object (ff ff);
         * 922:7 and the crc little-endian; 5 -> 0a, 194 -> 388 -> 84 03,
         * 121 -> 242 -> f2 01, 0 -> 00. */
        static const uint8_t jigsaw[] = {
            0x85, 0x00, 0xff, 0xff, 0x07, 0x00, 0x9a, 0x03, 0xc0, 0xcb, 0xfa, 0x92,
            0x0a, 0x84, 0x03, 0xf2, 0x01, 0x00,
        };

        CHECK(
            decode_239(jigsaw, (int)sizeof(jigsaw), "iiii", &got) &&
                got.crc == WIRE_JIGSAW_TRIGGER_CRC && got.component_id == (922 << 16 | 7) &&
                got.child == 5 && got.value_count == 4 && got.values[0].as.integer == 5 &&
                got.values[1].as.integer == 194 && got.values[2].as.integer == 121 &&
                got.values[3].as.integer == 0,
            "jigsaw piece report decodes piece, x, y, rotation under its crc's signature");
        CHECK(
            !decode_239(jigsaw, (int)sizeof(jigsaw), "iii", &got),
            "jigsaw report under a shorter signature leaves a tail and is rejected");
    }
}

static void
check_resumes(void)
{
    /* Existing callbacks included as control cases: 595:38 under p4Alt3 plus
     * sub -1, and normal p4 count 123456. */
    static const uint8_t pause_body[] = { 0x53, 0x02, 0x26, 0x00, 0xff, 0xff };
    static const uint8_t pause_normalized[] = { 0x02, 0x53, 0x00, 0x26, 0xff, 0xff };
    /* chatmenu:options (219:1), dynamic row 1. The uid is g4Alt3 on the
     * revision-239 wire; the row is the trailing plain g2. */
    static const uint8_t choice_body[] = { 0xdb, 0x00, 0x01, 0x00, 0x00, 0x01 };
    static const uint8_t choice_normalized[] = { 0x00, 0xdb, 0x00, 0x01, 0x00, 0x01 };
    static const uint8_t count_body[] = { 0x00, 0x01, 0xe2, 0x40 };
    static const uint8_t name_body[] = { 'Z', 'e', 'z', 'i', 'm', 'a', 0 };
    static const uint8_t string_body[] = { 'r', 'u', 'n', 'e', 0 };
    static const uint8_t long_body[] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef };
    static const uint8_t object_body[] = { 0xa4, 0x2f };
    struct WireByteString text;
    uint8_t translated[32];
    int translated_len;
    int64_t count;
    int32_t object_id;

    CHECK(
        osrs239_inbound_translate(
            115,
            PKTOUT_NAME_RESUME_PAUSEBUTTON,
            pause_body,
            sizeof(pause_body),
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_RESUME_PAUSEBUTTON &&
            translated_len == (int)sizeof(pause_normalized) &&
            memcmp(translated, pause_normalized, sizeof(pause_normalized)) == 0,
        "RESUME_PAUSEBUTTON decodes p4Alt3 and preserves its dynamic-child sub-id");
    CHECK(
        osrs239_inbound_translate(
            115,
            PKTOUT_NAME_RESUME_PAUSEBUTTON,
            choice_body,
            sizeof(choice_body),
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_RESUME_PAUSEBUTTON &&
            translated_len == (int)sizeof(choice_normalized) &&
            memcmp(translated, choice_normalized, sizeof(choice_normalized)) == 0,
        "chatmenu row 1 retains sub=1 after the golden six-byte decode");
    CHECK(
        osrs239_inbound_translate(
            75,
            PKTOUT_NAME_RESUME_P_COUNTDIALOG,
            count_body,
            sizeof(count_body),
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_RESUME_P_COUNTDIALOG &&
            translated_len == (int)sizeof(count_body) &&
            memcmp(translated, count_body, sizeof(count_body)) == 0,
        "existing RESUME_P_COUNTDIALOG control stays big-endian p4");

    CHECK(
        wire_resume_text_decode(name_body, sizeof(name_body), &text) && text.len == 6 &&
            memcmp(text.bytes, "Zezima", 6) == 0,
        "RESUME_P_NAMEDIALOG gjstr decodes");
    CHECK(
        wire_resume_text_decode(string_body, sizeof(string_body), &text) && text.len == 4 &&
            memcmp(text.bytes, "rune", 4) == 0,
        "RESUME_P_STRINGDIALOG gjstr decodes");
    CHECK(
        wire_resume_count_long_decode(long_body, sizeof(long_body), &count) &&
            (uint64_t)count == UINT64_C(0x0123456789abcdef),
        "RESUME_P_COUNTDIALOG_LONG is big-endian p8");
    CHECK(
        wire_resume_object_decode(object_body, sizeof(object_body), &object_id) &&
            object_id == 42031,
        "RESUME_P_OBJDIALOG is big-endian p2");

#define CHECK_RESUME(opcode, canonical, bytes)                                                     \
    do                                                                                             \
    {                                                                                              \
        translated_len = -1;                                                                       \
        CHECK(                                                                                     \
            osrs239_inbound_translate(                                                             \
                (opcode),                                                                          \
                (canonical),                                                                       \
                (bytes),                                                                           \
                sizeof(bytes),                                                                     \
                translated,                                                                        \
                sizeof(translated),                                                                \
                &translated_len) == (canonical) &&                                                 \
                translated_len == (int)sizeof(bytes) &&                                            \
                memcmp(translated, (bytes), sizeof(bytes)) == 0,                                   \
            "opcode %d routes exact resume body",                                                  \
            (opcode));                                                                             \
    } while( 0 )
    CHECK_RESUME(26, PKTOUT_NAME_RESUME_P_NAMEDIALOG, name_body);
    CHECK_RESUME(64, PKTOUT_NAME_RESUME_P_STRINGDIALOG, string_body);
    CHECK_RESUME(63, PKTOUT_NAME_RESUME_P_COUNTDIALOG_LONG, long_body);
#undef CHECK_RESUME
    /* The obj dialog's canonical body is `p4 obj` (wire_in_resume_object). */
    translated_len = -1;
    CHECK(
        osrs239_inbound_translate(
            32, PKTOUT_NAME_RESUME_P_OBJDIALOG, object_body, sizeof(object_body), translated,
            sizeof(translated), &translated_len) == PKTOUT_NAME_RESUME_P_OBJDIALOG &&
            wire_resume_object_read_body(translated, translated_len, &object_id) &&
            object_id == 42031,
        "opcode 32 routes the obj dialog's canonical body");

    {
        static const uint8_t unterminated[] = { 'n', 'o' };
        CHECK(
            osrs239_inbound_translate(
                26,
                PKTOUT_NAME_RESUME_P_NAMEDIALOG,
                unterminated,
                sizeof(unterminated),
                translated,
                sizeof(translated),
                &translated_len) == PKTOUT_NAME_NONE,
            "unterminated name callback is rejected");
    }
}

static void
check_protocol_adapters(void)
{
    static const uint8_t social[] = { 'Z', 'e', 'z', 'i', 'm', 'a', 0 };
    static const uint8_t social_classic[] = {
        0x00, 0x00, 0x00, 0x00, 0x6c, 0x1a, 0x00, 0xcc,
    };
    static const uint8_t cheat[] = { 'b', 'a', 'n', 'k', 0 };
    static const uint8_t cheat_classic[] = { 'b', 'a', 'n', 'k', '\n' };
    static const uint8_t private_message[] = {
        'Z', 'e', 'z', 'i', 'm', 'a', 0, 0xaa, 0xbb, 0xcc,
    };
    static const uint8_t private_classic[] = {
        0x00, 0x00, 0x00, 0x00, 0x6c, 0x1a, 0x00, 0xcc, 0xaa, 0xbb, 0xcc,
    };
    /* MessagePublic: type, colour, effect, the Huffman text (count, codes),
     * and a clan type after it when the type is 3. The classic body is
     * colour, effect, text. */
    static const uint8_t public_plain[] = { 0x00, 0x02, 0x01, 0x02, 0xaa, 0xbb };
    /* The chat type stays: it tells a friends-chat (2) or clan (3) line from
     * one said aloud. */
    static const uint8_t public_plain_classic[] = { 0x00, 0x02, 0x01, 0x02, 0xaa, 0xbb };
    static const uint8_t public_clan[] = { 0x03, 0x00, 0x00, 0x02, 0xaa, 0xbb, 0x01 };
    static const uint8_t public_clan_classic[] = { 0x03, 0x00, 0x00, 0x02, 0xaa, 0xbb };
    /* Colour 14 carries two pattern bytes, before the text both ways. */
    static const uint8_t public_pattern[] = { 0x00, 0x0e, 0x01, 0x07, 0x23, 0x02, 0xaa, 0xbb };
    static const uint8_t public_no_text[] = { 0x00, 0x0e, 0x01, 0x07, 0x23 };
    static const uint8_t public_no_colour[] = { 0x00, 0x15, 0x00, 0x02, 0xaa, 0xbb };
    /* FRIENDCHAT_JOIN_LEAVE "Z-Kris" (RSProx index 753 [7]) passes through. */
    static const uint8_t fc_join[] = { 'Z', '-', 'K', 'r', 'i', 's', 0x00 };
    /* OpLocT: ctrl, selectedSub, id, selectedCombinedId, z, x, selectedObj. */
    static const uint8_t oploct[] = {
        0x00, 0x00, 0x85, 0x34, 0x12, 0x44, 0x33, 0x22,
        0x11, 0xe7, 0x45, 0x45, 0x23, 0x56, 0x34,
    };
    /* The canonical OPLOCU: tile, p4 loc, then the use-on tail's p4 obj. */
    static const uint8_t oplocu_classic[] = {
        0x23, 0x45, 0x45, 0x67, 0x00, 0x00, 0x12, 0x34,
        0x00, 0x00, 0x34, 0x56, 0x00, 0x05, 0x33, 0x44,
    };
    uint8_t translated[32];
    int translated_len;

#define CHECK_ADAPTER(label, opcode, canonical, body, want_name, want_body)                         \
    do                                                                                              \
    {                                                                                               \
        translated_len = -1;                                                                        \
        CHECK(                                                                                      \
            osrs239_inbound_translate(                                                              \
                (opcode), (canonical), (body), sizeof(body), translated, sizeof(translated),        \
                &translated_len) == (want_name) &&                                                  \
                translated_len == (int)sizeof(want_body) &&                                        \
                memcmp(translated, (want_body), sizeof(want_body)) == 0,                            \
            "%s translates to the classic embedded-server body",                                 \
            (label));                                                                               \
    } while( 0 )

    CHECK_ADAPTER(
        "FRIENDLIST_ADD NUL name", 28, PKTOUT_NAME_FRIENDLIST_ADD, social,
        PKTOUT_NAME_FRIENDLIST_ADD, social_classic);
    CHECK_ADAPTER(
        "CLIENT_CHEAT NUL string", 34, PKTOUT_NAME_CLIENT_CHEAT, cheat,
        PKTOUT_NAME_CLIENT_CHEAT, cheat_classic);
    CHECK_ADAPTER(
        "MESSAGE_PRIVATE named recipient", 111, PKTOUT_NAME_MESSAGE_PRIVATE, private_message,
        PKTOUT_NAME_MESSAGE_PRIVATE, private_classic);
    CHECK_ADAPTER(
        "OPLOCT exact field sequence", 62, PKTOUT_NAME_OPLOCT, oploct,
        PKTOUT_NAME_OPLOCU, oplocu_classic);
    CHECK_ADAPTER(
        "MESSAGE_PUBLIC plain line", 0, PKTOUT_NAME_MESSAGE_PUBLIC, public_plain,
        PKTOUT_NAME_MESSAGE_PUBLIC, public_plain_classic);
    CHECK_ADAPTER(
        "MESSAGE_PUBLIC clan line, its clan type dropped", 0, PKTOUT_NAME_MESSAGE_PUBLIC,
        public_clan, PKTOUT_NAME_MESSAGE_PUBLIC, public_clan_classic);
    CHECK_ADAPTER(
        "MESSAGE_PUBLIC in a pattern of two colours",
        0,
        PKTOUT_NAME_MESSAGE_PUBLIC,
        public_pattern,
        PKTOUT_NAME_MESSAGE_PUBLIC,
        public_pattern);
    CHECK_ADAPTER(
        "FRIENDCHAT_JOIN_LEAVE named channel", 0, PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE, fc_join,
        PKTOUT_NAME_FRIENDCHAT_JOIN_LEAVE, fc_join);
#undef CHECK_ADAPTER
    CHECK(
        osrs239_inbound_translate(
            0,
            PKTOUT_NAME_MESSAGE_PUBLIC,
            public_no_text,
            sizeof(public_no_text),
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_NONE,
        "MESSAGE_PUBLIC that ends with its pattern is dropped");
    CHECK(
        osrs239_inbound_translate(
            0,
            PKTOUT_NAME_MESSAGE_PUBLIC,
            public_no_colour,
            sizeof(public_no_colour),
            translated,
            sizeof(translated),
            &translated_len) == PKTOUT_NAME_NONE,
        "MESSAGE_PUBLIC in a colour past the last pattern (20) is dropped");
}

int
main(void)
{
    for( uint8_t heading = 0; heading < 16; ++heading )
    {
        uint8_t decoded[4] = { 0xff };
        int length = 0;
        int name = osrs239_inbound_translate(44, PKTOUT_NAME_SET_HEADING,
            &heading, 1, decoded, sizeof(decoded), &length);
        CHECK(name == PKTOUT_NAME_SET_HEADING && length == 1 && decoded[0] == heading,
              "SET_HEADING %u must survive the live revision adapter", heading);
    }
    check_table();
    check_buttons();
    check_script_trigger();
    check_resumes();
    check_protocol_adapters();

    fprintf(stderr, "wire-if-inbound: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
