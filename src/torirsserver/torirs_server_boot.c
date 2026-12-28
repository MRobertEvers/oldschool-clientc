/*
 * The loader sequence. See torirs_server_boot.h for why the order is a function
 * rather than a comment.
 */

#include "mem/torirs_mem.h"
#include "torirs_server_boot.h"

#include "torirs_server.h"
#include "torirs_server_bank.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_ids.h"
#include "torirs_server_scene.h"
#include "torirs_server_servpack.h"
#include "torirs_server_servcache.h"
#include "torirs_server_revconfig.h"
#include "torirs_server_shop.h"
#include "torirs_server_vessel.h"
#include "torirs_server_packcheck.h"
#include "features/features.h"

#include "rscache_nameids.h"
#include "rscache_profile.h"
#include "rscache_rev.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*
 * Where a session starts: the Lumbridge castle courtyard, one tile from Hans.
 *
 * OpenRune calls the same place home (`home-x: 3218, home-z: 3218` in its
 * game.yml) and so does OldSchool. It is the right default because everything
 * worth exercising is within a short walk: goblins and guards east on the Al
 * Kharid road, rats under the castle, cows and chickens north-east, a general
 * store, and stairs, ladders, doors and a trapdoor in the castle itself.
 */
#define DEFAULT_HOME_X 3222
#define DEFAULT_HOME_Z 3218

/*
 * Where a character that has never logged in before starts: the front room of
 * the RuneScape Guide's house on Tutorial Island (map square 48_48, local
 * 22,34).
 *
 * This is a *second* tile, not a replacement for the home one, because the two
 * answer different questions. `home` is where a session that has nowhere else
 * to be is put -- a respawn, a rescue off an expired map instance, every
 * selftest fixture. `tutorial_home` is only ever read once per account, on the
 * login that finds no save file.
 *
 * WHY THIS IS IN C AND NOT IN CONTENT. `[login,_]` running a `p_telejump` was
 * the obvious content-side answer and it is the wrong one: the suite's own
 * "[login] must not move the player" check (torirs_server_world_selftest.c)
 * exists because `~gauntlet_login` did exactly that for two weeks and put
 * every account on the server in the Gauntlet lobby. Logging in is not an
 * event that relocates anybody. Where a character STARTS is a different fact,
 * it belongs beside the home tile, and answering it here means the scene is
 * built on the island in the first place rather than rebuilt a tick later.
 *
 * Everything else about Tutorial Island is content
 * (`OSRS-Content/.../scripts/tutorial/<world>/`): the steps, the guides, the
 * gates, what the player is given, and where a graduate is put. This is one
 * coordinate, and `TORIRSSERVER_TUTORIAL_HOME=x,z` overrides it the same way
 * `TORIRSSERVER_HOME` overrides the other. Setting it to the home tile is how
 * a world opts out of the tutorial: content's `~newplayer_setup` asks whether
 * the character it is seeding is standing on the island, and records the
 * tutorial as done when it is not. An admin account skips the island too
 * (ToriRSServer_WorldPlaceNewCharacter).
 */
#define DEFAULT_TUTORIAL_HOME_X 3094
#define DEFAULT_TUTORIAL_HOME_Z 3106

/*
 * A boolean server flag that is ON unless the environment turns it off.
 *
 * The ordinary `getenv(...) != NULL` idiom cannot express this: a flag that
 * defaults on needs a way to say "no", and "unset the variable" is not
 * available to a launcher that sets its whole environment from a config. `0`,
 * `no`, `off` and `false` all disable; anything else, including unset, leaves
 * it on.
 *
 * It lives here rather than beside the other env reads in torirs_server_main.c
 * because main.c is the standalone server binary only -- the embed, the
 * selftest and embed_test link TORIRSSERVER_CORE_SRCS without it, and all three
 * call this.
 */
int
ToriRSServer_FlagDefaultOn(const char* name)
{
    const char* value = getenv(name);

    if( !value || !*value )
        return 1;
    return !(strcmp(value, "0") == 0 || strcmp(value, "no") == 0 ||
             strcmp(value, "off") == 0 || strcmp(value, "false") == 0);
}

/*
 * The ../ fallback: the server is run both from the repo root and from src/,
 * and having it work either way is worth more than insisting on one.
 */
static const char*
resolve_content_dir(void)
{
    static char resolved[512];
    const char* configured = getenv("TORIRSSERVER_CONTENT");
    struct stat info;

    if( configured )
        return configured;

    snprintf(resolved, sizeof(resolved), "OSRS-Content/osrs-content");
    if( stat(resolved, &info) == 0 )
        return resolved;

    snprintf(resolved, sizeof(resolved), "../OSRS-Content/osrs-content");
    return resolved;
}

const char*
ToriRSServer_BootContentDir(void)
{
    return resolve_content_dir();
}

int
ToriRSServer_BootWorldRevconfig(
    const char* content_dir,
    char* out,
    size_t cap)
{
    char rev[256];

    assert(content_dir);
    assert(out);
    assert(cap > 0);
    out[0] = '\0';
    if( ToriRSServer_Revconfig() )
    {
        snprintf(out, cap, "%s", ToriRSServer_Revconfig()->pack_revconfig);
        return 1;
    }
    if( !RSCache_TreeRev(content_dir, rev, sizeof(rev)) )
        return 0;
    snprintf(out, cap, "%s/pack/%s/pack_revconfig_%s.ini", content_dir, rev, rev);
    return 1;
}

int
ToriRSServer_PackRevconfigSource(
    const char* revconfig,
    const char* key,
    char* out,
    size_t cap)
{
    char line[2048];
    int in_sources = 0;
    int found = 0;
    FILE* ini;

    assert(revconfig);
    assert(key);
    assert(out);
    assert(cap > 0);
    out[0] = '\0';
    ini = fopen(revconfig, "rb");
    if( !ini )
        return 0;
    while( !found && fgets(line, sizeof(line), ini) )
    {
        char* s = line;
        char* end;
        char* eq;
        char* value;

        while( *s == ' ' || *s == '\t' )
            s++;
        end = s + strcspn(s, ";#\r\n");
        while( end > s && (end[-1] == ' ' || end[-1] == '\t') )
            end--;
        *end = '\0';
        if( s[0] == '[' )
        {
            in_sources = strcmp(s, "[sources]") == 0;
            continue;
        }
        eq = strchr(s, '=');
        if( !in_sources || !eq )
            continue;
        value = eq + 1;
        while( eq > s && (eq[-1] == ' ' || eq[-1] == '\t') )
            eq--;
        *eq = '\0';
        while( *value == ' ' || *value == '\t' )
            value++;
        if( strcmp(s, key) != 0 || !value[0] )
            continue;
        /* Relative to the revconfig's own folder, as every [sources] value is
         * (docs/PACK_REVCONFIG.md); an absolute value as written. */
        if( value[0] == '/' || (value[0] && value[1] == ':') )
            snprintf(out, cap, "%s", value);
        else
        {
            const char* slash = strrchr(revconfig, '/');

            if( slash )
                snprintf(out, cap, "%.*s/%s", (int)(slash - revconfig), revconfig, value);
            else
                snprintf(out, cap, "%s", value);
        }
        found = 1;
    }
    fclose(ini);
    return found;
}

void
ToriRSServer_BootDefaults(struct ToriRSServerBootConfig* config)
{
    static char script_dir[600];
    const char* cache_env = getenv("TORIRSSERVER_CACHE");
    const char* script_env = getenv("TORIRSSERVER_SCRIPTS");
    const char* home_env = getenv("TORIRSSERVER_HOME");
    const char* tutorial_env = getenv("TORIRSSERVER_TUTORIAL_HOME");

    memset(config, 0, sizeof(*config));
    config->cache_dir = cache_env ? cache_env : TORIRSSERVER_CACHE_DIR_DEFAULT;
    config->cache_revision = TORIRSSERVER_CACHE_REVISION;
    {
        const char* revision_env = getenv("TORIRSSERVER_CACHE_REVISION");

        if( revision_env && revision_env[0] )
            config->cache_revision = atoi(revision_env);
        if( config->cache_revision <= 0 )
        {
            fprintf(stderr, "torirsserver: TORIRSSERVER_CACHE_REVISION must be a revision, got '%s'\n",
                    revision_env);
            exit(2);
        }
    }
    config->content_dir = resolve_content_dir();

    /* The compiled scripts: TORIRSSERVER_SCRIPTS, else where the build was
     * told to read them (TORIRSSERVER_SCRIPTS_DIR, an editor session's), else
     * the boot world's own `[sources] scripts` (its pack revconfig: the
     * server revconfig's, or the tree revision's). No folder is assumed. */
    if( !script_env || !script_env[0] )
        script_env = getenv(TORIRSSERVER_SCRIPTS_DIR_ENV);
    if( script_env && script_env[0] )
    {
        config->script_dir = script_env;
    }
    else
    {
        char revconfig[1200];

        if( !ToriRSServer_BootWorldRevconfig(config->content_dir, revconfig, sizeof(revconfig)) ||
            !ToriRSServer_PackRevconfigSource(revconfig, "scripts", script_dir, sizeof(script_dir)) )
            fprintf(stderr,
                    "torirsserver: the boot world's pack revconfig %s names no [sources] scripts, "
                    "so there is no script pack to read (set TORIRSSERVER_SCRIPTS)\n",
                    revconfig[0] ? revconfig : "(the tree's meta.ini names no [cache] rev_name)");
        config->script_dir = script_dir;
    }

    config->home_x = DEFAULT_HOME_X;
    config->home_z = DEFAULT_HOME_Z;
    if( home_env )
        sscanf(home_env, "%d,%d", &config->home_x, &config->home_z);

    config->tutorial_home_x = DEFAULT_TUTORIAL_HOME_X;
    config->tutorial_home_z = DEFAULT_TUTORIAL_HOME_Z;
    if( tutorial_env )
        sscanf(tutorial_env, "%d,%d", &config->tutorial_home_x, &config->tutorial_home_z);
}

/* The loaders over an open pack handle (today's pack or one bound to a server
 * cache), in the boot's order. 1 when one of them refused. */
static int
boot_load_pack(
    const char* content_dir,
    struct RSCache_ServerPack* pack)
{
    int failed = 0;

    failed |= ToriRSServer_ObjInfoLoad(pack) < 0;
    failed |= !ToriRSServer_NpcInfoLoad(pack);
    failed |= ToriRSServer_SeqInfoLoad(pack) < 0;
    failed |= ToriRSServer_HealthbarInfoLoad(pack) < 0;
    failed |= !ToriRSServer_LocInfoLoad(pack);
    failed |= ToriRSServer_StructInfoLoad(pack) < 0;
    failed |= ToriRSServer_VarbitLoad(pack) < 0;
    failed |= ToriRSServer_SceneLocConfigsLoad(pack) < 0;

    /* 2. The content tree's non-config data (symbols, registers, constants,
     *    spawns, maps) and the config records still above: param types, enums,
     *    idk, varps and shops. Over a server cache the spawns are its mapspawns
     *    index, and an index the load refused stops the boot: the world does
     *    not start with no npcs, nor with another source's. */
    if( !failed )
    {
        ToriRSServer_ContentLoad(content_dir, pack);
        failed |= ToriRSServer_ContentSpawnsRefused();
        if( ToriRSServer_ContentWorldTablesRefused() )
        {
            fprintf(stderr, "torirsserver: REFUSING TO BOOT: the world's own name tables are missing (above); "
                            "a world-less boot would name none of its records\n");
            failed = 1;
        }
    }

    /* 2b. npc, loc and obj server bands, and the db. */
    failed |= !failed && ToriRSServer_ContentLoadPack(pack) != 0;

    /* 3. Every interface, component and varbit the engine addresses is a name
     *    in that tree; then the bank's container sizes and varbit ranges. */
    if( !failed )
    {
        ToriRSServer_IdsResolve();
        failed |= ToriRSServer_BankLoad(pack) < 0;
    }
    return failed;
}

/*
 * TORIRSSERVER_SERVER_CACHE: the same loaders over the server cache
 * (torirs_server_servcache.h), after the stamp check and the freshness check,
 * with the spawns from its mapspawns index (ToriRSServer_ContentLoad).
 *
 * Freshness is today's rule for a pack with a manifest: every input that
 * changed since the build is named, and the cache runs as built unless
 * TORIRSSERVER_STALE=refuse. A cache whose manifest does not read is refused:
 * there is no whole-tree fingerprint to fall back on.
 *
 * The whole read holds `<server cache>/.pack.lock` shared and then the client
 * cache's (torirs_pack_lock.h, the lock order): `torirspack build` swaps a
 * rebuilt pair into place holding both exclusive, so the boot reads one
 * build's pair, never a server cache from one build checked against the
 * client cache of the next. While both are held it also opens the client
 * cache for the world (ToriRSServer_CacheOpen takes that handle) and lets the
 * host open what it serves from it (the JS5 store,
 * ToriRSServer_ServCacheSetClientOpener). The cache it booted from stays
 * open as the running cache (ToriRSServer_ServCacheSetRunning): the scripts
 * are read from it and a live reload diffs a rebuilt pair against it.
 */
static int
boot_content_revision(const char* content_dir);

/* The revision the server cache's records are encoded under: its world's
 * meta.ini -- pack/<rev>/meta.ini for a revision that keeps its own names
 * (the cache's `names <rev>`), else the content tree's. */
static void
boot_server_cache_pack_revision(
    const struct ToriRSServerCache* cache,
    const char* content_dir)
{
    char dir[1200];
    int revision;

    if( cache->names.rev[0] )
        snprintf(dir, sizeof(dir), "%s/pack/%s", content_dir, cache->names.rev);
    else
        snprintf(dir, sizeof(dir), "%s", content_dir);
    revision = boot_content_revision(dir);
    ToriRSServer_SetPackRevision(revision);
    if( revision > 0 && revision != ToriRSServer_CacheRevision() )
        fprintf(stderr,
                "torirsserver: %s/meta.ini is revision %d and the cache revision %d: "
                "server-cache records decode as %d, the cache as %d\n",
                dir, revision, ToriRSServer_CacheRevision(), revision,
                ToriRSServer_CacheRevision());
}

static int
boot_load_server_cache(
    const char* content_dir,
    const char* cache_dir,
    const char* server_cache_dir)
{
    struct ToriRSServerCache* cache;
    struct RSCache_ServerPack pack;
    const char* pack_env = getenv("TORIRSSERVER_PACK_DIR");
    char client_dir[1100];
    long lock;
    long client_lock;
    int failed;

    fprintf(stderr, "torirsserver: booting from the server cache %s (%s)\n", server_cache_dir,
            TORIRSSERVER_SERVCACHE_ENV);
    if( pack_env && pack_env[0] )
        fprintf(stderr,
                "torirsserver: TORIRSSERVER_PACK_DIR=%s is NOT read: with %s every config "
                "record comes from the server cache, never from a server pack\n",
                pack_env, TORIRSSERVER_SERVCACHE_ENV);
    if( !cache_dir || !cache_dir[0] )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: %s is set and there is no client cache "
                "(TORIRSSERVER_CACHE) to check its stamp against\n",
                TORIRSSERVER_SERVCACHE_ENV);
        return TORIRSSERVER_BOOT_NO_PACK;
    }
    /* Its per-kind tables are kilobytes: off the stack. */
    cache = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*cache));
    assert(cache);
    lock = ToriRSServer_PackLockShared(server_cache_dir);
    if( lock < 0 )
        fprintf(stderr,
                "torirsserver: the server cache %s has no build lock (.pack.lock): it is read "
                "unlocked (a cache written before `torirspack build` took one, or a "
                "read-only copy)\n",
                server_cache_dir);
    ToriRSServer_ServCacheResolveClientDir(cache_dir, client_dir, sizeof(client_dir));
    client_lock = ToriRSServer_PackLockShared(client_dir);
    failed = !ToriRSServer_ServCacheOpen(cache, server_cache_dir);
    if( !failed )
        boot_server_cache_pack_revision(cache, content_dir);
    failed = failed || !ToriRSServer_ServCacheStampCheck(cache, cache_dir, "REFUSING TO BOOT") ||
             !ToriRSServer_RevconfigLayoutCheck(cache->stamp.layout_hash, server_cache_dir,
                                                "REFUSING TO BOOT");
    /* The wide set the pack revconfig stated, as its stamp records it: every
     * profile and wire field reads it from here on (docs/PACK_REVCONFIG.md,
     * "Wide ids on the client"). */
    if( !failed )
    {
        uint32_t wide = 0;

        failed = !ToriRSServer_ServCacheWide(cache, "REFUSING TO BOOT", &wide);
        if( !failed )
        {
            /* The set picks the revision: osrs243_<set>, by name. The stamp
             * check refused a set the revision has no wide forms for. */
            struct RSCache base = ToriRSServer_CacheProfile();
            const struct RSCache_Rev* derived = RSCache_RevDerived(RSCache_ProfileRev(&base), wide);

            assert(derived);
            ToriRSServer_SetCacheRevisionName(derived->name);
            if( wide )
            {
                char names[64];

                RSCache_WideName(wide, names, sizeof(names));
                fprintf(stderr, "torirsserver: wide ids: %s (the server cache's stamp; the "
                                "codecs and the wire read these as 32 bits)\n",
                        names);
            }
        }
    }
    if( !failed )
    {
        int stale = ToriRSServer_ServCacheInputsCheck(cache, content_dir);

        if( stale < 0 || (stale > 0 && ToriRSServer_PackStaleRefuses()) )
        {
            if( stale > 0 )
                fprintf(stderr,
                        "torirsserver: REFUSING TO BOOT: the server cache at %s is STALE -- %d "
                        "input(s) changed since it was built (TORIRSSERVER_STALE=refuse)\n",
                        server_cache_dir, stale);
            else
                fprintf(stderr,
                        "torirsserver: REFUSING TO BOOT: the server cache at %s carries no "
                        "input manifest this server can read; rebuild it with `torirspack "
                        "build`\n",
                        server_cache_dir);
            failed = 1;
        }
    }
    failed = failed || !ToriRSServer_ServCacheOpenClient(cache);
    if( !failed )
    {
        ToriRSServer_ServPackOpenCache(&pack, cache);
        failed = boot_load_pack(content_dir, &pack);
        ToriRSServer_ServPackCloseCache(&pack);
    }
    if( !failed && ToriRSServer_ServCacheClientOpener() )
        ToriRSServer_ServCacheClientOpener()(cache->client_dir);
    ToriRSServer_PackUnlock(client_lock);
    ToriRSServer_PackUnlock(lock);
    if( failed )
    {
        if( cache->disk )
            fprintf(stderr, "torirsserver: the server cache at %s was refused -- rebuild it with "
                            "`torirspack build`\n",
                    server_cache_dir);
        ToriRSServer_ServCacheClose(cache);
        ToriMem_Free(ToriMem_ServerContent(), cache);
        return TORIRSSERVER_BOOT_NO_PACK;
    }
    ToriRSServer_ServCacheSetRunning(cache);
    return 0;
}

int
ToriRSServer_BootLoadContent(
    const char* content_dir,
    const char* cache_dir)
{
    struct RSCache_ServerPack pack;

    assert(content_dir);
    /* A server revconfig states which pack revconfig the world serves, which
     * only a server cache's stamp can be held to (torirs_server_revconfig.h). */
    if( ToriRSServer_Revconfig() && !ToriRSServer_ServCacheEnv() )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server revconfig %s (%s) needs a server "
                "cache to hold to its pack revconfig: set %s\n",
                ToriRSServer_Revconfig()->path, TORIRSSERVER_REVCONFIG_ENV,
                TORIRSSERVER_SERVCACHE_ENV);
        return TORIRSSERVER_BOOT_NO_PACK;
    }
    if( ToriRSServer_ServCacheEnv() )
        return boot_load_server_cache(content_dir, cache_dir, ToriRSServer_ServCacheEnv());
    /*
     * 1. The server pack: every config record the server holds -- npc, loc, obj,
     *    seq, healthbar, struct, varbit, param, enum, idk, varp, inv, db -- is the
     *    pack's client record (the tree merged by cachepack) plus its server band.
     *    It is REQUIRED: without one, or with an archive that does not validate,
     *    there is nothing to boot from, and config text is not read in its place.
     *    The cache directory is still read for world data (map squares, models).
     */
    {
        char pack_dir[1024];
        int failed = 0;

        long lock;
        int stale;

        ToriRSServer_ServPackDir(content_dir, cache_dir, pack_dir, sizeof(pack_dir));
        /* Shared for the whole read: a build holds it exclusive while it swaps
         * a new store in, so the archives below all come from one build. */
        lock = ToriRSServer_PackLockShared(pack_dir);
        if( !ToriRSServer_ServPackOpen(&pack, pack_dir) )
        {
            ToriRSServer_PackUnlock(lock);
            return TORIRSSERVER_BOOT_NO_PACK;
        }
        /* Per input, against the manifest the build wrote; a pack built before
         * manifests is held to its whole-tree stamp as it always was. */
        stale = ToriRSServer_PackCheck("server pack", pack_dir, content_dir);
        if( stale == TORIRSSERVER_PACKCHECK_NO_MANIFEST ? !ToriRSServer_ServPackFresh(pack_dir, content_dir)
                                                       : (stale > 0 && ToriRSServer_PackStaleRefuses()) )
        {
            if( stale > 0 )
                fprintf(stderr,
                        "torirsserver: the server pack at %s is STALE — %d input(s) changed "
                        "since it was written; run `%s` (TORIRSSERVER_STALE=refuse)\n",
                        pack_dir, stale, TORIRSSERVER_SERVPACK_FIX);
            RSCache_ServerPackClose(&pack);
            ToriRSServer_PackUnlock(lock);
            return TORIRSSERVER_BOOT_NO_PACK;
        }
        failed |= boot_load_pack(content_dir, &pack);
        failed |= !ToriRSServer_PackIdsCheck("server pack", pack_dir);
        RSCache_ServerPackClose(&pack);
        ToriRSServer_PackUnlock(lock);
        if( failed )
        {
            fprintf(stderr, "torirsserver: the server pack at %s was refused — rebuild it with "
                            "`%s`\n",
                    pack_dir, TORIRSSERVER_SERVPACK_FIX);
            return TORIRSSERVER_BOOT_NO_PACK;
        }
    }

    return 0;
}

/* `<content>/meta.ini` [cache] revision: the revision cachepack encoded the
 * server pack's client records under. 0 when the file or the key is absent. */
static int
boot_content_revision(const char* content_dir)
{
    char path[600];
    char line[256];
    int in_cache = 0;
    int revision = 0;
    FILE* file;

    assert(content_dir);
    snprintf(path, sizeof(path), "%s/meta.ini", content_dir);
    file = fopen(path, "rb");
    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
    {
        int value;

        if( line[0] == '[' )
            in_cache = strncmp(line, "[cache]", 7) == 0;
        else if( in_cache && sscanf(line, " revision = %d", &value) == 1 )
            revision = value;
    }
    fclose(file);
    return revision;
}

int
ToriRSServer_BootLoad(const struct ToriRSServerBootConfig* config)
{
    /* The server's own copy of the era table, so the env override below has
     * somewhere writable to land. Static because ToriRSServer_Scene keeps a pointer
     * to it for the life of the process. */
    static struct ToriRS_FeatureTable features;

    ToriRSServer_WorldSetCacheDir(config->cache_dir);
    ToriRSServer_SetCacheRevision(config->cache_revision);
    /* With a server cache the revision is its world's (set when it opens,
     * boot_server_cache_pack_revision). */
    if( !ToriRSServer_ServCacheEnv() )
    {
        int pack_revision = boot_content_revision(config->content_dir);

        ToriRSServer_SetPackRevision(pack_revision);
        if( pack_revision > 0 && pack_revision != config->cache_revision )
            fprintf(stderr,
                    "torirsserver: the content tree is revision %d and the cache revision %d: "
                    "server-pack records decode as %d, the cache as %d\n",
                    pack_revision, config->cache_revision, pack_revision,
                    config->cache_revision);
    }

    /* Era feature table — approach model and nearest fallbacks. The server and
     * client must agree; this cache is OldSchool/dat2 so OSRS. */
    features = *ToriRS_Features_ForCache(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2,
                                         config->cache_revision);
    /* The server half of the client's `[features:boot] ground_click_nearest`.
     * Modern routing happens here, not in the client, so this is the knob that
     * actually decides where an unreachable ground click puts the player. */
    {
        char const* env = getenv("TORIRSSERVER_GROUND_CLICK_NEAREST");
        int model = env && env[0] ? ToriRS_Features_NearestModelByName(env) : -1;
        if( env && env[0] && model < 0 )
            fprintf(stderr,
                    "torirsserver: TORIRSSERVER_GROUND_CLICK_NEAREST must be "
                    "ring3|box10_rect|none, got '%s'\n",
                    env);
        else if( model >= 0 )
            features.ground_click_nearest_model = model;
    }
    /*
     * The unbounded fallback is a routing decision, so under a modern era it
     * is entirely the server's: the client sends a tile and nothing else. It
     * reads the SAME variable name the client half reads (app.c) rather than a
     * TORIRSSERVER_ one on purpose — the two halves disagreeing about how far a
     * click may miss is exactly the failure the shared feature field exists to
     * prevent, and one name makes an embedded boot consistent by construction.
     */
    {
        char const* env = getenv("TORIRS_GROUND_CLICK_UNBOUNDED");
        if( env && env[0] )
            features.ground_click_nearest_unbounded = env[0] != '0';
    }
    /*
     * Walking out from under a large npc. Server-only by construction — the
     * client sends OPNPC with no coordinates and never routes — so unlike the
     * ground-click knobs above there is no client half to keep in step.
     *
     * It exists so the two answers can be run back to back against the same
     * boss: a test that only ever sees the routed exit cannot show that the
     * random step-off was the thing being fixed.
     */
    {
        char const* env = getenv("TORIRSSERVER_UNDER_TARGET_ROUTES_OUT");
        if( env && env[0] )
            features.under_target_routes_out = env[0] != '0';
    }
    /*
     * Run energy. Server-only — the client is sent a percentage and computes
     * nothing — so there is no client half to keep in step, unlike the
     * ground-click knobs above. It exists so the pre- and post-2025 Agility
     * arithmetic can be measured back to back on the same account.
     */
    {
        char const* env = getenv("TORIRSSERVER_RUN_ENERGY");
        int model = env && env[0] ? ToriRS_Features_RunEnergyModelByName(env) : -1;
        if( env && env[0] && model < 0 )
            fprintf(stderr,
                    "torirsserver: TORIRSSERVER_RUN_ENERGY must be classic|osrs2025, got '%s'\n",
                    env);
        else if( model >= 0 )
            features.run_energy_model = model;
    }
    ToriRSServer_SceneSetFeatures(&features);
    fprintf(stderr,
            "torirsserver: features era=%s approach=%s op_nearest=%d ground_nearest=%s "
            "unbounded=%d under_routes_out=%d run_energy=%s\n",
            features.name,
            features.approach_model == TORIRS_APPROACH_RECT ? "rect" : "legacy",
            features.op_click_nearest_range,
            ToriRS_Features_NearestModelName(features.ground_click_nearest_model),
            features.ground_click_nearest_unbounded,
            features.under_target_routes_out,
            ToriRS_Features_RunEnergyModelName(features.run_energy_model));

    if( ToriRSServer_BootLoadContent(config->content_dir, config->cache_dir) != 0 )
        return TORIRSSERVER_BOOT_NO_PACK;

    ToriRSServer_WorldSetHome(config->home_x, config->home_z);
    /* A world whose engine_ids states `tutorial = -` has no Tutorial Island
     * content: a new character starts on the home tile, the same opt-out
     * `TORIRSSERVER_TUTORIAL_HOME=<home>` is, stated by the world rather than
     * by every launch of it. The environment, when set, still wins. */
    if( !getenv("TORIRSSERVER_TUTORIAL_HOME") && ToriRSServer_ContentEngineAbsent("tutorial") )
    {
        fprintf(stderr, "torirsserver: this world states no tutorial; a new character starts "
                        "on the home tile %d,%d\n",
                config->home_x, config->home_z);
        ToriRSServer_WorldSetTutorialHome(config->home_x, config->home_z);
    }
    else
        ToriRSServer_WorldSetTutorialHome(config->tutorial_home_x, config->tutorial_home_z);

    return ToriRSServer_ContentErrorCount();
}

void
ToriRSServer_BootFree(void)
{
    ToriRSServer_ObjInfoFree();
    ToriRSServer_NpcInfoFree();
    ToriRSServer_SeqInfoFree();
    ToriRSServer_LocInfoFree();
    ToriRSServer_StructInfoFree();
    ToriRSServer_VarbitFree();
    /* Before the content, which owns the `^constants` a dbrow's values expanded
     * from — the strdup'd copies are ours, but the diagnostics on a double free
     * are much clearer when teardown mirrors load order. */
    ToriRSServer_DbFree();
    /* Boot loaded them (ToriRSServer_SceneLocConfigsLoad); nothing else freed
     * them, so every decoded loc was still live at exit. */
    ToriRSServer_SceneLocConfigsFree();
    /* Loaded by the boot too and freed by nothing else: their next load frees
     * the previous one, so a process that boots once kept them to exit. */
    ToriRSServer_HealthbarInfoFree();
    ToriRSServer_BankFree();
    /* The cache this process booted from, when it did (its client disk was
     * handed to the world's cache, which ToriRSServer_CacheClose frees). */
    ToriRSServer_ServCacheRunningFree();
    ToriRSServer_ShopReset();
    /* The vessel configs are the cache's, freed with it
     * (ToriRSServer_CacheClose). */
    ToriRSServer_ContentFree();
}

const struct ToriRSServerWire*
ToriRSServer_BootWire(const struct ToriRSServerWire* wire)
{
    struct RSCache profile = ToriRSServer_CacheProfile();
    uint32_t const wide = RSCache_ProfileWide(&profile);
    const struct ToriRSServerWire* derived;
    char names[64];
    char wire_names[64];

    assert(wire);
    RSCache_WideName(wide, names, sizeof(names));
    /* The wire named (`--rev`, TORIRSSERVER_REV, a revconfig's wire=) is the
     * cache's own, or the base its set derives from. */
    if( wire->wide_ids == wide )
        return wire;
    if( wire->wide_ids )
    {
        /* A derived wire named outright: its set is not the cache's. */
        RSCache_WideName(wire->wide_ids, wire_names, sizeof(wire_names));
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the %s wire carries [ids] wide = %s, and the "
                "server cache was built with [ids] wide = %s (name the base wire, or a cache "
                "built with that set)\n",
                wire->name, wire_names, names);
        return NULL;
    }
    derived = ToriRSServer_WireForWideIds(wire, wide);
    if( derived )
        return derived;
    fprintf(stderr,
            "torirsserver: REFUSING TO BOOT: the server cache was built with [ids] wide = %s, and "
            "the %s wire has no revision with those ids wide (osrs243 has: osrs243.<set>)\n",
            names, wire->name);
    return NULL;
}
