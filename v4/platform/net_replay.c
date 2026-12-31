#include "platform/net_replay.h"

#include "cmd/cmdbus.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/isaac.h"
#include "net/net.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "net/rev/revpacket.h"
#include "net/rsprox_recording.h"
#include "net/torirs_control.h"
#include "platform/net_transport.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <string.h>

/* The login's prots and replies, as a server has them. */
#define LOGIN_INIT_GAME_CONNECTION 14
#define LOGIN_GAMELOGIN 16
#define LOGIN_GAMERECONNECT 18
#define LOGINRES_OK 2
#define LOGINRES_OK_LENGTH 37 /* its body and the 3 RSProt has always added */
#define LOGINRES_OK_BODY 34

#define CYCLE_MS 20
/* A longer silence in a recording is cut to this. */
#define MAX_GAP_MS 5000

enum ReplayPhase
{
    REPLAY_IDLE,        /* no connection */
    REPLAY_AWAIT_INIT,  /* connected: INIT_GAME_CONNECTION is next */
    REPLAY_AWAIT_LOGIN, /* then the login block */
    REPLAY_AWAIT_GAME,  /* answered: the client is about to enter the game stream */
    REPLAY_PLAYING,
    REPLAY_ENDED,
};

struct ByteBuffer
{
    uint8_t* data;
    int count;
    int capacity;
};

struct NetReplay
{
    struct NetTransport base;
    struct RsproxRecording recording;
    struct GameProtoRevTable const* rev;
    enum ReplayPhase phase;
    int status; /* as last reported; -1: not yet */

    struct ByteBuffer from_client; /* of the login. What it sends in the game is not read */
    struct ByteBuffer to_client;   /* enciphered, from `to_client_at` on not yet on the bus */
    int to_client_at;
    struct Isaac* cipher;

    int next;             /* the next frame of the recording */
    int next_input;       /* and of what its player sent */
    int group_bytes_left; /* above 0: bytes of a PACKET_GROUP still to come. The client counts them,
                           * so nothing may come in between */
    bool window_mode_sent;
    int sent;
    uint64_t cycle;
    uint64_t began;      /* the cycle the game stream began in */
    uint64_t skipped_ms; /* cut out of the recording so far */
};

static struct NetTransportVTable const k_replay_table;

static struct NetReplay*
to_net_replay(struct NetTransport* transport)
{
    assert(transport);
    assert(transport->vtable == &k_replay_table);
    return (struct NetReplay*)transport;
}

static void
append_bytes(
    struct ByteBuffer* bytes,
    uint8_t const* data,
    int count)
{
    if( bytes->count + count > bytes->capacity )
    {
        bytes->capacity = (bytes->count + count) * 2 + 1024;
        bytes->data = ToriMem_Realloc(ToriMem_Net(), bytes->data, (size_t)bytes->capacity);
        assert(bytes->data);
    }
    if( count > 0 )
        memcpy(bytes->data + bytes->count, data, (size_t)count);
    bytes->count += count;
}

static void
remove_front_bytes(
    struct ByteBuffer* bytes,
    int count)
{
    assert(count <= bytes->count);
    memmove(bytes->data, bytes->data + count, (size_t)(bytes->count - count));
    bytes->count -= count;
}

static void
send_status(
    struct NetReplay* self,
    struct ToriRS_CmdBus* bus,
    int status)
{
    if( self->status == status )
        return;
    self->status = status;
    CmdBus_PushNetStatus(bus, status);
}

static void
reset_session(struct NetReplay* self)
{
    self->phase = REPLAY_IDLE;
    self->from_client.count = 0;
    self->to_client.count = 0;
    self->to_client_at = 0;
    self->next = 0;
    self->next_input = 0;
    self->group_bytes_left = 0;
    self->window_mode_sent = false;
    self->sent = 0;
    self->skipped_ms = 0;
}

/* ---- the login ---- */

/* The slot the recorder had, a member; no authenticator, no staff level, no hashes. */
static void
write_login_reply(struct NetReplay* self)
{
    int const slot = self->recording.local_player_index;
    uint8_t ok[2 + LOGINRES_OK_BODY] = { LOGINRES_OK, LOGINRES_OK_LENGTH };

    assert(slot >= 0);
    ok[9] = (uint8_t)(slot >> 8);
    ok[10] = (uint8_t)slot;
    ok[11] = 1;
    append_bytes(&self->to_client, ok, (int)sizeof(ok));
}

static void
step_login(
    struct NetReplay* self,
    struct ToriRS_Network const* net,
    struct ToriRS_CmdBus* bus)
{
    struct ByteBuffer* const in = &self->from_client;

    if( self->phase == REPLAY_AWAIT_INIT && in->count >= 1 )
    {
        uint8_t const session_id[9] = { 0 }; /* a status of 0 and any id: nothing hangs on it */

        if( in->data[0] != LOGIN_INIT_GAME_CONNECTION )
        {
            TORIRS_ERR("replay: the client opened with %d, not a login\n", in->data[0]);
            send_status(self, bus, TORIRS_NET_STATUS_FAILED);
            reset_session(self);
            return;
        }
        remove_front_bytes(in, 1);
        append_bytes(&self->to_client, session_id, (int)sizeof(session_id));
        self->phase = REPLAY_AWAIT_LOGIN;
    }
    if( self->phase == REPLAY_AWAIT_LOGIN && in->count >= 3 )
    {
        int const length = in->data[1] << 8 | in->data[2];

        if( in->data[0] != LOGIN_GAMELOGIN && in->data[0] != LOGIN_GAMERECONNECT )
        {
            TORIRS_ERR("replay: login prot %d is none the recording's revision has\n", in->data[0]);
            send_status(self, bus, TORIRS_NET_STATUS_FAILED);
            reset_session(self);
            return;
        }
        if( in->count < 3 + length )
            return;
        write_login_reply(self);
        self->phase = REPLAY_AWAIT_GAME;
    }
    if( self->phase == REPLAY_AWAIT_GAME && net->state == TORIRS_NET_GAME && net->has_prev_seed )
    {
        /* The seed is in the login block under RSA; the client is in this process, and says. */
        int seed[4];

        for( int i = 0; i < 4; i++ )
            seed[i] = net->prev_seed[i] + 50;
        isaac_seed(self->cipher, seed, 4);
        self->began = self->cycle;
        self->phase = REPLAY_PLAYING;
        TORI_TELEM_LINE(
            DEBUG_TRACE,
            "replay: in the game at cycle %llu; %d packets, %d server ticks\n",
            (unsigned long long)self->cycle,
            self->recording.frame_count,
            self->recording.tick_count);
    }
}

/* ---- the game stream ---- */

static void
send_byte(
    struct NetReplay* self,
    int value)
{
    uint8_t const byte = (uint8_t)value;

    append_bytes(&self->to_client, &byte, 1);
}

static void
send_packet(
    struct NetReplay* self,
    int opcode,
    uint8_t const* payload,
    int length)
{
    int const size = self->rev->packetin_size(opcode);

    if( opcode >= 0x80 )
    {
        send_byte(self, (opcode >> 8 | 0x80) + isaac_next(self->cipher));
        send_byte(self, (opcode & 0xff) + isaac_next(self->cipher));
    }
    else
        send_byte(self, opcode + isaac_next(self->cipher));
    if( size == PKTIN_LENGTH_VARU16 )
        send_byte(self, length >> 8);
    if( size == PKTIN_LENGTH_VARU16 || size == PKTIN_LENGTH_VARU8 )
        send_byte(self, length);
    else
        assert(size == length);
    append_bytes(&self->to_client, payload, length);
}

/* v3's frames between the packets (net/torirs_control.h), for what no server says. */
static void
send_control(
    struct NetReplay* self,
    int type,
    uint8_t const* payload,
    int length)
{
    uint8_t header[TORIRS_CONTROL_HEADER_BYTES];

    send_byte(self, (TORIRS_CONTROL_ESCAPE >> 8 | 0x80) + isaac_next(self->cipher));
    send_byte(self, (TORIRS_CONTROL_ESCAPE & 0xff) + isaac_next(self->cipher));
    torirs_control_put_header(header, type, length);
    append_bytes(&self->to_client, header, TORIRS_CONTROL_HEADER_BYTES);
    append_bytes(&self->to_client, payload, length);
}

static int
read_group_length(
    struct NetReplay const* self,
    struct RsproxRecordingFrame const* start)
{
    struct RevPacket packet = { 0 };
    int const good = self->rev->parse_wire(
        self->rev,
        start->opcode,
        self->recording.data + start->offset,
        (int)start->length,
        &packet);

    assert(good > 0);
    (void)good;
    return packet._packet_group_start.length;
}

static void
send_window_mode(
    struct NetReplay* self,
    int mode)
{
    uint8_t payload[TORIRS_CONTROL_REPLAY_WINDOW_BYTES];

    if( mode > 0 )
        send_control(
            self,
            TORIRS_CONTROL_REPLAY_WINDOW,
            payload,
            torirs_control_replay_window_encode(mode, payload));
}

static void
send_prompt_answered(
    struct NetReplay* self,
    int opcode)
{
    static int const answers[] = { PKTOUT_NAME_RESUME_P_OBJDIALOG,
                                   PKTOUT_NAME_RESUME_P_COUNTDIALOG,
                                   PKTOUT_NAME_RESUME_P_COUNTDIALOG_LONG,
                                   PKTOUT_NAME_RESUME_P_NAMEDIALOG,
                                   PKTOUT_NAME_RESUME_P_STRINGDIALOG };
    uint8_t payload[TORIRS_CONTROL_REPLAY_DIALOG_BYTES];

    for( size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++ )
        if( self->rev->packetout_code(answers[i]) == opcode )
            send_control(
                self,
                TORIRS_CONTROL_REPLAY_DIALOG,
                payload,
                torirs_control_replay_dialog_encode(answers[i], payload));
}

/* What the player did himself, behind the packet it followed: he answered a prompt, which closed by
 * that, and he changed his window's class. A phone says another thing with the same packet. */
static void
send_player_actions(struct NetReplay* self)
{
    struct RsproxRecording const* const recording = &self->recording;
    bool const desktop = !RsproxRecording_Mobile(recording);

    if( self->group_bytes_left > 0 )
        return;
    if( desktop && !self->window_mode_sent )
        send_window_mode(self, RsproxRecording_WindowModeBefore(recording, self->rev, 0));
    self->window_mode_sent = true;
    while( self->next_input < recording->client_packet_count &&
           recording->inputs[self->next_input].frame <= self->next )
    {
        int const at = self->next_input++;

        send_prompt_answered(self, recording->inputs[at].opcode);
        if( desktop )
            send_window_mode(self, RsproxRecording_InputWindowMode(recording, self->rev, at));
    }
}

static void
end_session(
    struct NetReplay* self,
    int last_name)
{
    if( last_name != PKT_NAME_LOGOUT && last_name != PKT_NAME_LOGOUT_WITHREASON &&
        last_name != PKT_NAME_LOGOUT_TRANSFER )
        send_packet(self, self->rev->packetin_wire(PKT_NAME_LOGOUT), NULL, 0);
    self->phase = REPLAY_ENDED;
    TORI_TELEM_LINE(
        DEBUG_TRACE,
        "replay: over at cycle %llu, %d of %d packets sent\n",
        (unsigned long long)self->cycle,
        self->sent,
        self->recording.frame_count);
}

/* Every packet that is due by this cycle, but no more than one server tick's end: the client's
 * state is compared after each (compare/digest.h: THE MOMENT). */
static void
send_due_packets(struct NetReplay* self)
{
    struct RsproxRecording const* const recording = &self->recording;
    uint64_t now_ms = (self->cycle - self->began) * CYCLE_MS + self->skipped_ms;
    int waiting;
    int name = -1;

    if( self->to_client_at < self->to_client.count )
        return; /* the bus was full */
    for( ;; )
    {
        struct RsproxRecordingFrame const* const frame = &recording->frames[self->next];

        send_player_actions(self);
        if( name == PKT_NAME_SERVER_TICK_END )
            return;
        if( self->next == recording->frame_count )
            break;
        if( frame->t_ms > now_ms )
        {
            uint64_t const before = self->next > 0 ? recording->frames[self->next - 1].t_ms : 0;

            if( now_ms < before + MAX_GAP_MS )
                return;
            self->skipped_ms += frame->t_ms - now_ms;
            now_ms = frame->t_ms;
        }
        if( frame->opcode == RSPROX_RECORDING_RECONNECT )
            break;
        self->next++;
        /* RSProx's own mark; the client counts a group's bytes itself. */
        if( frame->opcode == RSPROX_RECORDING_PACKET_GROUP_END )
            continue;
        waiting = self->to_client.count;
        send_packet(self, frame->opcode, recording->data + frame->offset, (int)frame->length);
        self->group_bytes_left -= self->to_client.count - waiting;
        self->sent++;
        name = self->rev->packetin_code(frame->opcode);
        if( name == PKT_NAME_PACKET_GROUP_START )
            self->group_bytes_left = read_group_length(self, frame);
        if( name == PKT_NAME_LOGOUT_TRANSFER )
            break;
    }
    end_session(self, name);
}

/* ---- the transport ---- */

static void
read_client_output(
    struct NetReplay* self,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus)
{
    struct ToriRS_CmdHeader header;
    uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( ToriRS_Network_PopOut(net, &header, payload) )
    {
        if( header.type == TORIRS_NET_OUT_CONNECT )
        {
            reset_session(self);
            self->phase = REPLAY_AWAIT_INIT;
            self->status = -1;
            send_status(self, bus, TORIRS_NET_STATUS_CONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_DISCONNECT )
        {
            reset_session(self);
            send_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
        }
        else if( self->phase > REPLAY_IDLE && self->phase < REPLAY_AWAIT_GAME )
            append_bytes(&self->from_client, payload, header.length);
    }
}

/* As much as the bus has room for; the rest at the next poll. */
static void
push_to_bus(
    struct NetReplay* self,
    struct ToriRS_CmdBus* bus)
{
    struct ByteBuffer* const out = &self->to_client;

    while( self->to_client_at < out->count )
    {
        int const left = out->count - self->to_client_at;
        uint16_t const piece =
            (uint16_t)(left < TORIRS_CMD_MAX_PAYLOAD ? left : TORIRS_CMD_MAX_PAYLOAD);

        if( !CmdBus_CanPush(bus, piece) )
            return;
        CmdBus_Push(bus, TORIRS_CMD_NET_RECV, out->data + self->to_client_at, piece);
        self->to_client_at += piece;
    }
    out->count = 0;
    self->to_client_at = 0;
}

static void
replay_poll(
    struct NetTransport* transport,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus)
{
    struct NetReplay* const self = to_net_replay(transport);

    assert(net);
    assert(bus);
    read_client_output(self, net, bus);
    if( self->phase > REPLAY_IDLE && self->phase < REPLAY_PLAYING )
        step_login(self, net, bus);
    if( self->phase == REPLAY_PLAYING )
        send_due_packets(self);
    push_to_bus(self, bus);
}

static void
replay_free(struct NetTransport* transport)
{
    struct NetReplay* const self = to_net_replay(transport);

    RsproxRecording_Free(&self->recording);
    isaac_free(self->cipher);
    ToriMem_Free(ToriMem_Net(), self->from_client.data);
    ToriMem_Free(ToriMem_Net(), self->to_client.data);
    ToriMem_Free(ToriMem_Net(), self);
}

static struct NetTransportVTable const k_replay_table = {
    .poll = replay_poll,
    .free_ = replay_free,
};

struct NetTransport*
NetReplay_New(
    struct RsproxRecording* recording,
    struct GameProtoRevTable const* rev)
{
    struct NetReplay* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    assert(recording);
    assert(recording->frames);
    assert(rev);
    assert(rev->opcode_smart2);
    NetTransport_Init(&self->base, &k_replay_table);
    self->recording = *recording;
    memset(recording, 0, sizeof(*recording));
    self->rev = rev;
    self->status = -1;
    self->cipher = isaac_new(NULL, 0);
    assert(self->cipher);
    return &self->base;
}

bool
NetReplay_IsReplay(struct NetTransport const* transport)
{
    assert(transport);
    return transport->vtable == &k_replay_table;
}

void
NetReplay_SetCycle(
    struct NetTransport* transport,
    uint64_t cycle)
{
    struct NetReplay* const self = to_net_replay(transport);

    assert(cycle >= self->cycle);
    self->cycle = cycle;
}

int
NetReplay_CountPacketsSent(struct NetTransport* transport)
{
    return to_net_replay(transport)->sent;
}

bool
NetReplay_HasEnded(struct NetTransport* transport)
{
    return to_net_replay(transport)->phase == REPLAY_ENDED;
}
