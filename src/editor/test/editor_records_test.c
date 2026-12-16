/*
 * Workbench 6.6, part 1, content-free: the field register's types and a
 * record's typed rows (editor/editor_cfg.h), and Check's job lines
 * (editor/builder/builder_ssc.h "AS A BUILD JOB").
 *
 *   register   a SYNTHETIC fields/npc.ini: number (a u2 band home: 0..65535),
 *              bool, name (ref = obj), param (text = param), enum (values),
 *              indexed, client-side (scope = client, client = native,
 *              client = param:<p>); the kinds, ranges, words, ref types
 *   one block  a record is one block in one file: Set reads it, a block of
 *              another name or none is not the record's, its CFG key is
 *              "<type>:<name>"
 *   record     a synthetic npc's one block: every row's register field, kind,
 *              value kind, client side and issue (unknown param only when
 *              the caller knows params, out of range, not a word, not yes
 *              or no; a key the register lacks is the record's own, never an
 *              issue), typed guesses for keys the register lacks
 *   search     terms over the field name, the value, the record's file (for
 *              a row the block states), the kind; all terms must match
 *   changed    against the record as it was: a value, a field added, a
 *              field taken out, a field removed
 *   check      a diagnostic and the summaries formatted and read back
 *
 *   ./editor_records_test
 */

#include "editor/builder/builder_ssc.h"
#include "editor/editor_cfg.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            g_failed++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static const char k_register[] =
    "; fields/npc.ini (synthetic)\n"
    "[npc.hitpoints]\n"
    "scope = server\n"
    "server = opcode:77:u2\n"
    "\n"
    "[npc.huntmode]\n"
    "values = aggressive:1, cowardly:2\n"
    "\n"
    "[npc.death_drop]\n"
    "server = opcode:151:u4\n"
    "ref = obj\n"
    "text = param\n"
    "\n"
    "[npc.nomove]\n"
    "type = boolean\n"
    "\n"
    "[npc.patrol]\n"
    "text = indexed\n"
    "type = coord,int\n"
    "\n"
    "[npc.desc]\n"
    "scope = client\n"
    "client = native\n"
    "\n"
    "[npc.attackrate]\n"
    "type = int\n"
    "client = param:attackrate\n"
    "\n"
    "[npc.respawnrate]\n"
    "type = int\n"
    "\n"
    "[obj.cost]\n"
    "type = int\n";

/* The record's one block is "[goblin]", these lines, then the caller's. */
static const char k_cache[] = "name=Goblin\nsize=1\ndesc=An ugly green creature.\nparam=attackrate,4\nmembers=no\n";
static const char k_authored[] = "hitpoints=70000\nhuntmode=sleepy\nnomove=maybe\ncategory=goblins\n"
                                 "param=death_drop,bones\nparam=huntrange2,4\npatrol1=3200_3200,5\nrespawnrate=25\n";
static const char k_file[] = "scripts/areas/area_lumbridge/osrs243/lumbridge.npc";

static struct Editor_CfgRegisterField g_fields[EDITOR_CFG_REGISTER_MAX];
static int g_field_count;

static const struct Editor_CfgRecordRow*
row_of(
    const struct Editor_CfgRecord* record,
    const char* key,
    const char* sub)
{
    int const at = Editor_CfgRecordFindRow(record, key, sub, 0);
    return at >= 0 ? &record->rows[at] : NULL;
}

/* A record is one block in one file (editor_cfg.h, "a record"): no layers,
 * no overlays, one CFG key. */
static void
test_one_block(void)
{
    struct Editor_CfgRecord record;
    static const char k_block[] = "[crate]\nname=Crate\nop1=Search\n";
    static const char k_other[] = "[barrel]\nname=Barrel\n";

    Editor_CfgRecordInit(&record, "loc", "crate");
    CHECK(strcmp(record.doc_key, "loc:crate") == 0, "one block: its CFG key is <type>:<name> (%s)", record.doc_key);
    CHECK(!record.present && record.row_count == 0, "one block: a record not read yet states nothing");
    Editor_CfgRecordSet(&record, "scripts/areas/area_x/osrs243/x.loc", k_block, strlen(k_block));
    CHECK(record.present && strcmp(record.file, "scripts/areas/area_x/osrs243/x.loc") == 0,
        "one block: Set reads the block and keeps the file the lists say states it");
    Editor_CfgRecordResolve(&record, NULL, 0);
    CHECK(record.row_count == 2 && record.rows[0].stated && record.rows[1].stated
              && strcmp(record.rows[1].value, "Search") == 0,
        "one block: every line of the block is a stated row (%d)", record.row_count);
    CHECK(Editor_CfgRecordStates(&record, Editor_CfgRecordFindRow(&record, "op1", "", 0), NULL, 0) == 2,
        "one block: a row's line in the block (the header is line 0)");
    Editor_CfgRecordSet(&record, "scripts/areas/area_x/osrs243/x.loc", k_other, strlen(k_other));
    Editor_CfgRecordResolve(&record, NULL, 0);
    CHECK(!record.present && record.row_count == 0, "one block: another record's block is not this one's");
    Editor_CfgRecordSet(&record, "", "", 0);
    CHECK(!record.present && !record.file[0], "one block: a record no file states yet is empty, with no file");
    Editor_CfgRecordFree(&record);
}

static void
make_record(
    struct Editor_CfgRecord* record,
    const char* fields)
{
    char text[1024];
    int const n = snprintf(text, sizeof(text), "[goblin]\n%s%s", k_cache, fields);

    CHECK(n > 0 && (size_t)n < sizeof(text), "the block fits");
    Editor_CfgRecordInit(record, "npc", "goblin");
    Editor_CfgRecordSet(record, k_file, text, strlen(text));
    CHECK(record->present, "the record's block");
    Editor_CfgRecordResolve(record, g_fields, g_field_count);
}

static void
test_register(void)
{
    long long lo;
    long long hi;
    char words[8][32];
    int at;

    g_field_count = Editor_CfgRegisterParse("npc", k_register, strlen(k_register), g_fields, EDITOR_CFG_REGISTER_MAX);
    CHECK(g_field_count == 8, "register: the eight npc sections (obj.cost is another type's): %d", g_field_count);

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "hitpoints");
    CHECK(at >= 0 && strcmp(g_fields[at].server, "opcode:77:u2") == 0, "register: server = is kept verbatim");
    CHECK(at >= 0 && Editor_CfgRegisterValueKind(&g_fields[at]) == EDITOR_CFG_FIELD_NUMBER,
        "register: a u2 band home is a number");
    CHECK(at >= 0 && Editor_CfgRegisterRange(&g_fields[at], &lo, &hi) && lo == 0 && hi == 65535,
        "register: its range is 0..65535");
    CHECK(at >= 0 && !Editor_CfgRegisterClientSide(&g_fields[at]), "register: hitpoints is the server's");

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "huntmode");
    CHECK(at >= 0 && Editor_CfgRegisterValueKind(&g_fields[at]) == EDITOR_CFG_FIELD_ENUM, "register: values = is an enum");
    CHECK(at >= 0 && Editor_CfgRegisterWords(&g_fields[at], words, 8) == 2 && strcmp(words[0], "aggressive") == 0
              && strcmp(words[1], "cowardly") == 0,
        "register: its words, in order, without their numbers");
    CHECK(at >= 0 && !Editor_CfgRegisterRange(&g_fields[at], &lo, &hi), "register: an enum has no range");

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "death_drop");
    CHECK(at >= 0 && g_fields[at].text_param && strcmp(g_fields[at].ref, "obj") == 0, "register: ref = and text = param");
    CHECK(at >= 0 && Editor_CfgRegisterValueKind(&g_fields[at]) == EDITOR_CFG_FIELD_NAME
              && strcmp(Editor_CfgRegisterRefType(&g_fields[at]), "obj") == 0,
        "register: a ref is a name picked from that kind (before its u4 width)");

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "nomove");
    CHECK(at >= 0 && Editor_CfgRegisterValueKind(&g_fields[at]) == EDITOR_CFG_FIELD_BOOL, "register: boolean is a bool");

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "patrol");
    CHECK(at >= 0 && g_fields[at].text_indexed && Editor_CfgRegisterValueKind(&g_fields[at]) == EDITOR_CFG_FIELD_TEXT,
        "register: a tuple type is text");

    at = Editor_CfgRegisterFind(g_fields, g_field_count, "desc");
    CHECK(at >= 0 && Editor_CfgRegisterClientSide(&g_fields[at]), "register: scope = client is client side");
    at = Editor_CfgRegisterFind(g_fields, g_field_count, "attackrate");
    CHECK(at >= 0 && Editor_CfgRegisterClientSide(&g_fields[at]) && strcmp(g_fields[at].client, "param:attackrate") == 0,
        "register: client = param:<p> reaches the client");
    CHECK(at >= 0 && Editor_CfgRegisterRange(&g_fields[at], &lo, &hi) && lo == -2147483648LL && hi == 2147483647LL,
        "register: type = int is the int32 range");
    CHECK(Editor_CfgRegisterFind(g_fields, g_field_count, "cost") < 0, "register: no obj field in the npc register");

    CHECK(strcmp(Editor_CfgFieldKindName(EDITOR_CFG_FIELD_PARAM), "param") == 0
              && strcmp(Editor_CfgFieldKindName(EDITOR_CFG_FIELD_TEXT), "text") == 0,
        "register: the kind names");
    at = Editor_CfgRegisterFind(g_fields, g_field_count, "hitpoints");
    CHECK(Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_NUMBER, "12") == EDITOR_CFG_ISSUE_NONE
              && Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_NUMBER, "1.5") == EDITOR_CFG_ISSUE_NOT_NUMBER
              && Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_NUMBER, "-1") == EDITOR_CFG_ISSUE_OUT_OF_RANGE,
        "register: a number's issues");
    at = Editor_CfgRegisterFind(g_fields, g_field_count, "nomove");
    CHECK(Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_BOOL, "yes") == EDITOR_CFG_ISSUE_NONE
              && Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_BOOL, "on") == EDITOR_CFG_ISSUE_NOT_BOOL,
        "register: a bool's issues");
    at = Editor_CfgRegisterFind(g_fields, g_field_count, "huntmode");
    CHECK(Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_ENUM, "cowardly") == EDITOR_CFG_ISSUE_NONE
              && Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_ENUM, "2") == EDITOR_CFG_ISSUE_NONE
              && Editor_CfgValueIssue(&g_fields[at], EDITOR_CFG_FIELD_ENUM, "sleepy") == EDITOR_CFG_ISSUE_NOT_WORD,
        "register: an enum takes its words or a number");
    CHECK(strcmp(Editor_CfgRowIssueText(EDITOR_CFG_ISSUE_UNKNOWN_PARAM), "unknown param") == 0
              && Editor_CfgRowIssueText(EDITOR_CFG_ISSUE_NONE)[0] == '\0',
        "register: the issue texts the Problems rows carry");
}

static void
test_record(void)
{
    struct Editor_CfgRecord record;
    const struct Editor_CfgRecordRow* row;
    const char* known[] = { "huntrange2" };
    const char* others[] = { "huntrange9" };
    int issues;

    make_record(&record, k_authored);

    row = row_of(&record, "hitpoints", "");
    CHECK(row && strcmp(row->value, "70000") == 0 && row->stated, "record: the block's statement");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_NUMBER && row->reg >= 0 && !row->client_side,
        "record: hitpoints is a server number row");
    CHECK(row && row->issue == EDITOR_CFG_ISSUE_OUT_OF_RANGE, "record: 70000 is past the u2 range");

    row = row_of(&record, "huntmode", "");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_ENUM && row->issue == EDITOR_CFG_ISSUE_NOT_WORD,
        "record: sleepy is not a huntmode word");
    row = row_of(&record, "nomove", "");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_BOOL && row->issue == EDITOR_CFG_ISSUE_NOT_BOOL,
        "record: maybe is not yes or no");

    row = row_of(&record, "category", "");
    CHECK(row && row->reg < 0 && row->issue == EDITOR_CFG_ISSUE_NONE && row->kind == EDITOR_CFG_FIELD_TEXT
              && row->client_side,
        "record: a key the register lacks is the record's own (the client's), never an issue");

    row = row_of(&record, "param", "death_drop");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_PARAM && row->value_kind == EDITOR_CFG_FIELD_NAME
              && row->issue == EDITOR_CFG_ISSUE_NONE && strcmp(row->value, "bones") == 0,
        "record: a text = param field is a two-column param row with a name value");
    row = row_of(&record, "param", "huntrange2");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_PARAM && row->issue == EDITOR_CFG_ISSUE_NONE,
        "record: a param the register lacks is not judged until the caller passes the params it knows");
    row = row_of(&record, "param", "attackrate");
    CHECK(row && row->reg >= 0 && row->value_kind == EDITOR_CFG_FIELD_NUMBER && row->client_side
              && row->issue == EDITOR_CFG_ISSUE_NONE && row->stated,
        "record: a param bound by client = param:<p> is that field, client side");

    row = row_of(&record, "patrol1", "");
    CHECK(row && row->reg == Editor_CfgRegisterFind(g_fields, g_field_count, "patrol") && row->issue == 0,
        "record: patrol1 is the indexed patrol field");
    row = row_of(&record, "respawnrate", "");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_NUMBER && row->issue == 0 && !row->client_side,
        "record: an int field in range");

    row = row_of(&record, "name", "");
    CHECK(row && row->reg < 0 && row->kind == EDITOR_CFG_FIELD_TEXT && row->client_side
              && row->issue == EDITOR_CFG_ISSUE_NONE,
        "record: the record's own opcodes are never unknown, and are client side");
    row = row_of(&record, "size", "");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_NUMBER && row->issue == 0, "record: an unlisted integer is a number");
    row = row_of(&record, "members", "");
    CHECK(row && row->kind == EDITOR_CFG_FIELD_BOOL, "record: an unlisted yes / no is a bool");
    row = row_of(&record, "desc", "");
    CHECK(row && row->client_side && row->reg >= 0, "record: desc is the register's client field");

    issues = Editor_CfgRecordType(&record, g_fields, g_field_count, others, 1);
    row = row_of(&record, "param", "huntrange2");
    CHECK(row && row->issue == EDITOR_CFG_ISSUE_UNKNOWN_PARAM,
        "record: a param neither the register nor the catalog knows is an unknown param");
    CHECK(issues == 4, "record: four issues (hitpoints, huntmode, nomove, huntrange2): %d", issues);
    issues = Editor_CfgRecordType(&record, g_fields, g_field_count, known, 1);
    row = row_of(&record, "param", "huntrange2");
    CHECK(row && row->issue == EDITOR_CFG_ISSUE_NONE, "record: a param the catalog knows is not unknown");
    CHECK(issues == 3, "record: three issues are left (hitpoints, huntmode, nomove): %d", issues);
    Editor_CfgRecordFree(&record);
}

static int
count_matches(
    const struct Editor_CfgRecord* record,
    const char* query)
{
    int n = 0;
    for( int r = 0; r < record->row_count; r++ )
        n += Editor_CfgRecordRowMatches(record, r, query);
    return n;
}

static void
test_search(void)
{
    struct Editor_CfgRecord record;
    char name[160];

    make_record(&record, k_authored);
    CHECK(count_matches(&record, "") == record.row_count, "search: an empty query is every row");
    CHECK(count_matches(&record, "HUNT") == 2, "search: field names, case-insensitively (huntmode, param:huntrange2): %d",
        count_matches(&record, "HUNT"));
    CHECK(count_matches(&record, "bones") == 1, "search: values");
    CHECK(count_matches(&record, "lumbridge 700") == 1, "search: every term must match (the file and the value)");
    {
        int stated = 0;
        for( int r = 0; r < record.row_count; r++ )
            stated += record.rows[r].stated;
        CHECK(count_matches(&record, "lumbridge.npc") == stated,
            "search: the record's file names the rows its block states, not the register's (%d of %d)",
            count_matches(&record, "lumbridge.npc"), stated);
    }
    CHECK(count_matches(&record, "bool") == 2, "search: the kind (nomove, members): %d", count_matches(&record, "bool"));
    CHECK(count_matches(&record, "param:death") == 1, "search: the param row's name");
    CHECK(count_matches(&record, "zzz") == 0, "search: nothing");
    CHECK(count_matches(&record, "examine") == 1 && Editor_CfgRecordRowMatches(&record,
                                                        Editor_CfgRecordFindRow(&record, "desc", "", 0), "examine"),
        "search: the examine text by the word a person types (it is `desc`): %d", count_matches(&record, "examine"));
    CHECK(count_matches(&record, "display") == 1, "search: the display name by \"display\" (it is `name`)");
    Editor_CfgRecordRowName(&record.rows[Editor_CfgRecordFindRow(&record, "param", "death_drop", 0)], name, sizeof(name));
    CHECK(strcmp(name, "param:death_drop") == 0, "search: a param row is named param:<p>");
    Editor_CfgRecordFree(&record);
}

static void
test_changed(void)
{
    struct Editor_CfgRecord base;
    struct Editor_CfgRecord now;
    static const char k_edited[] = "hitpoints=80\nhuntmode=sleepy\nnomove=maybe\n"
                                   "param=death_drop,bones\nparam=huntrange2,4\npatrol1=3200_3200,5\nrespawnrate=25\n"
                                   "huntrange=6\n";
    int changed = 0;

    make_record(&base, k_authored);
    make_record(&now, k_authored);
    for( int r = 0; r < now.row_count; r++ )
        changed += Editor_CfgRecordRowChanged(&now, r, &base);
    CHECK(changed == 0 && Editor_CfgRecordRemovedSince(&now, &base) == 0, "changed: nothing against itself");
    Editor_CfgRecordFree(&now);

    make_record(&now, k_edited);
    changed = 0;
    for( int r = 0; r < now.row_count; r++ )
        changed += Editor_CfgRecordRowChanged(&now, r, &base);
    CHECK(Editor_CfgRecordRowChanged(&now, Editor_CfgRecordFindRow(&now, "hitpoints", "", 0), &base),
        "changed: a new value");
    CHECK(Editor_CfgRecordRowChanged(&now, Editor_CfgRecordFindRow(&now, "huntrange", "", 0), &base),
        "changed: a field added");
    CHECK(!Editor_CfgRecordRowChanged(&now, Editor_CfgRecordFindRow(&now, "nomove", "", 0), &base),
        "changed: an untouched field is not");
    CHECK(changed == 2, "changed: two rows (%d)", changed);
    CHECK(Editor_CfgRecordRemovedSince(&now, &base) == 1, "changed: category went (no register row keeps it)");
    Editor_CfgRecordFree(&now);

    /* A register field the block stated and states no more is a change. */
    {
        static const char k_text[] = "[goblin]\nname=Goblin\nsize=1\nparam=attackrate,4\nmembers=no\n";
        Editor_CfgRecordInit(&now, "npc", "goblin");
        Editor_CfgRecordSet(&now, k_file, k_text, strlen(k_text));
        Editor_CfgRecordResolve(&now, g_fields, g_field_count);
        CHECK(Editor_CfgRecordFindRow(&now, "desc", "", 0) >= 0
                  && !now.rows[Editor_CfgRecordFindRow(&now, "desc", "", 0)].stated
                  && Editor_CfgRecordRowChanged(&now, Editor_CfgRecordFindRow(&now, "desc", "", 0), &base),
            "changed: a field taken out of the block");
        Editor_CfgRecordFree(&now);
    }
    Editor_CfgRecordFree(&base);
}

static void
test_check_lines(void)
{
    struct Builder_SscResult* made = calloc(1, sizeof(*made));
    struct Builder_SscResult* read = calloc(1, sizeof(*read));
    char line[512];

    if( !made || !read )
        abort();
    snprintf(made->diags[0].file, sizeof(made->diags[0].file), "%s", "areas/area_lumbridge/osrs243/hans.rs2");
    made->diags[0].line = 19;
    snprintf(made->diags[0].message, sizeof(made->diags[0].message), "%s", "unknown command `mes2`");
    snprintf(made->diags[1].file, sizeof(made->diags[1].file), "%s", "quests/x.rs2");
    made->diags[1].line = 3;
    made->diags[1].warning = 1;
    snprintf(made->diags[1].message, sizeof(made->diags[1].message), "%s", "unused label");
    made->diag_count = 2;
    made->status = BUILDER_SSC_FAILED;
    made->seconds = 0.6;

    Builder_SscFormatDiag(&made->diags[0], line, sizeof(line));
    CHECK(strcmp(line, "areas/area_lumbridge/osrs243/hans.rs2:19: unknown command `mes2`") == 0, "check: a diag line (%s)",
        line);
    CHECK(Builder_SscTakeLine(read, line) == 1 && read->diag_count == 1 && read->diags[0].line == 19
              && strcmp(read->diags[0].file, "areas/area_lumbridge/osrs243/hans.rs2") == 0 && !read->diags[0].warning,
        "check: read back as the same diag");
    Builder_SscFormatDiag(&made->diags[1], line, sizeof(line));
    CHECK(Builder_SscTakeLine(read, line) == 1 && read->diags[1].warning && strcmp(read->diags[1].message, "unused label") == 0,
        "check: a warning read back");
    CHECK(Builder_SscTakeLine(read, "check: staging what torirs's lists name under /w/world_torirs") == 0
              && Builder_SscTakeLine(read, "check: sscompile: 3184 compiled, 0 reused") == 0 && read->diag_count == 2,
        "check: the job's progress lines are nothing");
    Builder_SscFormatSummary(made, line, sizeof(line));
    CHECK(strcmp(line, "check: 1 error(s), 1 warning(s), 0.6 s") == 0, "check: the failed summary (%s)", line);
    CHECK(Builder_SscTakeLine(read, line) == 2 && read->status == BUILDER_SSC_FAILED && read->seconds > 0.55,
        "check: read back as failed");
    made->diag_count = 0;
    made->status = BUILDER_SSC_OK;
    Builder_SscFormatSummary(made, line, sizeof(line));
    CHECK(strcmp(line, "check: ok, 0.6 s") == 0, "check: the ok summary (%s)", line);
    CHECK(Builder_SscTakeLine(read, line) == 2 && read->status == BUILDER_SSC_OK, "check: read back as ok");
    made->status = BUILDER_SSC_NOT_RUN;
    Builder_SscFormatSummary(made, line, sizeof(line));
    CHECK(Builder_SscTakeLine(read, line) == 2 && read->status == BUILDER_SSC_NOT_RUN, "check: could not run (%s)", line);
    free(made);
    free(read);
}

/* What a labelled revision may save of its own record block: only fields the
 * server reads may differ (Editor_CfgClientDiff). */
/* A block stating both kinds of param: two kinds of row, named apart. */
static void
test_server_param_rows(void)
{
    static const char k_block[] = "[goblin]\nname=Goblin\nparam=attackrate,4\nserver_param=stabattack,7\n";
    struct Editor_CfgRecord record;
    char name[160];
    int row;

    Editor_CfgRecordInit(&record, "npc", "goblin");
    Editor_CfgRecordSet(&record, k_file, k_block, strlen(k_block));
    CHECK(record.present, "the block reads");
    Editor_CfgRecordResolve(&record, g_fields, g_field_count);
    row = Editor_CfgRecordFindRow(&record, "server_param", "stabattack", 0);
    CHECK(row >= 0 && strcmp(record.rows[row].value, "7") == 0, "a server_param row, keyed by its param's name");
    if( row >= 0 )
    {
        Editor_CfgRecordRowName(&record.rows[row], name, sizeof(name));
        CHECK(strcmp(name, "server_param:stabattack") == 0, "named server_param:<p> (%s)", name);
    }
    CHECK(Editor_CfgRecordFindRow(&record, "param", "attackrate", 0) >= 0
              && Editor_CfgRecordFindRow(&record, "param", "stabattack", 0) < 0,
        "the cache's param row is its own kind");
    Editor_CfgRecordFree(&record);
}

static void
test_client_diff(void)
{
    static const char k_register[] = "[npc.wanderrange]\ntype = int\n\n[npc.huntrange]\ntext = param\n\n"
                                     "[npc.op6]\nscope = client\n";
    static const char k_before[] = "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\nparam=huntrange,3\n";
    struct Editor_CfgRegisterField fields[8];
    int const count = Editor_CfgRegisterParse("npc", k_register, strlen(k_register), fields, 8);
    char key[64];

    CHECK(count == 3, "the register has its three fields (%d)", count);
    CHECK(!Editor_CfgClientDiff(fields, count, k_before, strlen(k_before), k_before, strlen(k_before), key, sizeof(key)),
        "a block equals itself");
    {
        static const char k_after[] = "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=9\nparam=huntrange,5\n"
                                      "respawnrate=default\n";
        static const char k_server[] = "[npc.respawnrate]\ntype = int\n";
        struct Editor_CfgRegisterField more[8];
        char text[256];
        int n;

        snprintf(text, sizeof(text), "%s\n%s", k_register, k_server);
        n = Editor_CfgRegisterParse("npc", text, strlen(text), more, 8);
        CHECK(!Editor_CfgClientDiff(more, n, k_before, strlen(k_before), k_after, strlen(k_after), key, sizeof(key)),
            "server fields changed, added and a server param changed: the client lines are byte-equal");
    }
    {
        static const char k_after[] = "[goblin]\nname=Hobgoblin\nvislevel=2\nwanderrange=4\nparam=huntrange,3\n";
        CHECK(Editor_CfgClientDiff(fields, count, k_before, strlen(k_before), k_after, strlen(k_after), key, sizeof(key))
                  && strcmp(key, "name") == 0,
            "a cache key the register does not name is the client's: name differs (%s)", key);
    }
    {
        /* server_param=<name>,<value> is the server's alone (docs/ORGANIZE.md,
         * "The server's own params"): added or changed, the client is the same. */
        static const char k_after[] = "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\nparam=huntrange,3\n"
                                      "server_param=stabattack,7\n";
        CHECK(!Editor_CfgClientDiff(fields, count, k_before, strlen(k_before), k_after, strlen(k_after), key, sizeof(key)),
            "a server_param added is not a client change (%s)", key);
    }
    {
        static const char k_after[] = "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\nparam=huntrange,3\nop6=Look\n";
        CHECK(Editor_CfgClientDiff(fields, count, k_before, strlen(k_before), k_after, strlen(k_after), key, sizeof(key))
                  && strcmp(key, "op6") == 0,
            "a client-scoped field added is a client change (%s)", key);
    }
    {
        /* `server_section = own` (loc and npc desc in 243): the revision's
         * client does not read it from the record, so it is the server's,
         * as the build has it (cp_pack.c); `adds` (category) stays a client
         * key here. */
        static const char k_own[] = "[npc.desc]\nscope = client\nclient = native\nserver_section = own\n\n"
                                    "[npc.category]\nscope = client\nclient = native\nserver_section = adds\n";
        static const char k_was[] = "[goblin]\nname=Goblin\ndesc=default\ncategory=default\n";
        static const char k_desc[] = "[goblin]\nname=Goblin\ndesc=An ugly green creature.\ncategory=default\n";
        static const char k_cat[] = "[goblin]\nname=Goblin\ndesc=default\ncategory=7\n";
        struct Editor_CfgRegisterField own[4];
        int const n = Editor_CfgRegisterParse("npc", k_own, strlen(k_own), own, 4);
        CHECK(n == 2 && strcmp(own[0].server_section, "own") == 0 && !Editor_CfgRegisterClientSide(&own[0])
                  && Editor_CfgRegisterClientSide(&own[1]),
            "server_section = own is not a client key; adds is");
        CHECK(!Editor_CfgClientDiff(own, n, k_was, strlen(k_was), k_desc, strlen(k_desc), key, sizeof(key)),
            "a desc changed (server_section = own) is not a client change (%s)", key);
        CHECK(Editor_CfgClientDiff(own, n, k_was, strlen(k_was), k_cat, strlen(k_cat), key, sizeof(key))
                  && strcmp(key, "category") == 0,
            "a category changed (server_section = adds) is (%s)", key);
    }
}

int
main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    test_register();
    test_one_block();
    test_record();
    test_search();
    test_changed();
    test_check_lines();
    test_client_diff();
    test_server_param_rows();
    printf("editor_records_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
