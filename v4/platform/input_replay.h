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
/* Puts the input of the next recorded frame onto the bus, and returns when that frame began.
 * `holds`: the loading bar is shown, and no recorded frame is played. */
uint64_t
InputReplay_PlayFrame(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    bool holds);
/* --live: only the player's input, by this machine's clock, with a real server. Puts what is due
 * onto the bus. */
void
InputReplay_PushInput(
    struct InputReplay* p,
    struct ToriRS_CmdBus* bus,
    uint64_t now_us);

/* The file has ended. */
bool
InputReplay_HasEnded(struct InputReplay const* p);

#endif
