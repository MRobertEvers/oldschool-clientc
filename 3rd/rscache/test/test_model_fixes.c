/*
 * Direct tests for the model fixes made after the canonical-forms migration.
 *
 * test_model_forms.c holds the forms to a verbatim copy of the pre-forms code
 * and carves one narrow exemption per fix (named by the ids below). This file
 * tests each fix on its own, against what the code must do rather than what
 * the old code did:
 *
 *   M1  encode and decode of a form agree: over a fixed-seed generator of
 *       models every form can carry (complex texture triangles, faceZ gates,
 *       animaya, OB3 version bytes), encode writes, the same form decodes it
 *       back to the same model (test/model_canon.h), and re-encoding the
 *       decode through its provenance gives the same bytes. The v3 model the
 *       old encoder wrote and its own decoder died on is refused.
 *   M2  a faceZOffsets gate byte other than 0/1 (and an absent section)
 *       re-encodes byte-exact, in ext_v2 and mat_v2.
 *   M3  mat's complex/cube mapping columns are carried verbatim through a
 *       provenance; a model with complex mapping parameters is refused by mat
 *       (they are not decoded: the reference never reads them).
 *   M4  bytes after the faceZOffsets section ride by position: changing the
 *       offsets keeps them where they were.
 *   M5  RSCache_ModelEncodeForm converts: a provenance of another layout is not
 *       used; RSCache_ModelCutForForm drops what the target cannot carry and
 *       says what; the port tools' tool_transcode_model_to_form does both.
 *   M6  a texture coordinate at or past the triangle count, below -1, or a
 *       column whose decode would break the texture invariant, is refused by
 *       every form's encode.
 *   M7  osrs230/231 author ext_v2 and decode FF FE with it: a 230 model with
 *       faceZOffsets is written, not refused or dropped.
 *   M8  the OB2 fallback for a stamped file is taken only for an exactly
 *       OB2-shaped file: a real OB2 file ending in FF FF is read; a damaged
 *       stamped file is not "rescued" as OB2.
 *   F1  a file whose sections run into its trailer is rejected.
 *   F2  a face coordinate past the triangles rejects the file (order B; OB2
 *       also with no triangles).
 *   F3  RSCache_ModelNewCopy copies the complex-mapping arrays.
 *   F4  RSCache_ModelEncodeBound bounds every encode (with and without a
 *       provenance).
 *   F5  vertex deltas that overflow int are refused, not wrapped (UBSan).
 *   F6  OB3 without a provenance writes the version byte.
 *   F7  an animaya_vertex_count other than vertex_count is refused.
 *
 * Sanitizers (own BUILD dir; a command-line CFLAGS replaces the makefile's):
 *
 *   make -C 3rd/rscache BUILD=build_fixm_san \
 *     CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
 *             -fno-sanitize-recover=undefined -Iinclude -Isrc -I. -I../bzip -I../miniz \
 *             -I../xteas -I../ini -Wall -Wextra -Wno-unused-parameter -Wno-pointer-sign" \
 *     build_fixm_san/test_model_fixes
 *   ./build_fixm_san/test_model_fixes      # must print no "runtime error" and no leak
 */

#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_test.h"

#include "datatypes/model.h"
#include "forms/model/model_forms.h"
#include "model_canon.h"

/* The port tools' conversion (M5), compiled in: it is one file over the
 * library's public API. */
#include "transcode.c"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ generator --- */

static uint64_t g_rng = 0x2545F4914F6CDD1Dull;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 11);
}

static int
rnd_range(
    int lo,
    int hi)
{
    return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

static void*
zalloc(size_t n)
{
    void* p = RSCACHE_CALLOC(n ? n : 1, 1);
    assert(p);
    return p;
}

static const struct RSCache_ModelForm* const g_forms[4] = {
    &RSCACHE_MODEL_FORM_OB2_V1,
    &RSCACHE_MODEL_FORM_OB3_V1,
    &RSCACHE_MODEL_FORM_EXT_V2,
    &RSCACHE_MODEL_FORM_MAT_V2,
};

static bool
form_order_b(const struct RSCache_ModelForm* form)
{
    return form == &RSCACHE_MODEL_FORM_OB3_V1 || form == &RSCACHE_MODEL_FORM_MAT_V2;
}

static bool
form_hd(const struct RSCache_ModelForm* form)
{
    return form == &RSCACHE_MODEL_FORM_EXT_V2 || form == &RSCACHE_MODEL_FORM_MAT_V2;
}

static void
gen_complex_arrays(struct RSCache_Model* m)
{
    int tc = m->textured_face_count;
    m->texture_scale_x = zalloc((size_t)tc * sizeof(int32_t));
    m->texture_scale_y = zalloc((size_t)tc * sizeof(int32_t));
    m->texture_scale_z = zalloc((size_t)tc * sizeof(int32_t));
    m->texture_rotation = zalloc((size_t)tc);
    m->texture_direction = zalloc((size_t)tc);
    m->texture_speed = zalloc((size_t)tc);
    m->texture_trans_u = zalloc((size_t)tc);
    m->texture_trans_v = zalloc((size_t)tc);
}

/**
 * A model `form` can carry, everything it carries exercised: per-face info,
 * priorities, alphas, skins, texture triangles of every render type the
 * layout has (OB3's with mapping parameters in its version's widths), face
 * textures and coordinates, animaya skins and faceZOffsets.
 */
static struct RSCache_Model*
gen_model(const struct RSCache_ModelForm* form)
{
    static const int versions[] = { 0, 1, 12, 13, 14, 15, 16 };
    bool order_b = form_order_b(form);
    bool ob3 = form == &RSCACHE_MODEL_FORM_OB3_V1;
    bool hd = form_hd(form);

    struct RSCache_Model* m = zalloc(sizeof(*m));
    int vc = rnd_range(1, 40);
    int fc = rnd() % 8 == 0 ? 0 : rnd_range(1, 40);
    m->vertex_count = vc;
    m->face_count = fc;
    m->format_version = ob3 ? versions[rnd() % 7] : (int)(rnd() % 2);

    m->vertices_x = zalloc((size_t)vc * sizeof(int));
    m->vertices_y = zalloc((size_t)vc * sizeof(int));
    m->vertices_z = zalloc((size_t)vc * sizeof(int));
    for( int i = 0; i < vc; i++ )
    {
        m->vertices_x[i] = rnd_range(-3000, 3000);
        m->vertices_y[i] = rnd_range(-3000, 3000);
        m->vertices_z[i] = rnd_range(-3000, 3000);
    }
    if( rnd() % 2 )
    {
        m->vertex_bone_map = zalloc((size_t)vc);
        for( int i = 0; i < vc; i++ )
            m->vertex_bone_map[i] = (uint8_t)rnd();
    }

    m->face_indices_a = zalloc((size_t)fc * sizeof(int));
    m->face_indices_b = zalloc((size_t)fc * sizeof(int));
    m->face_indices_c = zalloc((size_t)fc * sizeof(int));
    m->face_colors = zalloc((size_t)fc * sizeof(uint16_t));
    for( int i = 0; i < fc; i++ )
    {
        m->face_indices_a[i] = rnd_range(0, vc - 1);
        m->face_indices_b[i] = rnd_range(0, vc - 1);
        m->face_indices_c[i] = rnd_range(0, vc - 1);
        m->face_colors[i] = (uint16_t)rnd();
    }
    if( fc > 0 && rnd() % 2 )
    {
        m->face_infos = zalloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_infos[i] = (uint8_t)(rnd() % (order_b ? 4 : 2));
    }
    m->model_priority = (uint8_t)rnd_range(0, 11);
    if( fc > 0 && rnd() % 2 )
    {
        m->face_priorities = zalloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_priorities[i] = (uint8_t)rnd_range(0, 11);
    }
    if( fc > 0 && rnd() % 3 == 0 )
    {
        m->face_bone_map = zalloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_bone_map[i] = (uint8_t)rnd();
    }
    if( fc > 0 && rnd() % 2 )
    {
        m->face_alphas = zalloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_alphas[i] = (uint8_t)rnd();
    }

    if( fc > 0 && rnd() % 3 != 0 )
    {
        int tc = rnd_range(1, 6);
        m->textured_face_count = tc;
        m->textured_p_coordinate = zalloc((size_t)tc * sizeof(uint16_t));
        m->textured_m_coordinate = zalloc((size_t)tc * sizeof(uint16_t));
        m->textured_n_coordinate = zalloc((size_t)tc * sizeof(uint16_t));
        for( int k = 0; k < tc; k++ )
        {
            m->textured_p_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
            m->textured_m_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
            m->textured_n_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
        }
        if( order_b )
        {
            m->texture_render_types = zalloc((size_t)tc);
            bool any_complex = false;
            for( int k = 0; k < tc; k++ )
            {
                m->texture_render_types[k] = (uint8_t)(rnd() % 2 ? rnd_range(1, 3) : 0);
                any_complex = any_complex || m->texture_render_types[k] != 0;
            }
            if( any_complex && ob3 )
            {
                int v = m->format_version;
                int widths[3] = { 2, v == 14 ? 3 : (v >= 15 ? 3 : 2), v >= 15 ? 3 : 2 };
                gen_complex_arrays(m);
                for( int k = 0; k < tc; k++ )
                {
                    int type = m->texture_render_types[k];
                    if( type == 0 )
                        continue;
                    int32_t* scales[3] = { m->texture_scale_x, m->texture_scale_y,
                                           m->texture_scale_z };
                    for( int a = 0; a < 3; a++ )
                        scales[a][k] = (int32_t)(rnd() % (widths[a] == 2 ? 0x10000u : 0x1000000u));
                    m->texture_rotation[k] = (int8_t)rnd();
                    m->texture_direction[k] = (int8_t)rnd();
                    m->texture_speed[k] = (int8_t)rnd();
                    if( type == 2 )
                    {
                        m->texture_trans_u[k] = (int8_t)rnd();
                        m->texture_trans_v[k] = (int8_t)rnd();
                    }
                }
            }
            else if( any_complex )
            {
                /* mat carries a complex triangle's type, not its p/m/n. */
                for( int k = 0; k < tc; k++ )
                {
                    if( m->texture_render_types[k] == 0 )
                        continue;
                    m->textured_p_coordinate[k] = 0;
                    m->textured_m_coordinate[k] = 0;
                    m->textured_n_coordinate[k] = 0;
                }
            }
        }
        m->face_textures = zalloc((size_t)fc * sizeof(int16_t));
        m->face_texture_coords = zalloc((size_t)fc * sizeof(int16_t));
        for( int i = 0; i < fc; i++ )
        {
            bool textured = i == 0 || rnd() % 3 == 0;
            m->face_textures[i] = textured ? (int16_t)rnd_range(0, 500) : -1;
            m->face_texture_coords[i] =
                textured ? (int16_t)rnd_range(order_b ? -1 : 0, tc - 1) : -1;
        }
        m->face_texture_coords[0] = 0;
    }

    if( hd && rnd() % 2 )
    {
        m->animaya_vertex_count = vc;
        m->animaya_group_counts = zalloc((size_t)vc);
        m->animaya_groups = zalloc((size_t)vc * sizeof(uint8_t*));
        m->animaya_scales = zalloc((size_t)vc * sizeof(uint8_t*));
        for( int i = 0; i < vc; i++ )
        {
            int n = rnd_range(0, 3);
            m->animaya_group_counts[i] = (uint8_t)n;
            m->animaya_groups[i] = zalloc((size_t)n);
            m->animaya_scales[i] = zalloc((size_t)n);
            for( int j = 0; j < n; j++ )
            {
                m->animaya_groups[i][j] = (uint8_t)rnd();
                m->animaya_scales[i][j] = (uint8_t)rnd();
            }
        }
    }
    if( hd && fc > 0 && rnd() % 2 )
    {
        m->face_z_offsets = zalloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_z_offsets[i] = (int8_t)rnd();
    }
    return m;
}

/* -------------------------------------------------------------- helpers --- */

struct bytes
{
    uint8_t* data;
    uint32_t size;
};

/** `form`'s encode of `m` into a buffer of EncodeBound (F4: a too-small
 *  bound shows as a refusal, which every caller below checks). */
static struct bytes
enc(
    const struct RSCache_ModelForm* form,
    const struct RSCache_Model* m,
    const struct RSCache_ModelProvenance* p)
{
    uint32_t bound = RSCache_ModelEncodeBound(m, p);
    struct bytes b = { malloc(bound + 1), 0 };
    assert(b.data);
    b.size = RSCache_ModelEncodeForm(form, m, p, b.data, bound);
    return b;
}

static struct RSCache_Model*
dec(
    const struct RSCache_ModelForm* form,
    const struct bytes* b,
    struct RSCache_ModelProvenance** out_prov)
{
    struct RSCache_ModelProvenance* p = RSCACHE_CALLOC(1, sizeof(*p));
    assert(p);
    struct RSCache_Model* m = form->new_decode(b->data, (int)b->size, p);
    if( !m || !out_prov )
    {
        RSCache_ModelProvenanceFree(p);
        p = NULL;
    }
    if( out_prov )
        *out_prov = p;
    return m;
}

static bool
same_bytes(
    const struct bytes* a,
    const struct bytes* b)
{
    return a->size == b->size && memcmp(a->data, b->data, a->size) == 0;
}

/** Insert `n` bytes at `at` (a copy; the caller frees). */
static struct bytes
splice(
    const struct bytes* b,
    uint32_t at,
    const uint8_t* ins,
    uint32_t n)
{
    struct bytes r = { malloc(b->size + n), b->size + n };
    assert(r.data);
    memcpy(r.data, b->data, at);
    memcpy(r.data + at, ins, n);
    memcpy(r.data + at + n, b->data + at, b->size - at);
    return r;
}

/* ---------------------------------------------------------- M1/F4: round trip --- */

static void
test_identity(void)
{
    RSCACHE_TEST_GROUP("M1/F4: every form, generated models: encode -> decode -> encode");
    for( int f = 0; f < 4; f++ )
    {
        const struct RSCache_ModelForm* form = g_forms[f];
        int written = 0;
        int complex = 0;
        int gated = 0;
        int failures = 0;
        for( int iter = 0; iter < 800; iter++ )
        {
            struct RSCache_Model* m = gen_model(form);
            for( int k = 0; k < m->textured_face_count && m->texture_render_types; k++ )
                complex += m->texture_render_types[k] != 0;
            gated += m->face_z_offsets != NULL;

            struct bytes a = enc(form, m, NULL);
            char why[160] = "";
            struct RSCache_ModelProvenance* p = NULL;
            struct RSCache_Model* back = a.size ? dec(form, &a, &p) : NULL;
            bool ok = a.size > 0 && back && model_canon_equal(m, back, form, why, sizeof(why));
            if( ok )
            {
                struct bytes b = enc(form, back, p);
                ok = same_bytes(&a, &b);
                if( !ok )
                    snprintf(why, sizeof(why), "re-encode through the provenance differs");
                /* And with a gate other than 0/1 recorded (M2, by the
                 * generator): decode -> encode keeps it. */
                if( ok && form_hd(form) && !back->face_z_offsets )
                {
                    p->face_z_gate = (int)(rnd() % 3) == 0 ? -1 : rnd_range(2, 255);
                    struct bytes c = enc(form, back, p);
                    struct RSCache_ModelProvenance* p2 = NULL;
                    struct RSCache_Model* back2 = c.size ? dec(form, &c, &p2) : NULL;
                    ok = back2 && p2->face_z_gate == p->face_z_gate &&
                         model_canon_equal(m, back2, form, why, sizeof(why));
                    if( ok )
                    {
                        struct bytes d = enc(form, back2, p2);
                        ok = same_bytes(&c, &d);
                        free(d.data);
                    }
                    if( !ok && !why[0] )
                        snprintf(why, sizeof(why), "gate %d did not round-trip", p->face_z_gate);
                    RSCache_ModelFree(back2);
                    RSCache_ModelProvenanceFree(p2);
                    free(c.data);
                }
                free(b.data);
            }
            else if( !a.size )
            {
                snprintf(why, sizeof(why), "refused a model the layout carries");
            }
            else if( !back )
            {
                snprintf(why, sizeof(why), "its own decode rejects what it wrote");
            }
            if( !ok && failures++ < 5 )
                printf("   FAIL %s #%d: %s\n", form->name, iter, why);
            RSCACHE_CHECK(ok);
            written += a.size > 0;
            RSCache_ModelFree(back);
            RSCache_ModelProvenanceFree(p);
            RSCache_ModelFree(m);
            free(a.data);
        }
        printf("   %s: %d of 800 written and read back (%d complex triangles, %d with faceZ)\n",
               form->name, written, complex, gated);
        RSCACHE_CHECK_EQ(written, 800);
    }
}

/** The model the old v3 encoder wrote and its own decoder died on (random v3
 *  #767 in test_model_forms): one face, textured, coordinate -1, and three
 *  triangles. Every decoded coordinate would be -1, which the mat decoder
 *  rejects: encode refuses it rather than writing it. */
static void
test_m1_v3_767(void)
{
    RSCACHE_TEST_GROUP("M1: mat refuses what its decoder rejects");
    struct RSCache_Model* m = zalloc(sizeof(*m));
    m->vertex_count = 3;
    m->face_count = 1;
    m->textured_face_count = 3;
    m->vertices_x = zalloc(3 * sizeof(int));
    m->vertices_y = zalloc(3 * sizeof(int));
    m->vertices_z = zalloc(3 * sizeof(int));
    m->face_indices_a = zalloc(sizeof(int));
    m->face_indices_b = zalloc(sizeof(int));
    m->face_indices_c = zalloc(sizeof(int));
    m->face_indices_b[0] = 1;
    m->face_indices_c[0] = 2;
    m->face_colors = zalloc(sizeof(uint16_t));
    m->textured_p_coordinate = zalloc(3 * sizeof(uint16_t));
    m->textured_m_coordinate = zalloc(3 * sizeof(uint16_t));
    m->textured_n_coordinate = zalloc(3 * sizeof(uint16_t));
    m->texture_render_types = zalloc(3);
    m->texture_render_types[0] = 2;
    m->texture_render_types[1] = 2;
    m->face_textures = zalloc(sizeof(int16_t));
    m->face_textures[0] = 5;
    m->face_texture_coords = zalloc(sizeof(int16_t));
    m->face_texture_coords[0] = -1;

    struct bytes a = enc(&RSCACHE_MODEL_FORM_MAT_V2, m, NULL);
    RSCACHE_CHECK_EQ(a.size, 0u);
    free(a.data);

    /* OB3's decoder (like the reference) keeps an all -1 column: OB3 writes
     * it, and it reads back. */
    struct bytes b = enc(&RSCACHE_MODEL_FORM_OB3_V1, m, NULL);
    RSCACHE_CHECK(b.size > 0);
    struct RSCache_Model* back = b.size ? dec(&RSCACHE_MODEL_FORM_OB3_V1, &b, NULL) : NULL;
    char why[160] = "";
    RSCACHE_CHECK(back && model_canon_equal(m, back, &RSCACHE_MODEL_FORM_OB3_V1, why, sizeof(why)));
    RSCache_ModelFree(back);
    free(b.data);
    RSCache_ModelFree(m);
}

/** A model of `form` with no textures, faceZ or animaya. */
static struct RSCache_Model*
gen_plain(const struct RSCache_ModelForm* form)
{
    for( ;; )
    {
        struct RSCache_Model* m = gen_model(form);
        if( m->face_count > 0 && !m->face_z_offsets && !m->animaya_group_counts &&
            m->textured_face_count == 0 && m->format_version <= 1 )
            return m;
        RSCache_ModelFree(m);
    }
}

/* -------------------------------------------------------------- M2 / M4 --- */

/** Where the gate goes in `form`'s output when the model has none and the
 *  provenance says "absent" (-1): in front of the trailer. */
static uint32_t
trailer_at(
    const struct RSCache_ModelForm* form,
    uint32_t size)
{
    return size - (form == &RSCACHE_MODEL_FORM_MAT_V2 ? 26u : 23u);
}

static void
test_m2_m4(void)
{
    RSCACHE_TEST_GROUP("M2/M4: faceZ gates and what follows them, by position");
    const struct RSCache_ModelForm* forms[2] = { &RSCACHE_MODEL_FORM_EXT_V2,
                                                 &RSCACHE_MODEL_FORM_MAT_V2 };
    for( int f = 0; f < 2; f++ )
    {
        const struct RSCache_ModelForm* form = forms[f];
        struct RSCache_Model* m = gen_plain(form);
        struct bytes a = enc(form, m, NULL); /* gate 0 in front of the trailer */
        RSCACHE_CHECK(a.size > 0);
        if( !a.size )
            continue;
        uint32_t gate_at = trailer_at(form, a.size) - 1;
        RSCACHE_CHECK_EQ(a.data[gate_at], 0);

        /* M2: gates 2, 7, 255, and gate 0 with bytes after it (M4). */
        static const uint8_t gates[] = { 2, 7, 255 };
        for( int g = 0; g < 3; g++ )
        {
            struct bytes x = { malloc(a.size), a.size };
            assert(x.data);
            memcpy(x.data, a.data, a.size);
            x.data[gate_at] = gates[g];
            struct RSCache_ModelProvenance* p = NULL;
            struct RSCache_Model* back = dec(form, &x, &p);
            RSCACHE_CHECK(back != NULL);
            if( back )
            {
                RSCACHE_CHECK_EQ(p->face_z_gate, gates[g]);
                RSCACHE_CHECK(back->face_z_offsets == NULL);
                struct bytes y = enc(form, back, p);
                RSCACHE_CHECK(same_bytes(&x, &y));
                free(y.data);
            }
            RSCache_ModelFree(back);
            RSCache_ModelProvenanceFree(p);
            free(x.data);
        }

        /* M4: gate 1, offsets, then three bytes nobody reads. Change the
         * offsets: the three bytes stay after them (the old capture cut the
         * offsets' length off the END of the tail, i.e. off those bytes). */
        uint8_t ins[64];
        int fc = m->face_count;
        assert(fc + 4 <= (int)sizeof(ins));
        for( int i = 0; i < fc; i++ )
            ins[i] = (uint8_t)(i * 7 + 1);
        ins[fc + 0] = 0xA1;
        ins[fc + 1] = 0xB2;
        ins[fc + 2] = 0xC3;
        struct bytes x = splice(&a, gate_at + 1, ins, (uint32_t)fc + 3);
        x.data[gate_at] = 1;
        struct RSCache_ModelProvenance* p = NULL;
        struct RSCache_Model* back = dec(form, &x, &p);
        RSCACHE_CHECK(back != NULL);
        if( back )
        {
            RSCACHE_CHECK(back->face_z_offsets != NULL);
            struct bytes y = enc(form, back, p);
            RSCACHE_CHECK(same_bytes(&x, &y));
            free(y.data);

            for( int i = 0; i < fc; i++ )
                back->face_z_offsets[i] = (int8_t)(-i);
            struct bytes z = enc(form, back, p);
            RSCACHE_CHECK_EQ(z.size, x.size);
            if( z.size == x.size )
            {
                for( int i = 0; i < fc; i++ )
                    RSCACHE_CHECK_EQ((int8_t)z.data[gate_at + 1 + (uint32_t)i], (int8_t)(-i));
                RSCACHE_CHECK_EQ(z.data[gate_at + 1 + (uint32_t)fc + 0], 0xA1);
                RSCACHE_CHECK_EQ(z.data[gate_at + 1 + (uint32_t)fc + 2], 0xC3);
            }
            free(z.data);

            /* Drop the offsets: gate 0, the three bytes still after it. */
            RSCACHE_FREE(back->face_z_offsets);
            back->face_z_offsets = NULL;
            struct bytes w = enc(form, back, p);
            RSCACHE_CHECK_EQ(w.size, x.size - (uint32_t)fc);
            if( w.size == x.size - (uint32_t)fc )
            {
                RSCACHE_CHECK_EQ(w.data[gate_at], 0);
                RSCACHE_CHECK_EQ(w.data[gate_at + 1], 0xA1);
            }
            free(w.data);

            /* Bytes after a section recorded absent have no gate in front of
             * them: refused, not written where the decoder would read a gate. */
            p->face_z_gate = -1;
            struct bytes v = enc(form, back, p);
            RSCACHE_CHECK_EQ(v.size, 0u);
            free(v.data);
        }
        RSCache_ModelFree(back);
        RSCache_ModelProvenanceFree(p);
        free(x.data);
        free(a.data);
        RSCache_ModelFree(m);
    }
}

/* ------------------------------------------------------------------- M3 --- */

static void
test_m3(void)
{
    RSCACHE_TEST_GROUP("M3: mat's mapping columns ride verbatim; parameters are refused");
    int done = 0;
    for( int iter = 0; iter < 400 && done < 40; iter++ )
    {
        struct RSCache_Model* m = gen_model(&RSCACHE_MODEL_FORM_MAT_V2);
        int complex = 0;
        int cube = 0;
        for( int k = 0; k < m->textured_face_count; k++ )
        {
            complex += m->texture_render_types[k] != 0;
            cube += m->texture_render_types[k] == 2;
        }
        if( complex == 0 )
        {
            RSCache_ModelFree(m);
            continue;
        }
        done++;
        struct bytes a = enc(&RSCACHE_MODEL_FORM_MAT_V2, m, NULL);
        struct RSCache_ModelProvenance* p = NULL;
        struct RSCache_Model* back = a.size ? dec(&RSCACHE_MODEL_FORM_MAT_V2, &a, &p) : NULL;
        RSCACHE_CHECK(back != NULL);
        if( back )
        {
            RSCACHE_CHECK_EQ(p->mapping_size, complex * 17 + cube * 2);
            for( int i = 0; i < p->mapping_size; i++ )
                p->mapping[i] = (uint8_t)rnd();
            struct bytes b = enc(&RSCACHE_MODEL_FORM_MAT_V2, back, p);
            RSCACHE_CHECK(b.size == a.size);
            struct RSCache_ModelProvenance* p2 = NULL;
            struct RSCache_Model* back2 = b.size ? dec(&RSCACHE_MODEL_FORM_MAT_V2, &b, &p2) : NULL;
            RSCACHE_CHECK(back2 && p2->mapping_size == p->mapping_size &&
                          memcmp(p2->mapping, p->mapping, (size_t)p->mapping_size) == 0);
            if( back2 )
            {
                struct bytes c = enc(&RSCACHE_MODEL_FORM_MAT_V2, back2, p2);
                RSCACHE_CHECK(same_bytes(&b, &c));
                free(c.data);
            }

            /* A mapping whose length no longer matches the render types. */
            p->mapping_size--;
            struct bytes d = enc(&RSCACHE_MODEL_FORM_MAT_V2, back, p);
            RSCACHE_CHECK_EQ(d.size, 0u);
            p->mapping_size++;
            free(d.data);
            RSCache_ModelFree(back2);
            RSCache_ModelProvenanceFree(p2);
            free(b.data);

            /* Parameters mat does not decode: refused, not dropped. */
            gen_complex_arrays(back);
            for( int k = 0; k < back->textured_face_count; k++ )
                if( back->texture_render_types[k] != 0 )
                    back->texture_scale_y[k] = 9;
            struct bytes e = enc(&RSCACHE_MODEL_FORM_MAT_V2, back, NULL);
            RSCACHE_CHECK_EQ(e.size, 0u);
            free(e.data);
        }
        RSCache_ModelFree(back);
        RSCache_ModelProvenanceFree(p);
        RSCache_ModelFree(m);
        free(a.data);
    }
    RSCACHE_CHECK(done >= 20);
}

/* ------------------------------------------------------------------- M5 --- */

static void
test_m5(void)
{
    RSCACHE_TEST_GROUP("M5: converting names the target; what it cannot carry is cut and said");

    /* An ext model with faceZ and animaya, decoded with its provenance. */
    struct RSCache_Model* src = NULL;
    for( ;; )
    {
        src = gen_model(&RSCACHE_MODEL_FORM_EXT_V2);
        if( src->face_z_offsets && src->animaya_group_counts && src->face_count > 0 )
            break;
        RSCache_ModelFree(src);
    }
    struct bytes a = enc(&RSCACHE_MODEL_FORM_EXT_V2, src, NULL);
    struct RSCache_ModelProvenance* p = NULL;
    struct RSCache_Model* m = dec(&RSCACHE_MODEL_FORM_EXT_V2, &a, &p);
    assert(m);

    /* The old cache_write path: RSCache_ModelEncode(dst profile, m, prov)
     * re-encodes in the provenance's layout -- in place, by design. */
    struct RSCache lc254;
    RSCACHE_CHECK(RSCache_ProfileByName("lc254", &lc254));
    uint32_t cap = RSCache_ModelEncodeBound(m, p);
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t n = RSCache_ModelEncode(&lc254, m, p, out, cap);
    RSCACHE_CHECK(n == a.size && memcmp(out, a.data, n) == 0);

    /* Naming the target: the ext provenance is not used, and OB2 cannot carry
     * faceZ or animaya, so it refuses rather than dropping them. */
    n = RSCache_ModelEncodeForm(&RSCACHE_MODEL_FORM_OB2_V1, m, p, out, cap);
    RSCACHE_CHECK_EQ(n, 0u);

    /* Cut, then convert: OB2 bytes (no stamp) that read back as the cut model. */
    struct RSCache_Model* cut = RSCache_ModelNewCopy(m);
    uint32_t what = RSCache_ModelCutForForm(&RSCACHE_MODEL_FORM_OB2_V1, cut);
    RSCACHE_CHECK(what & RSCACHE_MODEL_CUT_FACE_Z);
    RSCACHE_CHECK(what & RSCACHE_MODEL_CUT_ANIMAYA);
    RSCACHE_CHECK(cut->face_z_offsets == NULL);
    RSCACHE_CHECK(cut->animaya_group_counts == NULL);
    n = RSCache_ModelEncodeForm(&RSCACHE_MODEL_FORM_OB2_V1, cut, p, out, cap);
    RSCACHE_CHECK(n > 0);
    struct bytes o = { out, n };
    struct RSCache_ModelProvenance* po = NULL;
    struct RSCache_Model* back = n ? RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, out, (int)n, &po)
                                   : NULL;
    char why[160] = "";
    RSCACHE_CHECK(back && po->form == &RSCACHE_MODEL_FORM_OB2_V1);
    RSCACHE_CHECK(back && model_canon_equal(cut, back, &RSCACHE_MODEL_FORM_OB2_V1, why, sizeof(why)));
    (void)o;
    RSCache_ModelFree(back);
    RSCache_ModelProvenanceFree(po);

    /* The tool: tool_transcode_model_to_form converts and warns; in the
     * file's own form it copies. */
    char** warnings = NULL;
    int warning_count = 0;
    uint32_t size = 0;
    uint8_t* t = tool_transcode_model_to_form(&RSCACHE_MODEL_FORM_OB3_V1, m, p, "model 1", &size,
                                              &warnings, &warning_count);
    RSCACHE_CHECK(t != NULL);
    RSCACHE_CHECK(t && size >= 2 && t[size - 2] == 0xFF && t[size - 1] == 0xFF);
    RSCACHE_CHECK_EQ(warning_count, 1);
    RSCACHE_CHECK(warning_count == 1 && strstr(warnings[0], "faceZOffsets") &&
                  strstr(warnings[0], "animaya"));
    free(t);
    t = tool_transcode_model_to_form(&RSCACHE_MODEL_FORM_EXT_V2, m, p, "model 1", &size, &warnings,
                                     &warning_count);
    RSCACHE_CHECK(t && size == a.size && memcmp(t, a.data, size) == 0);
    RSCACHE_CHECK_EQ(warning_count, 1);
    free(t);
    for( int i = 0; i < warning_count; i++ )
        free(warnings[i]);
    free(warnings);

    /* OB3 complex mapping and version 14 into ext: the triangles become
     * triangle mapping, the vertices come down to version-1 units. */
    struct RSCache_Model* hd = NULL;
    for( ;; )
    {
        hd = gen_model(&RSCACHE_MODEL_FORM_OB3_V1);
        bool complex = false;
        for( int k = 0; k < hd->textured_face_count; k++ )
            complex = complex || hd->texture_render_types[k] != 0;
        if( complex && hd->format_version >= 13 )
            break;
        RSCache_ModelFree(hd);
    }
    int x0 = hd->vertices_x[0];
    uint32_t hd_cap = RSCache_ModelEncodeBound(hd, NULL);
    uint8_t* hd_out = malloc(hd_cap);
    assert(hd_out);
    RSCACHE_CHECK_EQ(RSCache_ModelEncodeForm(&RSCACHE_MODEL_FORM_EXT_V2, hd, NULL, hd_out, hd_cap), 0u);
    what = RSCache_ModelCutForForm(&RSCACHE_MODEL_FORM_EXT_V2, hd);
    RSCACHE_CHECK(what & RSCACHE_MODEL_CUT_MAPPING);
    RSCACHE_CHECK(what & RSCACHE_MODEL_CUT_VERSION);
    RSCACHE_CHECK_EQ(hd->vertices_x[0], x0 >> 2);
    n = RSCache_ModelEncodeForm(&RSCACHE_MODEL_FORM_EXT_V2, hd, NULL, hd_out, hd_cap);
    RSCACHE_CHECK(n > 0);
    struct bytes hb = { hd_out, n };
    back = n ? dec(&RSCACHE_MODEL_FORM_EXT_V2, &hb, NULL) : NULL;
    RSCACHE_CHECK(back && model_canon_equal(hd, back, &RSCACHE_MODEL_FORM_EXT_V2, why, sizeof(why)));
    RSCache_ModelFree(back);
    free(hd_out);
    RSCache_ModelFree(hd);

    RSCache_ModelFree(cut);
    free(out);
    RSCache_ModelFree(m);
    RSCache_ModelProvenanceFree(p);
    free(a.data);
    RSCache_ModelFree(src);
}

/* ------------------------------------------------------------- M6 / F7 --- */

static void
test_m6_refusals(void)
{
    RSCACHE_TEST_GROUP("M6/F7: every form refuses a coordinate past the triangles");
    for( int f = 0; f < 4; f++ )
    {
        const struct RSCache_ModelForm* form = g_forms[f];
        int tried = 0;
        while( tried < 20 )
        {
            struct RSCache_Model* m = gen_model(form);
            if( m->textured_face_count == 0 )
            {
                RSCache_ModelFree(m);
                continue;
            }
            tried++;
            struct bytes ok = enc(form, m, NULL);
            RSCACHE_CHECK(ok.size > 0);
            free(ok.data);

            int16_t keep = m->face_texture_coords[0];
            m->face_texture_coords[0] = (int16_t)m->textured_face_count;
            struct bytes a = enc(form, m, NULL);
            RSCACHE_CHECK_EQ(a.size, 0u);
            free(a.data);
            m->face_texture_coords[0] = -2;
            struct bytes b = enc(form, m, NULL);
            RSCACHE_CHECK_EQ(b.size, 0u);
            free(b.data);
            m->face_texture_coords[0] = keep;

            /* F7: animaya for a different number of vertices. */
            if( form_hd(form) && m->animaya_group_counts )
            {
                m->animaya_vertex_count--;
                struct bytes c = enc(form, m, NULL);
                RSCACHE_CHECK_EQ(c.size, 0u);
                free(c.data);
                m->animaya_vertex_count++;
            }
            RSCache_ModelFree(m);
        }
    }
}

/* ------------------------------------------------------------------- M7 --- */

static void
test_m7(void)
{
    RSCACHE_TEST_GROUP("M7: osrs230/231 author and decode ext_v2");
    const char* names[2] = { "osrs230", "osrs231" };
    for( int i = 0; i < 2; i++ )
    {
        struct RSCache profile;
        RSCACHE_CHECK(RSCache_ProfileByName(names[i], &profile));
        RSCACHE_CHECK(RSCache_ModelAuthorForm(&profile) == &RSCACHE_MODEL_FORM_EXT_V2);
        RSCACHE_CHECK(RSCache_ModelSetFor(&profile)->by_stamp[RSCACHE_MODEL_STAMP_FFFE] ==
                      &RSCACHE_MODEL_FORM_EXT_V2);
        RSCACHE_CHECK(RSCache_ModelSetFor(&profile)->by_stamp[RSCACHE_MODEL_STAMP_FFFD] ==
                      &RSCACHE_MODEL_FORM_MAT_V2);

        struct RSCache_Model* m = NULL;
        for( ;; )
        {
            m = gen_model(&RSCACHE_MODEL_FORM_EXT_V2);
            if( m->face_z_offsets )
                break;
            RSCache_ModelFree(m);
        }
        uint32_t cap = RSCache_ModelEncodeBound(m, NULL);
        uint8_t* out = malloc(cap);
        assert(out);
        uint32_t n = RSCache_ModelEncode(&profile, m, NULL, out, cap);
        RSCACHE_CHECK(n > 0);
        struct RSCache_Model* back =
            n ? RSCache_ModelNewDecodeProfile(&profile, out, (int)n) : NULL;
        char why[160] = "";
        RSCACHE_CHECK(back && model_canon_equal(m, back, &RSCACHE_MODEL_FORM_EXT_V2, why, sizeof(why)));
        RSCache_ModelFree(back);
        free(out);
        RSCache_ModelFree(m);
    }
}

/* ------------------------------------------------------------------- M8 --- */

/**
 * An OB2 file whose face-index section is `target` bytes long, so that its
 * last two bytes -- that count -- read FF FF / FF FE / FF FD. Without a
 * provenance every face is a full triple of smart deltas: a face (0,0,0) after
 * one ending in 0 is three one-byte deltas, a face (150,0,0) is
 * 150, -150, 0 -- two bytes more.
 */
static struct bytes
ob2_with_index_bytes(int target)
{
    int fc = target / 3;
    while( (target - 3 * fc) % 2 != 0 )
        fc--;
    int far = (target - 3 * fc) / 2;
    int vc = 151;
    struct RSCache_Model* m = zalloc(sizeof(*m));
    m->vertex_count = vc;
    m->face_count = fc;
    m->vertices_x = zalloc((size_t)vc * sizeof(int));
    m->vertices_y = zalloc((size_t)vc * sizeof(int));
    m->vertices_z = zalloc((size_t)vc * sizeof(int));
    m->face_indices_a = zalloc((size_t)fc * sizeof(int));
    m->face_indices_b = zalloc((size_t)fc * sizeof(int));
    m->face_indices_c = zalloc((size_t)fc * sizeof(int));
    m->face_colors = zalloc((size_t)fc * sizeof(uint16_t));
    for( int i = 0; i < far; i++ )
        m->face_indices_a[i] = 150;
    struct bytes b = enc(&RSCACHE_MODEL_FORM_OB2_V1, m, NULL);
    RSCache_ModelFree(m);
    return b;
}

static void
test_m8(void)
{
    RSCACHE_TEST_GROUP("M8: the OB2 reading of a stamped file is exact, not a retry");

    /* A real OB2 file ending in FF FF/FE/FD is read as OB2 by the sniffing
     * set, and re-encodes byte-exact. */
    int found = 0;
    for( int target = 0xFFFD; target <= 0xFFFF; target++ )
    {
        struct bytes b = ob2_with_index_bytes(target);
        RSCACHE_CHECK(b.size >= 2 && b.data[b.size - 2] == 0xFF &&
                      b.data[b.size - 1] == (uint8_t)target);
        if( b.size < 2 || b.data[b.size - 1] != (uint8_t)target )
        {
            free(b.data);
            continue;
        }
        found++;
        RSCACHE_CHECK(RSCACHE_MODEL_FORM_OB2_V1.exact(b.data, (int)b.size));
        struct RSCache_ModelProvenance* p = NULL;
        struct RSCache_Model* m =
            RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, b.data, (int)b.size, &p);
        RSCACHE_CHECK(m && p->form == &RSCACHE_MODEL_FORM_OB2_V1);
        if( m )
        {
            struct bytes c = enc(&RSCACHE_MODEL_FORM_OB2_V1, m, p);
            RSCACHE_CHECK(same_bytes(&b, &c));
            free(c.data);
        }
        RSCache_ModelFree(m);
        RSCache_ModelProvenanceFree(p);
        free(b.data);
    }
    printf("   real OB2 files ending in FF FD..FF FF built and read: %d of 3\n", found);
    RSCACHE_CHECK_EQ(found, 3);

    /* The same files with bytes added in front of the trailer: the bare OB2
     * decode still accepts them (sections end short of the trailer), which
     * is what the old "retry whatever decodes" took; they are not exactly
     * OB2, so the set never reads them as OB2. (A small stamped file cannot
     * be read as OB2 at all: FF Fx as the face-index count needs 65,533 bytes
     * of body, which the bounded OB2 decode checks.) */
    int ob2_would = 0;
    int read_as_ob2 = 0;
    for( int target = 0xFFFD; target <= 0xFFFF; target++ )
    {
        struct bytes b = ob2_with_index_bytes(target);
        for( uint32_t extra = 1; b.size > 0 && extra <= 3; extra++ )
        {
            static const uint8_t junk[3] = { 0x11, 0x22, 0x33 };
            struct bytes x = splice(&b, b.size - 18, junk, extra);
            struct RSCache_Model* bare = dec(&RSCACHE_MODEL_FORM_OB2_V1, &x, NULL);
            RSCACHE_CHECK(!RSCACHE_MODEL_FORM_OB2_V1.exact(x.data, (int)x.size));
            ob2_would += bare != NULL;
            struct RSCache_ModelProvenance* p = NULL;
            struct RSCache_Model* s =
                RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, x.data, (int)x.size, &p);
            read_as_ob2 += s && p->form == &RSCACHE_MODEL_FORM_OB2_V1;
            RSCache_ModelFree(s);
            RSCache_ModelProvenanceFree(p);
            RSCache_ModelFree(bare);
            free(x.data);
        }
        free(b.data);
    }
    printf("   inexact OB2-shaped stamped files the bare OB2 decode accepts: %d of 9; read as OB2 "
           "by the set: %d\n",
           ob2_would, read_as_ob2);
    RSCACHE_CHECK_EQ(ob2_would, 9);
    RSCACHE_CHECK_EQ(read_as_ob2, 0);
}

/* -------------------------------------------------------------- F1 / F2 --- */

static void
test_f1_f2(void)
{
    RSCACHE_TEST_GROUP("F1/F2: sections into the trailer, coordinates past the triangles");
    for( int f = 0; f < 4; f++ )
    {
        const struct RSCache_ModelForm* form = g_forms[f];
        struct RSCache_Model* m = gen_plain(form);
        struct bytes a = enc(form, m, NULL);
        RSCache_ModelFree(m);
        RSCACHE_CHECK(a.size > 0);
        /* The vertex count, the trailer's first u16 in every layout, sizes the
         * per-vertex flag column: growing it by 4 moves every later section 4
         * bytes on, past what the layout leaves after its sections (the
         * trailing-flag block, an unread byte, the faceZ gate). */
        uint32_t t = form == &RSCACHE_MODEL_FORM_OB2_V1 ? a.size - 18
                     : form == &RSCACHE_MODEL_FORM_MAT_V2 ? a.size - 26
                                                          : a.size - 23;
        int vc = (a.data[t] << 8) | a.data[t + 1];
        a.data[t] = (uint8_t)((vc + 4) >> 8);
        a.data[t + 1] = (uint8_t)(vc + 4);
        struct RSCache_Model* back = dec(form, &a, NULL);
        RSCACHE_CHECK(back == NULL);
        RSCache_ModelFree(back);
        free(a.data);
    }

    /* F2, OB2: a textured face and no triangles. One face, info column only:
     * the order-A sections are vertex flags (vc), face index types (fc), then
     * the info column. */
    struct RSCache_Model* m = zalloc(sizeof(*m));
    m->vertex_count = 3;
    m->face_count = 1;
    m->vertices_x = zalloc(3 * sizeof(int));
    m->vertices_y = zalloc(3 * sizeof(int));
    m->vertices_z = zalloc(3 * sizeof(int));
    m->face_indices_a = zalloc(sizeof(int));
    m->face_indices_b = zalloc(sizeof(int));
    m->face_indices_c = zalloc(sizeof(int));
    m->face_colors = zalloc(sizeof(uint16_t));
    m->face_infos = zalloc(1);
    m->face_infos[0] = 1;
    struct bytes a = enc(&RSCACHE_MODEL_FORM_OB2_V1, m, NULL);
    RSCACHE_CHECK(a.size > 4);
    struct RSCache_Model* back = dec(&RSCACHE_MODEL_FORM_OB2_V1, &a, NULL);
    RSCACHE_CHECK(back != NULL);
    RSCache_ModelFree(back);
    RSCACHE_CHECK_EQ(a.data[4], 1);
    a.data[4] |= 2; /* textured, coordinate 0 -- and there is no triangle 0 */
    back = dec(&RSCACHE_MODEL_FORM_OB2_V1, &a, NULL);
    RSCACHE_CHECK(back == NULL);
    RSCache_ModelFree(back);
    free(a.data);
    RSCache_ModelFree(m);

    /* F2, order B: a coordinate byte naming triangle tc. */
    for( int f = 1; f < 4; f += 2 )
    {
        const struct RSCache_ModelForm* form = g_forms[f];
        int tried = 0;
        while( tried < 10 )
        {
            struct RSCache_Model* g = gen_model(form);
            if( g->textured_face_count == 0 )
            {
                RSCache_ModelFree(g);
                continue;
            }
            tried++;
            /* Find face 0's coordinate byte by encoding twice with it set to
             * two different values and diffing. */
            int tc = g->textured_face_count;
            g->face_texture_coords[0] = 0;
            struct bytes x = enc(form, g, NULL);
            g->face_texture_coords[0] = (int16_t)(tc - 1);
            struct bytes y = enc(form, g, NULL);
            RSCACHE_CHECK(x.size > 0 && x.size == y.size);
            uint32_t at = 0;
            int diffs = 0;
            for( uint32_t i = 0; x.size == y.size && i < x.size; i++ )
                if( x.data[i] != y.data[i] )
                {
                    at = i;
                    diffs++;
                }
            if( tc > 1 && diffs == 1 )
            {
                y.data[at] = (uint8_t)(tc + 1); /* coordinate tc */
                struct RSCache_Model* bad = dec(form, &y, NULL);
                RSCACHE_CHECK(bad == NULL);
                RSCache_ModelFree(bad);
            }
            free(x.data);
            free(y.data);
            RSCache_ModelFree(g);
        }
    }
}

/* ----------------------------------------------------------- F3 F5 F6 --- */

static void
test_misc(void)
{
    RSCACHE_TEST_GROUP("F3/F5/F6: copy, overflow, OB3 version byte");

    /* F3 */
    int copied = 0;
    for( int iter = 0; iter < 200 && copied < 20; iter++ )
    {
        struct RSCache_Model* m = gen_model(&RSCACHE_MODEL_FORM_OB3_V1);
        if( !m->texture_scale_x )
        {
            RSCache_ModelFree(m);
            continue;
        }
        copied++;
        struct RSCache_Model* c = RSCache_ModelNewCopy(m);
        char why[160] = "";
        RSCACHE_CHECK(model_canon_equal(m, c, &RSCACHE_MODEL_FORM_OB3_V1, why, sizeof(why)));
        RSCACHE_CHECK(c->texture_scale_x != NULL && c->texture_trans_v != NULL);
        RSCache_ModelFree(c);
        RSCache_ModelFree(m);
    }
    RSCACHE_CHECK(copied >= 10);

    /* F5: a delta that does not fit int (INT_MIN - INT_MAX) and one that
     * does not fit a smart: refused by every form, no signed overflow. */
    for( int f = 0; f < 4; f++ )
    {
        struct RSCache_Model* m = gen_plain(g_forms[f]);
        m->vertices_x[0] = INT_MAX;
        if( m->vertex_count > 1 )
            m->vertices_x[1] = INT_MIN;
        struct bytes a = enc(g_forms[f], m, NULL);
        RSCACHE_CHECK_EQ(a.size, 0u);
        free(a.data);
        RSCache_ModelFree(m);
    }

    /* F6: OB3 version 15 without a provenance reads back as 15 (widths and
     * vertex units depend on it). */
    for( ;; )
    {
        struct RSCache_Model* m = gen_model(&RSCACHE_MODEL_FORM_OB3_V1);
        if( m->format_version != 15 )
        {
            RSCache_ModelFree(m);
            continue;
        }
        struct bytes a = enc(&RSCACHE_MODEL_FORM_OB3_V1, m, NULL);
        struct RSCache_Model* back = a.size ? dec(&RSCACHE_MODEL_FORM_OB3_V1, &a, NULL) : NULL;
        RSCACHE_CHECK(back && back->format_version == 15);
        RSCache_ModelFree(back);
        free(a.data);

        /* And a layout without the byte refuses it rather than losing it. */
        struct bytes b = enc(&RSCACHE_MODEL_FORM_OB2_V1, m, NULL);
        RSCACHE_CHECK_EQ(b.size, 0u);
        free(b.data);
        RSCache_ModelFree(m);
        break;
    }

    /* F7: the RS2 dialect of FF FF has no trailing-flag block
     * (model_ob3_v1_has_trailing_flag). A file whose mapping ends on the
     * version byte or the trailer decodes, and one whose particle bit
     * announces a payload too short to be a flag block decodes too; both
     * re-encode byte for byte from their provenance. */
    RSCACHE_TEST_GROUP("F7: RS2 FF FF, no trailing-flag block");
    int rs2_plain = 0, rs2_particles = 0;
    for( int iter = 0; iter < 400 && (rs2_plain < 20 || rs2_particles < 20); iter++ )
    {
        struct RSCache_Model* m = gen_model(&RSCACHE_MODEL_FORM_OB3_V1);
        struct bytes osrs = enc(&RSCACHE_MODEL_FORM_OB3_V1, m, NULL);
        if( osrs.size == 0 )
        {
            free(osrs.data);
            RSCache_ModelFree(m);
            continue;
        }
        /* Without a provenance the encoder writes two zero bytes (B11's
         * minimal OldSchool structure) in front of the version byte. */
        int version_bytes = (osrs.data[osrs.size - 18] & 0x8) != 0 ? 1 : 0;
        uint32_t block_at = osrs.size - 23 - (uint32_t)version_bytes - 2;
        RSCACHE_CHECK_EQ(osrs.data[block_at], 0);
        RSCACHE_CHECK_EQ(osrs.data[block_at + 1], 0);

        struct bytes rs2 = { malloc(osrs.size), osrs.size - 2 };
        assert(rs2.data);
        memcpy(rs2.data, osrs.data, block_at);
        memcpy(rs2.data + block_at, osrs.data + block_at + 2, osrs.size - block_at - 2);

        bool particles = (iter & 1) != 0;
        struct bytes in = rs2;
        if( particles )
        {
            /* A non-zero first byte and fewer than 11 bytes: read as a flag
             * block it would run into the trailer. */
            static const uint8_t payload[5] = { 1, 0x12, 0x34, 0x56, 0x78 };
            in = splice(&rs2, block_at, payload, sizeof(payload));
            in.data[in.size - 18] |= 0x2;
        }

        struct RSCache_ModelProvenance* p = NULL;
        struct RSCache_Model* back = dec(&RSCACHE_MODEL_FORM_OB3_V1, &in, &p);
        RSCACHE_CHECK(back != NULL);
        if( back )
        {
            char why[160] = "";
            RSCACHE_CHECK(model_canon_equal(m, back, &RSCACHE_MODEL_FORM_OB3_V1, why, sizeof(why)));
            struct bytes again = enc(&RSCACHE_MODEL_FORM_OB3_V1, back, p);
            RSCACHE_CHECK(same_bytes(&in, &again));
            free(again.data);
            if( particles )
                rs2_particles++;
            else
                rs2_plain++;
        }
        RSCache_ModelFree(back);
        RSCache_ModelProvenanceFree(p);
        if( particles )
            free(in.data);
        free(rs2.data);
        free(osrs.data);
        RSCache_ModelFree(m);
    }
    RSCACHE_CHECK(rs2_plain >= 20);
    RSCACHE_CHECK(rs2_particles >= 20);
}

int
main(void)
{
    test_identity();
    test_m1_v3_767();
    test_m2_m4();
    test_m3();
    test_m5();
    test_m6_refusals();
    test_m7();
    test_m8();
    test_f1_f2();
    test_misc();
    return rscache_test_report("model-fixes");
}
