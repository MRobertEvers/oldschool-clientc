#ifndef V4_GAME_REVISION_RULES_H
#define V4_GAME_REVISION_RULES_H

/*
 * What the revision's RevConfig says, in the words of the module that it concerns. RevConfig is
 * read by the Revision and known to GameCore; no other module names it.
 */
#include "chat/word_filter.h"
#include "game/cache_reader.h"
#include "overlays/overlays.h"
#include "session/session.h"
#include "world/game_world.h"

struct RevConfigProfile;
struct GameProtoRevTable;
struct Revision;
struct ToriRS_FeatureTable;

struct CacheLimits
RevisionRules_CacheLimits(struct RevConfigProfile const* profile); /* [memory] */
struct GameWorldRules
RevisionRules_MakeWorldRules(struct ToriRS_FeatureTable const* features);
/* The manifest's. Its strings are the revision's. `protocol`: as GameCore_FindProtocolTable. */
struct SessionServer
RevisionRules_MakeSessionServer(
    struct Revision const* r,
    struct GameProtoRevTable const* protocol);

/* What may stand before a line in 2004, and how the words over his head are shown then. The number
 * of each is its place, from 1 on. And behind which letters a sentence begins. */
struct ChatRules2004
{
    char const* prefixes[5];
    enum OverlayEffect effects[5];
    int count;
    char const* sentence_ends;
    int first_moderator_rank; /* 225 shows the lines of rank 1 like anybody's */
    enum WordFilterRevision word_filter;
};

/* Text effects of public chat: two in revisions 225 to 254, five in 289 and 377. */
struct ChatRules2004 const*
RevisionRules_GetChatRules2004(int revision);

#endif
