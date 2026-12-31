#include "game/control_frames.h"

#include "game/core.h"
#include "net/isaac.h"
#include "net/torirs_control.h"
#include "session/session.h"

#include <assert.h>

bool
GameCore_SendControlFrame(
    struct GameCore* core,
    int type,
    uint8_t const* payload,
    int length)
{
    struct SessionWriter const* const net = Session_Writer(core->session);
    uint8_t frame[1 + TORIRS_CONTROL_HEADER_BYTES + TORIRS_CONTROL_CLIENT_PAYLOAD_MAX];

    if( !Session_IsInGame(core->session) || !net->rev->opcode_smart2 ||
        net->rev->opcode_plaintext || core->config.is_recording )
        return false;
    length = torirs_control_client_frame(
        (uint8_t)isaac_next(net->opcode_cipher), type, payload, length, frame);
    Session_SendPacket(core->session, frame, length);
    return true;
}
