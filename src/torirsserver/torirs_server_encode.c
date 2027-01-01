/*
 * Every server->client packet the mock sends.
 *
 * All encoding goes through rsprot's buffer (3rd/rsprot/src/rsprot_buf.h), which
 * is why the byte-order variants read as intent (`rsprot_p2_12_add128`) rather
 * than as two hand-spelled `p1` calls, and why the info bitstreams can be
 * written with `rsprot_pbits` instead of a bespoke bit packer. Every packet is
 * written into one static scratch block, so nothing here allocates.
 *
 * Two of these are bitstreams rather than field lists — PLAYER_INFO and
 * NPC_INFO — and they are the packets worth reading carefully. Both end their
 * bit section with a terminator whose only job is to stop the client's decode
 * loop before it walks into the byte-aligned extended-info section that
 * follows. Skipping the terminator is the classic way to make a stream decode
 * as garbage entities.
 */
#include "mem/torirs_mem.h"
#include "torirs_server.h"
#include "torirs_server_recording.h"

#include "torirs_server_content.h"
#include "torirs_server_ids.h"
#include "torirs_server_mapinstance.h"
#include "torirs_server_mapkeys.h"
#include "torirs_server_session.h"
#include "torirs_server_vessel.h"
#include "torirsserver/wire/core/wire_runclientscript.h"
#include "streams/player_info_write.h"
#include "streams/npc_info_write.h"
#include "streams/npc_info_layout.h"
#include "streams/player_info_layout.h"
#include "streams/worldentity_info_layout.h"
#include "streams/face_write.h"

#include "net/isaac.h"
#include "net/torirs_control.h"
#include "net/login/login_osrs_block.h"
#include "net/jbase37.h"
#include "torirs_server_friends.h"
#include "net/chat_huffman.h"

/* The client's framing table, for the length check in ToriRSServer_Send. */
#include "torirsserver/torirs_server_scene.h"
#include "torirs_server_control.h"
#include "torirsserver/wire/osrs230/packetin.h"
/* The appearance vocabulary and every wire spelling of it — the writers below
 * choose an encoding, never a tag. */
#include "net/rev/packets/pkt_player_appearance.h"

#include "ss_trigger.h"

#include "rsprot_buf.h"
#include "rsprot_exec.h"
#include "packets/rebuild_normal.h"
#include "packets/rebuild_region.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int v5_face_from_classic(
    struct RsprotFace* face,
    struct ToriRSServerPlayer const* recipient,
    uint32_t classic,
    uint32_t entity_mask,
    uint32_t coord_mask,
    int face_entity,
    int face_x,
    int face_z,
    int force_latch);

/*
 * The packets this server can send, as CANONICAL names rather than wire
 * opcodes.
 *
 * These used to be literal rev-230 opcodes, one `enum` of 50 numbers, and that
 * was a second copy of what `src/torirsserver/wire/osrs230/packetin.h` already said. The
 * numbers now come from the wire adapter (torirs_server_wire.h) at send time, which
 * is what lets one build speak either revision -- and, less obviously, what
 * removes the chance of the two copies disagreeing.
 *
 * Every call site below is unchanged. `ToriRSServer_Send` takes what used to be an
 * opcode and is now a name, resolves it through `world->wire`, and records the
 * RESOLVED opcode in the packet capture -- so the selftest's assertions, which
 * are written against wire numbers like 120 and 108, still mean what they
 * meant, and still pass unchanged at revision 230. That is the property that
 * makes this refactor checkable rather than merely plausible.
 */
enum
{
    OP_SET_MAP_FLAG = PKT_NAME_UNSET_MAP_FLAG,
    OP_HINT_ARROW = PKT_NAME_HINT_ARROW,
    OP_CHAT_FILTER_SETTINGS = PKT_NAME_CHAT_FILTER_SETTINGS,
    OP_IF_OPENSUB = PKT_NAME_IF_OPENSUB,
    OP_FRIENDLIST_LOADED = PKT_NAME_FRIENDLIST_LOADED,
    OP_UPDATE_IGNORELIST = PKT_NAME_UPDATE_IGNORELIST,
    OP_MESSAGE_PRIVATE = PKT_NAME_MESSAGE_PRIVATE,
    OP_UPDATE_FRIENDLIST = PKT_NAME_UPDATE_FRIENDLIST,
    OP_UPDATE_INV_FULL = PKT_NAME_UPDATE_INV_FULL,
    OP_PLAYER_INFO = PKT_NAME_PLAYER_INFO,
    OP_UPDATE_RUNWEIGHT = PKT_NAME_UPDATE_RUNWEIGHT,
    OP_VARP_SMALL = PKT_NAME_VARP_SMALL,
    OP_UPDATE_INV_PARTIAL = PKT_NAME_UPDATE_INV_PARTIAL,
    OP_IF_SETEVENTS = PKT_NAME_IF_SETEVENTS,
    OP_IF_SETTEXT = PKT_NAME_IF_SETTEXT,
    OP_IF_SETNPCHEAD = PKT_NAME_IF_SETNPCHEAD,
    OP_IF_SETPLAYERHEAD = PKT_NAME_IF_SETPLAYERHEAD,
    OP_IF_SETANIM = PKT_NAME_IF_SETANIM,
    OP_IF_SETCOLOUR = PKT_NAME_IF_SETCOLOUR,
    OP_IF_SETHIDE = PKT_NAME_IF_SETHIDE,
    OP_IF_SETMODEL = PKT_NAME_IF_SETMODEL,
    OP_IF_SETOBJECT = PKT_NAME_IF_SETOBJECT,
    OP_IF_SETPOSITION = PKT_NAME_IF_SETPOSITION,
    OP_IF_SETSCROLLPOS = PKT_NAME_IF_SETSCROLLPOS,
    OP_IF_SETROTATESPEED = PKT_NAME_IF_SETROTATESPEED,
    OP_IF_SETANGLE = PKT_NAME_IF_SETANGLE,
    OP_IF_SETNPCHEAD_ACTIVE = PKT_NAME_IF_SETNPCHEAD_ACTIVE,
    OP_IF_SETPLAYERMODEL_BASECOLOUR = PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR,
    OP_IF_SETPLAYERMODEL_BODYTYPE = PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE,
    OP_IF_SETPLAYERMODEL_OBJ = PKT_NAME_IF_SETPLAYERMODEL_OBJ,
    OP_IF_SETPLAYERMODEL_SELF = PKT_NAME_IF_SETPLAYERMODEL_SELF,
    OP_IF_CLOSESUB = PKT_NAME_IF_CLOSESUB,
    OP_IF_MOVESUB = PKT_NAME_IF_MOVESUB,
    OP_IF_RESYNC_V2 = PKT_NAME_IF_RESYNC_V2,
    OP_IF_CLEARINV = PKT_NAME_IF_CLEARINV,
    OP_UPDATE_INV_STOP_TRANSMIT = PKT_NAME_UPDATE_INV_STOP_TRANSMIT,
    OP_RUNCLIENTSCRIPT = PKT_NAME_RUNCLIENTSCRIPT,
    OP_P_COUNTDIALOG = PKT_NAME_P_COUNTDIALOG,
    OP_IF_OPENTOP = PKT_NAME_IF_OPENTOP,
    OP_REBUILD_NORMAL = PKT_NAME_REBUILD_NORMAL,
    OP_REBUILD_REGION = PKT_NAME_REBUILD_REGION,
    OP_UPDATE_RUNENERGY = PKT_NAME_UPDATE_RUNENERGY,
    OP_MESSAGE_GAME = PKT_NAME_MESSAGE_GAME,
    OP_NPC_INFO = PKT_NAME_NPC_INFO,
    OP_SET_NPC_UPDATE_ORIGIN = PKT_NAME_SET_NPC_UPDATE_ORIGIN,
    OP_SET_ACTIVE_WORLD = PKT_NAME_SET_ACTIVE_WORLD,
    OP_SERVER_TICK_END = PKT_NAME_SERVER_TICK_END,
    OP_UPDATE_STAT = PKT_NAME_UPDATE_STAT,
    OP_UPDATE_PID = PKT_NAME_UPDATE_PID,
    OP_VARP_LARGE = PKT_NAME_VARP_LARGE,
    OP_UPDATE_ZONE_PARTIAL_FOLLOWS = PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS,
    OP_UPDATE_ZONE_FULL_FOLLOWS = PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS,
    OP_UPDATE_ZONE_PARTIAL_ENCLOSED = PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED,
    OP_LOC_ADD_CHANGE = PKT_NAME_LOC_ADD_CHANGE,
    OP_LOC_DEL = PKT_NAME_LOC_DEL,
    OP_LOC_ANIM = PKT_NAME_LOC_ANIM,
    OP_LOC_MERGE = PKT_NAME_LOC_MERGE,
    OP_OBJ_ADD = PKT_NAME_OBJ_ADD,
    OP_OBJ_DEL = PKT_NAME_OBJ_DEL,
    OP_OBJ_COUNT = PKT_NAME_OBJ_COUNT,
    OP_MAP_PROJANIM = PKT_NAME_MAP_PROJANIM,
    OP_SCRIPTEDPROJ_ADD = PKT_NAME_SCRIPTEDPROJ_ADD,
    OP_MAP_ANIM = PKT_NAME_MAP_ANIM,
    OP_MAP_ANIM_SPECIFIC = PKT_NAME_MAP_ANIM_SPECIFIC,
    OP_SOUND_AREA = PKT_NAME_SOUND_AREA,
    OP_SET_PLAYER_OP = PKT_NAME_SET_PLAYER_OP,
    OP_CAM_RESET = PKT_NAME_CAM_RESET,
    OP_VARP_SYNC = PKT_NAME_VARP_SYNC,
    OP_CAM_MOVETO = PKT_NAME_CAM_MOVETO,
    OP_CAM_LOOKAT = PKT_NAME_CAM_LOOKAT,
    OP_CAM_MOVETO_CYCLES = PKT_NAME_CAM_MOVETO_CYCLES,
    OP_CAM_ROTATETO_COORDINATE = PKT_NAME_CAM_ROTATETO_COORDINATE,
    OP_CAM_SHAKE = PKT_NAME_CAM_SHAKE,
    OP_CAM_UNLOCK = PKT_NAME_CAM_UNLOCK,
    OP_SYNTH_SOUND = PKT_NAME_SYNTH_SOUND,
    OP_MIDI_SONG = PKT_NAME_MIDI_SONG,
    OP_MIDI_SONG_STOP = PKT_NAME_MIDI_SONG_STOP,
    OP_MIDI_SONG_WITHSECONDARY = PKT_NAME_MIDI_SONG_WITHSECONDARY,
    OP_MIDI_JINGLE = PKT_NAME_MIDI_JINGLE,
    OP_UPDATE_STOCKMARKET_SLOT = PKT_NAME_UPDATE_STOCKMARKET_SLOT,
    OP_VARP_LONG = PKT_NAME_VARP_LONG,
    OP_AMBIENTSOUND_START = PKT_NAME_AMBIENTSOUND_START,
    OP_AMBIENTSOUND_STOP = PKT_NAME_AMBIENTSOUND_STOP,
    OP_TRIGGER_ONDIALOGABORT = PKT_NAME_TRIGGER_ONDIALOGABORT,
    /* Sailing (docs/archive/2026-08/SAILING_PLAN.md S2). Revision 230 has no such packets at
     * all, so `ToriRSServer_WireOpcode` answers -1 there and the send is
     * dropped — the refusal the wire convention wants. */
    OP_REBUILD_WORLDENTITY = PKT_NAME_REBUILD_WORLDENTITY,
    OP_WORLDENTITY_INFO = PKT_NAME_WORLDENTITY_INFO,
};
/* One packet's worth of scratch, reused by every send; sized for the largest
 * packet the mock produces (a full REBUILD_NORMAL key block). */
static uint8_t g_packet_memory[64 * 1024];

static void
open_packet(
    struct RsprotBuf* buf,
    size_t capacity)
{
    assert(capacity <= sizeof(g_packet_memory));
    rsprot_buf_wrap(buf, g_packet_memory, (int32_t)capacity);
}

/* The revision-230 protocol's text: the bytes, then '\n'. */
static void
put_text_nl(
    struct RsprotBuf* buf,
    const char* text)
{
    assert(text);
    rsprot_pstrnl(buf, (const uint8_t*)text, (int32_t)strlen(text));
}

/*
 * The old `opcode_name` switch lived here: a second table of the same 50
 * packets, keyed on wire opcode. It went with the opcodes -- a name for a
 * canonical packet is `ToriRSServer_WirePktName`, and there is one of those.
 */

/*
 * A fixed-length packet's framing comes from the client's table, not from what
 * was written here: send one byte short and the client's reader takes the next
 * packet's opcode as the missing field, so the stream desyncs at some unrelated
 * packet later on and the encoder that was actually wrong is nowhere in sight.
 * The table is right there in the client tree, so check against it rather than
 * waiting for the symptom.
 */
static void
check_frame_length(
    const struct ToriRSServerWire* wire,
    int pkt_name,
    int opcode,
    int len,
    int var)
{
    int framed;
    /* Through the wire adapter rather than the 230 table directly: the whole
     * point of the check is "does what this encoder wrote match what THIS
     * client frames", and which client that is now depends on the revision. */
    int expect;

    framed = wire->payload_size ? wire->payload_size(opcode) : 0;
    expect = framed == PKTIN_LENGTH_VARU8 ? 1 : framed == PKTIN_LENGTH_VARU16 ? 2 : 0;

    /*
     * The LENGTH CLASS is checked before the length, and it is the check that
     * matters more.
     *
     * A fixed packet written at the wrong size costs one packet: the client
     * reads the declared number of bytes either way and the next opcode is
     * still on a boundary. Writing the wrong CLASS costs the connection --
     * a one-byte length where the client reads two (or none) leaves every
     * subsequent byte offset, so the client reads payload as opcodes until it
     * hits something fatal and drops the socket. Nothing about that failure
     * points back at the packet that caused it, and the packet itself was
     * perfectly formed.
     *
     * This used to `return` whenever `var != 0`, which is to say it checked
     * only the case that cannot desynchronise a stream and skipped the one
     * that can.
     */
    if( expect != var )
    {
        static char const* const k_class[] = { "fixed", "var-u8", "var-u16" };

        fprintf(stderr, "torirsserver: %s op %d (%s) sent as %s, client frames it as %s\n",
                wire->name, opcode, ToriRSServer_WirePktName(pkt_name),
                k_class[var < 0 || var > 2 ? 0 : var], k_class[expect]);
        return;
    }
    if( var == 0 && framed >= 0 && framed != len )
        fprintf(stderr,
                "torirsserver: %s op %d (%s) wrote %d bytes, client frames it as %d\n",
                wire->name, opcode, ToriRSServer_WirePktName(pkt_name), len, framed);
}


/* The open group of each player slot: queued member packets, each
 * [pkt_name i32][var i32][len i32][payload], and their total on-wire size.
 * Per slot rather than on the player: the player record is zeroed at login,
 * which would leak a buffer hanging off it; these are reused until the world
 * shuts down (ToriRSServer_PacketGroupsFree). */
struct PacketGroup
{
    int open;
    uint8_t* bytes;
    int len;
    int cap;
    int wire_bytes;
};
static struct PacketGroup g_packet_groups[TORIRSSERVER_PLAYER_MAX];

static struct PacketGroup*
packet_group_of(const struct ToriRSServerPlayer* player)
{
    assert(player);
    assert(player->pid >= 0);
    assert(player->pid < TORIRSSERVER_PLAYER_MAX);
    return &g_packet_groups[player->pid];
}

void
ToriRSServer_PacketGroupsFree(void)
{
    for( int i = 0; i < TORIRSSERVER_PLAYER_MAX; i++ )
        ToriMem_Free(ToriMem_ServerPlayers(), g_packet_groups[i].bytes);
    memset(g_packet_groups, 0, sizeof(g_packet_groups));
}

static void
packet_group_queue(
    struct PacketGroup* group,
    int pkt_name,
    const uint8_t* payload,
    int len,
    int var,
    int wire_bytes)
{
    int const need = group->len + 12 + len;

    if( need > group->cap )
    {
        int want = group->cap ? group->cap : 4096;
        uint8_t* grown;

        while( want < need )
            want *= 2;
        grown = ToriMem_Realloc(ToriMem_ServerPlayers(), group->bytes, (size_t)want);
        assert(grown);
        group->bytes = grown;
        group->cap = want;
    }
    memcpy(group->bytes + group->len, &pkt_name, 4);
    memcpy(group->bytes + group->len + 4, &var, 4);
    memcpy(group->bytes + group->len + 8, &len, 4);
    if( len > 0 )
        memcpy(group->bytes + group->len + 12, payload, (size_t)len);
    group->len = need;
    group->wire_bytes += wire_bytes;
}

void
ToriRSServer_SendLogout(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerLogoutReason reason)
{
    const struct ToriRSServerWire* wire;
    uint8_t const body[1] = { (uint8_t)reason };

    assert(player);
    wire = (player->world && player->world->wire) ? player->world->wire : ToriRSServer_WireDefault();
    /* Asked of the table directly: a revision without the reason byte (osrs1)
     * has the plain LOGOUT, which is this packet's exact equivalent there and
     * not a drop to report. */
    if( wire->opcode && wire->opcode(PKT_NAME_LOGOUT_WITHREASON) >= 0 &&
        ToriRSServer_WireCanWrite(wire, PKT_NAME_LOGOUT_WITHREASON) )
        ToriRSServer_Send(player, PKT_NAME_LOGOUT_WITHREASON, body, 1, 0);
    else
        ToriRSServer_Send(player, PKT_NAME_LOGOUT, NULL, 0, 0);
}

/*
 * Does a packet for this player go out? The one gate in front of every game
 * packet, before the cipher is stepped for it.
 *
 * No session is a world with no client: the selftest, a scriptrun bot.
 *
 * `cipher_out` is asked, not just the state: a session is "alive" from the
 * moment it is accepted, but its ISAAC pair does not exist until the login
 * block is parsed, so anything the world emits in that window would otherwise
 * scramble its opcode against a null cipher. With one player that window was
 * invisible because nothing was addressed to a half-logged-in session; with a
 * pool, every tick's PLAYER_INFO is.
 *
 * And the login is answered. Before that the client takes the first byte it is
 * sent for the login response, so a packet here ends the login, and does so
 * again at every try while the save stays the same. Whoever sent it has to
 * wait for ToriRSServer_WorldLoginFinish, which states the player in full:
 * that is the assert. A release build is compiled without it, and there the
 * packet is withheld and named, because one packet less is a player who logs
 * in and one packet more is a player who never does.
 */
static int
player_takes_packets(
    const struct ToriRSServerPlayer* player,
    const char* packet)
{
    const struct ToriRSServerSession* session = player->session;

    if( !session || !ToriRSServer_SessionAlive(session) || !session->cipher_out )
        return 0;
    if( !ToriRSServer_SessionLoginAnswered(session) )
    {
        fprintf(
            stderr,
            "torirsserver: BUG: %s for %s before the login was answered; withheld\n",
            packet,
            player->display_name);
        assert(!"a game packet before the login answer");
        return 0;
    }
    return 1;
}

void
ToriRSServer_Send(
    struct ToriRSServerPlayer* player,
    int pkt_name,
    const uint8_t* payload,
    int len,
    int var)
{
    uint8_t frame[64 * 1024];
    struct RsprotBuf buf;
    struct ToriRSServer* srv;
    const struct ToriRSServerWire* wire;
    int opcode;

    /* A packet is addressed to a player, and every encoder above this now says
     * so. What is left of the old "send to the server's one player" shape is
     * this line: the capture is a property of the world, because a test asserts
     * on what the *server* emitted, not on what one client received. */
    assert(player);
    srv = player->world;

    /*
     * Resolve the canonical name to this world's revision.
     *
     * Two ways this returns "no": the revision has no such packet at all
     * (there is no UPDATE_PID at 239), or its payload has not been transcribed
     * for this revision. Both drop the packet and report once. Dropping is the
     * only answer that cannot corrupt: a packet written with another
     * revision's layout frames correctly, passes the length check below, and
     * arrives meaning something else.
     */
    wire = (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    opcode = ToriRSServer_WireOpcode(wire, pkt_name);
    if( opcode < 0 || !ToriRSServer_WireCanWrite(wire, pkt_name) ||
        (wire->take_veto && wire->take_veto()) )
    {
        ToriRSServer_WireCountDrop(wire, player->wire_drops, pkt_name);
        return;
    }

    check_frame_length(wire, pkt_name, opcode, len, var);

    /*
     * The length has to FIT THE LENGTH FIELD, and until now nothing asked.
     *
     * `rsprot_p1(&buf, len)` further down writes `len & 0xff` and says nothing
     * about the bits it threw away. Measured 2026-09-21 on this checkout:
     * `mes()` at mend2_shared.rs2:97 is a 300-byte string, which
     * ToriRSServer_SendMessage builds into a 303-byte MESSAGE_GAME and flushes
     * with var=1 -- so the frame announced itself as 47 bytes long and the 256
     * bytes of narration behind it were read by the client as opcodes.
     * Everything after that packet is garbage: the varp write the same script
     * performed two lines later never landed, the next click answered
     * `settle_after_click`, and the session logged out. Nothing in that wreckage
     * points back here, because the packet that caused it was perfectly formed
     * -- only its declared length was a lie. It is the same failure mode
     * check_frame_length's own banner describes for the length CLASS, reached
     * by the other road.
     *
     * A caller that hands this more bytes than its own length field can carry
     * has a bug, so this aborts (CLAUDE.md). It also PRINTS and DROPS, in that
     * order and unconditionally: the shipping lane compiles assert() out
     * (-DNDEBUG, src/Makefile's OPT_RELEASE_CFLAGS), and a release build that
     * fell through here would be straight back to writing the truncated length.
     * Dropping costs one message and leaves the stream on a boundary; writing
     * that length costs the connection and every packet after it.
     */
    if( var == 1 && len > 0xff )
    {
        fprintf(stderr,
                "torirsserver: dropped %s op %d (%s) — %d bytes cannot be declared in a "
                "var-u8 length (max 255)\n",
                wire->name, opcode, ToriRSServer_WirePktName(pkt_name), len);
        fflush(stderr);
        assert(len <= 0xff);
        return;
    }
    if( var == 2 && len > 0xffff )
    {
        fprintf(stderr,
                "torirsserver: dropped %s op %d (%s) — %d bytes cannot be declared in a "
                "var-u16 length (max 65535)\n",
                wire->name, opcode, ToriRSServer_WirePktName(pkt_name), len);
        fflush(stderr);
        assert(len <= 0xffff);
        return;
    }

    /* A member of an open group waits for the group's header (End). */
    {
        struct PacketGroup* group = packet_group_of(player);

        if( group->open )
        {
            int const header = (wire->opcode_smart2 && opcode >= 0x80) ? 2 : 1;
            int const length_field = var == 1 ? 1 : (var == 2 ? 2 : 0);

            packet_group_queue(group, pkt_name, payload, len, var, header + length_field + len);
            return;
        }
    }

    /*
     * TORIRSSERVER_TRACE_OUT=1 -- one line per packet, opcode and the revision's own
     * name for it.
     *
     * The only view of the stream that exists. The client is obfuscated: when
     * it dies it prints a ring of recent opcodes and a stack of one-letter
     * method names, and matching that ring against what was actually sent is
     * the whole diagnosis. Named from the revision's table (`prot_name`) rather
     * than the canonical enum so a line can be grepped straight into RSProt.
     *
     * Guarded by an env lookup cached in a static: this is on the path of every
     * packet of every tick, and `getenv` per packet is measurable.
     */
    {
        static int trace = -1;

        if( trace < 0 )
        {
            char const* v = getenv("TORIRSSERVER_TRACE_OUT");
            trace = (v && *v && *v != '0') ? (*v == '2' ? 2 : 1) : 0;
        }
        if( trace )
        {
            char const* prot = wire->prot_name ? wire->prot_name(opcode) : NULL;

            fprintf(stderr, "torirsserver: -> op %3d %-28s %d byte(s)", opcode,
                    prot ? prot : "?", len);
            /* TORIRSSERVER_TRACE_OUT=2 adds the body. Capped because PLAYER_INFO's
             * init block is 4608 bytes and would bury everything around it. */
            if( trace > 1 )
            {
                int const cap = len < 48 ? len : 48;

                for( int i = 0; i < cap; i++ )
                    fprintf(stderr, " %02x", payload[i]);
                if( cap < len )
                    fprintf(stderr, " ...");
            }
            fprintf(stderr, "\n");
        }
    }

    /* Above the fd check on purpose: the selftest runs with no socket, and this
     * is the one point every encoder has already passed through with its
     * payload built. Recording here makes all of them observable without any
     * encoder knowing the capture exists. */
    if( srv && srv->capture )
    {
        struct ToriRSServerCapture* capture = srv->capture;

        if( capture->count < TORIRSSERVER_CAPTURE_MAX )
        {
            struct ToriRSServerCapturedPacket* packet = &capture->packets[capture->count++];
            int kept = len > TORIRSSERVER_CAPTURE_BYTES ? TORIRSSERVER_CAPTURE_BYTES : len;

            packet->recipient_pid = player->pid;
            packet->opcode = opcode;
            packet->name = pkt_name;
            packet->control_type = 0;
            packet->len = kept;
            packet->full_len = len;
            packet->truncated = kept != len;
            if( kept > 0 )
                memcpy(packet->data, payload, (size_t)kept);
        }
        else
        {
            /* Never silently DROP: a test asserting "this packet is absent"
             * against a full buffer would pass for the wrong reason. An
             * oversized packet is kept and cut instead — see `truncated`. */
            capture->overflow = 1;
        }
    }

    /* The in-process script runner's perception (torirs_server_scriptrun.c):
     * every payload addressed to a player, exactly as a client would decode
     * it, handed over before the session check because its bots have no
     * session. Whole payloads, never cut, and in send order. */
    if( srv && srv->packet_sink )
        srv->packet_sink(player, opcode, pkt_name, payload, len, srv->packet_sink_ctx);
    /* A recorded bot (`--scriptrun --record`) has no session to get past:
     * what it is handed is what a client would have been sent. */
    if( player->recording && !player->session )
        ToriRSServer_RecordingServerPacket(player->recording, opcode, payload, len, var);

    /* Everything above this point still ran, so the capture saw the packet. */
    if( !player_takes_packets(player, ToriRSServer_WirePktName(pkt_name)) )
        return;
    /* Only what reaches a client: past the session check, before the cipher. */
    if( player->recording )
        ToriRSServer_RecordingServerPacket(player->recording, opcode, payload, len, var);
    rsprot_buf_wrap(&buf, frame, sizeof(frame));
    /*
     * pSmart1Or2: a revision whose opcodes reach 0x80 writes the high ones as
     * two bytes, each stepped through the cipher separately. Revision 239's
     * reach 148. Writing such an opcode as one byte does not lose the packet —
     * the client reads the truncated value as some other opcode and the whole
     * stream is gone from there on.
     */
    if( wire->opcode_smart2 && opcode >= 0x80 )
    {
        rsprot_p1(&buf,
                (((opcode >> 8) | 0x80) + isaac_next(player->session->cipher_out)) & 0xff);
        rsprot_p1(&buf, ((opcode & 0xff) + isaac_next(player->session->cipher_out)) & 0xff);
    }
    else
    {
        rsprot_p1(&buf, (opcode + isaac_next(player->session->cipher_out)) & 0xff);
    }
    if( var == 1 )
        rsprot_p1(&buf, len);
    else if( var == 2 )
        rsprot_p2_12(&buf, len);
    rsprot_pdata(&buf, payload, (size_t)len);

    if( !rsprot_buf_ok(&buf) )
    {
        fprintf(stderr, "torirsserver: frame overflow for op %d (%d bytes)\n", opcode, len);
        return;
    }
    if( ToriRSServer_SessionSend(player->session, frame, (int)buf.wpos) < 0 )
        ToriRSServer_SessionKill(player->session);

    if( srv && srv->verbose )
        fprintf(
            stderr,
            "torirsserver: -> %-18s op=%-3d payload=%d\n",
            ToriRSServer_WirePktName(pkt_name),
            opcode,
            len);
}

int
ToriRSServer_SendControl(
    struct ToriRSServerPlayer* player,
    int type,
    const uint8_t* payload,
    int len)
{
    uint8_t frame[2 + TORIRS_CONTROL_HEADER_BYTES + TORIRS_CONTROL_INVALIDATE_BYTES_MAX];
    struct ToriRSServer* srv;
    const struct ToriRSServerWire* wire;
    struct Isaac* cipher;
    int at = 0;

    assert(player);
    assert(type > 0);
    /* The replay's types are the RSProx replay transport's alone: a client
     * aborts on one from a server (net/torirs_control.h). */
    assert(!torirs_control_type_is_replay(type));
    assert(len >= 0);
    assert(len <= (int)sizeof(frame) - 2 - TORIRS_CONTROL_HEADER_BYTES);
    if( len > 0 )
        assert(payload);
    srv = player->world;
    wire = (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    /* The escape is a two-byte pSmart1Or2 value: a revision that frames
     * opcodes as one byte cannot carry it (net/torirs_control.h). */
    if( !wire->opcode_smart2 )
        return 0;

    if( getenv("TORIRSSERVER_TRACE_OUT") && *getenv("TORIRSSERVER_TRACE_OUT") != '0' )
        fprintf(stderr, "torirsserver: -> ctl %-28s %d byte(s)\n", torirs_control_type_name(type),
                len);

    if( srv && srv->capture )
    {
        struct ToriRSServerCapture* capture = srv->capture;

        if( capture->count < TORIRSSERVER_CAPTURE_MAX )
        {
            struct ToriRSServerCapturedPacket* packet = &capture->packets[capture->count++];
            int kept = len > TORIRSSERVER_CAPTURE_BYTES ? TORIRSSERVER_CAPTURE_BYTES : len;

            memset(packet, 0, sizeof(*packet));
            packet->recipient_pid = player->pid;
            packet->opcode = TORIRS_CONTROL_ESCAPE;
            packet->name = PKT_NAME_NONE;
            packet->control_type = type;
            packet->len = kept;
            packet->full_len = len;
            packet->truncated = kept != len;
            if( kept > 0 )
                memcpy(packet->data, payload, (size_t)kept);
        }
        else
            capture->overflow = 1;
    }

    /* A sessionless bot (the script runner) reads it from its sink, as it
     * reads every packet. */
    if( srv && srv->control_sink )
        srv->control_sink(player, type, payload, len, srv->packet_sink_ctx);

    if( !player_takes_packets(player, torirs_control_type_name(type)) )
        return srv && srv->control_sink ? 1 : 0;
    /* A stock client would read the escape as an unknown opcode and lose the
     * stream: only a login that carried the ToriRS flag is sent one. */
    if( !player->session->torirs_control )
        return 0;

    cipher = player->session->cipher_out;
    frame[at++] = (uint8_t)((((TORIRS_CONTROL_ESCAPE >> 8) | 0x80) + isaac_next(cipher)) & 0xff);
    frame[at++] = (uint8_t)(((TORIRS_CONTROL_ESCAPE & 0xff) + isaac_next(cipher)) & 0xff);
    torirs_control_put_header(frame + at, type, len);
    at += TORIRS_CONTROL_HEADER_BYTES;
    if( len > 0 )
        memcpy(frame + at, payload, (size_t)len);
    at += len;
    if( ToriRSServer_SessionSend(player->session, frame, at) < 0 )
        ToriRSServer_SessionKill(player->session);
    return 1;
}


/*
 * The revision's payload writer set, or NULL for "whatever this file has
 * always written".
 *
 * Every encoder that has a per-revision writer branches on this. The branch is
 * explicit rather than a dispatch table because there are ten of them and
 * because the 230 arm is the readable statement of what the mock's own client
 * expects — hiding it behind a pointer would leave that layout written nowhere.
 */
static const struct ToriRSServerWirePayload*
wire_payload(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    return wire->payload;
}

/** The wire adapter behind a player, or the default when the world has none. */
static const struct ToriRSServerWire*
wire_for(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    return (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
}

static void
flush(struct ToriRSServerPlayer* player, struct RsprotBuf* buf, int opcode, int var);

/*
 * Select revision 239's root WorldView and the plane addressed by the info
 * batch that follows. Map instances in this server are copied root-world
 * scenes, not WORLDENTITY_INFO worlds, so their world index is still zero.
 *
 * This is deliberately sent before a rebuild as well as before PLAYER_INFO:
 * the Java client's asynchronous map loader snapshots the active WorldView
 * plane when it is created. PLAYER_INFO updates its independent coordinate
 * tracker, but never writes WorldView.field1400; without this packet a
 * same-scene teleport from plane 0 to a God Wars chamber on plane 2 leaves the
 * chamber black even though the local tracker reports the right coordinate.
 */
void
ToriRSServer_SendSetActiveWorldId(
    struct ToriRSServerPlayer* player,
    int world_id,
    int level)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWire* wire = wire_for(player);

    assert(player);
    /* 0 is the root (the wire's root from 237); 1..TORIRSSERVER_WEV_VIEW_MAX
     * are the hulls' global world-entity ids. An id outside that is a server
     * bug, and the client refuses a SET_ACTIVE_WORLD naming no live hull — stop
     * here instead. */
    assert(world_id >= 0);
    assert(world_id <= TORIRSSERVER_WEV_VIEW_MAX);

    if( !wire || wire->revision < 239 )
        return;
    open_packet(&buf, 3);
    rsprot_p2_12(&buf, world_id);
    rsprot_p1(&buf, level & 3);
    flush(player, &buf, OP_SET_ACTIVE_WORLD, 0);
}

/*
 * The level byte is the ADDRESSED view's own level (deob
 * class100.field1400), as Jagex's server sends it: a deck is named with its
 * own plane (ToriRSServer_VesselDeckPlane; 01 in RSProx 4281) and the root
 * with the plane its observer is seen on in the root -- for a rider, the
 * hull's, which `obs_level` already carries (00 in 4281, with the rider on
 * the deck's level 1).
 */
void
ToriRSServer_SendSetActiveWorld(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendSetActiveWorldId(player, 0, player->obs_level);
}

/* ------------------------------------------------------------------ */
/* Per-client npc names                                                */
/* ------------------------------------------------------------------ */

/* The client's index field has to be able to hold every name we can allocate.
 * 14 bits is the narrower of the two wires, so it is what this is checked
 * against — a client slot the classic stream cannot express would alias. */
typedef char ToriRSServer_ClientSlotsFitTheWire
    [TORIRSSERVER_CLIENT_NPC_SLOTS <= (1 << TORIRSSERVER_NPC_SLOT_BITS) - 1 ? 1 : -1];

/*
 * TORIRSSERVER_NPC_TRACE=<npc_id>[,...]: narrate this observer's private npc-slot
 * bookkeeping for those npc types.
 *
 * The client keys its entity registry BY SLOT, and the slot is not the world
 * pool index -- it is a per-observer name minted here (see
 * ToriRSServer_SlotMapAcquire). So the server has to hand the same creature the
 * same name for as long as the client is tracking it: a release followed by a
 * re-acquire is, to the client, a despawn and a brand new npc, and the re-add
 * is the one path with no retry if it fails.
 *
 * Pair with TORIRS_NPC_TRACE=<npc_id> on the client to check both halves of the
 * mapping agree tick by tick.
 */
static int
ToriRSServer_NpcTraceWants(int npc_id)
{
    static char const* spec = NULL;
    static int parsed = 0;
    char const* p;

    if( !parsed )
    {
        parsed = 1;
        spec = getenv("TORIRSSERVER_NPC_TRACE");
    }
    if( !spec || !*spec || npc_id < 0 )
        return 0;
    for( p = spec; *p; )
    {
        char* end = NULL;
        long const want = strtol(p, &end, 10);
        if( end == p )
            break;
        if( want == npc_id )
            return 1;
        p = (*end == ',') ? end + 1 : end;
        if( !*p )
            break;
    }
    return 0;
}

static void
ToriRSServer_NpcTrace(
    struct ToriRSServerPlayer* player,
    int world_slot,
    int client_slot,
    char const* what)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    struct ToriRSServerNpc* npc =
        (srv && world_slot >= 0 && world_slot < TORIRSSERVER_NPC_MAX) ? &srv->npcs[world_slot] : NULL;
    int npc_id = npc ? npc->type : -1;

    if( !ToriRSServer_NpcTraceWants(npc_id) )
        return;
    fprintf(
        stderr,
        "mock_npc_trace: npc=%d pid=%d world_slot=%d client_slot=%d tick=%d %s\n",
        npc_id, player ? player->pid : -1, world_slot, client_slot,
        srv ? (int)srv->tick : -1, what);
}

void
ToriRSServer_SlotMapReset(struct ToriRSServerPlayer* player)
{
    memset(player->npc_slots.world_of, 0xff, sizeof(player->npc_slots.world_of));
    memset(player->npc_slots.client_of, 0xff, sizeof(player->npc_slots.client_of));
    player->npc_slots.next = 0;
}

/*
 * What this client calls `world_slot`, allocating a name if it has none.
 *
 * Returns -1 when every name is out, which cannot happen at
 * TORIRSSERVER_CLIENT_NPC_SLOTS 1024 against TORIRSSERVER_TRACKED_NPC_MAX 255 — and is
 * still checked, because the alternative to a refused add is a silently
 * duplicated id.
 */
int
ToriRSServer_SlotMapAcquire(
    struct ToriRSServerPlayer* player,
    int world_slot)
{
    struct ToriRSServerPlayerSlotMap* map = &player->npc_slots;

    if( world_slot < 0 || world_slot >= TORIRSSERVER_NPC_MAX )
        return -1;
    if( map->client_of[world_slot] >= 0 )
        return map->client_of[world_slot];
    for( int i = 0; i < TORIRSSERVER_CLIENT_NPC_SLOTS; i++ )
    {
        int candidate = (map->next + i) % TORIRSSERVER_CLIENT_NPC_SLOTS;

        if( map->world_of[candidate] >= 0 )
            continue;
        map->world_of[candidate] = (int16_t)world_slot;
        map->client_of[world_slot] = (int16_t)candidate;
        map->next = (candidate + 1) % TORIRSSERVER_CLIENT_NPC_SLOTS;
        ToriRSServer_NpcTrace(player, world_slot, candidate, "ACQUIRE (new client slot)");
        return candidate;
    }
    fprintf(stderr, "torirsserver: pid %d has no free npc name for world slot %d\n", player->pid,
            world_slot);
    return -1;
}

/*
 * The world npc this client means by `client_slot`, or -1.
 *
 * The inbound half, and leaving it out is what made every npc unclickable: the
 * client echoes back the name the server gave it, and `handle_opnpc` was
 * indexing the npc pool with it. A name of 3 resolved to world slot 3 — some
 * other npc, usually far away — so the walk went somewhere else and the player
 * was told "I can't reach that" while standing next to the thing they clicked.
 *
 * Every packet that names an npc has to come through here. There is no
 * "probably the same number" case: the two spaces coincide only for whichever
 * npcs happened to be named first, which is exactly the shape of bug that looks
 * intermittent and is not.
 */
int
ToriRSServer_SlotMapWorld(
    const struct ToriRSServerPlayer* player,
    int client_slot)
{
    /* NULL-safe because the inbound handlers reach it through
     * `srv->active_player`, and "whose turn is it" is a question with a
     * `NULL` answer between sessions. */
    if( client_slot < 0 || client_slot >= TORIRSSERVER_CLIENT_NPC_SLOTS )
        return -1;
    assert(player);
    return player->npc_slots.world_of[client_slot];
}

/*
 * This client's name for `world_slot`, or -1 when it has none.
 *
 * The read-only half of `ToriRSServer_SlotMapAcquire`, and the distinction is the
 * point: an encoder that names an npc the client is not tracking must say "no
 * entity", not mint a name for one it has never been told about. Acquiring here
 * would hand out a slot the client cannot resolve and hold it against a real
 * npc entering view later.
 */
int
ToriRSServer_SlotMapClient(
    const struct ToriRSServerPlayer* player,
    int world_slot)
{
    if( world_slot < 0 || world_slot >= TORIRSSERVER_NPC_MAX )
        return -1;
    assert(player);
    return player->npc_slots.client_of[world_slot];
}

/*
 * Translate an actor's canonical FACE_ENTITY target for one recipient.
 *
 * The mock keeps NPC targets as world-pool slots so one actor can be encoded
 * for several observers. NPC_INFO, however, gives each observer a private NPC
 * slot through ToriRSServerPlayerSlotMap. Every FACE_ENTITY field on that observer's
 * stream must use the same private slot or the client cannot resolve the actor
 * and falls back to its supplied angle (yaw 0, due south, at revision 239).
 * Player ids are already absolute in the classic id space and stay unchanged.
 */
static int
ToriRSServer_FaceEntityForClient(
    const struct ToriRSServerPlayer* recipient,
    int face_entity)
{
    if( face_entity < 0 || face_entity >= TORIRSSERVER_FACE_PLAYER_BASE )
        return face_entity;
    return ToriRSServer_SlotMapClient(recipient, face_entity);
}

/** Give back this client's name for `world_slot`. Idempotent. */
void
ToriRSServer_SlotMapRelease(
    struct ToriRSServerPlayer* player,
    int world_slot)
{
    ToriRSServer_SlotMapReleaseWhy(player, world_slot, "unspecified");
}

void
ToriRSServer_SlotMapReleaseWhy(
    struct ToriRSServerPlayer* player,
    int world_slot,
    char const* why)
{
    struct ToriRSServerPlayerSlotMap* map = &player->npc_slots;
    int client_slot;

    if( world_slot < 0 || world_slot >= TORIRSSERVER_NPC_MAX )
        return;
    client_slot = map->client_of[world_slot];
    if( client_slot < 0 )
        return;
    {
        char msg[192];
        snprintf(
            msg, sizeof(msg),
            "RELEASE why=%s (client sees a despawn; a re-add later gets a DIFFERENT slot)",
            why ? why : "?");
        ToriRSServer_NpcTrace(player, world_slot, client_slot, msg);
    }
    map->world_of[client_slot] = -1;
    map->client_of[world_slot] = -1;
}

/** RSProt's revision for this player's world: the wire's own, a derived one
 *  included (osrs243 with wide ids); the base revision's for a hand-written
 *  wire. */
static RsprotRev
srv_wire_rsprot(struct ToriRSServerPlayer const* player)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    RsprotRev rev = { wire->rsprot_rev ? wire->rsprot_rev : RSPROT_OSRS_ID(wire->revision) };

    return rev;
}

/** RSProt's PLAYER_INFO layout for this viewer's revision, NULL where the
 *  server writes PLAYER_INFO by hand (230, 239). */
static PlayerInfoV6Write const*
player_layout_for(struct ToriRSServerPlayer const* viewer)
{
    return player_info_v6_write(srv_wire_rsprot(viewer));
}

/** Can this viewer's PLAYER_INFO carry `block` (RSPROT_PLAYER_INFO_B_*)? */
static int
player_layout_has(
    struct ToriRSServerPlayer const* viewer,
    int block)
{
    PlayerInfoV6Write const* lay = player_layout_for(viewer);

    return lay && lay->bit[block] != 0;
}

/** Does this player's world speak the v5 entity streams? */
static int
wire_is_v5(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    return wire->revision >= 239;
}

/** Does this player's world speak the revision-1 (2013 launch) streams?
 *  Those are the classic bit sections with a different add record, a
 *  different local placement order and a transformed extended-info block. */
static int
wire_is_os1(struct ToriRSServerPlayer const* player)
{
    struct ToriRSServer* srv = player ? player->world : NULL;
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    return wire->revision == 1;
}

/* Send whatever the caller just built into `buf`. */
static void
flush(
    struct ToriRSServerPlayer* player,
    struct RsprotBuf* buf,
    int opcode,
    int var)
{
    if( !rsprot_buf_ok(buf) )
    {
        fprintf(stderr, "torirsserver: dropped op %d — encode overflowed\n", opcode);
        return;
    }
    ToriRSServer_Send(player, opcode, buf->data, (int)buf->wpos, var);
}

/* ------------------------------------------------------------------ */
/* Login                                                               */
/* ------------------------------------------------------------------ */

int
ToriRSServer_SendReconnectOk(struct ToriRSServerPlayer* player)
{
    struct RsprotBuf buf;
    struct RsprotBuf out;
    uint8_t header[3];
    int32_t coord;

    if( !player->session )
        return 0;

    /*
     * LoginResponse.ReconnectOk: opcode, a var-SHORT length, and the
     * player-info init block as the payload.
     *
     * It is the one login response with a body the client has to decode
     * rather than skip, and the reason is what a reconnect *doesn't* get: no
     * REBUILD_LOGIN follows, so this is the only statement of where the 2048
     * player slots are. The deob reads it at gameState 40 and hands it
     * straight to the player-info reader (client.java:1795); RSProt frames it
     * as VAR_SHORT and writes the caller's buffer verbatim.
     *
     * Raw, not through flush(): login responses are not ISAAC-scrambled game
     * packets. The ciphers are already armed at this point and stepping one
     * here would desync the whole session.
     */
    if( !wire_is_v5(player) )
        return 0;

    open_packet(&buf, 8192);
    coord = (int32_t)(((player->level & 0x3) << 28) | ((player->x & 0x3fff) << 14) |
                      (player->z & 0x3fff));
    rsprot_player_info_write_init(&buf, ToriRSServer_WirePlayerIndex(player->pid), coord);
    if( !rsprot_buf_ok(&buf) )
    {
        fprintf(stderr, "torirsserver: reconnect init block overflowed\n");
        return 0;
    }

    /*
     * The client is now tracking itself, exactly as it would be after a login
     * rebuild — so the REBUILD_NORMAL that follows must NOT repeat the block.
     * That is the same `player_tracked` gate ToriRSServer_SendRebuildNormal
     * reads, set from the other side of it.
     */
    ToriRSServer_PidSetAdd(&player->player_tracked, player->pid);
    player->v5_playerinfo_sent = 0;
    rsprot_player_info_writer_init(&player->v5_gpi, ToriRSServer_WirePlayerIndex(player->pid), coord);
    memset(player->v5_player_generation, 0, sizeof(player->v5_player_generation));
    player->v5_last_x = player->x;
    player->v5_last_z = player->z;
    player->v5_last_level = player->level;

    /* RSProx's RECONNECT frame: the replay drops the connection here and
     * answers the client's reconnect with this block. */
    if( player->recording )
        ToriRSServer_RecordingReconnect(player->recording, buf.data, (int)buf.wpos);

    rsprot_buf_wrap(&out, header, sizeof(header));
    rsprot_p1(&out, OSRS_LOGINRES_RECONNECT_OK);
    rsprot_p2_12(&out, (int)buf.wpos);
    if( ToriRSServer_SessionSend(player->session, header, (int)sizeof(header)) < 0 )
        return 0;
    if( ToriRSServer_SessionSend(player->session, buf.data, (int)buf.wpos) < 0 )
        return 0;
    if( player->world && player->world->verbose )
        fprintf(stderr, "torirsserver: RECONNECT_OK, %d byte player-info init at %d,%d\n",
                (int)buf.wpos, player->x, player->z);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Scene                                                               */
/* ------------------------------------------------------------------ */

/*
 * A packet whose layout the wire leaves to RSProt's table for its revision
 * (the classic wire, `payload` NULL: REBUILD_NORMAL and REBUILD_REGION), run
 * into `buf` -- the per-revision layout is the table's row, as the
 * osrs<N> wires' WOSRS writers run theirs. The client decodes the same row
 * (src/net/rev/osrs<N>/osrs<N>_exec.c).
 */
#define CLASSIC_PACKET_MAX 8192

static void
classic_codec_run(
    struct RsprotBuf* buf,
    int revision,
    RsprotVersionRange const* ranges,
    int count,
    void* msg)
{
    uint8_t tmp[CLASSIC_PACKET_MAX];
    RsprotBuf b;
    RsprotExec x;
    RsprotCodecFn fn = rsprot_version_pick(ranges, count, rsprot_osrs(revision));

    /* A classic wire names a revision the table has a row for. */
    assert(fn);
    rsprot_buf_wrap(&b, tmp, (int32_t)sizeof(tmp));
    rsprot_exec_encode(&x, &b);
    fn(&x, msg);
    assert(rsprot_exec_ok(&x));
    if( b.err )
    {
        fprintf(stderr, "torirsserver: an osrs%d rebuild outgrew %d bytes\n", revision,
                CLASSIC_PACKET_MAX);
        abort();
    }
    rsprot_pdata(buf, tmp, (size_t)b.wpos);
}

static void
send_rebuild_normal_at(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int include_login_init)
{
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    int base_x = ToriRSServer_SceneOrigin(zone_x);
    int base_z = ToriRSServer_SceneOrigin(zone_z);
    int sq_x0 = base_x >> 6, sq_x1 = (base_x + TORIRSSERVER_SCENE_TILES - 1) >> 6;
    int sq_z0 = base_z >> 6, sq_z1 = (base_z + TORIRSSERVER_SCENE_TILES - 1) >> 6;
    int count = (sq_x1 - sq_x0 + 1) * (sq_z1 - sq_z0 + 1);

    open_packet(&buf, 8192);

    /*
     * At revision 239 the LOGIN rebuild carries the GPI init block first, ahead
     * of its own fields — RSProt's RebuildLogin variant.
     *
     * This is what seeds the client's 2048-slot player table: the local
     * player's absolute coord and a rough position for every other index.
     * Without it PLAYER_INFO is not merely incomplete, it is unreadable — the
     * client's high-resolution count is zero, so the first section's bits are
     * read as the second's and the stream decodes as noise.
     *
     * `player_tracked[pid]` is the server's own "has this client been told
     * about pid" flag, and the local player's own entry is what distinguishes
     * the login rebuild from a later one. A rebuild after login must NOT repeat
     * the block: the client would re-seed a table it is already tracking
     * against, and every player in it would jump.
     */
    if( include_login_init && wire_is_v5(player) &&
        !ToriRSServer_PidSetHas(&player->player_tracked, player->pid) )
    {
        int32_t coord = (int32_t)(((player->level & 0x3) << 28) |
                                  ((player->x & 0x3fff) << 14) | (player->z & 0x3fff));
        rsprot_player_info_write_init(&buf, ToriRSServer_WirePlayerIndex(player->pid),
                                      coord);
        ToriRSServer_PidSetAdd(&player->player_tracked, player->pid);
        /* The init block resets the client's cycle bits, so the next
         * PLAYER_INFO must place the crowd in section 4 again — and it stated
         * the absolute position, so the next delta is measured from there. */
        player->v5_playerinfo_sent = 0;
        rsprot_player_info_writer_init(&player->v5_gpi, ToriRSServer_WirePlayerIndex(player->pid), coord);
        memset(player->v5_player_generation, 0, sizeof(player->v5_player_generation));
        player->v5_last_x = player->x;
        player->v5_last_z = player->z;
        player->v5_last_level = player->level;
    }

    /* The squares the scene covers, x-major then z -- the client's walk
     * (the deob's: x from (zoneX - 6) / 8 to (zoneX + 6) / 8, z inside it),
     * which is the order a key block pairs keys with squares in -- and each
     * one's loc key (torirs_server_mapkeys.h: zero unless the served cache
     * encrypts its map locs). */
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        int squares[9 * 2];
        int32_t keys[9 * 4];
        int n = 0;

        /*
         * The revision-1 client leaves some squares out of its walk around
         * Tutorial Island (Client.rebuildPacket: with the build centre in
         * square 48|49,48 or 48,148 it skips z 49, 149, 147, x 50 and 49,47)
         * and pairs keys with the squares it kept, in order. A key for a
         * square it skipped shifts every later key onto the wrong square, and
         * those maps never decrypt. So the same squares are left out here,
         * on a wire that says so (ToriRSServerWire's
         * rebuild_keys_skip_tutorial_squares).
         */
        int const os1_skip = wire_for(player)->rebuild_keys_skip_tutorial_squares &&
                             ((((zone_x / 8) == 48 || (zone_x / 8) == 49) && (zone_z / 8) == 48) ||
                              ((zone_x / 8) == 48 && (zone_z / 8) == 148));

        assert(count <= 9);
        for( int mx = sq_x0; mx <= sq_x1; mx++ )
            for( int mz = sq_z0; mz <= sq_z1; mz++ )
            {
                if( os1_skip && (mz == 49 || mz == 149 || mz == 147 || mx == 50 ||
                                 (mx == 49 && mz == 47)) )
                    continue;
                squares[n * 2] = mx;
                squares[n * 2 + 1] = mz;
                n++;
            }
        assert(n <= count);
        count = n;
        ToriRSServer_MapKeysFill(wire_for(player), squares, count, keys);
        if( pl && pl->rebuild_normal_placed )
        {
            /* The rebuild states where the player stands in the new scene
             * (osrs1): scene-local to the window this packet builds. */
            pl->rebuild_normal_placed(&buf, player->x - base_x, player->z - base_z,
                                      player->level, zone_x, zone_z, keys, count);
        }
        else if( pl && pl->rebuild_normal )
        {
            /* Every writer is handed the keys; its layout decides. V2 (237 on)
             * has no key block -- OldSchool stores map archives in the clear
             * from 237 -- and ignores them. */
            pl->rebuild_normal(&buf, 0, zone_x, zone_z, keys, count);
        }
        else
        {
            /* The classic wire: RSProt's REBUILD_NORMAL row for its revision
             * (3rd/rsprot/spec/packets/rebuild_normal.ini; at 230: worldArea
             * I2, zoneX U2 add128, zoneZ U2, keyCount U2, keyCount * 4 U4
             * big-endian). */
            static MsgRebuildNormal m;

            memset(&m, 0, sizeof(m));
            m.world_area = 0;
            m.zone_x = zone_x;
            m.zone_z = zone_z;
            m.xtea_count = count;
            memcpy(m.keys, keys, (size_t)count * 4 * sizeof(int32_t));
            classic_codec_run(&buf, wire_for(player)->revision, rsprot_rebuild_normal_out,
                              rsprot_rebuild_normal_out_count, &m);
        }
    }

    flush(player, &buf, OP_REBUILD_NORMAL, 2);
    if( srv->verbose )
        fprintf(
            stderr,
            "torirsserver: rebuild zone=%d,%d origin=%d,%d squares=%d\n",
            zone_x,
            zone_z,
            base_x,
            base_z,
            count);
}

void
ToriRSServer_SendRebuildNormal(struct ToriRSServerPlayer* player)
{
    /* REBUILD_NORMAL has no reload field; spend the mark so a later region
     * rebuild does not inherit it. */
    (void)ToriRSServer_WorldTakeRebuildReload(player);
    /* The player's own window origin: the scene this client holds is the one
     * their movement is judged against, whoever else is online. */
    send_rebuild_normal_at(player, player->zone_x, player->zone_z, 1);
}

/*
 * A normal-world scene centred somewhere other than the authoritative player.
 *
 * Construction's scrying pool is the caller. It must load the destination's
 * terrain for one client without moving the player, changing the player's
 * own scene/collision window origin, or re-seeding the already-live
 * player-info table. The remote-view lifetime and restoration are owned by
 * ToriRSServer_WorldRemoteView_*; this encoder is deliberately only the packet.
 */
void
ToriRSServer_SendRebuildNormalAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z)
{
    send_rebuild_normal_at(player, zone_x, zone_z, 0);
}

/*
 * REBUILD_REGION — the instanced scene.
 *
 * The same header as REBUILD_NORMAL, then a 4 x 13 x 13 grid of template-chunk
 * descriptors, then the keys. One bit per destination zone says whether it has a
 * source; when it does, 26 bits say which:
 *
 *     bits  1..2   rotation, quarter-turns clockwise
 *     bits  3..13  source zone z   (11 bits)
 *     bits 14..23  source zone x   (10 bits)
 *     bits 24..25  source plane    (2 bits)
 *
 * That layout is the client's own, not this server's invention — it is what
 * every OSRS-era client reads out of `instanceTemplateChunks` (`rotation = z >> 1
 * & 0x3`, `chunkY = z >> 3 & 0x7FF`, `chunkX = z >> 14 & 0x3FF`, `plane = z >> 24
 * & 0x3`), and 2009scape's `BuildDynamicScene` and Kronos's `sendRegion` both
 * write exactly it.
 *
 * Note the asymmetry the 10-bit source-x field creates: a *source* zone must
 * have x < 1024, i.e. map square x < 128. Destinations are the loop position and
 * carry no such limit, which is why the instance pool can sit at map x >= 100
 * while every source it copies from is real map (all of this cache's squares are
 * within x 15..98).
 *
 * Keys: one per distinct source square, in first-sight order over the grid
 * (the order the client lists them in), each that square's loc key
 * (torirs_server_mapkeys.h: zero unless the served cache encrypts its map
 * locs). Every writer is handed them; the V2 layouts (237 on) have no block.
 */
void
ToriRSServer_SendRebuildRegion(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    struct ToriRSServerMapInstanceWindow window;
    int32_t zones[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                  TORIRSSERVER_MAPINSTANCE_SCENE_ZONES];
    int key_count = 0;
    static int squares[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                       TORIRSSERVER_MAPINSTANCE_SCENE_ZONES * 2];
    static int32_t keys[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                        TORIRSSERVER_MAPINSTANCE_SCENE_ZONES * 4];

    ToriRSServer_MapInstanceWindow(player->zone_x, player->zone_z, &window);

    /* The descriptor grid (level-major, -1 where the window has no zone), and
     * the distinct source map squares it names, which every revision states:
     * V2 (239+) in front of the grid as a loading hint -- `encodeRegionV2`
     * back-patches the p2 -- and the classic packet after it, as the length of
     * the trailing XTEA key block. Same number, two places. Getting the place
     * wrong is what logs a client out: the grid is read as though the count
     * were part of it. */
    {
        int seen_x[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                   TORIRSSERVER_MAPINSTANCE_SCENE_ZONES];
        int seen_z[sizeof(seen_x) / sizeof(*seen_x)];
        int i = 0;

        for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
            for( int zx = 0; zx < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zx++ )
                for( int zz = 0; zz < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zz++, i++ )
                {
                    const struct ToriRSServerMapInstanceZone* zone = &window.zones[level][zx][zz];
                    int map_x;
                    int map_z;
                    int dup = 0;

                    zones[i] = -1;
                    if( !zone->set )
                        continue;
                    zones[i] = ((zone->rotation & 3) << 1) | ((zone->src_zone_z & 0x7ff) << 3) |
                               ((zone->src_zone_x & 0x3ff) << 14) | ((zone->src_level & 3) << 24);
                    map_x = zone->src_zone_x >> 3;
                    map_z = zone->src_zone_z >> 3;
                    for( int k = 0; k < key_count && !dup; k++ )
                        dup = seen_x[k] == map_x && seen_z[k] == map_z;
                    if( dup )
                        continue;
                    seen_x[key_count] = map_x;
                    seen_z[key_count] = map_z;
                    squares[key_count * 2] = map_x;
                    squares[key_count * 2 + 1] = map_z;
                    key_count++;
                }
    }
    ToriRSServer_MapKeysFill(wire_for(player), squares, key_count, keys);

    open_packet(&buf, 8192);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        /* Spent on every region rebuild, so the classic packet (no reload
         * field) does not leave the mark for a later one. */
        int reload = ToriRSServer_WorldTakeRebuildReload(player);
        if( pl && pl->rebuild_region )
            pl->rebuild_region(&buf, player->zone_x, player->zone_z, reload, zones, key_count, keys);
        else
        {
            /* The classic wire: RSProt's REBUILD_REGION row for its revision
             * (3rd/rsprot/spec/packets/rebuild_region.ini; at 230: zoneX U2
             * little-endian, zoneZ U2 little-endian add128, reload BOOL,
             * keyCount U2, the grid, keyCount * 4 U4 big-endian). This wrote
             * a header of its own before (p2 0, zoneX add128, zoneZ, the grid,
             * then the count), which the client's 230 decoder of the same row
             * read as a different packet. */
            static MsgRebuildRegion m;

            _Static_assert(sizeof(m.zones) == sizeof(zones), "the codec's grid is the instance window");
            memset(&m, 0, sizeof(m));
            m.reload = reload ? 1 : 0;
            m.zone_x = player->zone_x;
            m.zone_z = player->zone_z;
            m.xtea_count = key_count;
            memcpy(m.zones, zones, sizeof(m.zones));
            memcpy(m.keys, keys, (size_t)key_count * 4 * sizeof(int32_t));
            classic_codec_run(&buf, wire_for(player)->revision, rsprot_rebuild_region_out,
                              rsprot_rebuild_region_out_count, &m);
        }
    }

    flush(player, &buf, OP_REBUILD_REGION, 2);
    if( srv->verbose )
        fprintf(
            stderr,
            "torirsserver: rebuild region zone=%d,%d source zones=%d squares=%d\n",
            player->zone_x,
            player->zone_z,
            window.set_count,
            key_count);
}

/*
 * Which rebuild the player is owed.
 *
 * The choice is made from where the player *is* rather than from a flag, because
 * that is the one thing that cannot go stale: an instance is a region of
 * coordinate space, and standing in it is what makes the scene instanced. Every
 * caller wants this rather than either encoder directly.
 */
void
ToriRSServer_SendRebuild(struct ToriRSServerPlayer* player)
{
    /* The SCENE decides, and a scene is anchored where the player is seen
     * (ToriRSServer_PlayerSceneAnchor): their feet, or for a rider the hull's
     * root position -- a rider's own feet are in the deck's instance, which is
     * never their scene. Where the hull floats is the question: on the open
     * map that is a normal rebuild, but in an instance (the Shipyard's copy of
     * its island) it is that instance's region, or the client loads the pool's
     * own coordinates as map squares and draws a void. */
    int anchor_x = player->x;
    int anchor_z = player->z;

    ToriRSServer_PlayerSceneAnchor(player->world, player, &anchor_x, &anchor_z);
    if( ToriRSServer_MapInstanceFind(anchor_x, anchor_z) != 0 )
        ToriRSServer_SendRebuildRegion(player);
    else
        ToriRSServer_SendRebuildNormal(player);
}

/* ------------------------------------------------------------------ */
/* Sailing: REBUILD_WORLDENTITY_V4 and WORLDENTITY_INFO_V7             */
/* ------------------------------------------------------------------ */

/*
 * REBUILD_WORLDENTITY_V4 (op 109) — the deck map of one world entity.
 *
 * Structurally REBUILD_REGION with three differences, all of them silent when
 * wrong: the header is the deck's SW *tile* rather than its centre zone, the
 * descriptor grid is the VIEW's zone extent rather than a fixed 13x13, and
 * there is no key block. The packet names no view: the target is whatever
 * SET_ACTIVE_WORLD last selected, so it only means anything inside a sandwich
 * (`wev_flush_deck_rebuild`).
 *
 * The client re-strides the compact grid onto its own 13x13 array
 * (PktRebuildWev_DecodeZones) and asserts full consumption — a grid written at
 * the wrong extent is a hard stop there, which is the behaviour wanted: the
 * two ends disagreeing about a view's size cannot be walked past.
 */
void
ToriRSServer_SendRebuildWorldEntity(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerVessel* vessel)
{
    struct RsprotBuf buf;
    struct ToriRSServerMapInstanceWindow window;
    int base_tile_x = 0;
    int base_tile_z = 0;
    int zones_x = 0;
    int zones_z = 0;
    int square_count = 0;
    int seen_x[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
               TORIRSSERVER_MAPINSTANCE_SCENE_ZONES];
    int seen_z[sizeof(seen_x) / sizeof(*seen_x)];

    assert(player);
    assert(vessel);
    assert(vessel->in_use);
    assert(vessel->instance > 0);

    if( !wire_is_v5(player) )
        return;
    /* A dead instance handle is the vessel and the pool disagreeing, which the
     * deck's own lifetime rules out — VesselFree releases both together. */
    if( !ToriRSServer_MapInstanceBase(vessel->instance, &base_tile_x, &base_tile_z) )
        return;
    ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);

    /*
     * `MapInstanceWindow` is centred (its SW zone is centre - 6), so asking for
     * the deck's base zone + 6 lands the deck's own zone (0,0) on window index
     * (0,0). Reading only the deck's extent out of it is safe even with other
     * reservations inside the 13x13: instances never overlap in tile space, so
     * an index inside this deck's rectangle can only be this deck's.
     */
    ToriRSServer_MapInstanceWindow(
        (base_tile_x >> 3) + 6, (base_tile_z >> 3) + 6, &window);

    for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
        for( int zx = 0; zx < zones_x; zx++ )
            for( int zz = 0; zz < zones_z; zz++ )
            {
                const struct ToriRSServerMapInstanceZone* zone = &window.zones[level][zx][zz];
                int map_x;
                int map_z;
                int dup = 0;

                if( !zone->set )
                    continue;
                map_x = zone->src_zone_x >> 3;
                map_z = zone->src_zone_z >> 3;
                for( int i = 0; i < square_count && !dup; i++ )
                    if( seen_x[i] == map_x && seen_z[i] == map_z )
                        dup = 1;
                if( dup )
                    continue;
                seen_x[square_count] = map_x;
                seen_z[square_count] = map_z;
                square_count++;
            }

    open_packet(&buf, 8192);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        /* No fallback arm: a revision without this writer has no such packet,
         * and `flush` drops it at the opcode lookup rather than framing some
         * other revision's bytes. */
        if( !pl || !pl->rebuild_worldentity )
            return;
        pl->rebuild_worldentity(&buf, base_tile_x, base_tile_z, square_count);
    }

    rsprot_buf_bit_begin(&buf);
    for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
        for( int zx = 0; zx < zones_x; zx++ )
            for( int zz = 0; zz < zones_z; zz++ )
            {
                const struct ToriRSServerMapInstanceZone* zone = &window.zones[level][zx][zz];

                if( !zone->set )
                {
                    rsprot_pbits(&buf, 1, 0);
                    continue;
                }
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 26,
                          ((zone->rotation & 3) << 1) | ((zone->src_zone_z & 0x7ff) << 3) |
                              ((zone->src_zone_x & 0x3ff) << 14) |
                              ((zone->src_level & 3) << 24));
            }
    rsprot_buf_bit_end(&buf);

    flush(player, &buf, OP_REBUILD_WORLDENTITY, 2);
}

/*
 * WORLDENTITY_INFO's per-axis delta: a 2-bit code selecting nothing / i8 /
 * i16 BE / i32 BE, LSB-first across dx, dy, dz, dangle. The code is chosen
 * from the value, so an idle boat costs one mask byte and nothing else.
 */
static int
wev_delta_code(int v)
{
    if( v == 0 )
        return 0;
    if( v >= -128 && v <= 127 )
        return 1;
    if( v >= -32768 && v <= 32767 )
        return 2;
    return 3;
}

static void
wev_put_delta(
    struct RsprotBuf* buf,
    int code,
    int v)
{
    switch( code & 3 )
    {
    case 0:
        break;
    case 1:
        rsprot_p1(buf, v & 0xff);
        break;
    case 2:
        rsprot_p2_12(buf, v & 0xffff);
        break;
    default:
        rsprot_p4_1234(buf, v);
        break;
    }
}

/** The four-axis bitfield and its payload, the shape both the update records
 *  and the spawn trailer's absolute transform use. */
static void
wev_put_transform(
    struct RsprotBuf* buf,
    int dx,
    int dy,
    int dz,
    int dangle)
{
    int cx = wev_delta_code(dx);
    int cy = wev_delta_code(dy);
    int cz = wev_delta_code(dz);
    int ca = wev_delta_code(dangle);

    rsprot_p1(buf, cx | (cy << 2) | (cz << 4) | (ca << 6));
    wev_put_delta(buf, cx, dx);
    wev_put_delta(buf, cy, dy);
    wev_put_delta(buf, cz, dz);
    wev_put_delta(buf, ca, dangle);
}

/*
 * The shortest signed arc from `from` to `to` in 2048-space.
 *
 * The client applies the delta by addition and masks to 0x7FF, so 1900 and
 * -148 land on the same angle — but they interpolate the long way round and
 * the short way round respectively, and the boat visibly spins. This is the
 * server half of the client's own shortest-arc rule (SAILING.md §5.5, the
 * 1024 threshold).
 */
static int
wev_angle_delta(int from, int to)
{
    int d = ((to - from) & 0x7ff);

    if( d > 1024 )
        d -= 2048;
    return d;
}

/** Where this observer's tracked list holds `view_id`, or -1. */
static int
wev_tracked_index(
    const struct ToriRSServerPlayer* player,
    int view_id)
{
    for( int i = 0; i < player->wev_tracked_count; i++ )
        if( player->wev_view_ids[i] == view_id )
            return i;
    return -1;
}

/*
 * WORLDENTITY_INFO_V7 (op 122), plus the deck rebuilds any spawn in it owes.
 *
 * Written as the exact inverse of the client's decoder
 * (3rd/rsprot/streams/worldentity_info.c) — the only statement of this layout
 * that exists on both ends, since RSProt's generator excludes the info family.
 *
 * The records are POSITIONAL: record `i` addresses entry `i` of the client's
 * own per-view list, so this observer's `wev_view_ids` has to mirror that list
 * in the same order. Op 0 removes an entry and the client compacts its list;
 * this array is compacted the same way, in the same pass, or every record
 * after the removal addresses the wrong boat from the next tick on.
 *
 * Nothing is sent when the observer tracks nothing and nothing is spawning:
 * a 1-byte "count = 0" every tick to every client would be pure noise, and the
 * existing packet-sequence selftests pin its absence.
 */

/* The spawn's position: the 4-axis transform applied to (0,0,0,0), so the
 * "delta" is the position itself -- in fine units from THIS observer's
 * build-area origin, as Jagex's server sends it (RSProx 4281: hulls at
 * 6176,6400 in a scene based at 1864,2096). The client keeps it scene-local
 * and shifts it on every rebuild (deob client.java, class467.method10438), so
 * the moves that follow stay plain deltas. */
static void
wev_put_spawn_fine(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* player,
    struct ToriRSServerVessel const* vessel)
{
    int const origin_fx = ToriRSServer_SceneOrigin(player->zone_x) * 128;
    int const origin_fz = ToriRSServer_SceneOrigin(player->zone_z) * 128;

    wev_put_transform(buf, vessel->fine_x - origin_fx, 0, vessel->fine_z - origin_fz,
                      vessel->angle & 0x7ff);
}

/*
 * WORLDENTITY_INFO's records at any revision RSProt lays out
 * (worldentity_info_layout.c, from spec/streams/worldentity_info.ini): the
 * spawn record's fields in their wire order, the update's flag byte, and the
 * extended blocks (the op mask, the sequence) in theirs, each with its
 * transform. The 239 wire writes its own through the payload hooks.
 */
static WorldEntityInfoV7Write const*
we_layout_for(struct ToriRSServerPlayer const* player)
{
    return worldentity_info_v7_write(srv_wire_rsprot(player));
}

static uint32_t
we_layout_bit(
    WorldEntityInfoV7Write const* lay,
    int block)
{
    for( int i = 0; i < lay->ext_count; i++ )
    {
        if( lay->ext[i].block == block )
            return lay->ext[i].bit;
    }
    assert(0 && "a world entity block the layout does not have");
    return 0;
}

/* The extended blocks `flags` names, in the layout's order. */
static void
we_layout_put_ext(
    struct RsprotBuf* buf,
    WorldEntityInfoV7Write const* lay,
    int flags,
    int op_mask,
    int seq_id,
    int seq_delay)
{
    for( int i = 0; i < lay->ext_count; i++ )
    {
        RsprotWeExtWriteBlock const* b = &lay->ext[i];

        if( !(flags & (int)b->bit) )
            continue;
        if( b->block == RSPROT_WE_EXT_OPS )
            b->put[0](buf, op_mask);
        else
        {
            b->put[0](buf, seq_id & 0xffff);
            b->put[1](buf, seq_delay & 0xff);
        }
    }
}

void
ToriRSServer_SendWorldEntityInfo(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv;
    struct RsprotBuf buf;
    struct ToriRSServerVessel* spawning[TORIRSSERVER_WEV_VIEW_MAX];
    int spawning_count = 0;
    int kept_ids[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_serials[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_x[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_z[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_angle[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_seq_stamps[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_teleport_stamps[TORIRSSERVER_WEV_VIEW_MAX];
    int kept_count = 0;
    const struct ToriRSServerWirePayload* pl;
    WorldEntityInfoV7Write const* we_lay;

    assert(player);
    srv = player->world;
    if( !srv || !wire_is_v5(player) )
        return;
    pl = wire_payload(player);
    we_lay = we_layout_for(player);
    if( !we_lay && (!pl || !pl->wev_spawn_scalars) )
        return;

    /* Everything live with a view id, lowest first, that this observer is not
     * already tracking. S2 publishes every hull to every client: culling by
     * range is a despawn/respawn policy, and the interpolator would have to be
     * re-seeded on every re-entry — C4's problem, not this one's.
     *
     * "Already tracking" is a SERIAL match, not a view-id match: a hull that
     * sank and one that took its view id in the same tick share every number
     * except that one, and treating the second as the first sends the client a
     * move where it needs a respawn. */
    for( int view = 1; view <= TORIRSSERVER_WEV_VIEW_MAX; view++ )
    {
        struct ToriRSServerVessel* vessel = ToriRSServer_VesselByView(srv, view);
        int at;

        if( !vessel )
            continue;
        at = wev_tracked_index(player, view);
        if( at >= 0 && player->wev_serials[at] == vessel->serial )
            continue;
        spawning[spawning_count++] = vessel;
    }
    if( player->wev_tracked_count == 0 && spawning_count == 0 )
        return;

    open_packet(&buf, 1024);
    rsprot_p1(&buf, player->wev_tracked_count);
    for( int i = 0; i < player->wev_tracked_count; i++ )
    {
        int view = player->wev_view_ids[i];
        struct ToriRSServerVessel* vessel = ToriRSServer_VesselByView(srv, view);
        int dx;
        int dz;
        int dangle;

        /* A different serial under the same view id is a DIFFERENT HULL, and
         * the only record that can say so is the despawn: the config id and the
         * deck size live in the spawn trailer, which the loop above has already
         * queued this hull for. The client applies collected despawns before
         * the trailer's spawns, so both land in this one packet. */
        if( !vessel || player->wev_serials[i] != vessel->serial )
        {
            /* Op 0 carries no flags byte at all — the deob's `if (op != 0)`
             * guards every remaining read of the record. The entry is dropped
             * from `kept`, which is the compaction the client performs. */
            rsprot_p1(&buf, 0);
            continue;
        }

        dx = vessel->fine_x - player->wev_last_fine_x[i];
        dz = vessel->fine_z - player->wev_last_fine_z[i];
        dangle = wev_angle_delta(player->wev_last_angle[i], vessel->angle);
        /* updateFlags' sequence bit (0x1; 0x2 at 242): the one-shot wire seq
         * (the sink family), sent once per seq_stamp bump per observer. The
         * op-mask bit stays spawn-only. */
        {
            int flags = 0;

            if( vessel->seq_id >= 0 &&
                player->wev_seq_stamps[i] != vessel->seq_stamp )
                flags |= we_lay ? (int)we_layout_bit(we_lay, RSPROT_WE_EXT_SEQUENCE)
                                : ToriRSServer_WireWevSeqFlag(pl);
        int teleport = player->wev_teleport_stamps[i] != vessel->teleport_stamp;
        if( dx == 0 && dz == 0 && dangle == 0 && !teleport )
        {
            /* Op 1 is the flags-only record: the slot has to be described
             * (the count addresses it positionally) and there is nothing to
             * say about it. */
            rsprot_p1(&buf, 1);
            if( we_lay )
                we_lay->ext_flag(&buf, flags);
            else
                rsprot_p1(&buf, flags);
        }
        else
        {
            /* Ordinary sailing interpolates. Recovery/checkpoint relocation
             * explicitly snaps once per observer, including a zero-distance
             * discontinuity used to reset interpolation coherently. */
            rsprot_p1(&buf, teleport ? 3 : 2);
            wev_put_transform(&buf, dx, 0, dz, dangle);
            if( we_lay )
                we_lay->ext_flag(&buf, flags);
            else
                rsprot_p1(&buf, flags);
        }
        if( we_lay )
            we_layout_put_ext(&buf, we_lay, flags, 0, vessel->seq_id, vessel->seq_delay);
        else if( flags && pl->wev_seq )
            pl->wev_seq(&buf, vessel->seq_id, vessel->seq_delay);
        else if( flags )
        {
            /* Same shape the client reads: seq u16 BE (65535 clears), then
             * the delay byte in 20 ms client ticks. */
            rsprot_p2_12(&buf, vessel->seq_id & 0xFFFF);
            rsprot_p1(&buf, vessel->seq_delay & 0xFF);
        }
        }
        kept_ids[kept_count] = view;
        kept_serials[kept_count] = vessel->serial;
        kept_x[kept_count] = vessel->fine_x;
        kept_z[kept_count] = vessel->fine_z;
        kept_angle[kept_count] = vessel->angle;
        kept_seq_stamps[kept_count] = vessel->seq_stamp;
        kept_teleport_stamps[kept_count] = vessel->teleport_stamp;
        kept_count++;
    }

    /* --- the spawn trailer, read by the client "while bytes remain" --- */
    for( int i = 0; i < spawning_count; i++ )
    {
        struct ToriRSServerVessel* vessel = spawning[i];
        int zones_x = 0;
        int zones_z = 0;

        ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
        /* The nibbles are ZONE counts and the client multiplies each by 8; a
         * deck wider than 15 zones cannot be named at all. VesselSpawn's own
         * reservation is bounded well below that. */
        assert(zones_x >= 1);
        assert(zones_x <= 15);
        assert(zones_z >= 1);
        assert(zones_z <= 15);

        rsprot_p2_12(&buf, vessel->view_id);
        if( we_lay )
        {
            /* The layout's fields in its order. The op-mask block is sent on
             * every spawn, so the entity's right-click ops are stated once, at
             * the only point the client has nothing to fall back on. */
            int const ops_bit = (int)we_layout_bit(we_lay, RSPROT_WE_EXT_OPS);

            for( int f = 0; f < we_lay->spawn_count; f++ )
            {
                RsprotWeSpawnWriteItem const* item = &we_lay->spawn[f];

                switch( item->item )
                {
                case RSPROT_WE_SPAWN_ID:
                    item->put(&buf, vessel->config_id);
                    break;
                case RSPROT_WE_SPAWN_PRIORITY:
                    item->put(&buf, vessel->priority);
                    break;
                case RSPROT_WE_SPAWN_SIZE_PACKED:
                    item->put(&buf, ((zones_x & 0xf) << 4) | (zones_z & 0xf));
                    break;
                case RSPROT_WE_SPAWN_EXT_FLAGS:
                    item->put(&buf, ops_bit);
                    break;
                case RSPROT_WE_SPAWN_FINE:
                    wev_put_spawn_fine(&buf, player, vessel);
                    break;
                case RSPROT_WE_SPAWN_EXT_PAYLOAD:
                    we_layout_put_ext(&buf, we_lay, ops_bit, TORIRSSERVER_WEV_OP_MASK_ALL, 0, 0);
                    break;
                default:
                    /* SIZE_X, SIZE_Z and LEVEL are older records' fields. */
                    assert(0 && "a spawn field this server does not write");
                    break;
                }
            }
        }
        else
        {
            /* updateFlags: the op-mask bit (0x2; 0x1 at 242). Sent on every spawn so the
             * entity's right-click ops are stated once, at the only point the
             * client has nothing to fall back on. */
            if( pl->wev_spawn_header )
                pl->wev_spawn_header(&buf, ToriRSServer_WireWevOpsFlag(pl),
                                     ((zones_x & 0xf) << 4) | (zones_z & 0xf),
                                     vessel->priority, vessel->config_id);
            else
            {
                rsprot_p1(&buf, 0x2);
                pl->wev_spawn_scalars(
                    &buf, ((zones_x & 0xf) << 4) | (zones_z & 0xf), vessel->priority,
                    vessel->config_id);
            }
            wev_put_spawn_fine(&buf, player, vessel);
            pl->wev_op_mask(&buf, TORIRSSERVER_WEV_OP_MASK_ALL);
        }

        kept_ids[kept_count] = vessel->view_id;
        kept_serials[kept_count] = vessel->serial;
        kept_x[kept_count] = vessel->fine_x;
        kept_z[kept_count] = vessel->fine_z;
        kept_angle[kept_count] = vessel->angle;
        /* Recorded unsent: a client that just learned of the hull has no
         * business replaying a sink already in progress. */
        kept_seq_stamps[kept_count] = vessel->seq_stamp;
        kept_teleport_stamps[kept_count] = vessel->teleport_stamp;
        kept_count++;
    }

    flush(player, &buf, OP_WORLDENTITY_INFO, 2);

    for( int i = 0; i < kept_count; i++ )
    {
        player->wev_view_ids[i] = kept_ids[i];
        player->wev_serials[i] = kept_serials[i];
        player->wev_last_fine_x[i] = kept_x[i];
        player->wev_last_fine_z[i] = kept_z[i];
        player->wev_last_angle[i] = kept_angle[i];
        player->wev_seq_stamps[i] = kept_seq_stamps[i];
        player->wev_teleport_stamps[i] = kept_teleport_stamps[i];
    }
    player->wev_tracked_count = kept_count;

    /*
     * The deck maps, each inside a SET_ACTIVE_WORLD sandwich addressed to its
     * own view (docs/archive/2026-08/SAILING_PLAN.md S2.3). After the info packet, never
     * before it: the client asserts that the id names a live view, and the
     * spawn above is what makes it live.
     *
     * The root is re-selected at the end because the cursor persists until
     * SERVER_TICK_END, and everything after this — PLAYER_INFO's placement,
     * the zone flush — is root-world.
     */
    if( spawning_count > 0 )
    {
        for( int i = 0; i < spawning_count; i++ )
        {
            ToriRSServer_SendSetActiveWorldId(
                player, spawning[i]->view_id, ToriRSServer_VesselDeckPlane(spawning[i]));
            ToriRSServer_SendRebuildWorldEntity(player, spawning[i]);
        }
        ToriRSServer_SendSetActiveWorld(player);
    }
}

/* ------------------------------------------------------------------ */
/* Interfaces                                                          */
/* ------------------------------------------------------------------ */

/*
 * Content often names `toplevel_osrs_stretch:sidemodal` / `:xp_drops` (etc.)
 * even after Display has remounted Fixed/Modern. Those are role aliases for
 * the live gameframe's matching slot — rewrite by the `:role` suffix. No list
 * of tops, no numeric ids.
 *
 * Modal slots use the uids if_opentop already bound on the player (also used
 * for modal-mount bookkeeping). Other HUD roles resolve `<live_top>:<role>`
 * through the component pack, but only when the *source* interface is itself
 * a gameframe top (has `:mainmodal`) — so nested panels like `orbs:xp_drops`
 * are never rewritten onto the HUD slot.
 *
 * Only rewrite when the named component lives on a *different* interface than
 * the session's live top; same-top spellings are already correct.
 */
int
ToriRSServer_CanonicalGameframeUid(
    struct ToriRSServerPlayer const* player,
    int uid)
{
    int canonical = ToriRSServer_Ids()->iface_gameframe;
    int live_iface;
    const char* name;
    const char* colon;
    const char* canonical_name;
    char probe[128];
    int found;

    assert(player);
    live_iface = ToriRSServer_PlayerGameframeIface(player);
    if( uid <= 0 || live_iface <= 0 || live_iface == canonical ||
        TORIRSSERVER_COM_GROUP(uid) != live_iface )
        return uid;
    name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, uid);
    canonical_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, canonical);
    if( !name || !canonical_name )
        return uid;
    colon = strrchr(name, ':');
    if( !colon || colon[1] == '\0' )
        return uid;
    snprintf(probe, sizeof(probe), "%s:%s", canonical_name, colon + 1);
    found = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, probe);
    return found > 0 ? found : uid;
}

int
ToriRSServer_CanonicalChatLineUid(int uid)
{
    int const first = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatbox:line0");
    int const last = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatbox:line499");

    return first > 0 && uid > first && uid <= last ? first : uid;
}

static int
ToriRSServer_RemapGameframeSlotUid(
    struct ToriRSServerPlayer* player,
    int uid)
{
    const char* name;
    const char* colon;
    const char* role;
    const char* src_iface_name;
    const char* live_iface_name;
    char probe[128];
    int live;
    int live_iface;
    int src_iface;

    assert(player);
    if( uid <= 0 )
        return uid;
    live_iface = ToriRSServer_PlayerGameframeIface(player);
    if( live_iface > 0 && TORIRSSERVER_COM_GROUP(uid) == live_iface )
        return uid;
    name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, uid);
    if( !name )
        return uid;
    colon = strrchr(name, ':');
    if( !colon || colon[1] == '\0' )
        return uid;
    role = colon + 1;
    if( strcmp(role, "mainmodal") == 0 )
        live = ToriRSServer_PlayerMainmodal(player);
    else if( strcmp(role, "sidemodal") == 0 )
        live = ToriRSServer_PlayerSidemodal(player);
    else if( strcmp(role, "floater") == 0 )
        live = ToriRSServer_PlayerFloater(player);
    else
    {
        src_iface = TORIRSSERVER_COM_GROUP(uid);
        src_iface_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, src_iface);
        live_iface_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, live_iface);
        if( !src_iface_name || !live_iface_name || live_iface <= 0 )
            return uid;
        snprintf(probe, sizeof(probe), "%s:mainmodal", src_iface_name);
        if( ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, probe) <= 0 )
            return uid;
        snprintf(probe, sizeof(probe), "%s:%s", live_iface_name, role);
        live = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, probe);
    }
    return live > 0 ? live : uid;
}

void
ToriRSServer_SendIfOpentop(
    struct ToriRSServerPlayer* player,
    int group)
{
    struct RsprotBuf buf;

    /* Mutate authority before the packet is observable. A resync built from a
     * send-after-the-fact cache can otherwise preserve mounts the new root has
     * already destroyed in the golden client. */
    ToriRSServer_IfStateOpenTop(&player->interfaces, group);
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_opentop )
            pl->if_opentop(&buf, group);
        else
            rsprot_p2_21(&buf, group);
    }
    flush(player, &buf, OP_IF_OPENTOP, 0);
}

/* The packet alone. A root switch moves slots between two roots by name, and
 * the gameframe remap would fold both ends onto the live one. */
static void
send_if_movesub_wire(
    struct ToriRSServerPlayer* player,
    int source_uid,
    int dest_uid)
{
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_movesub )
            pl->if_movesub(&buf, source_uid, dest_uid);
        else
        {
            /* Rev 230 IfMoveSubEncoder: destination then source, both p4Alt1. */
            rsprot_p4_4321(&buf, dest_uid);
            rsprot_p4_4321(&buf, source_uid);
        }
    }
    flush(player, &buf, OP_IF_MOVESUB, 0);
}

void
ToriRSServer_SendIfMovesub(
    struct ToriRSServerPlayer* player,
    int source_uid,
    int dest_uid)
{
    source_uid = ToriRSServer_RemapGameframeSlotUid(player, source_uid);
    dest_uid = ToriRSServer_RemapGameframeSlotUid(player, dest_uid);
    ToriRSServer_IfStateMoveSub(&player->interfaces, source_uid, dest_uid);
    send_if_movesub_wire(player, source_uid, dest_uid);
}

static void
ToriRSServer_GameframeBindSlots(
    struct ToriRSServerPlayer* player,
    int group,
    const char* top_name)
{
    char name[128];
    int uid;

    assert(player);
    assert(top_name);
    player->gameframe_iface = group;

    snprintf(name, sizeof(name), "%s:mainmodal", top_name);
    uid = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, name);
    player->gameframe_mainmodal = uid;

    snprintf(name, sizeof(name), "%s:sidemodal", top_name);
    uid = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, name);
    player->gameframe_sidemodal = uid;

    snprintf(name, sizeof(name), "%s:floater", top_name);
    uid = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, name);
    player->gameframe_floater = uid;

    /* `helper_content`, the innermost of the three helper layers -- see
     * ToriRSServerIds.com_gameframe_helper for why not `helper`. */
    snprintf(name, sizeof(name), "%s:helper_content", top_name);
    uid = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, name);
    player->gameframe_helper = uid;
}

static int
gameframe_mount_index(
    const struct ToriRSServerInterfaceState* state,
    int target_uid)
{
    assert(state);
    for( int i = 0; i < state->mount_count; i++ )
        if( state->mounts[i].target_uid == target_uid )
            return i;
    return -1;
}

/* A mount target only exists if the group holding it is on screen: either the
 * root itself, or a group mounted somewhere inside it. */
static int
gameframe_group_present(
    struct ToriRSServerPlayer const* player,
    int group)
{
    assert(player);
    if( group == ToriRSServer_PlayerGameframeIface(player) )
        return 1;
    for( int i = 0; i < player->interfaces.mount_count; i++ )
        if( player->interfaces.mounts[i].interface_id == group )
            return 1;
    return 0;
}

/*
 * Everything the server has open that `gameframe.enum` does not name.
 *
 * IF_OPENTOP destroys the client's entire widget tree, and the enum is only the
 * login set — chatbox, orbs, the fourteen sidebar tabs. A modal the player has
 * open, a raid HUD mounted in `overlay_atmosphere`, a panel nested inside one
 * of the enum's own groups: those are server authority too, and the root switch
 * clears their mount records along with everything else. Nothing ever mounts
 * them again, so a Display-panel layout switch taken mid-raid removed the HUD
 * permanently — the symptom this exists to fix, and the reason
 * `~xpdrops_sync_mount` had to be spelled out by hand in gameframe_layout.rs2.
 *
 * So the mount table is snapshotted before the root is replaced and replayed
 * after the enum has rebuilt the frame. Replay order is mount order, which is
 * chronological, so a parent group is always re-opened before the child whose
 * target uid names it.
 */
static void
ToriRSServer_GameframeCarryMounts(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerIfMount* carried,
    int carried_count)
{
    assert(player);
    assert(carried);
    for( int i = 0; i < carried_count; i++ )
    {
        /* Slots are named against whichever top the content spelled. The
         * remapper moves a `:role` slot onto the live root; a uid already under
         * it comes back unchanged. */
        int uid = ToriRSServer_RemapGameframeSlotUid(player, carried[i].target_uid);
        int at = gameframe_mount_index(&player->interfaces, uid);

        /* The enum's own rebuild — or an onIfOpen it ran — may already have put
         * this back. Only an identical mount counts: a slot now holding some
         * other group is the older state, and the snapshot is the newer. */
        if( at >= 0 &&
            player->interfaces.mounts[at].interface_id == carried[i].interface_id &&
            player->interfaces.mounts[at].type == carried[i].type )
            continue;
        if( !gameframe_group_present(player, TORIRSSERVER_COM_GROUP(uid)) )
        {
            /* A slot on the root that was just replaced, with no `:role`
             * spelling for the remapper to follow. Re-sending it would address
             * a group the client no longer has. */
            fprintf(stderr,
                    "torirsserver: if_opentop drops interface %d — target 0x%08x has "
                    "no slot under the new root\n",
                    carried[i].interface_id,
                    (unsigned)uid);
            continue;
        }
        ToriRSServer_SendIfOpensub(
            player,
            TORIRSSERVER_COM_GROUP(uid),
            TORIRSSERVER_COM_CHILD(uid),
            carried[i].interface_id,
            carried[i].type);
        ToriRSServer_ScriptsEngineMounted(player, carried[i].interface_id);
    }
}

/* VARP_SMALL when it fits its signed byte, as every varp write picks. */
static void
send_varp_value(
    struct ToriRSServerPlayer* player,
    int varp)
{
    int32_t const value = ToriRSServer_Varp(player, varp);

    if( value >= -128 && value <= 127 )
        ToriRSServer_SendVarpSmall(player, varp, value);
    else
        ToriRSServer_SendVarpLarge(player, varp, value);
}

/*
 * What follows every root, first or switched to.
 *
 * A phone is re-sent one varp at its CURRENT value as each root comes up --
 * toplevel_temp for toplevel_display, chat_filter_assist for toplevel_osm
 * (RSProx index 4398: 1021 at [0] and [44], 1055 at [0], [36] and [73]; no
 * desktop session re-sends either) -- whether or not it changed, which the
 * mark-on-change path would never do.
 *
 * Then content hears the root went up (`[proc,if_opened]`, on the player's
 * engine queue), which is where it arms the side stones every switch arms
 * (player/osrs243/gameframe_stones.rs2).
 */
static void
gameframe_root_opened(
    struct ToriRSServerPlayer* player,
    int group)
{
    struct ToriRSServer* srv = player->world;
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();

    assert(player);
    if( ToriRSServer_PlayerIsMobile(player) )
    {
        int varp = -1;

        if( group == ids->iface_toplevel_display )
            varp = ToriRSServer_WorldVarp("varp_toplevel_temp");
        else if( group == ids->iface_toplevel_osm )
            varp = ToriRSServer_WorldVarp("varp_chat_filter_assist");
        if( varp >= 0 )
            send_varp_value(player, varp);
    }
    (void)srv;
    ToriRSServer_ScriptsEngineMounted(player, group);
}

void
ToriRSServer_GameframeOpentop(
    struct ToriRSServerPlayer* player,
    int group)
{
    const char* top_name;
    const struct ToriRSServerEnumDef* frame;
    const struct ToriRSServerIds* ids = ToriRSServer_Ids();
    struct ToriRSServerIfMount carried[TORIRSSERVER_IF_MOUNT_MAX];
    int carried_count;
    int hud_in_frame = 0;

    assert(player);
    top_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, group);
    if( !top_name )
    {
        fprintf(stderr, "torirsserver: if_opentop group=%d has no pack name\n", group);
        return;
    }

    /* A root is already up, so this is a SWITCH, and Jagex makes a switch by
     * moving what is open rather than opening it again -- a Fixed/Resizable
     * change (RSProx index 1835) and the welcome screen's Play (4339 [5],
     * 4398 [36]) alike. Only a session's first root is built from the enum. */
    {
        int const live = player->interfaces.root_interface;

        if( live > 0 && live != group && ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, live) )
        {
            ToriRSServer_GameframeSwitchTop(player, group);
            return;
        }
    }

    /* Before IF_OPENTOP, which is what clears the table. */
    carried_count = player->interfaces.mount_count;
    assert(carried_count >= 0);
    assert(carried_count <= TORIRSSERVER_IF_MOUNT_MAX);
    memcpy(carried, player->interfaces.mounts, (size_t)carried_count * sizeof(carried[0]));

    ToriRSServer_SendIfOpentop(player, group);
    ToriRSServer_GameframeBindSlots(player, group, top_name);

    /* Keep the static ids table's "current stretch" aliases pointed at the
     * live top so C call sites that still read ids->com_gameframe_mainmodal
     * see the right slots after a switch. */
    if( ids )
    {
        /* iface_gameframe stays the stretch default for selftests that pin
         * login; session state is player->gameframe_*. */
        (void)ids;
    }

    frame = ToriRSServer_ContentEnum(top_name);
    /* A world that mounts its own frame (feature:gameframe absent) has no
     * mount table: its script opens each panel. */
    if( (!frame || frame->count == 0) && ToriRSServer_IdsFeatureAbsent("gameframe") )
        frame = NULL;
    else if( !frame || frame->count == 0 )
        fprintf(stderr,
                "torirsserver: no `%s` gameframe enum — HUD/tabs will be empty\n",
                top_name);
    else
        for( int i = 0; i < frame->count; i++ )
        {
            ToriRSServer_SendIfOpensub(
                player,
                group,
                frame->values[i].key & 0xffff,
                frame->values[i].value,
                1);
            ToriRSServer_ScriptsEngineMounted(player, frame->values[i].value);
            if( ids && frame->values[i].value == ids->iface_hpbar_hud )
                hud_in_frame = 1;
        }
    /* The frame is back; now put back what the frame does not know about. */
    ToriRSServer_GameframeCarryMounts(player, carried, carried_count);
    /* The enemy health overlay, mounted with the frame and never closed (RSProx:
     * IF_OPENSUB hpbar_hud and %hpbar_hud_npc -1 in the login burst, no
     * IF_CLOSESUB in 300 sessions; torirs_server_hpbar.c). A switch of layout
     * carries the mount above. */
    {
        const struct ToriRSServerIds* hp_ids = ToriRSServer_Ids();

        if( hp_ids && hp_ids->iface_hpbar_hud > 0 && hp_ids->com_gameframe_hpbar_hud > 0 &&
            !player->hpbar_open )
        {
            /* The frame's own enum mounts it on the stretch tops (161:2): a
             * second IF_OPENSUB here was the login burst's double mount
             * (RSProx: one). */
            if( !hud_in_frame )
                ToriRSServer_SendIfOpensub(player, TORIRSSERVER_COM_GROUP(hp_ids->com_gameframe_hpbar_hud),
                                           TORIRSSERVER_COM_CHILD(hp_ids->com_gameframe_hpbar_hud),
                                           hp_ids->iface_hpbar_hud, 1);
            player->hpbar_open = TORIRSSERVER_HPBAR_OPENING;
            /* Not marked: the login burst's varp sync sends it, once (RSProx:
             * one `hpbar_hud_npc -1`; a mark here made it two). */
            if( hp_ids->varp_hpbar_hud_npc >= 0 )
                ToriRSServer_VarpPut(player, hp_ids->varp_hpbar_hud_npc, -1);
        }
    }
    /* The V2 snapshot is the authoritative commit for this root. It also
     * removes stale client-side mounts/event ranges left by an interrupted
     * layout switch. Revision 230's sender is deliberately a no-op. */
    ToriRSServer_SendIfResyncV2(player);
    gameframe_root_opened(player, group);
}

/*
 * The slots a root switch carries, in the order Jagex moves them. RSProx index
 * 4398 (Android 241.4) switches three times -- display -> osm at the welcome
 * screen's close [36], osm -> display on the world map's open [44], back on its
 * close [73] -- and every switch is IF_OPENTOP then these 34 IF_MOVESUBs, the
 * same list in the same order each time, occupied or not.
 */
static const char* const k_switch_top_roles[] = {
    "chat_container", "mainmodal",  "maincrm",         "overlay_atmosphere", "overlay_hud",
    "sidemodal",      "side0",      "side1",           "side2",              "side3",
    "side4",          "side5",      "side6",           "side7",              "side8",
    "side9",          "side10",     "side11",          "side12",             "side13",
    "sidecrm",        "pvp_icons",  "pm_container",    "orbs",               "xp_drops",
    "zeah",           "floater",    "buff_bar",        "stat_boosts_hud",    "helper_content",
    "hpbar_hud",      "popout",     "tli_listener",    "ui_highlights",
};

/* `role` on root `top_name`, or <= 0 when that root has no such slot. */
static int
switch_top_slot(
    const char* top_name,
    const char* role)
{
    char name[128];

    snprintf(name, sizeof(name), "%s:%s", top_name, role);
    return ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, name);
}

/* The slot role of a mount on the old root, if the switch carries it. */
static const char*
switch_top_role(int uid)
{
    const char* name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, uid);
    const char* colon = name ? strrchr(name, ':') : NULL;

    if( !colon )
        return NULL;
    for( size_t i = 0; i < sizeof(k_switch_top_roles) / sizeof(k_switch_top_roles[0]); i++ )
        if( strcmp(colon + 1, k_switch_top_roles[i]) == 0 )
            return k_switch_top_roles[i];
    return NULL;
}

/*
 * The slots only the new root has, opened where the recorded switch opens them.
 *
 * toplevel_osm's hotkey column is the one there is: toplevel_display has no
 * `hotkeys` slot, so the welcome screen's Play has nothing to move into it and
 * Jagex opens it instead, straight after popout's IF_MOVESUB (RSProx index 4398
 * [36]: `if_movesub ... popout (601:131)`, `if_opensub toplevel_osm:hotkeys
 * (601:40) <- osm_hotkeys (892)`, `if_movesub ... tli_listener`). That is the
 * row's place in the root's gameframe enum, so the rule here is the enum's
 * order: after the move into a slot, open the rows that follow it up to the
 * next slot the switch carries.
 *
 * Once per session: the world map's detour to toplevel_display and back sends
 * no second open ([44], [73]), because the client keeps a mount it was not told
 * to move (see the table restore in ToriRSServer_GameframeSwitchTop).
 */
static void
switch_top_open_after(
    struct ToriRSServerPlayer* player,
    int group,
    const struct ToriRSServerEnumDef* frame,
    int moved_slot)
{
    int at = -1;

    assert(player);
    assert(frame);
    for( int i = 0; i < frame->count && at < 0; i++ )
        if( (frame->values[i].key & 0xffff) == TORIRSSERVER_COM_CHILD(moved_slot) )
            at = i;
    if( at < 0 )
        return;
    for( int i = at + 1; i < frame->count; i++ )
    {
        int const child = frame->values[i].key & 0xffff;
        int const uid = (group << 16) | child;

        if( switch_top_role(uid) )
            break;
        if( gameframe_mount_index(&player->interfaces, uid) >= 0 )
            continue;
        ToriRSServer_SendIfOpensub(player, group, child, frame->values[i].value, 1);
        ToriRSServer_ScriptsEngineMounted(player, frame->values[i].value);
    }
}

void
ToriRSServer_GameframeSwitchTop(
    struct ToriRSServerPlayer* player,
    int group)
{
    struct ToriRSServerIfMount carried[TORIRSSERVER_IF_MOUNT_MAX];
    int carried_count;
    int old_top;
    const char* old_name;
    const char* new_name;
    const struct ToriRSServerEnumDef* frame;

    assert(player);
    old_top = ToriRSServer_PlayerGameframeIface(player);
    old_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, old_top);
    new_name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, group);
    assert(old_name);
    assert(new_name);

    /* Before IF_OPENTOP, which is what clears the table. */
    carried_count = player->interfaces.mount_count;
    assert(carried_count >= 0);
    assert(carried_count <= TORIRSSERVER_IF_MOUNT_MAX);
    memcpy(carried, player->interfaces.mounts, (size_t)carried_count * sizeof(carried[0]));

    ToriRSServer_SendIfOpentop(player, group);
    ToriRSServer_GameframeBindSlots(player, group, new_name);

    /* The client's table after the moves below: a slot on the old root lands
     * on its namesake, a mount inside a moved interface is untouched, and a
     * slot the list does not carry STAYS where it is. The client keys a mount
     * by its component, and its open-top touches none of them (rev 239
     * class415.method9502), so such a mount is simply out of sight until its
     * root is the top again. Recorded: the hotkey column is opened in
     * toplevel_osm:hotkeys at [36], the world map switches to toplevel_display
     * at [44] and back at [73], and no IF_CLOSESUB or second IF_OPENSUB for
     * 601:40 is ever sent (index 4398). Restored before the moves go out so
     * the opens between them can see what is already mounted. */
    for( int i = 0; i < carried_count; i++ )
    {
        int uid = carried[i].target_uid;

        if( TORIRSSERVER_COM_GROUP(uid) == old_top )
        {
            const char* role = switch_top_role(uid);
            int const to = role ? switch_top_slot(new_name, role) : 0;

            if( to > 0 )
                uid = to;
        }
        ToriRSServer_IfStateOpenSub(&player->interfaces, uid, carried[i].interface_id, carried[i].type);
    }

    frame = ToriRSServer_ContentEnum(new_name);
    for( size_t i = 0; i < sizeof(k_switch_top_roles) / sizeof(k_switch_top_roles[0]); i++ )
    {
        int const from = switch_top_slot(old_name, k_switch_top_roles[i]);
        int const to = switch_top_slot(new_name, k_switch_top_roles[i]);

        if( from > 0 && to > 0 )
            send_if_movesub_wire(player, from, to);
        if( to > 0 && frame )
            switch_top_open_after(player, group, frame, to);
        /* The orbs, opened again in the slot they were just moved to: every
         * recorded switch does, and always straight after xp_drops' move, the
         * one that follows their own (index 4339 [5]; 4398 [36], [44], [73]).
         * It is what runs their onload against the new root. Their arming
         * (`[proc,if_opened]`) re-synchronises the regen timers. */
        if( strcmp(k_switch_top_roles[i], "xp_drops") == 0 )
        {
            int const orbs_slot = switch_top_slot(new_name, "orbs");
            int const at = orbs_slot > 0 ? gameframe_mount_index(&player->interfaces, orbs_slot) : -1;

            if( at >= 0 )
            {
                int const orbs = player->interfaces.mounts[at].interface_id;

                ToriRSServer_SendIfOpensub(player,
                                           TORIRSSERVER_COM_GROUP(orbs_slot),
                                           TORIRSSERVER_COM_CHILD(orbs_slot),
                                           orbs,
                                           player->interfaces.mounts[at].type);
                ToriRSServer_ScriptsEngineMounted(player, orbs);
            }
        }
    }

    gameframe_root_opened(player, group);
}

void
ToriRSServer_SendIfOpensub(
    struct ToriRSServerPlayer* player,
    int parent,
    int child,
    int group,
    int type)
{
    /* RSProt IfOpenSubEncoder: p1 type, p2Alt2 interfaceId,
     * p4Alt3 destinationCombinedId (parent << 16 | child). */
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    int uid = ToriRSServer_RemapGameframeSlotUid(player, (parent << 16) | (child & 0xffff));

    parent = (uid >> 16) & 0xffff;
    child = uid & 0xffff;

    /* Every main modal mounts with a shape: 16,431 of the 16,467 openings in
     * the recordings send one just before. A screen whose script names none is
     * the small one, and must say so, or it would be as tall as a bank that was
     * open before it. */
    if( type == 0 && uid == ToriRSServer_PlayerMainmodal(player) )
    {
        if( !player->mainmodal_shape_told )
            ToriRSServer_SendMainmodalShape(player, TORIRSSERVER_MAINMODAL_SHAPE_SMALL);
        player->mainmodal_shape_told = 0;
    }

    if( !ToriRSServer_IfStateOpenSub(&player->interfaces, uid, group, type) )
    {
        fprintf(stderr,
                "torirsserver: cannot register IF_OPENSUB %d:%d <- %d type %d\n",
                parent, child, group, type);
        /* Revision 239 must never send a mutation its later IF_RESYNC_V2
         * cannot reproduce. The classic wire has no V2 registry contract. */
        if( wire_is_v5(player) )
            return;
    }

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_opensub )
            pl->if_opensub(&buf, group, uid, type);
        else
        {
            rsprot_p1(&buf, type);
            rsprot_p2_12_add128(&buf, group);
            rsprot_p4_2143(&buf, uid);
        }
    }
    flush(player, &buf, OP_IF_OPENSUB, 0);
    /* Only a modal sub (type 0) makes the slot modal. An overlay (type 1) in
     * the chatbox slot is OSRS's sticky chat -- Tutorial Island's instruction
     * box -- and the reference's containsModalInterface does not count it:
     * the player keeps acting, and walking does not close it. */
    ToriRSServer_NoteModalMount(srv, uid, type == 1 ? 0 : group);
    /* No script runs from here. What an interface needs once it is up --
     * events armed, an inventory transmitted, a nested body opened -- is
     * content's `[proc,if_opened]`: called by the script that opened it, right
     * after its `if_opensub`, or queued for the player
     * (`ToriRSServer_ScriptsEngineMounted`) when the engine mounted it on its
     * own. It was an `[if_open]` trigger run inside whichever script's command
     * reached here, where the script debugger could not stop in it. */
}

void
ToriRSServer_SendMainmodalShape(
    struct ToriRSServerPlayer* player,
    int shape)
{
    int const args[2] = { -1, shape };

    assert(player);
    if( !wire_is_v5(player) )
        return;
    ToriRSServer_SendRunClientscript(
        player, TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_BACKGROUND, args, 2);
}

/* A clientscript that names the main modal's shape, whoever sends it. */
static void
note_mainmodal_shape(
    struct ToriRSServerPlayer* player,
    int script_id)
{
    if( script_id == TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_BACKGROUND ||
        script_id == TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_OPEN )
        player->mainmodal_shape_told = 1;
}

/*
 * Reference layout: the per-argument type string (newline-terminated), then the
 * arguments in REVERSE order, then the script id.
 *
 * The reverse order is not a quirk of this port — the reference's writer pushes
 * the CS2 operand stack, which unwinds last-argument-first. `osrs230_parse.c`
 * reads it back the same way.
 */
void
ToriRSServer_SendRunClientscriptMixed(
    struct ToriRSServerPlayer* player,
    int script_id,
    const char* types,
    int const* intv,
    const char* const* strv,
    int argc)
{
    struct RsprotBuf buf;

    /* Sized for the string case, not the int one. A multi-choice option list is
     * one string carrying every row (see PKT_RUNCLIENTSCRIPT_STR_LEN), and five
     * rows of dialogue is comfortably past a kilobyte. */
    open_packet(&buf, 4096);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->run_clientscript )
            pl->run_clientscript(&buf, script_id, types, intv, strv, argc);
        else
        {
        for( int i = 0; i < argc; i++ )
            rsprot_p1(&buf, types && types[i] ? (uint8_t)types[i] : (uint8_t)'i');
        rsprot_p1(&buf, '\n');
        for( int i = argc - 1; i >= 0; i-- )
        {
            if( types && types[i] == 's' )
                put_text_nl(&buf, strv && strv[i] ? strv[i] : "");
            else
                rsprot_p4_1234(&buf, intv ? intv[i] : 0);
        }
        rsprot_p4_1234(&buf, script_id);
        }
    }
    flush(player, &buf, OP_RUNCLIENTSCRIPT, 2);
    note_mainmodal_shape(player, script_id);
}

void
ToriRSServer_SendRunClientscript(
    struct ToriRSServerPlayer* player,
    int script_id,
    int const* args,
    int argc)
{
    ToriRSServer_SendRunClientscriptMixed(player, script_id, NULL, args, NULL, argc);
}

int
ToriRSServer_SendRunClientscriptTyped(
    struct ToriRSServerPlayer* player,
    int script_id,
    const char* types,
    const struct WireClientScriptArg* args,
    int argc)
{
    struct RsprotBuf buf;

    assert(player);
    if( !wire_is_v5(player) )
        return 0;

    /* RUNCLIENTSCRIPT is VAR_SHORT, so 65535 is the protocol ceiling. Leave
     * headroom in the packet arena for ordinary adjacent server work; an
     * argument set larger than this fails closed through rsprot_buf_ok(). */
    open_packet(&buf, 60 * 1024);
    if( !wire_encode_runclientscript(&buf, script_id, types, args, argc) )
    {
        fprintf(stderr, "torirsserver: refused invalid rev239 RUNCLIENTSCRIPT %d\n", script_id);
        return 0;
    }
    flush(player, &buf, OP_RUNCLIENTSCRIPT, 2);
    note_mainmodal_shape(player, script_id);
    return 1;
}

void
ToriRSServer_SendIfSetevents(
    struct ToriRSServerPlayer* player,
    int uid,
    int from,
    int to,
    int events)
{
    uint32_t events1;
    uint32_t events2;

    ToriRSServer_IfStateSplitClassicEvents((uint32_t)events, &events1, &events2);
    ToriRSServer_SendIfSeteventsV2(player, uid, from, to, events1, events2);
}

void
ToriRSServer_SendIfSeteventsV2(
    struct ToriRSServerPlayer* player,
    int uid,
    int from,
    int to,
    uint32_t events1,
    uint32_t events2)
{
    /* RSProt IfSetEventsEncoder: p4Alt3 combinedId, p2Alt2 start, p4Alt1
     * events, p2 end. */
    struct RsprotBuf buf;

    if( !ToriRSServer_IfStateSeteventsV2(
            &player->interfaces, uid, from, to, events1, events2) )
    {
        fprintf(stderr,
                "torirsserver: cannot register IF_SETEVENTS %d:%d range %d..%d\n",
                (uid >> 16) & 0xffff, uid & 0xffff, from, to);
        if( wire_is_v5(player) )
            return;
    }

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setevents )
            pl->if_setevents(&buf, uid, from, to, events1, events2);
        else
        {
            uint32_t classic = events1 | ((events2 & UINT32_C(0x3ff)) << 1);

            rsprot_p4_2143(&buf, uid);
            rsprot_p2_12_add128(&buf, from);
            rsprot_p4_4321(&buf, (int32_t)classic);
            rsprot_p2_12(&buf, to);
        }
    }
    flush(player, &buf, OP_IF_SETEVENTS, 0);
}

void
ToriRSServer_SendIfResyncV2(struct ToriRSServerPlayer* player)
{
    struct RsprotBuf buf;
    size_t capacity;

    if( !wire_is_v5(player) )
        return;
    capacity = ToriRSServer_IfStateResyncPayloadSize(&player->interfaces);
    if( capacity == 0 || capacity > TORIRSSERVER_IF_RESYNC_MAX_PAYLOAD )
    {
        fprintf(stderr, "torirsserver: invalid IF_RESYNC_V2 registry size %zu\n", capacity);
        return;
    }
    open_packet(&buf, capacity);
    ToriRSServer_IfStateEncodeResyncV2(&buf, &player->interfaces);
    flush(player, &buf, OP_IF_RESYNC_V2, 2);
}

void
ToriRSServer_SendIfClearinv(
    struct ToriRSServerPlayer* player,
    int uid)
{
    struct RsprotBuf buf;

    if( !wire_is_v5(player) )
        return;
    open_packet(&buf, 4);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        /* The wire's (RSProt's codec for its revision), else 239's
         * gCombinedIdAlt2. */
        if( pl && pl->if_clearinv )
            pl->if_clearinv(&buf, uid);
        else
            ToriRSServer_IfStateEncodeClearinv(&buf, uid);
    }
    flush(player, &buf, OP_IF_CLEARINV, 0);
}

void
ToriRSServer_SendTriggerOndialogabort(struct ToriRSServerPlayer* player)
{
    struct RsprotBuf buf;

    if( !wire_is_v5(player) )
        return;
    open_packet(&buf, 1);
    flush(player, &buf, OP_TRIGGER_ONDIALOGABORT, 0);
}

/* ------------------------------------------------------------------ */
/* Scalars                                                             */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Interface setters                                                   */
/* ------------------------------------------------------------------ */

/*
 * All five carry a p4 combined uid ((interface << 16) | child), which is how
 * rev 230 addresses a component. lc254's flat p2 component id does not exist
 * here — see the osrs230_parse overrides for the reading half.
 */

void
ToriRSServer_SendIfSettext(
    struct ToriRSServerPlayer* player,
    int uid,
    const char* text)
{
    struct RsprotBuf buf;

    open_packet(&buf, 512);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_settext )
            pl->if_settext(&buf, uid, text);
        else
        {
            rsprot_p4_1234(&buf, uid);
            put_text_nl(&buf, text ? text : "");
        }
    }
    flush(player, &buf, OP_IF_SETTEXT, 2);
}

void
ToriRSServer_SendIfSetnpchead(
    struct ToriRSServerPlayer* player,
    int uid,
    int npc_id)
{
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, npc_id);
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setnpchead )
            pl->if_setnpchead(&buf, uid, npc_id);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, npc_id);
        }
    }
    flush(player, &buf, OP_IF_SETNPCHEAD, 0);
}

void
ToriRSServer_SendIfSetplayerhead(
    struct ToriRSServerPlayer* player,
    int uid)
{
    struct RsprotBuf buf;

    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setplayerhead )
            pl->if_setplayerhead(&buf, uid);
        else
        {
            rsprot_p4_1234(&buf, uid);
        }
    }
    flush(player, &buf, OP_IF_SETPLAYERHEAD, 0);
}

void
ToriRSServer_SendIfSetanim(
    struct ToriRSServerPlayer* player,
    int uid,
    int anim_id)
{
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, anim_id);
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setanim )
            pl->if_setanim(&buf, uid, anim_id);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, anim_id);
        }
    }
    flush(player, &buf, OP_IF_SETANIM, 0);
}

void
ToriRSServer_SendIfSetcolour(
    struct ToriRSServerPlayer* player,
    int uid,
    int colour)
{
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setcolour )
            pl->if_setcolour(&buf, uid, colour);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, colour);
        }
    }
    flush(player, &buf, OP_IF_SETCOLOUR, 0);
}

void
ToriRSServer_SendMinimapToggle(struct ToriRSServerPlayer* player, int state)
{
    struct RsprotBuf buf;
    assert(player);
    /* Kept for a re-attach to restate (world_resume_finish). */
    player->minimap_toggle_sent = state;
    /* The generated revision-239 codec is one U1, and the wire adapter owns
     * opcode/framing. No client-side state assignment stands in for the packet. */
    open_packet(&buf, 1);
    rsprot_p1(&buf, state);
    flush(player, &buf, PKT_NAME_MINIMAP_TOGGLE, 0);
}

/*
 * HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS -- one boolean byte (RSProt
 * HideNpcOpsEncoder and its two twins, `RSPROT_BOOL`). `pkt_name` picks which;
 * the wire adapter owns the opcode. While set, the client's world menu offers
 * only Examine for that kind.
 */
void
ToriRSServer_SendHideOps(struct ToriRSServerPlayer* player, int pkt_name, int hidden)
{
    struct RsprotBuf buf;

    assert(player);
    assert(pkt_name == PKT_NAME_HIDENPCOPS || pkt_name == PKT_NAME_HIDELOCOPS ||
           pkt_name == PKT_NAME_HIDEOBJOPS);
    /* Kept for a re-attach to restate (world_resume_finish). */
    if( pkt_name == PKT_NAME_HIDENPCOPS )
        player->hide_npc_ops_sent = hidden ? 1 : 0;
    else if( pkt_name == PKT_NAME_HIDELOCOPS )
        player->hide_loc_ops_sent = hidden ? 1 : 0;
    else
        player->hide_obj_ops_sent = hidden ? 1 : 0;
    open_packet(&buf, 1);
    rsprot_p1(&buf, hidden ? 1 : 0);
    flush(player, &buf, pkt_name, 0);
}

void
ToriRSServer_SendIfSethide(
    struct ToriRSServerPlayer* player,
    int uid,
    int hide)
{
    struct RsprotBuf buf;

    /* A content-side gameframe role is just as relative for setters as it is
     * for IF_OPENSUB: Display may have switched the live root since the
     * script was compiled. Keep the component's visibility on that root. */
    uid = ToriRSServer_RemapGameframeSlotUid(player, uid);
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_sethide )
            pl->if_sethide(&buf, uid, hide);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p1(&buf, hide ? 1 : 0);
        }
    }
    flush(player, &buf, OP_IF_SETHIDE, 0);
}

void
ToriRSServer_SendIfSetmodel(
    struct ToriRSServerPlayer* player,
    int uid,
    int model_id)
{
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setmodel )
            pl->if_setmodel(&buf, uid, model_id);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, model_id);
        }
    }
    flush(player, &buf, OP_IF_SETMODEL, 0);
}

void
ToriRSServer_SendIfSetobject(
    struct ToriRSServerPlayer* player,
    int uid,
    int obj_id,
    int value)
{
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_OBJ, obj_id);
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setobject )
            pl->if_setobject(&buf, uid, obj_id, value);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, obj_id);
            rsprot_p4_1234(&buf, value);
        }
    }
    flush(player, &buf, OP_IF_SETOBJECT, 0);
}

void
ToriRSServer_SendIfSetposition(
    struct ToriRSServerPlayer* player,
    int uid,
    int x,
    int y)
{
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setposition )
            pl->if_setposition(&buf, uid, x, y);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, x);
            rsprot_p2_12(&buf, y);
        }
    }
    flush(player, &buf, OP_IF_SETPOSITION, 0);
}

void
ToriRSServer_SendIfSetscroll(
    struct ToriRSServerPlayer* player,
    int uid,
    int position)
{
    struct RsprotBuf buf;

    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_setscroll )
            pl->if_setscroll(&buf, uid, position);
        else
        {
            rsprot_p4_1234(&buf, uid);
            rsprot_p2_12(&buf, position);
        }
    }
    flush(player, &buf, OP_IF_SETSCROLLPOS, 0);
}

void
ToriRSServer_SendIfSetrotatespeed(
    struct ToriRSServerPlayer* player,
    int uid,
    int x_speed,
    int y_speed)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    /* These seven packets do not exist in the hybrid revision-230 table.
     * Refuse rather than inventing a classic body and preserve that wire's
     * established behaviour exactly. */
    if( !pl || !pl->if_setrotatespeed )
        return;
    open_packet(&buf, 8);
    pl->if_setrotatespeed(&buf, uid, x_speed, y_speed);
    flush(player, &buf, OP_IF_SETROTATESPEED, 0);
}

void
ToriRSServer_SendIfSetangle(
    struct ToriRSServerPlayer* player,
    int uid,
    int zoom,
    int angle_x,
    int angle_y)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setangle )
        return;
    open_packet(&buf, 10);
    pl->if_setangle(&buf, uid, zoom, angle_x, angle_y);
    flush(player, &buf, OP_IF_SETANGLE, 0);
}

void
ToriRSServer_SendIfSetnpcheadActive(
    struct ToriRSServerPlayer* player,
    int uid,
    int client_npc_slot)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setnpchead_active )
        return;
    open_packet(&buf, 6);
    /* Already this client's name for the npc; see the declaration. */
    pl->if_setnpchead_active(&buf, uid, client_npc_slot);
    flush(player, &buf, OP_IF_SETNPCHEAD_ACTIVE, 0);
}

void
ToriRSServer_SendIfSetplayermodelBasecolour(
    struct ToriRSServerPlayer* player,
    int uid,
    int index,
    int colour)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setplayermodel_basecolour )
        return;
    open_packet(&buf, 6);
    pl->if_setplayermodel_basecolour(&buf, uid, index, colour);
    flush(player, &buf, OP_IF_SETPLAYERMODEL_BASECOLOUR, 0);
}

void
ToriRSServer_SendIfSetplayermodelBodytype(
    struct ToriRSServerPlayer* player,
    int uid,
    int body_type)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setplayermodel_bodytype )
        return;
    open_packet(&buf, 5);
    pl->if_setplayermodel_bodytype(&buf, uid, body_type);
    flush(player, &buf, OP_IF_SETPLAYERMODEL_BODYTYPE, 0);
}

void
ToriRSServer_SendIfSetplayermodelObj(
    struct ToriRSServerPlayer* player,
    int uid,
    int obj_id)
{
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_OBJ, obj_id);
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setplayermodel_obj )
        return;
    open_packet(&buf, 8);
    pl->if_setplayermodel_obj(&buf, uid, obj_id);
    flush(player, &buf, OP_IF_SETPLAYERMODEL_OBJ, 0);
}

void
ToriRSServer_SendIfSetplayermodelSelf(
    struct ToriRSServerPlayer* player,
    int uid,
    int copy_objs)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->if_setplayermodel_self )
        return;
    open_packet(&buf, 5);
    pl->if_setplayermodel_self(&buf, uid, copy_objs);
    flush(player, &buf, OP_IF_SETPLAYERMODEL_SELF, 0);
}

void
ToriRSServer_SendIfClosesub(
    struct ToriRSServerPlayer* player,
    int uid)
{
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;

    uid = ToriRSServer_RemapGameframeSlotUid(player, uid);
    ToriRSServer_IfStateCloseSub(&player->interfaces, uid);

    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->if_closesub )
            pl->if_closesub(&buf, uid);
        else
            rsprot_p4_1234(&buf, uid);
    }
    flush(player, &buf, OP_IF_CLOSESUB, 0);
    ToriRSServer_NoteModalMount(srv, uid, 0);
}

/*
 * P_COUNTDIALOG: open the "Enter amount" prompt.
 *
 * No payload — the packet is the whole message, and the answer comes back as
 * RESUME_P_COUNTDIALOG. The client's handler is `RS_Chat.dialog_input`, which
 * already existed; only the packet reaching it was missing.
 */
void
ToriRSServer_SendIfOpencountdialog(struct ToriRSServerPlayer* player)
{
    struct RsprotBuf buf;

    if( wire_is_v5(player) )
    {
        const char* strings[] = { "Enter amount:" };

        /* P_COUNTDIALOG was removed before rev239. The golden client exposes
         * the same prompt through clientscript 108 and returns the existing
         * RESUME_P_COUNTDIALOG packet (op 75). */
        ToriRSServer_SendRunClientscriptMixed(player, 108, "s", NULL, strings, 1);
        return;
    }

    open_packet(&buf, 4);
    flush(player, &buf, OP_P_COUNTDIALOG, 0);
}

void
ToriRSServer_SendVarpSmall(
    struct ToriRSServerPlayer* player,
    int id,
    int value)
{
    struct RsprotBuf buf;
    int client_count = ToriRSServer_VarpClientCount();

    /* A transmit declaration can belong to a world whose records the
     * connected client's cache does not hold. Never encode an id the connected client's varp array cannot
     * address; the official client treats it as a fatal protocol error. (A
     * varp of ours no client cache holds, transmit=yes or not, stops here too:
     * the array ends at the client-routed varps.) */
    if( id < 0 || (client_count > 0 && id >= client_count) )
        return;
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_VARP, id);
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->varp_small )
            pl->varp_small(&buf, id, value);
        else
        {
            rsprot_p2_12(&buf, id);
            rsprot_p1(&buf, value);
        }
    }
    flush(player, &buf, OP_VARP_SMALL, 0);
}

/*
 * VARP_LARGE: p2 id, p4 value.
 *
 * VARP_SMALL's value is a single signed byte, so anything outside -128..127
 * has to go this way. Special-attack energy is in tenths of a percent — 1000
 * for a full bar — which is exactly the case that made this necessary.
 */
void
ToriRSServer_SendVarpLarge(
    struct ToriRSServerPlayer* player,
    int id,
    int value)
{
    struct RsprotBuf buf;
    int client_count = ToriRSServer_VarpClientCount();

    if( id < 0 || (client_count > 0 && id >= client_count) )
        return;
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_VARP, id);
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->varp_large )
            pl->varp_large(&buf, id, value);
        else
        {
            rsprot_p2_12(&buf, id);
            rsprot_p4_1234(&buf, value);
        }
    }
    flush(player, &buf, OP_VARP_LARGE, 0);
}

void
ToriRSServer_SendStat(
    struct ToriRSServerPlayer* player,
    int stat,
    int level,
    int xp,
    int boosted)
{
    /* UPDATE_STAT_V2 (7 bytes). Field order is the mock's own — see the
     * osrs230_parse override that reads it back.
     *
     * The boosted level is the one with a consumer: the client derives the base
     * level from the xp and writes this into `current_level`, which is what the
     * health orb reads for hitpoints. Sending the base twice pins the orb at
     * full health forever, which is exactly what it used to do. */
    struct RsprotBuf buf;
    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->update_stat )
            pl->update_stat(&buf, stat, level, xp, boosted);
        else
        {
            rsprot_p1(&buf, stat);
            rsprot_p1(&buf, level);
            rsprot_p4_1234(&buf, xp);
            rsprot_p1(&buf, boosted);
        }
    }
    flush(player, &buf, OP_UPDATE_STAT, 0);
}

/*
 * Which player index the client is.
 *
 * Its real pool slot. The client's fallback when this never arrives is 2047 —
 * the classic self index (`local_player_pid`, task_exec_entity_info.c) — and
 * the mock used to send that sentinel deliberately, which worked only while
 * there was one client: with two, "you are 2047" is true of both, so no
 * absolute reference to a player could name one. An npc's FACE_ENTITY is the
 * absolute reference that made it visible.
 *
 * Sent once at login, before the first PLAYER_INFO, so the client registers its
 * own entity under this pid rather than under the fallback.
 */
void
ToriRSServer_SendUpdatePid(
    struct ToriRSServerPlayer* player,
    int local_pid)
{
    struct RsprotBuf buf;
    struct ToriRSServer* srv = player->world;
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();

    /* A wire whose login reply states the slot (osrs1's, 239+'s
     * LoginResponse.Ok index) has no UPDATE_PID: carried, not dropped. */
    if( wire->local_pid == WIRE_PID_LOGIN_REPLY )
        return;
    open_packet(&buf, 8);
    rsprot_p2_12(&buf, local_pid);
    rsprot_p1(&buf, 0); /* members flag */
    flush(player, &buf, OP_UPDATE_PID, 0);
}

void
ToriRSServer_SendRunEnergy(
    struct ToriRSServerPlayer* player,
    int hundredths)
{
    /* Two bytes at rev 230: energy in hundredths of a percent. */
    assert(hundredths >= 0);
    assert(hundredths <= TORIRSSERVER_RUN_ENERGY_MAX);
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->update_runenergy )
            pl->update_runenergy(&buf, hundredths);
        else
            rsprot_p2_12(&buf, hundredths);
    }
    flush(player, &buf, OP_UPDATE_RUNENERGY, 0);
}

/*
 * VARP_SYNC: the client copies every varp of its server set over its own copy
 * where the two differ, running the change hooks (rev-239 deob client.java,
 * the empty class243.field3010 packet: `field3998[i] = field4228[i]`). It is
 * how a server takes back what a clientscript predicted when the click that
 * predicted it was refused.
 */
void
ToriRSServer_SendVarpSync(struct ToriRSServerPlayer* player)
{
    assert(player);
    ToriRSServer_Send(player, OP_VARP_SYNC, NULL, 0, 0);
}

void
ToriRSServer_SendCamReset(struct ToriRSServerPlayer* player)
{
    struct RsprotBuf buf;
    open_packet(&buf, 4);
    flush(player, &buf, OP_CAM_RESET, 0);
}

void
ToriRSServer_SendCamMoveto(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int rate,
    int rate2)
{
    struct RsprotBuf buf;
    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        /* Absolute at 239, scene-local at 230 -- see torirs_server.h. */
        if( pl && pl->cam_moveto )
            pl->cam_moveto(&buf, world_x, world_z, height, rate, rate2);
        else
        {
            /* Local to the RECEIVING player's own scene window. */
            rsprot_p1(&buf, world_x - ToriRSServer_SceneOrigin(player->zone_x));
            rsprot_p1(&buf, world_z - ToriRSServer_SceneOrigin(player->zone_z));
            rsprot_p2_12(&buf, height);
            rsprot_p1(&buf, rate);
            rsprot_p1(&buf, rate2);
        }
    }
    flush(player, &buf, OP_CAM_MOVETO, 0);
}

void
ToriRSServer_SendCamLookat(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int rate,
    int rate2)
{
    struct RsprotBuf buf;
    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        /* Absolute at 239, scene-local at 230 -- see torirs_server.h. */
        if( pl && pl->cam_lookat )
            pl->cam_lookat(&buf, world_x, world_z, height, rate, rate2);
        else
        {
            /* Local to the RECEIVING player's own scene window. */
            rsprot_p1(&buf, world_x - ToriRSServer_SceneOrigin(player->zone_x));
            rsprot_p1(&buf, world_z - ToriRSServer_SceneOrigin(player->zone_z));
            rsprot_p2_12(&buf, height);
            rsprot_p1(&buf, rate);
            rsprot_p1(&buf, rate2);
        }
    }
    flush(player, &buf, OP_CAM_LOOKAT, 0);
}

/*
 * The eased camera (241). A revision without the prot has no hook: the send
 * is refused out loud, once per process, rather than written as some other
 * packet's bytes.
 */
void
ToriRSServer_SendCamMovetoCycles(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int cycles,
    int ignore_terrain,
    int easing)
{
    static int reported;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);
    struct RsprotBuf buf;

    if( !pl || !pl->cam_moveto_cycles )
    {
        if( !reported++ )
            fprintf(stderr, "torirsserver: cam_moveto_cycles: this revision has no CAM_MOVETO_CYCLES; not sent\n");
        return;
    }
    open_packet(&buf, 16);
    pl->cam_moveto_cycles(&buf, world_x, world_z, height, cycles, ignore_terrain, easing);
    flush(player, &buf, OP_CAM_MOVETO_CYCLES, 0);
}

void
ToriRSServer_SendCamRotatetoCoordinate(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int cycles,
    int easing)
{
    static int reported;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);
    struct RsprotBuf buf;

    if( !pl || !pl->cam_rotateto_coordinate )
    {
        if( !reported++ )
            fprintf(stderr, "torirsserver: cam_rotateto_coordinate: this revision has no "
                            "CAM_ROTATETO_COORDINATE; not sent\n");
        return;
    }
    open_packet(&buf, 16);
    pl->cam_rotateto_coordinate(&buf, world_x, world_z, height, cycles, easing);
    flush(player, &buf, OP_CAM_ROTATETO_COORDINATE, 0);
}

void
ToriRSServer_SendCamShake(
    struct ToriRSServerPlayer* player,
    int axis,
    int jitter,
    int amplitude,
    int frequency)
{
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->cam_shake )
            pl->cam_shake(&buf, axis, jitter, amplitude, frequency);
        else
        {
            rsprot_p1(&buf, axis);
            rsprot_p1(&buf, jitter);
            rsprot_p1(&buf, amplitude);
            rsprot_p1(&buf, frequency);
        }
    }
    flush(player, &buf, OP_CAM_SHAKE, 0);
}

/*
 * CAM_UNLOCK -- the client's camera pitch limits widened (true) or put back
 * (false); deob client.java `field758 = g1 == 1`. One byte, scrambled by
 * revision (rsprot cam_unlock: 239 a plain boolean, 241 U1 alt3), so the wire's
 * payload hook writes it. Every recorded cutscene unlock sends it false
 * (RSProx 4336 [613], 4286).
 */
void
ToriRSServer_SendCamUnlock(
    struct ToriRSServerPlayer* player,
    int unlock)
{
    struct RsprotBuf buf;
    open_packet(&buf, 1);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->cam_unlock )
            pl->cam_unlock(&buf, unlock ? 1 : 0);
        else
            rsprot_p1(&buf, unlock ? 1 : 0);
    }
    flush(player, &buf, OP_CAM_UNLOCK, 0);
}

/*
 * SYNTH_SOUND — WEAPON_FX.md §6. Field order is not a choice: it matches the
 * client's own reader exactly (RSProt's synth_sound spec, the rs-family
 * layout) — id g2, loops g1, delay g2, 5 bytes total, at every LostCity
 * revision.
 */
void
ToriRSServer_SendSynthSound(
    struct ToriRSServerPlayer* player,
    int id,
    int loops,
    int delay)
{
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->synth_sound )
            pl->synth_sound(&buf, id, loops, delay);
        else
        {
            rsprot_p2_12(&buf, id);
            rsprot_p1(&buf, loops);
            rsprot_p2_12(&buf, delay);
        }
    }
    flush(player, &buf, OP_SYNTH_SOUND, 0);
}

void
ToriRSServer_SendMidiSongEnvelope(
    struct ToriRSServerPlayer* player,
    int id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed)
{
    struct RsprotBuf buf;

    player->music_envelope[0] = fade_out_delay;
    player->music_envelope[1] = fade_out_speed;
    player->music_envelope[2] = fade_in_delay;
    player->music_envelope[3] = fade_in_speed;
    open_packet(&buf, 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->midi_song )
            pl->midi_song(
                &buf, id, fade_out_delay, fade_out_speed, fade_in_delay, fade_in_speed);
    }
    flush(player, &buf, OP_MIDI_SONG, 0);
}

void
ToriRSServer_SendMidiSongWithSecondary(
    struct ToriRSServerPlayer* player,
    int id,
    int secondary_id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->midi_song_withsecondary )
    {
        ToriRSServer_SendMidiSongEnvelope(
            player, id, fade_out_delay, fade_out_speed, fade_in_delay, fade_in_speed);
        return;
    }
    player->music_envelope[0] = fade_out_delay;
    player->music_envelope[1] = fade_out_speed;
    player->music_envelope[2] = fade_in_delay;
    player->music_envelope[3] = fade_in_speed;
    open_packet(&buf, 16);
    pl->midi_song_withsecondary(
        &buf, id, secondary_id, fade_out_delay, fade_out_speed, fade_in_delay, fade_in_speed);
    flush(player, &buf, OP_MIDI_SONG_WITHSECONDARY, 0);
}

void
ToriRSServer_SendMidiSongStop(
    struct ToriRSServerPlayer* player,
    int fade_out_delay,
    int fade_out_speed)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    player->music_envelope[0] = fade_out_delay;
    player->music_envelope[1] = fade_out_speed;
    player->music_envelope[2] = 0;
    player->music_envelope[3] = 0;
    /*
     * Return rather than flush an empty body when the revision has no writer.
     *
     * `ToriRSServer_SendMidiSong` above flushes unconditionally, which for a
     * revision with no `midi_song` writer puts a zero-length MIDI_SONG on the
     * wire — harmless there only because every revision this tree runs has one.
     * MIDI_SONG_STOP is genuinely absent from osrs230's packet table, so this
     * one WILL take the missing-writer path, and a 0-byte body where the client
     * expects 4 desynchronises the stream rather than being ignored.
     * `ToriRSServer_Send` reports the unmapped name once by itself.
     */
    if( !pl || !pl->midi_song_stop )
        return;
    open_packet(&buf, 8);
    pl->midi_song_stop(&buf, fade_out_delay, fade_out_speed);
    flush(player, &buf, OP_MIDI_SONG_STOP, 0);
}

void
ToriRSServer_SendMidiSong(
    struct ToriRSServerPlayer* player,
    int id)
{
    /* script9630's reference wire fallback: fade the old track over 60
     * cycles, start the next after 60, then set its gain immediately. */
    ToriRSServer_SendMidiSongEnvelope(player, id, 0, 60, 60, 0);
}

/*
 * MIDI_JINGLE -- same missing-writer discipline as `ToriRSServer_SendMidiSongStop`
 * just above, and for the same reason: osrs230's packet table has no
 * MIDI_JINGLE either, so a caller targeting that revision WILL take this path,
 * and a short body would desynchronise the stream rather than being ignored.
 * `ToriRSServer_Send` reports the unmapped name once by itself.
 */
void
ToriRSServer_SendMidiJingle(
    struct ToriRSServerPlayer* player,
    int id,
    int length_ms)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->midi_jingle )
        return;
    open_packet(&buf, 8);
    pl->midi_jingle(&buf, id, length_ms);
    flush(player, &buf, OP_MIDI_JINGLE, 0);
}

/*
 * UPDATE_STOCKMARKET_SLOT -- one Grand Exchange offer slot, replaced whole;
 * `status` 0 empties it. A revision with no writer drops the send, as above.
 */
void
ToriRSServer_SendStockmarketSlot(
    struct ToriRSServerPlayer* player,
    int slot,
    int status,
    int obj,
    int64_t price,
    int count,
    int completed_count,
    int64_t completed_gold)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    if( !pl || !pl->update_stockmarket_slot )
        return;
    open_packet(&buf, 40);
    pl->update_stockmarket_slot(&buf, slot, status, obj, price, count, completed_count,
                                completed_gold);
    flush(player, &buf, OP_UPDATE_STOCKMARKET_SLOT, 0);
}

/* VARP_LONG -- a client long varp; the server keeps no long varps itself. */
void
ToriRSServer_SendVarpLong(struct ToriRSServerPlayer* player, int id, int64_t value)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_VARP, id);
    if( !pl || !pl->varp_long )
        return;
    open_packet(&buf, 16);
    pl->varp_long(&buf, id, value);
    flush(player, &buf, OP_VARP_LONG, 0);
}

/*
 * AMBIENTSOUND_START -- the region's background bed.
 *
 * `id` names a soundscape record (config group 15), not a sound effect. Nothing
 * sent this before, which is why the whole bed path -- the group-15 decoder, the
 * multi-loop bed, the timed random sets -- was unreachable from a running
 * client. Reachability is the point: a subsystem nothing can reach is one
 * nobody notices is broken.
 */
void
ToriRSServer_SendAmbientsoundStart(
    struct ToriRSServerPlayer* player,
    int id,
    int fade)
{
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->ambientsound_start )
            pl->ambientsound_start(&buf, id, fade);
    }
    flush(player, &buf, OP_AMBIENTSOUND_START, 0);
}

void
ToriRSServer_SendAmbientsoundStop(
    struct ToriRSServerPlayer* player,
    int fade)
{
    struct RsprotBuf buf;
    open_packet(&buf, 4);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->ambientsound_stop )
            pl->ambientsound_stop(&buf, fade);
    }
    flush(player, &buf, OP_AMBIENTSOUND_STOP, 0);
}

void
ToriRSServer_SendRunWeight(
    struct ToriRSServerPlayer* player,
    int kilograms)
{
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->update_runweight )
            pl->update_runweight(&buf, kilograms);
        else
            rsprot_p2_12(&buf, kilograms);
    }
    flush(player, &buf, OP_UPDATE_RUNWEIGHT, 0);
}

/* The bot runner's reader of game messages (ToriRSServer_MessageSink): a bot
 * has no chat box, and "Oh dear, you are dead!" is how content says it. */
static ToriRSServerMessageFn g_message_fn;
static void* g_message_ctx;

void
ToriRSServer_MessageSink(
    ToriRSServerMessageFn fn,
    void* ctx)
{
    g_message_fn = fn;
    g_message_ctx = ctx;
}

void
ToriRSServer_SendMessage(
    struct ToriRSServerPlayer* player,
    const char* text)
{
    ToriRSServer_SendMessageTyped(player, 0, text);
}

/*
 * MESSAGE_GAME with its chat type: 0 a game message, 105 the filterable
 * "spam" kind (the chatbox's Game: Filtered hides it) -- which is how Jagex
 * sends a potion's "You drink some of...", or Vasilias' "Your attack is
 * absorbed by the nylocas and bounced right off!" (RSProx, type=spam).
 */
void
ToriRSServer_SendMessageTyped(
    struct ToriRSServerPlayer* player,
    int type,
    const char* text)
{
    ToriRSServer_SendMessageFrom(player, type, NULL, text);
}

void
ToriRSServer_SendMessageFrom(
    struct ToriRSServerPlayer* player,
    int type,
    const char* name,
    const char* text)
{
    struct RsprotBuf buf;
    if( g_message_fn )
        g_message_fn(player, text ? text : "", g_message_ctx);
    /* TORIRSSERVER_ECHO_MES=1: mirror every game message to stderr. The chat box is
     * the only place a `mes` lands, which makes a content self-test that
     * reports through it unreadable from a headless run. */
    if( getenv("TORIRSSERVER_ECHO_MES") )
        fprintf(stderr, "mes: %s\n", text ? text : "");
    open_packet(&buf, 512);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->message_game )
            pl->message_game(&buf, type, name, text);
        else
        {
            rsprot_p1(&buf, type);
            rsprot_pjstr(&buf, text);
        }
    }
    flush(player, &buf, OP_MESSAGE_GAME, 1);
}

/* ------------------------------------------------------------------ */
/* Social                                                              */
/* ------------------------------------------------------------------ */

/*
 * The five server->client social packets.
 *
 * Each is a transcription of the matching LostCity encoder under
 * engine/src/network/game/server/codec/ — UpdateFriendListEncoder,
 * UpdateIgnoreListEncoder, FriendlistLoadedEncoder, MessagePrivateEncoder,
 * ChatFilterSettingsEncoder — and each was checked against the *client's own*
 * reader (then gameproto_parse.c, now RSProt's rs-family layouts), which is the
 * half that has to agree.
 * Three of the five readers assert full frame consumption, so a field out of
 * place here is an abort in the client rather than a subtle drawing bug.
 *
 * None of them decides anything. Which friend, at which world, and whether the
 * viewer may see it at all is torirs_server_friends.c's answer (`isVisibleTo`); these
 * only write it down.
 */

static void
send_friend_entry(
    struct ToriRSServerPlayer* player,
    int64_t name37,
    int match_previous,
    int world,
    int rank)
{
    /* One entry per packet, both for the login dump and for the deltas after
     * it. `world` is 0 for "offline, or not visible to you" — the conflation is
     * the reference's (FriendServer.sendPlayerWorldUpdate) and is the whole of
     * how "Private chat: off" hides a player from their own friends. The name
     * is the friend's display spelling, not base 37's (torirs_server_friends.h,
     * ToriRSServer_FriendsDisplayName). */
    struct RsprotBuf buf;
    open_packet(&buf, 128);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->friend_entry )
        {
            char name[TORIRSSERVER_SOCIAL_DISPLAY_MAX];
            char previous[TORIRSSERVER_SOCIAL_DISPLAY_MAX];

            ToriRSServer_FriendsDisplayName(name37, name, sizeof(name));
            ToriRSServer_FriendsPreviousName(name37, previous, sizeof(previous));
            pl->friend_entry(&buf, name, previous, match_previous, world, rank);
        }
        else
        {
            rsprot_p8_12345678(&buf, name37);
            rsprot_p1(&buf, world);
        }
    }
    flush(player, &buf, OP_UPDATE_FRIENDLIST, 2);
}

/*
 * Friends chat. The layouts are the wire's (torirs_server_wire.c, one shared
 * writer each); the service that decides who hears what is
 * torirs_server_friendchat.c. A wire without the hook has no friends chat at
 * all (the classic rev-230 table maps none of these opcodes), and the packet
 * is not sent.
 */
void
ToriRSServer_SendFriendchatChannelFull(
    struct ToriRSServerPlayer* player,
    const char* owner,
    int64_t channel37,
    int kick_rank,
    const struct ToriRSServerFriendchatMemberOut* members,
    int count)
{
    enum
    {
        /* A channel this server holds is capped far below this by content
         * (`^friendchat_member_max`); the array here only has to hold it. */
        FULL_MEMBERS_MAX = 512,
    };
    const char* names[FULL_MEMBERS_MAX];
    int worlds[FULL_MEMBERS_MAX];
    int ranks[FULL_MEMBERS_MAX];
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    assert(player);
    assert(owner);
    assert(count >= 0);
    assert(count <= FULL_MEMBERS_MAX);
    assert(count == 0 || members);
    if( !pl || !pl->friendchat_full )
        return;
    for( int i = 0; i < count; i++ )
    {
        names[i] = members[i].name;
        worlds[i] = members[i].world;
        ranks[i] = members[i].rank;
    }
    open_packet(&buf, 64 + (size_t)count * 32);
    pl->friendchat_full(&buf, owner, channel37, kick_rank, names, worlds, ranks, count);
    flush(player, &buf, PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL, 2);
}

void
ToriRSServer_SendFriendchatChannelLeft(struct ToriRSServerPlayer* player)
{
    /* The empty body: RSProt's `joined` loop runs zero times. */
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    assert(player);
    if( !pl || !pl->friendchat_full )
        return;
    open_packet(&buf, 1);
    flush(player, &buf, PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL, 2);
}

void
ToriRSServer_SendFriendchatChannelUser(
    struct ToriRSServerPlayer* player,
    const char* name,
    int world,
    int rank)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    assert(player);
    assert(name);
    if( !pl || !pl->friendchat_user )
        return;
    open_packet(&buf, 48);
    pl->friendchat_user(&buf, name, world, rank);
    flush(player, &buf, PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER, 1);
}

void
ToriRSServer_SendMessageFriendchannel(
    struct ToriRSServerPlayer* player,
    const char* sender,
    int64_t channel37,
    int world,
    int32_t counter,
    int crown,
    const char* text)
{
    struct RsprotBuf buf;
    uint8_t packed[CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
    int packed_len;
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    assert(player);
    assert(sender);
    assert(text);
    /* What the server read, cut at the chatbox's length (handle_message_public). */
    assert(strlen(text) <= CHAT_HUFFMAN_TEXT_MAX);
    if( !pl || !pl->message_friendchannel )
        return;
    packed_len = chat_huffman_pack(packed, (int)sizeof(packed), text);
    open_packet(&buf, 48 + (size_t)packed_len);
    pl->message_friendchannel(&buf, sender, channel37, world, counter, crown, packed, packed_len);
    flush(player, &buf, PKT_NAME_MESSAGE_FRIENDCHANNEL, 1);
}

void
ToriRSServer_SendUpdateFriendlist(
    struct ToriRSServerPlayer* player,
    int64_t name37,
    int world,
    int rank)
{
    send_friend_entry(player, name37, 0, world, rank);
}

void
ToriRSServer_SendUpdateFriendlistRenamed(
    struct ToriRSServerPlayer* player,
    int64_t name37,
    int world,
    int rank)
{
    /* The leading byte set: the client finds the row by the previous name as
     * well and renames it in place (Statics.method10091 var4), where a plain
     * entry under a new name would add a second row. */
    send_friend_entry(player, name37, 1, world, rank);
}

void
ToriRSServer_SendUpdateFriendlistEmpty(struct ToriRSServerPlayer* player)
{
    /* Rev 239's zero-length FRIENDLIST_LOADED packet only moves the client to
     * state 1 (loading). UPDATE_FRIENDLIST's decoder is what sets state 2, even
     * for an empty list. Without this explicit empty var-short packet a fresh
     * account's Friends and Ignore panels say "Loading ... Please wait"
     * forever although login otherwise completed successfully. */
    struct RsprotBuf buf;
    open_packet(&buf, 1);
    flush(player, &buf, OP_UPDATE_FRIENDLIST, 2);
}

void
ToriRSServer_SendUpdateIgnorelist(
    struct ToriRSServerPlayer* player,
    const int64_t* names37,
    int count)
{
    /* The rs wires' client replaces its store with these keys; a wire with an
     * entry writer (pl->ignore_entry) states each name as an add, which its
     * client applies to the list held (rs_server_state.c state_ignore_entry),
     * so a login dump and a one-entry answer to IGNORELIST_ADD are both this. */
    struct RsprotBuf buf;
    open_packet(&buf, (size_t)(count > 0 ? count : 0) * (3 * TORIRSSERVER_SOCIAL_DISPLAY_MAX) + 16);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        for( int i = 0; i < count; i++ )
        {
            if( pl && pl->ignore_entry )
            {
                char name[TORIRSSERVER_SOCIAL_DISPLAY_MAX];
                char previous[TORIRSSERVER_SOCIAL_DISPLAY_MAX];

                ToriRSServer_FriendsDisplayName(names37[i], name, sizeof(name));
                ToriRSServer_FriendsPreviousName(names37[i], previous, sizeof(previous));
                pl->ignore_entry(&buf, name, previous);
                continue;
            }
            rsprot_p8_12345678(&buf, names37[i]);
        }
    }
    flush(player, &buf, OP_UPDATE_IGNORELIST, 2);
}

int
ToriRSServer_WireIgnoreListByEntry(struct ToriRSServerPlayer* player)
{
    const struct ToriRSServerWirePayload* pl = wire_payload(player);

    assert(player);
    return pl && pl->ignore_entry;
}

void
ToriRSServer_SendFriendlistLoaded(
    struct ToriRSServerPlayer* player,
    int status)
{
    /* 0 loading, 1 connecting to friendserver, 2 online, anything else "please
     * wait" (FriendlistLoadedEncoder's own comment). The client files it in
     * `social.server_status`. */
    struct RsprotBuf buf;
    open_packet(&buf, 4);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->friendlist_loaded )
            pl->friendlist_loaded(&buf, status);
        else
        {
            rsprot_p1(&buf, status);
        }
    }
    flush(player, &buf, OP_FRIENDLIST_LOADED, 0);
}

void
ToriRSServer_SendMessagePrivate(
    struct ToriRSServerPlayer* player,
    int64_t from37,
    const char* from_name,
    int32_t message_id,
    int staff_mod,
    const char* text)
{
    /*
     * The sender, the message's identity and the crown, then the Huffman
     * text over the rest (net/chat_huffman.h) -- every wire this server
     * writes is OldSchool's chat. The text runs to the var-u16 frame's end,
     * so the length is the frame's, not a field.
     *
     * `message_id` must be non-zero: the client dedupes private messages
     * against a zero-filled ring, so a 0 id is a message it silently drops.
     * ToriRSServer_FriendsNextPmId guarantees that; this encoder does not
     * re-check, because a caller that made one up should fail visibly.
     */
    struct RsprotBuf buf;
    uint8_t packed[CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
    int packed_len;

    assert(from_name);
    assert(text);
    /* What the server read, cut at the chatbox's length (handle_message_private). */
    assert(strlen(text) <= CHAT_HUFFMAN_TEXT_MAX);
    packed_len = chat_huffman_pack(packed, (int)sizeof(packed), text);

    open_packet(&buf, 16 + (int)strlen(from_name) + 1 + packed_len);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->message_private )
        {
            pl->message_private(
                &buf,
                from_name,
                ToriRSServer_FriendsWorld(from37),
                message_id,
                staff_mod > 3 ? 3 : staff_mod,
                packed,
                packed_len);
        }
        else
        {
            rsprot_p8_12345678(&buf, from37);
            rsprot_p4_1234(&buf, (int32_t)message_id);
            rsprot_p1(&buf, staff_mod > 3 ? 3 : staff_mod); /* MessagePrivateEncoder's clamp */
            rsprot_pdata(&buf, packed, (size_t)packed_len);
        }
    }
    flush(player, &buf, OP_MESSAGE_PRIVATE, 2);
}

void
ToriRSServer_SendChatFilterSettings(
    struct ToriRSServerPlayer* player,
    int public_mode,
    int private_mode,
    int trade_mode)
{
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->chat_filter )
            pl->chat_filter(&buf, public_mode, private_mode, trade_mode);
        else
        {
            rsprot_p1(&buf, public_mode);
            rsprot_p1(&buf, private_mode);
            rsprot_p1(&buf, trade_mode);
        }
    }
    flush(player, &buf, OP_CHAT_FILTER_SETTINGS, 0);
}

void
ToriRSServer_SendUnsetMapFlag(struct ToriRSServerPlayer* player)
{
    /* SET_MAP_FLAG with the 255,255 "no flag" sentinel. */
    struct RsprotBuf buf;
    open_packet(&buf, 8);
    {
        /* V2 (236+) carries an absolute coord; its clear is the packed -1
         * (the payload's unset_map_flag), never coord 0. */
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->set_map_flag )
        {
            assert(pl->unset_map_flag);
            pl->unset_map_flag(&buf);
        }
        else
        {
            rsprot_p1(&buf, 255);
            rsprot_p1(&buf, 255);
        }
    }
    flush(player, &buf, OP_SET_MAP_FLAG, 0);
}

/*
 * HINT_ARROW -- point the player at something.
 *
 * Six fixed bytes at revision 239 (`3rd/rsprot/gen/osrs239_prot.h`): a type byte,
 * then `id` and `z` as u16 and a height byte. What the last three MEAN depends
 * on the type, which is why this takes them raw and the four script opcodes
 * above it name the shapes:
 *
 *   1  npc     id = npc slot; z and height are padding
 *   2  coord   id = absolute tile x, z = absolute tile z, height above it
 *   3..6       the same coord, anchored to the midpoint of the tile's west,
 *              east, south or north edge instead of its centre; `hint_coord`'s
 *              offset argument picks the form
 *   10 player  id = player pid; z and height are padding
 *   255 clear
 *
 * Absolute coords for the coord form, deliberately. The arrow's whole purpose
 * is to point at somewhere the player is not, and a scene-local coord cannot
 * name a tile outside the loaded window -- see the matching note in
 * `app_overlay_build_hint_arrow`, which converts with the same origin
 * `SET_MAP_FLAG`'s absolute form uses.
 */
void
ToriRSServer_SendHintArrow(
    struct ToriRSServerPlayer* player,
    int type,
    int id,
    int z,
    int height)
{
    struct RsprotBuf buf;

    assert(player);
    open_packet(&buf, 8);
    rsprot_p1(&buf, type & 0xff);
    rsprot_p2_12(&buf, id & 0xffff);
    rsprot_p2_12(&buf, z & 0xffff);
    rsprot_p1(&buf, height & 0xff);
    flush(player, &buf, OP_HINT_ARROW, 0);
}

void
ToriRSServer_SetHintArrow(
    struct ToriRSServerPlayer* player,
    int type,
    int id,
    int z,
    int height)
{
    struct ToriRSServerPlayerHintArrow* hint;

    assert(player);
    hint = &player->hint_arrow;
    switch( type )
    {
    case TORIRSSERVER_HINT_ARROW_NPC:
        hint->type = type;
        hint->world_slot = id;
        break;
    case TORIRSSERVER_HINT_ARROW_PLAYER:
        hint->type = type;
        hint->pid = id;
        break;
    case TORIRSSERVER_HINT_ARROW_COORD:
    case TORIRSSERVER_HINT_ARROW_COORD_WEST:
    case TORIRSSERVER_HINT_ARROW_COORD_EAST:
    case TORIRSSERVER_HINT_ARROW_COORD_SOUTH:
    case TORIRSSERVER_HINT_ARROW_COORD_NORTH:
        hint->type = type;
        hint->x = id;
        hint->z = z;
        hint->height = height;
        break;
    default:
        /* TORIRSSERVER_HINT_ARROW_CLEAR, and anything else a caller could mean by
         * "stop". Held as 0 rather than 255 so that "no arrow" is one value
         * here and the wire's spelling of it stays the encoder's business. */
        hint->type = 0;
        break;
    }
    /* Not sent here. `hint_arrow_flush` does it after NPC_INFO; sending now
     * would beat the npc's name on to the wire. */
}

void
ToriRSServer_HintArrowReset(struct ToriRSServerPlayer* player)
{
    assert(player);
    memset(&player->hint_arrow, 0, sizeof(player->hint_arrow));
}

void
ToriRSServer_HintArrowStop(struct ToriRSServerPlayer* player)
{
    assert(player);
    player->hint_arrow.type = 0;
    player->hint_arrow.stop_pending++;
}

/*
 * Re-state the arrow for whatever this client now calls its subject.
 *
 * Called at the tail of every NPC_INFO, which is the earliest point in the tick
 * at which the npc names are current. Three transitions matter and all three
 * are the same line of code:
 *
 *   untracked -> tracked   the arrow appears the tick the npc enters view,
 *                          which is what makes a hint set from across the map
 *                          work at all;
 *   tracked -> untracked   the arrow is cleared rather than left pointing at a
 *                          name the client may hand to a different npc;
 *   re-added under a new name  the arrow follows.
 *
 * Silent while nothing changes: the common case is a subject whose name is the
 * same as last tick, and a HINT_ARROW every tick for the length of a tutorial
 * step is six bytes of noise in every capture.
 */
static void
hint_arrow_flush(struct ToriRSServerPlayer* player)
{
    struct ToriRSServerPlayerHintArrow* hint = &player->hint_arrow;
    int type = hint->type;
    int id = 0;
    int z = 0;
    int height = 0;

    switch( type )
    {
    case TORIRSSERVER_HINT_ARROW_NPC:
    {
        /* Client, not Acquire: an arrow must not mint a name for an npc the
         * client has never been told about. That name would be unresolvable
         * and held against a real npc entering view later. */
        int const client_slot = ToriRSServer_SlotMapClient(player, hint->world_slot);

        if( client_slot < 0 )
            type = TORIRSSERVER_HINT_ARROW_CLEAR;
        else
            id = client_slot;
        break;
    }
    case TORIRSSERVER_HINT_ARROW_PLAYER:
        /*
         * The player, in the CLIENT's numbering -- the same adjustment
         * MAP_PROJANIM's target and LOC_MERGE's index carry. `pid` is the pool
         * slot; this revision's player table is 1..2047 with 0 unused
         * (ToriRSServer_WirePlayerIndex), so a raw pool pid names the player
         * BELOW the one meant, and pool pid 0 -- the first player to log in --
         * names the slot that is never occupied at all.
         *
         * Revision-gated because the classic stream keys on the pool pid
         * directly (its low-resolution add writes an 11-bit pid). Only 239
         * defines HINT_ARROW today, so the else branch is unreachable now and
         * is here to keep the two halves from disagreeing the day it is not.
         */
        id = (wire_is_v5(player) || wire_is_os1(player)) ? ToriRSServer_WirePlayerIndex(hint->pid) : hint->pid;
        break;
    case TORIRSSERVER_HINT_ARROW_COORD:
    case TORIRSSERVER_HINT_ARROW_COORD_WEST:
    case TORIRSSERVER_HINT_ARROW_COORD_EAST:
    case TORIRSSERVER_HINT_ARROW_COORD_SOUTH:
    case TORIRSSERVER_HINT_ARROW_COORD_NORTH:
        id = hint->x;
        z = hint->z;
        height = hint->height;
        break;
    default:
        type = TORIRSSERVER_HINT_ARROW_CLEAR;
        break;
    }

    /* A script asked for the clear: it goes out, once per `hint_stop`, and the
     * arrow after it is a fresh one even when it names the same subject. */
    if( hint->stop_pending > 0 )
    {
        for( ; hint->stop_pending > 0; hint->stop_pending-- )
            ToriRSServer_SendHintArrow(player, TORIRSSERVER_HINT_ARROW_CLEAR, 0, 0, 0);
        hint->sent_type = TORIRSSERVER_HINT_ARROW_CLEAR;
        hint->sent_id = 0;
        hint->sent_z = 0;
        hint->sent_height = 0;
    }
    /* A client that has never been sent an arrow has nothing to clear, and
     * saying so on every login would be the one HINT_ARROW in most captures. */
    if( type == TORIRSSERVER_HINT_ARROW_CLEAR && hint->sent_type == 0 )
        return;
    if( type == hint->sent_type && id == hint->sent_id && z == hint->sent_z &&
        height == hint->sent_height )
        return;
    hint->sent_type = type;
    hint->sent_id = id;
    hint->sent_z = z;
    hint->sent_height = height;
    ToriRSServer_SendHintArrow(player, type, id, z, height);
}

/* Defined further down, next to the rest of the npc stream. */
static void
npc_info_encode(struct ToriRSServerPlayer* player);

void
ToriRSServer_SendNpcInfo(struct ToriRSServerPlayer* player)
{
    npc_info_encode(player);
    /*
     * After the npc stream, never before it. The arrow's npc form carries this
     * client's private name for the creature, and the packet that mints that
     * name is the one immediately above.
     */
    hint_arrow_flush(player);
}

void
ToriRSServer_SendSetMapFlag(struct ToriRSServerPlayer* player, int local_x, int local_z)
{
    struct RsprotBuf buf;
    assert(player);
    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        if( pl && pl->set_map_flag )
            pl->set_map_flag(&buf, player->level,
                             ToriRSServer_SceneOrigin(player->zone_x) + local_x,
                             ToriRSServer_SceneOrigin(player->zone_z) + local_z);
        else
        {
            rsprot_p1(&buf, local_x & 0xff);
            rsprot_p1(&buf, local_z & 0xff);
        }
    }
    flush(player, &buf, OP_SET_MAP_FLAG, 0);
}


void
ToriRSServer_PacketGroupBegin(struct ToriRSServerPlayer* player)
{
    struct PacketGroup* group = packet_group_of(player);

    assert(!group->open);
    group->open = 1;
    group->len = 0;
    group->wire_bytes = 0;
}

void
ToriRSServer_PacketGroupEnd(struct ToriRSServerPlayer* player)
{
    struct PacketGroup* group = packet_group_of(player);
    struct ToriRSServer* srv = player->world;
    const struct ToriRSServerWire* wire = (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    int at = 0;

    assert(group->open);
    group->open = 0;
    if( group->len == 0 )
        return;
    /* Asked of the table directly, not through ToriRSServer_WireOpcode: a
     * revision without the group header sends the same packets ungrouped,
     * which is not a drop to report. */
    if( group->wire_bytes <= 0xffff && wire->opcode &&
        wire->opcode(PKT_NAME_PACKET_GROUP_START) >= 0 )
    {
        struct RsprotBuf buf;

        open_packet(&buf, 2);
        rsprot_p2_12(&buf, group->wire_bytes);
        flush(player, &buf, PKT_NAME_PACKET_GROUP_START, 0);
    }
    while( at < group->len )
    {
        int pkt_name;
        int var;
        int len;

        memcpy(&pkt_name, group->bytes + at, 4);
        memcpy(&var, group->bytes + at + 4, 4);
        memcpy(&len, group->bytes + at + 8, 4);
        ToriRSServer_Send(player, pkt_name, group->bytes + at + 12, len, var);
        at += 12 + len;
    }
    group->len = 0;
    group->wire_bytes = 0;
}

void
ToriRSServer_SendTickEnd(struct ToriRSServerPlayer* player)
{
    ToriRSServer_Send(player, OP_SERVER_TICK_END, NULL, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Containers                                                          */
/* ------------------------------------------------------------------ */

/* The slot body both inventory encoders share: p1Alt2 count, escaping to a
 * p4Alt1 real count at 255, then p2 objId + 1 (0 = empty). */
static void
put_inv_slot(
    struct RsprotBuf* buf,
    const struct ToriRSServerItem* item)
{
    /* null-sentinel: NULL is an empty slot */
    if( !item || item->obj_id < 0 )
    {
        rsprot_p1_neg(buf, 0);
        rsprot_p2_12(buf, 0);
        return;
    }
    rsprot_p1_neg(buf, item->count > 0xff ? 0xff : item->count);
    if( item->count >= 255 )
        rsprot_p4_4321(buf, item->count);
    rsprot_p2_12(buf, item->obj_id + 1);
}

/** The id an inventory goes by in a packet. The client keeps another player's copy of
 *  inventory `container` at 32768 above it: its field has 15 bits for the id. */
static int
wire_inv_id(
    int container,
    enum ToriRSServerInvCopy copy)
{
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_INV, container);
    return copy == TORIRSSERVER_INV_OTHER ? container + 32768 : container;
}

/* The most slots one UPDATE_INV_FULL carries: RSProt's codec bound
 * (MSG_UPDATE_INV_FULL_MAX_SLOTS); the bank's 1220 are well inside it. */
#define SRV_INV_FULL_SLOTS_MAX 4096

void
ToriRSServer_SendInvFull(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy,
    const struct ToriRSServerItem* slots,
    int slot_count)
{
    container = wire_inv_id(container, copy);
    for( int i = 0; slots && i < slot_count; i++ )
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_OBJ, slots[i].obj_id);
    struct RsprotBuf buf;
    /* A slot is at most 7 bytes (count byte + 4-byte escape + 2-byte obj), and
     * the bank is 1220 of them — well past the 8 KB this used to reserve when
     * the only containers were the 28-slot backpack and the 14-slot worn set.
     * Sizing from the count keeps a full bank inside one packet. */
    open_packet(&buf, (size_t)(16 + ((slot_count > 0 ? slot_count : 0) * 7)));
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->inv_full )
        {
            /* `obj_id >= 0` is occupancy, as below. */
            static int obj_ids[SRV_INV_FULL_SLOTS_MAX];
            static int counts[SRV_INV_FULL_SLOTS_MAX];

            assert(slot_count <= SRV_INV_FULL_SLOTS_MAX);
            for( int i = 0; i < slot_count; i++ )
            {
                const struct ToriRSServerItem* it = slots ? &slots[i] : NULL;

                obj_ids[i] = (it && it->obj_id >= 0) ? it->obj_id : -1;
                counts[i] = it ? it->count : 0;
            }
            pl->inv_full(&buf, component, container, obj_ids, counts, slot_count);
        }
        else if( pl && pl->inv_header && pl->inv_slot )
        {
            pl->inv_header(&buf, PKT_NAME_UPDATE_INV_FULL, component, container,
                           slot_count);
            for( int i = 0; i < slot_count; i++ )
            {
                const struct ToriRSServerItem* it = slots ? &slots[i] : NULL;
                /* `obj_id >= 0` is the occupancy test, not `count > 0`. A bank
                 * placeholder is a real obj with a count of zero, and filtering
                 * on the count sent it as an empty slot — so a bank with
                 * placeholders in it decoded as gaps and `bankmain_drawitem`
                 * never reached its `oc_unplaceholder` branch. The rev-239
                 * writer has always encoded the pair independently. */
                pl->inv_slot(&buf, PKT_NAME_UPDATE_INV_FULL, i,
                             (it && it->obj_id >= 0) ? it->obj_id : -1,
                             it ? it->count : 0);
            }
        }
        else
        {
            rsprot_p4_1234(&buf, component);
            rsprot_p2_12(&buf, container);
            rsprot_p2_12(&buf, slot_count);
            for( int i = 0; i < slot_count; i++ )
                put_inv_slot(&buf, slots ? &slots[i] : NULL);
        }
    }
    flush(player, &buf, OP_UPDATE_INV_FULL, 2);
}

void
ToriRSServer_SendInvStopTransmit(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy)
{
    container = wire_inv_id(container, copy);
    struct RsprotBuf buf;

    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->inv_stop_transmit )
            pl->inv_stop_transmit(&buf, component, container);
        else
        {
            /* Rev 230 UpdateInvStopTransmitEncoder names the component. */
            rsprot_p4_1234(&buf, component);
        }
    }
    flush(player, &buf, OP_UPDATE_INV_STOP_TRANSMIT, 0);
}

void
ToriRSServer_SendInvPartial(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy,
    const struct ToriRSServerItem* slots,
    int slot_count,
    uint32_t dirty)
{
    container = wire_inv_id(container, copy);
    for( int i = 0; slots && i < slot_count; i++ )
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_OBJ, slots[i].obj_id);
    struct RsprotBuf buf;
    if( dirty == 0 )
        return;
    open_packet(&buf, 8192);
    if( wire_payload(player) && wire_payload(player)->inv_partial )
    {
        static int slot_ids[32];
        static int obj_ids[32];
        static int counts[32];
        int changed = 0;

        /* `dirty` is one bit per slot, so at most 32 change. */
        for( int i = 0; i < slot_count && i < 32; i++ )
        {
            if( !(dirty & (1u << i)) )
                continue;
            slot_ids[changed] = i;
            obj_ids[changed] = slots[i].obj_id >= 0 ? slots[i].obj_id : -1;
            counts[changed] = slots[i].count;
            changed++;
        }
        wire_payload(player)->inv_partial(&buf, component, container, slot_ids, obj_ids, counts,
                                          changed);
    }
    else
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        int const v5 = pl && pl->inv_header && pl->inv_slot;

        if( v5 )
            pl->inv_header(&buf, PKT_NAME_UPDATE_INV_PARTIAL, component, container, 0);
        else
        {
            rsprot_p4_1234(&buf, component);
            rsprot_p2_12(&buf, container);
        }
        for( int i = 0; i < slot_count; i++ )
        {
            if( !(dirty & (1u << i)) )
                continue;
            if( v5 )
            {
                /* Occupancy is `obj_id >= 0` here too — see the FULL encoder. */
                pl->inv_slot(&buf, PKT_NAME_UPDATE_INV_PARTIAL, i,
                             slots[i].obj_id >= 0 ? slots[i].obj_id : -1,
                             slots[i].count);
                continue;
            }
            rsprot_psmart1or2(&buf, i);
            put_inv_slot(&buf, &slots[i]);
        }
    }
    flush(player, &buf, OP_UPDATE_INV_PARTIAL, 2);
}

/* ------------------------------------------------------------------ */
/* PLAYER_INFO                                                         */
/* ------------------------------------------------------------------ */

/* What a player looks like is decided once, here, in the canonical slot
 * vocabulary (pkt_player_appearance.h); each writer below only spells that out
 * in its revision's tags, through Appearance_WirePack. *Which* kit fills a bare
 * slot is the player's character and is content's, in
 * `player/osrs243/appearance.enum`. */
/* torirs_server.h states these for the player struct without being able to
 * include the wire header. One place says so out loud rather than two drifting. */
_Static_assert(TORIRSSERVER_APPEARANCE_SLOTS == APPEARANCE_SLOT_COUNT,
               "the player's appearance array must be the wire's");
_Static_assert(TORIRSSERVER_APPEARANCE_COLOURS == APPEARANCE_COLOUR_COUNT,
               "the player's design colours must be the wire's");

static int
default_kit(int wearpos)
{
    const struct ToriRSServerEnumDef* kits = ToriRSServer_ContentEnum("default_appearance");

    for( int i = 0; kits && i < kits->count; i++ )
        if( kits->values[i].key == wearpos )
            return kits->values[i].value;
    /* `default=-1` — no body part is drawn at this position. A tree with no
     * such enum lands here for all twelve, which is a naked player rather than
     * a crash, and the missing config is the thing to fix. */
    return -1;
}

/*
 * The kit at a wear position: the character's own if they have designed one,
 * otherwise the content default.
 *
 * -1 is the sentinel and not 0, because idk 0 is `hair0` — a real, bald head.
 * A character created before the design panel existed carries -1 everywhere and
 * keeps following `player/osrs243/appearance.enum`, which is what lets an
 * operator restyle the default player without rewriting saves.
 */
static int
player_kit(const struct ToriRSServerPlayer* player, int wearpos)
{
    if( player && wearpos >= 0 && wearpos < TORIRSSERVER_APPEARANCE_SLOTS &&
        player->appearance_kit[wearpos] >= 0 )
        return player->appearance_kit[wearpos];
    return default_kit(wearpos);
}


/*
 * The player's canonical appearance: one slot per wear position, in the
 * vocabulary every renderer and every wire encoding is expressed in.
 *
 * Both writers below build from this, so the rules live once:
 *
 *   - a worn item blanks the positions it claims through wearpos_2 / wearpos_3
 *     — that is what makes a full helm hide hair and jaw, and a platebody hide
 *     arms. Those claimed positions are body positions, never worn ones, so
 *     blanking before placing the worn obj (the order RSProt's pEquipment uses)
 *     and after it come to the same thing;
 *   - an unclaimed position falls back to the body kit. That fallback is not
 *     redundancy: an empty slot means "nothing here", not "see the kit", so a
 *     character wearing nothing would otherwise render with no body at all —
 *     the scene draws, the player is present and positioned, and there is
 *     nothing to look at.
 */
static void
appearance_slots(
    const struct ToriRSServerPlayer* player,
    int slots[APPEARANCE_SLOT_COUNT])
{
    int covered[APPEARANCE_SLOT_COUNT] = { 0 };

    for( int i = 0; i < TORIRSSERVER_WORN_SLOTS; i++ )
    {
        const struct ToriRSServerObjInfo* info;

        if( player->worn[i].obj_id < 0 )
            continue;
        info = ToriRSServer_ObjInfo(player->worn[i].obj_id);
        if( !info )
            continue;
        if( info->wearpos_2 >= 0 && info->wearpos_2 < APPEARANCE_SLOT_COUNT )
            covered[info->wearpos_2] = 1;
        if( info->wearpos_3 >= 0 && info->wearpos_3 < APPEARANCE_SLOT_COUNT )
            covered[info->wearpos_3] = 1;
    }

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int kit;

        if( covered[i] )
            slots[i] = 0;
        else if( i < TORIRSSERVER_WORN_SLOTS && player->worn[i].obj_id >= 0 )
            slots[i] = Appearance_PackObj(player->worn[i].obj_id);
        else if( (kit = player_kit(player, i)) >= 0 )
            slots[i] = Appearance_PackKit(kit);
        else
            slots[i] = 0;
    }
}

/** The body underneath, whatever is worn over it (239's second array). */
static void
appearance_identkit_slots(
    const struct ToriRSServerPlayer* player,
    int slots[APPEARANCE_SLOT_COUNT])
{
    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
    {
        int kit = player_kit(player, i);
        slots[i] = kit >= 0 ? Appearance_PackKit(kit) : 0;
    }
}

/** One slot entry: an empty slot is a single zero byte, anything else is the
 *  encoding's tagged word in two. */
static void
put_slot_tagged(
    struct RsprotBuf* buf,
    enum AppearanceEncoding encoding,
    int packed)
{
    int wire = Appearance_WirePack(encoding, packed);

    if( wire == 0 )
        rsprot_p1(buf, 0);
    else
        rsprot_p2_12(buf, wire);
}

/** A worn obj as APPEARANCE_WIRE_OBJ_WIDE then `p4 obj`; anything else as
 *  tagged. */
static void
put_slot_wide_obj(
    struct RsprotBuf* buf,
    enum AppearanceEncoding encoding,
    int packed)
{
    if( Appearance_SlotKind(packed) != APPEARANCE_SLOT_OBJ )
    {
        put_slot_tagged(buf, encoding, packed);
        return;
    }
    rsprot_p2_12(buf, APPEARANCE_WIRE_OBJ_WIDE);
    rsprot_p4_1234(buf, (uint32_t)Appearance_SlotObj(packed));
}

static void
put_npc_u16(
    struct RsprotBuf* buf,
    int npc)
{
    rsprot_p2_12(buf, (uint16_t)npc);
}

static void
put_npc_u32(
    struct RsprotBuf* buf,
    int npc)
{
    rsprot_p4_1234(buf, (uint32_t)npc);
}

/* An animation, -1 none: u16 (65535 none) or, in a set with seq, four bytes. */
static void
put_anim_u16(
    struct RsprotBuf* buf,
    int seq)
{
    rsprot_p2_12(buf, seq < 0 ? 65535 : seq);
}

static void
put_anim_u32(
    struct RsprotBuf* buf,
    int seq)
{
    rsprot_p4_1234(buf, seq < 0 ? 0xFFFFFFFFu : (uint32_t)seq);
}

/*
 * The 239+ block's forms, one per encoding a wire names
 * (`ToriRSServerWire.appearance`): how each field that differs between them is
 * written, as RSProt's stream constants do for a revision. The client reads
 * with the same forms (pkt_player_appearance.c, `v5_form`).
 */
struct AppearanceForm
{
    void (*slot)(struct RsprotBuf* buf, enum AppearanceEncoding encoding, int packed);
    /* The transmog npc after APPEARANCE_WIRE_TRANSMOG. */
    void (*npc)(struct RsprotBuf* buf, int npc);
    /* Each of the seven animations. */
    void (*anim)(struct RsprotBuf* buf, int seq);
};

static const struct AppearanceForm k_appearance_tagged = { put_slot_tagged, put_npc_u16,
                                                           put_anim_u16 };
/* osrs243's client set (wide ids, wire/osrs243/osrs243_loc_npc_obj_seq_varp_varbit_wire.c):
 * worn objs, the transmog npc and the animations four bytes. */
static const struct AppearanceForm k_appearance_wide = { put_slot_wide_obj, put_npc_u32,
                                                         put_anim_u32 };

static const struct AppearanceForm*
appearance_form(enum AppearanceEncoding encoding)
{
    if( encoding == APPEARANCE_ENC_V6_WIDE )
        return &k_appearance_wide;
    return &k_appearance_tagged;
}

static void
put_appearance_slots(
    struct RsprotBuf* buf,
    enum AppearanceEncoding encoding,
    const int slots[APPEARANCE_SLOT_COUNT])
{
    const struct AppearanceForm* form = appearance_form(encoding);

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
        form->slot(buf, encoding, slots[i]);
}

/*
 * The revision-239 appearance block.
 *
 * Not a reordering of the classic one — a different shape, and the differences
 * are the kind that frame perfectly and render as nothing:
 *
 *   - the 12 wear slots become TWO arrays of 12: `equipment` (what is drawn)
 *     and `identKit` (the body underneath). The classic packs both into one
 *     array, so a 239 client reading it consumes the whole thing as equipment
 *     and then reads the colours as an identKit;
 *   - a worn obj is tagged `+ 0x800`, not `+ 0x200` — the classic tag lands
 *     inside the kit range here and would draw some unrelated body part.
 *     Appearance_WirePack owns that difference so it cannot be half-applied;
 *   - a skull icon and a head icon sit right after the gender;
 *   - the name is a NUL-terminated STRING, not the classic 8-byte base-37;
 *   - and there are five trailing fields the classic has no room for at all
 *     (skill level, hidden, a customisation flag, three name extras).
 *
 * Transcribed from RSProt's `PlayerAppearanceEncoder`.
 */
static void
put_appearance_v5(
    struct RsprotBuf* buf,
    const struct ToriRSServerPlayer* player,
    enum AppearanceEncoding encoding)
{
    int equipment[APPEARANCE_SLOT_COUNT];
    int identkit[APPEARANCE_SLOT_COUNT];
    int headicon;

    /* A 239+ block; a wire that leaves `appearance` unset would ask for the
     * classic tags here. */
    assert(encoding == APPEARANCE_ENC_V5 || encoding == APPEARANCE_ENC_V6 ||
           encoding == APPEARANCE_ENC_V6_WIDE);
    appearance_slots(player, equipment);
    appearance_identkit_slots(player, identkit);

    /* Rev 239 carries one prayer-icon archive index, not the older appearance
     * bitmask. Content still owns the mask through HEADICONS_SET; choose its
     * active bit at the wire boundary, just as the decoder converts the index
     * back into the client's generic mask. */
    headicon = rsprot_appearance_headicon_index(player->headicons);

    rsprot_p1(buf, (uint8_t)player->gender);
    rsprot_p1(buf, 255); /* skullIcon: -1, none */
    rsprot_p1(buf, headicon < 0 ? 255 : headicon);

    if( player->transmog_npc >= 0 )
    {
        rsprot_p2_12(buf, APPEARANCE_WIRE_TRANSMOG);
        appearance_form(encoding)->npc(buf, player->transmog_npc);
    }
    else
    {
        put_appearance_slots(buf, encoding, equipment);
    }
    put_appearance_slots(buf, encoding, identkit);

    /*
     * The five design recolours — hair, torso, legs, feet, skin.
     *
     * These were five literal zeros, which is a legal appearance (the first
     * entry of each palette) and was indistinguishable from "this server has no
     * character design". The client has always decoded and applied them
     * (`PlayerModel_BuildFromAppearance` recolours the merged model against
     * `k_recol1d`); nothing ever sent anything but zero.
     */
    for( int i = 0; i < APPEARANCE_COLOUR_COUNT; i++ )
        rsprot_p1(buf, (uint8_t)player->body_colour[i]);

    {
        int anims[7] = {
            player->readyanim, player->turnanim, player->walkanim,
            player->walkanim_b, player->walkanim_l, player->walkanim_r,
            player->runanim
        };
        for( int i = 0; i < 7; i++ )
            appearance_form(encoding)->anim(buf, anims[i]);
    }

    rsprot_pjstr(buf, player->display_name);
    /*
     * The player's own combat level, not a placeholder.
     *
     * This is the number `localPlayer.combatLevel` is read from, and the NPC
     * minimenu compares every npc against it: under the default "Depends on
     * combat levels" Attack option the reference deprioritizes ALL of a
     * higher-level npc's operations (deob Statics.method7229, outside its
     * attack-pass branch). A literal 3 therefore makes every npc in the world
     * above level 3 right-click-only, and a left click on one falls through to
     * "Walk here" — which is itself inert wherever no ground triangle sits
     * under the cursor (a tall model against a wall, e.g. TzKal-Zuk). The
     * symptom is a click that does nothing at all, not even a yellow cross.
     */
    rsprot_p1(buf, (uint8_t)ToriRSServer_CombatLevel(player));
    rsprot_p2_12(buf, 0); /* skill level, shown only in some minigames */
    rsprot_p1(buf, 0); /* hidden */
    /*
     * The obj-customisation flag: bits 1..12 (one per wear position) each say a
     * variable-length per-obj recolour/retexture block follows, and bit 15 is
     * forceModelRefresh. This stays 0 until those blocks are written — a
     * decoder that cannot skip a block it does not understand reads every later
     * field at the wrong offset, which is why our own reader rejects the whole
     * appearance when it sees one.
     */
    rsprot_p2_12(buf, 0);
    rsprot_pjstr(buf, ""); /* beforeName */
    rsprot_pjstr(buf, ""); /* afterName */
    rsprot_pjstr(buf, ""); /* afterCombatLevel */
    /*
     * The pronoun, and it is the last byte of the block.
     *
     * Easy to miss: RSProt's reference DECODER stops after the three name
     * strings, so a writer transcribed from that alone is one byte short. The
     * real encoder writes this, and the length prefix counts it — so omitting
     * it does not truncate a field, it shifts the whole block's length and the
     * client rejects the packet.
     */
    rsprot_p1(buf, 0);
}

void
ToriRSServer_AppearanceWrite(
    struct RsprotBuf* buf,
    const struct ToriRSServerPlayer* player,
    const struct ToriRSServerWire* wire)
{
    assert(buf);
    assert(player);
    assert(wire);
    /* The encoder's own test for this block (wire_is_v5). */
    assert(wire->revision >= 239);
    put_appearance_v5(buf, player, (enum AppearanceEncoding)wire->appearance);
}

/*
 * The classic appearance block (lc254 / lc245_2 / xrsps233 / osrs230): one slot
 * array, `0x100 + kit` / `0x200 + obj`, a base-37 name, and no trailing fields.
 */
static void
put_appearance(
    struct RsprotBuf* buf,
    const struct ToriRSServerPlayer* player)
{
    int slots[APPEARANCE_SLOT_COUNT];

    appearance_slots(player, slots);

    rsprot_p1(buf, (uint8_t)player->gender);
    /*
     * Overhead icons.
     *
     * A real rev-230 appearance carries two separate one-byte fields here — a
     * prayer icon index and a PK-skull index, each 255 for "none". This client
     * reads ONE byte and treats it as a bitmask over the `headicons` sprite
     * pack (app.c: app_overlay_build_player_headicons plots every set bit,
     * stacked upward), which is the older shape. The mask is what goes on the
     * wire because the client is the only consumer; see
     * docs/archive/2026-07/torirs_server_player_systems.md §4.
     *
     * Eight icons is all this shape can carry, so a caller holding a bit above
     * 7 loses it here. The only content that does is Ancient Curses
     * (torirs_extras, icons 24..29), and its appearance is `put_appearance_v5`,
     * which writes an index byte and has the whole range. Widening this field would
     * change a wire format that is not this lane's to change.
     */
    {
        int headicons = player->headicons;
        if( headicons && getenv("TORIRSSERVER_VERBOSE") )
            fprintf(stderr, "torirsserver: appearance headicons=0x%x\n", headicons);
        rsprot_p1(buf, headicons);
    }
    if( player->transmog_npc >= 0 )
    {
        rsprot_p2_12(buf, APPEARANCE_WIRE_TRANSMOG);
        rsprot_p2_12(buf, player->transmog_npc);
    }
    else
    {
        put_appearance_slots(buf, APPEARANCE_ENC_CLASSIC, slots);
    }
    /* Same five design recolours as the v5 block above; the classic encoding
     * differs in the slot tag and the name field, not in these. */
    for( int i = 0; i < APPEARANCE_COLOUR_COUNT; i++ )
        rsprot_p1(buf, (uint8_t)player->body_colour[i]);

    /* idle, turn, walk, walk-back, walk-left, walk-right, run.
     * Content's READYANIM…RUNANIM own these; player_init seeds the unarmed
     * defaults the client already expects at spawn. */
    {
        int anims[7] = {
            player->readyanim, player->turnanim, player->walkanim,
            player->walkanim_b, player->walkanim_l, player->walkanim_r,
            player->runanim
        };
        for( int i = 0; i < 7; i++ )
            rsprot_p2_12(buf, anims[i] < 0 ? 65535 : anims[i]);
    }

    /*
     * The player's name, base-37 packed.
     *
     * This was a literal 0 — "name37: empty" — and with one player it cost
     * nothing, because the only appearance a client ever decoded was its own and
     * it already knew who it was. It is the field that says *which* of two
     * players you are looking at: the client's minimenu and its overhead label
     * both read it out of the appearance blob (`PktPlayerAppearance.name`), so
     * an empty one makes everybody in the world an anonymous body.
     */
    rsprot_p8_12345678(buf, (int64_t)strtobase37(player->display_name));
    /* The player's own combat level — see the v5 encoder above for what a
     * placeholder costs (every npc above it goes right-click-only). */
    rsprot_p1(buf, (uint8_t)ToriRSServer_CombatLevel(player));
}

int
ToriRSServer_StepDirection(
    int dx,
    int dz)
{
    if( dx < -1 || dx > 1 || dz < -1 || dz > 1 || (dx == 0 && dz == 0) )
        return -1;
    if( dz > 0 )
        return dx < 0 ? 0 : (dx == 0 ? 1 : 2);
    if( dz == 0 )
        return dx < 0 ? 3 : 4;
    return dx < 0 ? 5 : (dx == 0 ? 6 : 7);
}

/* The same numbering read backwards, so a caller that has a direction can find
 * the tile it lands on without keeping a second copy of the table. */
void
ToriRSServer_StepDelta(
    int dir,
    int* dx,
    int* dz)
{
    static const int k_dx[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
    static const int k_dz[8] = { 1, 1, 1, 0, 0, -1, -1, -1 };

    if( dir < 0 || dir > 7 )
    {
        *dx = 0;
        *dz = 0;
        return;
    }
    *dx = k_dx[dir];
    *dz = k_dz[dir];
}

/*
 * Write a player's extended-info block.
 *
 * Two rules, and getting either wrong corrupts everything after this player in
 * the stream rather than just dropping a field:
 *
 *   The mask is one byte unless any bit at 0x100 or above is set, in which case
 *   BIG_UPDATE (0x80) must be set AND the mask written as two bytes, low first.
 *   The reader does `mask = g1(); if (mask & 0x80) mask += g1() << 8;` — so a
 *   two-byte mask without 0x80 desyncs, and 0x80 without a second byte makes
 *   the reader eat the first field as mask bits.
 *
 *   Fields go in ascending bit order, because that is the order the reader
 *   tests them in. The mask says which fields are present, never where.
 */
/*
 * The exact-move facing, as each revision spells it.
 *
 * Content states a direction (`^exact_north`=0 .. `^exact_west`=3), because
 * that is what the reference's `p_exactmove` takes and what the classic block
 * puts on the wire as one byte. Revision 239 replaced the field with a yaw,
 * so the era translation has to happen somewhere, and the wire encoder is
 * where every other one in this file happens.
 *
 * The table is not a choice: it is the client's own, `k_facing_yaw` in
 * `world_cycle.c`, which is the four `dstYaw` assignments Client-TS makes when
 * it decodes a direction byte. Anything else would make the same obstacle face
 * two different ways depending on which client watched it.
 */
static int
exact_move_yaw(int direction)
{
    static const int k_yaw[4] = { 1024, 1536, 0, 512 };

    return k_yaw[direction & 3];
}

/* A public line's colour and effect for a client that has no patterns: one of
 * those is yellow there. */
static int
chat_colour_effect_unpatterned(struct ToriRSServerPlayer const* player)
{
    assert(player);
    return player->chat_colour_effect >> 8 > 12 ? player->chat_colour_effect & 0xff
                                                : player->chat_colour_effect;
}

static void
put_player_extended(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerPlayer* player,
    int force_appearance)
{
    uint32_t mask = player->masks & TORIRSSERVER_PMASK_CLASSIC;

    /*
     * A player entering someone's view needs their appearance whether or not
     * they happened to change it this tick.
     *
     * `masks` is the player's own per-tick set, cleared in phase 11, so it says
     * "what changed", and for an observer who has never seen this player before
     * the answer has to be "everything they are". Without this the client spawns
     * the default composited model and never replaces it — a player-shaped
     * outline that walks around correctly, which is exactly the kind of bug that
     * reads as a rendering problem.
     */
    if( force_appearance )
    {
        mask |= TORIRSSERVER_PMASK_APPEARANCE;
        /* LostCity PlayerInfoEncoder.lowdefinition: re-emit a latched
         * FACE_ENTITY on enter-view even when the per-tick mask was cleared. */
        if( player->face_entity != -1 )
            mask |= TORIRSSERVER_PMASK_FACE_ENTITY;
    }

    if( mask >= 0x100 )
    {
        mask |= TORIRSSERVER_PMASK_BIG_UPDATE;
        rsprot_p1(buf, (int32_t)(mask & 0xff));
        rsprot_p1(buf, (int32_t)((mask >> 8) & 0xff));
    }
    else
    {
        rsprot_p1(buf, (int32_t)mask);
    }

    if( mask & TORIRSSERVER_PMASK_APPEARANCE )
    {
        /* A one-byte length ahead of the block, filled in once it is known. */
        int32_t const mark = buf->wpos;

        rsprot_p1(buf, 0);
        put_appearance(buf, player);
        if( buf->wpos - mark - 1 > 0xff )
            buf->err |= RSPROT_BUF_ERR_RANGE;
        else if( rsprot_buf_ok(buf) )
            buf->data[mark] = (uint8_t)(buf->wpos - mark - 1);
    }
    if( mask & TORIRSSERVER_PMASK_SEQUENCE )
    {
        /* -1 goes on the wire as 65535, which is how the client spells "stop
         * whatever is playing". */
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, player->anim_id);
        rsprot_p2_12(buf, player->anim_id < 0 ? 65535 : player->anim_id);
        rsprot_p1(buf, player->anim_delay);
    }
    if( mask & TORIRSSERVER_PMASK_FACE_ENTITY )
    {
        int const face_entity =
            ToriRSServer_FaceEntityForClient(recipient, player->face_entity);
        rsprot_p2_12(buf, face_entity < 0 ? 0xffff : face_entity);
    }
    if( mask & TORIRSSERVER_PMASK_SAY )
        put_text_nl(buf, player->say);
    if( mask & TORIRSSERVER_PMASK_DAMAGE )
    {
        rsprot_p1(buf, player->damage);
        rsprot_p1(buf, player->damage_type);
        rsprot_p1(buf, player->hitpoints);
        rsprot_p1(buf, player->max_hitpoints);
    }
    if( mask & TORIRSSERVER_PMASK_FACE_COORD )
    {
        rsprot_p2_12(buf, player->face_x);
        rsprot_p2_12(buf, player->face_z);
    }
    if( mask & TORIRSSERVER_PMASK_CHAT )
    {
        rsprot_p2_12(buf, chat_colour_effect_unpatterned(player));
        rsprot_p1(buf, player->chat_type);
        rsprot_p1(buf, player->chat_len);
        rsprot_pdata(buf, player->chat_data, (size_t)player->chat_len);
    }
    if( mask & TORIRSSERVER_PMASK_SPOTANIM )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, player->spotanim_id);
        rsprot_p2_12(buf, player->spotanim_id < 0 ? 65535 : player->spotanim_id);
        rsprot_p4_1234(buf, player->spotanim_height_delay);
    }
    if( mask & TORIRSSERVER_PMASK_EXACT_MOVE )
    {
        /*
         * Client-TS `Client.ts:8202`: four unsigned bytes, two cycle words,
         * one direction byte — and the tiles are read absolutely, as
         * scene-local squares, with no `pathX[0]` added. That is the whole
         * difference from the v239 block in `player_info_write.c`, which
         * states the same two tiles as signed deltas from the player.
         *
         * This arm exists whether or not a classic client is watching: the
         * mask word above is written before any field, so a bit set with no
         * body does not drop a field — it eats the next player's block and
         * corrupts everything after it in the stream.
         *
         * Scene-local to the RECIPIENT's window: the tiles are decoded
         * against the scene the watching client holds, which is the
         * recipient's own, not the moving player's.
         */
        int origin_x = ToriRSServer_SceneOrigin(recipient->zone_x);
        int origin_z = ToriRSServer_SceneOrigin(recipient->zone_z);

        rsprot_p1(buf, (player->exact_start_x - origin_x) & 0xff);
        rsprot_p1(buf, (player->exact_start_z - origin_z) & 0xff);
        rsprot_p1(buf, (player->exact_end_x - origin_x) & 0xff);
        rsprot_p1(buf, (player->exact_end_z - origin_z) & 0xff);
        rsprot_p2_12(buf, player->exact_start_cycle);
        rsprot_p2_12(buf, player->exact_end_cycle);
        rsprot_p1(buf, player->exact_direction & 3);
    }
    if( mask & TORIRSSERVER_PMASK_DAMAGE2 )
    {
        /* The tick's SECOND splat. Both classic damage masks used to write the
         * same scalar pair, so this block could only ever repeat the first one
         * — and nothing set the bit, so it never ran at all. See the npc twin
         * of this branch for why the second hit lands in the client's first
         * slot rather than its second, and why that does not matter. */
        rsprot_p1(buf, player->hitmarks[1].damage);
        rsprot_p1(buf, player->hitmarks[1].type);
        rsprot_p1(buf, player->hitpoints);
        rsprot_p1(buf, player->max_hitpoints);
    }
}

/* ------------------------------------------------------------------ */
/* Revision 1 (the 2013 launch client) entity blocks                   */
/* ------------------------------------------------------------------ */

/*
 * Revision 1 keeps the classic bit sections but moves and disguises nearly
 * every field around them. Everything below is transcribed from the client's
 * own readers (Client.getPlayerPos*, getNpcPos*, ClientPlayer.setAppearance);
 * the byte transforms are the client's g1_alt1 (b-128: written add128),
 * g1_alt2 (-b: neg), g1_alt3 (128-b: sub128), g2_alt1 (little-endian),
 * g2_alt2 (hi, lo-128: p2_12_add128) and g2_alt3 (lo-128, hi: p2_21_add128).
 */

/* The client's 3-bit facing of a new entity indexes ANGLE_TO_DIR =
 * {768, 1024, 1280, 512, 1536, 256, 0, 1792}; pick the entry nearest `yaw`
 * (0 south, 512 west, 1024 north, 1536 east, the server's own convention). */
static int
os1_facing_from_yaw(int yaw)
{
    static const int k_angle[8] = { 768, 1024, 1280, 512, 1536, 256, 0, 1792 };
    int best = 6;
    int best_gap = 4096;

    for( int i = 0; i < 8; i++ )
    {
        int gap = ((yaw - k_angle[i]) % 2048 + 2048) % 2048;
        if( gap > 1024 )
            gap = 2048 - gap;
        if( gap < best_gap )
        {
            best_gap = gap;
            best = i;
        }
    }
    return best;
}

/* An entity target as this client names it: npcs by this client's slot,
 * players as 32768 + the player's client index (pool pid + 1, the index the
 * login reply and the add records carry), 65535 for none. */
static int
os1_face_entity(
    struct ToriRSServerPlayer const* recipient,
    int face_entity)
{
    if( face_entity < 0 )
        return 0xffff;
    if( face_entity >= TORIRSSERVER_FACE_PLAYER_BASE )
        return TORIRSSERVER_FACE_PLAYER_BASE +
               ToriRSServer_WirePlayerIndex(face_entity - TORIRSSERVER_FACE_PLAYER_BASE);
    {
        int const slot = ToriRSServer_FaceEntityForClient(recipient, face_entity);
        return slot < 0 ? 0xffff : slot;
    }
}

/*
 * The revision-1 appearance block (ClientPlayer.setAppearance): gender, a PK
 * skull byte and a prayer-icon byte (both signed, -1 none), the classic slot
 * array (0x100 + kit, 0x200 + obj, 0xFFFF + npc for a transmog), five
 * colours, seven anims, the name as a NUL string, combat level, and a 16-bit
 * skill level.
 */
static void
put_appearance_os1(
    struct RsprotBuf* buf,
    const struct ToriRSServerPlayer* player)
{
    int slots[APPEARANCE_SLOT_COUNT];
    int headicon = rsprot_appearance_headicon_index(player->headicons);

    appearance_slots(player, slots);
    rsprot_p1(buf, (uint8_t)player->gender);
    rsprot_p1(buf, 255); /* headiconPk: none */
    rsprot_p1(buf, headicon < 0 ? 255 : headicon);
    if( player->transmog_npc >= 0 )
    {
        rsprot_p2_12(buf, APPEARANCE_WIRE_TRANSMOG);
        rsprot_p2_12(buf, player->transmog_npc);
    }
    else
    {
        put_appearance_slots(buf, APPEARANCE_ENC_CLASSIC, slots);
    }
    for( int i = 0; i < APPEARANCE_COLOUR_COUNT; i++ )
        rsprot_p1(buf, (uint8_t)player->body_colour[i]);
    {
        int anims[7] = {
            player->readyanim, player->turnanim, player->walkanim,
            player->walkanim_b, player->walkanim_l, player->walkanim_r,
            player->runanim
        };
        for( int i = 0; i < 7; i++ )
            rsprot_p2_12(buf, anims[i] < 0 ? 65535 : anims[i]);
    }
    rsprot_pjstr(buf, player->display_name);
    rsprot_p1(buf, (uint8_t)ToriRSServer_CombatLevel(player));
    rsprot_p2_12(buf, 0); /* skill level */
}

/* Server PMASK bit -> the revision-1 client's bit. BIG (0x40) says a second
 * mask byte follows. */
static uint32_t
os1_player_mask(uint32_t mask)
{
    uint32_t out = 0;

    if( mask & TORIRSSERVER_PMASK_APPEARANCE )
        out |= 0x2;
    if( mask & TORIRSSERVER_PMASK_SEQUENCE )
        out |= 0x10;
    if( mask & TORIRSSERVER_PMASK_FACE_ENTITY )
        out |= 0x20;
    if( mask & TORIRSSERVER_PMASK_SAY )
        out |= 0x1;
    if( mask & TORIRSSERVER_PMASK_DAMAGE )
        out |= 0x8;
    if( mask & TORIRSSERVER_PMASK_FACE_COORD )
        out |= 0x80;
    if( mask & TORIRSSERVER_PMASK_CHAT )
        out |= 0x4;
    if( mask & TORIRSSERVER_PMASK_SPOTANIM )
        out |= 0x200;
    if( mask & TORIRSSERVER_PMASK_EXACT_MOVE )
        out |= 0x100;
    if( mask & TORIRSSERVER_PMASK_DAMAGE2 )
        out |= 0x400;
    return out;
}

/*
 * A player's revision-1 extended block, in the client's read order:
 * chat 0x4, appearance 0x2, exact move 0x100, face entity 0x20, face coord
 * 0x80, anim 0x10, spotanim 0x200, second hit 0x400, say 0x1, hit 0x8.
 */
static void
put_player_extended_os1(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerPlayer* player,
    int force_appearance)
{
    uint32_t mask = player->masks & TORIRSSERVER_PMASK_CLASSIC;
    uint32_t wire;

    if( force_appearance )
    {
        mask |= TORIRSSERVER_PMASK_APPEARANCE;
        if( player->face_entity != -1 )
            mask |= TORIRSSERVER_PMASK_FACE_ENTITY;
    }
    wire = os1_player_mask(mask);
    if( wire > 0xff )
    {
        wire |= 0x40;
        rsprot_p1(buf, (int32_t)(wire & 0xff));
        rsprot_p1(buf, (int32_t)((wire >> 8) & 0xff));
    }
    else
    {
        rsprot_p1(buf, (int32_t)wire);
    }

    if( wire & 0x4 )
    {
        rsprot_p2_12(buf, chat_colour_effect_unpatterned(player));
        rsprot_p1(buf, player->chat_type);
        rsprot_p1(buf, player->chat_len);
        rsprot_pdata(buf, player->chat_data, (size_t)player->chat_len);
    }
    if( wire & 0x2 )
    {
        uint8_t block[512];
        struct RsprotBuf ap;

        rsprot_buf_wrap(&ap, block, sizeof(block));
        put_appearance_os1(&ap, player);
        assert(rsprot_buf_ok(&ap));
        if( ap.wpos > 0xff )
            buf->err |= RSPROT_BUF_ERR_RANGE;
        rsprot_p1_sub128(buf, (int32_t)ap.wpos);
        rsprot_pdata_rev(buf, block, (int32_t)ap.wpos);
    }
    if( wire & 0x100 )
    {
        int origin_x = ToriRSServer_SceneOrigin(recipient->zone_x);
        int origin_z = ToriRSServer_SceneOrigin(recipient->zone_z);

        rsprot_p1(buf, (player->exact_start_x - origin_x) & 0xff);
        rsprot_p1_neg(buf, (player->exact_start_z - origin_z) & 0xff);
        rsprot_p1(buf, (player->exact_end_x - origin_x) & 0xff);
        rsprot_p1_add128(buf, (player->exact_end_z - origin_z) & 0xff);
        rsprot_p2_12_add128(buf, player->exact_end_cycle);
        rsprot_p2_12(buf, player->exact_start_cycle);
        rsprot_p1_neg(buf, player->exact_direction & 3);
    }
    if( wire & 0x20 )
        rsprot_p2_21_add128(buf, os1_face_entity(recipient, player->face_entity));
    if( wire & 0x80 )
    {
        rsprot_p2_12_add128(buf, player->face_x);
        rsprot_p2_21(buf, player->face_z);
    }
    if( wire & 0x10 )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, player->anim_id);
        rsprot_p2_12_add128(buf, player->anim_id < 0 ? 65535 : player->anim_id);
        rsprot_p1_neg(buf, player->anim_delay);
    }
    if( wire & 0x200 )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, player->spotanim_id);
        rsprot_p2_21(buf, player->spotanim_id < 0 ? 65535 : player->spotanim_id);
        rsprot_p4_1234(buf, player->spotanim_height_delay);
    }
    if( wire & 0x400 )
    {
        rsprot_p1_add128(buf, player->hitmarks[1].damage);
        rsprot_p1_sub128(buf, player->hitmarks[1].type);
        rsprot_p1(buf, player->hitpoints);
        rsprot_p1_neg(buf, player->max_hitpoints);
    }
    if( wire & 0x1 )
        rsprot_pjstr(buf, player->say);
    if( wire & 0x8 )
    {
        rsprot_p1_add128(buf, player->damage);
        rsprot_p1_sub128(buf, player->damage_type);
        rsprot_p1_add128(buf, player->hitpoints);
        rsprot_p1(buf, player->max_hitpoints);
    }
}

/* ------------------------------------------------------------------ */
/* Zones                                                               */
/* ------------------------------------------------------------------ */

/*
 * A zone sub-packet does not carry a coordinate — only `pos`, the tile's
 * offset inside an 8x8 zone as `(local_x << 4) | local_z`. Which zone that is
 * comes from the UPDATE_ZONE_* packet before it, and the client keeps it as
 * state until the next one. Sending a sub-packet without a zone header applies
 * it to whatever zone was last named, which is a wrong-place bug rather than a
 * decode failure.
 *
 * The base is in **classic scene-local tiles**: the client's scene base is
 * also `(zone - 6) * 8`, so those tiles need no further offset, and then
 * `pos >> 4`. That is the same coordinate space every entity coordinate uses,
 * so getting it wrong here shows up as loot landing a few tiles from the
 * corpse rather than as anything louder.
 *
 * The header is the two base bytes and nothing else — real rev-230 carries a
 * level as well, which packetin.h deliberately drops (the mock is single-plane
 * per scene). It has to stay in step with the length that table declares:
 * writing a byte the client's framing does not expect makes the frame eat the
 * opcode of whatever follows, so the stream desyncs a packet later, nowhere
 * near here. `check_frame_length` is what catches that.
 *
 * Three headers, not one, and the difference is what the client does to its own
 * memory of the zone:
 *
 *   PARTIAL_FOLLOWS (106)   name the zone. Sub-packets follow as ordinary
 *                           packets.
 *   FULL_FOLLOWS (41)       name the zone *and reset it* — the client drops
 *                           every obj stack it holds there. What follows is the
 *                           zone's whole state, which is how a client that has
 *                           never held this zone is caught up.
 *   PARTIAL_ENCLOSED (38)   name the zone and carry the sub-packets inside this
 *                           packet's own payload, opcodes and all. Those inner
 *                           opcodes are plain wire bytes — no ISAAC — resolved
 *                           through the same table as a top-level one, which is
 *                           why the sub-opcodes had to be assigned clear of the
 *                           top-level ones (§3.1b). This is the shared form: one
 *                           encode, however many clients stand in the zone.
 */

/* Against the RECEIVING player's own window origin: a zone header is
 * scene-local to the scene that client holds, and each client holds its own. */
static int
zone_base(
    const struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int* base_z)
{
    *base_z = (zone_z * TORIRSSERVER_ZONE_TILES) - ToriRSServer_SceneOrigin(player->zone_z);
    return (zone_x * TORIRSSERVER_ZONE_TILES) - ToriRSServer_SceneOrigin(player->zone_x);
}

/*
 * `level` is the ZONE's plane, not the player's.
 *
 * It used to be `player->level`, which is right for every zone a player is
 * standing in and wrong for every other plane of the same region — and since
 * the flush only ever offered zones at the player's own level, nothing noticed.
 * Both are fixed together: the window now spans all four planes
 * (`rebuild_active`), so this has to be told which one it is describing.
 */
/* The sandwich form: a deck zone is addressed inside SET_ACTIVE_WORLD, and
 * the client resolves its header against the VIEW's world — whose base is the
 * instance base, not the receiving player's root scene origin. The one-byte
 * wire fields wrap on anything else: a deck zone is thousands of tiles from
 * every root origin, and the wrapped base filed the boarding resync's loc
 * state at garbage tiles the view silently refused. */
void
ToriRSServer_SendZoneHeaderAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    int full,
    int origin_tile_x,
    int origin_tile_z)
{
    struct RsprotBuf buf;
    int base_x = zone_x * TORIRSSERVER_ZONE_TILES - origin_tile_x;
    int base_z = zone_z * TORIRSSERVER_ZONE_TILES - origin_tile_z;

    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        int name = full ? OP_UPDATE_ZONE_FULL_FOLLOWS : OP_UPDATE_ZONE_PARTIAL_FOLLOWS;

        if( pl && pl->zone_header )
            pl->zone_header(&buf, name, base_x, base_z, level);
        else
        {
            rsprot_p1(&buf, base_x);
            rsprot_p1(&buf, base_z);
        }
    }
    flush(player, &buf, full ? OP_UPDATE_ZONE_FULL_FOLLOWS : OP_UPDATE_ZONE_PARTIAL_FOLLOWS,
          0);
}

void
ToriRSServer_SendZoneHeader(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    int full)
{
    struct RsprotBuf buf;
    int base_z;
    int base_x = zone_base(player, zone_x, zone_z, &base_z);

    open_packet(&buf, 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);
        int name = full ? OP_UPDATE_ZONE_FULL_FOLLOWS : OP_UPDATE_ZONE_PARTIAL_FOLLOWS;

        if( pl && pl->zone_header )
            pl->zone_header(&buf, name, base_x, base_z, level);
        else
        {
            rsprot_p1(&buf, base_x);
            rsprot_p1(&buf, base_z);
        }
    }
    flush(player, &buf, full ? OP_UPDATE_ZONE_FULL_FOLLOWS : OP_UPDATE_ZONE_PARTIAL_FOLLOWS,
          0);
}

/*
 * The right-click ops on another player, one slot at a time.
 *
 * `SetPlayerOpEncoder.ts`: p1 slot, p1 primary, pjstr text — and the client's
 * parser already read exactly that for lc254, which is why this needed no new
 * decode. The op is *cleared* by sending a null text, which is how the
 * reference's `login.rs2` takes "Attack" away outside the wilderness.
 *
 * Slots are 1..8 and the client stores them at `player_ops[slot - 1]`: 2 Attack,
 * 3 Follow, 4 Trade with, 8 Report (RSProx, every login).
 *
 * `primary` decides whether the op is the *left-click* action or lives in the
 * menu. It is a wire encoding rather than a config value, which is why it is a
 * plain int here and `^true`/`^false` in content.
 */
void
ToriRSServer_SendSetPlayerOp(
    struct ToriRSServerPlayer* player,
    int slot,
    int primary,
    const char* text)
{
    struct RsprotBuf buf;
    int shown;

    assert(player);
    assert(text);
    assert(slot >= 1);
    assert(slot <= 8);
    /* "null" is how the packet spells "no option here", and the client reads it so. */
    if( text[0] == '\0' )
        text = "null";
    shown = strcmp(text, "null") != 0;
    if( shown )
        player->player_ops_shown |= 1u << (slot - 1);
    else
        player->player_ops_shown &= ~(1u << (slot - 1));

    open_packet(&buf, 64);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->set_player_op )
            pl->set_player_op(&buf, slot, primary, text);
        else
        {
            rsprot_p1(&buf, slot);
            rsprot_p1(&buf, primary ? 1 : 0);
            put_text_nl(&buf, text);
        }
    }
    flush(player, &buf, OP_SET_PLAYER_OP, 1);
}

/*
 * One sub-packet's opcode and payload.
 *
 * Written into a caller's buffer rather than sent, because it has two consumers
 * with the same bytes: `ToriRSServer_SendZoneSub` puts it on the wire as a packet
 * of its own, and `torirs_server_zone.c` concatenates a zone's worth into the shared
 * blob PARTIAL_ENCLOSED carries. Having one encoder is the point — the blob and
 * the loose packet cannot describe the same event differently.
 *
 * The count is 16 bits on the wire; a bigger stack is drawn as its thousands
 * abbreviation by the client, which reads the count it was given. Clamping is
 * better than wrapping 65,536 coins to zero.
 *
 * `info` packs a loc's shape and angle into one byte: (shape << 2) | angle. The
 * client unpacks it the same way for every loc packet, which is why LOC_DEL
 * carries it too — a tile can hold a wall and a scenery loc at once, and the
 * shape says which one is meant.
 */
/**
 * The length class this revision frames a packet with: 0 fixed, 1 var-u8,
 * 2 var-u16 -- the `var` argument `flush` wants.
 *
 * Exists because the class is a property of the REVISION, and the callers that
 * used to pass a literal were stating 230's. See `check_frame_length`.
 */
static int
wire_var_class(const struct ToriRSServerWire* wire, int pkt_name)
{
    int opcode;
    int size;

    assert(wire);
    if( !wire->payload_size )
        return 0;
    opcode = ToriRSServer_WireOpcode(wire, pkt_name);
    if( opcode < 0 )
        return 0;
    size = wire->payload_size(opcode);
    if( size == PKTIN_LENGTH_VARU8 )
        return 1;
    if( size == PKTIN_LENGTH_VARU16 )
        return 2;
    return 0;
}

static int
zone_sub_opcode(int kind)
{
    switch( kind )
    {
    case TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE:
        return OP_LOC_ADD_CHANGE;
    case TORIRSSERVER_ZONE_EV_LOC_DEL:
        return OP_LOC_DEL;
    case TORIRSSERVER_ZONE_EV_LOC_ANIM:
        return OP_LOC_ANIM;
    case TORIRSSERVER_ZONE_EV_LOC_MERGE:
        return OP_LOC_MERGE;
    case TORIRSSERVER_ZONE_EV_OBJ_ADD:
        return OP_OBJ_ADD;
    case TORIRSSERVER_ZONE_EV_OBJ_DEL:
        return OP_OBJ_DEL;
    case TORIRSSERVER_ZONE_EV_OBJ_COUNT:
        return OP_OBJ_COUNT;
    case TORIRSSERVER_ZONE_EV_PROJANIM:
        return OP_MAP_PROJANIM;
    case TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ:
        return OP_SCRIPTEDPROJ_ADD;
    case TORIRSSERVER_ZONE_EV_MAPANIM:
        return OP_MAP_ANIM;
    case TORIRSSERVER_ZONE_EV_SOUNDAREA:
        return OP_SOUND_AREA;
    default:
        return -1;
    }
}

static int
clamp16(int count)
{
    return count > 0xffff ? 0xffff : count;
}

/* The namespace a zone event's `id` is in (LOC_ANIM's is the seq it plays;
 * SOUNDAREA's is a synth group, an asset, and is not passed here). */
static enum ToriRSServerPackKind
zone_event_id_kind(int kind)
{
    if( kind == TORIRSSERVER_ZONE_EV_OBJ_ADD || kind == TORIRSSERVER_ZONE_EV_OBJ_DEL ||
        kind == TORIRSSERVER_ZONE_EV_OBJ_COUNT )
        return TORIRSSERVER_PACK_OBJ;
    if( kind == TORIRSSERVER_ZONE_EV_LOC_ANIM )
        return TORIRSSERVER_PACK_SEQ;
    if( kind == TORIRSSERVER_ZONE_EV_PROJANIM || kind == TORIRSSERVER_ZONE_EV_MAPANIM ||
        kind == TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ )
        return TORIRSSERVER_PACK_SPOTANIM;
    assert(kind == TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE || kind == TORIRSSERVER_ZONE_EV_LOC_DEL ||
           kind == TORIRSSERVER_ZONE_EV_LOC_MERGE);
    return TORIRSSERVER_PACK_LOC;
}

/** The payload alone, without the opcode. */
static int
zone_sub_payload(
    struct RsprotBuf* buf,
    const struct ToriRSServerZoneEvent* event,
    const struct ToriRSServerWire* wire)
{
    /*
     * The revision's own writer first. Its absence is not a fallback to the
     * classic layout — a revision with a payload set refuses what it has not
     * transcribed, because these packets frame to the right length either way
     * and decode to a different loc on a different tile.
     */
    /* A loc, obj, spotanim or seq id, by the event's kind; a server-only one
     * is never sent. (A sound area's id is a synth group, an asset: asset
     * groups never take the server-only range.) */
    if( event->kind != TORIRSSERVER_ZONE_EV_SOUNDAREA )
        TORIRSSERVER_WIRE_CLIENT_ID(zone_event_id_kind(event->kind), event->id);
    if( wire && wire->payload && wire->payload->zone_payload )
    {
        int name = zone_sub_opcode(event->kind);
        int props = ((event->shape & 0x1f) << 2) | (event->angle & 3);

        if( name < 0 )
            return 0;
        return wire->payload->zone_payload(buf, name, event, event->pos, props);
    }

    switch( event->kind )
    {
    case TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE:
        rsprot_p1(buf, event->pos);
        rsprot_p1(buf, ((event->shape & 0x1f) << 2) | (event->angle & 3));
        rsprot_p2_12(buf, event->id);
        return 1;
    case TORIRSSERVER_ZONE_EV_LOC_DEL:
        rsprot_p1(buf, event->pos);
        rsprot_p1(buf, ((event->shape & 0x1f) << 2) | (event->angle & 3));
        return 1;
    case TORIRSSERVER_ZONE_EV_LOC_ANIM:
        rsprot_p1(buf, event->pos);
        rsprot_p1(buf, ((event->shape & 0x1f) << 2) | (event->angle & 3));
        rsprot_p2_12(buf, event->id);
        return 1;
    case TORIRSSERVER_ZONE_EV_LOC_MERGE:
        rsprot_p1(buf, event->pos);
        rsprot_p1(buf, ((event->shape & 0x1f) << 2) | (event->angle & 3));
        rsprot_p2_12(buf, event->id);
        rsprot_p2_12(buf, event->start_cycle);
        rsprot_p2_12(buf, event->end_cycle);
        rsprot_p2_12(buf, event->player_pid);
        rsprot_p1(buf, (uint8_t)event->east);
        rsprot_p1(buf, (uint8_t)event->south);
        rsprot_p1(buf, (uint8_t)event->west);
        rsprot_p1(buf, (uint8_t)event->north);
        return 1;
    case TORIRSSERVER_ZONE_EV_OBJ_ADD:
        rsprot_p1(buf, event->pos);
        rsprot_p2_12(buf, event->id);
        rsprot_p2_12(buf, clamp16(event->count));
        return 1;
    case TORIRSSERVER_ZONE_EV_OBJ_DEL:
        rsprot_p1(buf, event->pos);
        rsprot_p2_12(buf, event->id);
        return 1;
    case TORIRSSERVER_ZONE_EV_OBJ_COUNT:
        rsprot_p1(buf, event->pos);
        rsprot_p2_12(buf, event->id);
        rsprot_p2_12(buf, clamp16(event->old_count));
        rsprot_p2_12(buf, clamp16(event->count));
        return 1;
    /*
     * Fifteen bytes, and the client asserts it consumed exactly that
     * (RSProt's MAP_PROJANIM codec), so the order below is the whole
     * contract. Three of the fields are *signed* on the wire — the two tile
     * offsets and the target — and every one of them is routinely negative: a
     * shot to the west has a negative dx, and a projectile aimed at a player
     * carries `-slot - 1`. `rsprot_p1`/`rsprot_p2_12` write the low bits either way, so
     * the sign survives as two's complement and the client's `g1b`/`g2b` read it
     * back; the masks are here to say that is deliberate rather than to fix
     * anything.
     */
    case TORIRSSERVER_ZONE_EV_PROJANIM:
        rsprot_p1(buf, event->pos);
        rsprot_p1(buf, event->dx_offset & 0xff);
        rsprot_p1(buf, event->dz_offset & 0xff);
        rsprot_p2_12(buf, event->target & 0xffff);
        rsprot_p2_12(buf, event->id);
        /* The one-byte layout states script units: raw heights are quartered. */
        rsprot_p1(buf, event->heights_raw ? event->src_height / 4 : event->src_height);
        rsprot_p1(buf, event->heights_raw ? event->dst_height / 4 : event->dst_height);
        rsprot_p2_12(buf, event->start_delay);
        rsprot_p2_12(buf, event->end_delay);
        rsprot_p1(buf, event->peak);
        rsprot_p1(buf, event->arc);
        return 1;
    /* Six bytes; the client's codec requires exactly that (RSProt MAP_ANIM). */
    case TORIRSSERVER_ZONE_EV_MAPANIM:
        rsprot_p1(buf, event->pos);
        rsprot_p2_12(buf, event->id);
        rsprot_p1(buf, event->src_height);
        rsprot_p2_12(buf, event->start_delay);
        return 1;
    default:
        return 0;
    }
}

int
ToriRSServer_EncodeZoneSub(
    const struct ToriRSServerWire* wire,
    uint8_t* dst,
    int max,
    const struct ToriRSServerZoneEvent* event)
{
    struct RsprotBuf buf;
    int pkt_name = zone_sub_opcode(event->kind);
    int code;

    if( !wire )
        wire = ToriRSServer_WireDefault();
    if( pkt_name < 0 )
        return 0;
    /*
     * The byte that leads a sub-packet inside PARTIAL_ENCLOSED is NOT the
     * top-level opcode at every revision -- 239 uses an ordinal. Resolving it
     * here rather than reusing `opcode` is the difference between the client
     * reading this event and reading a different one: the enclosed blob is
     * length-prefixed as a whole, so a wrong lead byte still frames.
     */
    code = wire->zone_sub_code ? wire->zone_sub_code(pkt_name) : -1;
    if( code < 0 )
    {
        /* A zone's shared record belongs to no one session: counted into the
         * server-wide table only (g_zone_shared_drops is that sink). */
        static uint32_t g_zone_shared_drops[PKT_NAME_COUNT];

        ToriRSServer_WireCountDrop(wire, g_zone_shared_drops, pkt_name);
        return 0;
    }
    rsprot_buf_wrap(&buf, dst, (size_t)max);
    rsprot_p1(&buf, code);
    if( !zone_sub_payload(&buf, event, wire) || !rsprot_buf_ok(&buf) )
        return 0;
    return (int)buf.wpos;
}

int
ToriRSServer_ZoneSubSupported(
    const struct ToriRSServerWire* wire,
    int kind)
{
    int name = zone_sub_opcode(kind);

    if( !wire )
        wire = ToriRSServer_WireDefault();
    if( name < 0 || !wire->zone_sub_code || wire->zone_sub_code(name) < 0 )
        return 0;
    /* The classic layout (no payload writer) has no SOUND_AREA. */
    if( kind == TORIRSSERVER_ZONE_EV_SOUNDAREA )
        return wire->payload && wire->payload->zone_payload;
    return 1;
}

int
ToriRSServer_ZoneSubStandalone(
    const struct ToriRSServerWire* wire,
    int kind)
{
    int name = zone_sub_opcode(kind);

    if( name < 0 )
        return 0;
    if( !wire )
        wire = ToriRSServer_WireDefault();
    /*
     * A question, not a send: asked through ToriRSServer_WireOpcode it filed
     * "osrs242 has no MAP_PROJANIM -- dropping it" for every zone sub a
     * revision carries only enclosed (MAP_PROJANIM_V2, OBJ_ADD), while the
     * caller went on to send it in UPDATE_ZONE_PARTIAL_ENCLOSED. The report
     * belongs to a send that really is dropped.
     */
    return wire->opcode && wire->opcode(name) >= 0;
}

int
ToriRSServer_MapAnimSpecificSupported(const struct ToriRSServerWire* wire)
{
    if( !wire )
        wire = ToriRSServer_WireDefault();
    return ToriRSServer_WireOpcode(wire, OP_MAP_ANIM_SPECIFIC) >= 0;
}

void
ToriRSServer_SendMapAnimSpecific(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    const struct ToriRSServerZoneEvent* event)
{
    struct RsprotBuf buf;
    int base_z;
    int base_x;

    assert(player);
    assert(event);
    assert(event->kind == TORIRSSERVER_ZONE_EV_MAPANIM);
    base_x = zone_base(player, zone_x, zone_z, &base_z);
    open_packet(&buf, 16);
    /* CoordInBuildArea.packedMedium: zoneX << 16 | zoneZ << 8 | xInZone << 4 |
     * zInZone, where zoneX/zoneZ are the zone's corner TILE in the build area
     * (a multiple of 8) -- and `pos` is already the two nibbles. */
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->map_anim_specific )
            pl->map_anim_specific(&buf, event->id & 0xffff, event->src_height & 0xff,
                                  event->start_delay & 0xffff,
                                  ((base_x & 0xf8) << 16) | ((base_z & 0xf8) << 8) |
                                      (event->pos & 0x77));
        else
        {
            rsprot_p1_neg(&buf, event->src_height & 0xff);
            rsprot_p2_12_add128(&buf, event->id & 0xffff);
            rsprot_p3_132(&buf, ((base_x & 0xf8) << 16) | ((base_z & 0xf8) << 8) | (event->pos & 0x77));
            rsprot_p2_12_add128(&buf, event->start_delay & 0xffff);
        }
    }
    flush(player, &buf, OP_MAP_ANIM_SPECIFIC, 0);
}

void
ToriRSServer_SendZoneSub(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerZoneEvent* event)
{
    struct RsprotBuf buf;
    const struct ToriRSServerWire* wire = wire_for(player);
    int opcode = zone_sub_opcode(event->kind);

    if( opcode < 0 )
        return;
    open_packet(&buf, 512);
    if( !zone_sub_payload(&buf, event, wire) )
        return;
    /*
     * The length class comes from the revision's table, not from a constant.
     *
     * These were all sent as fixed-size, which they are at 230. At 239
     * LOC_ADD_CHANGE_V2 is VAR-U16, because it can carry a list of
     * op-override strings; sending it fixed writes no length prefix at all,
     * and the client reads the first two payload bytes as one and then keeps
     * reading. The stream never recovers, so the symptom is the connection
     * dropping some packets after a door opened -- not a wrong door.
     */
    flush(player, &buf, opcode, wire_var_class(wire, opcode));
}

/* `level` is the zone's plane — same reason as ToriRSServer_SendZoneHeader. */
/* Enclosed batch with an explicit origin — the deck sandwich's spelling; see
 * ToriRSServer_SendZoneHeaderAt. */
void
ToriRSServer_SendZoneEnclosedAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    const uint8_t* blob,
    int len,
    int origin_tile_x,
    int origin_tile_z)
{
    struct RsprotBuf buf;
    int base_x = zone_x * TORIRSSERVER_ZONE_TILES - origin_tile_x;
    int base_z = zone_z * TORIRSSERVER_ZONE_TILES - origin_tile_z;

    if( len <= 0 )
        return;
    open_packet(&buf, (size_t)len + 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->zone_header )
            pl->zone_header(&buf, OP_UPDATE_ZONE_PARTIAL_ENCLOSED, base_x, base_z,
                            level);
        else
        {
            rsprot_p1(&buf, base_x);
            rsprot_p1(&buf, base_z);
        }
    }
    rsprot_pdata(&buf, blob, (size_t)len);
    flush(player, &buf, OP_UPDATE_ZONE_PARTIAL_ENCLOSED, 2);
}

void
ToriRSServer_SendZoneEnclosed(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    const uint8_t* blob,
    int len)
{
    struct RsprotBuf buf;
    int base_z;
    int base_x = zone_base(player, zone_x, zone_z, &base_z);

    if( len <= 0 )
        return;
    open_packet(&buf, (size_t)len + 8);
    {
        const struct ToriRSServerWirePayload* pl = wire_payload(player);

        if( pl && pl->zone_header )
            pl->zone_header(&buf, OP_UPDATE_ZONE_PARTIAL_ENCLOSED, base_x, base_z,
                            level);
        else
        {
            rsprot_p1(&buf, base_x);
            rsprot_p1(&buf, base_z);
        }
    }
    rsprot_pdata(&buf, blob, (size_t)len);
    flush(player, &buf, OP_UPDATE_ZONE_PARTIAL_ENCLOSED, 2);
}

/*
 * Is `other` someone `player`'s client should be tracking?
 *
 * The 5-bit signed deltas a new-player record carries reach -16..15, so the add
 * radius cannot exceed 15 tiles — beyond that the coordinate wraps and the
 * player appears on the wrong side of the observer. Removal uses the same
 * radius, so a player walking out is dropped rather than smeared against the
 * edge of the range.
 */
static int
player_in_view(
    const struct ToriRSServerPlayer* player,
    const struct ToriRSServerPlayer* other)
{
    int dx;
    int dz;

    if( !other->active || other == player || other->obs_level != player->obs_level )
        return 0;
    /* A player mid-handshake has no ciphers and no position worth reporting;
     * `place_dirty` is set by ToriRSServer_WorldPlayerInit, so the first tick after
     * login is the first tick they can be seen on. */
    if( !other->world )
        return 0;
    /*
     * Observation coordinates, not feet (docs/archive/2026-08/SAILING_PLAN.md S2.4). For
     * everyone not on a vessel deck `obs_*` IS x/z/level, so a world with no
     * vessels asks exactly the question this function always asked; for a deck
     * player it is their tile projected back into root-world coordinates,
     * which is the only frame a shore observer and a deck player share.
     */
    dx = other->obs_x - player->obs_x;
    dz = other->obs_z - player->obs_z;
    return dx >= -TORIRSSERVER_PLAYER_VIEW_TILES && dx <= TORIRSSERVER_PLAYER_VIEW_TILES &&
           dz >= -TORIRSSERVER_PLAYER_VIEW_TILES && dz <= TORIRSSERVER_PLAYER_VIEW_TILES;
}

/*
 * The same question, asked from outside this file.
 *
 * A wrapper rather than a copy, deliberately: the world selftest's cross-world
 * rows exist to prove that the admission test reads OBSERVATION coordinates,
 * and a test carrying its own +/-15 box would keep passing after the encoder
 * stopped doing so.
 */
int
ToriRSServer_PlayerObservable(
    const struct ToriRSServerPlayer* observer,
    const struct ToriRSServerPlayer* other)
{
    assert(observer);
    assert(other);
    return player_in_view(observer, other);
}

/*
 * PLAYER_INFO: the local player, then everyone else this client can see.
 *
 * Three sections, in this order, and the client's reader depends on all three
 * being present even when empty:
 *
 *   1. the local player's movement (op 3 here means *teleport*, not remove);
 *   2. an 8-bit count and then that many *already-tracked* players, in the
 *      order this client last saw them — op 3 here means remove;
 *   3. players entering view, each an 11-bit pid + two 5-bit deltas, closed by
 *      the 2047 terminator.
 *
 * Then, byte-aligned, one extended block per entity that asked for one — **in
 * the order the bit section queued them**, which is why `queued[]` exists rather
 * than the encoder walking the tracked list a second time. Getting that order
 * wrong does not drop a field, it applies one player's appearance to another.
 *
 * The tracked list is rebuilt into `kept[]` as it is written and swapped in at
 * the end, because a player removed in section 2 must not be counted into the
 * order section 3 and the extended blocks index against.
 */
/**
 * The splat one viewer is sent for one of `subject`'s hitmarks: the
 * `hitmark_bar` pair when the hit carries one (the victim its own type, every
 * other viewer `other_type`), else the ordinary per-viewer promotion.
 */
static int
player_hit_type_for_viewer(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* viewer,
    const struct ToriRSServerPlayer* subject,
    int index)
{
    const struct ToriRSServerHitmark* hit = &subject->hitmarks[index];

    if( hit->other_type > 0 )
        return viewer == subject ? hit->type : hit->other_type;
    return ToriRSServer_HitsplatForViewer(srv, viewer, hit->type, hit->damage, hit->dealer_slot,
                                          hit->max_hit);
}

static void
player_extended_v5(struct ToriRSServer* srv, struct ToriRSServerPlayer* viewer,
                   struct ToriRSServerPlayer* subject, enum RsprotGpiMove movement,
                   int movement_value, int appearance_len, int entering,
                   struct RsprotPlayerExt* output)
{
            struct RsprotPlayerExt ext;

            memset(&ext, 0, sizeof(ext));
            if( subject->masks & (TORIRSSERVER_PMASK_DAMAGE | TORIRSSERVER_PMASK_DAMAGE2) )
            {
                /*
                 * Promoted to the wrapper that carries THIS viewer's settings.
                 *
                 * Content names a family (`hitsplat_damage`); the cache carries
                 * a me/other pair and a max-hit wrapper over it, both keyed on
                 * All Settings varbits the client resolves at draw time. Sending
                 * the family leaf answers settings 5 and 279 "off" for every
                 * player, silently -- see ToriRSServer_HitsplatForViewer.
                 *
                 * The viewer here is the player being hit, which is the common
                 * case where the two differ: another player's damage on you is
                 * damage you did not deal, and that is exactly what setting 5
                 * tints.
                 */
                /* The mask is only ever set beside a queued hitmark. With
                 * none, `damage` / `damage_type` are the mirrors of whatever
                 * hit last landed, ticks ago -- a splat nobody dealt. */
                assert(subject->hitmark_count > 0);
                ext.has_hit = 1;
                ext.hit_type = player_hit_type_for_viewer(srv, viewer, subject, 0);
                ext.hit_value = subject->hitmarks[0].damage;
                ext.hit_delay = subject->hitmarks[0].delay;
                /* Splats two and onward of the same tick. The mirrors above are
                 * hitmarks[0]; everything the player took alongside it goes in
                 * the list rather than being dropped (struct ToriRSServerHitmark). */
                for( int i = 1; i < subject->hitmark_count && i <= 3; i++ )
                {
                    ext.hit_extra[ext.hit_extra_count].type =
                        player_hit_type_for_viewer(srv, viewer, subject, i);
                    ext.hit_extra[ext.hit_extra_count].value = subject->hitmarks[i].damage;
                    ext.hit_extra[ext.hit_extra_count].delay = subject->hitmarks[i].delay;
                    ext.hit_extra_count++;
                }
                /* The standard bar's configuration and width are content
                 * symbols, not an engine-side numeric convention.
                 *
                 * Duration 0: the bar IS the current fill. It used to say
                 * "start full, travel to the fill over 1 cycle", and the
                 * client draws the start fill on the cycle the block lands
                 * (elapsed 0 < duration 1) -- one full-bar frame per hit,
                 * which on a target hit every tick is a bar flickering
                 * between its value and full. See put_npc_extended_v5. */
                if( subject->bar_override_tick_plus1 == srv->tick + 1 )
                {
                    /* `hitmark_bar` named the bar and its fill outright: the
                     * resource it draws is not hitpoints (Wintertodt Warmth). */
                    ext.has_headbar = 1;
                    ext.headbar_type = subject->bar_override_type;
                    ext.headbar_duration = 0;
                    ext.headbar_start_delay = 0;
                    for( int i = 0; i < subject->hitmark_count; i++ )
                    {
                        if( subject->hitmarks[i].delay > ext.headbar_start_delay )
                            ext.headbar_start_delay = subject->hitmarks[i].delay;
                    }
                    ext.headbar_start_fill = subject->bar_override_fill;
                    ext.headbar_end_fill = ext.headbar_start_fill;
                }
                else if( subject->max_hitpoints > 0 && ToriRSServer_Ids()->healthbar_standard >= 0 )
                {
                    /* Players are size 1, so the standard bar is the whole of
                     * the size ladder for them -- but the WIDTH still comes
                     * from the record rather than from a constant, so the two
                     * halves of this block cannot drift apart the way the npc
                     * one did. */
                    int const width =
                        ToriRSServer_HealthbarWidth(ToriRSServer_Ids()->healthbar_standard);

                    ext.has_headbar = 1;
                    ext.headbar_type = ToriRSServer_Ids()->healthbar_standard;
                    ext.headbar_duration = 0;
                    /* The latest splat's delay, as the npc block does. */
                    ext.headbar_start_delay = 0;
                    for( int i = 0; i < subject->hitmark_count; i++ )
                    {
                        if( subject->hitmarks[i].delay > ext.headbar_start_delay )
                            ext.headbar_start_delay = subject->hitmarks[i].delay;
                    }
                    ext.headbar_start_fill =
                        ToriRSServer_HealthbarFill(subject->hitpoints, subject->max_hitpoints, width);
                    ext.headbar_end_fill = ext.headbar_start_fill;
                }
                /* A bar per splat, each at the hitpoints after it and on its
                 * splat's delay (`struct ToriRSServerHitmark` hp_after). */
                if( ext.has_headbar && subject->hitmark_count > 0 &&
                    ToriRSServer_Ids()->healthbar_standard >= 0 && subject->max_hitpoints > 0 )
                {
                    for( int i = 0; i < subject->hitmark_count && i < 4; i++ )
                    {
                        struct ToriRSServerHitmark const* hm = &subject->hitmarks[i];
                        int const type =
                            hm->bar_type >= 0 ? hm->bar_type : ToriRSServer_Ids()->healthbar_standard;
                        int const fill =
                            hm->bar_fill >= 0
                                ? hm->bar_fill
                                : ToriRSServer_HealthbarFill(hm->hp_after < 0 ? 0 : hm->hp_after,
                                                             subject->max_hitpoints,
                                                             ToriRSServer_HealthbarWidth(type));

                        if( i == 0 )
                        {
                            ext.headbar_type = type;
                            ext.headbar_duration = 0;
                            ext.headbar_start_delay = hm->delay;
                            ext.headbar_start_fill = fill;
                            ext.headbar_end_fill = fill;
                            continue;
                        }
                        ext.headbar_extra[ext.headbar_extra_count].type = type;
                        ext.headbar_extra[ext.headbar_extra_count].start_delay = hm->delay;
                        ext.headbar_extra[ext.headbar_extra_count].start_fill = fill;
                        ext.headbar_extra_count++;
                    }
                }
            }
            /* `p_headbar_clear`: the removal entry, unless a hit this tick
             * already sent a bar. */
            if( (subject->masks & TORIRSSERVER_PMASK_HEADBAR_CLEAR) && !ext.has_headbar )
            {
                ext.has_headbar = 1;
                ext.headbar_type = subject->headbar_clear_type;
                ext.headbar_duration = RSPROT_HEADBAR_REMOVE;
            }
            if( (subject->masks & TORIRSSERVER_PMASK_SEQUENCE) || (entering && subject->anim_id >= 0) )
            {
                ext.has_seq = 1;
                ext.seq_id = subject->anim_id;
                ext.seq_delay = subject->anim_delay;
            }
            if( subject->masks & TORIRSSERVER_PMASK_CHAT )
            {
                /* Straight across: the block holds the packed bytes the client
                 * sent, and the v5 writer's only difference from the classic
                 * one is that it emits them back to front. */
                ext.has_chat = 1;
                ext.chat_colour_effect = subject->chat_colour_effect;
                ext.chat_pattern = subject->chat_pattern;
                ext.chat_type = subject->chat_type;
                ext.chat_data = subject->chat_data;
                ext.chat_len = subject->chat_len;
            }
            if( subject->masks & TORIRSSERVER_PMASK_SPOTANIM )
            {
                /* Revision 239 carries this tick's graphics as an indexed list,
                 * one per slot (`spotanim_pl` is slot 0); the classic writer
                 * has the last one alone. Keeping this bridge here matters
                 * when ANIM and SPOTANIM_PL are set in the same tick: both
                 * masks must survive into one extended-info packet. */
                _Static_assert(RSPROT_PLAYER_SPOTANIM_MAX == TORIRSSERVER_NPC_SPOTANIM_MAX,
                               "one wire entry per server slot");
                assert(subject->spotanim_count > 0);
                ext.has_spotanim = 1;
                ext.spotanim_count = subject->spotanim_count;
                for( int i = 0; i < subject->spotanim_count; i++ )
                {
                    ext.spotanims[i].slot = subject->spotanims[i].slot;
                    ext.spotanims[i].id = subject->spotanims[i].id;
                    ext.spotanims[i].height_delay = subject->spotanims[i].height_delay;
                }
            }
            if( (subject->masks & TORIRSSERVER_PMASK_FACE_ANGLE) &&
                player_layout_has(viewer, RSPROT_PLAYER_INFO_B_FACING) )
            {
                /* `p_faceangle`: the FACING block's angle kind (deob
                 * class64.method1691 kind 2), which replaces whatever the
                 * client was facing. */
                rsprot_face_init(&ext.face);
                ext.face.kind = RSPROT_FACE_KIND_ANGLE;
                ext.face.angle = subject->face_angle;
                ext.face.instant = subject->face_angle_instant;
                ext.has_face = 1;
            }
            else
                ext.has_face = v5_face_from_classic(
                    &ext.face, viewer, subject->masks, TORIRSSERVER_PMASK_FACE_ENTITY,
                    TORIRSSERVER_PMASK_FACE_COORD, subject->face_entity, subject->face_x,
                    subject->face_z, 0);
            /*
             * The login's first update carries three blocks beyond the move
             * speed and appearance: NAME_EXTRAS (all three empty),
             * PLAYER_RESET value=0, and FACING with the way the player stands.
             * Every Jagex login has them (RSProx index 4378 rev 241, 4590 and
             * 4591 rev 242, [0]). Revision 239's writer has neither of the
             * first two blocks.
             */
            if( entering && viewer == subject &&
                player_layout_has(viewer, RSPROT_PLAYER_INFO_B_NAME_EXTRAS) &&
                player_layout_has(viewer, RSPROT_PLAYER_INFO_B_PLAYER_RESET) )
            {
                ext.has_name_extras = 1;
                ext.name_before = "";
                ext.name_after = "";
                ext.name_after_level = "";
                ext.has_player_reset = 1;
                ext.player_reset = 0;
                if( !ext.has_face )
                {
                    rsprot_face_init(&ext.face);
                    ext.face.kind = RSPROT_FACE_KIND_ANGLE;
                    ext.face.angle = subject->orientation;
                    ext.has_face = 1;
                }
            }
            /* A faced loc is its south-west tile and its footprint, not its
             * centre: RSProx 4428 [342] `coord=(3302, 3163, 3), sizex=3` for
             * the zip line at (3302,3163); 600 of 601 sized faces. face_x is
             * 2 * tile + size (ToriRSServer_CoordFine). */
            if( ext.has_face && ext.face.kind == RSPROT_FACE_KIND_LOC &&
                (subject->face_size_x > 1 || subject->face_size_z > 1) )
            {
                int const size_x = subject->face_size_x > 1 ? subject->face_size_x : 1;
                int const size_z = subject->face_size_z > 1 ? subject->face_size_z : 1;

                ext.face.x = (subject->face_x - size_x) / 2;
                ext.face.z = (subject->face_z - size_z) / 2;
                ext.face.size_x = size_x < 15 ? size_x : 15;
                ext.face.size_z = size_z < 15 ? size_z : 15;
            }
            if( (subject->masks & TORIRSSERVER_PMASK_TRANSPARENCY) &&
                player_layout_has(viewer, RSPROT_PLAYER_INFO_B_TRANSPARENCY) )
            {
                ext.has_transparency = 1;
                ext.transparency_start_cycle = subject->transparency_start_cycle;
                ext.transparency_end_cycle = subject->transparency_end_cycle;
                ext.transparency_from = subject->transparency_from;
                ext.transparency_to = subject->transparency_to;
                ext.transparency_use_start = subject->transparency_use_start;
            }
            {
                /*
                 * MOVE_SPEED is the player's own speed (the run orb), sent when
                 * it changes and to a viewer the player enters while running;
                 * TEMP_MOVE_SPEED is a step taken at ANOTHER speed. RSProx
                 * index 4378 (rev 241): `move_speed=run` at login, then [run]
                 * steps bare, a single tile while running `temp=walk` [3887],
                 * a teleport `temp=teleport` (127) [97].
                 *
                 * The opcode states geometry, not traversal: a two-step turn
                 * that ends one diagonal tile away is WALK geometry and is
                 * still a run (`move_count > 1`), and a one-tile step of a
                 * running player (a follower behind a walking npc) is a WALK
                 * traversal -- without the temp the client covers it at run
                 * speed in 15 cycles and halts for 15, every tick.
                 */
                int const perm = subject->move_speed_sent ? subject->move_speed_sent : 1;

                if( (subject->masks & TORIRSSERVER_PMASK_MOVE_SPEED) || (entering && perm != 1) )
                {
                    ext.has_move_speed = 1;
                    ext.move_speed = perm;
                }
                if( subject->tele_glide && movement == RSPROT_GPI_RUN )
                {
                    /* A short `p_teleport` the client should WALK: two tiles of
                     * geometry on the RUN opcode, traversed at walk speed
                     * (RSProx 4288 t409: 3951 -> 3949 with temp=walk). */
                    ext.has_temp_move_speed = 1;
                    ext.temp_move_speed = 1;
                }
                else if( subject->tele_glide && movement == RSPROT_GPI_WALK )
                {
                    /* One tile of `p_teleport` -- a crop picked by stepping onto
                     * it (~pickup_loc_floor) -- is a walk too. Jagex sends it on
                     * the WALK opcode with temp=walk while the player runs
                     * (RSProx 4503 [5852]: a potato, human_pickupfloor,
                     * move_speed=run, temp_move_speed=walk). A glide has no
                     * move_count, so the branch below never sees it, and
                     * without the temp the client covered the tile at the run
                     * orb's speed in the run animation. */
                    if( perm != 1 )
                    {
                        ext.has_temp_move_speed = 1;
                        ext.temp_move_speed = 1;
                    }
                }
                else if( movement == RSPROT_GPI_TELEPORT )
                {
                    ext.has_temp_move_speed = 1;
                    ext.temp_move_speed = 127;
                }
                else if( subject->move_count > 0 )
                {
                    int const step = subject->running && subject->move_count > 1 ? 2 : 1;

                    if( step != perm )
                    {
                        ext.has_temp_move_speed = 1;
                        ext.temp_move_speed = step;
                    }
                }
            }
            if( subject->masks & TORIRSSERVER_PMASK_TINT )
            {
                ext.has_tint = 1;
                ext.tint_start_cycle = subject->tint_start_cycle;
                ext.tint_end_cycle = subject->tint_end_cycle;
                ext.tint_hue = subject->tint_hue;
                ext.tint_saturation = subject->tint_saturation;
                ext.tint_lightness = subject->tint_lightness;
                ext.tint_weight = subject->tint_weight;
            }
            if( subject->masks & TORIRSSERVER_PMASK_EXACT_MOVE )
            {
                ext.has_exact_move = 1;
                ext.exact_start_x = subject->exact_start_x - subject->x;
                ext.exact_start_z = subject->exact_start_z - subject->z;
                ext.exact_end_x = subject->exact_end_x - subject->x;
                ext.exact_end_z = subject->exact_end_z - subject->z;
                ext.exact_start_cycle = subject->exact_start_cycle;
                ext.exact_end_cycle = subject->exact_end_cycle;
                ext.exact_facing = subject->exact_yaw >= 0 ? subject->exact_yaw
                                                           : exact_move_yaw(subject->exact_direction);
            }
            /* The player's half of TORIRSSERVER_EXT_DEBUG. The npc writer has had
             * one since it was written; without the pair, "the animation did
             * not play" cannot be split into "the server never set the mask"
             * and "the client dropped the block". */
            static int ext_debug = -1;
            if( ext_debug < 0 )
                ext_debug = getenv("TORIRSSERVER_EXT_DEBUG") != NULL;
            if( ext_debug )
                fprintf(stderr,
                        "ext player: masks=0x%x movement=%d/%d speed=%d hit=%d/%d "
                        "seq=%d/%d spotanim=%d/%d face=%d appearance=%d exactmove=%d "
                        "(%d,%d)->(%d,%d) %d..%d yaw=%d\n",
                        subject->masks, movement, movement_value,
                        ext.has_temp_move_speed ? ext.temp_move_speed : -1, ext.hit_type,
                        ext.hit_value, ext.seq_id, ext.seq_delay,
                        ext.has_spotanim ? ext.spotanims[0].id : -1,
                        ext.has_spotanim ? ext.spotanims[0].slot : -1, ext.has_face,
                        appearance_len, ext.has_exact_move, ext.exact_start_x,
                        ext.exact_start_z, ext.exact_end_x, ext.exact_end_z,
                        ext.exact_start_cycle, ext.exact_end_cycle, ext.exact_facing);
    *output = ext;
}

static int32_t
player_coord_v5(int level, int x, int z)
{
    return (int32_t)(((level & 3) << 28) | ((x & 16383) << 14) | (z & 16383));
}

static void
player_world_v5(struct ToriRSServer* srv, struct ToriRSServerPlayer* viewer,
                struct RsprotBuf* buf, enum RsprotGpiMove local_movement,
                int local_value, const uint8_t* local_appearance, int local_appearance_len,
                const struct RsprotPlayerExt* local_ext)
{
    /* Scratch for one viewer's packet, static rather than on the stack: at a
     * 2000-player cap the appearances alone are 1 MB. The encoder is never
     * re-entered (one viewer at a time, from phase 10). */
    static struct RsprotPlayerUpdate updates[TORIRSSERVER_PLAYER_MAX];
    static struct RsprotPlayerExt extensions[TORIRSSERVER_PLAYER_MAX];
    static uint8_t appearances[TORIRSSERVER_PLAYER_MAX][512];
    int count = 0;
    int local_index = ToriRSServer_WirePlayerIndex(viewer->pid);
    if( !viewer->v5_gpi.initialized )
    {
        rsprot_player_info_writer_init(&viewer->v5_gpi, local_index,
            player_coord_v5(viewer->v5_last_level, viewer->v5_last_x, viewer->v5_last_z));
        /* Direct encoder tests may start after a previously seeded local-only
         * stream. Real logins initialize this state alongside the wire init. */
        if( viewer->v5_playerinfo_sent )
            for( int i = 1; i < RSPROT_INFO_PLAYER_SLOTS; ++i )
                if( i != local_index ) viewer->v5_gpi.inactive[i] = 1;
    }
    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; ++pid )
    {
        struct ToriRSServerPlayer* subject = pid == viewer->pid ? viewer : &srv->players[pid];
        if( !subject->active || subject->world != srv ) continue;
        int index = ToriRSServer_WirePlayerIndex(pid);
        struct RsprotPlayerUpdate* update = &updates[count];
        memset(update, 0, sizeof(*update));
        update->index = index;
        update->visible = subject == viewer || player_in_view(viewer, subject);
        /* Visibility and unseen coarse positions use the common root frame.
         * A visible actor retains its authoritative coordinate space: deck
         * staging coordinates let every client home the passenger to the
         * published view, exactly as it already does for its local player. */
        update->coord = update->visible ? player_coord_v5(subject->level,subject->x,subject->z)
            : player_coord_v5(subject->obs_level,subject->obs_x,subject->obs_z);
        if( subject == viewer )
        {
            update->movement = local_movement;
            update->movement_value = local_value;
            update->appearance = local_appearance;
            update->appearance_len = local_appearance_len;
            update->ext = local_ext;
        }
        else if( update->visible )
        {
            int entering = !viewer->v5_gpi.high[index] ||
                viewer->v5_player_generation[pid] != subject->login_generation;
            struct RsprotBuf ap;
            rsprot_buf_wrap(&ap, appearances[count], sizeof(appearances[count]));
            if( entering || (subject->masks & TORIRSSERVER_PMASK_APPEARANCE) )
                put_appearance_v5(&ap, subject, (enum AppearanceEncoding)wire_for(viewer)->appearance);
            update->appearance = appearances[count];
            update->appearance_len = (int)ap.wpos;
            uint32_t old = (uint32_t)viewer->v5_gpi.coord[index];
            int dx = subject->x - (int)((old >> 14) & 16383);
            int dz = subject->z - (int)(old & 16383);
            int dl = subject->level - (int)((old >> 28) & 3);
            int glide = subject->tele_glide && dl == 0 && dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2;
            if( !entering && !dl && (!subject->place_dirty || glide) &&
                dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1 )
            {
                if( dx || dz )
                {
                    update->movement = RSPROT_GPI_WALK;
                    update->movement_value = ToriRSServer_StepDirection(dx, -dz);
                }
            }
            else if( !entering && !dl && (!subject->place_dirty || glide) &&
                     dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2 )
            {
                static const int run[5][5] = {{0,1,2,3,4},{5,-1,-1,-1,6},
                    {7,-1,-1,-1,8},{9,-1,-1,-1,10},{11,12,13,14,15}};
                update->movement = RSPROT_GPI_RUN;
                update->movement_value = run[dz + 2][dx + 2];
            }
            else if( entering || dl || dx || dz )
            {
                update->movement = RSPROT_GPI_TELEPORT;
                update->movement_value = player_coord_v5(dl, dx, dz);
            }
            /* else: placed on the tile this viewer already has -- no move. */
            player_extended_v5(srv, viewer, subject, update->movement, update->movement_value,
                               update->appearance_len, entering, &extensions[count]);
            update->ext = &extensions[count];
            viewer->v5_player_generation[pid] = subject->login_generation;
        }
        count++;
    }
    /* The GPI sections are the same at every v5 revision; the extended-info
     * tail behind them is the revision's own (wire/osrs<N>/osrs<N>_player_info.c). */
    {
        struct ToriRSServer* srv = viewer->world;
        const struct ToriRSServerWire* wire =
            (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();

        assert(wire->payload);
        assert(wire->payload->player_info);
        wire->payload->player_info(buf, &viewer->v5_gpi, updates, count);
    }
    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; ++pid )
    {
        if( viewer->v5_gpi.high[ToriRSServer_WirePlayerIndex(pid)] )
            ToriRSServer_PidSetAdd(&viewer->player_tracked, pid);
        else
            ToriRSServer_PidSetRemove(&viewer->player_tracked, pid);
    }
}

void
ToriRSServer_SendPlayerInfo(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    /* This player's own window origin — the scene their client holds. */
    int local_x = player->x - ToriRSServer_SceneOrigin(player->zone_x);
    int local_z = player->z - ToriRSServer_SceneOrigin(player->zone_z);
    int extended = (player->masks & TORIRSSERVER_PMASK_CLASSIC) != 0;
    /* Who gets an extended block, in bit-section order. `player` itself is
     * spelled as its own pointer rather than as a pid, because the local player
     * is 2047 to itself and 2047 is not a pool slot. */
    struct ToriRSServerPlayer* queued[TORIRSSERVER_PLAYER_MAX + 1];
    int queued_new[TORIRSSERVER_PLAYER_MAX + 1];
    int queued_count = 0;
    int kept[TORIRSSERVER_TRACKED_PLAYER_MAX];
    uint32_t kept_generation[TORIRSSERVER_TRACKED_PLAYER_MAX];
    int nearby[TORIRSSERVER_PLAYER_MAX];
    int nearby_count;
    int kept_count = 0;
    int const os1 = wire_is_os1(player);

    open_packet(&buf, 4096);

    /*
     * Revision 239 is a different CODEC here, not a different field order, so
     * it forks before a single bit is written rather than branching per field.
     *
     * Its per-observer GPI state handles all visible players in four sections.
     * Local coordinates remain deck-relative when aboard; other players use
     * their root projections so shore and deck observers share a view test.
     * This cannot fall through to the incompatible classic stream below.
     */
    if( wire_is_v5(player) )
    {
        uint8_t appearance[512];
        struct RsprotBuf ap;
        int32_t coord;
        enum RsprotGpiMove movement = RSPROT_GPI_NOMOVE;
        int32_t movement_value = 0;

        /*
         * The appearance goes out once, on the tick after the init block, and
         * then only when it changes. Re-sending it every tick is not merely
         * wasteful: it forces the extended-info bit on, which keeps the player
         * out of the skip path above and makes every tick an update.
         */
        rsprot_buf_wrap(&ap, appearance, sizeof(appearance));
        if( !player->v5_playerinfo_sent || (player->masks & TORIRSSERVER_PMASK_APPEARANCE) )
            put_appearance_v5(&ap, player, (enum AppearanceEncoding)wire_for(player)->appearance);

        /*
         * A DELTA against what this client was last told, which the init block
         * seeded with the absolute position. Zero while standing still.
         *
         * The 30-bit field is added to the client's own copy, so sending the
         * absolute coord here moves the player by their whole world position
         * every tick — a world that builds correctly and goes black seconds
         * later as they leave the loaded scene, with no packet malformed.
         */
        coord = (int32_t)((((player->level - player->v5_last_level) & 0x3) << 28) |
                          (((player->x - player->v5_last_x) & 0x3fff) << 14) |
                          ((player->z - player->v5_last_z) & 0x3fff));

        /*
         * PLAYER_INFO v5 has dedicated walk/run opcodes.  Sending every delta
         * as TELEPORT kept coordinates correct but told the golden client the
         * player had jumped, so it never selected walkanim/runanim.
         *
         * Its 3-bit direction table has south first, while this server's
         * World_CoordStep table has north first.  Derive from the measured
         * coordinate delta so the conversion is explicit.  The 4-bit run
         * table is the outer ring of a 5x5 square, exactly as class109's
         * authoritative decoder spells it.
         *
         * A two-step turn can finish one diagonal tile away (for example east
         * then north).  That displacement is representable by WALK, not RUN;
         * WALK carries its geometry while TEMP_MOVE_SPEED below independently
         * preserves RUN traversal and triggers the client's local repath.
         */
        {
            int dx = player->x - player->v5_last_x;
            int dz = player->z - player->v5_last_z;
            /*
             * A short `p_teleport` is a placement the client should *walk*.
             * v5 has no jump bit to lower — its opcode 3 IS the jump — so the
             * glide is expressed by declining to use it and letting the delta
             * fall through to WALK/RUN below, which is what those opcodes are
             * for. `tele_glide` already bounds the move to two tiles on one
             * plane; the delta is re-tested because it is measured against
             * what this client was last told, not against where the op found
             * the player. See `tele_glide`.
             */
            int glide = player->tele_glide && player->level == player->v5_last_level &&
                        dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2 && (dx != 0 || dz != 0);

            /* A placement onto the tile the client already has (the login's,
             * a p_telejump to where the player stands) moves nothing: Jagex
             * sends the player idle there (RSProx index 4378 [0]: `[idle]`
             * with the login's appearance), not a TELEPORT to itself. */
            if( !glide && (player->place_dirty || player->level != player->v5_last_level) &&
                (dx != 0 || dz != 0 || player->level != player->v5_last_level) )
            {
                movement = RSPROT_GPI_TELEPORT;
                movement_value = coord;
            }
            else if( dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1 &&
                     (dx != 0 || dz != 0) )
            {
                movement = RSPROT_GPI_WALK;
                movement_value = ToriRSServer_StepDirection(dx, -dz);
            }
            else if( dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2 &&
                     (dx == -2 || dx == 2 || dz == -2 || dz == 2) )
            {
                static const int k_run_dir[5][5] = {
                    { 0, 1, 2, 3, 4 },
                    { 5, -1, -1, -1, 6 },
                    { 7, -1, -1, -1, 8 },
                    { 9, -1, -1, -1, 10 },
                    { 11, 12, 13, 14, 15 },
                };

                movement = RSPROT_GPI_RUN;
                movement_value = k_run_dir[dz + 2][dx + 2];
            }
            else if( dx != 0 || dz != 0 )
            {
                movement = RSPROT_GPI_TELEPORT;
                movement_value = coord;
            }
        }
        /*
         * The rest of the local player's extended info, from the same masks the
         * classic writer reads. Hitsplats and animations were absent here while
         * the npc side had them, which reads as "npcs take damage and the player
         * does not" -- the packets were fine, the block was simply never built.
         */
        {
            struct RsprotPlayerExt ext;
            player_extended_v5(srv, player, player, movement, movement_value,
                               (int)ap.wpos, !player->v5_playerinfo_sent, &ext);
            player_world_v5(srv, player, &buf, movement, movement_value, appearance,
                            (int)ap.wpos, &ext);
        }
        player->v5_playerinfo_sent = 1;
        player->v5_last_x = player->x;
        player->v5_last_z = player->z;
        player->v5_last_level = player->level;
        flush(player, &buf, OP_PLAYER_INFO, 2);
        return;
    }

    rsprot_buf_bit_begin(&buf);

    /* --- local player --- */
    if( player->place_dirty )
    {
        /* Move op 3 on the local player is an absolute placement, not the
         * "remove" it means for a tracked player. */
        rsprot_pbits(&buf, 1, 1);
        rsprot_pbits(&buf, 2, 3);
        rsprot_pbits(&buf, 2, player->level);
        rsprot_pbits(&buf, 7, local_x & 0x7f);
        if( os1 )
        {
            /* Revision 1 reads the extended bit between x and z, and the
             * jump bit last (Client.getPlayerPosLocal). */
            rsprot_pbits(&buf, 1, extended);
            rsprot_pbits(&buf, 7, local_z & 0x7f);
            rsprot_pbits(&buf, 1, player->tele_glide ? 0 : 1);
        }
        else
        {
            rsprot_pbits(&buf, 7, local_z & 0x7f);
            /* jump: snap rather than glide. Cleared for a short `p_teleport` —
             * see `tele_glide`. The client already reads this: op-3 with the bit
             * down and a delta inside the scene pushes a walk step
             * (`World_EntityPathingJump`), so the player walks off the tile. */
            rsprot_pbits(&buf, 1, player->tele_glide ? 0 : 1);
            rsprot_pbits(&buf, 1, extended);
        }
    }
    else if( player->move_count == 2 )
    {
        rsprot_pbits(&buf, 1, 1);
        rsprot_pbits(&buf, 2, 2);
        rsprot_pbits(&buf, 3, player->move_dirs[0]);
        rsprot_pbits(&buf, 3, player->move_dirs[1]);
        rsprot_pbits(&buf, 1, extended);
    }
    else if( player->move_count == 1 )
    {
        rsprot_pbits(&buf, 1, 1);
        rsprot_pbits(&buf, 2, 1);
        rsprot_pbits(&buf, 3, player->move_dirs[0]);
        rsprot_pbits(&buf, 1, extended);
    }
    else if( extended )
    {
        rsprot_pbits(&buf, 1, 1);
        rsprot_pbits(&buf, 2, 0); /* stationary, extended info follows */
    }
    else
    {
        rsprot_pbits(&buf, 1, 0); /* nothing to say about the local player */
    }

    if( extended )
    {
        queued_new[queued_count] = 0;
        queued[queued_count++] = player;
    }

    /* --- players this client is already tracking --- */
    rsprot_pbits(&buf, 8, player->tracked_player_count);
    for( int i = 0; i < player->tracked_player_count; i++ )
    {
        int pid = player->tracked_players[i];
        struct ToriRSServerPlayer* other = &srv->players[pid];
        int other_extended;
        /*
         * A short `p_teleport` is not a teleport as far as this section is
         * concerned — it is one or two steps, and steps are the one thing the
         * section CAN say. Taking that branch is what keeps the observer's copy
         * of the entity alive across the move; without it the pair below drops
         * and respawns them, and a respawn snaps.
         *
         * `move_count` decides between them rather than being merged with them:
         * a player who both walked and teleported this tick has a route the
         * steps already describe, and appending the glide would move them
         * twice. The remove/re-add is the honest answer there.
         */
        int glide_steps = other->place_dirty && other->tele_glide &&
                                  other->move_count == 0
                              ? other->tele_glide_step_count
                              : 0;
        int const* step_dirs = glide_steps ? other->tele_glide_steps : other->move_dirs;
        int step_count = glide_steps ? glide_steps : other->move_count;

        /*
         * `place_dirty` past that is a real teleport, and the tracked section
         * has no way to express one: its four movement ops are "nothing", one
         * step, two steps, and remove. So a teleport *is* a remove — and the
         * entering-view loop below re-adds them, in the same packet, at their
         * new tile. The client's reader handles the pair in order, so the
         * entity is dropped and respawned inside one tick.
         *
         * Without this, the observer's copy of a player who teleported stays
         * where they were until they take a step, and then walks there from the
         * wrong place. The local player has op 3 to itself precisely because
         * this section cannot lend it one.
         */
        /*
         * The generation term catches a pid `ToriRSServer_WorldAddPlayer` handed
         * to a different login since this list was last written (a logout and
         * a new connection's login, both drained between the same two ticks —
         * see `ToriRSServer_WorldPlayerFree`). Without it this branch cannot
         * tell "still the player I was tracking" from "someone else logged
         * into this pid" and reads the new occupant as an ordinary
         * continuation of the old one.
         */
        /*
         * `obs_jumped` is plan risk R1's answer. This section describes a
         * tracked player as WALK STEPS, so the client's copy advances by the
         * steps sent and by nothing else — a boat carrying a standing player,
         * a boarding, a disembark and a plane change all move the observed
         * position with no step to describe it. Every one of them is funnelled
         * into the one thing the section CAN say: remove here, and the
         * entering-view loop below re-adds at the projected tile in the same
         * packet, exactly as a teleport's `place_dirty` does. The v5 delta
         * state stays coherent because a projected jump is never encoded as a
         * step.
         */
        if( (other->place_dirty && !glide_steps) || other->obs_jumped ||
            !player_in_view(player, other) ||
            other->login_generation != player->tracked_player_generation[i] )
        {
            /* Op 3 on a tracked player is "remove". It is the one op that does
             * not keep the slot, so it must not go into `kept`. */
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 3);
            ToriRSServer_PidSetRemove(&player->player_tracked, pid);
            continue;
        }

        kept_generation[kept_count] = other->login_generation;
        kept[kept_count++] = pid;
        other_extended = (other->masks & TORIRSSERVER_PMASK_CLASSIC) != 0;
        if( step_count == 2 )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 2);
            rsprot_pbits(&buf, 3, step_dirs[0]);
            rsprot_pbits(&buf, 3, step_dirs[1]);
            rsprot_pbits(&buf, 1, other_extended);
        }
        else if( step_count == 1 )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 1);
            rsprot_pbits(&buf, 3, step_dirs[0]);
            rsprot_pbits(&buf, 1, other_extended);
        }
        else if( other_extended )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 0);
        }
        else
        {
            rsprot_pbits(&buf, 1, 0);
        }
        if( other_extended )
        {
            queued_new[queued_count] = 0;
            queued[queued_count++] = other;
        }
    }

    /*
     * --- players entering view ---
     *
     * A new record is unconditionally followed by an extended block carrying the
     * appearance: the client spawns a default-looking body on the pid alone and
     * has nothing else to replace it with.
     */
    /*
     * The player's OWN zones, from the ZoneMap — not a walk of `srv->players`.
     *
     * The flat scan was affordable (TORIRSSERVER_PLAYER_MAX is 8) and asked the
     * wrong question: `player_in_view` is a raw tile box, and near the build
     * area's edge a tile box reaches outside the region this client has a scene
     * for. `player_in_view` still decides — it also carries the level and
     * liveness tests — but it now decides over candidates that are, by
     * construction, in a zone this client holds.
     */
    nearby_count = ToriRSServer_PlayerzonemapPlayers(player, TORIRSSERVER_PLAYER_VIEW_TILES, nearby,
                                        TORIRSSERVER_PLAYER_MAX);
    /*
     * Cross-world candidates (docs/archive/2026-08/SAILING_PLAN.md S2.4).
     *
     * The zonemap is keyed on where a player's FEET are, and a deck player's
     * feet are hundreds of squares away in the map-instance pool — so the
     * zonemap can never offer one to a shore observer, however close the boat
     * has sailed. Anyone carrying a projection offset is appended here
     * instead; `player_in_view` still decides, over observation coordinates.
     *
     * A flat scan rather than a second index because it only runs when a hull
     * is actually carrying someone, and TORIRSSERVER_PLAYER_MAX bounds it.
     */
    for( int pid = 0; pid < srv->player_count && nearby_count < TORIRSSERVER_PLAYER_MAX; pid++ )
    {
        struct ToriRSServerPlayer* other = &srv->players[pid];
        int already = 0;

        if( !other->active || other == player )
            continue;
        if( other->obs_off_x == 0 && other->obs_off_z == 0 && other->obs_off_level == 0 )
            continue;
        for( int i = 0; i < nearby_count && !already; i++ )
            if( nearby[i] == pid )
                already = 1;
        if( !already )
            nearby[nearby_count++] = pid;
    }
    for( int i = 0; i < nearby_count; i++ )
    {
        int pid = nearby[i];
        struct ToriRSServerPlayer* other = &srv->players[pid];
        int dx;
        int dz;

        if( pid < 0 || pid >= srv->player_count )
            continue;
        if( ToriRSServer_PidSetHas(&player->player_tracked, pid) || !player_in_view(player, other) )
            continue;
        /* The list's count is 8 bits on the wire. A crowd past that waits:
         * the next PLAYER_INFO adds whoever still fits, as the reference's
         * local-player cap does. */
        if( kept_count >= TORIRSSERVER_TRACKED_PLAYER_MAX )
            break;

        /* Both sides projected, so the pair is described in one frame. A
         * deck player enters a shore observer's list at the root tile the
         * hull is carrying them over, not at their pool coordinate. */
        dx = other->obs_x - player->obs_x;
        dz = other->obs_z - player->obs_z;
        if( os1 )
        {
            /* Revision 1's add (Client.getPlayerPosNewVis): the client index
             * (pool pid + 1, as the login reply named the local player), dz,
             * a 3-bit facing, dx, jump, extended. */
            rsprot_pbits(&buf, 11, ToriRSServer_WirePlayerIndex(pid));
            rsprot_pbits(&buf, 5, dz & 0x1f);
            rsprot_pbits(&buf, 3, os1_facing_from_yaw(other->orientation));
            rsprot_pbits(&buf, 5, dx & 0x1f);
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 1, 1);
        }
        else
        {
            rsprot_pbits(&buf, 11, pid);
            rsprot_pbits(&buf, 5, dx & 0x1f);
            rsprot_pbits(&buf, 5, dz & 0x1f);
            rsprot_pbits(&buf, 1, 1); /* jump: appear on the tile, do not glide to it */
            rsprot_pbits(&buf, 1, 1); /* extended info follows — the appearance */
        }

        queued_new[queued_count] = 1;
        queued[queued_count++] = other;
        ToriRSServer_PidSetAdd(&player->player_tracked, pid);
        kept_generation[kept_count] = other->login_generation;
        kept[kept_count++] = pid;
    }

    /* The terminator is not optional. Without it the client keeps reading
     * 11-bit ids out of whatever follows, which at best invents players and at
     * worst eats the extended-info section. */
    rsprot_pbits(&buf, 11, TORIRSSERVER_PLAYER_TERMINATOR);
    rsprot_buf_bit_end(&buf);

    /* --- extended info, byte aligned, in the order the bits queued it --- */
    for( int i = 0; i < queued_count; i++ )
    {
        if( os1 )
            put_player_extended_os1(&buf, player, queued[i], queued_new[i]);
        else
            put_player_extended(&buf, player, queued[i], queued_new[i]);
    }

    flush(player, &buf, OP_PLAYER_INFO, 2);

    /*
     * `place_dirty` is NOT cleared here. It used to be, and with one recipient
     * that was the same thing; with several it is not. Phase 10 encodes one
     * PLAYER_INFO per player, and a teleport has to be described in *all* of
     * them — the mover's own (as an absolute placement) and every observer's
     * (as a remove-and-re-add above). Clearing it inside the encoder means
     * whoever is encoded first consumes it and everyone after sees a player who
     * did not move. Phase 11 clears it, beside `masks`, for the same reason
     * `masks` is cleared there.
     */
    memcpy(player->tracked_players, kept, sizeof(int) * (size_t)kept_count);
    memcpy(
        player->tracked_player_generation,
        kept_generation,
        sizeof(uint32_t) * (size_t)kept_count);
    player->tracked_player_count = kept_count;
}

/* ------------------------------------------------------------------ */
/* NPC_INFO                                                            */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Revision 239 extended info                                          */
/* ------------------------------------------------------------------ */

/*
 * The npc extended-info block at revision 239.
 *
 * A DIFFERENT FLAG SPACE from the classic one-byte mask beside it, not a wider
 * version of it. The classic bits are 0x01 DAMAGE2, 0x02 ANIM, 0x04
 * FACE_ENTITY, ... in the client's own read order; at 239 the same eight
 * concepts are scattered across 26 bits with no relationship to those values,
 * and the ORDER the blocks are written in is a third thing again -- neither
 * ascending flag order nor the classic order. Both come from RSProt's
 * NpcAvatarExtendedInfoDesktopWriter, whose `convertFlags` exists precisely
 * because the server-side constants and the client's bits are different sets.
 *
 * Getting either wrong is quiet: the flag byte frames, the blocks are read in
 * whatever order the client wants them, and the npc plays some other npc's
 * animation or none.
 */
enum
{
    /* "another flag byte follows" -- one per additional byte, and they are
     * part of the flag, so they are set from the value rather than counted. */
    V5_NEXT_BYTE_1 = 0x40,
    V5_NEXT_BYTE_2 = 0x800,
    V5_NEXT_BYTE_3 = 0x200000,

    V5_NPC_TRANSFORMATION = 0x1,
    V5_NPC_SAY = 0x2,
    V5_NPC_FACING = 0x8,
    V5_NPC_SEQUENCE = 0x80,
    V5_NPC_TINTING = 0x100,
    V5_NPC_EXACT_MOVE = 0x200,
    V5_NPC_OPS = 0x1000,
    V5_NPC_LEVEL_CHANGE = 0x8000,
    V5_NPC_SPOTANIM = 0x40000,
    V5_NPC_HITMARKS = 0x80000,
    V5_NPC_HEADICON_CUSTOMISATION = 0x400000,
    V5_NPC_HEADBARS = 0x1000000,
    V5_NPC_BODY_CUSTOMISATION = 0x2000000,
};

/* Translate the mock's revision-230 facing latch to 239's one-block model.
 * The old FACE_COORD value is an absolute half-tile centre (2 * tile + 1);
 * Face.Loc wants absolute tile coordinates plus a footprint. */
static int
v5_face_from_classic(
    struct RsprotFace* face,
    struct ToriRSServerPlayer const* recipient,
    uint32_t classic,
    uint32_t entity_mask,
    uint32_t coord_mask,
    int face_entity,
    int face_x,
    int face_z,
    int force_latch)
{
    rsprot_face_init(face);

    /* A loc and an entity cannot coexist in a V5 Face block.  `reorient`
     * intentionally clears the entity and emits the loc in its completion
     * tick, so a coordinate wins when both legacy masks are present. */
    if( (classic & coord_mask) != 0 ||
        (force_latch && face_entity < 0 && (face_x != 0 || face_z != 0)) )
    {
        face->kind = RSPROT_FACE_KIND_LOC;
        face->x = face_x / 2;
        face->z = face_z / 2;
        return 1;
    }
    if( (classic & entity_mask) == 0 && !(force_latch && face_entity >= 0) )
        return 0;

    if( face_entity < 0 )
    {
        face->kind = RSPROT_FACE_KIND_RESET;
        return 1;
    }
    face->kind = RSPROT_FACE_KIND_ENTITY;
    if( face_entity >= TORIRSSERVER_FACE_PLAYER_BASE )
    {
        int const pool_pid = face_entity - TORIRSSERVER_FACE_PLAYER_BASE;

        face->entity_type = RSPROT_FACE_TARGET_PLAYER;
        /* Rev-239 NpcFaceEncoder writes the player's GPI index. The classic
         * latch stores the mock's pool pid, so it needs the same +1 mapping as
         * login and PLAYER_INFO. Sending pool pid 0 here names the unoccupied
         * client slot 0 while the local player lives at wire slot 1. */
        face->entity_index = ToriRSServer_WirePlayerIndex(pool_pid);
    }
    else
    {
        face->entity_type = RSPROT_FACE_TARGET_NPC;
        face->entity_index = ToriRSServer_FaceEntityForClient(recipient, face_entity);
    }
    return 1;
}


/* An npc's facing block this tick: an `npc_faceangle` turn if one was set
 * (`[facing] angle=`, e.g. Ocellus's quarter turns at the arena's middle,
 * RSProx 4301 [994..1018]), else the entity / coord / reset latch. */
static int
npc_face_block(
    struct RsprotFace* face,
    struct ToriRSServerPlayer const* recipient,
    const struct ToriRSServerNpc* npc,
    int force_latch)
{
    int has;

    if( npc->masks & TORIRSSERVER_NMASK_FACE_ANGLE )
    {
        rsprot_face_init(face);
        face->kind = RSPROT_FACE_KIND_ANGLE;
        face->angle = npc->face_angle;
        face->instant = npc->face_angle_instant;
        face->walk_mode = npc->face_walktype;
        return 1;
    }
    /* An add with no entity held and no facing masked this tick states what
     * the npc's facing latch says (`face_add_latch`), not `face_x`: an old
     * facesquare that a reset or an angle replaced must not come back. */
    if( force_latch && npc->face_entity < 0 &&
        (npc->masks & (TORIRSSERVER_NMASK_FACE_ENTITY | TORIRSSERVER_NMASK_FACE_COORD)) == 0 )
    {
        if( npc->face_add_latch == TORIRSSERVER_NPCFACEADD_NONE )
            return 0;
        if( npc->face_add_latch == TORIRSSERVER_NPCFACEADD_RESET )
        {
            rsprot_face_init(face);
            face->kind = RSPROT_FACE_KIND_RESET;
            face->walk_mode = npc->face_walktype;
            return 1;
        }
    }
    has = v5_face_from_classic(face, recipient, npc->masks, TORIRSSERVER_NMASK_FACE_ENTITY,
                               TORIRSSERVER_NMASK_FACE_COORD, npc->face_entity, npc->face_x,
                               npc->face_z, force_latch);
    face->walk_mode = npc->face_walktype;
    if( has && face->kind == RSPROT_FACE_KIND_LOC )
        face->instant = npc->face_coord_instant;
    if( has && face->kind == RSPROT_FACE_KIND_ENTITY )
        face->instant = npc->face_entity_instant;
    return has;
}

/* A facing block sent only because the npc entered view, for the tick log: the
 * per-tick rows there come from the masks, which an add never set, and an audit
 * reading `[facing]` per `[add]` would otherwise count none of what went out. */
static void
npc_ticklog_add_face(
    const struct RsprotFace* face,
    const struct ToriRSServerNpc* npc,
    int has_face,
    int added)
{
    if( !added || !has_face )
        return;
    if( npc->masks &
        (TORIRSSERVER_NMASK_FACE_ENTITY | TORIRSSERVER_NMASK_FACE_COORD | TORIRSSERVER_NMASK_FACE_ANGLE) )
        return;
    if( face->kind == RSPROT_FACE_KIND_RESET )
        ToriRSServer_TicklogNpcFaceAdd(npc, -1, -1);
    else if( face->kind == RSPROT_FACE_KIND_LOC )
        ToriRSServer_TicklogNpcFaceAdd(npc, face->x, face->z);
    else
        ToriRSServer_TicklogNpcFaceAdd(npc, -1, npc->face_entity);
}

/** The flag itself, plus the continuation bits its own width implies. */
static void
v5_put_extended_flag(struct RsprotBuf* buf, uint32_t flag)
{
    if( flag & 0xffffff00u )
        flag |= V5_NEXT_BYTE_1;
    if( flag & 0xffff0000u )
        flag |= V5_NEXT_BYTE_2;
    if( flag & 0xff000000u )
        flag |= V5_NEXT_BYTE_3;

    rsprot_p1(buf, (int32_t)(flag & 0xff));
    if( flag & V5_NEXT_BYTE_1 )
        rsprot_p1(buf, (int32_t)((flag >> 8) & 0xff));
    if( flag & V5_NEXT_BYTE_2 )
        rsprot_p1(buf, (int32_t)((flag >> 16) & 0xff));
    if( flag & V5_NEXT_BYTE_3 )
        rsprot_p1(buf, (int32_t)((flag >> 24) & 0xff));
}

static int
npc_add_requires_transformation(const struct ToriRSServerNpc* npc)
{
    return npc->type > TORIRSSERVER_NPC_TYPE_MAX;
}

/*
 * Every TRANSFORMATION block this process has written, for the selftest.
 *
 * A transformation is not a cosmetic field: the client answers one by
 * rebuilding the npc's model and re-applying the new type's `readyanim`, which
 * cancels whatever the npc was animating. So "a transformation nobody asked
 * for" is indistinguishable, in the game, from "this npc has no attack, defend
 * or death animation" — and it is invisible on the server, where the animation
 * was resolved, played and encoded correctly.
 *
 * A counter rather than a packet assertion because the bit section ahead of the
 * extended blocks is variable-width: reading the flag back out of a captured
 * NPC_INFO means reimplementing the client's reader inside the test. What the
 * test needs to know is only whether one was written at all.
 */
static long g_npc_transformation_writes;
/* Of those, the ones nothing asked for: a type latch forced for an npc whose id
 * the add record carries (npc_add_requires_transformation is the only reason to
 * force one). That is exactly the uninitialised-latch fault described above; an
 * npc above TORIRSSERVER_NPC_TYPE_MAX entering view, or a real npc_changetype,
 * is a transformation the client is owed. */
static long g_npc_transformation_unrequested;

long
ToriRSServer_EncodeNpcTransformationWrites(void)
{
    return g_npc_transformation_writes;
}

long
ToriRSServer_EncodeNpcTransformationUnrequested(void)
{
    return g_npc_transformation_unrequested;
}

/*
 * NPC_INFO carries only 14 type bits in its initial add. Revision 239 uses the
 * same-packet TRANSFORMATION block (client mask bit 0x1) to bootstrap a
 * 16-bit config id. The initial type is only a placeholder in that case.
 */
static int
npc_initial_wire_type(const struct ToriRSServerNpc* npc)
{
    /* Every npc a client is told about passes here first, and its type
     * (and so its later TRANSFORMATION) must be a client record. */
    TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, npc->type);
    return npc_add_requires_transformation(npc) ? 0 : npc->type;
}

/*
 * One npc's slot in an NPC_INFO packet's extended-info queue.
 *
 * A record per npc rather than one array per field. The parallel-array form is
 * what let a queue site fill `force_face` and leave `force_type` as whatever
 * the stack held; `npc_queue_push` takes every latch the record carries, so a
 * half-written entry no longer compiles. See
 * ToriRSServer_EncodeNpcTransformationWrites for what the omission cost.
 */
struct ToriRSServerNpcExtendedQueue
{
    int slot;
    /** Enter-view: re-emit the latched FACE_ENTITY the per-tick mask cleared. */
    int force_face;
    /** Enter-view with a config id wider than the add's 14 bits: re-state it
     *  as a TRANSFORMATION block in the same packet. */
    int force_type;
};

static void
npc_queue_push(
    struct ToriRSServerNpcExtendedQueue* queue,
    int* count,
    int slot,
    int force_face,
    int force_type)
{
    if( *count >= TORIRSSERVER_TRACKED_NPC_MAX )
        return;
    queue[*count].slot = slot;
    queue[*count].force_face = force_face;
    queue[*count].force_type = force_type;
    (*count)++;
}

/*
 * The healthbar config an npc's hits raise, or -1 for none.
 *
 * The record's own choice wins; `TORIRSSERVER_NPC_HEALTHBAR_UNSET` means it made
 * none, and the bar is chosen from the npc's SIZE — that substitution is here
 * rather than in the default because the id is a symbol and the defaults are
 * seeded before the pack files are resolved.
 *
 * SIZE PICKS THE BAR, and this is the whole of why a boss's bar is longer than
 * a goblin's. Near-Reality's `EntityHitBar.getType()`:
 *
 *     switch (getSize()) {
 *     case 4:            return 17;
 *     case 5:            return 18;
 *     case 6: case 7:    return 20;
 *     case 8: case 9:    return 22;
 *     default:           return 0;
 *     }
 *
 * and this cache agrees exactly: those four ids carry `standard_health_60`,
 * `_80`, `_120` and `_160`, with matching opcode 14. Every npc used to get the
 * standard 30-wide bar whatever its footprint, so Xarpus standing (size 5, and
 * therefore an 80-wide bar) drew the same stub as a chicken.
 *
 * Sizes 1..3 share the standard bar — the reference's `default`, not an
 * omission, which is why phase one's size-3 Xarpus is right at 30 and phase
 * two's size-5 form is not.
 */
static int
healthbar_for_size(int size)
{
    switch( size )
    {
    case 4:
        return ToriRSServer_Ids()->healthbar_size4;
    case 5:
        return ToriRSServer_Ids()->healthbar_size5;
    case 6:
    case 7:
        return ToriRSServer_Ids()->healthbar_size67;
    case 8:
    case 9:
        return ToriRSServer_Ids()->healthbar_size89;
    default:
        return ToriRSServer_Ids()->healthbar_standard;
    }
}

static int
npc_headbar_id(const struct ToriRSServerNpc* npc)
{
    const struct ToriRSServerNpcDef* def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();
    int id = def ? def->healthbar : TORIRSSERVER_NPC_HEALTHBAR_UNSET;

    return id == TORIRSSERVER_NPC_HEALTHBAR_UNSET ? healthbar_for_size(npc->size) : id;
}

int
ToriRSServer_HealthbarFill(int left, int span, int width)
{
    assert(span > 0);
    assert(width > 0);
    /*
     * `1 + left * (width - 1) / span`, and 0 only for an empty pool -- what
     * Jagex sends, read off RSProx (docs/rsprox-analysis/wintertodt): a
     * pyromancer on 6, 4, 2, 1 of 14 shows 13, 9, 5, 3 of 30, and every one
     * of 72 Warmth bars fits it, where the old `left * width / span` was one
     * short on all four pyromancer rows. It also keeps a living npc's bar from
     * ever reading empty (a crab on 1 of 75 is 1, not 0): Blert's plugin reads
     * hitpoints off this ratio and took an empty bar for a corpse.
     */
    if( left <= 0 )
        return 0;
    return 1 + (left * (width - 1)) / span;
}

static int npc_headbar_fill_at(const struct ToriRSServerNpc* npc, int hitpoints, int* width_out);

int
ToriRSServer_NpcHeadbarFill(const struct ToriRSServerNpc* npc, int* width_out)
{
    return npc_headbar_fill_at(npc, npc->hitpoints, width_out);
}

/* ToriRSServer_NpcHeadbarFill at a stated `hitpoints` (a splat's hp_after). */
static int
npc_headbar_fill_at(
    const struct ToriRSServerNpc* npc,
    int hitpoints,
    int* width_out)
{
    int headbar;
    int width;
    int span;
    int left;
    int fill;

    assert(npc);
    assert(width_out);
    *width_out = 0;
    headbar = npc_headbar_id(npc);
    if( headbar < 0 || npc->max_hitpoints <= 0 )
        return -1;
    width = ToriRSServer_HealthbarWidth(headbar);
    *width_out = width;
    span = npc->max_hitpoints - npc->headbar_reserve;
    if( span <= 0 )
        span = 1;
    left = hitpoints - npc->headbar_reserve;
    /* `headbar_inverted`: the bar is what has been taken, not what is left. */
    if( npc->def && npc->def->headbar_inverted )
        left = npc->max_hitpoints - hitpoints;
    if( left < 0 )
        left = 0;
    if( left > span )
        left = span;
    fill = ToriRSServer_HealthbarFill(left, span, width);
    return fill > width ? width : fill;
}

/*
 * Whether this npc's hits carry a splat, the other half of the pair above.
 *
 * `hitsplat=no` is scenery with hitpoints that must show a bar and not a
 * number — see the field's note in torirs_server_content.h. Both halves of the
 * choice now read off the record, so nothing here decides policy.
 */
static int
npc_shows_hitsplat(const struct ToriRSServerNpc* npc)
{
    const struct ToriRSServerNpcDef* def = npc->def ? npc->def : ToriRSServer_ContentNpcDefault();

    return def ? def->hitsplat : 1;
}

/*
 * The two persistent menu blocks, per observer. Sent when they changed this
 * tick, and to an observer the npc is being ADDED for (`added`, which is the
 * v5 streams' `force_face_latch`: 1 on an add and only there) whenever the
 * state is not what the client assumes of a fresh npc -- every op shown, the
 * type's own level. A corpse walked into view must not offer Attack.
 */
static int
npc_v5_sends_ops(const struct ToriRSServerNpc* npc, int added)
{
    return (npc->masks & TORIRSSERVER_NMASK_OPS) != 0 || (added && npc->ops_hidden != 0);
}

/* The two customisations persist like OPS: sent when they change, and to an
 * observer the npc enters view of while one is on. */
static int
npc_v5_sends_headicon(const struct ToriRSServerNpc* npc, int added)
{
    return (npc->masks & TORIRSSERVER_NMASK_HEADICON) != 0 || (added && npc->headicon_mask != 0);
}

static int
npc_v5_sends_body(const struct ToriRSServerNpc* npc, int added)
{
    return (npc->masks & TORIRSSERVER_NMASK_BODY) != 0 || (added && npc->body_model_set);
}

/* Rev 241's stance override persists the same way: sent when it changes (a
 * reset included), and to an observer the npc enters view of while held. */
static int
npc_v241_sends_bas(const struct ToriRSServerNpc* npc, int added)
{
    return (npc->masks & TORIRSSERVER_NMASK_BAS) != 0 ||
           (added && (npc->bas_ready_set || npc->bas_turn_set || npc->bas_walk_set));
}

static int
npc_v5_sends_level(const struct ToriRSServerNpc* npc, int added)
{
    const struct ToriRSServerNpcInfo* info;

    if( !npc->level_override_set )
        return 0;
    if( npc->masks & TORIRSSERVER_NMASK_LEVEL )
        return 1;
    if( !added )
        return 0;
    info = ToriRSServer_NpcInfoRecord(npc->type);
    return !info || info->combat_level != npc->level_override;
}

static void
put_npc_extended_v5(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerNpc* npc,
    int force_face_latch,
    int force_type_latch)
{
    uint32_t const classic = npc->masks;
    uint32_t flag = 0;
    int const hit = (classic & (TORIRSSERVER_NMASK_DAMAGE | TORIRSSERVER_NMASK_DAMAGE2)) != 0;
    struct RsprotFace face;
    int const has_face = npc_face_block(&face, recipient, npc, force_face_latch);
    npc_ticklog_add_face(&face, npc, has_face, force_face_latch);

    /*
     * The splat and the bar are two masks, and an npc may want the second
     * without the first (`hitsplat=no`). Read once, so the flag and the block
     * below cannot disagree — a flag set without its block shifts every block
     * after it by however many bytes the client then reads as this one.
     */
    int const splat = hit && npc_shows_hitsplat(npc);

    if( splat )
        flag |= V5_NPC_HITMARKS;
    if( getenv("TORIRSSERVER_SPLAT_DEBUG") && hit )
        fprintf(stderr, "  SPLAT npc type=%d dmg=%d type=%d hp=%d/%d\n", npc->type,
                npc->damage, npc->damage_type, npc->hitpoints, npc->max_hitpoints);
    /*
     * A headbar is the server's choice, not a side effect of the hit.
     *
     * The reference sends the headbar mask when it wants a bar and simply does
     * not when it does not — the two masks are unrelated and its hitsplat block
     * carries no health at all. Emitting one on every hit was this encoder's
     * own addition, and it is why an npc whose pool is not an overhead bar (a
     * boss with its own HUD, a marker that exists only to be drawn on) had one
     * anyway. `healthbar=null` on the record is that choice, spelled.
     */
    int const headbar = npc_headbar_id(npc);
    if( (hit || (classic & TORIRSSERVER_NMASK_HEADBAR)) && headbar >= 0 && npc->max_hitpoints > 0 )
        flag |= V5_NPC_HEADBARS;
    if( classic & TORIRSSERVER_NMASK_ANIM )
        flag |= V5_NPC_SEQUENCE;
    if( classic & TORIRSSERVER_NMASK_SAY )
        flag |= V5_NPC_SAY;
    if( classic & TORIRSSERVER_NMASK_SPOTANIM )
        flag |= V5_NPC_SPOTANIM;
    if( (classic & TORIRSSERVER_NMASK_CHANGE_TYPE) || force_type_latch )
        flag |= V5_NPC_TRANSFORMATION;
    if( has_face )
        flag |= V5_NPC_FACING;
    if( npc_v5_sends_ops(npc, force_face_latch) )
        flag |= V5_NPC_OPS;
    if( classic & TORIRSSERVER_NMASK_EXACT_MOVE )
        flag |= V5_NPC_EXACT_MOVE;
    if( classic & TORIRSSERVER_NMASK_TINT )
        flag |= V5_NPC_TINTING;
    if( npc_v5_sends_level(npc, force_face_latch) )
        flag |= V5_NPC_LEVEL_CHANGE;
    if( npc_v5_sends_headicon(npc, force_face_latch) )
        flag |= V5_NPC_HEADICON_CUSTOMISATION;
    if( npc_v5_sends_body(npc, force_face_latch) )
        flag |= V5_NPC_BODY_CUSTOMISATION;
    /* TORIRS_FACE_TRACE=1: every face an observer is sent for an npc, with
     * the server's own latch, for a boss whose turns a client does not
     * show (Verzik's web throws). */
    {
        static int face_trace = -1;
        if( face_trace < 0 )
            face_trace = getenv("TORIRS_FACE_TRACE") ? 1 : 0;
        if( face_trace && has_face )
            fprintf(stderr, "face: type=%d face_entity=%d face_xz=%d,%d to_pid=%d masks=0x%x\n", npc->type,
                    npc->face_entity, npc->face_x, npc->face_z, recipient->pid, classic);
    }

    if( getenv("TORIRSSERVER_EXT_DEBUG") )
        fprintf(stderr, "ext npc: classic=0x%x flag=0x%x hit=%d/%d seq=%d\n", classic, flag,
                npc->damage_type, npc->damage, npc->anim_id);
    v5_put_extended_flag(buf, flag);

    /*
     * Blocks in the writer's order, which is neither the flag order nor the
     * classic order: LEVEL_CHANGE, HEADICON_CUSTOMISATION, OPS, HITMARKS,
     * BODY_CUSTOMISATION, HEADBARS, SEQUENCE, SAY, SPOTANIM, TRANSFORMATION
     * (RSProt 239 NpcAvatarExtendedInfoDesktopWriter). The client reads them
     * in this sequence and nothing on the wire separates them, so a block out
     * of place is read as the next one.
     */
    if( flag & V5_NPC_LEVEL_CHANGE )
        rsprot_p4_4321(buf, npc->level_override); /* NpcCombatLevelChangeEncoder */
    if( flag & V5_NPC_HEADICON_CUSTOMISATION )
    {
        /* p1Alt3 slot mask, then per slot pSmart2or4null group and
         * pSmart1or2null index. Mask 0 is the reset: the type's icons. */
        rsprot_p1_sub128(buf, npc->headicon_mask);
        for( int slot = 0; slot < TORIRSSERVER_NPC_HEADICON_SLOTS; slot++ )
        {
            int group;

            if( !(npc->headicon_mask & (1 << slot)) )
                continue;
            group = npc->headicon_group[slot];
            if( group < 0x8000 - 1 )
                rsprot_p2_12(buf, group);
            else
                rsprot_p4_1234(buf, group | (int32_t)0x80000000);
            rsprot_psmart1or2(buf, npc->headicon_index[slot] + 1);
        }
    }
    if( flag & V5_NPC_OPS )
        rsprot_p1_neg(buf, 0x1f & ~npc->ops_hidden); /* NpcVisibleOpsEncoder: the SHOWN ops */
    if( splat )
    {
        /*
         * NpcHitmarkEncoder: p1Alt1 count, then per hit pSmart1or2 type, value,
         * delay, limit.
         *
         * The count is `npc->hitmark_count` and not the literal 1 it used to be.
         * That 1 was justified by "one hit per tick is all the classic mask
         * could express" — true of the mask, but the mask was the only thing
         * that could not: this block is a list, and the entity now keeps the
         * whole tick's worth (see struct ToriRSServerHitmark). Two attackers landing
         * together used to send one splat and the reporter saw hitsplats appear
         * "only sometimes".
         *
         * Guarded below 1 because `hit` is derived from the mask, and a mask set
         * without a hitmark would write a count of zero and then no quadruples —
         * legal, but it would spend a block to say nothing.
         */
        int hits = npc->hitmark_count > 0 ? npc->hitmark_count : 1;
        /*
         * Setting 182's loot-restriction icon, appended for THIS viewer only.
         *
         * It rides the hitmark list because that is what it is -- the cache's
         * one textless hitsplat record, drawn over the entity and lasting three
         * times as long as a splat (see ToriRSServer_HitsplatLootRestrictedIcon).
         * Riding an existing block also means it appears while the player is
         * attacking, which is exactly when the row says to warn them.
         *
         * Decided here rather than where the hit lands because it is one
         * viewer's: the same npc's list is written once per player watching, and
         * an icon added at the source would put a no-entry sign over the
         * creature for everybody in the fight.
         *
         * Counted BEFORE the count byte goes out. The block is a length-prefixed
         * list, so an extra quadruple written after a count that did not include
         * it is not a cosmetic error -- the client reads the next field as this
         * one and every block after it shifts.
         */
        int const icon_type =
            ToriRSServer_NpcLootIconWanted(recipient->world, npc, recipient)
                ? ToriRSServer_HitsplatLootRestrictedIcon()
                : -1;

        if( hits > TORIRSSERVER_HITMARK_MAX )
            hits = TORIRSSERVER_HITMARK_MAX;
        /* And the icon has to fit the client's four slots too: a fifth entry
         * has nowhere to be drawn, so it is dropped rather than displacing a
         * damage splat the player needs more. */
        int const icon = (icon_type >= 0 && hits < TORIRSSERVER_HITMARK_MAX) ? 1 : 0;

        rsprot_p1_add128(buf, hits + icon);
        for( int i = 0; i < hits; i++ )
        {
            /* `hitmark_count == 0` with the mask set can only come from a
             * writer that set the mask by hand; fall back to the mirror so it
             * still says what it used to. */
            int const damage = npc->hitmark_count > 0 ? npc->hitmarks[i].damage : npc->damage;
            int const stated =
                npc->hitmark_count > 0 ? npc->hitmarks[i].type : npc->damage_type;
            int const dealer =
                npc->hitmark_count > 0 ? npc->hitmarks[i].dealer_slot : -1;
            int const max_hit = npc->hitmark_count > 0 ? npc->hitmarks[i].max_hit : 0;
            /* Per RECIPIENT, which is the whole reason this cannot be decided
             * where the hit lands: one npc's splat list is encoded once per
             * player watching, and "was this my damage" is a fact about the
             * pair. See ToriRSServer_HitsplatForViewer. */
            int const damage_type =
                ToriRSServer_HitsplatForViewer(recipient->world, recipient, stated, damage, dealer,
                                               max_hit);

            rsprot_psmart1or2(buf, damage_type);
            rsprot_psmart1or2(buf, damage);
            /* Cycles the client holds it back: the rest of its projectile's
             * flight, 0 for a hit that is not riding one. */
            rsprot_psmart1or2(buf, npc->hitmark_count > 0 ? npc->hitmarks[i].delay : 0);
            /* Actor.method3560 only inserts the hitmark when this slot limit is
             * positive. Revision 239 actors retain four concurrent hitmarks. */
            rsprot_psmart1or2(buf, 4);
        }
        if( icon )
        {
            /* Value 0, and it draws no number: the record's `text=` is empty,
             * which is the property that identified it. */
            rsprot_psmart1or2(buf, icon_type);
            rsprot_psmart1or2(buf, 0);
            rsprot_psmart1or2(buf, 0);
            rsprot_psmart1or2(buf, 4);
            if( getenv("TORIRSSERVER_SPLAT_DEBUG") )
                fprintf(stderr, "  SPLAT noloot icon %d for %s over npc type %d\n", icon_type,
                        recipient->display_name, npc->type);
        }
    }
    if( flag & V5_NPC_EXACT_MOVE )
    {
        /* NpcExactMoveEncoder (RSProt 239): p1Alt3 dx1, p1 dz1, p1Alt1 dx2,
         * p1 dz2, p2Alt3 delay1, p2Alt2 delay2, p2Alt2 direction. Written
         * after the hitmarks and before the body block, the writer's order. */
        rsprot_p1_sub128(buf, npc->exact_dx1);
        rsprot_p1(buf, npc->exact_dz1);
        rsprot_p1_add128(buf, npc->exact_dx2);
        rsprot_p1(buf, npc->exact_dz2);
        rsprot_p2_21_add128(buf, npc->exact_delay1);
        rsprot_p2_12_add128(buf, npc->exact_delay2);
        rsprot_p2_12_add128(buf, npc->exact_direction);
    }
    if( flag & V5_NPC_BODY_CUSTOMISATION )
    {
        /* p1Alt2 flags: 1 resets to the type's models, 2 a model list
         * (p1Alt1 count, p4 each). */
        if( npc->body_model_set )
        {
            rsprot_p1_neg(buf, 2);
            rsprot_p1_add128(buf, 1);
            rsprot_p4_1234(buf, npc->body_model);
        }
        else
            rsprot_p1_neg(buf, 1);
    }
    if( flag & V5_NPC_HEADBARS )
    {
        /* The CHOSEN bar's width, not the standard one's: the client scales
         * the fill by the type's own opcode 14, so an 80-wide bar fed a
         * fraction of 30 would stop at 37% with the npc at full health. */
        int width = 0;
        int fill = ToriRSServer_NpcHeadbarFill(npc, &width);

        ToriRSServer_TicklogNpcHeadbar(npc, headbar, fill, width);

        /* Which bar an npc got, and why. The three inputs (type, footprint,
         * chosen record) and the two outputs (width, fill) on one line, because
         * "the bar is the wrong size" has five candidate causes and reading the
         * pixels tells you which only by elimination. Shares TORIRSSERVER_SPLAT_DEBUG
         * with the hitmark line above -- a headbar only ever rides one. */
        if( getenv("TORIRSSERVER_SPLAT_DEBUG") )
            fprintf(stderr,
                    "  HEADBAR npc type=%d size=%d -> healthbar=%d width=%d "
                    "fill=%d (hp %d/%d)\n",
                    npc->type, npc->size, headbar, width, fill, npc->hitpoints,
                    npc->max_hitpoints);

        /*
         * NpcHeadbarEncoder differs from the player only in the count and
         * target-fill byte transform -- alt2 and alt3 here against the
         * player's alt1 and alt2. See the matching decoder's V5 block.
         *
         * These two were the other way round until 2026-08-21, and the swap
         * was not survivable: the golden client reads the count as `0 - b`,
         * so a count of 1 written alt1 (0x81) came back as 127. It then read
         * 126 head bars that were not there, walked off the end of a 32-byte
         * NPC_INFO and threw `RuntimeException: 600,32` -- 600 bytes consumed
         * of a 32-byte packet -- the first time an npc took a hit in front of
         * a real client. Nothing here catches it, because the mock's own
         * decoder made the same swap and round-tripped happily; the authority
         * is the deob (`Statics.method10109`, `method13137`/`method13166`) and
         * RSProt's NpcHeadbarEncoder, and they agree with each other.
         */
        /*
         * Duration 0, so the block carries ONE fill and no target: the bar is
         * set to the current health rather than travelling to it. This wrote
         * duration 1 from a start fill of `width` until 2026-10-08, and the
         * client draws the start fill on the cycle a block lands (elapsed 0 <
         * duration 1) -- a full bar for one frame after every hit. A Nylocas
         * support chewed by a dozen nylocas takes a bite most ticks, so its bar
         * read as flickering between its value and full.
         */
        /*
         * The start delay is the latest splat's: a bar that drops while the
         * arrow carrying the damage is still in the air shows the hit before
         * it lands. The client keeps the old fill up until then.
         */
        /* One bar per splat, each at the hitpoints after it and on its own
         * splat's delay (RSProx: 4,621 npc ticks with 2 splats carry 2 bars);
         * a bar with no splat is the one current bar. */
        if( npc->hitmark_count > 0 )
        {
            int const bars = npc->hitmark_count < TORIRSSERVER_HITMARK_MAX ? npc->hitmark_count
                                                                          : TORIRSSERVER_HITMARK_MAX;

            rsprot_p1_neg(buf, bars);
            for( int i = 0; i < bars; i++ )
            {
                int w = 0;

                rsprot_psmart1or2(buf, headbar);
                rsprot_psmart1or2(buf, 0);
                rsprot_psmart1or2(buf, npc->hitmarks[i].delay);
                rsprot_p1_add128(buf, npc_headbar_fill_at(npc, npc->hitmarks[i].hp_after, &w));
            }
        }
        else
        {
            rsprot_p1_neg(buf, 1);
            rsprot_psmart1or2(buf, headbar);
            rsprot_psmart1or2(buf, 0);
            rsprot_psmart1or2(buf, 0);
            rsprot_p1_add128(buf, fill);
        }
    }
    if( classic & TORIRSSERVER_NMASK_ANIM )
    {
        /* NpcSequenceEncoder: p2 id, p1Alt2 delay. 65535 cancels. */
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, npc->anim_id);
        rsprot_p2_12(buf, npc->anim_id < 0 ? 65535 : npc->anim_id);
        rsprot_p1_neg(buf, npc->anim_delay);
    }
    if( classic & TORIRSSERVER_NMASK_SAY )
        rsprot_pjstr(buf, npc->say);
    if( flag & V5_NPC_TINTING )
    {
        /* NpcTintingEncoder (RSProt 239): p2Alt1 start, p2Alt2 end, p1 hue,
         * p1Alt1 saturation, p1Alt1 lightness, p1Alt1 weight -- after SAY
         * and before SPOTANIM in the writer's order. Not the player's
         * transforms (PlayerTintingEncoder differs in all but the first). */
        rsprot_p2_21(buf, npc->tint_start_cycle & 0xffff);
        rsprot_p2_12_add128(buf, npc->tint_end_cycle & 0xffff);
        rsprot_p1(buf, npc->tint_hue & 0xff);
        rsprot_p1_add128(buf, npc->tint_saturation & 0xff);
        rsprot_p1_add128(buf, npc->tint_lightness & 0xff);
        rsprot_p1_add128(buf, npc->tint_weight & 0xff);
    }
    if( classic & TORIRSSERVER_NMASK_SPOTANIM )
    {
        /*
         * NpcSpotAnimEncoder: p1Alt2 count, then per entry p1 slot, p2 id,
         * p4Alt2 (delay | height << 16).
         *
         * A LIST at this revision -- an npc can carry several graphics at once,
         * in numbered slots -- where the classic packet carried exactly one and
         * had no slot. Slot 0 is the one the classic mask means.
         */
        assert(npc->spotanim_count > 0);
        rsprot_p1_neg(buf, npc->spotanim_count);
        for( int i = 0; i < npc->spotanim_count; i++ )
        {
            struct ToriRSServerNpcSpotanim const* spot = &npc->spotanims[i];

            rsprot_p1(buf, spot->slot);
            TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, spot->id);
            rsprot_p2_12(buf, spot->id < 0 ? 65535 : spot->id);
            rsprot_p4_3412(buf, spot->height_delay);
        }
    }
    if( flag & V5_NPC_TRANSFORMATION )
    {
        /* NpcTransformationEncoder: unsigned little-endian/add short. */
        g_npc_transformation_writes++;
        if( force_type_latch && !npc_add_requires_transformation(npc) )
            g_npc_transformation_unrequested++;
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, force_type_latch ? npc->type : npc->change_type);
        rsprot_p2_21_add128(buf, force_type_latch ? npc->type : npc->change_type);
    }
    if( has_face )
        rsprot_face_write_npc(buf, &face);

}


/*
 * NPC_INFO's extended info, at any revision RSProt lays out (npc_info_layout.c,
 * generated from the same spec/streams/npc_info.ini rows as the client's
 * reader): which flag bit each block has, the continuation bits, the block
 * order, every field's byte transform. Nothing here names a revision. What
 * the server sends -- which blocks, and their values -- is decided here once.
 */
static void
npc_layout_put_flag(
    struct RsprotBuf* buf,
    NpcInfoV6Write const* lay,
    uint32_t flag)
{
    /* ext[i] sits in byte i and announces byte i + 1; the widest is decided
     * first, because setting it widens the word the next test reads. */
    for( int i = 2; i >= 0; i-- )
    {
        if( lay->ext[i] && (flag & (0xffffffffu << (8 * (i + 1)))) )
            flag |= lay->ext[i];
    }
    rsprot_p1(buf, (int32_t)(flag & 0xff));
    for( int i = 0; i < 3 && lay->ext[i] && (flag & lay->ext[i]); i++ )
        rsprot_p1(buf, (int32_t)((flag >> (8 * (i + 1))) & 0xff));
}

static void
put_npc_extended_layout(
    struct RsprotBuf* buf,
    NpcInfoV6Write const* lay,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerNpc* npc,
    int force_face_latch,
    int force_type_latch)
{
    uint32_t const classic = npc->masks;
    int want[RSPROT_NPC_INFO_B_COUNT] = { 0 };
    uint32_t flag = 0;
    int const hit = (classic & (TORIRSSERVER_NMASK_DAMAGE | TORIRSSERVER_NMASK_DAMAGE2)) != 0;
    struct RsprotFace face;
    int const has_face = npc_face_block(&face, recipient, npc, force_face_latch);
    npc_ticklog_add_face(&face, npc, has_face, force_face_latch);
    int const splat = hit && npc_shows_hitsplat(npc);
    int const headbar = npc_headbar_id(npc);
    int const own_bar =
        (hit || (classic & TORIRSSERVER_NMASK_HEADBAR)) && headbar >= 0 && npc->max_hitpoints > 0;
    int const timed_bar = (classic & TORIRSSERVER_NMASK_TIMED_BAR) != 0;

    want[RSPROT_NPC_INFO_B_HITMARKS] = splat;
    want[RSPROT_NPC_INFO_B_HEADBARS] = own_bar || timed_bar;
    want[RSPROT_NPC_INFO_B_SEQUENCE] = (classic & TORIRSSERVER_NMASK_ANIM) != 0;
    want[RSPROT_NPC_INFO_B_SAY] = (classic & TORIRSSERVER_NMASK_SAY) != 0;
    want[RSPROT_NPC_INFO_B_TRANSPARENCY] = (classic & TORIRSSERVER_NMASK_TRANSPARENCY) != 0;
    want[RSPROT_NPC_INFO_B_SPOTANIM_LOOP] = (classic & TORIRSSERVER_NMASK_SPOTANIM) != 0;
    want[RSPROT_NPC_INFO_B_TRANSFORMATION] =
        (classic & TORIRSSERVER_NMASK_CHANGE_TYPE) || force_type_latch;
    want[RSPROT_NPC_INFO_B_FACING] = has_face;
    want[RSPROT_NPC_INFO_B_ENABLED_OPS] = npc_v5_sends_ops(npc, force_face_latch);
    want[RSPROT_NPC_INFO_B_EXACT_MOVE] = (classic & TORIRSSERVER_NMASK_EXACT_MOVE) != 0;
    want[RSPROT_NPC_INFO_B_TINTING] = (classic & TORIRSSERVER_NMASK_TINT) != 0;
    want[RSPROT_NPC_INFO_B_COMBAT_LEVEL_CHANGE] = npc_v5_sends_level(npc, force_face_latch);
    want[RSPROT_NPC_INFO_B_HEADICON_CUSTOMISATION] = npc_v5_sends_headicon(npc, force_face_latch);
    want[RSPROT_NPC_INFO_B_BODY_CUSTOMISATION_V3] = npc_v5_sends_body(npc, force_face_latch);
    want[RSPROT_NPC_INFO_B_BASE_ANIMATION_SET] = npc_v241_sends_bas(npc, force_face_latch);
    for( int b = 0; b < RSPROT_NPC_INFO_B_COUNT; b++ )
    {
        if( !want[b] )
            continue;
        /* A block this revision has no bit for cannot be sent; every layout
         * the server speaks has all of the above. */
        assert(lay->bit[b]);
        flag |= lay->bit[b];
    }
    if( getenv("TORIRSSERVER_EXT_DEBUG") )
        fprintf(stderr, "ext npc %s: classic=0x%x flag=0x%x hit=%d/%d seq=%d\n", lay->revision,
                classic, flag, npc->damage_type, npc->damage, npc->anim_id);
    npc_layout_put_flag(buf, lay, flag);

    for( int o = 0; o < lay->order_count; o++ )
    {
        int const b = lay->order[o];

        if( !want[b] )
            continue;
        switch( b )
        {
        case RSPROT_NPC_INFO_B_HEADICON_CUSTOMISATION:
            /* The slot mask; per set slot a group and an index. */
            lay->headicon_customisation.flag(buf, npc->headicon_mask);
            for( int slot = 0; slot < TORIRSSERVER_NPC_HEADICON_SLOTS; slot++ )
            {
                if( !(npc->headicon_mask & (1 << slot)) )
                    continue;
                lay->headicon_customisation.group(buf, npc->headicon_group[slot]);
                lay->headicon_customisation.index(buf, npc->headicon_index[slot]);
            }
            break;
        case RSPROT_NPC_INFO_B_SPOTANIM_LOOP:
            assert(npc->spotanim_count > 0);
            lay->spotanim_loop.count(buf, npc->spotanim_count);
            for( int i = 0; i < npc->spotanim_count; i++ )
            {
                struct ToriRSServerNpcSpotanim const* spot = &npc->spotanims[i];

                lay->spotanim_loop.slot(buf, spot->slot);
                TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, spot->id);
                lay->spotanim_loop.id(buf, spot->id < 0 ? 65535 : spot->id);
                lay->spotanim_loop.height_delay(buf, spot->height_delay);
                lay->spotanim_loop.loop(buf, spot->loop ? 1 : 0);
            }
            break;
        case RSPROT_NPC_INFO_B_HITMARKS:
        {
            /* The list, and the per-viewer loot icon as one more hit. */
            int hits = npc->hitmark_count > 0 ? npc->hitmark_count : 1;
            int const icon_type =
                ToriRSServer_NpcLootIconWanted(recipient->world, npc, recipient)
                    ? ToriRSServer_HitsplatLootRestrictedIcon()
                    : -1;
            int icon;

            if( hits > TORIRSSERVER_HITMARK_MAX )
                hits = TORIRSSERVER_HITMARK_MAX;
            icon = (icon_type >= 0 && hits < TORIRSSERVER_HITMARK_MAX) ? 1 : 0;
            lay->hitmarks.count(buf, hits + icon);
            for( int i = 0; i < hits; i++ )
            {
                int const damage = npc->hitmark_count > 0 ? npc->hitmarks[i].damage : npc->damage;
                int const stated =
                    npc->hitmark_count > 0 ? npc->hitmarks[i].type : npc->damage_type;
                int const dealer = npc->hitmark_count > 0 ? npc->hitmarks[i].dealer_slot : -1;
                int const max_hit = npc->hitmark_count > 0 ? npc->hitmarks[i].max_hit : 0;
                int const damage_type = ToriRSServer_HitsplatForViewer(
                    recipient->world, recipient, stated, damage, dealer, max_hit);

                lay->hitmarks.type(buf, damage_type);
                lay->hitmarks.value(buf, damage);
                lay->hitmarks.delay(buf, npc->hitmark_count > 0 ? npc->hitmarks[i].delay : 0);
                lay->hitmarks.limit(buf, 4);
            }
            if( icon )
            {
                lay->hitmarks.type(buf, icon_type);
                lay->hitmarks.value(buf, 0);
                lay->hitmarks.delay(buf, 0);
                lay->hitmarks.limit(buf, 4);
            }
            break;
        }
        case RSPROT_NPC_INFO_B_SEQUENCE:
            TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, npc->anim_id);
            /* -1 none: a two-byte writer puts 0xFFFF, a four-byte one all ones. */
            lay->sequence.id(buf, npc->anim_id < 0 ? -1 : npc->anim_id);
            lay->sequence.delay(buf, npc->anim_delay);
            break;
        case RSPROT_NPC_INFO_B_TRANSPARENCY:
            /* use_start is always 1: the fade starts from `from`. */
            lay->transparency.start(buf, npc->transparency_start_cycle & 0xffff);
            lay->transparency.end(buf, npc->transparency_end_cycle & 0xffff);
            lay->transparency.alpha_start(buf, npc->transparency_from & 0xff);
            lay->transparency.alpha_end(buf, npc->transparency_to & 0xff);
            lay->transparency.use_start(buf, 1);
            break;
        case RSPROT_NPC_INFO_B_BODY_CUSTOMISATION_V3:
            /* 2: a model list of one; 1: back to the type's models. */
            if( npc->body_model_set )
            {
                lay->body_customisation_v3.flag(buf, 2);
                lay->body_customisation_v3.model_count(buf, 1);
                lay->body_customisation_v3.model(buf, npc->body_model);
            }
            else
                lay->body_customisation_v3.flag(buf, 1);
            break;
        case RSPROT_NPC_INFO_B_HEADBARS:
        {
            /* The npc's own bar (one per hit, each at the hit's delay), then a
             * timed bar; an end time of 0x7fff removes, 0 has no end fill. */
            int const own_bars =
                own_bar ? (npc->hitmark_count > 0
                               ? (npc->hitmark_count < TORIRSSERVER_HITMARK_MAX
                                      ? npc->hitmark_count
                                      : TORIRSSERVER_HITMARK_MAX)
                               : 1)
                        : 0;

            lay->headbars.count(buf, own_bars + timed_bar);
            if( own_bar )
            {
                int width = 0;
                int fill = ToriRSServer_NpcHeadbarFill(npc, &width);

                ToriRSServer_TicklogNpcHeadbar(npc, headbar, fill, width);
                if( npc->hitmark_count > 0 )
                {
                    for( int i = 0; i < own_bars; i++ )
                    {
                        int w = 0;

                        lay->headbars.type(buf, headbar);
                        lay->headbars.end_time(buf, 0);
                        lay->headbars.start_time(buf, npc->hitmarks[i].delay);
                        lay->headbars.start_fill(
                            buf, npc_headbar_fill_at(npc, npc->hitmarks[i].hp_after, &w));
                    }
                }
                else
                {
                    lay->headbars.type(buf, headbar);
                    lay->headbars.end_time(buf, 0);
                    lay->headbars.start_time(buf, 0);
                    lay->headbars.start_fill(buf, fill);
                }
            }
            if( timed_bar )
            {
                lay->headbars.type(buf, npc->timed_bar_type);
                lay->headbars.end_time(buf, npc->timed_bar_end_cycle);
                if( npc->timed_bar_end_cycle != 0x7fff )
                {
                    lay->headbars.start_time(buf, 0);
                    lay->headbars.start_fill(buf, npc->timed_bar_start_fill);
                    if( npc->timed_bar_end_cycle > 0 )
                        lay->headbars.end_fill(buf, npc->timed_bar_end_fill);
                }
            }
            break;
        }
        case RSPROT_NPC_INFO_B_SAY:
            rsprot_pjstr(buf, npc->say);
            break;
        case RSPROT_NPC_INFO_B_FACING:
        {
            int header = face.walk_mode | ((int)face.kind << 3) | (face.instant ? 0x40 : 0);

            lay->facing.flag(buf, header);
            switch( face.kind )
            {
            case RSPROT_FACE_KIND_ENTITY:
                lay->facing.entity_type(buf, face.entity_type);
                lay->facing.index(buf, face.entity_index < 0 ? -1 : face.entity_index);
                lay->facing.fallback_angle(buf, face.entity_fallback_angle);
                break;
            case RSPROT_FACE_KIND_LOC:
                lay->facing.x(buf, face.x);
                lay->facing.z(buf, face.z);
                lay->facing.size(buf, (face.size_z << 4) | face.size_x);
                break;
            case RSPROT_FACE_KIND_ANGLE:
                lay->facing.angle(buf, face.angle);
                break;
            case RSPROT_FACE_KIND_RESET:
            default:
                break;
            }
            break;
        }
        case RSPROT_NPC_INFO_B_TINTING:
            lay->tinting.start(buf, npc->tint_start_cycle & 0xffff);
            lay->tinting.end(buf, npc->tint_end_cycle & 0xffff);
            lay->tinting.hue(buf, npc->tint_hue & 0xff);
            lay->tinting.saturation(buf, npc->tint_saturation & 0xff);
            lay->tinting.lightness(buf, npc->tint_lightness & 0xff);
            lay->tinting.weight(buf, npc->tint_weight & 0xff);
            break;
        case RSPROT_NPC_INFO_B_ENABLED_OPS:
            /* The SHOWN ops. */
            lay->enabled_ops.value(buf, 0x1f & ~npc->ops_hidden);
            break;
        case RSPROT_NPC_INFO_B_TRANSFORMATION:
            g_npc_transformation_writes++;
            if( force_type_latch && !npc_add_requires_transformation(npc) )
                g_npc_transformation_unrequested++;
            TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, force_type_latch ? npc->type : npc->change_type);
            lay->transformation.value(buf, force_type_latch ? npc->type : npc->change_type);
            break;
        case RSPROT_NPC_INFO_B_EXACT_MOVE:
            lay->exact_move.dx1(buf, npc->exact_dx1);
            lay->exact_move.dz1(buf, npc->exact_dz1);
            lay->exact_move.dx2(buf, npc->exact_dx2);
            lay->exact_move.dz2(buf, npc->exact_dz2);
            lay->exact_move.delay1(buf, npc->exact_delay1);
            lay->exact_move.delay2(buf, npc->exact_delay2);
            lay->exact_move.direction(buf, npc->exact_direction);
            break;
        case RSPROT_NPC_INFO_B_BASE_ANIMATION_SET:
            /* The mask, then one id per set bit in bit order: turn left (0x1),
             * turn right (0x2), walk (0x4), ready (0x4000). */
            lay->base_animation_set.flag(buf, (npc->bas_turn_set ? 0x3 : 0) |
                                                  (npc->bas_walk_set ? 0x4 : 0) |
                                                  (npc->bas_ready_set ? 0x4000 : 0));
            if( npc->bas_turn_set )
            {
                lay->base_animation_set.anims[0](buf, npc->bas_turnleft);
                lay->base_animation_set.anims[1](buf, npc->bas_turnright);
            }
            if( npc->bas_walk_set )
                lay->base_animation_set.anims[2](buf, npc->bas_walk);
            if( npc->bas_ready_set )
                lay->base_animation_set.anims[14](buf, npc->bas_ready);
            break;
        case RSPROT_NPC_INFO_B_COMBAT_LEVEL_CHANGE:
            lay->combat_level_change.value(buf, npc->level_override);
            break;
        default:
            /* want[] names only the blocks above. */
            assert(0);
            break;
        }
    }
}

/** This tick's move is told by removing the npc and adding it again. */
static int
npc_move_is_readd(struct ToriRSServerNpc const* npc)
{
    return npc->tele || npc->tele_glide;
}

/** The re-add's jump bit: clear where the client walks the npc it has to the
 *  tile (`npc_teleslide`, a two-tile `npc_tele`). A client that did not hold
 *  the npc has nothing to walk, and is always told to place it. */
static int
npc_add_jump_bit(
    struct ToriRSServerNpc const* npc,
    int readded)
{
    if( !readded )
        return 1;
    return npc->tele ? !npc->tele_slide : !npc->tele_glide;
}

static int
npc_slot_listed(
    int const* slots,
    int count,
    int slot)
{
    assert(slots);
    for( int i = 0; i < count; i++ )
    {
        if( slots[i] == slot )
            return 1;
    }
    return 0;
}

/* One low-resolution ADD record, in the layout's field order. */
static void
npc_put_add_record_layout(
    struct RsprotBuf* buf,
    NpcInfoV6Write const* lay,
    struct ToriRSServerNpc const* npc,
    int client_slot,
    int extended,
    int jump,
    int dx,
    int dz)
{
    RsprotNpcRecordWrite const* rec = &lay->record;

    rsprot_pbits(buf, 16, client_slot);
    for( int i = 0; i < rec->count; i++ )
    {
        RsprotNpcRecordWriteField const* f = &rec->fields[i];

        switch( f->field )
        {
        case RSPROT_NPC_RECORD_TYPE:
        {
            int sel = 0;

            while( sel < 3 && npc->type >= (1 << rec->type_bits[sel]) )
                sel++;
            rsprot_pbits(buf, 2, sel);
            TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, npc->type);
            rsprot_pbits(buf, rec->type_bits[sel], npc->type);
            break;
        }
        case RSPROT_NPC_RECORD_JUMP:
            rsprot_pbits(buf, f->bits, jump); /* npc_add_jump_bit */
            break;
        case RSPROT_NPC_RECORD_EXTENDED:
            rsprot_pbits(buf, f->bits, extended);
            break;
        case RSPROT_NPC_RECORD_ANGLE:
            rsprot_pbits(buf, f->bits, npc->face_dir & 7);
            break;
        case RSPROT_NPC_RECORD_DX:
            rsprot_pbits(buf, 6, dx & 0x3f);
            break;
        case RSPROT_NPC_RECORD_DZ:
            rsprot_pbits(buf, 6, dz & 0x3f);
            break;
        case RSPROT_NPC_RECORD_SPAWN_CYCLE:
            rsprot_pbits(buf, f->bits, 0); /* no spawn cycle */
            break;
        default:
            assert(0);
            break;
        }
    }
}

/** RSProt's npc layout for this recipient's revision, or NULL where the
 *  server writes NPC_INFO by hand (the 230 hybrid and 239: put_npc_extended_v5). */
static NpcInfoV6Write const*
npc_layout_for(struct ToriRSServerPlayer const* recipient)
{
    return npc_info_v6_write(srv_wire_rsprot(recipient));
}

/** The npc extended block for this recipient: RSProt's layout for its
 *  revision, or the hand-kept v5 writer where RSProt lays none out. */
static void
put_npc_extended_for(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer* recipient,
    struct ToriRSServerNpc* npc,
    int force_face_latch,
    int force_type_latch)
{
    NpcInfoV6Write const* lay = npc_layout_for(recipient);

    if( lay )
        put_npc_extended_layout(buf, lay, recipient, npc, force_face_latch, force_type_latch);
    else
        put_npc_extended_v5(buf, recipient, npc, force_face_latch, force_type_latch);
}

/*
 * One low-resolution ADD record, at the recipient's revision.
 *
 * Where RSProt lays the revision out (NPC_INFO v6, 240 on), the field order
 * and widths are its record's (npc_put_add_record_layout): a 2-bit width
 * selector (12/14/17/24 bits) carries the npc's real type, so the 14-bit
 * placeholder-plus-TRANSFORMATION bootstrap 239 needs is not required (it is
 * still sent when the caller asks, and is harmless: it re-states the type).
 * 239 (v5), below: 16 slot, 1 spawn-cycle, 1 extended, 6 dx, 3 facing, 6 dz,
 * 1 jump, 14 type.
 */
static void
npc_put_add_record(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer* recipient,
    struct ToriRSServerNpc const* npc,
    int client_slot,
    int extended,
    int jump,
    int dx,
    int dz)
{
    NpcInfoV6Write const* lay = npc_layout_for(recipient);

    if( lay )
    {
        npc_put_add_record_layout(buf, lay, npc, client_slot, extended, jump, dx, dz);
        return;
    }
    rsprot_pbits(buf, 16, client_slot);
    rsprot_pbits(buf, 1, 0); /* no spawn cycle */
    rsprot_pbits(buf, 1, extended);
    rsprot_pbits(buf, 6, dx & 0x3f);
    rsprot_pbits(buf, 3, npc->face_dir & 7);
    rsprot_pbits(buf, 6, dz & 0x3f);
    rsprot_pbits(buf, 1, jump); /* npc_add_jump_bit */
    rsprot_pbits(buf, TORIRSSERVER_NPC_TYPE_BITS, npc_initial_wire_type(npc));
}

static int
npc_extended_pending(const struct ToriRSServerNpc* npc)
{
    /* the legacy byte only: TORIRSSERVER_NMASK_HEADBAR is rev 239's */
    return (npc->masks & 0xff) != 0;
}

/*
 * Revision 239 cannot carry every classic NPC mask yet.  In particular its
 * FACING block is not a byte-layout variant of FACE_ENTITY/FACE_COORD (see
 * put_npc_extended_v5), so those two masks are intentionally omitted.  They
 * must also be omitted from the traversal's "extended info follows" bit.
 *
 * Queueing a face-only NPC while writing an empty v5 flag is not harmless.
 * The low-resolution reader decides whether it can read another 16-bit index
 * from the number of bits left in the *whole* packet.  A short face-only block
 * can leave only 27 bits after the tracked section: too few for the reader to
     * consume our 0xffff terminator. It then byte-aligns onto the terminator,
 * reads 0xff as the extended flag and walks beyond the packet (the captured
 * failure was "66,9" on NPC_INFO).
 */
static int
npc_extended_pending_v5(
    struct ToriRSServerPlayer const* recipient,
    const struct ToriRSServerNpc* npc,
    int force_face_latch)
{
    uint32_t const supported = TORIRSSERVER_NMASK_DAMAGE | TORIRSSERVER_NMASK_DAMAGE2 |
                               TORIRSSERVER_NMASK_ANIM | TORIRSSERVER_NMASK_SAY |
                               TORIRSSERVER_NMASK_SPOTANIM | TORIRSSERVER_NMASK_CHANGE_TYPE |
                               TORIRSSERVER_NMASK_HEADBAR | TORIRSSERVER_NMASK_TINT;
    /* Blocks only an RSProt layout writes (transparency, the timed bar's
     * headbar, the base animation set): a recipient without one is sent none
     * of them, so they must not claim a block it would write empty. */
    uint32_t const supported_layout = TORIRSSERVER_NMASK_TRANSPARENCY | TORIRSSERVER_NMASK_TIMED_BAR;
    struct RsprotFace face;

    if( npc_layout_for(recipient) &&
        ((npc->masks & supported_layout) != 0 || npc_v241_sends_bas(npc, force_face_latch)) )
        return 1;
    return (npc->masks & supported) != 0 || npc_v5_sends_ops(npc, force_face_latch) ||
           npc_v5_sends_level(npc, force_face_latch) ||
           npc_v5_sends_headicon(npc, force_face_latch) ||
           npc_v5_sends_body(npc, force_face_latch) ||
           npc_face_block(&face, recipient, npc, force_face_latch);
}

/*
 * The npc mask is a single byte — unlike the player's, there is no widening
 * bit, so the eight fields below are all there is room for. Fields go in
 * ascending bit order, matching the reader's test order.
 *
 * `force_face_latch`: LostCity NpcInfoEncoder.lowdefinition — on enter-view,
 * re-emit a latched FACE_ENTITY even when the per-tick mask bit was cleared.
 */
static void
put_npc_extended(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerNpc* npc,
    int force_face_latch,
    int force_type_latch)
{
    uint32_t mask = npc->masks & 0xff;

    /*
     * `hitsplat=no`, as far as this revision can honour it.
     *
     * The classic block is ONE block carrying the damage and the health
     * together, so there is no "bar without splat" to select here: dropping the
     * splat drops the bar with it. The rev-239 writer has two independent masks
     * and keeps the bar (`put_npc_extended_v5`). Clearing the bits leaves a
     * mask byte of zero when nothing else is set, which the reader handles —
     * a byte-aligned block that says nothing, unlike the v5 bitstream the
     * comment above `npc_extended_pending_v5` warns about.
     */
    if( !npc_shows_hitsplat(npc) )
        mask &= ~(uint32_t)(TORIRSSERVER_NMASK_DAMAGE | TORIRSSERVER_NMASK_DAMAGE2);

    if( force_face_latch && npc->face_entity != -1 )
        mask |= TORIRSSERVER_NMASK_FACE_ENTITY;
    if( force_type_latch )
        mask |= TORIRSSERVER_NMASK_CHANGE_TYPE;

    rsprot_p1(buf, (int32_t)mask);

    if( mask & TORIRSSERVER_NMASK_DAMAGE2 )
    {
        /*
         * The tick's SECOND splat, and until now this branch was dead twice
         * over: nothing ever set the bit, and it wrote the same scalar pair the
         * DAMAGE branch below writes, so setting it would have drawn the first
         * hit twice.
         *
         * The client reads this block BEFORE the DAMAGE one (0x01 sorts under
         * 0x10) and each becomes its own `RSPROT_OP_DAMAGE`, so the
         * second-dealt splat takes the first free render slot and the
         * first-dealt takes the next. Slots only nudge a splat a few pixels
         * apart, so the pair renders either way round; keeping DAMAGE on
         * `hitmarks[0]` is what makes the ordinary one-hit tick byte-identical
         * to what it sent before.
         */
        rsprot_p1(buf, npc->hitmarks[1].damage);
        rsprot_p1(buf, npc->hitmarks[1].type);
        rsprot_p1(buf, npc->hitpoints);
        rsprot_p1(buf, npc->max_hitpoints);
    }
    if( mask & TORIRSSERVER_NMASK_ANIM )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, npc->anim_id);
        rsprot_p2_12(buf, npc->anim_id < 0 ? 65535 : npc->anim_id);
        rsprot_p1(buf, npc->anim_delay);
    }
    if( mask & TORIRSSERVER_NMASK_FACE_ENTITY )
    {
        /*
         * The chokepoint, and the reason the check is here rather than at the
         * five writers.
         *
         * A player face id is absolute — `TORIRSSERVER_FACE_PLAYER_BASE + pid` — so
         * the same npc facing the same player encodes to the same bytes on every
         * stream. The old self-alias `BASE + 2047` meant "whoever is reading
         * this", which is right for one observer and wrong for every other. Its
         * named constant is deleted, but a writer can still reach the value by
         * arithmetic or by passing the terminator as a pid — and three of the
         * five writers (`npc_run_mode`, the opnpc greeting, `npc_say`) are
         * exercised by no test, so a regression at one of them would ship
         * silently.
         *
         * Every face id reaches the wire through this line, whichever writer
         * produced it. Checking here is what makes the invariant total rather
         * than per-writer.
         */
        if( npc->face_entity == TORIRSSERVER_FACE_PLAYER_BASE + TORIRSSERVER_PLAYER_TERMINATOR )
        {
            fprintf(stderr,
                    "torirsserver: npc %d face id %d is the self-alias — it must name an "
                    "absolute pid (TORIRSSERVER_FACE_PLAYER_BASE + player->pid), or every "
                    "observer but one sees it facing the wrong player\n",
                    npc->type, npc->face_entity);
        }
        {
            int const face_entity =
                ToriRSServer_FaceEntityForClient(recipient, npc->face_entity);
            /* TORIRS_FACE_TRACE=1: every FACE_ENTITY an observer is sent, with
             * the server's own id, for a boss whose turns a client does not
             * show (Verzik's web throws). */
            static int face_trace = -1;
            if( face_trace < 0 )
                face_trace = getenv("TORIRS_FACE_TRACE") ? 1 : 0;
            if( face_trace )
                fprintf(stderr, "face: type=%d face_entity=%d to_pid=%d wire=%d\n", npc->type,
                        npc->face_entity, recipient->pid, face_entity < 0 ? -1 : face_entity);
            rsprot_p2_12(buf, face_entity < 0 ? 0xffff : face_entity);
        }
    }
    if( mask & TORIRSSERVER_NMASK_SAY )
        put_text_nl(buf, npc->say);
    if( mask & TORIRSSERVER_NMASK_DAMAGE )
    {
        rsprot_p1(buf, npc->damage);
        rsprot_p1(buf, npc->damage_type);
        rsprot_p1(buf, npc->hitpoints);
        rsprot_p1(buf, npc->max_hitpoints);
    }
    if( mask & TORIRSSERVER_NMASK_CHANGE_TYPE )
    {
        g_npc_transformation_writes++;
        if( force_type_latch && !npc_add_requires_transformation(npc) )
            g_npc_transformation_unrequested++;
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, force_type_latch ? npc->type : npc->change_type);
        rsprot_p2_12(buf, force_type_latch ? npc->type : npc->change_type);
    }
    if( mask & TORIRSSERVER_NMASK_SPOTANIM )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, npc->spotanim_id);
        rsprot_p2_12(buf, npc->spotanim_id < 0 ? 65535 : npc->spotanim_id);
        rsprot_p4_1234(buf, npc->spotanim_height_delay);
    }
    if( mask & TORIRSSERVER_NMASK_FACE_COORD )
    {
        rsprot_p2_12(buf, npc->face_x);
        rsprot_p2_12(buf, npc->face_z);
    }
}

/*
 * An npc's revision-1 extended block (Client.getNpcPosExtended): a one-byte
 * mask in a different bit space, read in the order hit 0x80, face entity
 * 0x4, face coord 0x2, spotanim 0x1, anim 0x8, change type 0x40, say 0x20,
 * second hit 0x10 -- each with the client's byte transforms.
 */
static void
put_npc_extended_os1(
    struct RsprotBuf* buf,
    struct ToriRSServerPlayer const* recipient,
    struct ToriRSServerNpc* npc,
    int force_face_latch,
    int force_type_latch)
{
    uint32_t mask = npc->masks & 0xff;
    uint32_t wire = 0;

    if( !npc_shows_hitsplat(npc) )
        mask &= ~(uint32_t)(TORIRSSERVER_NMASK_DAMAGE | TORIRSSERVER_NMASK_DAMAGE2);
    if( force_face_latch && npc->face_entity != -1 )
        mask |= TORIRSSERVER_NMASK_FACE_ENTITY;
    if( force_type_latch )
        mask |= TORIRSSERVER_NMASK_CHANGE_TYPE;

    if( mask & TORIRSSERVER_NMASK_DAMAGE2 )
        wire |= 0x10;
    if( mask & TORIRSSERVER_NMASK_ANIM )
        wire |= 0x08;
    if( mask & TORIRSSERVER_NMASK_FACE_ENTITY )
        wire |= 0x04;
    if( mask & TORIRSSERVER_NMASK_SAY )
        wire |= 0x20;
    if( mask & TORIRSSERVER_NMASK_DAMAGE )
        wire |= 0x80;
    if( mask & TORIRSSERVER_NMASK_CHANGE_TYPE )
        wire |= 0x40;
    if( mask & TORIRSSERVER_NMASK_SPOTANIM )
        wire |= 0x01;
    if( mask & TORIRSSERVER_NMASK_FACE_COORD )
        wire |= 0x02;
    rsprot_p1(buf, (int32_t)wire);

    if( wire & 0x80 )
    {
        rsprot_p1(buf, npc->damage);
        rsprot_p1_neg(buf, npc->damage_type);
        rsprot_p1_add128(buf, npc->hitpoints);
        rsprot_p1_add128(buf, npc->max_hitpoints);
    }
    if( wire & 0x04 )
        rsprot_p2_21(buf, os1_face_entity(recipient, npc->face_entity));
    if( wire & 0x02 )
    {
        rsprot_p2_21_add128(buf, npc->face_x);
        rsprot_p2_21_add128(buf, npc->face_z);
    }
    if( wire & 0x01 )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SPOTANIM, npc->spotanim_id);
        rsprot_p2_21(buf, npc->spotanim_id < 0 ? 65535 : npc->spotanim_id);
        rsprot_p4_1234(buf, npc->spotanim_height_delay);
    }
    if( wire & 0x08 )
    {
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_SEQ, npc->anim_id);
        rsprot_p2_21_add128(buf, npc->anim_id < 0 ? 65535 : npc->anim_id);
        rsprot_p1_add128(buf, npc->anim_delay);
    }
    if( wire & 0x40 )
    {
        g_npc_transformation_writes++;
        TORIRSSERVER_WIRE_CLIENT_ID(TORIRSSERVER_PACK_NPC, force_type_latch ? npc->type : npc->change_type);
        rsprot_p2_12(buf, force_type_latch ? npc->type : npc->change_type);
    }
    if( wire & 0x20 )
        rsprot_pjstr(buf, npc->say);
    if( wire & 0x10 )
    {
        rsprot_p1_sub128(buf, npc->hitmarks[1].damage);
        rsprot_p1_sub128(buf, npc->hitmarks[1].type);
        rsprot_p1_sub128(buf, npc->hitpoints);
        rsprot_p1_add128(buf, npc->max_hitpoints);
    }
}

/*
 * This observer's npc view radius, and the tick's update to it.
 *
 * Split from the encoder body so the three view tests and the zone query all
 * read ONE value: they used to name the constant separately, and a radius that
 * moves has to be read once per tick or the keep test and the add test can
 * disagree — which adds an npc and removes it on alternate ticks forever.
 */
static int
npc_view_radius(const struct ToriRSServerPlayer* player)
{
    int r = player->npc_view_tiles;

    if( r < TORIRSSERVER_NPC_VIEW_TILES )
        r = TORIRSSERVER_NPC_VIEW_TILES;
    if( r > TORIRSSERVER_NPC_VIEW_TILES_MAX )
        r = TORIRSSERVER_NPC_VIEW_TILES_MAX;
    return r;
}

/*
 * Grow by a tile a tick while the list is short; snap back to the resting
 * radius the moment it is not. Called with the count this tick actually wrote,
 * so the change lands on the NEXT tick's tests — the alternative is a radius
 * that changes half way through building the list it is bounding.
 */
static void
npc_view_radius_update(
    struct ToriRSServerPlayer* player,
    int tracked_count)
{
    int r = npc_view_radius(player);

    if( tracked_count >= TORIRSSERVER_NPC_VIEW_CROWD )
        r = TORIRSSERVER_NPC_VIEW_TILES;
    else if( r < TORIRSSERVER_NPC_VIEW_TILES_MAX )
        r++;
    player->npc_view_tiles = r;
}

/*
 * The body. Wrapped by ToriRSServer_SendNpcInfo so that the hint arrow is
 * re-stated after it -- the v5 branch returns from the middle, so a call at the
 * tail of this function would only cover half the revisions.
 */
/*
 * One world entity's NPC_INFO: the npcs standing on `vessel`'s deck, in the
 * deck's own tiles (deob: NPC_INFO applies to the `activeWorld` the preceding
 * SET_ACTIVE_WORLD selected, and every World keeps its own npc list). The
 * client places them in that view, so the hull's motion carries them and a
 * step on the deck is a step in the deck's frame -- nothing about a sailing
 * hull has to be said here at all.
 *
 * The record shapes are the root stream's (npc_info_encode); only the list,
 * the origin and the coordinates are the deck's. The origin is a deck-local
 * tile: the observer's own when they ride this hull, the deck's middle when
 * they watch it from elsewhere.
 */
static void
npc_info_encode_deck(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerVessel* vessel,
    int view,
    int base_x,
    int base_z,
    int origin_x,
    int origin_z,
    int* candidates,
    int candidate_count)
{
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    struct ToriRSServerNpcExtendedQueue queued[TORIRSSERVER_DECK_NPC_MAX * 2] = { { 0, 0, 0 } };
    int queued_count = 0;
    int kept[TORIRSSERVER_DECK_NPC_MAX];
    int kept_generation[TORIRSSERVER_DECK_NPC_MAX];
    int kept_count = 0;
    int adds[TORIRSSERVER_DECK_NPC_MAX];
    int add_count = 0;
    uint8_t extended_data[2048];
    struct RsprotBuf extended_buf;
    int* tracked = player->deck_tracked[view];
    int* tracked_generation = player->deck_tracked_generation[view];
    int const tracked_count = player->deck_tracked_count[view];
    int rejumped[TORIRSSERVER_DECK_NPC_MAX];
    int rejumped_count = 0;

    ToriRSServer_SendSetActiveWorldId(player, view, ToriRSServer_VesselDeckPlane(vessel));
    open_packet(&buf, 4);
    rsprot_p1(&buf, origin_x);
    rsprot_p1(&buf, origin_z);
    flush(player, &buf, OP_SET_NPC_UPDATE_ORIGIN, 0);

    open_packet(&buf, 2048);
    rsprot_buf_bit_begin(&buf);
    rsprot_pbits(&buf, 8, tracked_count);
    for( int i = 0; i < tracked_count; i++ )
    {
        int slot = tracked[i];
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int on_deck = npc->active && ToriRSServer_VesselAtTile(srv, npc->x, npc->z) == vessel;
        int keep = on_deck && ToriRSServer_WorldNpcVisibleTo(srv, npc, player) &&
                   npc->generation == tracked_generation[i];

        if( !keep || npc_move_is_readd(npc) )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 3); /* remove */
            player->npc_tracked[slot] = 0;
            /* A move keeps the npc's name, as in the root stream. */
            if( keep )
            {
                rejumped[rejumped_count++] = slot;
                continue;
            }
            ToriRSServer_SlotMapReleaseWhy(player, slot, !on_deck ? "left the deck" : "deck npc changed");
            continue;
        }
        kept_generation[kept_count] = npc->generation;
        kept[kept_count++] = slot;
        {
            int const extended = npc_extended_pending_v5(player, npc, 0);

            if( npc->run_dir >= 0 )
            {
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 2, 2);
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 3, npc->step_dir);
                rsprot_pbits(&buf, 3, npc->run_dir);
                rsprot_pbits(&buf, 1, extended);
            }
            else if( npc->step_dir >= 0 )
            {
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 2, 1);
                rsprot_pbits(&buf, 3, npc->step_dir);
                rsprot_pbits(&buf, 1, extended);
            }
            else if( extended )
            {
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 2, 0);
            }
            else
            {
                rsprot_pbits(&buf, 1, 0);
            }
            if( extended )
                npc_queue_push(queued, &queued_count, slot, 0, 0);
        }
    }
    for( int i = 0; i < candidate_count && kept_count < TORIRSSERVER_DECK_NPC_MAX; i++ )
    {
        int slot = candidates[i];
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int dx = (npc->x - base_x) - origin_x;
        int dz = (npc->z - base_z) - origin_z;

        if( player->npc_tracked[slot] || !ToriRSServer_WorldNpcVisibleTo(srv, npc, player) )
            continue;
        if( dx < -32 || dx > 31 || dz < -32 || dz > 31 )
            continue;
        adds[add_count++] = slot;
        player->npc_tracked[slot] = 1;
        kept_generation[kept_count] = npc->generation;
        kept[kept_count++] = slot;
    }
    for( int i = 0; i < add_count; i++ )
    {
        int slot = adds[i];
        int client_slot = ToriRSServer_SlotMapAcquire(player, slot);
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int dx = (npc->x - base_x) - origin_x;
        int dz = (npc->z - base_z) - origin_z;
        int const jump = npc_add_jump_bit(npc, npc_slot_listed(rejumped, rejumped_count, slot));
        int const force_type = npc_add_requires_transformation(npc);
        /* A client walking the npc it has still has its facing and the rest. */
        int const extended = npc_extended_pending_v5(player, npc, jump) || force_type;

        npc_put_add_record(&buf, player, npc, client_slot, extended, jump, dx, dz);
        if( extended )
            npc_queue_push(queued, &queued_count, slot, jump, force_type);
    }
    for( int i = 0; i < rejumped_count; i++ )
    {
        if( !player->npc_tracked[rejumped[i]] )
            ToriRSServer_SlotMapReleaseWhy(player, rejumped[i], "tele (not re-added this tick)");
    }
    memset(extended_data, 0, sizeof(extended_data));
    rsprot_buf_wrap(&extended_buf, extended_data, sizeof(extended_data));
    for( int i = 0; i < queued_count; i++ )
        put_npc_extended_for(&extended_buf, player, &srv->npcs[queued[i].slot],
                            queued[i].force_face, queued[i].force_type);
    /* The root stream's terminator rule, for the same reason (see there). */
    if( rsprot_npc_info_tail_needs_sentinel(buf.bit_wpos, extended_buf.wpos) )
        rsprot_pbits(&buf, 16, 0xffff);
    rsprot_buf_bit_end(&buf);
    rsprot_pdata(&buf, extended_data, extended_buf.wpos);
    flush(player, &buf, OP_NPC_INFO, 2);

    memcpy(tracked, kept, sizeof(int) * (size_t)kept_count);
    memcpy(tracked_generation, kept_generation, sizeof(int) * (size_t)kept_count);
    player->deck_tracked_count[view] = kept_count;
}

/*
 * Every world entity's NPC_INFO after the root's, each in its own
 * SET_ACTIVE_WORLD, then the root re-selected for what follows.
 *
 * A hull is told only while this client tracks it (WORLDENTITY_INFO ran first
 * this tick, so its view is live there) and stands within npc view. A list
 * whose hull is gone, or replaced under the same view id, is released here
 * without a packet: the client discards a despawned view's npcs itself.
 */
static void
npc_info_encode_decks(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int const view_tiles = npc_view_radius(player);
    int selected = 0;

    for( int view = 1; view <= TORIRSSERVER_WEV_VIEW_MAX; view++ )
    {
        struct ToriRSServerVessel* vessel = ToriRSServer_VesselByView(srv, view);
        int at = wev_tracked_index(player, view);
        int base_x = 0;
        int base_z = 0;
        int candidates[TORIRSSERVER_DECK_NPC_MAX];
        int candidate_count = 0;
        int origin_x;
        int origin_z;
        int zones_x = 0;
        int zones_z = 0;
        int dx;
        int dz;

        if( !vessel || at < 0 || player->wev_serials[at] != vessel->serial ||
            player->deck_serial[view] != vessel->serial )
        {
            for( int i = 0; i < player->deck_tracked_count[view]; i++ )
            {
                player->npc_tracked[player->deck_tracked[view][i]] = 0;
                ToriRSServer_SlotMapReleaseWhy(player, player->deck_tracked[view][i], "its hull is gone");
            }
            player->deck_tracked_count[view] = 0;
            player->deck_serial[view] = vessel ? vessel->serial : 0;
        }
        if( !vessel || at < 0 || player->wev_serials[at] != vessel->serial )
            continue;
        if( !ToriRSServer_MapInstanceBase(vessel->instance, &base_x, &base_z) )
            continue;
        dx = abs((vessel->fine_x >> 7) - player->obs_x);
        dz = abs((vessel->fine_z >> 7) - player->obs_z);
        if( vessel->level == player->obs_level && dx <= view_tiles + vessel->size_x_tiles &&
            dz <= view_tiles + vessel->size_z_tiles )
            candidate_count = ToriRSServer_VesselDeckNpcs(srv, vessel, candidates, TORIRSSERVER_DECK_NPC_MAX);
        if( candidate_count == 0 && player->deck_tracked_count[view] == 0 )
            continue;
        ToriRSServer_VesselDeckZones(vessel, &zones_x, &zones_z);
        if( ToriRSServer_VesselAtTile(srv, player->x, player->z) == vessel )
        {
            origin_x = player->x - base_x;
            origin_z = player->z - base_z;
        }
        else
        {
            origin_x = zones_x * 4;
            origin_z = zones_z * 4;
        }
        npc_info_encode_deck(player, vessel, view, base_x, base_z, origin_x, origin_z, candidates,
                             candidate_count);
        selected = 1;
    }
    if( selected )
        ToriRSServer_SendSetActiveWorld(player);
}

static void
npc_info_encode(struct ToriRSServerPlayer* player)
{
    /*
     * `tracked` is the *player's* list: which npcs this client holds, and in
     * what order, is a fact about the client. It was the world's while the pool
     * held one, which encoded the first player's npc set — deltas and all — for
     * whoever the packet was addressed to.
     */
    /*
     * This is the ROOT world's npc stream. A deck's npcs are not in it: each
     * world entity's are told in its own NPC_INFO, in the deck's own tiles
     * (npc_info_encode_decks, after this one), as the reference keeps an npc
     * list per World -- so a sailing hull carries its crew and nothing here
     * has to describe that motion.
     */
    struct ToriRSServer* srv = player->world;
    struct RsprotBuf buf;
    /* Extended blocks are appended in the order the bit section queued them,
     * so remember that order while writing the bits. Zeroed rather than left as
     * scratch: "no latch" is the right default for a field a queue site forgot,
     * and one of them was forgotten — see struct ToriRSServerNpcExtendedQueue. */
    struct ToriRSServerNpcExtendedQueue queued[TORIRSSERVER_TRACKED_NPC_MAX] = { { 0, 0, 0 } };
    int nearby[TORIRSSERVER_TRACKED_NPC_MAX];
    int nearby_count;
    int queued_count = 0;
    int kept[TORIRSSERVER_TRACKED_NPC_MAX];
    int kept_generation[TORIRSSERVER_TRACKED_NPC_MAX];
    int kept_count = 0;
    /* The candidates for the entering-view section: whoever the ZoneMap says
     * stands within the add radius, rather than every npc in the world. */

    /*
     * Revision 239's npc stream.
     *
     * The HIGH-RESOLUTION section is nearly the shape the classic encoder
     * below writes -- an 8-bit count, then per npc a "has update" bit and a
     * 2-bit type (0 stay, 1 walk, 2 run/crawl, 3 remove) -- except that type
     * 2 carries one more bit, run (1) or crawl (0), which the classic record
     * does not. That is why it is duplicated here rather than shared.
     *
     * The LOW-RESOLUTION adds are where it diverges, and every field moved:
     *
     *   classic   14-bit slot, 14-bit type, 5-bit dx, 5-bit dz, 1-bit extended
     *   v5        16-bit client index, 1-bit spawn-cycle flag (+32 bits if set),
     *             1-bit extended, 6-bit dx, 3-bit direction, 6-bit dz,
     *             1-bit jump, 14-bit initial cache/config id
     *
     * The initial type moved to the END and the deltas widened from 5 bits to 6, so a
     * client reading the classic record takes the type as part of the index and
     * places an npc that does not exist at a coordinate that is not there.
     *
     * A type above 0x3fff is added with a valid 14-bit placeholder and an
     * extended update; mask 0x1 then carries the real transformed unsigned
     * 16-bit (p2Alt3) type in the byte-aligned tail. The terminator is a
     * 16-bit 0xFFFF and it is NOT written here; see the
     * end of the low-resolution loop for why it is only correct once extended
     * info follows it.
     */
    /*
     * AN ANIMATION THAT NO OBSERVER IS TOLD ABOUT.
     *
     * `npc_anim` sets `anim_id` + the ANIM mask and phase 12 clears them again,
     * so an npc that is not in THIS client's tracked list on the tick it
     * animates loses that animation outright — there is no retry and the mask
     * is gone. It is silent at every layer: the script ran, the engine applied
     * it, `TORIRS_ANIM_DEBUG` prints it, and nothing on the wire carries it.
     *
     * The case that found this: a Nylocas Matomenos dying at the Maiden's feet
     * while the player stands on the room's designated fight tile. That tile is
     * 17 tiles from her footprint and `TORIRSSERVER_NPC_VIEW_TILES` is 15, so the
     * crab walks OUT of npc view on its way in and its death animation is
     * played to nobody. From the player's side the crab simply vanishes.
     *
     * Printed rather than fixed here because the fix is a policy choice (widen
     * the radius, or hold the mask until an observer has been told) and this
     * says which npcs are paying for the current one.
     */
    if( getenv("TORIRSSERVER_ANIM_LOST") )
    {
        for( int slot = 0; slot < TORIRSSERVER_NPC_MAX; slot++ )
        {
            struct ToriRSServerNpc* npc = &srv->npcs[slot];
            int view_dx;
            int view_dz;

            if( !npc->active || !(npc->masks & TORIRSSERVER_NMASK_ANIM) )
                continue;
            if( player->npc_tracked[slot] )
                continue;
            ToriRSServer_NpcViewDeltas(npc, player, &view_dx, &view_dz);
            fprintf(stderr,
                    "anim-lost: npc slot %d type %d seq %d is animating but is NOT "
                    "tracked by pid %d (footprint gap %d,%d vs view %d)\n",
                    slot, npc->type, npc->anim_id, player->pid, view_dx, view_dz,
                    TORIRSSERVER_NPC_VIEW_TILES);
        }
    }

    int const os1 = wire_is_os1(player);

    if( wire_is_v5(player) )
    {
        /* Read ONCE for the whole packet: the keep test, the candidate query
         * and the add test have to agree or an npc is added and removed on
         * alternate ticks. */
        int const view_tiles = npc_view_radius(player);
        uint8_t extended_data[4096];
        struct RsprotBuf extended_buf;
        int adds[TORIRSSERVER_TRACKED_NPC_MAX];
        int add_count = 0;
        int rejumped[TORIRSSERVER_TRACKED_NPC_MAX];
        int rejumped_count;

        /*
         * SET_NPC_UPDATE_ORIGIN first, every tick, and it is not optional.
         *
         * The low-resolution deltas below are relative to an origin the CLIENT
         * holds, and since revision 222 the client does not infer it -- world
         * entities mean the reference point is not always the local player, so
         * the server states it. Two bytes, scene-local, "the player's
         * coordinate in the current build area" for the ordinary case.
         *
         * Omitting it is silent in every way that matters: the client's origin
         * stays 0,0, so an npc six tiles north-west of the player is placed six
         * tiles from the scene's south-west CORNER. It is in the npc table with
         * the right id, RuneLite's API reports it, extended info applies to it,
         * and it is drawn nowhere near the player -- usually off the scene
         * entirely, and so not drawn at all. Nothing about "no npcs appear"
         * points at a missing two-byte packet.
         *
         * Sent unconditionally rather than on change: it costs four bytes on
         * the wire, and the tick it is skipped is the tick after a rebuild
         * moves the build area under a stationary player.
         */
        open_packet(&buf, 4);
        /* Local to this player's OWN window — the build area their client
         * holds, not whichever window happens to be bound. The ANCHOR, not
         * raw feet: a rider's build area follows the hull while their feet
         * stay on deck tiles in the pool, and the add deltas below are
         * measured from obs — the origin has to be the same frame or every
         * npc lands offset by the pool gap. Off a deck the anchor IS the
         * feet. */
        {
            int anchor_x = 0;
            int anchor_z = 0;

            ToriRSServer_PlayerSceneAnchor(srv, player, &anchor_x, &anchor_z);
            rsprot_p1(&buf, anchor_x - ToriRSServer_SceneOrigin(player->zone_x));
            rsprot_p1(&buf, anchor_z - ToriRSServer_SceneOrigin(player->zone_z));
        }
        flush(player, &buf, OP_SET_NPC_UPDATE_ORIGIN, 0);

        open_packet(&buf, 4096);
        rsprot_buf_bit_begin(&buf);

        rsprot_pbits(&buf, 8, player->tracked_count);
        rejumped_count = 0;
        for( int i = 0; i < player->tracked_count; i++ )
        {
            int slot = player->tracked[i];
            struct ToriRSServerNpc* npc = &srv->npcs[slot];
            /* The gap to the npc's FOOTPRINT, and the same measure the adds
             * below and the ZoneMap query use: keeping and adding have to agree
             * or an npc is added and removed on alternate ticks. */
            int view_dx;
            int view_dz;
            int in_range;

            ToriRSServer_NpcViewDeltas(npc, player, &view_dx, &view_dz);
            /*
             * The generation term catches a slot `npc_spawn` handed to a
             * different npc since this list was last written (same-tick
             * despawn + respawn — see `tracked_generation`'s comment). Without
             * it this branch cannot tell "still the npc I was tracking" from
             * "something else lives here now" and reads the new occupant as
             * an ordinary continuation of the old one.
             */
            in_range = npc->active && ToriRSServer_WorldNpcVisibleTo(srv, npc, player) &&
                       npc->obs_level == player->obs_level &&
                       npc->generation == player->tracked_generation[i] &&
                       view_dx <= view_tiles && view_dz <= view_tiles &&
                       /* A deck's npcs are its own world's (npc_info_encode_decks). */
                       !ToriRSServer_VesselAtTile(srv, npc->x, npc->z);

            /*
             * `obs_jumped` joins `tele` here, and for the identical reason
             * (docs/archive/2026-08/sailing_coverage.csv SAIL-50).
             *
             * This section can only say STEP. A deck npc whose hull sailed or
             * turned has moved in root coordinates without taking one, so
             * there is nothing truthful to encode — and a step is not merely
             * imprecise, it desynchronises the client's copy permanently,
             * since every later delta is measured from a position that never
             * happened. Remove and re-add restates it absolutely, which is the
             * same answer PLAYER_INFO reaches for a carried player.
             */
            if( !in_range || npc_move_is_readd(npc) || npc->obs_jumped )
            {
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 2, 3); /* remove */
                /*
                 * Clearing this is what lets the npc come BACK. `npc_tracked`
                 * is the "this client already holds it" gate on the
                 * entering-view scan below; leaving it set on a remove means
                 * the npc is dropped from the client's list and can never be
                 * re-added, so the world empties out one npc at a time as
                 * things wander in and out of range -- a scene that starts
                 * populated and is bare a few ticks later, with a perfectly
                 * well-formed packet every tick.
                 */
                player->npc_tracked[slot] = 0;
                /*
                 * A teleport that stays in view keeps its name. Jagex's
                 * `telejump` is this remove and an add of the SAME index in
                 * one packet, jump bit set (RSProx NpcInfoClient: an add onto
                 * an index removed this packet is ACTIVE, not new), so the
                 * client moves the npc it has rather than meeting another
                 * one: whatever names the index -- a raider's face on it, its
                 * fade -- carries over (Ocellus to the middle, 4301 [990]).
                 * Released after the adds if it was not re-added.
                 */
                if( in_range && npc_move_is_readd(npc) )
                {
                    ToriRSServer_NpcTrace(
                        player,
                        slot,
                        ToriRSServer_SlotMapClient(player, slot),
                        !npc_add_jump_bit(npc, 1)
                            ? "TELEPORT (re-added under the same client slot, jump bit clear)"
                            : "TELEJUMP (re-added under the same client slot)");
                    rejumped[rejumped_count++] = slot;
                    continue;
                }
                ToriRSServer_SlotMapReleaseWhy(
                    player, slot,
                    !npc->active                            ? "npc inactive"
                    : npc->obs_level != player->obs_level   ? "observed plane changed"
                    : npc->generation != player->tracked_generation[i]
                        ? "generation changed (slot reused by a different npc)"
                    : !in_range  ? "out of view range"
                    : npc->tele  ? "tele (teleport forces re-add)"
                                 : "projection jumped (its hull sailed or turned "
                                   "under it — no step can describe that)");
                continue;
            }
            kept_generation[kept_count] = npc->generation;
            kept[kept_count++] = slot;
            {
                int const extended = npc_extended_pending_v5(player, npc, 0);

                if( npc->run_dir >= 0 )
                {
                    /* Two tiles this tick — update type 2, its traversal bit
                     * (1 run, 0 crawl: deob Statics ~47110, rsprot pRun), two
                     * 3-bit directions. `playerfollow` is the only mover that
                     * fills `run_dir`; see `ToriRSServerNpc.run_dir`. */
                    rsprot_pbits(&buf, 1, 1);
                    rsprot_pbits(&buf, 2, 2);
                    rsprot_pbits(&buf, 1, 1); /* run */
                    rsprot_pbits(&buf, 3, npc->step_dir);
                    rsprot_pbits(&buf, 3, npc->run_dir);
                    rsprot_pbits(&buf, 1, extended);
                }
                else if( npc->step_dir >= 0 && npc->step_crawl )
                {
                    /* One crawl step: update type 2, traversal bit 0, one
                     * direction (deob Statics ~47110, rsprot pCrawl). */
                    rsprot_pbits(&buf, 1, 1);
                    rsprot_pbits(&buf, 2, 2);
                    rsprot_pbits(&buf, 1, 0); /* crawl */
                    rsprot_pbits(&buf, 3, npc->step_dir);
                    rsprot_pbits(&buf, 1, extended);
                }
                else if( npc->step_dir >= 0 )
                {
                    rsprot_pbits(&buf, 1, 1);
                    rsprot_pbits(&buf, 2, 1); /* walk */
                    rsprot_pbits(&buf, 3, npc->step_dir);
                    rsprot_pbits(&buf, 1, extended);
                }
                else if( extended )
                {
                    /* "no movement, but something to say about it" -- update
                     * type 0. Without this an npc that stands still and swings
                     * has no way to carry its animation. */
                    rsprot_pbits(&buf, 1, 1);
                    rsprot_pbits(&buf, 2, 0);
                }
                else
                {
                    rsprot_pbits(&buf, 1, 0); /* unchanged */
                }
                /* Already tracked: neither latch is re-emitted. This branch is
                 * the one that used to state only the face latch, and left the
                 * type latch reading whatever was on the stack. */
                if( extended )
                    npc_queue_push(queued, &queued_count, slot, 0, 0);
            }
        }

        /* The player's OWN zones, not a tile box around them. See
         * ToriRSServer_ZoneNpcsActive: a raw box reaches outside the build area
         * near its edge, and an npc the client has no scene for is placed at a
         * coordinate that does not exist for it. */
        nearby_count = ToriRSServer_PlayerzonemapNpcs(player, view_tiles, nearby,
                                         TORIRSSERVER_TRACKED_NPC_MAX);
        /* No deckhands here: a deck is a world of its own, told in its own
         * NPC_INFO (npc_info_encode_decks), as the reference keeps an npc list
         * per World. Projecting them into this stream left a hull's motion with
         * no way to be said but remove-and-re-add, every tick it sailed. */
        for( int i = 0; i < nearby_count; i++ )
        {
            int slot = nearby[i];
            struct ToriRSServerNpc* npc = &srv->npcs[slot];
            int dx;
            int dz;
            int view_dx;
            int view_dz;

            if( !npc->active || !ToriRSServer_WorldNpcVisibleTo(srv, npc, player) ||
                player->npc_tracked[slot] || ToriRSServer_VesselAtTile(srv, npc->x, npc->z) )
                continue;
            /* Observed against observed. For everything off a deck these are
             * x/z and this is the arithmetic that was always here; for a
             * deckhand it is the projected tile, which is the only position
             * the shore player's build area has a square for. */
            dx = npc->obs_x - player->obs_x;
            dz = npc->obs_z - player->obs_z;
            ToriRSServer_NpcViewDeltas(npc, player, &view_dx, &view_dz);
            /*
             * The SAME radius and the SAME measure the high-resolution loop
             * keeps at, and it has to be. The 6-bit delta could carry +-31, but
             * an npc added at 20 tiles is out of range on the very next tick, so
             * it is removed, re-added, removed... every tick, and never renders.
             * The wire's capacity is not the view distance.
             */
            /* The plane, here rather than in the candidate set. The area is a
             * *subscription* and it spans all four on purpose — a loc change
             * one storey up still has to reach this client — so the entity
             * streams, which are single-plane, filter at the point of use.
             * The OBSERVED plane: a deckhand's own level is a pool storey and
             * means nothing to a shore player — the hull's is what they share. */
            if( npc->obs_level != player->obs_level )
                continue;
            if( view_dx > view_tiles || view_dz > view_tiles )
                continue;
            /*
             * And what the record can actually say. The deltas written below are
             * from the npc's ORIGIN, so a footprint in view at 15 puts the
             * origin as far as 15 + (TORIRSSERVER_NPC_SIZE_MAX - 1); 6 signed bits
             * stop at 31. The two constants are chosen so this cannot fire —
             * it is here so that if either moves, a boss goes missing with a
             * line in the log rather than silently landing 64 tiles away.
             */
            if( dx < -32 || dx > 31 || dz < -32 || dz > 31 )
            {
                fprintf(stderr,
                        "torirsserver: npc %d (type %d, size %d) is in view at %d,%d but its "
                        "origin delta %d,%d does not fit the v5 add; not sent\n",
                        slot, npc->type, npc->size, npc->obs_x, npc->obs_z, dx, dz);
                continue;
            }
            if( kept_count >= TORIRSSERVER_TRACKED_NPC_MAX )
                break;
            adds[add_count++] = slot;
            player->npc_tracked[slot] = 1;
            kept_generation[kept_count] = npc->generation;
            kept[kept_count++] = slot;
        }

        for( int i = 0; i < add_count; i++ )
        {
            int slot = adds[i];
            int client_slot = ToriRSServer_SlotMapAcquire(player, slot);
            struct ToriRSServerNpc* npc = &srv->npcs[slot];
            /* The same measure the range test above admitted it on, and it has
             * to be — see the candidate query. Observed, so a deckhand is
             * placed where the hull carries it rather than in the pool. */
            int dx = npc->obs_x - player->obs_x;
            int dz = npc->obs_z - player->obs_z;

            int const jump = npc_add_jump_bit(npc, npc_slot_listed(rejumped, rejumped_count, slot));
            int const force_type = npc_add_requires_transformation(npc);
            /* A client walking the npc it has still has its facing and the rest. */
            int const extended = npc_extended_pending_v5(player, npc, jump) || force_type;

            /*
             * The client's name for this npc, 16 bits.
             *
             * The width is the deob's, not a choice: rev 239's low-resolution
             * loop reads `byte var20 = 16; ... gBits(var20)` and terminates on
             * `(1 << 16) - 1`, and its readable-bits guard is `var20 + 12`.
             * The value is this client's, not the world's — see
             * struct ToriRSServerPlayerSlotMap.
             */
            /*
             * The record (npc_put_add_record): this client's 16-bit name for
             * the npc -- the deob's `gBits(16)`, terminated on 0xFFFF -- then
             * the deltas, the facing the client applies ONLY on an add (an npc
             * that enters view facing the wrong way stays that way until it
             * walks), the jump bit and the type, in the recipient revision's
             * order and widths.
             */
            npc_put_add_record(&buf, player, npc, client_slot, extended, jump, dx, dz);
            if( extended )
                npc_queue_push(queued, &queued_count, slot, jump, force_type);
        }
        for( int i = 0; i < rejumped_count; i++ )
        {
            if( !player->npc_tracked[rejumped[i]] )
                ToriRSServer_SlotMapReleaseWhy(player, rejumped[i], "tele (not re-added this tick)");
        }

        /* Encode the byte-aligned tail separately. Whether a sentinel is
         * needed depends on its exact size, which cannot be inferred from the
         * number of queued NPCs: a bare zero mask is one byte while SAY,
         * hitmarks and spotanims are variable-length blocks. */
        memset(extended_data, 0, sizeof(extended_data));
        rsprot_buf_wrap(&extended_buf, extended_data, sizeof(extended_data));
        for( int i = 0; i < queued_count; i++ )
            put_npc_extended_for(&extended_buf, player, &srv->npcs[queued[i].slot],
                                queued[i].force_face, queued[i].force_type);

        /*
         * The terminator, only when the golden client's low-resolution guard
         * can actually reach it.
         *
         * The client's low-resolution loop has two exits and the sentinel is
         * the second one: it first checks `readableBits() >= 16 + 12` and
         * returns if the buffer cannot hold another record, and only then reads
         * a slot and compares it to 0xFFFF. `readableBits()` spans the WHOLE
         * remaining packet, including the extended-info section, so the sentinel
         * is what stops it from reading extended-info bytes as another add.
         *
         * With nothing after the bit section there is nothing to stop: byte
         * alignment leaves at most 7 bits, the first check ends the loop, and a
         * sentinel written anyway is 16 bits the client never consumes. It then
         * fails its own end-of-packet check -- which is how the unconditional
         * version was found:
         *
         *     Client error: 85,28,74,147,...
         *     RuntimeException: 145,147
         *
         * 145 bytes read of the 147 sent, and the two were the sentinel.
         *
         * The guard is not "does extended info exist". It is exactly
         * `readableBits >= 16 + 12`. With 13 tracked NPCs, one NOMOVE extended
         * update leaves the bit cursor at 45 and a one-byte mask after three
         * padding bits: 11 readable bits without a sentinel, but only 27 even
         * after adding one. The client exits before reading the sentinel and
         * then decodes the 0xffff sentinel as the mask, producing a framing error on
         * the literal nine-byte packet. Mirror the guard instead.
         */
        if( rsprot_npc_info_tail_needs_sentinel(buf.bit_wpos, extended_buf.wpos) )
            rsprot_pbits(&buf, 16, 0xffff);
        rsprot_buf_bit_end(&buf);

        /*
         * The extended blocks, byte-aligned, in the order the bit section
         * queued them -- high resolution first, then the entering-view adds.
         * Nothing on the wire says which npc a block belongs to; the client
         * replays its own queue, so the two orders have to be the same walk.
         */
        rsprot_pdata(&buf, extended_data, extended_buf.wpos);

        if( getenv("TORIRSSERVER_NPC_INFO_DEBUG") )
        {
            size_t const len = buf.wpos;
            fprintf(stderr,
                    "torirsserver: NPC_INFO v5 tracked=%d kept=%d added=%d extended=%d len=%zu hex=",
                    player->tracked_count, kept_count, add_count, queued_count, len);
            for( size_t i = 0; i < len; i++ )
                fprintf(stderr, "%02x", buf.data[i]);
            fputc('\n', stderr);
        }
        flush(player, &buf, OP_NPC_INFO, 2);
        memcpy(player->tracked, kept, sizeof(int) * (size_t)kept_count);
        memcpy(
            player->tracked_generation,
            kept_generation,
            sizeof(int) * (size_t)kept_count);
        player->tracked_count = kept_count;
        npc_view_radius_update(player, kept_count);
        npc_info_encode_decks(player);
        return;
    }
    open_packet(&buf, 8192);
    rsprot_buf_bit_begin(&buf);

    /* --- tracked npcs, in the client's list order --- */
    rsprot_pbits(&buf, 8, player->tracked_count);
    for( int i = 0; i < player->tracked_count; i++ )
    {
        int slot = player->tracked[i];
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int dx = npc->x - player->x;
        int dz = npc->z - player->z;
        /* Level is part of range, the same way it is in `player_in_view`. It
         * was not, which was invisible while the entering-view scan was flat and
         * ignored level too; now that the candidates come from the ZoneMap —
         * which is keyed by level — an npc left tracked across a climb could
         * never be re-added, only re-encoded forever. */
        /*
         * The ORIGIN corner, deliberately, where the v5 encoder above measures
         * the footprint. This revision's add carries 5-bit signed deltas from
         * the origin — -16..15, and no room at all for the 15 + (size - 1) a
         * footprint measure reaches. Keeping a sized npc past what the add can
         * re-express means it is dropped on the tick it leaves and can never
         * come back, which is worse than losing it early. Large npcs on the
         * classic wire want a wider add field, not a wider keep test.
         */
        /*
         * The generation term catches a slot `npc_spawn` handed to a
         * different npc since this list was last written (same-tick despawn +
         * respawn — see `tracked_generation`'s comment on the struct). Without
         * it this branch cannot tell "still the npc I was tracking" from
         * "something else lives here now" and reads the new occupant as an
         * ordinary continuation of the old one — including its masks, so a
         * same-tick hit on the new npc renders on the client's stale entity.
         */
        int in_range = npc->active && ToriRSServer_WorldNpcVisibleTo(srv, npc, player) &&
                       npc->level == player->level &&
                       npc->generation == player->tracked_generation[i] && dx >= -15 &&
                       dx <= 15 && dz >= -15 && dz <= 15;
        int extended = npc_extended_pending(npc);

        /*
         * `tele` is the npc half of the player section's `place_dirty`, and it
         * is here for the same reason: this section's four movement ops are
         * "nothing", one step, two steps, and remove, so a teleport *is* a
         * remove — and the entering-view loop below re-adds the npc, in the
         * same packet, at its new tile. Phase 8 refiles the ZoneMap before
         * anything is encoded, so the scan finds it there.
         *
         * Without this the observer's copy stays where the npc was until it
         * takes a step, and then walks on from the wrong tile — while the
         * server routes clicks to the tile it is really standing on. That is
         * an npc answering from somewhere other than where it is drawn.
         */
        if( !in_range || npc->tele )
        {
            /* Move op 3 removes the npc from the client's list. It is the one
             * op that does not keep the slot, so it must not be counted into
             * the new tracked order. */
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 3);
            player->npc_tracked[slot] = 0;
            ToriRSServer_SlotMapReleaseWhy(
                player, slot,
                !npc->active                  ? "npc inactive"
                : npc->level != player->level ? "level changed"
                : npc->generation != player->tracked_generation[i]
                    ? "generation changed (slot reused by a different npc)"
                : !in_range ? "out of view range"
                            : "tele (teleport forces re-add)");
            continue;
        }

        kept_generation[kept_count] = npc->generation;
        kept[kept_count++] = slot;
        if( npc->run_dir >= 0 )
        {
            /* Two tiles this tick — see the v5 encoder above. */
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 2);
            rsprot_pbits(&buf, 3, npc->step_dir);
            rsprot_pbits(&buf, 3, npc->run_dir);
            rsprot_pbits(&buf, 1, extended);
        }
        else if( npc->step_dir >= 0 )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 1);
            rsprot_pbits(&buf, 3, npc->step_dir);
            rsprot_pbits(&buf, 1, extended);
        }
        else if( extended )
        {
            rsprot_pbits(&buf, 1, 1);
            rsprot_pbits(&buf, 2, 0);
        }
        else
        {
            rsprot_pbits(&buf, 1, 0);
        }
        if( extended )
            npc_queue_push(queued, &queued_count, slot, 0, 0);
    }

    /*
     * --- npcs entering view ---
     *
     * The candidate set comes from the ZoneMap: the npcs standing in the zones
     * the add radius touches, which is at most 5x5 zones. It used to be every
     * slot in the world, per player, per tick — the scan that made the npc cap
     * and the wire's tracked-count field the same number (torirs_server.h).
     *
     * The zone query is coarse (a zone is 8 tiles, the radius is 15) so the
     * exact range test below still decides; what changed is how many npcs it is
     * asked about.
     */
    /* Same query as the v5 path above — the two encoders differ in how they
     * spell an add, not in who they ask about. The query answers on footprints,
     * so it can hand this loop a sized npc whose origin is further out than the
     * 5-bit delta reaches; the origin test below is what turns that down, for
     * the reason given at the high-resolution loop. */
    nearby_count = ToriRSServer_PlayerzonemapNpcs(player, TORIRSSERVER_NPC_VIEW_TILES, nearby,
                                     TORIRSSERVER_TRACKED_NPC_MAX);
    for( int i = 0; i < nearby_count; i++ )
    {
        int slot = nearby[i];
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int dx, dz;
        if( !npc->active || !ToriRSServer_WorldNpcVisibleTo(srv, npc, player) ||
            player->npc_tracked[slot] )
            continue;
        dx = npc->x - player->x;
        dz = npc->z - player->z;
        /* Plane at the point of use — see the v5 path above. */
        if( npc->level != player->level )
            continue;
        if( dx < -TORIRSSERVER_NPC_VIEW_TILES || dx > TORIRSSERVER_NPC_VIEW_TILES ||
            dz < -TORIRSSERVER_NPC_VIEW_TILES || dz > TORIRSSERVER_NPC_VIEW_TILES )
            continue;
        /* The tracked count is 8 bits, so 255 is the ceiling the *stream* has —
         * nothing to do with how many npcs the world holds. */
        if( kept_count >= TORIRSSERVER_TRACKED_NPC_MAX )
            break;

        /* Slot and type at the revision's own widths — 14 and 14 here
         * (TORIRSSERVER_NPC_TYPE_BITS for the type). Then 5-bit signed deltas from
         * the local
         * player and 1-bit "extended info follows". No jump bit — unlike the
         * player stream's new-entity record. */
        {
            int force_face = npc->face_entity != -1;
            int force_type = npc_add_requires_transformation(npc);
            int extended = npc_extended_pending(npc) || force_face || force_type;

            /* This client's name for the npc, same as the v5 path — the
             * classic client keys its npc table by this index too, it is just
             * 14 bits wide instead of 16. */
            if( os1 )
            {
                /* Revision 1's add (Client.getNpcPosNewVis): a 15-bit slot,
                 * the 3-bit facing, dz, extended, jump, the 14-bit type, dx. */
                rsprot_pbits(&buf, 15, ToriRSServer_SlotMapAcquire(player, slot));
                rsprot_pbits(&buf, 3, npc->face_dir & 7);
                rsprot_pbits(&buf, 5, dz & 0x1f);
                rsprot_pbits(&buf, 1, extended);
                rsprot_pbits(&buf, 1, 1);
                rsprot_pbits(&buf, 14, npc_initial_wire_type(npc) & 0x3fff);
                rsprot_pbits(&buf, 5, dx & 0x1f);
            }
            else
            {
                rsprot_pbits(&buf, TORIRSSERVER_NPC_SLOT_BITS, ToriRSServer_SlotMapAcquire(player, slot));
                rsprot_pbits(&buf, TORIRSSERVER_NPC_TYPE_BITS, npc_initial_wire_type(npc));
                rsprot_pbits(&buf, 5, dx & 0x1f);
                rsprot_pbits(&buf, 5, dz & 0x1f);
                rsprot_pbits(&buf, 1, extended);
            }
            if( extended )
                npc_queue_push(queued, &queued_count, slot, force_face, force_type);
        }
        player->npc_tracked[slot] = 1;
        kept_generation[kept_count] = npc->generation;
        kept[kept_count++] = slot;
    }

    if( os1 )
    {
        /*
         * Revision 1 reads adds `while (bitsLeft(psize) >= 27)`, where the
         * bits left run to the end of the PACKET, extended blocks included. So
         * the 15-bit terminator is written only when the client will read it:
         * written when there is room, it is consumed; written when there is
         * not, it is left over as the extended block's first byte. Encode the
         * blocks first to know their length.
         */
        uint8_t extended_data[4096];
        struct RsprotBuf extended_buf;
        int32_t p;
        int32_t with_terminator;

        rsprot_buf_wrap(&extended_buf, extended_data, sizeof(extended_data));
        for( int i = 0; i < queued_count; i++ )
            put_npc_extended_os1(&extended_buf, player, &srv->npcs[queued[i].slot],
                                 queued[i].force_face, queued[i].force_type);
        assert(rsprot_buf_ok(&extended_buf));
        p = buf.bit_wpos;
        with_terminator = ((p + 15 + 7) / 8) * 8 + 8 * extended_buf.wpos - p;
        if( with_terminator >= 27 )
            rsprot_pbits(&buf, 15, 32767);
        rsprot_buf_bit_end(&buf);
        rsprot_pdata(&buf, extended_data, extended_buf.wpos);
    }
    else
    {
        rsprot_pbits(&buf, TORIRSSERVER_NPC_SLOT_BITS, TORIRSSERVER_NPC_TERMINATOR);
        rsprot_buf_bit_end(&buf);

        for( int i = 0; i < queued_count; i++ )
            put_npc_extended(&buf, player, &srv->npcs[queued[i].slot], queued[i].force_face,
                             queued[i].force_type);
    }

    flush(player, &buf, OP_NPC_INFO, 2);

    memcpy(player->tracked, kept, sizeof(int) * (size_t)kept_count);
    memcpy(
        player->tracked_generation,
        kept_generation,
        sizeof(int) * (size_t)kept_count);
    player->tracked_count = kept_count;
}

/* ------------------------------------------------------------------ */
/* Capture                                                             */
/* ------------------------------------------------------------------ */

void
ToriRSServer_CaptureBegin(
    struct ToriRSServer* srv,
    struct ToriRSServerCapture* capture)
{
    ToriRSServer_CaptureReset(capture);
    srv->capture = capture;
}

void
ToriRSServer_CaptureEnd(struct ToriRSServer* srv)
{
    srv->capture = NULL;
}

void
ToriRSServer_CaptureReset(struct ToriRSServerCapture* capture)
{
    capture->count = 0;
    capture->overflow = 0;
}


int
ToriRSServer_CaptureFind(
    const struct ToriRSServerCapture* capture,
    int opcode,
    int from)
{
    for( int i = from < 0 ? 0 : from; i < capture->count; i++ )
    {
        if( capture->packets[i].opcode == opcode )
            return i;
    }
    return -1;
}

/*
 * The same search by CANONICAL name, which is what a revision-independent
 * assertion wants.
 *
 * `ToriRSServer_CaptureFind` matches the number that went on the wire, and that
 * number is different in every revision this server speaks. Most of the
 * selftest is written in rev-230 numbers — the wire adapter's own note says so
 * — so those stanzas assert nothing at revision 239: `IF_SETEVENTS` goes out as
 * 108 while the assertion looks for 47. The skill guide's 102 failures were 24
 * cells x 4 assertions all missing that way, against a server that had sent
 * exactly the right packets.
 *
 * Not done by translating inside `ToriRSServer_CaptureFind`, which is the obvious
 * shape and is wrong: a handful of stanzas (`rev239 interface writer bytes`)
 * stand up a revision-239 player on purpose and their numbers really are 239
 * numbers. Callers say which they mean.
 */
int
ToriRSServer_CaptureFindNamed(
    const struct ToriRSServerCapture* capture,
    int pkt_name,
    int from)
{
    for( int i = from < 0 ? 0 : from; i < capture->count; i++ )
    {
        if( capture->packets[i].name == pkt_name )
            return i;
    }
    return -1;
}

/*
 * The same ordering test by CANONICAL name.
 *
 * `ToriRSServer_CaptureHasSequence` matches wire numbers, which are a different
 * set per revision — so a sequence written in 230's numbers asserts nothing at
 * 239, silently, exactly as the single-packet search did.
 */
int
ToriRSServer_CaptureHasSequenceNamed(
    const struct ToriRSServerCapture* capture,
    const int* pkt_names,
    int count)
{
    int at = 0;

    for( int i = 0; i < count; i++ )
    {
        at = ToriRSServer_CaptureFindNamed(capture, pkt_names[i], at);
        if( at < 0 )
            return 0;
        at++;
    }
    return 1;
}

int
ToriRSServer_CaptureHasSequence(
    const struct ToriRSServerCapture* capture,
    const int* opcodes,
    int count)
{
    int at = 0;

    /* Order matters, adjacency does not: a tick interleaves packets from
     * several phases, and a test that demanded adjacency would break every time
     * an unrelated encoder was added. */
    for( int i = 0; i < count; i++ )
    {
        at = ToriRSServer_CaptureFind(capture, opcodes[i], at);
        if( at < 0 )
            return 0;
        at++;
    }
    return 1;
}
