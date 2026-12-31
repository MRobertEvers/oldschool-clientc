/* A phone has no agent port (platform/agent_port.h): nobody plays it from outside. */
#include "platform/agent_port.h"

#include <stddef.h>

struct AgentPort*
AgentPort_Open(struct PlatformConfig const* config)
{
    return NULL;
}

void
AgentPort_Close(
    struct AgentPort* port,
    struct FrameLoop* loop)
{}

bool
AgentPort_HandleRequests(
    struct AgentPort* port,
    struct FrameLoop* loop)
{
    return true;
}
