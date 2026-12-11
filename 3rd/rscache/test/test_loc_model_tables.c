/*
 * A loc record that states its model table twice keeps both, as stated: the
 * first in model_table, the second in low_detail_model_table.
 *
 * The client has one table slot. It keeps the FIRST table and, in low memory
 * only, lets a later one replace it (OSRS 239 deob class393 438/454,
 * `var4 != null && !field4926` skips it; 242 class406 536/562 the same). So
 * the second table is the low-detail one, and a decoder that kept only the
 * last drew Seers' Village (roofkit 25913) with its flat placeholder roofs.
 * The decoder discards neither and picks neither; the caller does
 * (ToriRS_LocationModelTable). This holds the decoder to keeping both and the
 * encoder to writing both back. A third table is the client's low-memory rule
 * again: each later table replaces the low-memory one, so the LAST wins (L1;
 * this once aborted the decode on data). No cache needed: the record is built
 * here, in the 25913 shape (opcode 6 twice), in the OldSchool 237 layout.
 */

#include "datatypes/dat2_config_loc.h"
#include "rscache.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

static void
check(int ok, const char* what)
{
    g_checks++;
    if( !ok )
        g_failures++;
    printf("loc-model-tables: %-58s %s\n", what, ok ? "ok" : "FAILED");
}

static struct RSCache g_profile; /* osrs237 */

/* op 6: 2 x (g4 model, g1 shape); op 6 again; terminator. */
static const uint8_t k_two_shaped[] = {
    0x06, 0x02, 0x00, 0x00, 0x3B, 0x6B, 0x0C, 0x00, 0x00, 0x3B, 0x7B, 0x0D,
    0x06, 0x02, 0x00, 0x00, 0x6A, 0xE6, 0x0C, 0x00, 0x00, 0x6A, 0xD5, 0x0D,
    0x00,
};
/* op 7: 2 x g4; op 7: 1 x g4; terminator. */
static const uint8_t k_flat_then_flat[] = {
    0x07, 0x02, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x0B,
    0x07, 0x01, 0x00, 0x00, 0x00, 0x0C,
    0x00,
};
/* op 7 three times: no cache states a third table. */
static const uint8_t k_three_flat[] = {
    0x07, 0x01, 0x00, 0x00, 0x00, 0x0A, 0x07, 0x01, 0x00, 0x00,
    0x00, 0x0B, 0x07, 0x01, 0x00, 0x00, 0x00, 0x0C, 0x00,
};

static void
check_two_shaped(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    struct RSCache_Dat2ConfigLoc again;
    const struct RSCache_Dat2ConfigLocModelTable* table;
    const struct RSCache_Dat2ConfigLocModelTable* low;
    uint8_t out[512];
    uint32_t written;

    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &loc, (char*)k_two_shaped, (int)sizeof(k_two_shaped));
    table = &loc.model_table;
    low = &loc.low_detail_model_table;
    check(loc._consumed == (int)sizeof(k_two_shaped), "both tables are consumed");
    check(
        table->opcode == 6 && table->count == 2 && table->models[0][0] == 15211 &&
            table->shapes[0] == 12 && table->models[1][0] == 15227 && table->shapes[1] == 13,
        "the first is model_table");
    check(
        low->opcode == 6 && low->count == 2 && low->models[0][0] == 27366 && low->shapes[0] == 12 &&
            low->models[1][0] == 27349 && low->shapes[1] == 13,
        "the second is low_detail_model_table");

    written = RSCache_Dat2ConfigLocEncode(&g_profile, &loc, out, sizeof(out));
    check(
        written == sizeof(k_two_shaped) && memcmp(out, k_two_shaped, written) == 0,
        "the encoder writes both back, model_table first");
    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &again, (char*)out, (int)written);
    check(
        again.model_table.models[0][0] == 15211 &&
            again.low_detail_model_table.models[0][0] == 27366,
        "and a decode of that reads the same two tables");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
    RSCache_Dat2ConfigLocFreeInplace(&again);
}

static void
check_flat(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    const struct RSCache_Dat2ConfigLocModelTable* low;

    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &loc, (char*)k_flat_then_flat, (int)sizeof(k_flat_then_flat));
    low = &loc.low_detail_model_table;
    check(
        loc.model_table.opcode == 7 && !loc.model_table.shapes && loc.model_table.lengths[0] == 2 &&
            loc.model_table.models[0][1] == 11,
        "a flat first table is model_table");
    check(
        low->opcode == 7 && !low->shapes && low->count == 1 && low->lengths[0] == 1 &&
            low->models[0][0] == 12,
        "a flat second table is kept flat");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

static void
check_one_table(void)
{
    struct RSCache_Dat2ConfigLoc loc;

    /* The first table of k_two_shaped alone. */
    uint8_t one[13];
    memcpy(one, k_two_shaped, 12);
    one[12] = 0x00;
    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &loc, (char*)one, (int)sizeof(one));
    check(
        loc.model_table.count == 2 && loc.low_detail_model_table.count == 0 &&
            !loc.low_detail_model_table.models,
        "a record with one table has no low-detail table");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

/* A third table: the first stays the regular one, the last is the low-detail
 * one (L1), and the decode consumes the whole record. */
static void
check_three_tables_last_wins(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &loc, (char*)k_three_flat, (int)sizeof(k_three_flat));
    check(loc._consumed == (int)sizeof(k_three_flat), "a third model table is consumed");
    check(
        loc.model_table.count == 1 && loc.model_table.models[0][0] == 10,
        "the first table stays model_table");
    check(
        loc.low_detail_model_table.count == 1 && loc.low_detail_model_table.models[0][0] == 12,
        "the last table is the low-detail one");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

int
main(void)
{
    bool named = RSCache_ProfileByName("osrs237", &g_profile);
    assert(named);
    (void)named;
    check_two_shaped();
    check_flat();
    check_one_table();
    check_three_tables_last_wins();
    if( g_failures )
    {
        printf("loc-model-tables: FAILURES (%d of %d)\n", g_failures, g_checks);
        return 1;
    }
    printf("loc-model-tables: %d checks passed\n", g_checks);
    return 0;
}
