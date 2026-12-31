#ifndef V4_PLATFORM_TRANSPORT_H
#define V4_PLATFORM_TRANSPORT_H

/* The server's end: a recording (net_replay.h), or a socket of v3's. */
#include "platform/net_transport.h"

#include <stdint.h>

struct PlatformConfig;
struct ToriRS_CmdBus;
struct ToriRS_Network;

struct NetTransport*
Transport_Open(struct PlatformConfig const* config);
/* Sends and receives. `cycle`: the client's, for a replay. */
void
Transport_PumpNetwork(
    struct NetTransport* wire,
    struct ToriRS_Network* network,
    struct ToriRS_CmdBus* bus,
    uint64_t cycle);

#endif
