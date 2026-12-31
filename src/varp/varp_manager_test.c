#include "varp_manager.h"

#include <stdio.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <string.h>

static int g_failures;

#define TEST_ASSERT(cond, msg)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);                        \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define CHANGE_LOG_MAX 64

struct ChangeLog
{
    int ids[CHANGE_LOG_MAX];
    int count;
};

static void
change_log_reset(struct ChangeLog* log)
{
    log->count = 0;
}

static void
on_change(
    void* userdata,
    int varp_id)
{
    struct ChangeLog* log = userdata;
    if( log->count < CHANGE_LOG_MAX )
        log->ids[log->count++] = varp_id;
}

static void
test_init_free(void)
{
    printf("TEST: init/free\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    for( int i = 0; i < VARP_MANAGER_READBIT_MAX; i++ )
        TEST_ASSERT(mgr.readbit[i] == (int)((1u << i) - 1u), "readbit mask");
    TEST_ASSERT(mgr.readbit[31] == 0x7fffffff, "readbit[31] masks 31 bits");

    TEST_ASSERT(mgr.varp_count == 0, "varp_count zero");
    TEST_ASSERT(mgr.varbit_count == 0, "varbit_count zero");
    TEST_ASSERT(mgr.var == NULL && mgr.var_serv == NULL, "arrays null");

    VarPManager_Free(&mgr);
    VarPManager_Free(&mgr); /* second free on emptied mgr is safe */
}

static void
test_set_varp_types_defaults(void)
{
    printf("TEST: set varp types / defaults\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[3] = {
        { .clientcode = 0 },
        { .clientcode = 1 },
        { .clientcode = 3 },
    };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 3), "SetVarpTypes");

    TEST_ASSERT(mgr.varp_count == 3, "varp_count");
    for( int i = 0; i < 3; i++ )
        TEST_ASSERT(VarPManager_GetVarp(&mgr, i) == 0, "default varp zero");

    TEST_ASSERT(VarPManager_GetVarp(&mgr, -1) == 0, "oob negative");
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 99) == 0, "oob high");

    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 0) == 0, "clientcode 0");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 1) == 1, "clientcode 1");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 2) == 3, "clientcode 2");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 99) == 0, "clientcode oob");

    VarPManager_Free(&mgr);
}

static void
test_get_varbit(void)
{
    printf("TEST: set varbit types / get varbit\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType varp_types[1] = { { .clientcode = 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, varp_types, 1), "SetVarpTypes");

    /* bits [0, 3) of basevar 0 */
    struct VarBitType vb = { .basevar = 0, .startbit = 0, .endbit = 3 };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, &vb, 1), "SetVarbitTypes");

    mgr.var[0] = 0x5; /* 0b101 */
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 5, "get varbit 5");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, -1) == 0, "varbit oob neg");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 9) == 0, "varbit oob high");

    VarPManager_Free(&mgr);
}

static void
test_apply_small_large(void)
{
    printf("TEST: apply small/large + callback\n");

    struct VarPManager mgr;
    struct ChangeLog log;
    VarPManager_Init(&mgr);
    change_log_reset(&log);
    VarPManager_SetChangeCallback(&mgr, on_change, &log);

    struct VarPType types[2] = { { 0 }, { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 2), "SetVarpTypes");

    VarPManager_ApplySmall(&mgr, 0, 42);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 0) == 42, "apply small var");
    TEST_ASSERT(mgr.var_serv[0] == 42, "apply small var_serv");
    TEST_ASSERT(log.count == 1 && log.ids[0] == 0, "callback on small");

    change_log_reset(&log);
    VarPManager_ApplySmall(&mgr, 0, 42);
    TEST_ASSERT(log.count == 0, "no callback on same small");

    change_log_reset(&log);
    VarPManager_ApplyLarge(&mgr, 1, 0x12345678);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 1) == 0x12345678, "apply large var");
    TEST_ASSERT(mgr.var_serv[1] == 0x12345678, "apply large var_serv");
    TEST_ASSERT(log.count == 1 && log.ids[0] == 1, "callback on large");

    VarPManager_Free(&mgr);
}

static void
test_optimistic_and_sync(void)
{
    printf("TEST: optimistic + sync\n");

    struct VarPManager mgr;
    struct ChangeLog log;
    VarPManager_Init(&mgr);
    change_log_reset(&log);
    VarPManager_SetChangeCallback(&mgr, on_change, &log);

    struct VarPType types[1] = { { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 1), "SetVarpTypes");

    VarPManager_ApplyLarge(&mgr, 0, 10);
    change_log_reset(&log);

    VarPManager_SetVarpOptimistic(&mgr, 0, 99);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 0) == 99, "optimistic var");
    TEST_ASSERT(mgr.var_serv[0] == 10, "var_serv unchanged");
    TEST_ASSERT(log.count == 1 && log.ids[0] == 0, "optimistic callback");

    change_log_reset(&log);
    VarPManager_ApplySync(&mgr);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 0) == 10, "sync restored");
    TEST_ASSERT(mgr.var_serv[0] == 10, "var_serv still 10");
    TEST_ASSERT(log.count == 1 && log.ids[0] == 0, "sync callback");

    change_log_reset(&log);
    VarPManager_ApplySync(&mgr);
    TEST_ASSERT(log.count == 0, "sync noop no callback");

    VarPManager_Free(&mgr);
}

static void
test_set_varbit_optimistic(void)
{
    printf("TEST: set varbit optimistic\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[1] = { { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 1), "SetVarpTypes");

    /* Two ranges in same basevar: bits [0,3) and [4,6) */
    struct VarBitType vbs[2] = {
        { .basevar = 0, .startbit = 0, .endbit = 3 },
        { .basevar = 0, .startbit = 4, .endbit = 6 },
    };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, vbs, 2), "SetVarbitTypes");

    /* Seed: low=5 (0b101), high=2 (0b10) at bits 4-5 → value = 5 | (2<<4) = 0x25 */
    mgr.var[0] = 0x25;
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 5, "low bits before");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 1) == 2, "high bits before");

    VarPManager_SetVarbitOptimistic(&mgr, 0, 3); /* write 0b011 into low */
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 3, "low bits after");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 1) == 2, "high bits preserved");
    TEST_ASSERT(mgr.var_serv[0] == 0, "var_serv not updated by optimistic");

    VarPManager_Free(&mgr);
}

/* A one-bit varbit at bit 31 (varbit_boardgames_challengeroom, varb78) and a
 * seven-bit one ending there (varb73): the set shifts its mask into the sign
 * bit. Under UBSan (check-ubsan-units) an int shift there aborts. */
static void
test_varbit_at_bit_31(void)
{
    printf("TEST: varbit at bit 31\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[1] = { { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 1), "SetVarpTypes");
    struct VarBitType vbs[2] = {
        { .basevar = 0, .startbit = 31, .endbit = 31 },
        { .basevar = 0, .startbit = 25, .endbit = 31 },
    };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, vbs, 2), "SetVarbitTypes");

    mgr.var[0] = 0x12345;
    VarPManager_SetVarbitOptimistic(&mgr, 0, 1);
    TEST_ASSERT(mgr.var[0] == (int)0x80012345u, "bit 31 set, the rest kept");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 1, "bit 31 reads 1");
    VarPManager_SetVarbitOptimistic(&mgr, 1, 0x55);
    TEST_ASSERT(mgr.var[0] == (int)0xaa012345u, "bits 25..31 hold 0x55");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 1) == 0x55, "bits 25..31 read 0x55");
    VarPManager_SetVarbitOptimistic(&mgr, 0, 0);
    TEST_ASSERT(mgr.var[0] == 0x2a012345, "bit 31 cleared");

    VarPManager_Free(&mgr);
}

static void
test_load_varp_dat(void)
{
    printf("TEST: load varp.dat\n");

    /* g2 count=2
     * entry0: opcode 0 (empty)
     * entry1: opcode 5, g2 clientcode=3, opcode 0
     */
    const uint8_t dat[] = {
        0x00, 0x02,       /* count = 2 */
        0x00,             /* entry 0 terminator */
        0x05, 0x00, 0x03, /* opcode 5, clientcode 3 */
        0x00,             /* entry 1 terminator */
    };

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    TEST_ASSERT(VarPManager_LoadVarpDat(&mgr, dat, sizeof(dat)), "LoadVarpDat");
    TEST_ASSERT(mgr.varp_count == 2, "varp count");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 0) == 0, "entry0 clientcode");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 1) == 3, "entry1 clientcode");
    TEST_ASSERT(
        VarPManager_GetVarp(&mgr, 0) == 0 && VarPManager_GetVarp(&mgr, 1) == 0, "defaults zero");

    VarPManager_Free(&mgr);
}

static void
test_load_varbit_dat(void)
{
    printf("TEST: load varbit.dat\n");

    /* Need a varp first to seed values */
    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[1] = { { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 1), "SetVarpTypes");

    /* g2 count=1
     * opcode 1: basevar=0, startbit=1, endbit=4, opcode 0
     */
    const uint8_t dat[] = {
        0x00, 0x01,       /* count = 1 */
        0x01, 0x00, 0x00, /* opcode 1, basevar 0 */
        0x01, 0x04,       /* startbit 1, endbit 4 */
        0x00,             /* terminator */
    };

    TEST_ASSERT(VarPManager_LoadVarbitDat(&mgr, dat, sizeof(dat)), "LoadVarbitDat");
    TEST_ASSERT(mgr.varbit_count == 1, "varbit count");
    TEST_ASSERT(mgr.varbit_types[0].basevar == 0, "basevar");
    TEST_ASSERT(mgr.varbit_types[0].startbit == 1, "startbit");
    TEST_ASSERT(mgr.varbit_types[0].endbit == 4, "endbit");

    /*
     * `endbit` is inclusive, so this varbit is bits 1..4 — four bits wide.
     *
     * The value matters. This used to read `var[0] = 0x0E` (0b01110) and expect 7,
     * which passes whether the width is taken as 3 bits or 4 because bit 4 is zero
     * either way — so it could not tell the two apart, and the off-by-one it was
     * meant to catch went unnoticed. 0x1E (0b11110) sets bit 4, so the two
     * readings now disagree: 4 bits gives 15, 3 bits gives 7.
     */
    mgr.var[0] = 0x1E;
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 15, "four-bit varbit reads all four bits");

    mgr.var[0] = 0x0E;
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 7, "and the high bit clear reads 7");

    /* A write must come back as the same value, or reader and writer disagree. */
    VarPManager_SetVarbitOptimistic(&mgr, 0, 11);
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 11, "set then get round-trips");

    VarPManager_Free(&mgr);
}

/*
 * A single-bit varbit: startbit == endbit. The commonest shape in a real cache —
 * varbits 0..4 of the rev-230 cache are five consecutive one-bit flags in varp 318 —
 * and the case a width of `endbit - startbit` rejects outright, masking to zero and
 * reading 0 for every possible varp value.
 */
static void
test_single_bit_varbit(void)
{
    printf("TEST: single-bit varbit\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType varps[1] = { { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, varps, 1), "SetVarpTypes");

    /* Three flags packed into bits 0, 1 and 2 of varp 0. */
    struct VarBitType bits[3] = {
        { .basevar = 0, .startbit = 0, .endbit = 0 },
        { .basevar = 0, .startbit = 1, .endbit = 1 },
        { .basevar = 0, .startbit = 2, .endbit = 2 },
    };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, bits, 3), "SetVarbitTypes");

    mgr.var[0] = 0b101;
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 1, "bit 0 set");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 1) == 0, "bit 1 clear");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 2) == 1, "bit 2 set");

    /* Writing one flag must not disturb its neighbours. */
    VarPManager_SetVarbitOptimistic(&mgr, 1, 1);
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 1, "bit 0 untouched");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 1) == 1, "bit 1 now set");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 2) == 1, "bit 2 untouched");

    VarPManager_SetVarbitOptimistic(&mgr, 2, 0);
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 2) == 0, "bit 2 cleared");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 1, "bit 0 still set");

    VarPManager_Free(&mgr);
}

static void
test_resolve_transform(void)
{
    printf("TEST: resolve transform\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[2] = { { 0 }, { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 2), "SetVarpTypes");

    struct VarBitType vb = { .basevar = 0, .startbit = 0, .endbit = 4 };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, &vb, 1), "SetVarbitTypes");

    /* transforms: [100, 200, 300] — last is fallback */
    const int transforms[] = { 100, 200, 300 };

    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, NULL, 0, -1, -1) == -1, "empty transforms");

    /* Prefer varbit: index 1 → 200 */
    mgr.var[0] = 1;
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, transforms, 3, 0, 1) == 200, "prefer varbit");

    /* Varbit disabled (-1), use varp id 1 with value 0 → 100 */
    mgr.var[1] = 0;
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, transforms, 3, -1, 1) == 100, "varp fallback");

    /* Index past transform_count-1 → last entry */
    mgr.var[0] = 99;
    TEST_ASSERT(
        VarPManager_ResolveTransform(&mgr, transforms, 3, 0, -1) == 300, "oob index uses last");

    /* -1 is a positional hide entry, not a request for the fallback. */
    const int with_hide[] = { -1, 200, 300 };
    mgr.var[0] = 0;
    TEST_ASSERT(
        VarPManager_ResolveTransform(&mgr, with_hide, 3, 0, -1) == -1, "hide entry stays hidden");

    VarPManager_Free(&mgr);
}

/*
 * The map editor's var preview (workbench 6.6): a shell keyed on a
 * previewed var resolves with the stated value, the player's values stay as
 * they are, and the change callback hears the base varp so the client's
 * placed locs re-resolve.
 */
static int g_preview_announced[8];
static int g_preview_announced_count;

static void
preview_change(void* userdata, int varp_id)
{
    (void)userdata;
    if( g_preview_announced_count < 8 )
        g_preview_announced[g_preview_announced_count++] = varp_id;
}

static void
test_resolve_preview(void)
{
    printf("TEST: resolve with the editor's var preview\n");

    struct VarPManager mgr;
    VarPManager_Init(&mgr);

    struct VarPType types[3] = { { 0 }, { 0 }, { 0 } };
    TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 3), "SetVarpTypes");
    /* varbit 0 lives in varp 2, bits 0..3. */
    struct VarBitType vb = { .basevar = 2, .startbit = 0, .endbit = 3 };
    TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, &vb, 1), "SetVarbitTypes");
    VarPManager_SetChangeCallback(&mgr, preview_change, NULL);

    const int shell[] = { 100, -1, 300, 400 };
    mgr.var[2] = 0;
    mgr.var[1] = 0;
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 0, -1) == 100, "no preview: the player's value");

    struct VarPManagerPreview preview = { .is_varbit = 1, .id = 0, .value = 2 };
    g_preview_announced_count = 0;
    TEST_ASSERT(VarPManager_SetPreview(&mgr, &preview, 1) == 1, "one base varp announced");
    TEST_ASSERT(g_preview_announced_count == 1 && g_preview_announced[0] == 2,
        "the change callback hears the varbit's base varp (2)");
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 0, -1) == 300, "the preview value picks slot 2");
    TEST_ASSERT(VarPManager_GetVarbit(&mgr, 0) == 0 && mgr.var[2] == 0, "the player's own value is untouched");
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, -1, 2) == 100,
        "a shell keyed on the base varp itself is not previewed");

    preview.value = 1;
    VarPManager_SetPreview(&mgr, &preview, 1);
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 0, -1) == -1, "a hidden slot hides under the preview");
    preview.value = 9;
    VarPManager_SetPreview(&mgr, &preview, 1);
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 0, -1) == 400, "past the list: the last slot");

    struct VarPManagerPreview varp = { .is_varbit = 0, .id = 1, .value = 3 };
    VarPManager_SetPreview(&mgr, &varp, 1);
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, -1, 1) == 400, "a varp preview picks slot 3");
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 0, -1) == 100, "...and the varbit's preview is gone");

    g_preview_announced_count = 0;
    VarPManager_SetPreview(&mgr, NULL, 0);
    TEST_ASSERT(g_preview_announced_count == 1 && g_preview_announced[0] == 1,
        "clearing announces the var that left the preview");
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, -1, 1) == 100, "cleared: the player's value again");

    /* A varbit whose type is not loaded: it resolves, nothing to announce. */
    struct VarPManagerPreview unknown = { .is_varbit = 1, .id = 77, .value = 2 };
    g_preview_announced_count = 0;
    TEST_ASSERT(VarPManager_SetPreview(&mgr, &unknown, 1) == 0 && g_preview_announced_count == 0,
        "an unloaded varbit announces no base varp");
    TEST_ASSERT(VarPManager_ResolveTransform(&mgr, shell, 4, 77, -1) == 300, "...and still resolves previewed");

    VarPManager_Free(&mgr);
}

/*
 * The declared set (docs/PACK_REVCONFIG.md, "Wide ids on the client"): the
 * values are indexed by slot, direct below 65,536 with a bit per declared id,
 * and the wide ids past it found by search. An undeclared id has no slot.
 */
static void
test_declared_set(void)
{
    printf("TEST: the declared set, direct and wide\n");

    struct VarPManager mgr;
    const int32_t ids[5] = { 1, 2, 900, 70000, 0x00FFFFFE };
    struct VarPType types[5] = {
        { .clientcode = 18 }, { .clientcode = 22 }, { .clientcode = 0 }, { .clientcode = 4 },
        { .clientcode = 0 }
    };

    VarPManager_Init(&mgr);
    TEST_ASSERT(VarPManager_SetVarpTypesDeclared(&mgr, ids, types, 5), "SetVarpTypesDeclared");
    TEST_ASSERT(mgr.varp_direct_count == 901, "direct up to the highest id below 65,536");
    TEST_ASSERT(mgr.varp_high_count == 2, "two wide ids");
    TEST_ASSERT(mgr.varp_count == 903, "slots: direct then wide");
    TEST_ASSERT(VarPManager_Slot(&mgr, 900) == 900, "a direct id is its own slot");
    TEST_ASSERT(VarPManager_Slot(&mgr, 3) == -1, "an undeclared direct id has none");
    TEST_ASSERT(VarPManager_Slot(&mgr, 70000) == 901, "a wide id follows the direct range");
    TEST_ASSERT(VarPManager_Slot(&mgr, 0x00FFFFFE) == 902, "and the next");
    TEST_ASSERT(VarPManager_Slot(&mgr, 70001) == -1, "an undeclared wide id has none");
    TEST_ASSERT(VarPManager_IdAtSlot(&mgr, 902) == 0x00FFFFFE, "a slot walk names the id");
    TEST_ASSERT(VarPManager_IdAtSlot(&mgr, 3) == -1, "and skips an undeclared slot");

    TEST_ASSERT(VarPManager_ApplyLarge(&mgr, 70000, 1234), "a wide id applies");
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 70000) == 1234, "and reads back");
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 900) == 0, "beside a direct id");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 70000) == 4, "a wide id's clientcode");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 1) == 18, "a direct id's clientcode");
    TEST_ASSERT(VarPManager_GetClientcode(&mgr, 3) == 0, "an undeclared id drives nothing");
    TEST_ASSERT(VarPManager_ApplyLong(&mgr, 0x00FFFFFE, 5000000000LL), "a wide long applies");
    TEST_ASSERT(VarPManager_GetVarpLong(&mgr, 0x00FFFFFE) == 5000000000LL, "and reads back");

    VarPManager_SetVarpOptimistic(&mgr, 70000, 9);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 70000) == 9, "an optimistic wide write");
    VarPManager_ApplySync(&mgr);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 70000) == 1234, "sync restores the server's value");
    VarPManager_ResetAll(&mgr);
    TEST_ASSERT(VarPManager_GetVarp(&mgr, 70000) == 0, "reset clears a wide id");
    VarPManager_Free(&mgr);
}

/* A VARP naming a varp the cache does not declare is a fault: it asserts in a
 * debug build (this test's), and is never a silent grow. In a child, so the
 * test goes on. */
static int
apply_undeclared_aborts(int id)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    pid = fork();
    if( pid == 0 )
    {
        struct VarPManager mgr;
        struct VarPType types[3] = { { 0 }, { 0 }, { 0 } };

        if( !freopen("/dev/null", "w", stderr) )
            _exit(3);
        VarPManager_Init(&mgr);
        VarPManager_SetVarpTypes(&mgr, types, 3);
        VarPManager_ApplySmall(&mgr, id, 5);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static void
test_undeclared_is_a_fault(void)
{
    printf("TEST: an undeclared varp is a fault\n");
#ifdef NDEBUG
    /* A release build: the fault is logged and the write dropped. */
    {
        struct VarPManager mgr;
        struct VarPType types[3] = { { 0 }, { 0 }, { 0 } };

        VarPManager_Init(&mgr);
        VarPManager_SetVarpTypes(&mgr, types, 3);
        TEST_ASSERT(!VarPManager_ApplySmall(&mgr, 900, 5), "a varp past the table is refused");
        TEST_ASSERT(mgr.varp_count == 3, "and nothing grew");
        TEST_ASSERT(!VarPManager_ApplyLarge(&mgr, -1, 5), "a negative varp is refused");
        TEST_ASSERT(VarPManager_ApplySmall(&mgr, 2, 5), "a declared varp applies");
        VarPManager_Free(&mgr);
    }
    (void)apply_undeclared_aborts;
#else
    TEST_ASSERT(apply_undeclared_aborts(900), "a varp past the table aborts (debug)");
    TEST_ASSERT(apply_undeclared_aborts(-1), "a negative varp aborts");
    TEST_ASSERT(!apply_undeclared_aborts(2), "a declared varp applies");
#endif
}

/*
 * Which varp a transform table is listening to.
 *
 * A multiloc or multinpc picks its child from one of two keys, and only one of
 * them is a varp id the record names. The other is a VARBIT, which is a field
 * packed inside some varp -- and it is that base varp the wire carries. So a
 * table keyed on a varbit depends on a varp it mentions nowhere, and a reader
 * that only compares `transform_varp` concludes there is no dependency at all.
 *
 * That failure has a shape worth naming, because it does not look like a bug
 * in this code: every packet arrives, the varp lands, nothing thinks it is
 * interested, and the door never opens. The placement keeps whatever child it
 * resolved at scene build, for the whole session.
 */
static void
test_transform_depends_on_varp(void)
{
    struct VarPManager mgr;
    const int transforms[] = { 100, 200, 300 };

    printf("TEST: transform dependency on a varp\n");

    VarPManager_Init(&mgr);
    {
        struct VarPType types[4] = { { 0 }, { 0 }, { 0 }, { 0 } };
        TEST_ASSERT(VarPManager_SetVarpTypes(&mgr, types, 4), "SetVarpTypes");
    }
    {
        /* Varbit 0 lives in varp 2; varbit 1 lives in varp 3. Two of them, in
         * different varps, because one would let a stuck index pass. */
        struct VarBitType varbits[2] = {
            { .basevar = 2, .startbit = 0, .endbit = 4 },
            { .basevar = 3, .startbit = 0, .endbit = 4 },
        };
        TEST_ASSERT(VarPManager_SetVarbitTypes(&mgr, varbits, 2), "SetVarbitTypes");
    }

    /* The direct key: the table names the varp itself. */
    TEST_ASSERT(
        VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, -1, 1, 1),
        "a table keyed on varp 1 does not depend on varp 1");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, -1, 1, 0),
        "a table keyed on varp 1 depends on varp 0");

    /*
     * The indirect key, which is the whole point. The table names varbit 0 and
     * nothing else; varbit 0 lives in varp 2; so a change to varp 2 changes
     * what this table resolves to, and a change to the varbit's own INDEX (0)
     * does not, because that is not a varp id.
     */
    TEST_ASSERT(
        VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, -1, 2),
        "a table keyed on a varbit does not follow the varbit's base varp");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, -1, 0),
        "the varbit's own index was matched against a varp id");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, -1, 3),
        "varbit 0 was read as varbit 1");
    TEST_ASSERT(
        VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 1, -1, 3),
        "varbit 1 does not follow its own base varp");

    /* Both keys present: the varbit is the one the resolve prefers, but the
     * dependency is on EITHER, because either changing re-resolves the table. */
    TEST_ASSERT(
        VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, 1, 1),
        "a table with both keys stopped following its varp");
    TEST_ASSERT(
        VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, 1, 2),
        "a table with both keys stopped following its varbit's base");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 0, 1, 3),
        "a table with both keys followed an unrelated varp");

    /* A varbit index past the end of the loaded table is not a dependency and
     * is not a read either: a cache whose varbit archive is short of what a
     * loc record names must not walk off the array. */
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 2, -1, 2),
        "a varbit index past the table was resolved anyway");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, 99999, -1, 2),
        "a wildly out-of-range varbit index was resolved");

    /*
     * No table is no dependency. This is a record with no transform at all --
     * an ordinary loc or npc -- and every one of them is asked this question
     * on every varp change, so the answer has to be cheap and it has to be no.
     * `-1` for both keys is what an ordinary record carries, and it must not
     * match a caller asking about varp -1.
     */
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 3, -1, -1, 1),
        "an unkeyed table claimed a dependency");

    /*
     * And each of those three ways of having no table is checked with a key
     * that WOULD match, which is the only way to see the guard at all: with
     * both keys at -1 the arms below decline anyway, and an "empty table
     * depends on everything" bug reads as correct.
     */
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, NULL, 0, -1, 1, 1),
        "an empty table claimed a dependency on the varp it names");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, transforms, 0, -1, 1, 1),
        "a zero-length table claimed a dependency on the varp it names");
    TEST_ASSERT(
        !VarPManager_TransformDependsOnVarp(&mgr, NULL, 0, 0, -1, 2),
        "an empty table claimed a dependency through its varbit");

    VarPManager_Free(&mgr);
}

int
main(void)
{
    test_init_free();
    test_set_varp_types_defaults();
    test_get_varbit();
    test_apply_small_large();
    test_optimistic_and_sync();
    test_set_varbit_optimistic();
    test_varbit_at_bit_31();
    test_load_varp_dat();
    test_load_varbit_dat();
    test_single_bit_varbit();
    test_resolve_transform();
    test_resolve_preview();
    test_transform_depends_on_varp();
    test_declared_set();
    test_undeclared_is_a_fault();

    if( g_failures )
    {
        fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }

    printf("All tests passed.\n");
    return 0;
}
