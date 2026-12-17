/*
 * The server's collision for a ground decoration (shape 22) that blocks walking
 * (interact type 1, config opcode 27) but is not active, per era, on real map
 * squares out of the cache.
 *
 * The Old School client stamps the floor-decoration bit on interact type 1
 * alone (deob class85.method6698: `if (field2179 == 1) collision.method5102(x,
 * z)`, no `active` test); the 2004 client and the osrs1 launch build also ask
 * for active (ClientBuild.java 307/508). ToriRS_FeatureTable says which
 * (ground_decor_blocks_inactive), and the client's world_collision.u.c reads
 * the same field (test-world-builder, test_ground_decor_blocks_per_era), so the
 * two collision maps cannot disagree.
 *
 * The spot is one the cache itself leaves open: a Chambers of Xeric wall top
 * (raids_wall_top_corner_outer: blockwalk=1, active=0) standing as a ground
 * decoration on a tile whose own settings do not block, m51_82 (2,43) level 0.
 * Our content used to clear `blockwalk` on the wall tops; the cache's record
 * is what is loaded here.
 *
 *   make -C src test-collision-ground-decor [GROUND_DECOR_CACHE=<client cache>]
 *       [GROUND_DECOR_SERVER_CACHE=<the pair's server half>]
 *   (without a server cache the records come from the server pack, as
 *   ToriRSServer_ServPackDir finds it: TORIRSSERVER_PACK_DIR, `<cache>.serverpack`
 *   or the content's build/serverpack)
 */

#include "torirs_server_scene.h"
#include "test_server_cache.h"
#include "torirs_server_servpack.h"
#include "torirs_server_servcache.h"
#include <assert.h>

#include "features/features.h"
#include "world/map/collision_map.h"

#include <rscache.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond, msg)                                                       \
    do                                                                         \
    {                                                                          \
        if( cond )                                                             \
            printf("  ok   %s\n", (msg));                                      \
        else                                                                   \
        {                                                                      \
            printf("  FAIL %s (%s:%d)\n", (msg), __FILE__, __LINE__);          \
            g_fail++;                                                          \
        }                                                                      \
    } while( 0 )

struct Spot
{
    const char* what;
    int x, z, level;
    const char* loc_name; /* for the message only */
    int loc_id;
};

/* m51_82 is 3264,5248; (2,43) level 0. raids_wall_top_corner_outer is 29784
 * (the cache's loc member list). */
static const struct Spot k_spots[] = {
    { "CoX wall top on an open tile", 3266, 5291, 0, "raids_wall_top_corner_outer", 29784 },
};

static int
floor_flag(
    const struct Spot* s)
{
    struct CollisionMap* cm = ToriRSServer_SceneCollision(s->level);
    int lx = s->x - ToriRSServer_SceneBaseX();
    int lz = s->z - ToriRSServer_SceneBaseZ();

    assert(cm);
    assert(lx >= 0 && lz >= 0 && lx < cm->size_x && lz < cm->size_z);
    return (cm->flags[collision_map_index_at(cm, lx, lz)] & COLL_FLAG_FLOOR) != 0;
}

static void
load_loc_configs(
    const char* cache_dir,
    const char* server_cache_dir)
{
    struct RSCache_ServerPack pack;
    char pack_dir[1024];

    if( server_cache_dir && server_cache_dir[0] )
    {
        /* A world pair's server half, bound the way the server boots on one
         * (torirs_server_boot.c). */
        static struct ToriRSServerCache cache;
        static int opened;

        if( !opened && !ToriRSServer_ServCacheOpen(&cache, server_cache_dir) )
            exit(1);
        opened = 1;
        ToriRSServer_ServPackOpenCache(&pack, &cache);
        if( ToriRSServer_SceneLocConfigsLoad(&pack) <= 0 )
        {
            fprintf(stderr, "collision_ground_decor_test: no loc configs in %s\n", server_cache_dir);
            exit(1);
        }
        ToriRSServer_ServPackCloseCache(&pack);
        return;
    }
    ToriRSServer_ServPackDir("OSRS-Content/osrs-content", cache_dir, pack_dir, sizeof(pack_dir));
    if( !ToriRSServer_ServPackOpen(&pack, pack_dir) )
        exit(1);
    if( ToriRSServer_SceneLocConfigsLoad(&pack) <= 0 )
    {
        fprintf(stderr, "collision_ground_decor_test: no loc configs in %s\n", pack_dir);
        exit(1);
    }
    RSCache_ServerPackClose(&pack);
}

int
main(int argc, char** argv)
{
    const char* cache_dir = argc > 1 ? argv[1] : "cache.osrs243";
    struct RSCache_Dat2Disk* disk = TestServerCache_Open(cache_dir);

    printf("collision_ground_decor_test: cache %s\n", cache_dir);
    if( !disk )
    {
        printf("FAIL no cache at %s\n", cache_dir);
        return 1;
    }

    for( size_t i = 0; i < sizeof(k_spots) / sizeof(k_spots[0]); i++ )
    {
        const struct Spot* s = &k_spots[i];
        char msg[256];

        for( int era = 0; era < 2; era++ )
        {
            int slot;

            /* A square's collision is stamped when it is first built and the
             * store keeps it after its window lets go (its linger): each era
             * starts from nothing (SceneFree releases the window and the
             * records, SquaresDropUnheld the squares). */
            load_loc_configs(cache_dir, argc > 2 ? argv[2] : NULL);
            ToriRSServer_SceneSetFeatures(era ? ToriRS_Features_OSRS() : ToriRS_Features_OSRS1());
            if( !ToriRSServer_SceneBuild(disk, s->x >> 3, s->z >> 3) )
            {
                printf("  FAIL %s: no scene at %d,%d\n", s->what, s->x, s->z);
                g_fail++;
                continue;
            }
            slot = ToriRSServer_SceneFindStaticLoc(s->x, s->z, s->level, RSCACHE_LOC_SHAPE_FLOOR_DECORATION);
            snprintf(msg, sizeof(msg), "%s: %s is the ground decoration at %d,%d,%d", s->what,
                     s->loc_name, s->x, s->z, s->level);
            CHECK(slot >= 0 && ToriRSServer_SceneLoc(slot)->loc_id == s->loc_id, msg);
            if( era )
            {
                snprintf(msg, sizeof(msg), "%s: Old School blocks it (interact type 1 alone)", s->what);
                CHECK(floor_flag(s), msg);
            }
            else
            {
                snprintf(msg, sizeof(msg), "%s: osrs1 leaves it walkable (blockwalk and active)", s->what);
                CHECK(!floor_flag(s), msg);
            }
            ToriRSServer_SceneFree();
            ToriRSServer_SceneSquaresDropUnheld();
        }
    }

    if( g_fail )
    {
        printf("collision_ground_decor_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("collision_ground_decor_test: all checks passed\n");
    return 0;
}

/* No player here: the placed record is the untransformed one. */
int
ToriRSServer_VarbitGet(
    const struct ToriRSServerPlayer* player,
    int varbit_id)
{
    (void)player;
    (void)varbit_id;
    return 0;
}
