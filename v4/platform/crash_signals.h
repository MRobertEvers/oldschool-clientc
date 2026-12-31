#ifndef V4_PLATFORM_CRASH_SIGNALS_H
#define V4_PLATFORM_CRASH_SIGNALS_H

/* What this system calls when the program fails: signals (crash_signals.c), or Windows' exceptions
 * (win32/crash_exceptions_win32.c). */
#include <stddef.h>

/* From now on a crash writes into `text`: which one it is, the end of `log` (what was printed in
 * this frame) and where it was. Then the program ends as it would have. `text` and `log` stay where
 * they are until CrashSignals_RemoveHandlers. */
void
CrashSignals_InstallHandlers(
    char* text,
    size_t size,
    char const* log,
    size_t log_size);
void
CrashSignals_RemoveHandlers(void);

#endif
