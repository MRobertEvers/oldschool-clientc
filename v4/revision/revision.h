#ifndef V4_REVISION_H
#define V4_REVISION_H

/*
 * What this client is: all that the manifest and RevConfig say. The platform reads it, once, before
 * there is a game, and nothing changes it after. The fields are read directly.
 *
 *     r = Revision_Load(source);        platform/config.c
 *     GameConfig.revision = r;          the game has it to read
 *     Revision_Free(r);                 when the game is gone
 *
 * It is the only one that opens these files, v3's readers taking a path and no bytes. A manifest or
 * a RevConfig that is wrong ends the client, with a sentence for whoever can mend it.
 */

#include "bootmanifest/bootmanifest.h"
#include "engine/torirs_lowmem.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "features/feature_facts.h"
#include "features/features.h"
#include "game/rs_login_replies.h"
#include "game/rs_preload.h"
#include "revconfig/revconfig_profile.h"
#include "revconfig/revconfig_refs.h"
#include "ui/uitree_role.h"
#include <rscache_packrevconfig.h>

#include <rscache.h>

struct RevisionSource
{
    char const* manifest_path;
    /* A recording's: they go before the manifest's. NULL, 0: none is played. */
    char const* recorded_protocol;
    int recorded_revision;
};

struct Revision
{
    struct BootManifest manifest;
    struct RSCache cache; /* the table: how this cache's records are laid out */
    /* The name of how this server's packets are: "osrs243", "lc289". "": the manifest names no
     * server. The table itself is GameCore's to find (game/protocol_table.h). */
    char protocol[64];
    /* What the cache was built with, as the login says it to the server: the pack revconfig's name.
     * "": nothing, it is Jagex's. */
    char pack[RSCACHE_PACKSTAMP_NAME_MAX];
    /* What a client of this revision does. `profile.features` is only what was said of it. */
    struct ToriRS_FeatureTable features;
    struct ToriRS_FeatureFacts facts;
    /* How the graphics that an actor wears are drawn ([features] actor_spotanims). */
    enum ToriRS_ActorSpotanims actor_spotanims;
    /* Camera limits, [frame], [memory]. */
    struct RevConfigProfile profile;
    /* Low memory mode: the player's switch (TORIRS_LOW_MEMORY=1), --low-memory, or a manifest with
     * that option. What it means here is in `profile` already: every [..@lowmemory] was read. */
    bool low_memory;
    /* What of the world and its sound is left out ([detail]). All off, but in that mode. */
    struct ToriRS_LowMem lowmem;
    /* The ids known by name: RevConfigRefs_Get. */
    struct RevConfigRefs refs;
    /* The interface's nodes known by name. UITreeRoleTable.fallback is not set: whoever has the
     * tree sets it in a copy of the struct. */
    struct UITreeRoleTable component_roles;
    /* [login_reply:] and [string:]. */
    struct RS_LoginReplyTable texts;
    /* The frame round the game that the client itself makes, for a cache that has none ([ui:boot]
     * logic=cs1), with every picture and font that it names. No operations: the cache brings
     * one. */
    struct UIBuilderManifest gameframe;
    /* What is read before the title screen. */
    struct RS_PreloadTable preload;
    /* The title screen's components, and the pictures and fonts that they need: for v3's
     * builder. */
    struct UIBuilderManifest title;
};

/* Reads the manifest and RevConfig. Takes a few milliseconds: each of v3's readers parses all
 * the files again. Ends the client with a message if they are wrong. */
struct Revision*
Revision_Load(struct RevisionSource from);
void
Revision_Free(struct Revision* r); /* NULL is fine */
/* What the cache calls the font that RevConfig calls "b12". -1: this revision has none. */
int
Revision_FindFont(
    struct Revision const* r,
    char const* name);

#endif
