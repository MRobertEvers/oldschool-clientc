#ifndef V4_REVISION_TEXT_MARKUP_H
#define V4_REVISION_TEXT_MARKUP_H

/*
 * The fonts read two sorts of markup in a text: "@red@", which is of 2004, and "<col=ff0000>",
 * which came later. For a client of 2004 `<` is a letter: "< To Lift". So its texts are escaped
 * when they come in, from the cache, the server or the keyboard, and drawn like any other
 * afterwards.
 *
 * Texts of interfaces and menus have "@red@" markup. What is said or typed has none, and the
 * server's own lines in the chat neither: whoever says "@red@hello" is seen to say just that.
 *
 * A text that does not fit into `size` is cut.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* The size that is enough for any text of so many characters. */
#define TEXT_MARKUP_ESCAPED_SIZE(letters) ((letters) * 4 + 1)

static inline void
TextMarkup_EscapeText(
    char const* text,
    bool keeps_at_tags,
    char* escaped,
    size_t size)
{
    size_t length = 0;

    assert(text);
    assert(escaped);
    assert(size > 0);
    for( ; *text; text++ )
    {
        char const letter[2] = { *text };
        char const* const piece = *text == '<'                     ? "<lt>"
                                  : *text == '@' && !keeps_at_tags ? "<at>"
                                                                   : letter;
        size_t const more = strlen(piece);

        if( length + more >= size )
            break;
        memcpy(escaped + length, piece, more);
        length += more;
    }
    escaped[length] = '\0';
}

/* No markup in `text` at all. */
static inline void
TextMarkup_EscapeAll(
    char const* text,
    char* escaped,
    size_t size)
{
    TextMarkup_EscapeText(text, false, escaped, size);
}

/* "@red@" stays markup. */
static inline void
TextMarkup_EscapeAngleBrackets(
    char const* text,
    char* escaped,
    size_t size)
{
    TextMarkup_EscapeText(text, true, escaped, size);
}

#endif
