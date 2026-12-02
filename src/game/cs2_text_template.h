#ifndef CS2_TEXT_TEMPLATE_H
#define CS2_TEXT_TEMPLATE_H

/*
 * The text templates a client script writes into a string it hands a text op:
 * `<int_0=12><int_1=223>Completed: <int_0:spacer>/<int_1:spacer>` is how the
 * quest list states "Completed: 12/223" (script 5995). The reference expands
 * them inside the op, before the text is stored (deob Statics.java 4420-4446,
 * method10030, called by cc/if_settext 40806, cc/if_input_setplaceholdertext
 * 41074, cc/if_setop 43087, cc/if_setopbase 43126, cc/if_settargetverb 43134,
 * cc/if_setsubop 43198, mes 47696, paraheight 54365 and parawidth 54378).
 *
 * Every tag between `<` and its matching `>` (neither escaped by a backslash)
 * is one of (Statics.java 7274-7600, method10940):
 *   - a font markup tag (col=, /col, u=, u, /u, shad=, shad, /shad, str=, str,
 *     /str, br, lt, gt, img=, at; class6.java 155-188): kept as written;
 *   - int_<k>=<v> / int_<k>[:<format>] (27219-27443): an int variable, set
 *     or written in a format: spacer, percent, date, spacer_, decimal_,
 *     scale_, percent_, zeropad_ (and time_, which this does not model: it is
 *     written as the plain number, as an unknown format is);
 *   - long_<k>=<v> / long_<k>: a long variable, written plain;
 *   - str_<k>=<v> / str_<k>[:lower|:upper]; str_name is the player's name;
 *   - bool_<k>=<0|1> / bool_<k>: written 1, 0, or -1 when unset;
 *   - switch,<selector>,<a>,<b>,...: the alternative the selector (an int, a
 *     bool, or `pronoun`) picks, the last one out of range, itself expanded;
 *   - cond,<test>,<then>,<else>: the test on bools, a str, or an int against
 *     an int or a number, then the chosen side, itself expanded;
 *   - text_pronoun(<a>,<b>,<c>): the alternative the pronoun picks;
 *   - anything else: kept as written, `<` and `>` included.
 * The variables live for one expansion (method10030 clears them after).
 */

#include <stddef.h>

struct CS2TextTemplate_Buf
{
    char* text; /* NUL-terminated after an expansion */
    size_t len;
    size_t cap;
};

/* True when `text` holds a `<` the expansion would read: without one the
 * reference hands the string back unchanged, and so may the caller. */
int
CS2TextTemplate_HasTag(
    char const* text,
    size_t len);

/* Expands `text` (len bytes, CP-1252, need not be NUL-terminated) into `out`,
 * replacing what it held; returns the length. `pronoun` is the local
 * player's (the reference's method1936: 2 with no appearance); `player_name`
 * answers str_name. */
size_t
CS2TextTemplate_Expand(
    char const* text,
    size_t len,
    int pronoun,
    char const* player_name,
    struct CS2TextTemplate_Buf* out);

void
CS2TextTemplate_BufFree(struct CS2TextTemplate_Buf* buf);

#endif
