#include "platform/input_replay.h"

#include "cmd/cmdbus.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct InputReplay
{
    FILE* input_file;
    FILE* sent_file;
    uint64_t now_ms;
    uint64_t began_ms; /* InputReplay_PushInput: when it was 0 */
    int phase_ms;
    uint64_t shift_ms; /* 0; once the server is dialled, `phase_ms` */
    bool ended;
};

struct InputReplay*
InputReplay_Open(
    char const* path,
    char const* sent_path,
    int phase_ms)
{
    struct InputReplay* const p = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*p));

    assert(p);
    assert(path);
    p->input_file = CmdReplay_Open(path);
    p->sent_file = sent_path ? fopen(sent_path, "wb") : NULL;
    if( p->input_file && (p->sent_file || !sent_path) )
    {
        p->phase_ms = phase_ms;
        p->now_ms = 1;
        return p;
    }
    TORIRS_ERR("torirs4: %s does not open\n", p->input_file ? sent_path : path);
    InputReplay_Close(p);
    return NULL;
}

void
InputReplay_Close(struct InputReplay* p)
{
    if( !p )
        return;
    if( p->input_file )
        fclose(p->input_file);
    if( p->sent_file )
        fclose(p->sent_file);
    ToriMem_Free(ToriMem_Process(), p);
}

static void
record_sent_bytes(
    struct InputReplay* p,
    struct ToriRS_Network* network)
{
    struct ToriRS_CmdHeader header;
    uint8_t bytes[TORIRS_CMD_MAX_PAYLOAD];

    while( CmdRing_Pop(&network->out, &header, bytes) )
        if( header.type == TORIRS_NET_OUT_SEND_DATA && p->sent_file )
            (void)fwrite(bytes, 1, header.length, p->sent_file);
}

uint64_t
InputReplay_PlayFrame(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    bool holds)
{
    assert(p);
    assert(network);
    record_sent_bytes(p, network);
    if( !holds )
        p->ended = !CmdReplay_PumpFrame(p->input_file, bus, &p->now_ms);
    if( network->state != TORIRS_NET_DISCONNECTED && p->now_ms > 1 &&
        network->conn_status == TORIRS_NET_STATUS_CONNECTED )
        p->shift_ms = (uint64_t)p->phase_ms;
    return (p->now_ms + p->shift_ms) * 1000u;
}

void
InputReplay_PushInput(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    uint64_t now_us)
{
    struct ToriRS_CmdHeader header;
    struct ToriRS_CmdFrame frame;
    uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    assert(p);
    if( p->began_ms == 0 )
        p->began_ms = now_us / 1000u;
    while( !p->ended && p->began_ms + p->now_ms <= now_us / 1000u )
    {
        if( fread(&header, sizeof(header), 1, p->input_file) != 1 ||
            fread(payload, 1, header.length, p->input_file) != header.length )
        {
            p->ended = true;
            return;
        }
        if( header.type == TORIRS_CMD_FRAME )
        {
            memcpy(&frame, payload, sizeof(frame));
            p->now_ms = frame.now_ms;
        }
        else if( header.type < TORIRS_CMD_NET_CONNECT || header.type > TORIRS_CMD_NET_STATUS )
            (void)CmdBus_Push(bus, header.type, payload, header.length);
    }
}

bool
InputReplay_HasEnded(struct InputReplay const* p)
{
    assert(p);
    return p->ended;
}
