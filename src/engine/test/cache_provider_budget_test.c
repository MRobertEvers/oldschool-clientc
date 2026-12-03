/*
 * A provider instance's own budgets and owner-supplied seams
 * (engine/cache_provider.h: struct CacheProviderBudgets, CacheProvider_SetAudioLoads,
 * CacheProvider_SetBootMark): what a second instance -- a worker program's --
 * is built with instead of the game thread's.
 *
 *  - the game thread's defaults: no ceiling on insert, a trim keeps model_keep;
 *  - a ceiling: an insert past it evicts least recently used first, down to
 *    three quarters, never an entry touched since the last budget mark, and
 *    counts an overrun when only held entries are left;
 *  - no audio loads installed: no sound or music load is made;
 *  - the boot marks go to the owner's hook, and nowhere without one.
 */
#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/torirs_types.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct ToriRS_Model*
fake_model(void)
{
    struct ToriRS_Model* model = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model));

    assert(model);
    return model;
}

struct Fixture
{
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
};

static void
fixture_init(struct Fixture* fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->provider.vtable = &fx->vtable;
    CacheProvider_InitEngineCaches(&fx->provider);
}

static void
add_models(
    struct CacheProvider* p,
    int from,
    int to)
{
    for( int id = from; id <= to; id++ )
        CacheProvider_ModelAdd(p, id, fake_model());
}

static int
resident(
    struct CacheProvider* p,
    int id)
{
    return CacheProvider_ModelGet(p, id) != NULL;
}

static void
test_defaults(void)
{
    struct Fixture fx;
    struct CacheProviderBudgets d = CacheProvider_BudgetsDefault();

    fixture_init(&fx);
    CHECK(d.model_insert_max == 0);
    CHECK(d.sprite_insert_max == 0);
    CHECK(d.map_square_insert_max == 0);
    CHECK(fx.provider.budgets.model_keep == d.model_keep);
    /* No ceiling: every insert stays until a trim. */
    add_models(&fx.provider, 1, (int)d.model_keep + 100);
    CHECK((size_t)fx.provider.model_cache->size == d.model_keep + 100);
    CHECK(fx.provider.budget_overruns == 0);
    /* The trim between builds keeps model_keep, the most recently used. */
    CacheProvider_TrimDerivedCaches(&fx.provider);
    CHECK((size_t)fx.provider.model_cache->size == d.model_keep);
    CHECK(!resident(&fx.provider, 1));
    CHECK(resident(&fx.provider, (int)d.model_keep + 100));
    CacheProvider_FreeEngineCaches(&fx.provider);
}

static void
test_ceiling_holds_what_the_build_touched(void)
{
    struct Fixture fx;
    struct CacheProviderBudgets b = CacheProvider_BudgetsDefault();

    fixture_init(&fx);
    b.model_keep = 4;
    b.model_insert_max = 8;
    CacheProvider_SetBudgets(&fx.provider, &b);

    add_models(&fx.provider, 1, 8);
    CHECK(fx.provider.model_cache->size == 8);
    /* A build starts; it reads 1 and 2 (it still needs them). */
    CacheProvider_BudgetMark(&fx.provider);
    CHECK(resident(&fx.provider, 1));
    CHECK(resident(&fx.provider, 2));
    /* The ninth insert passes the ceiling: down to 6, the oldest unheld out
     * (3, 4 and 5); 1 and 2, older by insert, are held. */
    add_models(&fx.provider, 9, 9);
    CHECK(fx.provider.model_cache->size == 6);
    CHECK(!resident(&fx.provider, 3));
    CHECK(!resident(&fx.provider, 4));
    CHECK(!resident(&fx.provider, 5));
    CHECK(fx.provider.budget_overruns == 0);
    /* (the probes above read 3..5 as misses: nothing was re-added) */

    /* Another build marks and touches everything left: 1 2 6 7 8 9. Its
     * inserts past the ceiling find nothing it may evict: an overrun, and
     * every record it needs stays. */
    CacheProvider_BudgetMark(&fx.provider);
    for( int id = 1; id <= 9; id++ )
        (void)resident(&fx.provider, id);
    add_models(&fx.provider, 10, 12);
    CHECK(fx.provider.model_cache->size == 9);
    CHECK(fx.provider.budget_overruns == 1);
    for( int id = 6; id <= 12; id++ )
        CHECK(resident(&fx.provider, id));
    CHECK(resident(&fx.provider, 1));
    CHECK(resident(&fx.provider, 2));

    /* Between builds the trim keeps model_keep. */
    CacheProvider_TrimDerivedCaches(&fx.provider);
    CHECK(fx.provider.model_cache->size == 4);
    CacheProvider_FreeEngineCaches(&fx.provider);
}

static int g_marks;
static char g_last_mark[48];

static void
on_mark(
    void* user,
    char const* name)
{
    CHECK(user == (void*)&g_marks);
    g_marks++;
    snprintf(g_last_mark, sizeof(g_last_mark), "%s", name);
}

static void
test_owner_seams(void)
{
    struct Fixture fx;

    fixture_init(&fx);
    /* No audio loads installed: this instance makes no audio load. */
    CHECK(fx.provider.audio_loads == NULL);
    CHECK(CreateTask_SoundLoad(&fx.provider, 1) == NULL);
    CHECK(CreateTask_MusicLoad(&fx.provider, NULL, 1, 0) == NULL);
    /* No hook: a boot mark goes nowhere. */
    CacheProvider_BootMark(&fx.provider, "resident:start");
    CHECK(g_marks == 0);
    CacheProvider_SetBootMark(&fx.provider, on_mark, &g_marks);
    CacheProvider_BootMark(&fx.provider, "resident:filled");
    CHECK(g_marks == 1);
    CHECK(strcmp(g_last_mark, "resident:filled") == 0);
    CacheProvider_FreeEngineCaches(&fx.provider);
}

int
main(void)
{
    test_defaults();
    test_ceiling_holds_what_the_build_touched();
    test_owner_seams();
    if( g_failures )
    {
        printf("cache_provider_budget_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("cache_provider_budget_test: all passed\n");
    return 0;
}
