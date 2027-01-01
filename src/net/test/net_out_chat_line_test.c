/*
 * MESSAGE_PUBLIC as the chat box's own line makes it (net_out_chat_line): the
 * names of a colour and an effect before the text become the packet's numbers
 * (deob Statics.method13580). Every row is read back out of the encoded bytes.
 *
 * Run: make -C src test-net-out-chat-line
 */
#include "mem/torirs_mem.h"
#include "net/isaac.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct Row
{
    char const* typed;
    int colour;
    int effect;
    char const* pattern; /* its bytes, as many as colour - 12 */
    char const* said;
};

static struct Row const g_rows[] = {
    { "Hello there",               0,  0, "",                                 "Hello there"           },
    { "wave:Hello there",          0,  1, "",                                 "Hello there"           },
    { "wave2:Hello there",         0,  2, "",                                 "Hello there"           },
    { "shake:Hello there",         0,  3, "",                                 "Hello there"           },
    { "scroll:Hello there",        0,  4, "",                                 "Hello there"           },
    { "slide:Hello there",         0,  5, "",                                 "Hello there"           },
    { "yellow:Good day",           0,  0, "",                                 "Good day"              },
    { "red:Good day",              1,  0, "",                                 "Good day"              },
    { "green:Good day",            2,  0, "",                                 "Good day"              },
    { "cyan:Good day",             3,  0, "",                                 "Good day"              },
    { "purple:Good day",           4,  0, "",                                 "Good day"              },
    { "white:Good day",            5,  0, "",                                 "Good day"              },
    { "flash1:Good day",           6,  0, "",                                 "Good day"              },
    { "flash2:Good day",           7,  0, "",                                 "Good day"              },
    { "flash3:Good day",           8,  0, "",                                 "Good day"              },
    { "glow1:Good day",            9,  0, "",                                 "Good day"              },
    { "glow2:Good day",            10, 0, "",                                 "Good day"              },
    { "glow3:Good day",            11, 0, "",                                 "Good day"              },
    { "rainbow:Good day",          12, 0, "",                                 "Good day"              },
    { "pattern1:Good day",         13, 0, "\x01",                             "Good day"              },
    { "pattern09aZ:Good day",      16, 0, "\x00\x09\x0a\x23",                 "Good day"              },
    { "Pattern12345678:wave:Good", 20, 1, "\x01\x02\x03\x04\x05\x06\x07\x08", "Good"                  },
    { "Green:WAVE:Good day",       2,  1, "",                                 "Good day"              },
    /* In this order alone, and each once. */
    { "wave:green:Good day",       0,  1, "",                                 "green:Good day"        },
    { "red:green:Good day",        1,  0, "",                                 "green:Good day"        },
    /* None of them: as it was typed. */
    { "hello: you",                0,  0, "",                                 "hello: you"            },
    { "wave hello",                0,  0, "",                                 "wave hello"            },
    { "pattern:Good",              0,  0, "",                                 "pattern:Good"          },
    { "pattern123456789:Good",     0,  0, "",                                 "pattern123456789:Good" },
    { "pattern1!:Good",            0,  0, "",                                 "pattern1!:Good"        },
    { "pattern12",                 0,  0, "",                                 "pattern12"             },
    { "say wave:Good",             0,  0, "",                                 "say wave:Good"         },
};

static int g_failures;

static void
check_row(
    struct GameProtoRevTable const* rev,
    struct Isaac* random,
    struct Row const* row,
    int chat_type)
{
    uint8_t packet[256] = { 0 };
    int const size =
        net_out_chat_line(rev, random, packet, (int)sizeof(packet), row->typed, chat_type);
    int const patterns = row->colour > 12 ? row->colour - 12 : 0;
    /* opcode, a byte of length, type, colour, effect, pattern, text */
    uint8_t const* const body = packet + 2;
    char* said = NULL;

    if( size > 5 + patterns )
        said = rev->chat_unpack(body + 3 + patterns, size - 5 - patterns);
    if( packet[1] != size - 2 || body[0] != chat_type || body[1] != row->colour ||
        body[2] != row->effect || memcmp(body + 3, row->pattern, (size_t)patterns) != 0 || !said ||
        strcmp(said, row->said) != 0 )
    {
        printf(
            "FAIL %s \"%s\": type %d colour %d effect %d \"%s\"\n",
            rev->name,
            row->typed,
            body[0],
            body[1],
            body[2],
            said ? said : "(no text)");
        g_failures++;
    }
    ToriMem_Free(ToriMem_Net(), said);
}

int
main(void)
{
    struct GameProtoRevTable const* const revs[] = { GameProtoRev_OSRS239(),
                                                     GameProtoRev_Osrs(243) };
    struct Isaac* random;
    int const rows = (int)(sizeof(g_rows) / sizeof(g_rows[0]));

    ToriMem_Init();
    random = isaac_new(NULL, 0);
    for( int r = 0; r < 2; r++ )
    {
        for( int i = 0; i < rows; i++ )
            check_row(revs[r], random, &g_rows[i], 0);
        /* The friends chat's type goes on too, and its slash stays. */
        check_row(revs[r], random, &(struct Row){ "/sup fellas", 0, 0, "", "/sup fellas" }, 2);
    }
    isaac_free(random);
    if( g_failures )
        return 1;
    printf("net-out-chat-line: %d lines, 239 and 243: passed\n", rows + 1);
    return 0;
}
