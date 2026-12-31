/*
 * The chatbox's two reports, on every wire this server speaks: what the
 * client's codec for the revision writes, the server's translate_in turns into
 * the one body the world reads (wire_in_bug_report, wire_in_send_snapshot).
 *
 * BUG_REPORT's three fields stand in another order, and its type byte under
 * another transform, at 239, 241, 242 and 243, so a body read by the wrong
 * revision's layout frames well and says something else. SEND_SNAPSHOT is one
 * layout everywhere. osrs1 has no bug report. osrs230 is left out: its inbound
 * table is this repository's own (wire/osrs230/packetout.h) and has neither.
 *
 * A body cut short, or with a byte too many, must be refused by the wire: the
 * world asserts what it is handed.
 *
 *   make -C src test-wire-report
 */
#include "../torirs_server_wire.h"
#include "../wire/core/wire_in.h"
#include "net/rev/pktnames.h"
#include "packets/bug_report.h"
#include "packets/send_snapshot.h"
#include "rsprot_buf.h"
#include "rsprot_exec.h"
#include "rsprot_rev.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* wire,
    const char* what)
{
    g_checks++;
    if( condition )
        return;
    g_failures++;
    printf("  FAIL %s: %s\n", wire, what);
}

/* The wire's opcode for a client packet, found as the session finds a name. */
static int
opcode_of(
    const struct ToriRSServerWire* wire,
    int name)
{
    for( int opcode = 0; opcode < 256; opcode++ )
    {
        if( wire->packetout_name(opcode) == name )
            return opcode;
    }
    return -1;
}

static int
encode(
    const struct ToriRSServerWire* wire,
    const RsprotVersionRange* table,
    int count,
    void* message,
    uint8_t* out,
    int cap)
{
    /* 0 for a wire that writes by hand (239, osrs1): its plain revision. */
    RsprotRev const rev =
        wire->rsprot_rev ? (RsprotRev){ wire->rsprot_rev } : rsprot_osrs(wire->revision);
    RsprotCodecFn codec = rsprot_version_pick(table, count, rev);
    struct RsprotBuf buf;
    RsprotExec x;

    if( !codec )
        return -1;
    rsprot_buf_wrap(&buf, out, (size_t)cap);
    rsprot_exec_encode(&x, &buf);
    codec(&x, message);
    assert(rsprot_exec_ok(&x));
    return (int)buf.wpos;
}

static void
check_bug(const struct ToriRSServerWire* wire)
{
    MsgBugReport m = { 7, "The door <lt>shut<gt>, twice.", "Open it|again" };
    uint8_t body[1200];
    uint8_t got[1200];
    uint8_t want[1200];
    struct RsprotBuf w;
    int const opcode = opcode_of(wire, PKTOUT_NAME_BUG_REPORT);
    int const len =
        encode(wire, rsprot_bug_report_in, rsprot_bug_report_in_count, &m, body, (int)sizeof(body));
    int got_len = 0;

    if( wire->revision == 1 )
    {
        check(opcode < 0 && len < 0, wire->name, "the 2007 client has no bug report");
        return;
    }
    check(opcode >= 0, wire->name, "BUG_REPORT has an opcode");
    check(wire->packetout_size(opcode) == -2, wire->name, "BUG_REPORT is a var-short packet");
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_BUG_REPORT, body, len, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_BUG_REPORT,
        wire->name,
        "BUG_REPORT is read");
    rsprot_buf_wrap(&w, want, sizeof(want));
    wire_in_bug_report(&w, m.type, m.description, m.instructions);
    check(
        got_len == (int)w.wpos && memcmp(got, want, w.wpos) == 0,
        wire->name,
        "BUG_REPORT's type, description and instructions, each in its place");
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_BUG_REPORT, body, len - 1, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_NONE,
        wire->name,
        "a BUG_REPORT cut short is refused");
    body[len] = 0;
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_BUG_REPORT, body, len + 1, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_NONE,
        wire->name,
        "a BUG_REPORT with a byte too many is refused");
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_BUG_REPORT, body, 0, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_NONE,
        wire->name,
        "an empty BUG_REPORT is refused");
}

static void
check_snapshot(const struct ToriRSServerWire* wire)
{
    MsgSendSnapshot m = { "Some Name", 15, 1 };
    MsgSendSnapshot nobody = { "", 15, 0 };
    static const uint8_t want[] = { 'S', 'o', 'm', 'e', ' ', 'N', 'a', 'm', 'e', 0, 15, 1 };
    uint8_t body[64];
    uint8_t got[64];
    int const opcode = opcode_of(wire, PKTOUT_NAME_SEND_SNAPSHOT);
    int len = encode(
        wire, rsprot_send_snapshot_in, rsprot_send_snapshot_in_count, &m, body, (int)sizeof(body));
    int got_len = 0;

    check(opcode >= 0, wire->name, "SEND_SNAPSHOT has an opcode");
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_SEND_SNAPSHOT, body, len, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_SEND_SNAPSHOT,
        wire->name,
        "SEND_SNAPSHOT is read");
    check(
        got_len == (int)sizeof(want) && memcmp(got, want, sizeof(want)) == 0,
        wire->name,
        "SEND_SNAPSHOT's name, rule and mute");
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_SEND_SNAPSHOT, body, len - 1, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_NONE,
        wire->name,
        "a SEND_SNAPSHOT cut short is refused");
    len = encode(
        wire,
        rsprot_send_snapshot_in,
        rsprot_send_snapshot_in_count,
        &nobody,
        body,
        (int)sizeof(body));
    check(
        wire->translate_in(
            opcode, PKTOUT_NAME_SEND_SNAPSHOT, body, len, got, (int)sizeof(got), &got_len) ==
            PKTOUT_NAME_NONE,
        wire->name,
        "a SEND_SNAPSHOT that names nobody is refused");
}

int
main(void)
{
    for( int i = 0; i < ToriRSServer_WireCount(); i++ )
    {
        const struct ToriRSServerWire* wire = ToriRSServer_WireAt(i);

        if( wire->revision == 230 )
            continue;
        check_bug(wire);
        check_snapshot(wire);
        printf("wire-report: %s\n", wire->name);
    }
    printf("wire-report: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
