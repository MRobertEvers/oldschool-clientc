#ifndef V4_PLATFORM_CRASH_TEXT_H
#define V4_PLATFORM_CRASH_TEXT_H

/* Writes text into memory that is there already: for the moment in which a program dies, when
 * nothing may allocate or print any more. What finds no room is left out. */
#include <stddef.h>
#include <stdint.h>

struct CrashText
{
    char* to;
    size_t at;
    size_t size;
};

/* Up to `length` bytes, or up to a 0. */
void
CrashText_AppendBytes(
    struct CrashText* w,
    char const* text,
    size_t length);
void
CrashText_AppendText(
    struct CrashText* w,
    char const* text);
void
CrashText_AppendHex(
    struct CrashText* w,
    uintptr_t value);
/* The end of what was printed: `log` has a 0 behind it, or is full. */
void
CrashText_AppendLogEnd(
    struct CrashText* w,
    char const* log,
    size_t size);

#endif
