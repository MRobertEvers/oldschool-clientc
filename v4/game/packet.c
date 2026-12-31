/* One packet of the server: a Task on the main strand that is over in its first step. */
#include "game/core.h"
#include "game/device_lock.h"
#include "game/game_core.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "scheduler/game_core_scheduler.h"
#include "session/packet_names.h"
#include "session/session.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_Packet
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct RevPacket packet;
};

void
GameCore_EndServerTick(struct GameCore* core)
{
    core->server_tick_count++;
    GameCore_NotifyPluginsTick(core);
}

static bool
handle_session_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    switch( packet->packet_type )
    {
    case PKT_NAME_SERVER_TICK_END:
        GameCore_EndServerTick(core); /* World was told already */
        return true;
    case PKT_NAME_LOGOUT:
    case PKT_NAME_LOGOUT_WITHREASON:
    case PKT_NAME_LOGOUT_TRANSFER:
        Session_HandleLogoutPacket(core->session, packet);
        GameCore_HandleSessionEvents(core);
        return true;
    case PKT_NAME_SEND_PING:
        SESSION_SEND(
            core->session,
            net_out_send_ping_reply(
                net->rev,
                net->opcode_cipher,
                buf,
                sizeof(buf),
                packet->_send_ping.value1,
                packet->_send_ping.value2,
                (int)(1000000u / GameCore_FrameDurationUs(core))));
        return true;
    /* The real client reads these, and there is nothing to do. */
    case PKT_NAME_REFLECTION_CHECKER:
    case PKT_NAME_ACCOUNT_FLAGS:
    case PKT_NAME_HISCORE_REPLY:
    case PKT_NAME_PACKET_GROUP_START:
        return true;
    case PKT_NAME_NONE: /* a control frame: our own server's, or a recording's
                           (platform/net_replay.h) */
        if( !GameCore_HandleDeviceLockFrame(core, packet->_control) )
            GameCore_ReplayPlayerAction(core, packet->_control);
        return true;
    default:
        return false;
    }
}

static enum ToriRS_TaskStep
packet_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Packet* const self = (struct Task_Packet*)task;

    PT_BEGIN(&self->pt);
    GameCore_TranslatePacketComponents(self->core, &self->packet);
    if( !GameCore_HandleWorldPacket(self->core, &self->packet) &&
        !GameCore_HandleSoundPacket(self->core, &self->packet) &&
        !GameCore_HandleCameraPacket(self->core, &self->packet) &&
        !handle_session_packet(self->core, &self->packet) &&
        !GameCore_HandleDataPacket(self->core, &self->packet) &&
        !GameCore_HandleInterfacePacket(self->core, &self->packet) &&
        !GameCore_HandleGameframePacket(self->core, &self->packet) &&
        !GameCore_HandleScriptPacket(self->core, &self->packet) )
        if( self->core->unhandled_packets[self->packet.packet_type]++ == 0 )
            TORIRS_ERR(
                "packets: nobody takes %s\n", Session_GetPacketName(self->packet.packet_type));
    PT_END(&self->pt);
}

static void
packet_free(struct ToriRS_Task* task)
{
    struct Task_Packet* const self = (struct Task_Packet*)task;

    gameproto_free(&self->packet);
    ToriMem_Free(ToriMem_Session(), self);
}

static struct ToriRS_TaskVTable const k_packet = { .step = packet_step, .free = packet_free };

struct ToriRS_Task*
CreateTask_Packet(
    struct GameCore* core,
    struct RevPacket* packet)
{
    struct Task_Packet* const self = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*self));

    assert(self);
    assert(core);
    assert(packet);
    self->task.vtable = &k_packet;
    snprintf(
        self->task.name, sizeof(self->task.name), "%s", Session_GetPacketName(packet->packet_type));
    self->core = core;
    self->packet = *packet;
    memset(packet, 0, sizeof(*packet));
    PT_INIT(&self->pt);
    return &self->task;
}

void
GameCore_PrintUnhandledPackets(struct GameCore const* core)
{
    assert(core);
    for( int name = 0; name < PKT_NAME_COUNT; name++ )
        if( core->unhandled_packets[name] > 0 )
            TORI_TELEM_LINE(
                EXIT_DUMP,
                "packets: nobody took %u of %s\n",
                core->unhandled_packets[name],
                Session_GetPacketName(name));
}
