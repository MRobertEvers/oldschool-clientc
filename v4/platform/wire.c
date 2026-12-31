#include "platform/wire.h"

#include "bootmanifest/bootmanifest.h"
#include "log/torirs_log.h"
#include "net/rev/gameproto_revisions.h"
#include "platform/config.h"
#include "platform/net_replay.h"

#include <assert.h>
#include <string.h>

#define DEFAULT_PORT 43594

/* The server in this process is not part of v4 yet; v3's transport list names it. */
struct NetTransport*
NetTransport_NewEmbed(
    int default_port,
    char const* rev_name)
{
    TORIRS_ERR(
        "torirs4: transport=embed: there is no server in this program; run torirsserver and use "
        "tcp\n");
    return NULL;
}

struct NetTransport*
Wire_New(struct PlatformConfig const* config)
{
    struct BootManifest const* const manifest = config->manifest;
    int kind = config->rev->transport_kind;

    if( config->recording )
        return NetReplay_New(config->recording, config->rev);
    if( strcmp(manifest->transport, "embed") == 0 )
        kind = NET_TRANSPORT_EMBED;
    else if( strcmp(manifest->transport, "ws") == 0 )
        kind = NET_TRANSPORT_WS;
    else if( strcmp(manifest->transport, "tcp") == 0 )
        kind = NET_TRANSPORT_TCP;
    return NetTransport_New(
        kind, manifest->port > 0 ? manifest->port : DEFAULT_PORT, config->rev->name);
}

void
Wire_Poll(
    struct NetTransport* wire,
    struct ToriRS_Network* network,
    struct ToriRS_CmdBus* bus,
    uint64_t cycle)
{
    assert(wire);
    if( NetReplay_IsReplay(wire) )
        NetReplay_SetCycle(wire, cycle);
    NetTransport_Poll(wire, network, bus);
}
