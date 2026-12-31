#include "platform/screenshot.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "miniz.h"
#include <sys/stat.h>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* The folders on the way to it. */
static void
create_folders(char const* path)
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
Screenshot_WritePng(
    char const* path,
    int const* pixels,
    int width,
    int height)
{
    size_t const count = (size_t)width * (size_t)height;
    unsigned char* rgb;
    size_t size = 0;
    void* png;
    FILE* file;
    bool good;

    assert(path);
    assert(pixels);
    assert(count > 0);
    rgb = ToriMem_Alloc(ToriMem_Process(), count * 3);
    assert(rgb);
    for( size_t i = 0; i < count; i++ )
    {
        rgb[i * 3] = (unsigned char)(pixels[i] >> 16);
        rgb[i * 3 + 1] = (unsigned char)(pixels[i] >> 8);
        rgb[i * 3 + 2] = (unsigned char)pixels[i];
    }
    png = tdefl_write_image_to_png_file_in_memory_ex(rgb, width, height, 3, &size, 1, MZ_FALSE);
    ToriMem_Free(ToriMem_Process(), rgb);
    assert(png);
    create_folders(path);
    file = fopen(path, "wb");
    good = file && fwrite(png, 1, size, file) == size;
    if( file )
        good = fclose(file) == 0 && good;
    mz_free(png);
    if( !good )
        TORIRS_ERR("photo: %s: %s\n", path, strerror(errno));
    return good;
}
