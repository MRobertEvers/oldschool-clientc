#ifndef UITREE_BUILDER_H
#define UITREE_BUILDER_H

#include "task/asyncio.h"

#include <stdint.h>

struct CacheProvider;
struct UITree;
struct InvManager;
struct RS_CS2Host;
struct UIBuilderManifest;
struct UITreeSceneBridge;
struct UITreeRoleTable;

#define UITREE_BUILDER_NAME_MAX 64
#define UITREE_BUILDER_ONLOAD_ARGV_MAX 64
/* Mirrors TORIRS_COMPONENT_HOOK_STR_MAX/LEN (hook string-arg pool). */
#define UITREE_BUILDER_ONLOAD_STR_MAX 4
#define UITREE_BUILDER_ONLOAD_STR_LEN 80

struct UIBuilderSpriteEntry
{
    char name[UITREE_BUILDER_NAME_MAX];
    int archive_id;
    int atlas_index;
    int atlas_count;
};

struct UIBuilderFontEntry
{
    char name[UITREE_BUILDER_NAME_MAX];
    int archive_id;
    int cache_font_id;
};

struct UIBuilderOnLoadEntry
{
    int component_id;
    int script_id;
    int argc;
    int argv[UITREE_BUILDER_ONLOAD_ARGV_MAX];
    /* Bit i set = argv[i] is a string arg; strings fill strv[] in position
     * order (k-th set bit -> strv[k]). */
    uint64_t str_mask;
    int str_argc;
    char strv[UITREE_BUILDER_ONLOAD_STR_MAX][UITREE_BUILDER_ONLOAD_STR_LEN];
};

/** Which script VM the interfaces a bake mounts run. Chosen by the
 *  constructor (UITreeBuilder_InitCS1 / _InitCS2), never inferred. */
enum UITreeBuilderScripts
{
    /** dat1 packs: IF1 scripts, which the CS1 host evaluates on the tick. The
     *  bake runs no onLoad scripts and arms no transmit hooks. */
    UITREE_BUILDER_SCRIPTS_CS1,
    /** dat2 packs: the bake runs their CS2 onLoad scripts and arms their
     *  transmit hooks through `host`. */
    UITREE_BUILDER_SCRIPTS_CS2,
};

struct UITreeBuilder
{
    struct CacheProvider* provider;
    struct UITree* tree;
    struct InvManager* invs;
    enum UITreeBuilderScripts scripts;
    /** The CS2 host under UITREE_BUILDER_SCRIPTS_CS2; NULL under CS1. */
    struct RS_CS2Host* host;
    /** Optional: when set, bake remaps sprite ids to scene ids (EnsureSprite)
     * and uploads fonts (EnsureFont) so the tree renders directly. NULL keeps
     * raw provider/cache ids on the nodes. */
    struct UITreeSceneBridge* bridge;
    /** Next synthetic id for an authored control that carries a menu row.
     *  @see TORIRS_REVCONFIG_ID_BASE. */
    int authored_id_next;
    /** Optional: where a component's `role=` is interned. NULL leaves the tag
     *  unbaked, which is what a headless builder test wants. @see
     *  ui/uitree_role.h. */
    struct UITreeRoleTable* roles;
    char ini_path[512];
    /** Optional second RevConfig file (sprites/fonts). Empty = unused. */
    char cache_ini_path[512];
    /** Optional file carrying inline `[revconfig:…]` sections — in practice the
     *  boot manifest itself. Loaded last, so it extends the files above rather
     *  than restating them. Empty = unused. */
    char inline_ini_path[512];
    /** Group a componentno-less `type=rs_iface` mounts: the manifest's boot
     *  interface, or whatever the server last re-rooted to. -1 = none, which is
     *  what both constructors leave behind. */
    int root_interface_id;
    /** Which `[layout:<group>]` this bake takes, and which it refuses. Empty =
     *  take everything / refuse nothing, the pre-title behaviour.
     *  @see UIBuilderManifestSources::layout_group. */
    char layout_group[32];
    char layout_group_exclude[32];
    /** Set by an owner that binds the models itself, when they arrive: the
     *  build then waits only for what a later packet or script reads (the
     *  packs, their sprites, fonts and npc configs, the inventory objs'
     *  configs), not for the packs' models, the default avatar's kit models
     *  or the seed inventory models. The client sets it (App_RootVisualsContinuation
     *  binds the rest); 0, what both constructors leave, waits for all of it,
     *  as a builder test wants. */
    int defer_visual;

    struct UIBuilderSpriteEntry* sprites;
    int sprite_count;
    int sprite_cap;

    struct UIBuilderFontEntry* fonts;
    int font_count;
    int font_cap;

    struct UIBuilderOnLoadEntry* onloads;
    int onload_count;
    int onload_cap;

    /** Set by the owner once this builder has been set up for a bake and is
     *  kept for the process. A builder in zeroed storage that was never set up
     *  is not active, and has nothing to Free. Init clears it with everything
     *  else and Free leaves it alone: a remount frees an active builder,
     *  re-inits it and marks it again. */
    int active;
};

/** A builder for dat1 interfaces (IF1 scripts, no CS2 host). `cache_ini_path`
 *  is the optional cache/sprites RevConfig INI. */
void
UITreeBuilder_InitCS1(
    struct UITreeBuilder* builder,
    struct CacheProvider* provider,
    struct UITree* tree,
    struct InvManager* invs,
    char const* ini_path,
    char const* cache_ini_path);

/** A builder for dat2 interfaces, whose onLoad scripts and transmit hooks run
 *  through `host`. `cache_ini_path` as for UITreeBuilder_InitCS1. */
void
UITreeBuilder_InitCS2(
    struct UITreeBuilder* builder,
    struct CacheProvider* provider,
    struct UITree* tree,
    struct InvManager* invs,
    struct RS_CS2Host* host,
    char const* ini_path,
    char const* cache_ini_path);

void
UITreeBuilder_Free(struct UITreeBuilder* builder);

/** Mark this builder as set up and kept (see UITreeBuilder::active). */
void
UITreeBuilder_SetActive(struct UITreeBuilder* builder);

/** Nonzero once UITreeBuilder_SetActive has been called. */
int
UITreeBuilder_Active(struct UITreeBuilder const* builder);

void
UITreeBuilder_RegisterSprite(
    struct UITreeBuilder* builder,
    char const* name,
    int archive_id,
    int atlas_index,
    int atlas_count);

void
UITreeBuilder_RegisterFont(
    struct UITreeBuilder* builder,
    char const* name,
    int archive_id,
    int cache_font_id);

void
UITreeBuilder_AddOnLoad(
    struct UITreeBuilder* builder,
    int component_id,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strs,
    int str_argc);

/** Resolve `name` or `name[index]` → archive/scene id. Returns -1 on miss. */
int
UITreeBuilder_ResolveSpriteRef(
    struct UITreeBuilder const* builder,
    char const* ref,
    int* out_atlas_index);

int
UITreeBuilder_ResolveFontName(
    struct UITreeBuilder const* builder,
    char const* name);

/** Map dat2 archive font id → cache_font_id slot; identity if unknown. */
int
UITreeBuilder_ResolveFontArchive(
    struct UITreeBuilder const* builder,
    int archive_id);

struct ToriRS_Task*
CreateTask_UITreeBuild(struct UITreeBuilder* builder);

struct ToriRS_Task*
CreateTask_UIBuilderAssetsLoad(
    struct UITreeBuilder* builder,
    struct UIBuilderManifest const* manifest);

#endif
