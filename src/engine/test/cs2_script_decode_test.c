/*
 * The one-step client script decoder (engine/cs2_script_decode.h) against the
 * cache library's decoder plus CS2VM2_ScriptCopyFromRSCache, which is the
 * reference: every script of every cache named below must come out the same in
 * every field the VM, the jit and a debug print read, and bytes that are cut
 * short or changed must be refused by both or read alike by both.
 *
 * Links the decoder, the VM's script half and the cache library, nothing of the
 * engine: what the decoder may depend on.
 *
 *   cs2_script_decode_test [cache-root]     default: ..
 *
 * A cache that is not on this machine is skipped by name.
 */
#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2_jit.h"
#include "cs2vm2/cs2vm2_str.h"
#include "engine/cs2_script_decode.h"
#include "engine/cs2vm2_script_from_rscache.h"
#include "mem/torirs_mem.h"
#include <sys/stat.h>

#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#undef NDEBUG
#include <assert.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        int const ok_ = (cond) != 0;                                                               \
        printf("  %s ", ok_ ? "ok  " : "FAIL");                                                    \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
        g_failures += !ok_;                                                                        \
    } while( 0 )

static double
now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static void
script_delete(struct CS2VM2_Script* script)
{
    if( !script )
        return;
    CS2VM2_ScriptFree(script);
    ToriMem_Free(ToriMem_Script(), script);
}

/* The path the decoder replaces. */
static struct CS2VM2_Script*
reference_decode(
    struct CS2VM2_Dialect const* dialect,
    int id,
    uint8_t const* data,
    int size)
{
    struct RSCache_ClientScript* wire =
        RSCache_ClientScriptNewFromDecodeForm(id, data, size, &clientscript_v1, true);
    if( !wire )
        wire = RSCache_ClientScriptNewFromDecodeForm(id, data, size, &clientscript_v2, true);
    if( !wire )
        return NULL;
    struct CS2VM2_Script* script = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*script));
    assert(script);
    bool const copied = CS2VM2_ScriptCopyFromRSCache(&wire->script, script, dialect);
    assert(copied);
    RSCache_ClientScriptFree(wire);
    return script;
}

static bool
same_text(
    char const* a,
    char const* b)
{
    return a && b ? strcmp(a, b) == 0 : a == b;
}

static bool
same_constant(
    struct CS2VM2_Str const* a,
    struct CS2VM2_Str const* b)
{
    if( !a || !b )
        return a == b;
    return a->len == b->len && a->cap == b->cap && memcmp(a->text, b->text, a->len + 1u) == 0;
}

/* The first field that differs, or NULL. */
static char const*
difference(
    struct CS2VM2_Script const* a,
    struct CS2VM2_Script const* b)
{
    if( a->script_id != b->script_id || a->dialect != b->dialect )
        return "identity";
    if( a->local_int_count != b->local_int_count ||
        a->local_string_count != b->local_string_count ||
        a->local_long_count != b->local_long_count )
        return "locals";
    if( a->int_argument_count != b->int_argument_count ||
        a->string_argument_count != b->string_argument_count ||
        a->long_argument_count != b->long_argument_count )
        return "arguments";
    if( a->op_count != b->op_count || a->switch_table_count != b->switch_table_count ||
        a->undefined_wire_count != b->undefined_wire_count )
        return "counts";
    if( !same_text(a->signature, b->signature) )
        return "signature";
    if( !a->long_operands != !b->long_operands || !a->callees != !b->callees )
        return "which rows exist";
    if( a->run_ops != a->prepared_ops || b->run_ops != b->prepared_ops )
        return "run_ops before a jit";
    for( int pc = 0; pc < a->op_count; pc++ )
    {
        if( a->opcodes[pc] != b->opcodes[pc] )
            return "an opcode";
        if( a->int_operands[pc] != b->int_operands[pc] )
            return "an int operand";
        if( a->long_operands && a->long_operands[pc] != b->long_operands[pc] )
            return "a long operand";
        if( !same_text(a->string_operands[pc], b->string_operands[pc]) )
            return "a string operand";
        if( !same_constant(a->string_constants[pc], b->string_constants[pc]) )
            return "a string constant";
    }
    for( int pc = 0; pc <= a->op_count; pc++ )
        if( a->run_ops[pc] != b->run_ops[pc] )
            return "a run op";
    for( int i = 0; i < a->undefined_wire_count; i++ )
        if( a->undefined_wires[i].pc != b->undefined_wires[i].pc ||
            a->undefined_wires[i].wire != b->undefined_wires[i].wire )
            return "an undefined wire id";
    for( int t = 0; t < a->switch_table_count; t++ )
    {
        if( a->switch_tables[t].case_count != b->switch_tables[t].case_count )
            return "a switch's size";
        for( int i = 0; i < a->switch_tables[t].case_count; i++ )
            if( a->switch_tables[t].cases[i].key != b->switch_tables[t].cases[i].key ||
                a->switch_tables[t].cases[i].target_pc != b->switch_tables[t].cases[i].target_pc )
                return "a switch case";
    }
    return NULL;
}

/* The jit sees the same script: same fingerprint (what the persisted pack is
 * keyed by) and same overlay. */
static bool
same_jit(
    struct CS2VM2_Script* a,
    struct CS2VM2_Script* b)
{
    if( CS2VM2_JitFingerprint(a) != CS2VM2_JitFingerprint(b) ||
        CS2VM2_JitBuild(a) != CS2VM2_JitBuild(b) )
        return false;
    for( int pc = 0; a->jit && pc <= a->op_count; pc++ )
        if( a->run_ops[pc] != b->run_ops[pc] )
            return false;
    return !a->jit == !b->jit;
}

/* `size` bytes at the end of an allocation, so that a read past them is one a
 * sanitizer sees. */
static bool
agree(
    struct CS2ScriptDecoder const* decoder,
    struct CS2VM2_Dialect const* dialect,
    int id,
    uint8_t const* bytes,
    int size)
{
    uint8_t* exact = malloc((size_t)size);
    assert(exact);
    memcpy(exact, bytes, (size_t)size);
    struct CS2VM2_Script* const a = CS2ScriptDecoder_Decode(decoder, id, exact, size);
    struct CS2VM2_Script* const b = reference_decode(dialect, id, exact, size);
    free(exact);
    bool const same = a && b ? difference(a, b) == NULL : !a == !b;
    script_delete(a);
    script_delete(b);
    return same;
}

static uint32_t
next_random(uint32_t* state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

struct CacheTotals
{
    int scripts, refused, undefined, longs, v2_only;
    int differ, jit_differ, corrupt, corrupt_differ;
    double decode_us, reference_us;
};

static void
check_script(
    struct CS2ScriptDecoder const* decoder,
    struct CS2VM2_Dialect const* dialect,
    int id,
    uint8_t const* data,
    int size,
    struct CacheTotals* t)
{
    double const t0 = now_us();
    struct CS2VM2_Script* a = CS2ScriptDecoder_Decode(decoder, id, data, size);
    double const t1 = now_us();
    struct CS2VM2_Script* b = reference_decode(dialect, id, data, size);
    double const t2 = now_us();

    t->decode_us += t1 - t0;
    t->reference_us += t2 - t1;
    t->scripts++;
    if( !a || !b )
    {
        t->refused += !a && !b;
        t->differ += !a != !b;
    }
    else
    {
        char const* const field = difference(a, b);
        if( field )
        {
            printf("       script %d: %s differs\n", id, field);
            t->differ++;
        }
        t->jit_differ += !same_jit(a, b);
        t->undefined += a->undefined_wire_count;
        t->longs += a->long_operands != NULL;
    }
    script_delete(a);
    script_delete(b);
}

static void
check_corrupt(
    struct CS2ScriptDecoder const* decoder,
    struct CS2VM2_Dialect const* dialect,
    int id,
    uint8_t const* data,
    int size,
    struct CacheTotals* t)
{
    uint32_t random = (uint32_t)id * 2654435761u + 1u;
    uint8_t* copy = malloc((size_t)size);
    assert(copy);

    for( int i = 0; i < 24; i++ )
    {
        int length = size;
        memcpy(copy, data, (size_t)size);
        if( i < 8 )
            length = 1 + (int)(next_random(&random) % (uint32_t)size);
        else if( i < 16 )
            copy[next_random(&random) % (uint32_t)size] = (uint8_t)next_random(&random);
        else
        {
            /* The trailer, where a wrong byte moves everything. */
            int const back = 1 + (int)(next_random(&random) % 24u);
            if( back <= size )
                copy[size - back] = (uint8_t)next_random(&random);
        }
        t->corrupt++;
        if( !agree(decoder, dialect, id, copy, length) )
        {
            if( t->corrupt_differ++ < 5 )
                printf("       script %d, corruption %d: the two disagree\n", id, i);
        }
    }
    free(copy);
}

static void
check_cache(
    char const* root,
    char const* name,
    struct CS2VM2_Dialect const* dialect)
{
    struct CacheTotals t = { 0 };
    struct stat sb;
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s/main_file_cache.dat2", root, name);
    if( stat(path, &sb) != 0 )
    {
        printf("%s: SKIP, not on this machine\n", name);
        return;
    }
    snprintf(path, sizeof(path), "%s/%s", root, name);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(path);
    assert(disk);
    struct RSCache_ReferenceTable* table =
        RSCache_Dat2DiskReferenceTable(disk, RSCACHE_DAT2_TABLE_CLIENTSCRIPT);
    assert(table);
    struct CS2ScriptDecoder* decoder = CS2ScriptDecoder_New(dialect);

    for( int i = 0; i < table->id_count; i++ )
    {
        int const id = table->ids[i];
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(disk, RSCACHE_DAT2_TABLE_CLIENTSCRIPT, id);
        if( !archive )
            continue;
        if( archive->data_size > 0 )
        {
            uint8_t const* const data = (uint8_t const*)archive->data;
            check_script(decoder, dialect, id, data, archive->data_size, &t);
            if( i % 16 == 0 )
                check_corrupt(decoder, dialect, id, data, archive->data_size, &t);
        }
        RSCache_Dat2DiskArchiveFree(archive);
    }
    printf(
        "%s (%s): %d scripts, %d with long constants, %d undefined wire ids, %d in neither "
        "layout\n",
        name,
        dialect->name,
        t.scripts,
        t.longs,
        t.undefined,
        t.refused);
    CHECK(t.scripts > 0 && t.differ == 0, "every script decodes the same: %d differ", t.differ);
    CHECK(t.jit_differ == 0, "and the jit sees the same script: %d differ", t.jit_differ);
    CHECK(
        t.corrupt_differ == 0,
        "%d corrupted scripts are refused or read alike: %d differ",
        t.corrupt,
        t.corrupt_differ);
    printf(
        "       %.2f us a script, the reference %.2f us\n",
        t.decode_us / t.scripts,
        t.reference_us / t.scripts);
    CS2ScriptDecoder_Free(decoder);
    RSCache_Dat2DiskFree(disk);
}

int
main(
    int argc,
    char** argv)
{
    char const* const root = argc > 1 ? argv[1] : "..";

    check_cache(root, "cache.osrs243", &CS2VM2_DIALECT_OSRS_243);
    check_cache(root, "cache.osrs239", &CS2VM2_DIALECT_OSRS);
    check_cache(root, "cache.osrs230", &CS2VM2_DIALECT_OSRS_230);
    check_cache(root, "cache.osrs222", &CS2VM2_DIALECT_OSRS_229);
    check_cache(root, "cache.osrs184", &CS2VM2_DIALECT_OSRS_229);
    check_cache(root, "cache.void634", &CS2VM2_DIALECT_RS2_634);
    check_cache(root, "cache.rs643", &CS2VM2_DIALECT_RS2_634);

    CHECK(
        ToriMem_LiveTotal() == 0,
        "nothing is left allocated: %lld bytes",
        (long long)ToriMem_LiveTotal());
    printf("%s\n", g_failures ? "FAILED" : "cs2_script_decode_test: all checks pass");
    return g_failures != 0;
}
