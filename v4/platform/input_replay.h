#ifndef V4_PLATFORM_INPUT_REPLAY_H
#define V4_PLATFORM_INPUT_REPLAY_H

/*
 * A session that v3 recorded (TORIRS_CMD_RECORD=file): what the player did and what the server
 * sent, frame by frame, by the recording's own clock. No window is listened to, and no server is
 * asked; what this client sends is written down. So two clients can be compared by what they send
 * (v4/tools/compare_clicks.py).
 */
#include <stdbool.h>
#include <stdint.h>

struct InputReplay;
struct ToriRS_CmdBus;
struct ToriRS_Network;

/* `sent_path` NULL: it is dropped. `phase_ms`, 0..19: how far v3's clock was into a step when its
 * startup was over, which the file does not say. NULL: a file does not open; it has said
 * so. */
struct InputReplay*
InputReplay_Open(
    char const* path,
    char const* sent_path,
    int phase_ms);
void
InputReplay_Close(struct InputReplay* p); /* NULL is fine */
/* The next frame's records, unless `holds`: the client is not ready for the first one. Returns when
 * it began, in microseconds. */
uint64_t
InputReplay_NextFrame(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    bool holds);
/* --live: of the file only what the player did, by this machine's clock, in a session with a server
 * that is really there. What is due goes onto the bus. */
void
InputReplay_PushInput(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    uint64_t now_us);
bool
InputReplay_IsOver(struct InputReplay const* p);

#endif
