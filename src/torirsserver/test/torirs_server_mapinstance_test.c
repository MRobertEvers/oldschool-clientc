/* Session-local map-instance flags and integer registers. */

#include "torirs_server_mapinstance.h"
#include "test_server_cache.h"

#include <limits.h>
#include <stdio.h>

static int g_fail;

#define CHECK_EQ(got, want, msg)                                               \
    do                                                                         \
    {                                                                          \
        long long gv = (long long)(got), wv = (long long)(want);               \
        if( gv == wv )                                                         \
            printf("  ok   %s == %lld\n", (msg), gv);                         \
        else                                                                   \
        {                                                                      \
            printf("  FAIL %s: got %lld want %lld (%s:%d)\n", (msg), gv, wv,  \
                   __FILE__, __LINE__);                                        \
            g_fail++;                                                          \
        }                                                                      \
    } while( 0 )

int
main(int argc, char** argv)
{
    const char* cache_dir = argc > 1 ? argv[1] : "cache.osrs239";
    struct RSCache_Dat2Disk* disk = TestServerCache_Open(cache_dir);
    int handle;
    int recycled;

    if( !disk )
    {
        printf("  FAIL no cache at %s\n", cache_dir);
        return 1;
    }
    ToriRSServer_MapInstanceReset();
    handle = ToriRSServer_MapInstanceAlloc(disk, 8, 8);
    CHECK_EQ(handle > 0, 1, "instance allocated");
    CHECK_EQ(ToriRSServer_MapInstanceSetOwner(handle, 77), 1, "instance owner writes");
    CHECK_EQ(ToriRSServer_MapInstanceFindOwner(77, 0), handle,
             "owner lookup accepts a zero flag mask");
    CHECK_EQ(ToriRSServer_MapInstanceFlagSet(handle, 0x40000000, 1), 1,
             "high content-family flag writes");
    CHECK_EQ(ToriRSServer_MapInstanceFindOwner(77, 0x40000000), handle,
             "owner lookup requires the requested family flag");
    CHECK_EQ(ToriRSServer_MapInstanceFindOwner(77, 1), 0,
             "owner lookup rejects a missing flag");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, 0), 0, "register starts clear");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, TORIRSSERVER_MAPINSTANCE_VARS - 1), 0,
             "last register starts clear");
    CHECK_EQ(ToriRSServer_MapInstanceVarSet(handle, 0, 42), 1, "first register writes");
    CHECK_EQ(ToriRSServer_MapInstanceVarSet(handle, TORIRSSERVER_MAPINSTANCE_VARS - 1, INT_MIN), 1,
             "last register accepts signed values");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, 0), 42, "first register reads");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, TORIRSSERVER_MAPINSTANCE_VARS - 1), INT_MIN,
             "last register reads signed value");
    CHECK_EQ(ToriRSServer_MapInstanceVarSet(handle, -1, 1), 0, "negative slot rejected");
    CHECK_EQ(ToriRSServer_MapInstanceVarSet(handle, TORIRSSERVER_MAPINSTANCE_VARS, 1), 0,
             "past-end slot rejected");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, -1), 0, "invalid read is zero");

    /* The linger clock. Default on, per-group emptiness, armed only by real
     * occupancy — the invariants world_mapinstance_linger leans on. */
    CHECK_EQ(ToriRSServer_MapInstanceLinger(handle), TORIRSSERVER_MAPINSTANCE_LINGER_DEFAULT,
             "linger defaults on");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 0), 0,
             "never-entered instance never expires");
    CHECK_EQ(ToriRSServer_MapInstanceSetLinger(handle, 2), 1, "linger writes");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 1), 0, "occupied tick arms");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 0), 0, "first empty tick holds");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 1), 0, "reoccupation resets the clock");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 0), 0, "empty tick 1 of 2 holds");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 0), 1, "empty tick 2 of 2 expires");
    CHECK_EQ(ToriRSServer_MapInstanceSetLinger(handle, 0), 1, "linger opt-out writes");
    CHECK_EQ(ToriRSServer_MapInstanceLingerTick(handle, 0), 0,
             "opted-out instance never expires");
    CHECK_EQ(ToriRSServer_MapInstanceSetLingerGroup(handle, 9), 1, "linger group writes");
    CHECK_EQ(ToriRSServer_MapInstanceLingerGroup(handle), 9, "linger group reads");

    CHECK_EQ(ToriRSServer_MapInstanceFree(disk, handle), 1, "instance freed");
    CHECK_EQ(ToriRSServer_MapInstanceLinger(handle), 0, "dead handle lingers zero");
    CHECK_EQ(ToriRSServer_MapInstanceLingerGroup(handle), 0, "dead handle has no group");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(handle, 0), 0, "dead instance reads zero");
    recycled = ToriRSServer_MapInstanceAlloc(disk, 8, 8);
    CHECK_EQ(recycled, handle, "allocator recycled handle");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(recycled, 0), 0,
             "recycled instance erased first register");
    CHECK_EQ(ToriRSServer_MapInstanceVarGet(recycled, TORIRSSERVER_MAPINSTANCE_VARS - 1), 0,
             "recycled instance erased last register");
    CHECK_EQ(ToriRSServer_MapInstanceLinger(recycled), TORIRSSERVER_MAPINSTANCE_LINGER_DEFAULT,
             "recycled instance re-arms the default linger");
    CHECK_EQ(ToriRSServer_MapInstanceLingerGroup(recycled), 0,
             "recycled instance left the old tenant's group");
    ToriRSServer_MapInstanceReset();

    /* What a client is sent of the map is the 13x13 zones around its player:
     * from anywhere in an instance, 55 tiles past its edge at the most. Nobody
     * else's instance is in there, whatever the sizes beside each other. */
    {
        static const int zones[][2] = {
            { 8,  8  },
            { 8,  8  },
            { 16, 8  },
            { 1,  1  },
            { 16, 16 },
            { 8,  16 }
        };
        enum
        {
            HELD = 6,
            SENT_PAST = 55
        };
        int held[HELD];
        int strangers = 0;

        for( int i = 0; i < HELD; i++ )
        {
            held[i] = ToriRSServer_MapInstanceAlloc(disk, zones[i][0], zones[i][1]);
            CHECK_EQ(held[i] > 0, 1, "one more instance beside the others");
        }
        for( int i = 0; i < HELD; i++ )
        {
            int x;
            int z;
            int width;
            int height;

            CHECK_EQ(
                ToriRSServer_MapInstanceBounds(held[i], &x, &z, &width, &height), 1, "its bounds");
            for( int tx = x - SENT_PAST; tx < x + width + SENT_PAST; tx++ )
                for( int tz = z - SENT_PAST; tz < z + height + SENT_PAST; tz++ )
                {
                    int there = ToriRSServer_MapInstanceFind(tx, tz);

                    if( there && there != held[i] )
                        strangers++;
                }
        }
        CHECK_EQ(strangers, 0, "tiles of another instance within a client's reach");
    }
    ToriRSServer_MapInstanceReset();

    /* Zone rotation is the OSRS client's: source (x, z) lands on
     * class133.method3118 / class147.method3210 -- (z, 7-x) at r=1 -- which is
     * clockwise, the same sense a loc's angle turns (+r). These were once
     * mirrored at r=1 and r=3 on both server and client, which agreed with
     * each other and so passed everything but a look at a turned room: every
     * wall faced out of it. */
    for( int r = 0; r < 4; r++ )
    {
        for( int sx = 0; sx < 8; sx++ )
        {
            for( int sz = 0; sz < 8; sz++ )
            {
                int ref_x = r == 0 ? sx : r == 1 ? sz : r == 2 ? 7 - sx : 7 - sz;
                int ref_z = r == 0 ? sz : r == 1 ? 7 - sx : r == 2 ? 7 - sz : sx;
                int dx;
                int dz;
                int back_x;
                int back_z;

                ToriRSServer_MapInstanceRotateToDst(r, sx, sz, 1, 1, &dx, &dz);
                ToriRSServer_MapInstanceRotateToSrc(r, dx, dz, &back_x, &back_z);
                if( dx != ref_x || dz != ref_z || back_x != sx || back_z != sz )
                {
                    printf("  FAIL r=%d src (%d,%d): dst (%d,%d) want (%d,%d), back (%d,%d)\n",
                           r, sx, sz, dx, dz, ref_x, ref_z, back_x, back_z);
                    g_fail++;
                }
            }
        }
    }
    {
        int dx;
        int dz;

        /* A wall on the west edge (angle 0) at (0, 3), turned once, has angle 1
         * -- the north edge -- so its tile must be on the north row. */
        ToriRSServer_MapInstanceRotateToDst(1, 0, 3, 1, 1, &dx, &dz);
        CHECK_EQ(dx, 3, "west wall turned cw: x");
        CHECK_EQ(dz, 7, "west wall turned cw: on the north row, where angle 1 puts it");
        /* A 2x1 loc at the source's south-west corner keeps covering the
         * corner's tiles: after one clockwise turn they are (0,6)-(0,7). */
        ToriRSServer_MapInstanceRotateToDst(1, 0, 0, 2, 1, &dx, &dz);
        CHECK_EQ(dx, 0, "2x1 loc turned cw: x");
        CHECK_EQ(dz, 6, "2x1 loc turned cw: south-west corner moved down its extent");
    }

    if( g_fail )
    {
        printf("ToriRSServer_MapInstanceTest: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("ToriRSServer_MapInstanceTest: all checks passed\n");
    return 0;
}
