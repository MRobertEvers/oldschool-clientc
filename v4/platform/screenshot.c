#include "platform/screenshot.h"

#include "mem/torirs_mem.h"
#include "miniz.h"

#include <assert.h>
#include <stddef.h>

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
    good = Screenshot_SaveFile(path, png, (int)size);
    mz_free(png);
    return good;
}
