/* ModelFacts alone: unknown is not absent, growth keeps what it knew, kept
 * bytes read back or are refused. Links modelfacts.c and ToriMem only. */
#include "mem/torirs_mem.h"
#include "modelfacts/modelfacts.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                  \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

int
main(void)
{
    struct ModelFacts* facts = NULL;
    struct ModelFacts* other = NULL;
    struct ModelFacts* kept;
    uint8_t* bytes;

    ToriMem_Init();
    CHECK(ModelFacts_Get(facts, 5).flags == 0);
    ModelFacts_Set(&facts, 5, true, true, -312);
    CHECK(
        ModelFacts_Get(facts, 5).flags ==
        (MODELFACTS_KNOWN | MODELFACTS_VERTICES | MODELFACTS_FACES));
    CHECK(ModelFacts_Get(facts, 5).min_y == -312);
    CHECK(ModelFacts_Get(facts, 4).flags == 0);
    CHECK(ModelFacts_Get(facts, -1).flags == 0);
    CHECK(ModelFacts_Get(facts, 1 << 20).flags == 0);
    /* Known and empty is an answer. */
    ModelFacts_Set(&facts, 6, false, false, 0);
    CHECK(ModelFacts_Get(facts, 6).flags == MODELFACTS_KNOWN);
    ModelFacts_Set(&facts, 6, false, false, 0);
    CHECK(facts->known_count == 2);
    /* Growth keeps. */
    ModelFacts_Set(&facts, 62901, true, true, -32768);
    CHECK(facts->id_count >= 62902);
    CHECK(ModelFacts_Get(facts, 5).min_y == -312);
    CHECK(ModelFacts_Get(facts, 62901).min_y == -32768);
    CHECK(facts->known_count == 3);
    ModelFacts_Reserve(&facts, 100);
    CHECK(facts->id_count >= 62902);

    ModelFacts_Seal(facts);
    bytes = malloc(facts->total_bytes);
    assert(bytes);
    memcpy(bytes, facts, facts->total_bytes);
    kept = ModelFacts_FromBytes(bytes, facts->total_bytes);
    CHECK(kept && memcmp(kept, facts, facts->total_bytes) == 0);
    ModelFacts_Free(kept);
    CHECK(!ModelFacts_FromBytes(bytes, facts->total_bytes - 1));
    CHECK(!ModelFacts_FromBytes(bytes, 7));
    bytes[facts->total_bytes - 1] ^= 1;
    CHECK(!ModelFacts_FromBytes(bytes, facts->total_bytes));
    bytes[facts->total_bytes - 1] ^= 1;
    bytes[4] ^= 1; /* the version */
    CHECK(!ModelFacts_FromBytes(bytes, facts->total_bytes));
    free(bytes);

    ModelFacts_Set(&other, 5, true, true, 0);
    ModelFacts_Set(&other, 9, true, false, -7);
    ModelFacts_Merge(&facts, other);
    CHECK(ModelFacts_Get(facts, 5).min_y == -312);
    CHECK(ModelFacts_Get(facts, 9).min_y == -7);
    CHECK(facts->known_count == 4);

    ModelFacts_Free(facts);
    ModelFacts_Free(other);
    ModelFacts_Free(NULL);
    printf("modelfacts_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
