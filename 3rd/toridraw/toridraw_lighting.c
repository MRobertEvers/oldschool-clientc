#include "toridraw_lighting.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

/** Per-face unit-ish normal matching `calculate_vertex_normals` / RS lighting (<<8 / magnitude). */
static struct ToriDraw_Normal
lighting_flat_face_normal(
    vertexint_t* vertex_x,
    vertexint_t* vertex_y,
    vertexint_t* vertex_z,
    faceint_t* face_indices_a,
    faceint_t* face_indices_b,
    faceint_t* face_indices_c,
    int face)
{
    struct ToriDraw_Normal out = { 0 };

    int a = face_indices_a[face];
    int b = face_indices_b[face];
    int c = face_indices_c[face];

    int xa = vertex_x[a];
    int xb = vertex_x[b];
    int xc = vertex_x[c];

    int ya = vertex_y[a];
    int yb = vertex_y[b];
    int yc = vertex_y[c];

    int za = vertex_z[a];
    int zb = vertex_z[b];
    int zc = vertex_z[c];

    int dx_ab = xb - xa;
    int dy_ab = yb - ya;
    int dz_ab = zb - za;

    int dx_ac = xc - xa;
    int dy_ac = yc - ya;
    int dz_ac = zc - za;

    int normal_x = dy_ab * dz_ac - dy_ac * dz_ab;
    int normal_y = dz_ab * dx_ac - dz_ac * dx_ab;

    int nz;
    for( nz = dx_ab * dy_ac - dx_ac * dy_ab; normal_x > 8192 || normal_y > 8192 || nz > 8192 ||
                                             normal_x < -8192 || normal_y < -8192 || nz < -8192;
         nz >>= 0x1 )
    {
        normal_x >>= 0x1;
        normal_y >>= 0x1;
    }

    int normal_z = nz;

    int magnitude = sqrt(normal_x * normal_x + normal_y * normal_y + normal_z * normal_z);
    if( magnitude <= 0 )
        magnitude = 1;
    normal_x <<= 8;
    normal_y <<= 8;
    normal_z <<= 8;
    normal_x /= magnitude;
    normal_y /= magnitude;
    normal_z /= magnitude;

    out.x = (int16_t)normal_x;
    out.y = (int16_t)normal_y;
    out.z = (int16_t)normal_z;
    out.face_count = 1;
    return out;
}

static inline int
lighting_multiply_hsl16(
    int hsl,
    int scalar)
{
    // bottom 7 bits are multiplied by scalar.
    // i.e. The lightness is multiplied by the scalar,
    // then divided by 128
    scalar = scalar * (hsl & 0x7f) >> 7;
    if( scalar < 2 )
        scalar = 2;
    else if( scalar > 126 )
        scalar = 126;

    // The scalar is added to the top 9 bits of the hsl value
    // The bottom 7 bits are the lightness.
    return (hsl & 0xff80) + scalar;
}

/**
 * Doing this to simulate the "lighting shift" of older versions of OSRS.
 */
static inline int
lightness_clamped(int lightness)
{
    // For later revisions, this is 2.
    if( lightness < 32 )
        return 32;
    if( lightness > 126 )
        return 126;
    return lightness;
}

void
ToriDraw_CalculateVertexNormals(
    struct ToriDraw_Normal* vertex_normals,
    struct ToriDraw_Normal* face_normals,
    int vertex_count,
    faceint_t* face_indices_a,
    faceint_t* face_indices_b,
    faceint_t* face_indices_c,
    vertexint_t* vertex_x,
    vertexint_t* vertex_y,
    vertexint_t* vertex_z,
    int num_faces)
{
    for( int i = 0; i < num_faces; i++ )
    {
        int a = face_indices_a[i];
        int b = face_indices_b[i];
        int c = face_indices_c[i];
        assert(a < vertex_count);
        assert(b < vertex_count);
        assert(c < vertex_count);

        int xa = vertex_x[a];
        int xb = vertex_x[b];
        int xc = vertex_x[c];

        int ya = vertex_y[a];
        int yb = vertex_y[b];
        int yc = vertex_y[c];

        int za = vertex_z[a];
        int zb = vertex_z[b];
        int zc = vertex_z[c];

        int dx_ab = xb - xa;
        int dy_ab = yb - ya;
        int dz_ab = zb - za;

        int dx_ac = xc - xa;
        int dy_ac = yc - ya;
        int dz_ac = zc - za;

        // Cross Product of vectors AB and AC
        int normal_x = dy_ab * dz_ac - dy_ac * dz_ab;
        int normal_y = dz_ab * dx_ac - dz_ac * dx_ab;
        // int normal_z = dx_ab * dy_ac - dx_ac * dy_ab;

        int nz;
        for( nz = dx_ab * dy_ac - dx_ac * dy_ab; normal_x > 8192 || normal_y > 8192 || nz > 8192 ||
                                                 normal_x < -8192 || normal_y < -8192 || nz < -8192;
             nz >>= 0x1 )
        {
            normal_x >>= 0x1;
            normal_y >>= 0x1;
        }

        int normal_z = nz;

        int magnitude = sqrt(normal_x * normal_x + normal_y * normal_y + normal_z * normal_z);
        if( magnitude <= 0 )
            magnitude = 1;
        /* A multiply, not <<= 8: the normal is often negative, and a left
         * shift of a negative int is undefined. Same instruction. */
        normal_x *= 256;
        normal_y *= 256;
        normal_z *= 256;
        normal_x /= magnitude;
        normal_y /= magnitude;
        normal_z /= magnitude;

        vertex_normals[a].x += normal_x;
        vertex_normals[a].y += normal_y;
        vertex_normals[a].z += normal_z;
        vertex_normals[a].face_count++;

        vertex_normals[b].x += normal_x;
        vertex_normals[b].y += normal_y;
        vertex_normals[b].z += normal_z;
        vertex_normals[b].face_count++;

        vertex_normals[c].x += normal_x;
        vertex_normals[c].y += normal_y;
        vertex_normals[c].z += normal_z;
        vertex_normals[c].face_count++;

        if( face_normals )
        {
            face_normals[i].x = (int16_t)normal_x;
            face_normals[i].y = (int16_t)normal_y;
            face_normals[i].z = (int16_t)normal_z;
            face_normals[i].face_count = 1;
        }
    }
}

static inline void
lighting_clamp_textured_vertex_colors(
    hsl16_t* face_colors_a_hsl16,
    hsl16_t* face_colors_b_hsl16,
    hsl16_t* face_colors_c_hsl16,
    faceint_t* face_textures,
    int num_faces)
{
    assert(face_textures);

    for( int i = 0; i < num_faces; i++ )
    {
        if( face_textures[i] == -1 )
            continue;

        face_colors_a_hsl16[i] = (hsl16_t)(face_colors_a_hsl16[i] & 0x7F);
        face_colors_b_hsl16[i] = (hsl16_t)(face_colors_b_hsl16[i] & 0x7F);
        if( face_colors_c_hsl16[i] != TORIDRAWHSL16_FLAT &&
            face_colors_c_hsl16[i] != TORIDRAWHSL16_HIDDEN )
            face_colors_c_hsl16[i] = (hsl16_t)(face_colors_c_hsl16[i] & 0x7F);
    }
}

void
ToriDraw_ApplyLighting(
    hsl16_t* face_colors_a_hsl16,
    hsl16_t* face_colors_b_hsl16,
    hsl16_t* face_colors_c_hsl16,
    struct ToriDraw_Normal* vertex_normals,
    struct ToriDraw_Normal* face_normals,
    faceint_t* face_indices_a,
    faceint_t* face_indices_b,
    faceint_t* face_indices_c,
    int num_faces,
    const hsl16_t* face_colors_hsl16, // The flat color.
    alphaint_t* face_alphas,
    faceint_t* face_textures,
    struct ToriDraw_FaceInfos face_infos,
    int light_ambient,
    int light_attenuation,
    int lightsrc_x,
    int lightsrc_y,
    int lightsrc_z,
    vertexint_t* vertex_x,
    vertexint_t* vertex_y,
    vertexint_t* vertex_z)
{
    int lightness;
    for( int i = 0; i < num_faces; i++ )
    {
        // See modelData.light in rs-map-viewer.
        // Then, hsl = -2 means to skip drawing the face.
        // TODO: How to organize this?
        // For textured models, -2 is used as a "skip face" color.

        // TODO: How to organize this.
        // See here
        // /Users/matthewevers/Documents/git_repos/rs-map-viewer/src/rs/model/ModelData.ts
        // .light

        // and
        // /Users/matthewevers/Documents/git_repos/rs-map-viewer/src/mapviewer/webgl/buffer/SceneBuffer.ts
        // getModelFaces

        // and
        // /Users/matthewevers/Documents/git_repos/OS1/src/main/java/jagex3/dash3d/ModelUnlit.java
        // .draw:1018

        // and
        // OS1
        // 	public final ModelUnlit calculateNormals(int arg0, int arg1, int arg2, int arg3, int
        // arg4) {

        /* Packed and clamped: anything the cache stored outside 0..3 is a
         * 2 here, which hides the face exactly as the old catch-all did. */
        int type = ToriDraw_FaceInfosTypeAt(face_infos, i);

        /* Cache alphas are transparency bytes (0 opaque … 255 hidden). The
         * reference stores them in an Int8Array, so raw 255/254 read back as
         * -1/-2 and override the render type. Storage here is uint8_t, so
         * re-interpret as signed before the special-case checks. */
        int alpha = 0;
        if( face_alphas )
            alpha = (int)(int8_t)face_alphas[i];

        int textureid = -1;
        if( face_textures )
            textureid = face_textures[i];

        if( alpha == -2 )
            type = 3;

        if( alpha == -1 )
            type = 2;

        int color_flat_hsl16 = face_colors_hsl16 ? (int)face_colors_hsl16[i] : 0;
        int a = face_indices_a[i];
        int b = face_indices_b[i];
        int c = face_indices_c[i];

        struct ToriDraw_Normal* n = NULL;

        if( textureid == -1 )
        {
            if( type == 0 )
            {
                n = &vertex_normals[a];
                assert(n->face_count > 0);
                //     // dot product of normal and light vector
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);

                face_colors_a_hsl16[i] =
                    (hsl16_t)lighting_multiply_hsl16(color_flat_hsl16, lightness);

                n = &vertex_normals[b];
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);

                face_colors_b_hsl16[i] =
                    (hsl16_t)lighting_multiply_hsl16(color_flat_hsl16, lightness);

                n = &vertex_normals[c];
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);

                face_colors_c_hsl16[i] =
                    (hsl16_t)lighting_multiply_hsl16(color_flat_hsl16, lightness);
            }
            else if( type == 1 )
            {
                struct ToriDraw_Normal computed_fn;
                if( face_normals )
                    n = &face_normals[i];
                else
                {
                    assert(vertex_x && vertex_y && vertex_z);
                    computed_fn = lighting_flat_face_normal(
                        vertex_x,
                        vertex_y,
                        vertex_z,
                        face_indices_a,
                        face_indices_b,
                        face_indices_c,
                        i);
                    n = &computed_fn;
                }

                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation + (light_attenuation >> 1));

                face_colors_a_hsl16[i] =
                    (hsl16_t)lighting_multiply_hsl16(color_flat_hsl16, lightness);
                face_colors_c_hsl16[i] = TORIDRAWHSL16_FLAT;
            }
            else if( type == 2 )
            {
                face_colors_c_hsl16[i] = TORIDRAWHSL16_HIDDEN;
            }
            else if( type == 3 )
            {
                /* Untextured type 3 (cache alpha 254) is flat *black*, not
                 * hidden — the reference writes colour 128 and the flat
                 * sentinel, not the hidden one (deob class136:506-508). The
                 * raster still drops it on the alpha rule below, so nothing
                 * new is drawn; what changes is that the face keeps its
                 * identity as visible geometry, and the per-face pick hit
                 * tests it the way the reference does. HIDDEN here made those
                 * faces silently unclickable.
                 *
                 * 128 is black in the pallette. */
                face_colors_a_hsl16[i] = (hsl16_t)128;
                face_colors_c_hsl16[i] = TORIDRAWHSL16_FLAT;
            }
            else
            {
                /* Reference ModelData.light(): any other render type hides. */
                face_colors_c_hsl16[i] = TORIDRAWHSL16_HIDDEN;
            }
        }
        else
        {
            // Textured faces.
            if( type == 0 )
            {
                n = &vertex_normals[a];
                assert(n->face_count > 0);

                //     // dot product of normal and light vector
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);

                face_colors_a_hsl16[i] = (hsl16_t)lightness_clamped(lightness);

                n = &vertex_normals[b];
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);
                face_colors_b_hsl16[i] = (hsl16_t)lightness_clamped(lightness);

                n = &vertex_normals[c];
                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation * n->face_count);
                face_colors_c_hsl16[i] = (hsl16_t)lightness_clamped(lightness);
            }
            else if( type == 1 )
            {
                struct ToriDraw_Normal computed_fn;
                if( face_normals )
                    n = &face_normals[i];
                else
                {
                    assert(vertex_x && vertex_y && vertex_z);
                    computed_fn = lighting_flat_face_normal(
                        vertex_x,
                        vertex_y,
                        vertex_z,
                        face_indices_a,
                        face_indices_b,
                        face_indices_c,
                        i);
                    n = &computed_fn;
                }

                lightness =
                    light_ambient + (lightsrc_x * n->x + lightsrc_y * n->y + lightsrc_z * n->z) /
                                        (light_attenuation + (light_attenuation >> 1));

                face_colors_a_hsl16[i] = (hsl16_t)lightness_clamped(lightness);
                face_colors_c_hsl16[i] = TORIDRAWHSL16_FLAT;
            }
            else if( type == 2 )
            {
                face_colors_c_hsl16[i] = TORIDRAWHSL16_HIDDEN;
            }
            else if( type == 3 )
            {
                face_colors_c_hsl16[i] = TORIDRAWHSL16_HIDDEN;
            }
            else
            {
                face_colors_c_hsl16[i] = TORIDRAWHSL16_HIDDEN;
            }
        }
    }

    /* Whether the model HAS textures is decided here; an untextured model has
     * no face_textures array and nothing to clamp. */
    if( face_textures )
        lighting_clamp_textured_vertex_colors(
            face_colors_a_hsl16,
            face_colors_b_hsl16,
            face_colors_c_hsl16,
            face_textures,
            num_faces);
}