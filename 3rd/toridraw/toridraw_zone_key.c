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
#include "toridraw_shared_model.h"
#include "toridraw_texture_mapping.h"

#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define TD_KEY_K1 0x9E3779B97F4A7C15ull
#define TD_KEY_K2 0xC2B2AE3D27D4EB4Full
#define TD_KEY_K3 0x165667B19E3779F9ull
#define TD_KEY_NONE 0x6E6F6E65ull /* "none" */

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

/* A running hash of many arrays: two lanes of 8-byte words (independent
 * chains: the multiply's latency is paid once for two), each array's tail
 * zero-padded and its length folded in after it, an absent one a word of its
 * own -- no finalising per array (a terrain tile is two dozen arrays of a few
 * bytes). Little-endian everywhere this runs (x86, ARM, wasm); the worker and
 * the game thread agree because they run the same code on the same data. */
struct td_key_state
{
    uint64_t a;
    uint64_t b;
};

static inline void
td_key_word(
    struct td_key_state* s,
    uint64_t word)
{
    s->a = td_key_round(s->a, word);
}

/* An optional array: its presence and, present, its `count` elements. */
static void
td_key_array(
    struct td_key_state* s,
    const void* data,
    size_t count,
    size_t element_bytes)
{
    const unsigned char* p = (const unsigned char*)data;
    size_t const bytes = count * element_bytes;
    size_t i = 0;
    if( !data || count == 0u )
    {
        td_key_word(s, TD_KEY_NONE);
        return;
    }
    for( ; i + 16u <= bytes; i += 16u )
    {
        uint64_t w0;
        uint64_t w1;
        memcpy(&w0, p + i, 8u);
        memcpy(&w1, p + i + 8u, 8u);
        s->a = td_key_round(s->a, w0);
        s->b = td_key_round(s->b, w1);
    }
    if( i < bytes )
    {
        uint64_t tail[2] = { 0u, 0u };
        memcpy(tail, p + i, bytes - i);
        s->a = td_key_round(s->a, tail[0]);
        s->b = td_key_round(s->b, tail[1]);
    }
    s->b = td_key_round(s->b, (uint64_t)bytes ^ TD_KEY_K3);
}

static uint64_t
td_key_end(struct td_key_state const* s)
{
    return ToriDraw_KeyMix(ToriDraw_KeyMix(s->a, s->b), s->b ^ TD_KEY_K1);
}

/* The face arrays (TORIDRAW_SHARED_FACE_FIELDS: what a lent-faces placement
 * borrows), with their counts: hashed apart from the placement's own arrays,
 * so a loan's set is hashed once (ToriDraw_ModelLentFacesFacesHash). */
uint64_t
ToriDraw_ModelFacesHash(const struct ToriDraw_Model* m)
{
    struct td_key_state s = { TD_KEY_K1, TD_KEY_K2 };
    size_t faces;
    size_t textured;
    assert(m);
    faces = m->face_count > 0 ? (size_t)m->face_count : 0u;
    textured = m->textured_face_count > 0 ? (size_t)m->textured_face_count : 0u;
    td_key_word(&s, ((uint64_t)faces << 32) | (uint64_t)textured);
    td_key_array(&s, m->face_indices_a, faces, sizeof(*m->face_indices_a));
    td_key_array(&s, m->face_indices_b, faces, sizeof(*m->face_indices_b));
    td_key_array(&s, m->face_indices_c, faces, sizeof(*m->face_indices_c));
    td_key_array(&s, m->face_colors, faces, sizeof(*m->face_colors));
    td_key_array(&s, m->face_textures, faces, sizeof(*m->face_textures));
    td_key_array(&s, m->face_alphas, faces, sizeof(*m->face_alphas));
    td_key_array(&s, m->face_priorities, (faces + 1u) / 2u, sizeof(*m->face_priorities));
    td_key_array(&s, m->face_z_offsets, faces, sizeof(*m->face_z_offsets));
    td_key_array(&s, m->textured_p_coordinate, textured, sizeof(*m->textured_p_coordinate));
    td_key_array(&s, m->textured_m_coordinate, textured, sizeof(*m->textured_m_coordinate));
    td_key_array(&s, m->textured_n_coordinate, textured, sizeof(*m->textured_n_coordinate));
    td_key_array(&s, m->texture_render_types, textured, sizeof(*m->texture_render_types));
    td_key_array(&s, m->face_texture_coords, faces, sizeof(*m->face_texture_coords));
    return td_key_end(&s);
}

/* What a model's arrays not lent with its faces say: the placement's own --
 * its vertices (relative to the placement, which the zone key adds), its lit
 * corner colours, its face types, and the per-model flags and priority. */
static uint64_t
td_model_private_hash(const struct ToriDraw_Model* m)
{
    struct td_key_state s = { TD_KEY_K2, TD_KEY_K3 };
    size_t const faces = m->face_count > 0 ? (size_t)m->face_count : 0u;
    size_t const vertices = m->vertex_count > 0 ? (size_t)m->vertex_count : 0u;
    td_key_word(&s,
        (uint64_t)vertices | ((uint64_t)m->flags << 32) | ((uint64_t)m->tile_sort_kernel << 40) |
            ((uint64_t)m->model_priority << 48));
    td_key_array(&s, m->vertices_x, vertices, sizeof(*m->vertices_x));
    td_key_array(&s, m->vertices_y, vertices, sizeof(*m->vertices_y));
    td_key_array(&s, m->vertices_z, vertices, sizeof(*m->vertices_z));
    td_key_array(&s, m->face_colors_a, faces, sizeof(*m->face_colors_a));
    td_key_array(&s, m->face_colors_b, faces, sizeof(*m->face_colors_b));
    td_key_array(&s, m->face_colors_c, faces, sizeof(*m->face_colors_c));
    td_key_array(&s,
        m->face_infos.words,
        m->face_infos.words ? ToriDraw_FaceInfosWordCount(m->face_infos.count) : 0u,
        sizeof(*m->face_infos.words));
    /* Its count and what it says of the faces; not whether it is borrowed. */
    td_key_word(&s,
        (uint64_t)m->face_infos.count | ((uint64_t)(m->face_infos.flags & ~TORIDRAW_FACEINFOS_SHARED) << 32));
    return td_key_end(&s);
}

uint64_t
ToriDraw_ModelContentHash(struct ToriDraw_ModelHandle handle)
{
    const struct ToriDraw_Model* m;
    uint64_t faces_hash;
    uint64_t h;
    assert(ToriDraw_ModelKindIsFull(handle.kind));
    /* A shared model is one object for N placements, read only: hashed once
     * (the store's entry keeps it). */
    if( handle.kind == TORIDRAWMK_MODEL_SHARED && handle.u.shared->content_hash != 0u )
        return handle.u.shared->content_hash;
    m = ToriDraw_ModelRead(handle);
    assert(m);
    /* The face arrays a placement borrows are hashed once for every
     * placement that borrows them (the loan's set keeps it). The same value
     * as an owner's: the kind is not in the key. */
    faces_hash = handle.kind == TORIDRAWMK_MODEL_LENT_FACES ? ToriDraw_ModelLentFacesFacesHash(handle.u.lent)
                                                            : ToriDraw_ModelFacesHash(m);
    h = ToriDraw_KeyMix(ToriDraw_KeyMix(TD_KEY_K3, faces_hash), td_model_private_hash(m));
    if( handle.kind == TORIDRAWMK_MODEL_HD )
    {
        const struct ToriDraw_ModelHD* hd = (const struct ToriDraw_ModelHD*)handle.u.model.model;
        size_t const textured = m->textured_face_count > 0 ? (size_t)m->textured_face_count : 0u;
        struct td_key_state s = { h, TD_KEY_K1 };
        td_key_array(&s, hd->texture_mappings, textured, sizeof(*hd->texture_mappings));
        h = td_key_end(&s);
    }
    /* Never 0: 0 is "not hashed yet" on an element. */
    h |= 1u;
    if( handle.kind == TORIDRAWMK_MODEL_SHARED )
        handle.u.shared->content_hash = h;
    return h;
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
