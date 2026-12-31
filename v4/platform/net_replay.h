#ifndef V4_PLATFORM_NET_REPLAY_H
#define V4_PLATFORM_NET_REPLAY_H

/*
 * An RSProx recording as the server: a NetTransport that answers the login and then plays the
 * recorded server packets, from the first, by client cycles of 20 ms. When a byte comes is a
 * function of the cycle alone: it never looks at a clock, nor at what the client has done with
 * what it was sent. No seeking.
 *
 * What the recording's player did himself, and no server says, comes as v3's control frames in its
 * place among the packets: he answered a prompt (REPLAY_DIALOG), his window's class
 * (REPLAY_WINDOW).
 *
 * It ends with a LOGOUT: the recording's own, or one it adds where the recorded session's
 * connection ended (its end, a world hop, a reconnect).
 */
#include <stdbool.h>
#include <stdint.h>

struct GameProtoRevTable;
struct NetTransport;
struct RsproxRecording;

/* Takes the contents of an indexed recording. `rev`: the table it was indexed with. */
struct NetTransport*
NetReplay_New(
    struct RsproxRecording* recording,
    struct GameProtoRevTable const* rev);
bool
NetReplay_IsReplay(struct NetTransport const* transport);
/* The client's cycle, before every poll. */
void
NetReplay_SetCycle(
    struct NetTransport* transport,
    uint64_t cycle);
/* Recorded packets handed over so far, without what the player did himself. */
int
NetReplay_CountPacketsSent(struct NetTransport* transport);
bool
NetReplay_HasEnded(struct NetTransport* transport);

#endif
