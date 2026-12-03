/*
 * TORIRS_SHARED_GLOBAL: a global DEFINED in a header, so every unit that
 * includes the header may define it and the program keeps one.
 *
 * ELF, Mach-O and wasm spell that `weak`. MinGW does not keep that promise:
 * a weak definition there is an alias named after the unit's first global
 * symbol, so units with no other global (a renderer's unit on a lane
 * without that renderer, main_web.c on Windows) collide and an OPT=0 win64
 * link fails, and a weak _Thread_local (g_long_frame) ran a LONG_FRAME=1
 * debug client into an access violation in its first task step (measured,
 * Windows 11, 2026-12-02). `selectany` is the PE spelling of "one of these,
 * any of them": a COMDAT, for initialized data only -- so every definition
 * through this macro carries an initializer.
 */
#ifndef TORIRS_PERF_SHARED_GLOBAL_H
#define TORIRS_PERF_SHARED_GLOBAL_H

#if defined(_WIN32)
#define TORIRS_SHARED_GLOBAL __attribute__((selectany))
#else
#define TORIRS_SHARED_GLOBAL __attribute__((weak))
#endif

#endif
