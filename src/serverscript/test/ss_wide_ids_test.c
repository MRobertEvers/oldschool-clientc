/*
 * 32-bit ids in the script VM and compiler (docs/PACK_REVCONFIG.md, "32-bit
 * ids on the server"):
 *
 *   - a variable operand's secondary-player flag at bit 30 in a pack from this
 *     compiler, and at bit 16 in one from compiler version 27 (LostCity's, and
 *     every pack built before this change), decoded by the pack's version;
 *   - the compiler emitting a server-only varp (0x01000000 + n) whole, with
 *     `.%` setting bit 30, and refusing an id the operand cannot hold;
 *   - `table:column` on a server-only dbtable compiling to a server column
 *     handle, and on a client-range one to Jagex's packing, unchanged;
 *   - the compiler's varbit-width table holding a server-only varbit in its
 *     second range, at its offset past the base.
 *
 * Synthetic packs and symbols; no corpus, no cache.
 *
 *   make -C src test-ss-wide-ids
 */
#include "ss_dbcolumn.h"
#include "ss_opcode.h"
#include "ssc.h"
#include "ssvm.h"
#include "ssvm_provider.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                                       \
    do                                                                         \
    {                                                                          \
        if( cond )                                                             \
        {                                                                      \
            g_pass++;                                                          \
            printf("  ok   %s\n", (msg));                                      \
        }                                                                      \
        else                                                                   \
        {                                                                      \
            g_fail++;                                                          \
            printf("  FAIL %s (%s:%d)\n", (msg), __FILE__, __LINE__);          \
        }                                                                      \
    } while( 0 )

#define WIDE_VARP (0x01000000 + 5)
#define LOW_VARP 42

/* ------------------------------------------------------------------ */
/* A one-script pack, by hand                                          */
/* ------------------------------------------------------------------ */

static void
put4(
    uint8_t* at,
    int32_t value)
{
    at[0] = (uint8_t)((uint32_t)value >> 24);
    at[1] = (uint8_t)((uint32_t)value >> 16);
    at[2] = (uint8_t)((uint32_t)value >> 8);
    at[3] = (uint8_t)value;
}

/* `[proc,vars]`: PUSH_VARP a, POP_VARP b, RETURN, in a pack stamped with
 * `version`. Loaded through the real container reader. */
static int
load_pack(
    struct SSVM_Provider* provider,
    int32_t version,
    int32_t push_operand,
    int32_t pop_operand)
{
    struct SSVM_Script script;
    struct SSVM_Error err;
    uint16_t opcodes[3] = { SS_OP_PUSH_VARP, SS_OP_POP_VARP, SS_OP_RETURN };
    int32_t operands[3];
    char* strings[3] = { NULL, NULL, NULL };
    uint8_t dat[1024];
    uint8_t idx[8];
    size_t written = 0;
    int ok;

    operands[0] = push_operand;
    operands[1] = pop_operand;
    operands[2] = 0;
    memset(&script, 0, sizeof(script));
    script.name = (char*)"[proc,vars]";
    script.source_path = (char*)"fixture.rs2";
    script.lookup_key = -1;
    script.op_count = 3;
    script.opcodes = opcodes;
    script.int_operands = operands;
    script.string_operands = strings;

    SSVM_ErrorClear(&err);
    put4(dat, 1);
    put4(dat + 4, version);
    put4(idx, 1);
    ok = SSVM_ScriptEncode(&script, dat + 8, sizeof(dat) - 8, &written, &err);
    assert(ok);
    put4(idx + 4, (int32_t)written);
    memset(provider, 0, sizeof(*provider));
    return SSVM_ProviderLoadMem(provider, dat, 8 + written, idx, sizeof(idx), &err);
}

/* What the host was asked: the id and the secondary flag of each var op, read
 * the way the server's host reads them. */
struct VarRecord
{
    int count;
    int32_t ids[4];
    int secondary[4];
};

static int
record_host(
    struct SSVM_State* state,
    int opcode,
    int dot)
{
    struct VarRecord* record = (struct VarRecord*)state->env->host.user;
    int32_t operand = state->script->int_operands[state->pc];
    int32_t value;

    (void)dot;
    if( opcode != SS_OP_PUSH_VARP && opcode != SS_OP_POP_VARP )
        return 0;
    assert(record->count < 4);
    record->ids[record->count] = SSVM_VarOperandId(state->script, operand);
    record->secondary[record->count] = SSVM_VarOperandSecondary(state->script, operand);
    record->count++;
    if( opcode == SS_OP_PUSH_VARP )
        SSVM_PushInt(state, 5);
    else
        SSVM_PopInt(state, &value);
    return 1;
}

static int
run_pack(
    struct SSVM_Provider* provider,
    struct VarRecord* record)
{
    struct SSVM_Env env;
    struct SSVM_State* state;
    const struct SSVM_Script* script = SSVM_ProviderGetByName(provider, "[proc,vars]");
    enum SSVM_Exec status;

    if( !script )
        return 0;
    memset(record, 0, sizeof(*record));
    SSVM_EnvInit(&env, provider);
    SSVM_EnvBindHost(&env, record, record_host);
    state = SSVM_StateAlloc(&env, script, NULL, 0, NULL, 0);
    assert(state);
    status = SSVM_Execute(state);
    SSVM_StateRelease(state);
    SSVM_EnvFree(&env);
    return status == SSVM_FINISHED;
}

static void
test_operand_layouts(void)
{
    struct SSVM_Provider provider;
    struct VarRecord record;

    printf("variable operands by the pack's compiler version\n");

    CHECK(SSVM_VarOperandMake(WIDE_VARP, 1) == (WIDE_VARP | (1 << 30)),
          "the current compiler's `.%` sets bit 30");
    CHECK(SSVM_VarOperandMake(LOW_VARP, 0) == LOW_VARP, "and a primary operand is the bare id");

    /* Compiler version 128: 30-bit id, flag at bit 30. */
    CHECK(load_pack(&provider, SSVM_COMPILER_VERSION_WIDE_IDS, WIDE_VARP | (1 << 30), 0x0001002A),
          "a version-128 pack loads");
    CHECK(provider.compiler_version == SSVM_COMPILER_VERSION_WIDE_IDS, "and says so");
    CHECK(run_pack(&provider, &record), "and its script runs");
    CHECK(record.count == 2, "two var ops reached the host");
    CHECK(record.ids[0] == WIDE_VARP && record.secondary[0] == 1,
          "0x41000005 is the SECONDARY player's varp 0x01000005");
    CHECK(record.ids[1] == 0x1002A && record.secondary[1] == 0,
          "0x0001002A is the primary's varp 65578: bit 16 is part of the id now");
    SSVM_ProviderFree(&provider);

    /* Compiler version 27: 16-bit id, flag at bit 16 -- LostCity's corpus
     * and every pack built before this change. */
    CHECK(load_pack(&provider, SSVM_COMPILER_VERSION_LOSTCITY, 0x0001002A, LOW_VARP),
          "a version-27 pack still loads");
    CHECK(provider.compiler_version == SSVM_COMPILER_VERSION_LOSTCITY, "and says so");
    CHECK(run_pack(&provider, &record), "and its script runs");
    CHECK(record.ids[0] == LOW_VARP && record.secondary[0] == 1,
          "0x0001002A is the SECONDARY player's varp 42 there");
    CHECK(record.ids[1] == LOW_VARP && record.secondary[1] == 0,
          "and 42 is the primary's");
    SSVM_ProviderFree(&provider);

    CHECK(!load_pack(&provider, 99, LOW_VARP, LOW_VARP),
          "a pack from any other compiler version is refused");
    SSVM_ProviderFree(&provider);
}

/* ------------------------------------------------------------------ */
/* The compiler                                                        */
/* ------------------------------------------------------------------ */

static int
write_text(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");

    if( !file )
        return 0;
    fputs(text, file);
    fclose(file);
    return 1;
}

/* Compile `source` into `dir` and load it into `provider`. 1 on success;
 * `diag` holds the compiler's refusal otherwise. */
static int
compile(
    const char* dir,
    const char* source,
    struct SSVM_Provider* provider,
    struct SSC_Diag* diag)
{
    struct SSC_Symbols symbols;
    struct SSC_Compiler* compiler;
    struct SSVM_Error err;
    char path[600];
    char command[1300];
    int ok;

    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s/src", dir, dir);
    if( system(command) != 0 )
        return 0;
    snprintf(path, sizeof(path), "%s/src/test.rs2", dir);
    if( !write_text(path, source) )
        return 0;

    SSC_SymbolsInit(&symbols);
    SSC_SymbolsAdd(&symbols, "wide_varp", WIDE_VARP, SSC_SYM_VARP, NULL);
    SSC_SymbolsAdd(&symbols, "low_varp", LOW_VARP, SSC_SYM_VARP, NULL);
    SSC_SymbolsAdd(&symbols, "too_wide_varp", SSVM_VAR_ID_MAX + 1, SSC_SYM_VARP, NULL);
    compiler = SSC_New(&symbols);
    memset(diag, 0, sizeof(*diag));
    ok = SSC_CompileDir(compiler, dir, diag) && SSC_Write(compiler, dir, diag);
    SSC_Free(compiler);
    SSC_SymbolsFree(&symbols);
    if( !ok )
        return 0;
    SSVM_ErrorClear(&err);
    memset(provider, 0, sizeof(*provider));
    return SSVM_ProviderLoadDir(provider, dir, &err);
}

static int32_t
operand_at(
    const struct SSVM_Script* script,
    int opcode,
    int nth)
{
    for( int i = 0; script && i < script->op_count; i++ )
        if( script->opcodes[i] == opcode && nth-- == 0 )
            return script->int_operands[i];
    return -1;
}

static void
test_compiler(const char* scratch)
{
    struct SSVM_Provider provider;
    struct SSC_Diag diag;
    const struct SSVM_Script* script;
    char dir[512];

    printf("the compiler on 32-bit variable ids\n");

    snprintf(dir, sizeof(dir), "%s/compile", scratch);
    CHECK(compile(dir,
                  "[proc,wide]\n"
                  "%wide_varp = 1;\n"
                  ".%wide_varp = 2;\n"
                  "%low_varp = 3;\n"
                  ".%low_varp = 4;\n",
                  &provider, &diag),
          "a server-only varp compiles");
    CHECK(provider.compiler_version == SSVM_COMPILER_VERSION_WIDE_IDS,
          "into a pack stamped with compiler version 128");
    script = SSVM_ProviderGetByName(&provider, "[proc,wide]");
    CHECK(operand_at(script, SS_OP_POP_VARP, 0) == WIDE_VARP, "%wide_varp is its full id");
    CHECK(operand_at(script, SS_OP_POP_VARP, 1) == (WIDE_VARP | (1 << 30)),
          ".%wide_varp sets bit 30");
    CHECK(operand_at(script, SS_OP_POP_VARP, 2) == LOW_VARP, "%low_varp is its id, as before");
    CHECK(operand_at(script, SS_OP_POP_VARP, 3) == (LOW_VARP | (1 << 30)),
          ".%low_varp sets bit 30, not bit 16");
    CHECK(script && SSVM_VarOperandId(script, operand_at(script, SS_OP_POP_VARP, 1)) == WIDE_VARP,
          "and the loaded script decodes the id back");
    SSVM_ProviderFree(&provider);

    CHECK(!compile(dir, "[proc,too_wide]\n%too_wide_varp = 1;\n", &provider, &diag),
          "an id the operand cannot hold (2^30) is refused");
    printf("       (%s)\n", diag.message);
}

/* ------------------------------------------------------------------ */
/* Column references                                                   */
/* ------------------------------------------------------------------ */

static void
test_columns(const char* scratch)
{
    struct SSC_Symbols symbols;
    const struct SSC_Symbol* symbol;
    char dir[512];
    char path[600];
    char command[1200];
    int32_t table;
    int column;
    int tuple;
    int32_t const wide_table = 0x01000000 + 3;
    int32_t const past_table = 0x01000000 + SS_DBCOLUMN_SERVER_TABLES;

    printf("table:column references\n");

    SS_DbColumnUnpack(SS_DbColumnRef(wide_table, 9) | 2, &table, &column, &tuple);
    CHECK(table == wide_table && column == 9 && tuple == 2,
          "a server handle unpacks to its 32-bit table, column and tuple");
    CHECK((uint32_t)SS_DbColumnRef(wide_table, 9) & SS_DBCOLUMN_SERVER_FLAG,
          "and carries bit 31");
    SS_DbColumnUnpack((0xFFFF << 12) | (127 << 4) | 15, &table, &column, &tuple);
    CHECK(table == 0xFFFF && column == 127 && tuple == 15,
          "Jagex's packing unpacks exactly as the server always read it");
    CHECK(SS_DbColumnRef(12, 1) == ((12 << 12) | (1 << 4)),
          "a client-range table's reference is Jagex's packing");
    CHECK(!SS_DbColumnTableFits(past_table), "past 2^19 server-only tables, none fits");
    CHECK(!SS_DbColumnTableFits(0x10000), "nor a client-range table past 16 bits");

    snprintf(dir, sizeof(dir), "%s/dbtables", scratch);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s", dir, dir);
    CHECK(system(command) == 0, "scratch dbtable directory made");
    snprintf(path, sizeof(path), "%s/t.dbtable", dir);
    CHECK(write_text(path,
                     "[wide_table]\ncolumn=a,int\ncolumn=b,string\n"
                     "[client_table]\ncolumn=x,int\ncolumn=y,int\n"
                     "[past_table]\ncolumn=z,int\n"),
          "a .dbtable with a server-only, a client-range and an unrepresentable table");

    SSC_SymbolsInit(&symbols);
    SSC_SymbolsAdd(&symbols, "wide_table", wide_table, SSC_SYM_DBTABLE, NULL);
    SSC_SymbolsAdd(&symbols, "client_table", 12, SSC_SYM_DBTABLE, NULL);
    SSC_SymbolsAdd(&symbols, "past_table", past_table, SSC_SYM_DBTABLE, NULL);
    SSC_SymbolsLoadDbTableFile(&symbols, path);

    symbol = SSC_SymbolsFind(&symbols, "wide_table:b", SSC_SYM_DBCOLUMN);
    CHECK(symbol && symbol->value == SS_DbColumnRef(wide_table, 1),
          "wide_table:b is the server column handle");
    symbol = SSC_SymbolsFind(&symbols, "client_table:y", SSC_SYM_DBCOLUMN);
    CHECK(symbol && symbol->value == ((12 << 12) | (1 << 4)),
          "client_table:y is (12 << 12) | (1 << 4), bit for bit as before");
    symbol = SSC_SymbolsFind(&symbols, "past_table:z", SSC_SYM_DBCOLUMN);
    CHECK(symbol == NULL, "past_table:z is not declared (and was reported)");
    SSC_SymbolsFree(&symbols);
}


/* ------------------------------------------------------------------ */
/* The compiler's varbit widths                                        */
/* ------------------------------------------------------------------ */

static void
test_varbit_widths(const char* scratch)
{
    struct SSC_Symbols symbols;
    char dir[512];
    char path[600];
    char command[1200];

    printf("the compiler's varbit-width table on a server-only varbit\n");

    snprintf(dir, sizeof(dir), "%s/varbits", scratch);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s", dir, dir);
    CHECK(system(command) == 0, "scratch varbit directory made");
    snprintf(path, sizeof(path), "%s/all.varbit", dir);
    CHECK(write_text(path,
                     "[low_bits]\nstartbit=3\nendbit=7\n\n"
                     "[wide_bits]\nstartbit=0\nendbit=2\n\n"
                     "[wide_word]\nstartbit=0\nendbit=31\n"),
          "a varbit record file with a client-range and two server-only varbits");

    SSC_SymbolsInit(&symbols);
    SSC_SymbolsAdd(&symbols, "low_bits", 70, SSC_SYM_VARBIT, NULL);
    SSC_SymbolsAdd(&symbols, "wide_bits", SSC_ID_SERVER_BASE + 4, SSC_SYM_VARBIT, NULL);
    SSC_SymbolsAdd(&symbols, "wide_word", SSC_ID_SERVER_BASE + 9, SSC_SYM_VARBIT, NULL);
    SSC_SymbolsLoadVarbitFile(&symbols, path);

    CHECK(SSC_SymbolsVarbitWidth(&symbols, 70) == 5, "the client varbit is 5 bits, as before");
    CHECK(SSC_SymbolsVarbitWidth(&symbols, SSC_ID_SERVER_BASE + 4) == 3,
          "the server-only varbit 0x01000004 is 3 bits");
    CHECK(SSC_SymbolsVarbitWidth(&symbols, SSC_ID_SERVER_BASE + 9) == 32,
          "and 0x01000009 is 32");
    CHECK(SSC_SymbolsVarbitWidth(&symbols, SSC_ID_SERVER_BASE + 5) == 0,
          "an unrecorded server-only varbit has no width");
    CHECK(SSC_SymbolsVarbitWidth(&symbols, 4) == 0,
          "and its low bits name nothing in the client range");
    CHECK(symbols.varbit_width_capacity < SSC_ID_SERVER_BASE,
          "the client-range table did not grow to the server-only id");
    CHECK(symbols.varbit_width_server_capacity <= 64,
          "the server-only table holds its offsets past the base, not the base");
    SSC_SymbolsFree(&symbols);
}

int
main(
    int argc,
    char** argv)
{
    const char* scratch = argc > 1 ? argv[1] : "ss_wide_ids_scratch";
    char command[600];

    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s", scratch, scratch);
    if( system(command) != 0 )
    {
        fprintf(stderr, "ss wide ids: cannot make %s\n", scratch);
        return 1;
    }

    test_operand_layouts();
    test_compiler(scratch);
    test_columns(scratch);
    test_varbit_widths(scratch);

    snprintf(command, sizeof(command), "rm -rf %s", scratch);
    if( system(command) != 0 )
        printf("  note: could not remove %s\n", scratch);
    printf("ss wide ids: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
