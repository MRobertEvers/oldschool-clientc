#ifndef V4_GAME_CONTROL_FRAMES_H
#define V4_GAME_CONTROL_FRAMES_H

/* The frames that no other server knows than our own (net/torirs_control.h). What it sends of them
 * comes as packets without a name. */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;

/* `type`: enum of torirs_control.h, one from the client to the server. False: there is no session
 * whose server would know it, or it is a recording. */
bool
GameCore_SendControlFrame(
    struct GameCore* core,
    int type,
    uint8_t const* payload,
    int length);

#endif
