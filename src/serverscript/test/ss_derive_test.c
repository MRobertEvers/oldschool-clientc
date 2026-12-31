/*
 * SSVM_ProviderDerive (ssvm_provider.h): a table that is another one except at
 * the ids a reload's delta lists. Checked against a table loaded from nothing
 * out of the same bodies -- every id present or absent alike, the same name,
 * the same opcodes and operands, found by name and by trigger -- with the
 * unchanged bodies SHARED (the same memory, not a copy), and every body freed
 * exactly once whichever of the two tables is dropped first (built with the
 * address sanitizer where the platform has one: a double free or a read of a
 * freed body fails the run).
 *
 *   make -C src test-ss-derive
 */

#include "ss_opcode.h"
#include "ssvm_provider.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                                              \
    do                                                                                                               \
    {                                                                                                                \
        g_checks++;                                                                                                  \
        if( !(cond) )                                                                                                \
        {                                                                                                            \
            g_failed++;                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
        else                                                                                                         \
        {                                                                                                            \
            printf("ok   ");                                                                                         \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
    } while( 0 )

/* One version of a table: per id, a name (NULL: no script) and the value its
 * one PUSH_CONSTANT_INT pushes (what tells two bodies apart). */
struct Version
{
    int count;
    const char* names[8];
    int32_t values[8];
};

struct Blobs
{
    uint8_t bodies[8][256];
    size_t sizes[8];
    const struct Version* version;
};

static void
encode(
    struct Blobs* blobs,
    const struct Version* version)
{
    memset(blobs, 0, sizeof(*blobs));
    blobs->version = version;
    for( int i = 0; i < version->count; i++ )
    {
        struct SSVM_Script script;
        struct SSVM_Error err;
        uint16_t opcodes[2] = { SS_OP_PUSH_CONSTANT_INT, SS_OP_RETURN };
        int32_t ints[2] = { version->values[i], 0 };
        char* strings[2] = { NULL, NULL };

        if( !version->names[i] )
            continue;
        memset(&script, 0, sizeof(script));
        SSVM_ErrorClear(&err);
        script.name = (char*)version->names[i];
        script.source_path = (char*)"fixture.rs2";
        script.lookup_key = -1;
        script.op_count = 2;
        script.opcodes = opcodes;
        script.int_operands = ints;
        script.string_operands = strings;
        if( !SSVM_ScriptEncode(&script, blobs->bodies[i], sizeof(blobs->bodies[i]), &blobs->sizes[i], &err) )
        {
            printf("FAIL encode %d: %s\n", i, err.message);
            exit(1);
        }
    }
}

static int
blob(
    void* context,
    int32_t id,
    const uint8_t** out_body,
    size_t* out_size)
{
    struct Blobs* blobs = context;
    if( id >= blobs->version->count || !blobs->version->names[id] )
        return 0;
    *out_body = blobs->bodies[id];
    *out_size = blobs->sizes[id];
    return 1;
}

static void
load(
    struct SSVM_Provider* out,
    struct Blobs* blobs)
{
    struct SSVM_Error err;
    SSVM_ErrorClear(&err);
    if( !SSVM_ProviderLoadBlobs(out, blobs->version->count, SSVM_COMPILER_VERSION, blob, blobs, &err) )
    {
        printf("FAIL load: %s\n", err.message);
        exit(1);
    }
}

/* Every id of `a` and `b` alike: present, name, body. */
static int
same_tables(
    const struct SSVM_Provider* a,
    const struct SSVM_Provider* b)
{
    if( a->count != b->count || a->loaded != b->loaded )
        return 0;
    for( int i = 0; i < a->count; i++ )
    {
        const struct SSVM_Script* x = SSVM_ProviderGet(a, i);
        const struct SSVM_Script* y = SSVM_ProviderGet(b, i);
        if( !x != !y )
            return 0;
        if( !x )
            continue;
        if( strcmp(x->name, y->name) != 0 || x->op_count != y->op_count )
            return 0;
        for( int op = 0; op < x->op_count; op++ )
            if( x->opcodes[op] != y->opcodes[op] || x->int_operands[op] != y->int_operands[op] )
                return 0;
        if( SSVM_ProviderGetByName(a, x->name) != x || SSVM_ProviderGetByName(b, y->name) != y )
            return 0;
    }
    return 1;
}

int
main(void)
{
    /* Generation 1, then generation 2: [proc,b] edited, [proc,c] deleted,
     * [proc,e] new at an id past the old table's end. */
    static const struct Version k_v1 = { 4, { "[proc,a]", "[proc,b]", "[proc,c]", "[proc,d]" }, { 1, 2, 3, 4 } };
    static const struct Version k_v2 = { 5, { "[proc,a]", "[proc,b]", NULL, "[proc,d]", "[proc,e]" },
        { 1, 22, 0, 4, 5 } };
    static const int32_t k_ids[] = { 1, 2, 4 };
    static const char k_removed[] = { 0, 1, 0 };
    struct Blobs b1;
    struct Blobs b2;
    struct SSVM_Provider v1;
    struct SSVM_Provider fresh;
    struct SSVM_Provider derived;
    struct SSVM_Error err;

    encode(&b1, &k_v1);
    encode(&b2, &k_v2);
    load(&v1, &b1);
    load(&fresh, &b2);

    SSVM_ErrorClear(&err);
    CHECK(SSVM_ProviderDerive(&derived, &v1, k_v2.count, SSVM_COMPILER_VERSION, k_ids, k_removed, 3, blob, &b2, &err),
        "derived generation 2 from generation 1 (%s)", err.message);
    CHECK(same_tables(&derived, &fresh), "the derived table equals one loaded from nothing: ids, names, bodies, lookups");
    CHECK(derived.scripts[0].opcodes == v1.scripts[0].opcodes, "an unchanged script's body is shared, not copied");
    CHECK(derived.scripts[1].opcodes != v1.scripts[1].opcodes && derived.scripts[1].int_operands[0] == 22,
        "the edited script has its new body");
    CHECK(!SSVM_ProviderGet(&derived, 2), "the deleted script is gone from the derived table");
    CHECK(SSVM_ProviderGet(&v1, 2) && v1.scripts[1].int_operands[0] == 2,
        "and the old table still runs its old bodies (a held thread keeps its table)");
    CHECK(SSVM_ProviderGet(&derived, 4) && derived.scripts[4].int_operands[0] == 5, "the new script is there");

    /* The old table first, then the derived one: a shared body outlives the
     * first and is freed by the second. */
    SSVM_ProviderFree(&v1);
    CHECK(derived.scripts[0].op_count == 2 && derived.scripts[0].int_operands[0] == 1,
        "after the old table is freed the derived one still reads the shared body");
    {
        /* A third generation from the second (a chain of reloads). */
        static const int32_t ids3[] = { 3 };
        static const char removed3[] = { 0 };
        struct SSVM_Provider third;
        CHECK(SSVM_ProviderDerive(&third, &derived, k_v2.count, SSVM_COMPILER_VERSION, ids3, removed3, 1, blob, &b2,
                  &err),
            "a third table derives from the second");
        CHECK(third.scripts[0].opcodes == derived.scripts[0].opcodes, "and shares what the second shared");
        SSVM_ProviderFree(&derived);
        CHECK(third.scripts[0].int_operands[0] == 1 && third.scripts[1].int_operands[0] == 22,
            "the newest table reads its bodies after both older ones are freed");
        SSVM_ProviderFree(&third);
    }

    /* The derived table first this time. */
    load(&v1, &b1);
    CHECK(SSVM_ProviderDerive(&derived, &v1, k_v2.count, SSVM_COMPILER_VERSION, k_ids, k_removed, 3, blob, &b2, &err),
        "derived again");
    SSVM_ProviderFree(&derived);
    CHECK(v1.scripts[0].int_operands[0] == 1 && v1.scripts[3].int_operands[0] == 4,
        "after the derived table is freed the old one still reads its bodies");
    SSVM_ProviderFree(&v1);

    /* Another compiler's container is not derived. */
    load(&v1, &b1);
    CHECK(!SSVM_ProviderDerive(&derived, &v1, k_v2.count, SSVM_COMPILER_VERSION_LOSTCITY, k_ids, k_removed, 3, blob, &b2,
              &err),
        "another compiler version is refused: %s", err.message);
    SSVM_ProviderFree(&v1);
    SSVM_ProviderFree(&fresh);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
