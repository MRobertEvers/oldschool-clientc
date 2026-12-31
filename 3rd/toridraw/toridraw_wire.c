/*
 * Scene parts: the model codec. See toridraw_wire.h.
 */
#include "toridraw_wire.h"

#include "toridraw_alloc.h"
#include "toridraw_model.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void*
ToriDraw_WireGetArray(
    struct ToriDraw_WireIn* in,
    size_t n)
{
    void* p;

    if( !ToriDraw_WireGetI32(in) )
        return NULL;
    if( n == 0 )
        return NULL;
    p = TORIDRAW_MALLOC(n);
    assert(p);
    ToriDraw_WireGet(in, p, n);
    return p;
}

/*
 * Every array of a model and its length in bytes, in one order the writer and
 * the reader share. `face` marks the TORIDRAW_SHARED_FACE_FIELDS ones (a lent
 * placement's are the store's).
 */
#define TD_WIRE_ARRAYS(X, m)                                                                       \
    X(vertices_x, (size_t)(m)->vertex_count * sizeof(vertexint_t), 0)                              \
    X(vertices_y, (size_t)(m)->vertex_count * sizeof(vertexint_t), 0)                              \
    X(vertices_z, (size_t)(m)->vertex_count * sizeof(vertexint_t), 0)                              \
    X(face_colors_a, (size_t)(m)->face_count * sizeof(hsl16_t), 0)                                 \
    X(face_colors_b, (size_t)(m)->face_count * sizeof(hsl16_t), 0)                                 \
    X(face_colors_c, (size_t)(m)->face_count * sizeof(hsl16_t), 0)                                 \
    X(face_indices_a, (size_t)(m)->face_count * sizeof(faceint_t), 1)                              \
    X(face_indices_b, (size_t)(m)->face_count * sizeof(faceint_t), 1)                              \
    X(face_indices_c, (size_t)(m)->face_count * sizeof(faceint_t), 1)                              \
    X(face_colors, (size_t)(m)->face_count * sizeof(hsl16_t), 1)                                   \
    X(face_textures, (size_t)(m)->face_count * sizeof(faceint_t), 1)                               \
    X(face_alphas, (size_t)(m)->face_count * sizeof(alphaint_t), 1)                                \
    X(face_priorities, ToriDraw_FacePrioritiesByteCount((m)->face_count), 1)                       \
    X(face_z_offsets, (size_t)(m)->face_count * sizeof(int8_t), 1)                                 \
    X(textured_p_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t), 1)              \
    X(textured_m_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t), 1)              \
    X(textured_n_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t), 1)              \
    X(texture_render_types, (size_t)(m)->textured_face_count * sizeof(uint8_t), 1)                 \
    X(face_texture_coords, (size_t)(m)->face_count * sizeof(faceint_t), 1)

/* face_infos travels after these, on its own (ToriDraw_WireFaceInfosPut):
 * it is never in a carved block. */

void
ToriDraw_WireFaceInfosPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_FaceInfos fi)
{
    assert(out);
    ToriDraw_WirePutI32(out, (int32_t)fi.count);
    ToriDraw_WirePutI32(out, (int32_t)(fi.flags & TORIDRAW_FACEINFOS_ANY_MASK));
    ToriDraw_WirePutArray(
        out, fi.words, (size_t)ToriDraw_FaceInfosWordCount(fi.count) * sizeof(uint32_t));
}

struct ToriDraw_FaceInfos
ToriDraw_WireFaceInfosGet(struct ToriDraw_WireIn* in)
{
    struct ToriDraw_FaceInfos fi;

    assert(in);
    fi.count = (uint32_t)ToriDraw_WireGetI32(in);
    fi.flags = (uint32_t)ToriDraw_WireGetI32(in);
    fi.words = ToriDraw_WireGetArray(
        in, (size_t)ToriDraw_FaceInfosWordCount(fi.count) * sizeof(uint32_t));
    if( !fi.words )
        fi.flags = 0;
    return fi;
}

/* The arrays arrays_block covers when a model was carved: all of the above
 * (ToriDraw_ModelFree_arrays frees the block instead of any of them). The
 * bind pose, normals, bones and animaya are always separate: they are the
 * cold block's (ToriDraw_ModelCold). */

static void
td_wire_put_normals(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Normals const* normals)
{
    ToriDraw_WirePutI32(out, normals ? 1 : 0);
    /* null-sentinel: no normals, written as absent (the flag above) */
    if( !normals )
        return;
    ToriDraw_WirePutI32(out, normals->vertex_normals_count);
    ToriDraw_WirePutI32(out, normals->face_normals_count);
    ToriDraw_WirePut(
        out, normals->vertex_normals, (size_t)normals->vertex_normals_count * sizeof(struct ToriDraw_Normal));
    ToriDraw_WirePut(
        out, normals->face_normals, (size_t)normals->face_normals_count * sizeof(struct ToriDraw_Normal));
}

static struct ToriDraw_Normals*
td_wire_get_normals(struct ToriDraw_WireIn* in)
{
    struct ToriDraw_Normals* normals;
    int vertex_count;
    int face_count;

    if( !ToriDraw_WireGetI32(in) )
        return NULL;
    vertex_count = ToriDraw_WireGetI32(in);
    face_count = ToriDraw_WireGetI32(in);
    /* The pool's own constructor: freed back to it as any model's are. */
    normals = ToriDraw_NormalsNew(vertex_count, face_count);
    assert(normals);
    ToriDraw_WireGet(in, normals->vertex_normals, (size_t)vertex_count * sizeof(struct ToriDraw_Normal));
    normals->vertex_normals_count = vertex_count;
    if( face_count > 0 )
        ToriDraw_WireGet(in, normals->face_normals, (size_t)face_count * sizeof(struct ToriDraw_Normal));
    normals->face_normals_count = face_count;
    return normals;
}

static void
td_wire_put_bones(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Bones const* bones)
{
    ToriDraw_WirePutI32(out, bones ? 1 : 0);
    /* null-sentinel: no bones, written as absent (the flag above) */
    if( !bones )
        return;
    ToriDraw_WirePutI32(out, bones->bones_count);
    ToriDraw_WirePut(out, bones->bones_sizes, (size_t)bones->bones_count * sizeof(boneint_t));
    for( int i = 0; i < bones->bones_count; i++ )
    {
        int const length = (int)bones->bones_sizes[i];

        ToriDraw_WirePutI32(out, length > 0 && bones->bones[i] ? 1 : 0);
        if( length > 0 && bones->bones[i] )
            ToriDraw_WirePut(out, bones->bones[i], (size_t)length * sizeof(boneint_t));
    }
}

static struct ToriDraw_Bones*
td_wire_get_bones(struct ToriDraw_WireIn* in)
{
    struct ToriDraw_Bones* bones;

    if( !ToriDraw_WireGetI32(in) )
        return NULL;
    bones = TORIDRAW_CALLOC(1, sizeof(*bones));
    assert(bones);
    bones->bones_count = ToriDraw_WireGetI32(in);
    assert(bones->bones_count > 0);
    bones->bones = TORIDRAW_CALLOC((size_t)bones->bones_count, sizeof(boneint_t*));
    bones->bones_sizes = TORIDRAW_MALLOC((size_t)bones->bones_count * sizeof(boneint_t));
    assert(bones->bones);
    assert(bones->bones_sizes);
    ToriDraw_WireGet(in, bones->bones_sizes, (size_t)bones->bones_count * sizeof(boneint_t));
    for( int i = 0; i < bones->bones_count; i++ )
    {
        int const length = (int)bones->bones_sizes[i];

        if( !ToriDraw_WireGetI32(in) )
            continue;
        bones->bones[i] = TORIDRAW_MALLOC((size_t)length * sizeof(boneint_t));
        assert(bones->bones[i]);
        ToriDraw_WireGet(in, bones->bones[i], (size_t)length * sizeof(boneint_t));
    }
    return bones;
}

static void
td_wire_put_animaya(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelCold const* m)
{
    int const present = m->animaya_vertex_count > 0 && m->animaya_group_counts && m->animaya_groups &&
                        m->animaya_scales;

    ToriDraw_WirePutI32(out, present);
    if( !present )
        return;
    ToriDraw_WirePutI32(out, m->animaya_vertex_count);
    ToriDraw_WirePut(out, m->animaya_group_counts, (size_t)m->animaya_vertex_count);
    for( int i = 0; i < m->animaya_vertex_count; i++ )
    {
        int const count = (int)m->animaya_group_counts[i];

        if( count <= 0 )
            continue;
        ToriDraw_WirePutArray(out, m->animaya_groups[i], (size_t)count);
        ToriDraw_WirePutArray(out, m->animaya_scales[i], (size_t)count);
    }
}

static void
td_wire_get_animaya(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_ModelCold* m)
{
    int vc;

    m->animaya_vertex_count = 0;
    m->animaya_group_counts = NULL;
    m->animaya_groups = NULL;
    m->animaya_scales = NULL;
    if( !ToriDraw_WireGetI32(in) )
        return;
    vc = ToriDraw_WireGetI32(in);
    assert(vc > 0);
    m->animaya_vertex_count = vc;
    m->animaya_group_counts = TORIDRAW_MALLOC((size_t)vc);
    m->animaya_groups = TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
    m->animaya_scales = TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
    assert(m->animaya_group_counts);
    assert(m->animaya_groups);
    assert(m->animaya_scales);
    ToriDraw_WireGet(in, m->animaya_group_counts, (size_t)vc);
    for( int i = 0; i < vc; i++ )
    {
        int const count = (int)m->animaya_group_counts[i];

        if( count <= 0 )
            continue;
        m->animaya_groups[i] = ToriDraw_WireGetArray(in, (size_t)count);
        m->animaya_scales[i] = ToriDraw_WireGetArray(in, (size_t)count);
    }
}

void
ToriDraw_WireColdPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* m)
{
    size_t const vbytes = (size_t)m->vertex_count * sizeof(vertexint_t);
    struct ToriDraw_ModelCold const* const cold = m->cold;
    /* Its scalars (the placement record, the skin's count) with every
     * pointer cleared, then what the pointers pointed at. */
    struct ToriDraw_ModelCold head;

    ToriDraw_WirePutI32(out, cold ? 1 : 0);
    /* null-sentinel: none, written as absent (the flag above) */
    if( !cold )
        return;
    memcpy(&head, cold, sizeof(head));
    head.original_vertices_x = NULL;
    head.original_vertices_y = NULL;
    head.original_vertices_z = NULL;
    head.original_face_alphas = NULL;
    head.normals = NULL;
    head.merged_normals = NULL;
    head.vertex_bones = NULL;
    head.face_bones = NULL;
    head.animaya_group_counts = NULL;
    head.animaya_groups = NULL;
    head.animaya_scales = NULL;
    ToriDraw_WirePut(out, &head, sizeof(head));
    ToriDraw_WirePutArray(out, cold->original_vertices_x, vbytes);
    ToriDraw_WirePutArray(out, cold->original_vertices_y, vbytes);
    ToriDraw_WirePutArray(out, cold->original_vertices_z, vbytes);
    ToriDraw_WirePutArray(
        out, cold->original_face_alphas, (size_t)m->face_count * sizeof(alphaint_t));
    td_wire_put_normals(out, cold->normals);
    td_wire_put_normals(out, cold->merged_normals);
    td_wire_put_bones(out, cold->vertex_bones);
    td_wire_put_bones(out, cold->face_bones);
    td_wire_put_animaya(out, cold);
}

void
ToriDraw_WireColdGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_Model* m)
{
    size_t const vbytes = (size_t)m->vertex_count * sizeof(vertexint_t);
    struct ToriDraw_ModelCold* cold;

    m->cold = NULL;
    if( !ToriDraw_WireGetI32(in) )
        return;
    cold = TORIDRAW_MALLOC(sizeof(*cold));
    assert(cold);
    ToriDraw_WireGet(in, cold, sizeof(*cold));
    cold->original_vertices_x = ToriDraw_WireGetArray(in, vbytes);
    cold->original_vertices_y = ToriDraw_WireGetArray(in, vbytes);
    cold->original_vertices_z = ToriDraw_WireGetArray(in, vbytes);
    cold->original_face_alphas =
        ToriDraw_WireGetArray(in, (size_t)m->face_count * sizeof(alphaint_t));
    cold->normals = td_wire_get_normals(in);
    cold->merged_normals = td_wire_get_normals(in);
    cold->vertex_bones = td_wire_get_bones(in);
    cold->face_bones = td_wire_get_bones(in);
    td_wire_get_animaya(in, cold);
    m->cold = cold;
}

/* The model struct, then its arrays (`with_faces`: the shared face fields
 * too), then whether it has a cold block and, if so, the block's scalars, the
 * bind pose, normals, bones, animaya. */
static void
td_wire_model_put(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* m,
    int with_faces)
{
    assert(m);
    {
        /* The struct with its pointers cleared (the arrays follow, each
         * with its own presence flag): a part carries no address, so the
         * same model writes the same bytes in any process. arrays_block keeps
         * only "carved or not". */
        struct ToriDraw_Model head;

        memcpy(&head, m, sizeof(head));
#define TD_WIRE_CLEAR(field, bytes, face) head.field = NULL;
        TD_WIRE_ARRAYS(TD_WIRE_CLEAR, m)
#undef TD_WIRE_CLEAR
        head.face_infos = ToriDraw_FaceInfosZero(0);
        head.cold = NULL;
        /* Only a whole model travels carved; a lent placement's private half
         * travels as separate arrays whatever its sender packed it in, and
         * arrives as separate arrays (td_wire_model_get). */
        head.arrays_block = with_faces && m->arrays_block ? (void*)(uintptr_t)1 : NULL;
        ToriDraw_WirePut(out, &head, sizeof(head));
    }
#define TD_WIRE_PUT(field, bytes, face)                                                            \
    if( with_faces || !(face) )                                                                    \
        ToriDraw_WirePutArray(out, m->field, (bytes));
    TD_WIRE_ARRAYS(TD_WIRE_PUT, m)
#undef TD_WIRE_PUT
    ToriDraw_WireFaceInfosPut(out, m->face_infos);
    ToriDraw_WireColdPut(out, m);
}

/* Round a slice of the carved block up to 8 bytes: the vertex slices are the
 * NEON kernels' (world_decode_tile.c), and every slice keeps its own type's
 * alignment for free. */
static size_t
td_wire_slice(size_t bytes)
{
    return (bytes + 7u) & ~(size_t)7u;
}

static struct ToriDraw_Model*
td_wire_model_get(
    struct ToriDraw_WireIn* in,
    int with_faces)
{
    struct ToriDraw_Model* m = TORIDRAW_MALLOC(sizeof(*m));
    uint8_t* block = NULL;
    size_t block_at = 0;

    assert(m);
    ToriDraw_WireGet(in, m, sizeof(*m));
    if( m->arrays_block )
    {
        /* Carved again from one block: sized from the presence flags, which
         * means a first pass over the stream. */
        struct ToriDraw_WireIn probe = *in;
        size_t total = 0;

        /* Only a whole model is carved (a lent placement never is). */
        assert(with_faces);
#define TD_WIRE_SIZE(field, bytes, face)                                                           \
    if( ToriDraw_WireGetI32(&probe) )                                                              \
    {                                                                                              \
        total += td_wire_slice(bytes);                                                             \
        (void)ToriDraw_WireTake(&probe, (bytes));                                                  \
    }
        TD_WIRE_ARRAYS(TD_WIRE_SIZE, m)
#undef TD_WIRE_SIZE
        block = TORIDRAW_MALLOC(total > 0 ? total : 8u);
        assert(block);
        m->arrays_block = block;
    }
#define TD_WIRE_GET(field, bytes, face)                                                            \
    if( with_faces || !(face) )                                                                    \
    {                                                                                              \
        if( block )                                                                                \
        {                                                                                          \
            m->field = NULL;                                                                       \
            if( ToriDraw_WireGetI32(in) )                                                          \
            {                                                                                      \
                m->field = (void*)(block + block_at);                                              \
                ToriDraw_WireGet(in, m->field, (bytes));                                           \
                block_at += td_wire_slice(bytes);                                                  \
            }                                                                                      \
        }                                                                                          \
        else                                                                                       \
            m->field = ToriDraw_WireGetArray(in, (bytes));                                         \
    }                                                                                              \
    else                                                                                           \
        m->field = NULL;
    TD_WIRE_ARRAYS(TD_WIRE_GET, m)
#undef TD_WIRE_GET
    m->face_infos = ToriDraw_WireFaceInfosGet(in);
    ToriDraw_WireColdGet(in, m);
    return m;
}

void
ToriDraw_WireModelPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model)
{
    td_wire_model_put(out, model, 1);
}

struct ToriDraw_Model*
ToriDraw_WireModelGet(struct ToriDraw_WireIn* in)
{
    return td_wire_model_get(in, 1);
}

void
ToriDraw_WireModelPutPrivate(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model)
{
    /* A lent placement's private half may be packed on this side
     * (ToriDraw_SharedFacesStoreClone); it is written as separate arrays. */
    td_wire_model_put(out, model, 0);
}

struct ToriDraw_Model*
ToriDraw_WireModelGetPrivate(struct ToriDraw_WireIn* in)
{
    return td_wire_model_get(in, 0);
}

uint64_t
ToriDraw_WireContent(
    uint64_t sum,
    void const* bytes,
    size_t size)
{
    uint8_t const* const at = bytes;

    assert(bytes || size == 0);
    sum ^= size;
    for( size_t i = 0; i < size; i += sizeof(uint64_t) )
    {
        uint64_t word = 0;

        memcpy(&word, at + i, size - i < sizeof(word) ? size - i : sizeof(word));
        sum = (sum ^ word) * 0xff51afd7ed558ccdull;
        sum ^= sum >> 32;
    }
    return sum;
}

uint64_t
ToriDraw_WireModelContent(
    uint64_t sum,
    struct ToriDraw_Model const* m)
{
    int32_t counts[4];

    assert(m);
    counts[0] = m->vertex_count;
    counts[1] = m->face_count;
    counts[2] = m->textured_face_count;
    counts[3] = m->model_priority;
    sum = ToriDraw_WireContent(sum, counts, sizeof(counts));
#define TD_WIRE_CONTENT(field, bytes, face)                                                        \
    sum = ToriDraw_WireContent(sum, m->field, m->field ? (size_t)(bytes) : 0);
    TD_WIRE_ARRAYS(TD_WIRE_CONTENT, m)
#undef TD_WIRE_CONTENT
    for( int i = 0; m->face_infos.words && i < m->face_count; i++ )
        sum = sum * 31u + (uint64_t)ToriDraw_FaceInfosType(m->face_infos, i);
    return sum;
}
