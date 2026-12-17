/*
 * The shop model (editor/editor_shop.h), content-free:
 *
 *   ./editor_shop_test <shop_samples.tsv> <oracle-dir>
 *
 *   oracle    every shop of the samples file emitted by editor_shop.c is,
 *             byte for byte, what tools/gen_shop_scripts.py's own renderers
 *             wrote for the same rows (editor_shop_oracle.py, run first by
 *             the make target into <oracle-dir>): a general store with two
 *             owners (SHOPS_PLAN 4.3), a members' specialty shop whose title
 *             holds '"' and two of whose owners are patched stubs, a
 *             quest-gated shop with no owner, a shop with no `special`
 *   parse     the tool's pair parses back (its first line kept as the mark)
 *             and re-emits identically; the builder's own pair
 *             (EDITOR_SHOP_MARK, the authored line) round-trips; damaged
 *             text is refused with its line, and a file with no open label
 *             is not a shop
 *   splice    a pair as hands keep it (extra comments, one blank, a quest
 *             gate, size=/param=, allstock=no) reads; saved unchanged it is
 *             byte for byte the same; an edit changes only its lines (the
 *             ~openshop, the stock rows, a trigger more or less, the owner
 *             line, allstock=); a label opening two invs and a currency
 *             shop are refused
 *   prices    calc_shop_value by hand: a pot (cost 1) at Lumbridge sells
 *             for 1 and buys for 0 (SHOPS_PLAN 6's unit), bread (cost 12)
 *             at 1300 / 400 sells for 15 and buys for 4, the floor of 1,
 *             the clamp and the 100 per mille floor off baseline
 *   check     the model's own refusals, one sentence each
 *   wiki      wiki/shop_stock.csv rows of one shop: quoted fields, review
 *             and unresolved rows skipped and counted, other shops ignored
 */

#include "editor/test/editor_test_text.h"
#include "editor/editor_cmd.h"
#include "editor/editor_shop.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failed;

/** The first line editor_shop_oracle.py has the tool write (its date fixed):
 *  the line the tree's 615 shops carry, kept by hand since. */
#define GEN_MARK                                                                                   \
    "// First written by tools/gen_shop_scripts.py (2026-08-13); kept by hand \xe2\x80\x94 see "      \
    "docs/SHOPS_PLAN.md \xc2\xa7"                                                                  \
    "4."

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

enum
{
    SAMPLES_MAX = 8,
    TEXT_MAX = 16384,
};

static struct Editor_Shop g_samples[SAMPLES_MAX];
static int g_sample_count;

static char*
read_file(
    const char* path,
    size_t* out_length)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* text;

    *out_length = 0;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc((size_t)size + 1);
    assert(text);
    if( fread(text, 1, (size_t)size, f) != (size_t)size )
        size = 0;
    text[size] = '\0';
    fclose(f);
    *out_length = (size_t)size;
    editor_test_text_lf(text, out_length);
    return text;
}

/** Split `line` at tabs into `cells` (in place). */
static int
split_tabs(
    char* line,
    char** cells,
    int max)
{
    int count = 0;
    char* at = line;
    while( count < max )
    {
        char* tab = strchr(at, '\t');
        cells[count++] = at;
        if( !tab )
            break;
        *tab = '\0';
        at = tab + 1;
    }
    return count;
}

static void
load_samples(const char* path)
{
    size_t length;
    char* text = read_file(path, &length);
    char* line;
    char* save = NULL;

    if( !text )
    {
        printf("FAIL: cannot read %s\n", path);
        exit(1);
    }
    for( line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save) )
    {
        char* cells[16];
        int n;
        if( line[0] == '#' || !line[0] )
            continue;
        n = split_tabs(line, cells, 16);
        if( strcmp(cells[0], "shop") == 0 && n >= 12 )
        {
            struct Editor_Shop* shop = &g_samples[g_sample_count++];
            assert(g_sample_count <= SAMPLES_MAX);
            Editor_ShopInit(shop, cells[1]);
            snprintf(shop->name, sizeof(shop->name), "%s", cells[2]);
            snprintf(shop->page_title, sizeof(shop->page_title), "%s", cells[3]);
            snprintf(shop->revid, sizeof(shop->revid), "%s", cells[4]);
            snprintf(shop->fetch_date, sizeof(shop->fetch_date), "%s", cells[5]);
            snprintf(shop->special, sizeof(shop->special), "%s", cells[6]);
            shop->members = cells[7][0] == 'Y' || cells[7][0] == 'y';
            shop->buy = atoi(cells[8]);
            shop->sell = atoi(cells[9]);
            shop->delta = atoi(cells[10]);
            snprintf(shop->inv, sizeof(shop->inv), "%s", cells[11]);
            /* gen_shop_scripts.py always binds op3. */
            shop->op = 3;
            snprintf(shop->mark, sizeof(shop->mark), "%s", GEN_MARK);
        }
        else if( strcmp(cells[0], "owner") == 0 && n >= 3 )
        {
            struct Editor_Shop* shop = &g_samples[g_sample_count - 1];
            CHECK(Editor_ShopOwnerAdd(shop, cells[1]), "samples: owner %s added", cells[1]);
            shop->owners[shop->owner_count - 1].declared = atoi(cells[2]);
        }
        else if( strcmp(cells[0], "stock") == 0 && n >= 4 )
        {
            struct Editor_Shop* shop = &g_samples[g_sample_count - 1];
            CHECK(Editor_ShopStockAdd(shop, cells[1], atoi(cells[2]), atoi(cells[3])) >= 0, "samples: stock %s",
                cells[1]);
        }
        else
        {
            printf("FAIL: %s: a row this test does not read: %s\n", path, cells[0]);
            exit(1);
        }
    }
    free(text);
}

static void
first_difference(
    const char* label,
    const char* a,
    size_t a_length,
    const char* b,
    size_t b_length)
{
    size_t i = 0;
    size_t line_start = 0;
    int line = 1;
    while( i < a_length && i < b_length && a[i] == b[i] )
    {
        if( a[i] == '\n' )
        {
            line++;
            line_start = i + 1;
        }
        i++;
    }
    printf("  %s: first difference at byte %zu (line %d)\n    c:      %.80s\n    python: %.80s\n", label, i, line,
        a + line_start, b + line_start);
}

/* ---- oracle ------------------------------------------------------------------- */

static void
test_oracle(const char* oracle_dir)
{
    static char text[TEXT_MAX];

    CHECK(g_sample_count == 4, "four sample shops (read %d)", g_sample_count);
    for( int s = 0; s < g_sample_count; s++ )
    {
        const struct Editor_Shop* shop = &g_samples[s];
        for( int which = 0; which < 2; which++ )
        {
            char path[2048];
            size_t want_length;
            char* want;
            size_t length;

            snprintf(path, sizeof(path), "%s/%s.%s", oracle_dir, shop->key, which ? "inv" : "rs2");
            want = read_file(path, &want_length);
            CHECK(want != NULL, "oracle: gen_shop_scripts.py wrote %s", path);
            if( !want )
                continue;
            length = which ? Editor_ShopEmitInv(shop, text, sizeof(text))
                           : Editor_ShopEmitRs2(shop, text, sizeof(text));
            CHECK(length < sizeof(text), "oracle: %s fits", path);
            CHECK(length == want_length && memcmp(text, want, length) == 0,
                "oracle: %s.%s is gen_shop_scripts.py's bytes (%zu vs %zu)", shop->key, which ? "inv" : "rs2",
                length, want_length);
            if( length != want_length || memcmp(text, want, length) != 0 )
                first_difference(path, text, length, want, want_length);
            /* snprintf's sizing: a NULL count is the same length. */
            CHECK((which ? Editor_ShopEmitInv(shop, NULL, 0)
                         : Editor_ShopEmitRs2(shop, NULL, 0))
                      == length,
                "oracle: the count call agrees for %s", path);
            free(want);
        }
    }
}

/* ---- parse --------------------------------------------------------------------- */

static void
test_parse(const char* oracle_dir)
{
    static char rs2[TEXT_MAX];
    static char inv[TEXT_MAX];
    static char again[TEXT_MAX];
    static struct Editor_Shop parsed;
    char why[256];

    for( int s = 0; s < g_sample_count; s++ )
    {
        char path[2048];
        size_t rs2_length;
        size_t inv_length;
        char* python_rs2;
        char* python_inv;
        size_t length;

        snprintf(path, sizeof(path), "%s/%s.rs2", oracle_dir, g_samples[s].key);
        python_rs2 = read_file(path, &rs2_length);
        snprintf(path, sizeof(path), "%s/%s.inv", oracle_dir, g_samples[s].key);
        python_inv = read_file(path, &inv_length);
        if( !python_rs2 || !python_inv )
        {
            CHECK(0, "parse: the oracle's pair for %s", g_samples[s].key);
            free(python_rs2);
            free(python_inv);
            continue;
        }
        CHECK(Editor_ShopParse(&parsed, python_rs2, rs2_length, python_inv, inv_length, why, sizeof(why)),
            "parse: gen_shop_scripts.py's %s reads back (%s)", g_samples[s].key, why);
        CHECK(strcmp(parsed.mark, GEN_MARK) == 0, "parse: %s keeps its first line (%s)", g_samples[s].key,
            parsed.mark);
        CHECK(strcmp(parsed.key, g_samples[s].key) == 0 && parsed.stock_count == g_samples[s].stock_count
                  && parsed.owner_count == g_samples[s].owner_count && parsed.sell == g_samples[s].sell
                  && parsed.buy == g_samples[s].buy && parsed.delta == g_samples[s].delta
                  && parsed.members == g_samples[s].members && strcmp(parsed.inv, g_samples[s].inv) == 0
                  && strcmp(parsed.name, g_samples[s].name) == 0,
            "parse: %s's fields come back", g_samples[s].key);
        length = Editor_ShopEmitRs2(&parsed, again, sizeof(again));
        CHECK(length == rs2_length && memcmp(again, python_rs2, length) == 0, "parse: %s.rs2 re-emits identically",
            g_samples[s].key);
        length = Editor_ShopEmitInv(&parsed, again, sizeof(again));
        CHECK(length == inv_length && memcmp(again, python_inv, length) == 0, "parse: %s.inv re-emits identically",
            g_samples[s].key);
        free(python_rs2);
        free(python_inv);
    }

    /* The builder's own pair: authored here, op 1, every owner declared. */
    {
        struct Editor_Shop shop;
        size_t rs2_length;
        size_t inv_length;

        Editor_ShopInit(&shop, "lumbridge_general");
        snprintf(shop.name, sizeof(shop.name), "%s", "Lumbridge \"General\"");
        snprintf(shop.special, sizeof(shop.special), "%s", "General store");
        Editor_ShopOwnerAdd(&shop, "shop_keeper_lumbridge");
        shop.op = 1;
        Editor_ShopStockAdd(&shop, "pot", 5, 100);
        Editor_ShopStockAdd(&shop, "bread", 10, 50);
        rs2_length = Editor_ShopEmitRs2(&shop, rs2, sizeof(rs2));
        inv_length = Editor_ShopEmitInv(&shop, inv, sizeof(inv));
        CHECK(strstr(rs2, EDITOR_SHOP_AUTHORED_LINE "\n") != NULL, "parse: an authored shop cites no wiki page");
        CHECK(strstr(rs2, "[opnpc1,shop_keeper_lumbridge] @lumbridge_general_open;\n") != NULL,
            "parse: the op chosen is the trigger's");
        CHECK(strstr(rs2, "~openshop(lumbridge_general, 400, 1300, 30, \"Lumbridge 'General'\");\n") != NULL,
            "parse: ~openshop takes inv, buy, sell, delta and the title with '\"' as '\\''");
        CHECK(strstr(inv, "[lumbridge_general]\nscope=shared\nrestock=yes\nstackall=yes\nallstock=yes\n"
                          "stock1=pot,5,100\nstock2=bread,10,50\n")
                  != NULL,
            "parse: the .inv states the stock in order");
        CHECK(Editor_ShopParse(&parsed, rs2, rs2_length, inv, inv_length, why, sizeof(why)),
            "parse: the builder's pair reads back (%s)", why);
        CHECK(strcmp(parsed.mark, EDITOR_SHOP_MARK) == 0, "parse: the builder's pair keeps the builder's mark");
        CHECK(parsed.op == 1 && parsed.stock_count == 2 && parsed.stock[1].count == 10 && parsed.stock[1].rate == 50
                  && Editor_ShopIsGeneral(&parsed) && !parsed.page_title[0],
            "parse: op, stock and special come back");
        CHECK(Editor_ShopEmitRs2(&parsed, again, sizeof(again)) == rs2_length
                  && memcmp(again, rs2, rs2_length) == 0,
            "parse: and re-emit byte for byte");

        /* Damaged text is refused with the line. */
        {
            char damaged[TEXT_MAX];
            char* at;
            memcpy(damaged, rs2, rs2_length + 1);
            at = strstr(damaged, "[opnpc1,");
            assert(at);
            at[6] = '9';
            CHECK(!Editor_ShopParse(&parsed, damaged, rs2_length, inv, inv_length, why, sizeof(why))
                      && strstr(why, "line 7") != NULL,
                "parse: op 9 is refused at line 7 (%s)", why);
            memcpy(damaged, inv, inv_length + 1);
            at = strstr(damaged, "stock2=");
            assert(at);
            at[5] = '3';
            CHECK(!Editor_ShopParse(&parsed, rs2, rs2_length, damaged, inv_length, why, sizeof(why))
                      && strstr(why, "stock3 where stock2") != NULL,
                "parse: a skipped stock number is refused (%s)", why);
            CHECK(Editor_ShopParse(&parsed, rs2, rs2_length, inv, inv_length - 1, why, sizeof(why)),
                "parse: an .inv without its final newline reads (a hand may save it so) (%s)", why);
            snprintf(damaged, sizeof(damaged), "%s", "// a note\n[opnpc3,x] @y_open;\n");
            CHECK(!Editor_ShopParse(&parsed, damaged, strlen(damaged), inv, inv_length, why, sizeof(why))
                      && strstr(why, "no [label,") != NULL,
                "parse: a file with no open label is not a shop (%s)", why);
        }
    }
}

/* ---- saving over a hand-kept pair ------------------------------------------------ */

/** A pair as the tree keeps it now: the generator's head, then what hands
 *  added since -- a comment, one blank where the generator wrote two, a
 *  quest gate before ~openshop, the inv record's size= and param=, an
 *  allstock=no, the early generator's "Members." owner line. */
static const char k_kept_rs2[] =
    "// First written by tools/gen_shop_scripts.py (2026-08-13); kept by hand.\n"
    "// Lletya Archery Shop\n"
    "// https://oldschool.runescape.wiki/w/Lletya_Archery_Shop\n"
    "// Wiki revision 14991841, scraped 2026-08-13.\n"
    "// Owner: mourning_bow_seller. Members.\n"
    "// A note a hand wrote.\n"
    "\n"
    "[opnpc3,mourning_bow_seller] @lletya_archery_shop_open;\n"
    "\n"
    "[label,lletya_archery_shop_open]\n"
    "if (%varp_x < 1) {\n"
    "    return;\n"
    "}\n"
    "~openshop(lletya_archery_shop_shop, 400, 1300, 30, \"Lletya Archery Shop\");\n";
static const char k_kept_inv[] =
    "// First written by tools/gen_shop_scripts.py (2026-08-13); kept by hand.\n"
    "// Lletya Archery Shop\n"
    "[lletya_archery_shop_shop]\n"
    "size=40\n"
    "param=default\n"
    "scope=shared\n"
    "restock=yes\n"
    "allstock=no\n"
    "stackall=yes\n"
    "stock1=arrow_bronze,100,10\n"
    "stock2=arrow_iron,50,20\n";

static void
test_splice(void)
{
    static struct Editor_Shop shop;
    static struct Editor_Shop again;
    static char rs2[TEXT_MAX];
    static char inv[TEXT_MAX];
    char why[256];
    size_t rs2_length;
    size_t inv_length;

    CHECK(Editor_ShopParse(&shop, k_kept_rs2, sizeof(k_kept_rs2) - 1, k_kept_inv, sizeof(k_kept_inv) - 1, why,
              sizeof(why)),
        "splice: a hand-kept pair reads (%s)", why);
    CHECK(strcmp(shop.key, "lletya_archery_shop") == 0 && strcmp(shop.inv, "lletya_archery_shop_shop") == 0
              && shop.sell == 1300 && shop.buy == 400 && shop.delta == 30 && shop.op == 3,
        "splice: its key, inv and multipliers");
    CHECK(shop.members && !Editor_ShopIsGeneral(&shop) && shop.owner_count == 1 && shop.owners[0].declared
              && shop.stock_count == 2 && strcmp(shop.name, "Lletya Archery Shop") == 0,
        "splice: members, not a general store, one owner, two rows");

    rs2_length = Editor_ShopSpliceRs2(&shop, k_kept_rs2, sizeof(k_kept_rs2) - 1, k_kept_inv, sizeof(k_kept_inv) - 1,
        rs2, sizeof(rs2), why, sizeof(why));
    inv_length = Editor_ShopSpliceInv(&shop, k_kept_rs2, sizeof(k_kept_rs2) - 1, k_kept_inv, sizeof(k_kept_inv) - 1,
        inv, sizeof(inv), why, sizeof(why));
    CHECK(rs2_length == sizeof(k_kept_rs2) - 1 && memcmp(rs2, k_kept_rs2, rs2_length) == 0,
        "splice: nothing changed, the .rs2 comes back byte for byte");
    CHECK(inv_length == sizeof(k_kept_inv) - 1 && memcmp(inv, k_kept_inv, inv_length) == 0,
        "splice: nothing changed, the .inv comes back byte for byte");

    /* An edit: what the player pays, a row's count, one row more, one owner
     * more. Only those lines change; the hand's stay. */
    shop.sell = 1250;
    shop.stock[0].count = 120;
    Editor_ShopStockAdd(&shop, "arrow_steel", 25, 30);
    Editor_ShopOwnerAdd(&shop, "elf_shopkeeper");
    rs2_length = Editor_ShopSpliceRs2(&shop, k_kept_rs2, sizeof(k_kept_rs2) - 1, k_kept_inv, sizeof(k_kept_inv) - 1,
        rs2, sizeof(rs2), why, sizeof(why));
    inv_length = Editor_ShopSpliceInv(&shop, k_kept_rs2, sizeof(k_kept_rs2) - 1, k_kept_inv, sizeof(k_kept_inv) - 1,
        inv, sizeof(inv), why, sizeof(why));
    CHECK(strcmp(rs2,
              "// First written by tools/gen_shop_scripts.py (2026-08-13); kept by hand.\n"
              "// Lletya Archery Shop\n"
              "// https://oldschool.runescape.wiki/w/Lletya_Archery_Shop\n"
              "// Wiki revision 14991841, scraped 2026-08-13.\n"
              "// Owner: mourning_bow_seller, elf_shopkeeper. Members.\n"
              "// A note a hand wrote.\n"
              "\n"
              "[opnpc3,mourning_bow_seller] @lletya_archery_shop_open;\n"
              "[opnpc3,elf_shopkeeper] @lletya_archery_shop_open;\n"
              "\n"
              "[label,lletya_archery_shop_open]\n"
              "if (%varp_x < 1) {\n"
              "    return;\n"
              "}\n"
              "~openshop(lletya_archery_shop_shop, 400, 1250, 30, \"Lletya Archery Shop\");\n")
              == 0,
        "splice: the .rs2 changes the owner line, a trigger more and ~openshop, nothing else:\n%s", rs2);
    CHECK(strcmp(inv,
              "// First written by tools/gen_shop_scripts.py (2026-08-13); kept by hand.\n"
              "// Lletya Archery Shop\n"
              "[lletya_archery_shop_shop]\n"
              "size=40\n"
              "param=default\n"
              "scope=shared\n"
              "restock=yes\n"
              "allstock=no\n"
              "stackall=yes\n"
              "stock1=arrow_bronze,120,10\n"
              "stock2=arrow_iron,50,20\n"
              "stock3=arrow_steel,25,30\n")
              == 0,
        "splice: the .inv changes the stock rows, size=, param= and allstock=no kept:\n%s", inv);
    CHECK(Editor_ShopParse(&again, rs2, rs2_length, inv, inv_length, why, sizeof(why)) && again.sell == 1250
              && again.stock_count == 3 && again.owner_count == 2 && again.owners[1].declared,
        "splice: the saved pair reads back as edited (%s)", why);

    /* An owner taken off: its trigger goes; a general store: allstock=yes
     * in place of allstock=no. */
    shop.owner_count = 1;
    snprintf(shop.special, sizeof(shop.special), "%s", "General store");
    {
        static char before_rs2[TEXT_MAX];
        static char before_inv[TEXT_MAX];
        static char after[TEXT_MAX];
        size_t n;
        memcpy(before_rs2, rs2, sizeof(rs2));
        memcpy(before_inv, inv, sizeof(inv));
        n = Editor_ShopSpliceRs2(&shop, before_rs2, strlen(before_rs2), before_inv, strlen(before_inv), after,
            sizeof(after), why, sizeof(why));
        CHECK(n > 0 && strstr(after, "elf_shopkeeper] @") == NULL && strstr(after, "[opnpc3,mourning_bow_seller]") != NULL
                  && strstr(after, "// Owner: mourning_bow_seller. Members. General store.\n") != NULL,
            "splice: the owner taken off loses its trigger and its name on the owner line:\n%s", after);
        n = Editor_ShopSpliceInv(&shop, before_rs2, strlen(before_rs2), before_inv, strlen(before_inv), after,
            sizeof(after), why, sizeof(why));
        CHECK(n > 0 && strstr(after, "restock=yes\nallstock=yes\nstackall=yes\n") != NULL,
            "splice: a general store says allstock=yes where allstock=no was:\n%s", after);
    }

    /* A hand's "Owners:" line names owners whose triggers are elsewhere. */
    {
        static const char owners[] = "// First written by a tool; kept by hand.\n"
                                     "// Lumbridge General Store\n"
                                     "// Owners: generalshopkeeper1, generalassistant1. F2P. General store.\n"
                                     "\n"
                                     "[label,k_open]\n"
                                     "~openshop(lletya_archery_shop_shop, 400, 1300, 30, \"Lumbridge General Store\");\n";
        CHECK(Editor_ShopParse(&again, owners, sizeof(owners) - 1, k_kept_inv, sizeof(k_kept_inv) - 1, why,
                  sizeof(why))
                  && again.owner_count == 2 && !again.owners[0].declared && !again.owners[1].declared
                  && strcmp(again.owners[1].npc, "generalassistant1") == 0,
            "splice: an \"Owners:\" line names two owners declared elsewhere (%s)", why);
    }

    /* What the builder does not edit is refused with its line. */
    {
        static const char two_opens[] = "[label,k_open]\nif (1 = 1) {\n    ~openshop(a, 1, 2, 3, \"A\");\n}\n"
                                        "~openshop(b, 1, 2, 3, \"A\");\n";
        static const char currency[] = "[label,k_open]\n~openshop_currency(a, 1, 2, 3, \"A\", tokkul);\n";
        CHECK(!Editor_ShopParse(&again, two_opens, sizeof(two_opens) - 1, k_kept_inv, sizeof(k_kept_inv) - 1, why,
                  sizeof(why))
                  && strstr(why, "line 5: a second ~openshop") != NULL,
            "splice: a label that opens two invs is refused at the second (%s)", why);
        CHECK(!Editor_ShopParse(&again, currency, sizeof(currency) - 1, k_kept_inv, sizeof(k_kept_inv) - 1, why,
                  sizeof(why))
                  && strstr(why, "~openshop_currency") != NULL,
            "splice: a shop paid in another currency is refused (%s)", why);
    }
}

/* ---- prices ------------------------------------------------------------------- */

static void
test_prices(void)
{
    struct Editor_Shop shop;

    Editor_ShopInit(&shop, "lumbridge_general");
    Editor_ShopStockAdd(&shop, "pot", 5, 100);
    Editor_ShopStockAdd(&shop, "bread", 10, 50);
    Editor_ShopStockAdd(&shop, "feather", 1000, 10);

    /* Case 1, SHOPS_PLAN section 6: a pot (oc_cost 1) at the Lumbridge
     * multipliers. 1300 * 1 / 1000 = 1.3 -> 1; 400 * 1 / 1000 = 0.4 -> 0. */
    CHECK(Editor_ShopSellsAt(&shop, 0, 1) == 1, "prices: a pot sells for 1 gp (got %d)", Editor_ShopSellsAt(&shop, 0, 1));
    CHECK(Editor_ShopBuysAt(&shop, 0, 1) == 0, "prices: a pot buys for 0 gp (got %d)", Editor_ShopBuysAt(&shop, 0, 1));
    /* Case 2: bread (oc_cost 12). 1300 * 12 / 1000 = 15.6 -> 15;
     * 400 * 12 / 1000 = 4.8 -> 4. Truncated, as scale() truncates. */
    CHECK(Editor_ShopSellsAt(&shop, 1, 12) == 15, "prices: bread sells for 15 gp (got %d)",
        Editor_ShopSellsAt(&shop, 1, 12));
    CHECK(Editor_ShopBuysAt(&shop, 1, 12) == 4, "prices: bread buys for 4 gp (got %d)", Editor_ShopBuysAt(&shop, 1, 12));
    /* The floor of 1 is on the selling side only. */
    CHECK(Editor_ShopSellsAt(&shop, 2, 0) == 1 && Editor_ShopBuysAt(&shop, 2, 0) == 0,
        "prices: a free obj still sells for 1 and buys for 0");
    /* Off baseline: 5 over base at delta 30 is 150 per mille off. */
    CHECK(Editor_ShopValue(1300, 30, 5, 0, 100) == 115, "prices: 1150 per mille of 100 is 115 (got %d)",
        Editor_ShopValue(1300, 30, 5, 0, 100));
    /* The clamp: at most 1000 off, at most 5000 on, never under 100. */
    CHECK(Editor_ShopValue(1300, 30, 100, 0, 1000) == 300, "prices: the move is clamped at 1000 per mille");
    CHECK(Editor_ShopValue(1300, 30, 0, 1000, 1000) == 6300, "prices: and at -5000 per mille");
    CHECK(Editor_ShopValue(400, 30, 100, 0, 1000) == 100, "prices: and the rate never under 100 per mille");
}

/* ---- check ---------------------------------------------------------------------- */

static int
issues_name(
    char (*issues)[EDITOR_SHOP_TEXT_MAX],
    int count,
    const char* fragment)
{
    for( int i = 0; i < count; i++ )
    {
        if( strstr(issues[i], fragment) )
            return 1;
    }
    return 0;
}

static void
test_check(void)
{
    struct Editor_Shop shop;
    char issues[EDITOR_SHOP_ISSUES_MAX][EDITOR_SHOP_TEXT_MAX];
    int count;

    Editor_ShopInit(&shop, "new_shop");
    count = Editor_ShopCheck(&shop, issues, EDITOR_SHOP_ISSUES_MAX);
    CHECK(count == 2 && issues_name(issues, count, "No owner") && issues_name(issues, count, "No stock"),
        "check: a new shop wants an owner and stock (%d issues)", count);

    Editor_ShopOwnerAdd(&shop, "shop_keeper");
    Editor_ShopStockAdd(&shop, "pot", 5, 100);
    CHECK(Editor_ShopCheck(&shop, issues, EDITOR_SHOP_ISSUES_MAX) == 0, "check: then it may be saved");

    Editor_ShopStockAdd(&shop, "pot", 0, 0);
    shop.op = 6;
    shop.buy = 2000;
    count = Editor_ShopCheck(&shop, issues, EDITOR_SHOP_ISSUES_MAX);
    CHECK(issues_name(issues, count, "op6") && issues_name(issues, count, "count 0")
              && issues_name(issues, count, "rate 0") && issues_name(issues, count, "repeats pot")
              && issues_name(issues, count, "sell back for profit"),
        "check: op, count, rate, the repeat and buy over sell each say so (%d issues)", count);
    Editor_ShopStockRemove(&shop, 1);
    CHECK(shop.stock_count == 1 && strcmp(shop.stock[0].obj, "pot") == 0, "check: a row is removed");
    CHECK(!Editor_ShopKeyValid("Bad key") && !Editor_ShopKeyValid("") && Editor_ShopKeyValid("ok_1"),
        "check: keys are [a-z0-9_]");
    CHECK(!Editor_ShopOwnerAdd(&shop, "shop_keeper"), "check: an owner is listed once");
    {
        char rs2[256];
        char inv[256];
        char longest[EDITOR_SHOP_KEY_MAX];
        Editor_ShopDocKeys("torirs", "lumbridge_general", rs2, sizeof(rs2), inv, sizeof(inv));
        CHECK(strcmp(rs2, "rs2:scripts/shop/edited/lumbridge_general/torirs/lumbridge_general.rs2") == 0
                  && strcmp(inv, "rs2:scripts/shop/edited/lumbridge_general/torirs/lumbridge_general.inv") == 0,
            "check: the documents are the builder's own feature, in the world's place (%s, %s)", rs2, inv);
        Editor_ShopDocKeys("osrs243", "lumbridge_general", rs2, sizeof(rs2), inv, sizeof(inv));
        CHECK(strcmp(rs2, "rs2:scripts/shop/edited/lumbridge_general/osrs243/lumbridge_general.rs2") == 0
                  && strcmp(inv, "rs2:scripts/shop/edited/lumbridge_general/osrs243/lumbridge_general.inv") == 0,
            "check: on a labelled revision, in the revision's place (%s)", rs2);
        /* The longest key under the longest root (a world's name of
         * EDITOR_WORLD_NAME_LEN_MAX) is still a document key. */
        char longest_root[EDITOR_WORLD_NAME_LEN_MAX + 1];
        char want[256];
        memset(longest, 'a', sizeof(longest) - 1);
        longest[sizeof(longest) - 1] = '\0';
        memset(longest_root, 'w', sizeof(longest_root) - 1);
        longest_root[sizeof(longest_root) - 1] = '\0';
        CHECK(Editor_ShopKeyValid(longest) && strlen(longest) == 47, "check: the longest key (47) is valid");
        Editor_ShopDocKeys(longest_root, longest, rs2, EDITOR_DOC_KEY_MAX, inv, EDITOR_DOC_KEY_MAX);
        snprintf(want, sizeof(want), "rs2:scripts/shop/edited/%s/%s/%s.rs2", longest, longest_root, longest);
        CHECK(strcmp(rs2, want) == 0 && strlen(inv) < EDITOR_DOC_KEY_MAX,
            "check: and its keys under a 40-character world fit a document key, whole");
    }
}

/* ---- wiki ------------------------------------------------------------------------ */

static void
test_wiki(void)
{
    static const char k_csv[] = "shop_key,item_name,obj_gameval,stock,restock,match_rule,review\r\n"
                                "lumbridge_general_store,Pot,pot_empty,5,10,exact,\r\n"
                                "lumbridge_general_store,\"Skirt (blue, long)\",dwarf_skirt1,2,100,strip-qualifier,variant\r\n"
                                "lumbridge_general_store,Barbarian Assault#Upgrades,,1,0,,\r\n"
                                "varrock_general_store,Pot,pot_empty,3,10,exact,\r\n"
                                "lumbridge_general_store,\"Shears, \"\"good\"\"\",shears,2,100,exact,\r\n";
    struct Editor_ShopStock rows[8];
    int skipped = -1;
    int const count = Editor_ShopWikiStock(k_csv, sizeof(k_csv) - 1, "lumbridge_general_store", rows, 8, &skipped);

    CHECK(count == 2, "wiki: two resolved, reviewed rows (got %d)", count);
    CHECK(skipped == 2, "wiki: the variant and the unresolved line are skipped and counted (got %d)", skipped);
    CHECK(count >= 2 && strcmp(rows[0].obj, "pot_empty") == 0 && rows[0].count == 5 && rows[0].rate == 10
              && strcmp(rows[1].obj, "shears") == 0 && rows[1].count == 2 && rows[1].rate == 100,
        "wiki: the rows in file order, quoted commas and quotes read");
    CHECK(Editor_ShopWikiStock("a,b\n1,2\n", 8, "x", rows, 8, &skipped) == -1, "wiki: a csv without the columns is -1");
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 3 )
    {
        fprintf(stderr, "usage: %s <shop_samples.tsv> <oracle-dir>\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    load_samples(argv[1]);
    test_oracle(argv[2]);
    test_parse(argv[2]);
    test_splice();
    test_prices();
    test_check();
    test_wiki();
    printf("editor_shop_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
