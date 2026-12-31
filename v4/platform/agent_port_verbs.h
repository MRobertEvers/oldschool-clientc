#ifndef V4_PLATFORM_AGENT_PORT_VERBS_H
#define V4_PLATFORM_AGENT_PORT_VERBS_H

/* What the two files of the agent port share. */
#include "agent/agent_verbs.h"
#include "game/game_snapshot.h"

#include <stdbool.h>

/* v3's agent server hands its App through to the verbs and knows nothing of it: this is v4's. */
struct App
{
    struct GameCore* core;
    struct PlatformX* px;
    bool quits;
    int quiet_frames; /* in a row, in which nothing was on its way */
};

/* A question that asks for nothing but what is always answered. */
struct SnapshotQuestion
AgentVerbs_EmptyQuestion(void);
/* `needle` is somewhere in `text`, small or capital letters. */
bool
AgentVerbs_ContainsText(
    char const* text,
    char const* needle);

#endif
