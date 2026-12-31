/* How entities look (world/entity_models.h), alone: the old look stays until the new asset is
 * filled, all who wait for one asset show it at once, and every lock is handed back exactly
 * once. */
#include "mem/torirs_mem.h"
#include "world/entity_models.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    ASSETS = 100,
    CROWD = 1000
};

static int g_locks[ASSETS];

static void
want(
    struct EntityModels* l,
    int entity,
    int asset)
{
    g_locks[asset]++;
    EntityModels_RequestModel(l, entity, asset);
}

static void
unlock_unused(struct EntityModels* l)
{
    struct EntityModelUnused unused;

    while( EntityModels_TakeUnused(l, &unused) )
    {
        CHECK(!unused.is_instance);
        g_locks[unused.id]--;
        CHECK(g_locks[unused.id] >= 0);
    }
}

static int
shown(
    struct EntityModels const* l,
    int entity)
{
    return EntityModels_FindModel(l, entity)->shown_asset;
}

int
main(void)
{
    struct EntityModels l = { 0 };

    ToriMem_Init();

    /* The old one stays until the new one is filled. */
    want(&l, 1, 10);
    CHECK(shown(&l, 1) == 0);
    EntityModels_ShowLoaded(&l, 10, 200, 30);
    CHECK(shown(&l, 1) == 10);
    CHECK(
        EntityModels_FindModel(&l, 1)->height == 200 &&
        EntityModels_FindModel(&l, 1)->radius == 30);
    want(&l, 1, 11);
    CHECK(shown(&l, 1) == 10);
    EntityModels_ShowLoaded(&l, 12, 1, 1); /* nobody's */
    CHECK(shown(&l, 1) == 10);

    /* He wants yet another one before that one is filled: it is not shown when it comes. */
    want(&l, 1, 13);
    EntityModels_ShowLoaded(&l, 11, 1, 1);
    CHECK(shown(&l, 1) == 10);
    /* And back to the one that he shows: he waits for nothing. */
    want(&l, 1, 10);
    EntityModels_ShowLoaded(&l, 13, 1, 1);
    CHECK(shown(&l, 1) == 10 && l.waiting_count == 0);
    unlock_unused(&l);
    CHECK(g_locks[10] == 1 && g_locks[11] == 0 && g_locks[13] == 0);

    /* Another one takes his place while he waits. */
    want(&l, 1, 14);
    EntityModels_MoveToEntity(&l, 1, 2);
    CHECK(!EntityModels_FindModel(&l, 1) && shown(&l, 2) == 10);
    EntityModels_ShowLoaded(&l, 14, 5, 5);
    CHECK(shown(&l, 2) == 14 && l.waiting_count == 0);

    /* A crowd, that waits for a few; some leave first. */
    for( int i = 0; i < CROWD; i++ )
        want(&l, 100 + i, 20 + i % 7);
    for( int i = 0; i < CROWD; i += 3 )
        EntityModels_RemoveModel(&l, 100 + i);
    for( int asset = 20; asset < 27; asset++ )
        EntityModels_ShowLoaded(&l, asset, asset, 0);
    CHECK(l.waiting_count == 0);
    for( int i = 0; i < CROWD; i++ )
        CHECK(i % 3 == 0 ? !EntityModels_FindModel(&l, 100 + i) : shown(&l, 100 + i) == 20 + i % 7);

    /* All go: no lock is left. */
    EntityModels_RemoveModel(&l, 2);
    for( int i = 0; i < CROWD; i++ )
        EntityModels_RemoveModel(&l, 100 + i);
    unlock_unused(&l);
    for( int i = 0; i < ASSETS; i++ )
        CHECK(g_locks[i] == 0);
    EntityModels_Free(&l);
    printf("looks: PASS\n");
    return 0;
}
