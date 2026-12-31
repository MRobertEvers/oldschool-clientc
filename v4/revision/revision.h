#ifndef V4_REVISION_H
#define V4_REVISION_H

/*
 * What this client is: all that the manifest and RevConfig say, read once at startup and never
 * changed after. The fields are read directly. The manifest is there at once; before the Task has
 * ended nothing else in it may be read but `percent`.
 *
 *     r = Revision_New(source);
 *     TASK_AWAIT_TASK(self, CreateTask_RevisionStartup(r));
 *     Configs' startup, which is told r->cache and r->profile.memory
 *
 * A manifest or a RevConfig that is wrong ends the client, with a sentence for whoever can mend it.
 */

#include "bootmanifest/bootmanifest.h"
#include "engine/torirs_lowmem.h"
#include "features/feature_facts.h"
#include "features/features.h"
#include "game/rs_login_replies.h"
#include "game/rs_preload.h"
#include "revconfig/revconfig_profile.h"
#include "revconfig/revconfig_refs.h"
#include "ui/uitree_role.h"
#include <rscache_packrevconfig.h>

#include <rscache.h>

struct GameProtoRevTable;
struct ToriRS_Task;

struct RevisionSource
{
    char const* manifest_path;
    /* A recording's own protocol and cache, if they are not the manifest's. NULL, 0: they are. */
    char const* recorded_protocol;
    int recorded_revision;
};

struct Revision
{
    struct BootManifest manifest;
    /* The tables: how this cache's records and this server's packets are laid out. */
    struct RSCache cache;
    /* NULL: the manifest names no server. With the client's version that the manifest says. */
    struct GameProtoRevTable const* protocol;
    /* What the cache was built with, as the login says it to the server: the pack revconfig's name.
     * "": nothing, it is Jagex's. */
    char pack[RSCACHE_PACKSTAMP_NAME_MAX];
    /* What a client of this revision does. `profile.features` is only what was said of it. */
    struct ToriRS_FeatureTable features;
    struct ToriRS_FeatureFacts facts;
    /* Camera limits, [frame], [memory]. */
    struct RevConfigProfile profile;
    /* All off, unless [memory] lowmem=1. */
    struct ToriRS_LowMem lowmem;
    /* The ids known by name: RevConfigRefs_Get. */
    struct RevConfigRefs refs;
    /* The interface's nodes known by name. UITreeRoleTable.fallback is not set: whoever has the
     * tree sets it in a copy of the struct. */
    struct UITreeRoleTable roles;
    /* [login_reply:] and [string:]. */
    struct RS_LoginReplyTable words;
    /* What is read before the title screen. */
    struct RS_PreloadTable preload;

    /* 0..100, of the startup. */
    int percent;

    int recorded_revision; /* GameConfig's: it goes before the manifest's */
};

struct Revision*
Revision_New(struct RevisionSource from);
void
Revision_Free(struct Revision* r); /* NULL is fine */
struct ToriRS_Task*
CreateTask_RevisionStartup(struct Revision* r);

#endif
