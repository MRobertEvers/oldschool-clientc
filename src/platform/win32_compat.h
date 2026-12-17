/*
 * win32_compat.h -- tiny POSIX shims for the native Windows (win32/GDI) build.
 *
 * Force-included by the win32 build (-include). Provides the handful of POSIX
 * conveniences the embedded rev-230 server reaches for that MinGW's headers
 * don't. Guarded to _WIN32 so it is inert on the SDL/native and web builds.
 *
 * NOTE: this covers only what a header can. dirent's d_type (torirs_server_content.c)
 * and BSD sockets (torirs_server_ws.c) need in-file #ifdef _WIN32 branches -- a header
 * cannot add a struct member or swap a socket API.
 */
#ifndef SRC_PLATFORM_WIN32_COMPAT_H
#define SRC_PLATFORM_WIN32_COMPAT_H

#if defined(_WIN32)
/* rand_s is declared only when _CRT_RAND_S precedes the first <stdlib.h>.
 * This header is force-included, so it is always that first include, and a
 * file's own #define _CRT_RAND_S (torirs_server_auth.c) arrives too late. */
#ifndef _CRT_RAND_S
#define _CRT_RAND_S
#endif
#include <stdlib.h>
#include <assert.h>
#include <string.h>

/* XP's system msvcrt.dll exports _putenv, but not the Vista-era _putenv_s.
 * Keep the successful assignment allocation alive: that is safe for both
 * CRTs which copy the string and putenv implementations which retain it. */
static __inline int
torirs_win32_putenv(const char* name, const char* value)
{
    size_t name_len;
    size_t value_len;
    char* assignment;
    int result;

    assert(name);
    if( !name[0] || strchr(name, '=') )
        return -1;
    assert(value);

    name_len = strlen(name);
    value_len = strlen(value);
    if( name_len > (size_t)-1 - value_len - 2u )
        return -1;

    /* torimem-bare: the string goes to the CRT's _putenv, which may keep it */
    assignment = (char*)malloc(name_len + value_len + 2u);
    assert(assignment);

    memcpy(assignment, name, name_len);
    assignment[name_len] = '=';
    memcpy(assignment + name_len + 1u, value, value_len + 1u);

    result = _putenv(assignment);
    if( result != 0 )
        free(assignment); /* torimem-bare: the _putenv string above, refused */
    return result == 0 ? 0 : -1;
}

/* POSIX setenv over XP's CRT. overwrite is honoured: when 0 and the
 * name already exists, leave it. Returns 0 on success, -1 on error. */
static __inline int
setenv(const char* name, const char* value, int overwrite)
{
    assert(name);
    assert(value);
    if( !overwrite )
    {
        const char* existing = getenv(name);
        if( existing )
            return 0;
    }
    return torirs_win32_putenv(name, value);
}

static __inline int
unsetenv(const char* name)
{
    return torirs_win32_putenv(name, "");
}

/* POSIX gmtime_r. MinGW's <time.h> declares it only under
 * _POSIX_THREAD_SAFE_FUNCTIONS (which _POSIX_C_SOURCE turns on); otherwise
 * msvcrt's gmtime_s, with its arguments the other way round, is the one
 * spelling (io_server.c's telemetry file names). */
#include <time.h>
#ifndef _POSIX_THREAD_SAFE_FUNCTIONS
static __inline struct tm*
gmtime_r(const time_t* t, struct tm* out)
{
    return gmtime_s(out, t) == 0 ? out : NULL;
}
/* And localtime_r, the same way (website_site.c's dates): without it the
 * website server, and so `make web`'s `servers` prerequisite, does not
 * compile on Windows. */
static __inline struct tm*
localtime_r(const time_t* t, struct tm* out)
{
    return localtime_s(out, t) == 0 ? out : NULL;
}
#endif

/* POSIX mkdir(path, mode). The CRT's takes the path alone; the mode has no
 * Windows meaning. Variadic so a one-argument call (Windows-only code) works
 * too, and defined after <io.h> and <direct.h> have declared the CRT's, which
 * a function-like macro would otherwise rewrite. */
#include <direct.h>
#include <io.h>
#define mkdir(path, ...) _mkdir(path)
#endif /* _WIN32 */

#endif /* SRC_PLATFORM_WIN32_COMPAT_H */
