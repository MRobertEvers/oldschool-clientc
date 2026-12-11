#ifndef RSCACHE_FORMS_MODEL_PARTS_H
#define RSCACHE_FORMS_MODEL_PARTS_H

/*
 * Types shared by the model parts (model_parts_decode.c, model_parts_encode.c)
 * and the six forms that call them. Area-local: nothing outside
 * src/forms/model/ includes this.
 *
 * A model body is a set of parallel column sections addressed from a trailer,
 * so a decode walks up to eight cursors over one buffer at once. That is why
 * the parts read through `struct model_bytes` (a buffer plus a shared latch)
 * with an `int*` cursor per section, instead of one RSCache_Buffer: the reads
 * are the old `RSCache_Buffer*At` reads, bounded. A read that would leave
 * [0, size) returns 0 and sets `short_read`; the form rejects the file at the
 * end. Exactly the reads the pre-forms decoders made are made, so a file is
 * rejected precisely when the old decoder would have read outside the buffer.
 */

#include <stdbool.h>
#include <stdint.h>

#include "../../rsbuffer.h"

struct model_bytes
{
    const uint8_t* data;
    int size;
    /** Sticky: set by the first read outside [0, size). */
    bool short_read;
};

/** The trailer, unnamed: three counts, the header flag bytes in stream order,
 *  then the section byte counts. Each form names the entries. */
struct model_trailer
{
    int vertex_count;
    int face_count;
    int textured_face_count;
    int flags[7];
    int counts[6];
};

/** Section start offsets, as one of the two section orders lays them out. A
 *  section a model does not carry has zero width (its start equals the
 *  next's). `end` is where the Z column ends. */
struct model_layout
{
    int render_types;
    int vertex_flags;
    int face_index_types;
    int face_priorities;
    int face_skins;
    int face_infos;
    int vertex_skins;
    int face_alphas;
    int face_index_data;
    int face_textures;
    int texture_coords;
    int face_colors;
    /** Order A only: every texture triangle's p/m/n. */
    int texture_mapping;
    int vertex_x;
    int vertex_y;
    int vertex_z;
    int end;
};

/* ------------------------------------------------------------------ encode */

/** Section buffers. The four layouts are the same sections in two orders. */
enum model_section
{
    MODEL_SEC_RENDER_TYPES = 0,
    MODEL_SEC_VERTEX_FLAGS,
    MODEL_SEC_FACE_INDEX_TYPES,
    MODEL_SEC_FACE_PRIORITIES,
    MODEL_SEC_FACE_SKINS,
    MODEL_SEC_FACE_INFOS,
    MODEL_SEC_VERTEX_SKINS,
    MODEL_SEC_FACE_ALPHAS,
    MODEL_SEC_FACE_INDEX_DATA,
    MODEL_SEC_FACE_TEXTURES,
    MODEL_SEC_TEXTURE_COORDS,
    MODEL_SEC_FACE_COLORS,
    MODEL_SEC_TEXTURE_MAPPING,
    MODEL_SEC_VERTEX_X,
    MODEL_SEC_VERTEX_Y,
    MODEL_SEC_VERTEX_Z,
    /* Order B, after the simple p/m/n: the complex triangles' five columns
     * (OB3), or mat's mapping columns verbatim, all in the first. */
    MODEL_SEC_COMPLEX_PMN,
    MODEL_SEC_COMPLEX_SCALE,
    MODEL_SEC_COMPLEX_ROTATION,
    MODEL_SEC_COMPLEX_DIRECTION,
    MODEL_SEC_COMPLEX_TRANSLATION,
    /** What no section decodes in front of faceZOffsets (OB2/OB3: all of it;
     *  mat: the trailing-flag block). */
    MODEL_SEC_TAIL,
    /** ext/mat: the faceZOffsets gate and its bytes. */
    MODEL_SEC_FACE_Z,
    /** ext/mat: what follows faceZOffsets. */
    MODEL_SEC_TAIL_POST,
    MODEL_SEC_COUNT
};

struct model_sections
{
    struct RSCache_Buffer sec[MODEL_SEC_COUNT];
};

/** The header flags, named. Which of them a layout's trailer carries, and in
 *  what order, is the trailer writer's business. */
struct model_header
{
    int vertex_count;
    int face_count;
    int textured_face_count;
    int has_face_info;
    /** 255 means "a priority per face"; anything else is the whole model's. */
    int model_priority;
    int has_alpha;
    int has_face_labels;
    /** Order-B layouts only. */
    int has_face_textures;
    /**
     * The trailer byte `has_face_info` is read from, verbatim. In order-B
     * layouts it is a bitmask whose other bits announce particle and billboard
     * sections carried in the tail; in order-A layouts it equals
     * `has_face_info`.
     */
    int face_info_flags;
    int has_vertex_labels;
    /** ext/mat only. */
    int has_animaya;
};

#endif
