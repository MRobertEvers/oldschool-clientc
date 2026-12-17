/*
 * The path rule of the editor wire's read-only file access
 * (torirs_maped_files.h). Compiled into torirs_maped.c (the wire half,
 * torirs_maped_files_wire.c, beside it) and linked alone by its unit test.
 */

#include "torirs_maped_files.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#endif

int
ToriRSMapEd_FilesRelOk(const char* rel)
{
    const char* name;

    assert(rel);
    if( !rel[0] )
        return 1; /* the root itself */
    /* Absolute (POSIX or Windows), a drive letter, a backslash anywhere:
     * none is a name under the root. */
    if( rel[0] == '/' || strchr(rel, '\\') || strchr(rel, ':') )
        return 0;
    for( name = rel; *name; )
    {
        const char* end = strchr(name, '/');
        size_t const length = end ? (size_t)(end - name) : strlen(name);
        if( length == 0 )
            return 0; /* "a//b", a trailing '/' */
        if( (length == 1 && name[0] == '.') || (length == 2 && name[0] == '.' && name[1] == '.') )
            return 0;
        name += length;
        if( *name == '/' )
        {
            name++;
            if( !*name )
                return 0; /* a trailing '/' names nothing */
        }
    }
    return 1;
}

/** The path with every link followed, or 0 when it does not exist. */
static int
files_final(
    const char* path,
    char* out,
    size_t out_size)
{
#ifdef _WIN32
    /* realpath has no Windows twin that follows a junction: the final path
     * of the opened file or folder does. */
    HANDLE handle = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD got;
    if( handle == INVALID_HANDLE_VALUE )
        return 0;
    got = GetFinalPathNameByHandleA(handle, out, (DWORD)out_size, FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if( got == 0 || got >= out_size )
        return 0;
    for( char* at = out; *at; at++ )
        if( *at == '\\' )
            *at = '/';
    return 1;
#else
    char* resolved = realpath(path, NULL);
    if( !resolved )
        return 0;
    if( strlen(resolved) >= out_size )
    {
        free(resolved);
        return 0;
    }
    snprintf(out, out_size, "%s", resolved);
    free(resolved);
    return 1;
#endif
}

static int
files_prefix(
    const char* root,
    const char* path)
{
    size_t const n = strlen(root);
#ifdef _WIN32
    if( _strnicmp(root, path, n) != 0 )
        return 0;
#else
    if( strncmp(root, path, n) != 0 )
        return 0;
#endif
    return path[n] == '\0' || path[n] == '/' || (n > 0 && root[n - 1] == '/');
}

int
ToriRSMapEd_FilesResolve(
    const char* content_root,
    const char* rel,
    int must_exist,
    char* out,
    size_t out_size,
    char* why,
    size_t why_size)
{
    char joined[2048];
    char root_final[2048];
    struct stat info;

    assert(content_root);
    assert(rel);
    assert(out);
    assert(why);
    out[0] = '\0';
    why[0] = '\0';
    if( !ToriRSMapEd_FilesRelOk(rel) )
    {
        snprintf(why, why_size, "not a path under the content root (absolute, a drive, '..', '.' or '\\')");
        return 0;
    }
    if( (size_t)snprintf(joined, sizeof(joined), "%s%s%s", content_root, rel[0] ? "/" : "", rel) >= sizeof(joined) )
    {
        snprintf(why, why_size, "the path is too long");
        return 0;
    }
    if( stat(joined, &info) != 0 )
    {
        snprintf(why, why_size, "no such file or folder");
        return must_exist ? -1 : 1;
    }
    if( !files_final(content_root, root_final, sizeof(root_final)) || !files_final(joined, out, out_size) )
    {
        snprintf(why, why_size, "the path could not be resolved");
        return 0;
    }
    /* A link (or junction) that leads out of the tree is refused, however
     * well-formed the name was. */
    if( !files_prefix(root_final, out) )
    {
        snprintf(why, why_size, "it leads outside the content root");
        out[0] = '\0';
        return 0;
    }
    return 1;
}
