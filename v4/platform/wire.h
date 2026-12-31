#ifndef V4_PLATFORM_WIRE_H
#define V4_PLATFORM_WIRE_H

/* The server's end: a recording (net_replay.h), or a socket of v3's. */
#include "platform/net_transport.h"

#include <stdint.h>

struct PlatformConfig;
struct ToriRS_CmdBus;
struct ToriRS_Network;

struct NetTransport*
Wire_New(struct PlatformConfig const* config);
/* One turn of it: `cycle` is the client's. */
void
Wire_Poll(
    struct NetTransport* wire,
    struct ToriRS_Network* network,
    struct ToriRS_CmdBus* bus,
    uint64_t cycle);

#endif
