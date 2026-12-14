/*
 * THE ZONES' CONTENT KEYS (render/torirs_render.h, ZONE_BEGIN's `key`).
 *
 * A zone's key is a 64-bit hash of what it bakes to: its elements in the
 * order they are sent, each one's model as a bake reads it and its placement
 * relative to the zone's origin. Two builds of the same content give the same
 * key, whoever built them (the game thread's build, the background worker's,
 * a build in place) and wherever the scene's base was; anything that differs
 * between two builds of the same content -- element ids, pointers, arena
 * addresses, build serials, the scene base, which store owns a model -- is
 * not in it. Equal keys at a coordinate are how a rebuild keeps a zone the
 * renderer already holds (toridraw_scene.c, td_zone_plan_key).
 *
 * Lighting that reaches a zone from its neighbour is in its models' lit
 * colours, so a zone whose neighbour changed its light keys differently by
 * itself: reuse is decided from the output, and nothing needs to know which
 * builder pass crosses a zone edge.
 *
 * An element's model hash is kept on the element (ToriDraw_SceneElement
 * content_hash, valid while model_revision is what it was hashed at): an
 * element is hashed once, where its model is final -- the worker hashes the
 * elements it sends (taskworker_world_rebuild.c) and the client takes the
 * hash with the element; the game thread's own builds hash lazily, a zone at
 * a time, in the stage's steps.
 */
#include "toridraw_zone_key.h"

#include "toridraw_face_infos.h"
#include "toridraw_texture_mapping.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#define TD_KEY_K1 0x9E3779B97F4A7C15ull
#define TD_KEY_K2 0xC2B2AE3D27D4EB4Full
#define TD_KEY_K3 0x165667B19E3779F9ull

static inline uint64_t
td_key_rotl(
    uint64_t v,
    int r)
{
    return (v << r) | (v >> (64 - r));
}

static inline uint64_t
td_key_round(
    uint64_t acc,
    uint64_t word)
{
    acc ^= word * TD_KEY_K2;
    acc = td_key_rotl(acc, 31);
    return acc * TD_KEY_K1;
}

uint64_t
ToriDraw_KeyMix(
    uint64_t h,
    uint64_t v)
{
    h = td_key_round(h, v);
    h ^= h >> 29;
    return h;
}

/* `bytes` bytes at `data` into `h`, the length with them: two lanes of 8-byte
 * words (independent chains: the multiply's latency is paid once for two),
 * the tail zero-padded. Little-endian everywhere this runs (x86, ARM, wasm),
 * and the worker and the game thread agree because they run the same code
 * on the same data. */
static uint64_t
td_key_bytes(
    uint64_t h,
    const void* data,
    size_t bytes)
{
    const unsigned char* p = (const unsigned char*)data;
    uint64_t a = h ^ TD_KEY_K3;
    uint64_t b = h + TD_KEY_K1;
    size_t i = 0;
    for( ; i + 16u <= bytes; i += 16u )
    {
        uint64_t w0;
        uint64_t w1;
        memcpy(&w0, p + i, 8u);
        memcpy(&w1, p + i + 8u, 8u);
        a = td_key_round(a, w0);
        b = td_key_round(b, w1);
    }
    if( i < bytes )
    {
        uint64_t tail[2] = { 0u, 0u };
        memcpy(tail, p + i, bytes - i);
        a = td_key_round(a, tail[0]);
        b = td_key_round(b, tail[1]);
    }
    h = ToriDraw_KeyMix(a, b);
    return ToriDraw_KeyMix(h, (uint64_t)bytes);
}

/* An optional array: its presence and, present, its `count` elements. */
static uint64_t
td_key_array(
    uint64_t h,
    const void* data,
    size_t count,
    size_t element_bytes)
{
    if( !data || count == 0u )
        return ToriDraw_KeyMix(h, 0x6E6F6E65ull); /* "none" */
    return td_key_bytes(ToriDraw_KeyMix(h, 0x736F6D65ull), data, count * element_bytes);
}

uint64_t
ToriDraw_ModelContentHash(struct ToriDraw_ModelHandle handle)
{
    const struct ToriDraw_Model* m;
    size_t faces;
    size_t vertices;
    size_t textured;
    uint64_t h;
    assert(ToriDraw_ModelKindIsFull(handle.kind));
    m = ToriDraw_ModelRead(handle);
    assert(m);
    faces = m->face_count > 0 ? (size_t)m->face_count : 0u;
    vertices = m->vertex_count > 0 ? (size_t)m->vertex_count : 0u;
    textured = m->textured_face_count > 0 ? (size_t)m->textured_face_count : 0u;

    /* Counts and the per-model bytes every bake may read; not the kind (who
     * owns the arrays is not what they hold). */
    h = ToriDraw_KeyMix(TD_KEY_K3, (uint64_t)vertices);
    h = ToriDraw_KeyMix(h, (uint64_t)faces);
    h = ToriDraw_KeyMix(h, (uint64_t)textured);
    h = ToriDraw_KeyMix(h,
        (uint64_t)m->flags | ((uint64_t)m->tile_sort_kernel << 8) | ((uint64_t)m->model_priority << 16));

    /* The geometry: positions relative to the placement, which the zone key
     * adds. */
    h = td_key_array(h, m->vertices_x, vertices, sizeof(*m->vertices_x));
    h = td_key_array(h, m->vertices_y, vertices, sizeof(*m->vertices_y));
    h = td_key_array(h, m->vertices_z, vertices, sizeof(*m->vertices_z));
    h = td_key_array(h, m->face_indices_a, faces, sizeof(*m->face_indices_a));
    h = td_key_array(h, m->face_indices_b, faces, sizeof(*m->face_indices_b));
    h = td_key_array(h, m->face_indices_c, faces, sizeof(*m->face_indices_c));

    /* The colours as lit, the per-face state a bake or a pass classifies by,
     * and the texture inputs. */
    h = td_key_array(h, m->face_colors_a, faces, sizeof(*m->face_colors_a));
    h = td_key_array(h, m->face_colors_b, faces, sizeof(*m->face_colors_b));
    h = td_key_array(h, m->face_colors_c, faces, sizeof(*m->face_colors_c));
    h = td_key_array(h, m->face_colors, faces, sizeof(*m->face_colors));
    h = td_key_array(h, m->face_alphas, faces, sizeof(*m->face_alphas));
    h = td_key_array(h, m->face_priorities, (faces + 1u) / 2u, sizeof(*m->face_priorities));
    h = td_key_array(h, m->face_z_offsets, faces, sizeof(*m->face_z_offsets));
    h = td_key_array(h,
        m->face_infos.words,
        m->face_infos.words ? ToriDraw_FaceInfosWordCount(m->face_infos.count) : 0u,
        sizeof(*m->face_infos.words));
    /* Its count and what it says of the faces; not whether it is borrowed. */
    h = ToriDraw_KeyMix(h,
        (uint64_t)m->face_infos.count | ((uint64_t)(m->face_infos.flags & ~TORIDRAW_FACEINFOS_SHARED) << 32));
    h = td_key_array(h, m->face_textures, faces, sizeof(*m->face_textures));
    h = td_key_array(h, m->face_texture_coords, faces, sizeof(*m->face_texture_coords));
    h = td_key_array(h, m->textured_p_coordinate, textured, sizeof(*m->textured_p_coordinate));
    h = td_key_array(h, m->textured_m_coordinate, textured, sizeof(*m->textured_m_coordinate));
    h = td_key_array(h, m->textured_n_coordinate, textured, sizeof(*m->textured_n_coordinate));
    h = td_key_array(h, m->texture_render_types, textured, sizeof(*m->texture_render_types));
    if( handle.kind == TORIDRAWMK_MODEL_HD )
    {
        const struct ToriDraw_ModelHD* hd = (const struct ToriDraw_ModelHD*)handle.u.model.model;
        h = td_key_array(h, hd->texture_mappings, textured, sizeof(*hd->texture_mappings));
    }
    /* Never 0: 0 is "not hashed yet" on an element. */
    return h | 1u;
}

uint64_t
ToriDraw_ZoneKeyBegin(void)
{
    return TD_KEY_K2;
}

uint64_t
ToriDraw_ZoneKeyElement(
    uint64_t key,
    uint64_t content_hash,
    const struct ToriDraw_Position* local)
{
    assert(local);
    key = ToriDraw_KeyMix(key, content_hash);
    key = ToriDraw_KeyMix(key, ((uint64_t)(uint32_t)local->x << 32) | (uint32_t)local->z);
    key = ToriDraw_KeyMix(key, ((uint64_t)(uint32_t)local->y << 32) | (uint32_t)local->yaw);
    key = ToriDraw_KeyMix(key, ((uint64_t)(uint32_t)local->pitch << 32) | (uint32_t)local->roll);
    return key;
}

uint64_t
ToriDraw_ZoneKeyEnd(
    uint64_t key,
    int elements)
{
    /* Never 0: the renderer's tables and the scene's use 0 for none. */
    return ToriDraw_KeyMix(key, (uint64_t)(uint32_t)elements) | 1u;
}
