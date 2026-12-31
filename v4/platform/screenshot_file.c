/* Where a screenshot is kept: in a folder. */
#include "log/torirs_log.h"
#include "platform/screenshot.h"
#include <sys/stat.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* The folders on the way to it. */
static void
make_folders(char const* path)
{
    char part[512];

    snprintf(part, sizeof(part), "%s", path);
    for( char* at = strchr(part + 1, '/'); at; at = strchr(at + 1, '/') )
    {
        *at = '\0';
        (void)mkdir(part, 0755); /* it may be there */
        *at = '/';
    }
}

bool
Screenshot_SaveFile(
    char const* path,
    void const* png,
    int size)
{
    FILE* file;
    bool good;

    make_folders(path);
    file = fopen(path, "wb");
    good = file && fwrite(png, 1, (size_t)size, file) == (size_t)size;
    if( file )
        good = fclose(file) == 0 && good;
    if( !good )
        TORIRS_ERR("screenshot: %s: %s\n", path, strerror(errno));
    return good;
}
