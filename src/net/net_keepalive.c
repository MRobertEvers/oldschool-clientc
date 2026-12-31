#include "net/net_keepalive.h"

#include <assert.h>
#include <string.h>

void
NetKeepalive_Reset(struct NetKeepalive* keepalive)
{
    assert(keepalive);
    memset(keepalive, 0, sizeof(*keepalive));
}

void
NetKeepalive_NoteSend(
    struct NetKeepalive* keepalive,
    uint64_t now)
{
    assert(keepalive);
    keepalive->last_send = now;
}

bool
NetKeepalive_Due(
    struct NetKeepalive const* keepalive,
    uint64_t now,
    uint64_t idle)
{
    assert(keepalive);
    return now - keepalive->last_send >= idle;
}
