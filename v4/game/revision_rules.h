#ifndef V4_GAME_REVISION_RULES_H
#define V4_GAME_REVISION_RULES_H

/*
 * What the revision's RevConfig says, in the words of the module that it concerns. RevConfig is
 * read by the Revision and known to GameCore; no other module names it.
 */
#include "configs/configs.h"
#include "session/session.h"
#include "world/game_world.h"

struct RevConfigProfile;
struct Revision;
struct ToriRS_FeatureTable;

struct ConfigsKeep
RevisionRules_ConfigsKeep(struct RevConfigProfile const* profile); /* [memory] */
struct GameWorldRules
RevisionRules_World(struct ToriRS_FeatureTable const* features);
/* The manifest's. Its strings are the revision's. */
struct SessionServer
RevisionRules_Server(struct Revision const* r);

#endif
