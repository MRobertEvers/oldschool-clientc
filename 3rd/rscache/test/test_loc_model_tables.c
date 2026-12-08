/*
 * A loc record that states its model table twice keeps both: the regular
 * table and the low-detail one.
 *
 * The client has one table slot. It keeps the FIRST table and, in low memory
 * only, lets a later one replace it (OSRS 239 deob class393 438/454,
 * `var4 != null && !field4926` skips it; 242 class406 536/562 the same). So
 * the second table is the low-detail one, and a decoder that kept only the
 * last drew Seers' Village (roofkit 25913) with its flat placeholder roofs.
 * This holds the decoder to keeping both and the encoder to writing both
 * back. No cache needed: the record is built here, in the 25913 shape
 * (opcode 6 twice).
 */

#include "datatypes/dat2_config_loc.h"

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

#define FLAGS                                                                                      \
    (RSCACHE_CONFIG_LOC_DECODE_DAT2 | RSCACHE_CONFIG_LOC_DECODE_OSRS_220 |                         \
     RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS | RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS)

/* op 6: 2 x (g4 model, g1 shape); op 6 again; op 7: 1 x g4; terminator. */
static const uint8_t k_two_shaped[] = {
    0x06, 0x02, 0x00, 0x00, 0x3B, 0x6B, 0x0C, 0x00, 0x00, 0x3B, 0x7B, 0x0D,
    0x06, 0x02, 0x00, 0x00, 0x6A, 0xE6, 0x0C, 0x00, 0x00, 0x6A, 0xD5, 0x0D,
    0x00,
};
/* op 7 three times: a low-memory client ends with the third. */
static const uint8_t k_three_flat[] = {
    0x07, 0x01, 0x00, 0x00, 0x00, 0x0A, 0x07, 0x01, 0x00, 0x00,
    0x00, 0x0B, 0x07, 0x01, 0x00, 0x00, 0x00, 0x0C, 0x00,
};
static const uint8_t k_flat_then_flat[] = {
    0x07, 0x02, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x0B,
    0x07, 0x01, 0x00, 0x00, 0x00, 0x0C,
    0x00,
};

static void
check_two_shaped(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    struct RSCache_Dat2ConfigLoc again;
    const struct RSCache_Dat2ConfigLocModelTable* low;
    uint8_t out[512];
    uint32_t written;

    RSCache_Dat2ConfigLocDecodeInplace(&loc, (char*)k_two_shaped, (int)sizeof(k_two_shaped), FLAGS);
    check(loc._consumed == (int)sizeof(k_two_shaped), "both tables are consumed");
    check(
        loc.shapes_and_model_count == 2 && loc.models[0][0] == 15211 && loc.shapes[0] == 12 &&
            loc.models[1][0] == 15227 && loc.shapes[1] == 13,
        "the first table is the one drawn");
    low = RSCache_Dat2ConfigLocLowDetailTable(&loc);
    check(
        low && low->opcode == 6 && low->count == 2 && low->models[0][0] == 27366 &&
            low->shapes[0] == 12 && low->models[1][0] == 27349 && low->shapes[1] == 13,
        "the second is kept as the low-detail table");

    written = RSCache_Dat2ConfigLocEncodeFlags(&loc, FLAGS, out, sizeof(out));
    check(
        written == sizeof(k_two_shaped) && memcmp(out, k_two_shaped, written) == 0,
        "the encoder writes both back, first table first");
    RSCache_Dat2ConfigLocDecodeInplace(&again, (char*)out, (int)written, FLAGS);
    low = RSCache_Dat2ConfigLocLowDetailTable(&again);
    check(
        again.models[0][0] == 15211 && low && low->models[0][0] == 27366,
        "and a decode of that reads the same two tables");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
    RSCache_Dat2ConfigLocFreeInplace(&again);
}

static void
check_flat(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    const struct RSCache_Dat2ConfigLocModelTable* low;

    RSCache_Dat2ConfigLocDecodeInplace(
        &loc, (char*)k_flat_then_flat, (int)sizeof(k_flat_then_flat), FLAGS);
    low = RSCache_Dat2ConfigLocLowDetailTable(&loc);
    check(
        !loc.shapes && loc.lengths[0] == 2 && loc.models[0][1] == 11,
        "a flat first table stays the drawn one");
    check(
        low && !low->shapes && low->count == 1 && low->lengths[0] == 1 &&
            low->models[0][0] == 12,
        "a flat later table is kept flat");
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
    RSCache_Dat2ConfigLocDecodeInplace(&loc, (char*)one, (int)sizeof(one), FLAGS);
    check(
        !RSCache_Dat2ConfigLocLowDetailTable(&loc) && loc.low_detail.count == 0,
        "a record with one table has no low-detail table");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

static void
check_three_tables(void)
{
    struct RSCache_Dat2ConfigLoc loc;
    const struct RSCache_Dat2ConfigLocModelTable* low;

    RSCache_Dat2ConfigLocDecodeInplace(&loc, (char*)k_three_flat, (int)sizeof(k_three_flat), FLAGS);
    low = RSCache_Dat2ConfigLocLowDetailTable(&loc);
    check(loc._consumed == (int)sizeof(k_three_flat), "all three tables are consumed");
    check(loc.models[0][0] == 10, "the first table is still the one drawn");
    check(
        low && low->lengths[0] == 1 && low->models[0][0] == 12,
        "the third replaces the second, as a low-memory client");
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

int
main(void)
{
    check_two_shaped();
    check_three_tables();
    check_flat();
    check_one_table();
    if( g_failures )
    {
        printf("loc-model-tables: FAILURES (%d of %d)\n", g_failures, g_checks);
        return 1;
    }
    printf("loc-model-tables: %d checks passed\n", g_checks);
    return 0;
}
