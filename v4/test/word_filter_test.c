/*
 * The word filter of 2004: `make -C v4 test-word_filter`. Its lists here are made up and harmless,
 * in the cache's own format. What each line has to become was written by the original clients
 * (WordFilter.java of 225, 245.2, 254 and 289) from these same lists.
 */
#include "chat/word_filter.h"
#include "mem/torirs_mem.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* A number of records in four bytes; then each: its length, its letters, and what belongs to it. */
static char const k_bad_words[] = "\0\0\0\6"
                                  "\4"
                                  "darn"
                                  "\0"
                                  "\4"
                                  "heck"
                                  "\2\3\5\3\33" /* harmless between c and e, and c and a space */
                                  "\4"
                                  "bidg"
                                  "\0"
                                  "\4"
                                  "noob"
                                  "\0"
                                  "\4"
                                  "woop"
                                  "\0"
                                  "\3"
                                  "faq"
                                  "\0";
static char const k_domains[] = "\0\0\0\2"
                                "\7"
                                "example"
                                "\6"
                                "mybank";
static char const k_tlds[] = "\0\0\0\3"
                             "\1\3"
                             "com"
                             "\2\3"
                             "net"
                             "\3\2"
                             "is";
/* "da", "rn", "hec", "rna", "dar", "the": as numbers, in order */
static char const k_word_prefixes[] = "\0\0\0\6"
                                      "\0\52\2\46\7\312\21\262\35\170\145\262";

static struct WordFilterFiles
make_files(void)
{
    return (struct WordFilterFiles){
        .bad_words = { k_bad_words,     sizeof(k_bad_words) - 1     },
        .domains = { k_domains,       sizeof(k_domains) - 1       },
        .tlds = { k_tlds,          sizeof(k_tlds) - 1          },
        .word_prefixes = { k_word_prefixes, sizeof(k_word_prefixes) - 1 },
    };
}

static void
check_line(
    struct WordFilter const* filter,
    char const* text,
    char const* censored)
{
    char line[128];

    snprintf(line, sizeof(line), "%s", text);
    WordFilter_CensorText(filter, line);
    if( strcmp(line, censored) != 0 )
        printf("\"%s\" became \"%s\"\n", text, line);
    CHECK(strcmp(line, censored) == 0);
}

static void
test_all_revisions(void)
{
    static char const* const k_lines[][2] = {
        { "Darn it, you DARN fool",                    "**** it, you **** fool"             },
        { "d4rn d a r n d.a.r.n ddaarrnn",             "**** ******* ******* ********"      },
        { "What the heck? Check the checkers",         "What the ****? Check the checkers"  },
        { "darning HELLO heLLO World",                 "****ing HELLO hello World"          },
        { "darn12 d4rn123 12darn 4darn4",              "***************************4"       },
        { "Visit www.example.com now",                 "Visit www.*********** now"          },
        { "visit www dot example dot net slash index",
         "visit www dot ***************************"                                        },
        { "It is net. It is.",                         "It is net. It is."                  },
        { "example@mybank.com",                        "*******@**********"                 },
        { "10.0.0.1 or 10 0 0 1 or 10.0.0.300",        "******** or ******** or 10.0.0.300" },
        { "   two   spaces  ",                         "two spaces"                         },
        { "",                                          ""                                   },
    };

    for( int revision = WORD_FILTER_REV_225; revision <= WORD_FILTER_REV_289; revision++ )
    {
        struct WordFilterFiles const files = make_files();
        struct WordFilter* const filter = WordFilter_New(&files, revision);

        CHECK(filter);
        for( size_t i = 0; i < sizeof(k_lines) / sizeof(k_lines[0]); i++ )
            check_line(filter, k_lines[i][0], k_lines[i][1]);
        WordFilter_Free(filter);
    }
    printf("ok   words, web addresses, IP addresses, capitals and spaces\n");
}

static void
test_what_differs(void)
{
    static struct
    {
        char const* text;
        char const* censored[4];
    } const k_lines[] = {
        { "heck noob faq woops cook",
         { "**** **** *** ****s cook",
            "**** **** *** woops cook",
            "**** **** faq woops cook",
            "**** noob faq woops cook" }                                 },
        { "bidq",                     { "bidq", "****", "****", "****" } }, /* q for g */
        { "6!d6",                     { "6!d6", "****", "****", "****" } }, /* as digits */
        { "61d6",                     { "61d6", "****", "****", "61d6" } },
    };

    for( int revision = WORD_FILTER_REV_225; revision <= WORD_FILTER_REV_289; revision++ )
    {
        struct WordFilterFiles const files = make_files();
        struct WordFilter* const filter = WordFilter_New(&files, revision);

        for( size_t i = 0; i < sizeof(k_lines) / sizeof(k_lines[0]); i++ )
            check_line(filter, k_lines[i].text, k_lines[i].censored[revision]);
        WordFilter_Free(filter);
    }
    printf("ok   the four revisions, where they differ\n");
}

static void
test_truncated_file(void)
{
    struct WordFilterFiles files = make_files();

    files.bad_words.size -= 3;
    CHECK(!WordFilter_New(&files, WORD_FILTER_REV_289));
    files = make_files();
    files.word_prefixes.size = 2;
    CHECK(!WordFilter_New(&files, WORD_FILTER_REV_289));
    printf("ok   a truncated file\n");
}

int
main(void)
{
    ToriMem_Init();
    test_all_revisions();
    test_what_differs();
    test_truncated_file();
    ToriMem_Shutdown();
    printf("word_filter: PASS\n");
    return 0;
}
