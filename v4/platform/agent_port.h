#ifndef V4_PLATFORM_AGENT_PORT_H
#define V4_PLATFORM_AGENT_PORT_H

/*
 * THE AGENT PORT: a program on this machine plays the client over a socket on 127.0.0.1, by the
 * protocol of v3's docs/AGENT_API.md. It is there only with --agent-port, and in no build for a
 * phone or a browser.
 *
 * The socket, the protocol and the input that is spread over frames are v3's (src/agent/
 * agent_server.c), as it is; the verbs are v4's own. What a verb does with the mouse and the keys
 * are commands on the bus, like those of a real hand; what it answers comes from
 * GameCore_TakeSnapshot.
 *
 *     agent_port.c         the verbs of mouse, keys and pictures, and the port itself
 *     agent_port_game.c    those that say what is in the game
 *     agent_port_plugins.c those for the window of the plugins
 *
 * Besides v3's verbs: `players`, `locs`, `items` answer as `npcs` does; `components` says which
 * components of the interface are to be seen, and where.
 */
#include <stdbool.h>

struct AgentPort;
struct FrameLoop;
struct PlatformConfig;

/* NULL: none was asked for, or it cannot be had (it has said why). */
struct AgentPort*
AgentPort_Open(struct PlatformConfig const* config);
void
AgentPort_Close(
    struct AgentPort* port,
    struct FrameLoop* loop); /* `port` NULL is fine */
/* Once a frame, after its input was collected and before the game's step: reads what was asked,
 * pushes input, answers. False: it was told to quit. */
bool
AgentPort_HandleRequests(
    struct AgentPort* port,
    struct FrameLoop* loop);

#endif
