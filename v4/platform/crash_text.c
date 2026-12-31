#include "platform/crash_text.h"

#include <string.h>

enum
{
    MAX_LOG_CHARS = 1500
};

void
CrashText_AppendBytes(
    struct CrashText* w,
    char const* text,
    size_t length)
{
    for( size_t i = 0; i < length && text[i] && w->at + 1 < w->size; i++ )
        w->to[w->at++] = text[i];
}

void
CrashText_AppendText(
    struct CrashText* w,
    char const* text)
{
    CrashText_AppendBytes(w, text, strlen(text));
}

void
CrashText_AppendHex(
    struct CrashText* w,
    uintptr_t value)
{
    char digits[2 * sizeof(value)];
    size_t count = 0;

    do
        digits[count++] = "0123456789abcdef"[value & 15];
    while( value >>= 4 );
    CrashText_AppendText(w, "0x");
    while( count > 0 )
        CrashText_AppendBytes(w, &digits[--count], 1);
}

void
CrashText_AppendLogEnd(
    struct CrashText* w,
    char const* log,
    size_t size)
{
    size_t length = 0;

    while( length < size && log[length] )
        length++;
    CrashText_AppendBytes(
        w, log + (length > MAX_LOG_CHARS ? length - MAX_LOG_CHARS : 0), MAX_LOG_CHARS);
}
