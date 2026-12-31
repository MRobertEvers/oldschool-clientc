#ifndef V4_GAME_REVISION_RULES_H
#define V4_GAME_REVISION_RULES_H

/*
 * What the revision's RevConfig says, in the words of the module that it concerns. RevConfig is
 * read by the Revision and known to GameCore; no other module names it.
 */
#include "game/cache_reader.h"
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

#endif
