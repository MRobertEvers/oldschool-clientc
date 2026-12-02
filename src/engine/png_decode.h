#ifndef TORIRS_PNG_DECODE_H
#define TORIRS_PNG_DECODE_H

#include <stdbool.h>

/* `out_group` is where the pixels live: the caller knows how long it keeps
 * them (src/mem/torirs_mem.h); the decoder does not. */
#include "mem/torirs_mem.h"
#include <stddef.h>
#include <stdint.h>

/**
 * Decode a PNG into 0x00RRGGBB pixels (alpha dropped; the images this reads are
 * opaque). Supports exactly what the cache ships: 8-bit, colour type 2 or 6, no
 * interlace. Returns false and touches no output otherwise.
 *
 * The caller owns `*out_pixels` (free()).
 */
bool
PngDecode_Rgb(
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels);

/**
 * The same decode, into 0xAARRGGBB, KEEPING the alpha channel: 0xFF for a
 * colour-type-2 image, the file's own byte for colour type 6.
 *
 * A second entry point rather than an argument on the first, because the two
 * answer different questions and every existing caller means the first one.
 * The world map's ground images are opaque photographs of terrain and are
 * blitted as such; a plugin's art is a CUT-OUT -- an orb is a circle in a
 * square file, and dropping its alpha fills the corners with whatever colour
 * the authoring tool left in the transparent pixels (black, usually, so the
 * orb arrives as a black square with a disc drawn on it).
 *
 * The caller owns `*out_pixels` (free()).
 */
bool
PngDecode_Argb(
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels);

/*
 * The same decode in STEPS, for a PNG too big to decode between two looks at
 * a slice's clock (the world map's overview, a 389 KB file whose one-call
 * decode is 4.4-7 ms against the deferred queue's 4 ms unit limit).
 *
 *     PngDecode_StepsBegin(&steps, group, data, size, PNG_DECODE_ALPHA_OPAQUE);
 *     while( PngDecode_StepsRun(&steps, 256 * 1024) == PNG_DECODE_STEP_MORE )
 *         ...yield...
 *     PngDecode_StepsTake(&steps, &w, &h, &pixels);   (only after DONE)
 *     PngDecode_StepsEnd(&steps);                      (always)
 *
 * Each Run inflates and converts about `budget_bytes` of image rows. `data`
 * must stay where it is until the steps end; the pixels are `out_group`'s
 * once taken (and freed by StepsEnd if never taken), and so is the scratch
 * (the inflated rows) while the steps run, since they outlive a frame.
 */
enum PngDecodeAlpha
{
    /* 0x00RRGGBB (PngDecode_Rgb). */
    PNG_DECODE_ALPHA_ZERO = 0,
    /* The file's alpha, 0xFF for a colour-type-2 image (PngDecode_Argb). */
    PNG_DECODE_ALPHA_KEEP,
    /* 0xFFRRGGBB whatever the file says: an opaque blit. */
    PNG_DECODE_ALPHA_OPAQUE,
};

enum PngDecodeStep
{
    PNG_DECODE_STEP_MORE = 0,
    PNG_DECODE_STEP_DONE,
    PNG_DECODE_STEP_FAILED,
};

struct PngDecodeSteps
{
    struct ToriMem_Group* out_group;
    /* Where the scratch below lives (the pixels' group for steps run across
     * frames: FRAME is reset at every frame's end). */
    struct ToriMem_Group* scratch_group;
    const uint8_t* data;
    int data_size;
    enum PngDecodeAlpha alpha;
    int width;
    int height;
    int bytes_per_pixel;
    int stride;
    uint8_t* idat;
    size_t idat_size;
    uint8_t* raw;
    size_t raw_size;
    size_t raw_done;
    /* The inflate's stream (a miniz mz_stream), open while `inflating`. */
    void* zs;
    bool inflating;
    /* Rows unfiltered and converted into `pixels`. */
    int row;
    uint32_t* pixels;
};

/** Parse the file and set up its decode. False (and nothing held) for a file
 *  outside the support. */
bool
PngDecode_StepsBegin(
    struct PngDecodeSteps* steps,
    struct ToriMem_Group* out_group,
    const void* data,
    int data_size,
    enum PngDecodeAlpha alpha);

/** About `budget_bytes` of rows decoded: MORE, DONE, or FAILED (a file that
 *  is not the image its header says). */
enum PngDecodeStep
PngDecode_StepsRun(
    struct PngDecodeSteps* steps,
    size_t budget_bytes);

/** After DONE: the pixels, the caller's (in `out_group`) from here. */
void
PngDecode_StepsTake(
    struct PngDecodeSteps* steps,
    int* out_width,
    int* out_height,
    uint32_t** out_pixels);

/** Release everything the steps hold. Accepts steps never begun (zeroed) or
 *  already ended. */
void
PngDecode_StepsEnd(struct PngDecodeSteps* steps);

#endif /* TORIRS_PNG_DECODE_H */
