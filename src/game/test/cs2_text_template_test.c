/*
 * The text templates a script's text op expands (game/cs2_text_template.h),
 * against what the reference's method10940 (deob Statics.java 7274-7600 and
 * the methods it calls) writes for the same strings.
 *
 *   make -C src test-cs2-text-template
 */
#include "game/cs2_text_template.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

static void
check(
    char const* in,
    int pronoun,
    char const* want)
{
    struct CS2TextTemplate_Buf buf = { 0 };
    size_t const n = CS2TextTemplate_Expand(in, strlen(in), pronoun, "Zezima", &buf);
    if( n != strlen(want) || strcmp(buf.text, want) != 0 )
    {
        printf("FAIL: \"%s\" -> \"%s\", want \"%s\"\n", in, buf.text, want);
        g_failures++;
    }
    else
        printf("  ok: \"%s\" -> \"%s\"\n", in, want);
    CS2TextTemplate_BufFree(&buf);
}

int
main(void)
{
    ToriMem_Init();

    /* The quest list's two lines (scripts 5995 and its Quest Points twin). */
    check("<int_0=0><int_1=223>Completed: <int_0:spacer>/<int_1:spacer>", 2, "Completed: 0/223");
    check("<int_0=12345><int_1=1234567>Quest Points: <int_0:spacer>/<int_1:spacer>", 2,
        "Quest Points: 12,345/1,234,567");

    /* No tag, the font's own markup, and a tag nobody knows: as written. */
    check("Plain text", 2, "Plain text");
    check("<col=ff0000>Red</col><br><u=ffffff>x</u><str>y</str><img=3>", 2,
        "<col=ff0000>Red</col><br><u=ffffff>x</u><str>y</str><img=3>");
    check("<foo>bar<trans=50>", 2, "<foo>bar<trans=50>");
    check("a\\<int_0>b", 2, "a\\<int_0>b");
    check("abc<int_0=1", 2, "abc");

    /* int: unset, and every format the reference has but time_. */
    check("<int_9>|<int_9:spacer>", 2, "-1|-1");
    check("<int_0=-1234567><int_0:spacer>", 2, "-1,234,567");
    check("<int_0=1234><int_0:decimal_2>", 2, "12.34");
    check("<int_0=1200><int_0:decimal_2>|<int_0:decimal_2_z>", 2, "12|12.00");
    check("<int_0=5><int_0:decimal_2>", 2, "0.05");
    check("<int_0=-1234567><int_0:spacer_1>", 2, "-123,456.7");
    check("<int_0=7><int_0:zeropad_3>|<int_1=-7><int_1:zeropad_3>", 2, "007|-7");
    check("<int_0=50><int_0:percent>|<int_1=125><int_1:percent_1>", 2, "50%|12.5%");
    check("<int_0=1234567><int_0:scale_3_1>", 2, "1.2M");
    check("<int_0=999><int_0:scale_3>|<int_1=1000><int_1:scale_3>", 2, "999|1K");
    check("<int_0=0><int_0:date>|<int_1=8780><int_1:date>|<int_2=-1><int_2:date>", 2,
        "27-Feb-2002|13-Mar-2026|-");
    check("<int_0=12><int_0:SPACER>|<int_0:nosuch>", 2, "12|12");
    check("<int_0=x><int_0>|<int_1=pronoun><int_1>", 1, "0|1");

    /* long: set, written plain, and written in the int formats (rev 243's
     * ry.av hands a long_ tag's format to xn.at, as it does an int_ tag's). */
    check("<long_0=12345678901><long_0>|<long_0:spacer>|<long_1>", 2, "12345678901|12,345,678,901|-1");
    check("<long_0=322000000><long_0:spacer>|<long_1=-92422><long_1:spacer>", 2, "322,000,000|-92,422");

    /* bool: 1, 0, null. */
    check("<bool_a=1><bool_b=0><bool_c=5><bool_a><bool_b><bool_c><bool_d>", 2, "10-1-1");

    /* str: set (quotes off), written, cased around tags and @col@ codes, and
     * str_name the player's. */
    check("<str_a=\"Hello @red@World <col=ff>x</col>\"><str_a:upper>", 2, "HELLO @red@WORLD <col=ff>X</col>");
    check("<str_name>|<str_name:lower>|<str_none>|", 2, "Zezima|zezima||");

    /* switch: by int, bool and pronoun; out of range is the last. */
    check("<int_0=1><switch,int_0,zero,one,two>|<int_1=7><switch,int_1,zero,one,two>", 2, "one|two");
    check("<bool_m=1><switch,bool_m,no,yes>|<switch,bool_x,no,yes,unset>", 2, "yes|unset");
    check("<switch,pronoun,he,she,they>", 1, "she");
    check("<int_0=0><switch,int_0,a\\,b,c>", 2, "a,b");

    /* cond: int against a number or an int, bools, a str; the side chosen is
     * itself expanded. */
    check("<int_0=5><cond,int_0>=5,yes,no>|<int_1=4><cond,int_1>=5,yes,no>", 2, "yes|no");
    check("<int_0=3><int_1=3><cond,int_0=int_1,same,differ>", 2, "same");
    check("<bool_m=1><cond,bool_m,<int_1=3>y<int_1>,n>", 2, "y3");
    check("<cond,!bool_x,a,b>|<bool_y=0><cond,!bool_y,a,b>", 2, "b|a");
    check("<bool_p=1><bool_q=1><cond,bool_p=bool_q,eq,ne>", 2, "eq");
    check("<str_q=abc><cond,str_q,has,none>|<cond,str_r,has,none>", 2, "has|none");
    check("<cond,int_0,only>", 2, "");

    /* text_pronoun: the pronoun's alternative, none for one out of range. */
    check("<text_pronoun(he,she,they)>|<text_pronoun(a,b)>", 0, "he|a");
    check("<text_pronoun(he,she,they)>", -1, "");

    printf(g_failures ? "FAILED: %d\n" : "PASS\n", g_failures);
    ToriMem_Shutdown();
    return g_failures ? 1 : 0;
}
