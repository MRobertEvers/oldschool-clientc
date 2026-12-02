#include "mem/torirs_mem.h"
#include "engine/png_decode.h"
#include <assert.h>

#include "miniz.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Minimal PNG reader, for the world map's ground images (cache table 20): the
 * only PNGs in any cache this client reads, all 64x64 8-bit truecolour.
 *
 * Deliberately narrow — bit depth 8, colour type 2 or 6, no interlace, no
 * palette, no 16-bit. Anything else is refused rather than half-read. miniz is
 * already linked for the cache's gzip/zlib containers, so IDAT costs no new
 * dependency; what is left is the chunk walk and the five row filters.
 */

static uint32_t
png_read_u32(const uint8_t* data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) |
           (uint32_t)data[3];
}

static int
png_paeth(int left, int up, int up_left)
{
    int estimate = left + up - up_left;
    int distance_left = abs(estimate - left);
    int distance_up = abs(estimate - up);
    int distance_up_left = abs(estimate - up_left);

    if( distance_left <= distance_up && distance_left <= distance_up_left )
        return left;
    if( distance_up <= distance_up_left )
        return up;
    return up_left;
}

/* Undo one row's filter in place: `line` is the filter byte then `stride`
 * bytes, `previous` the row above's bytes (NULL for the first row). */
static bool
png_unfilter_row(
    uint8_t* line,
    uint8_t const* previous,
    int stride,
    int bytes_per_pixel)
{
    int filter = line[0];
    uint8_t* pixels = line + 1;

    for( int i = 0; i < stride; i++ )
    {
        int left = i >= bytes_per_pixel ? pixels[i - bytes_per_pixel] : 0;
        int up = previous ? previous[i] : 0;
        int up_left = (previous && i >= bytes_per_pixel) ? previous[i - bytes_per_pixel] : 0;

        switch( filter )
        {
        case 0:
            break;
        case 1:
            pixels[i] = (uint8_t)(pixels[i] + left);
            break;
        case 2:
            pixels[i] = (uint8_t)(pixels[i] + up);
            break;
        case 3:
            pixels[i] = (uint8_t)(pixels[i] + ((left + up) >> 1));
            break;
        case 4:
            pixels[i] = (uint8_t)(pixels[i] + png_paeth(left, up, up_left));
            break;
        default:
            return false;
        }
    }
    return true;
}

/* The chunk walk: the header's size and pixel layout, and every IDAT joined.
 * False for anything outside the narrow support. */
static bool
png_steps_parse(struct PngDecodeSteps* steps)
{
    static const uint8_t signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    const uint8_t* bytes = steps->data;
    int data_size = steps->data_size;
    int offset = 8;

    if( data_size < 8 || memcmp(bytes, signature, sizeof(signature)) != 0 )
        return false;

    while( offset + 8 <= data_size )
    {
        uint32_t length = png_read_u32(bytes + offset);
        const uint8_t* type = bytes + offset + 4;
        const uint8_t* payload = bytes + offset + 8;

        if( (uint64_t)offset + 12 + length > (uint64_t)data_size )
            break;

        if( memcmp(type, "IHDR", 4) == 0 && length >= 13 )
        {
            steps->width = (int)png_read_u32(payload);
            steps->height = (int)png_read_u32(payload + 4);
            if( payload[8] != 8 || payload[12] != 0 )
                return false; /* bit depth / interlace outside the narrow support */
            if( payload[9] == 2 )
                steps->bytes_per_pixel = 3;
            else if( payload[9] == 6 )
                steps->bytes_per_pixel = 4;
            else
                return false;
            if( steps->width <= 0 || steps->height <= 0 || steps->width > 4096 || steps->height > 4096 )
                return false;
        }
        else if( memcmp(type, "IDAT", 4) == 0 )
        {
            uint8_t* grown = (uint8_t*)ToriMem_Realloc(steps->scratch_group, steps->idat, steps->idat_size + length);
            assert(grown);
            steps->idat = grown;
            memcpy(steps->idat + steps->idat_size, payload, length);
            steps->idat_size += length;
        }
        else if( memcmp(type, "IEND", 4) == 0 )
        {
            break;
        }

        offset += 12 + (int)length;
    }
    return steps->idat && steps->bytes_per_pixel != 0;
}

/* The steps' scratch (the joined IDAT, the inflated rows, the stream) lives
 * in `scratch_group`: FRAME for a decode run to its end in one call, the
 * pixels' own group for one whose steps outlive the frame. */
static bool
png_steps_begin(
    struct PngDecodeSteps* steps,
    struct ToriMem_Group* out_group,
    struct ToriMem_Group* scratch_group,
    const void* data,
    int data_size,
    enum PngDecodeAlpha alpha)
{
    mz_stream* zs;

    assert(steps);
    assert(out_group);
    assert(scratch_group);
    memset(steps, 0, sizeof(*steps));
    steps->out_group = out_group;
    steps->scratch_group = scratch_group;
    steps->data = (const uint8_t*)data;
    steps->data_size = data_size;
    steps->alpha = alpha;
    if( data_size > 0 )
        assert(data);
    if( !png_steps_parse(steps) )
    {
        PngDecode_StepsEnd(steps);
        return false;
    }
    steps->stride = steps->width * steps->bytes_per_pixel;
    steps->raw_size = (size_t)steps->height * ((size_t)steps->stride + 1);
    steps->raw = (uint8_t*)ToriMem_Alloc(scratch_group, steps->raw_size);
    assert(steps->raw);
    steps->pixels = (uint32_t*)ToriMem_Alloc(
        out_group, (size_t)steps->width * (size_t)steps->height * sizeof(*steps->pixels));
    assert(steps->pixels);
    zs = ToriMem_Calloc(scratch_group, 1, sizeof(*zs));
    assert(zs);
    steps->zs = zs;
    zs->next_in = steps->idat;
    zs->avail_in = (unsigned int)steps->idat_size;
    if( mz_inflateInit(zs) != MZ_OK )
    {
        PngDecode_StepsEnd(steps);
        return false;
    }
    steps->inflating = true;
    return true;
}

bool
PngDecode_StepsBegin(
    struct PngDecodeSteps* steps,
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    enum PngDecodeAlpha alpha)
{
    /* Steps run across frames: their scratch is not FRAME's. */
    return png_steps_begin(steps, out_group, out_group, data, data_size, alpha);
}

/* Rows ready to unfilter: every row whose bytes the inflate has written. */
static int
png_steps_rows_inflated(struct PngDecodeSteps const* steps)
{
    return (int)(steps->raw_done / ((size_t)steps->stride + 1));
}

enum PngDecodeStep
PngDecode_StepsRun(
    struct PngDecodeSteps* steps,
    size_t budget_bytes)
{
    mz_stream* zs;
    size_t spent = 0;

    assert(steps);
    assert(steps->raw);
    assert(budget_bytes > 0);
    zs = (mz_stream*)steps->zs;

    /* Inflate up to the budget's worth of rows. */
    if( steps->inflating )
    {
        size_t want = steps->raw_size - steps->raw_done;
        int status;

        if( want > budget_bytes )
            want = budget_bytes;
        zs->next_out = steps->raw + steps->raw_done;
        zs->avail_out = (unsigned int)want;
        status = mz_inflate(zs, MZ_SYNC_FLUSH);
        if( status != MZ_OK && status != MZ_STREAM_END )
            return PNG_DECODE_STEP_FAILED;
        steps->raw_done += want - zs->avail_out;
        spent += want - zs->avail_out;
        if( status == MZ_STREAM_END || steps->raw_done == steps->raw_size )
        {
            /* Every row is out: what is left is the stream's trailer, which
             * must end it with no byte more. */
            if( status != MZ_STREAM_END && steps->raw_done == steps->raw_size )
            {
                uint8_t extra;
                zs->next_out = &extra;
                zs->avail_out = 1;
                status = mz_inflate(zs, MZ_FINISH);
                if( zs->avail_out != 1 )
                    return PNG_DECODE_STEP_FAILED;
            }
            /* A stream that ends short, or one with bytes left over, is not
             * the image its header says. */
            if( steps->raw_done != steps->raw_size || status != MZ_STREAM_END )
                return PNG_DECODE_STEP_FAILED;
            mz_inflateEnd(zs);
            steps->inflating = false;
        }
        else if( want - zs->avail_out == 0 )
            return PNG_DECODE_STEP_FAILED;
    }

    /* Unfilter and convert what has been inflated, a row at a time, until the
     * budget is spent. */
    while( steps->row < png_steps_rows_inflated(steps) && spent < budget_bytes )
    {
        uint8_t* line = steps->raw + (size_t)steps->row * ((size_t)steps->stride + 1);
        uint8_t const* previous = steps->row > 0 ? line - steps->stride : NULL;
        uint32_t* out = steps->pixels + (size_t)steps->row * steps->width;

        if( !png_unfilter_row(line, previous, steps->stride, steps->bytes_per_pixel) )
            return PNG_DECODE_STEP_FAILED;
        for( int col = 0; col < steps->width; col++ )
        {
            const uint8_t* pixel = line + 1 + (size_t)col * steps->bytes_per_pixel;
            uint32_t a = 0;
            if( steps->alpha == PNG_DECODE_ALPHA_KEEP )
                a = steps->bytes_per_pixel == 4 ? (uint32_t)pixel[3] : 0xFFu;
            else if( steps->alpha == PNG_DECODE_ALPHA_OPAQUE )
                a = 0xFFu;
            out[col] = (a << 24) | ((uint32_t)pixel[0] << 16) | ((uint32_t)pixel[1] << 8) | (uint32_t)pixel[2];
        }
        steps->row++;
        spent += (size_t)steps->stride + 1;
    }
    if( !steps->inflating && steps->row == steps->height )
        return PNG_DECODE_STEP_DONE;
    return PNG_DECODE_STEP_MORE;
}

void
PngDecode_StepsTake(
    struct PngDecodeSteps* steps,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels)
{
    assert(steps);
    assert(steps->pixels);
    assert(!steps->inflating);
    assert(steps->row == steps->height);
    *out_width = steps->width;
    *out_height = steps->height;
    *out_pixels = steps->pixels;
    steps->pixels = NULL;
}

void
PngDecode_StepsEnd(struct PngDecodeSteps* steps)
{
    if( !steps )
        return;
    if( steps->zs && steps->inflating )
        mz_inflateEnd((mz_stream*)steps->zs);
    if( steps->scratch_group )
    {
        ToriMem_Free(steps->scratch_group, steps->zs);
        ToriMem_Free(steps->scratch_group, steps->raw);
        ToriMem_Free(steps->scratch_group, steps->idat);
    }
    if( steps->out_group )
        ToriMem_Free(steps->out_group, steps->pixels);
    memset(steps, 0, sizeof(*steps));
}

/* The one decode every entry point shares: the steps, run to the end. `alpha`
 * decides only what the top byte of each output pixel holds -- the chunk walk,
 * the inflate and the unfilter are the same work either way, and a second copy
 * of them would be a second thing to get the Paeth predictor wrong in. */
static bool
png_decode(
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels,
    enum PngDecodeAlpha alpha)
{
    struct PngDecodeSteps steps;
    enum PngDecodeStep step;

    if( !png_steps_begin(&steps, out_group, ToriMem_Frame(), data, data_size, alpha) )
        return false;
    do
        step = PngDecode_StepsRun(&steps, SIZE_MAX);
    while( step == PNG_DECODE_STEP_MORE );
    if( step == PNG_DECODE_STEP_DONE )
        PngDecode_StepsTake(&steps, out_width, out_height, out_pixels);
    PngDecode_StepsEnd(&steps);
    return step == PNG_DECODE_STEP_DONE;
}

bool
PngDecode_Rgb(
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels)
{
    return png_decode(out_group, data, data_size, out_width, out_height, out_pixels, PNG_DECODE_ALPHA_ZERO);
}

bool
PngDecode_Argb(
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels)
{
    return png_decode(out_group, data, data_size, out_width, out_height, out_pixels, PNG_DECODE_ALPHA_KEEP);
}
