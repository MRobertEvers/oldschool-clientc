#ifndef TRSPK_ES2_SHADERS_H
#define TRSPK_ES2_SHADERS_H

/*
 * GLSL ES 1.00, and deliberately as little of it as possible.
 *
 * ## The world
 *
 * One atlas, bound once per pass. A vertex carries its face's LOCAL texture
 * coordinate and a four-byte word saying which tile and how the texture
 * scrolls; the fragment shader wraps, clamps and maps that into the tile.
 * That is the GL3 renderer's sampling formula (its fragment.glsl), with two
 * differences that are about cost rather than result:
 *
 *   - the tile is resolved on the CPU at bake and arrives as two bytes, so
 *     there is no per-fragment slot division;
 *   - the scroll is added in the VERTEX shader. The offset is uniform across
 *     a face, so adding it per corner is exact, and the fragment shader only
 *     has to wrap the axes that scroll -- which it does with a mix() against
 *     a per-vertex flag rather than a branch.
 *   - no vertex carries its scroll: the shader reads its TILE's from
 *     u_tile_anim (tile 0, the white one, is always still), the
 *     scroll table (256 tiles, one exact float each, anim_u + 256 * anim_v,
 *     four to a vec4: 64 of the 128 vectors GLES2 guarantees a vertex
 *     shader). A texture that lands after its faces were baked changes the
 *     table, never the bake (es2_core.h, tile_anim). GLSL ES 1.00 lets a
 *     VERTEX shader index a uniform array with any expression (Appendix A).
 *
 * The clamp to [0.008, 0.992] and the unconditional fract() on v are the GL3
 * formula verbatim: that is the parity reference, and the tile margin is what
 * keeps a linear-interpolated coordinate from sampling the neighbouring tile.
 *
 * Two fragment variants, split on `discard`:
 *
 *   plain    no discard at all. Tile-based mobile GPUs keep early depth
 *            rejection only for draws whose shader cannot discard, so the
 *            bulk opaque world pass uses this one.
 *   cutout   discards fragments whose alpha is below 1/255 -- the alpha test
 *            D3D9 runs (ALPHAREF 1, GREATEREQUAL). Cutout textures, the
 *            blended pass, the painter path and every UI draw use it.
 *
 * ## The UI
 *
 * The 2D vertex carries (x, y, w): w is 1 for every ordinary quad and the
 * view depth for a widget-model triangle. Multiplying x and y back up by w
 * makes the hardware's perspective divide land the vertex at (x, y) while its
 * varyings interpolate with 1/w -- D3D9's XYZRHW vertex, and what keeps a
 * chathead's texture from swimming. UI textures are sampled at their final
 * coordinates; nothing in the UI scrolls.
 *
 * Attribute locations are fixed (ES2_ATTRIB_*) and identical across the
 * programs, so switching program never means re-enabling arrays.
 */

/* clang-format off */

/* 128 / 2048: one tile's extent in atlas coordinates. Spelled once here and
 * checked against the atlas constants in the core. */
#define ES2_SHADER_ATLAS_CELL "0.0625"

#define ES2_FRAGMENT_PRECISION_PREAMBLE \
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n" \
    "precision highp float;\n" \
    "#else\n" \
    "precision mediump float;\n" \
    "#endif\n"

/*
 * The 16-byte vertex (struct TRSPK_VertexGLES2V16): a_position is four
 * GL_SHORTs, x y z and the atlas tile; a_texcoord two GL_SHORTs in s3.11.
 * No integer attributes in GLSL ES 1.00, so they arrive as floats -- exact,
 * all of them, and the arithmetic on them below (floor, the multiplies by
 * powers of two, a subtraction) stays exact at the highp every ES2 vertex
 * shader has. The fragment shader gets what it always got.
 *
 * u_zone_origin is where a ZONE's vertices are placed (core/trspk_zone.h):
 * its origin less the presented window's base, a uniform (never a constant
 * attribute: es3_shaders.h ES3_WORLD_ZONE_ORIGIN says why) the renderer sets as
 * it points the attributes at a zone's buffer and zeroes for every other
 * binding (es2_zone_origin_apply). The sum
 * stays an exact integer: the origin is a multiple of 1,024 and a scene a few
 * tens of thousands of units across.
 *
 * u_clock.y is the player's brightness (toridraw_brightness.h): the exponent
 * from an untextured face's colour at the default one, which the vertices hold,
 * and 0 at the default: then it is not touched. (A level of 0..255 stands for
 * itself and a half, for it was cut off when it was made.) A texture's texels are
 * sent anew instead: the white tile, 0, is the one of a face that has none.
 */
static const char* const es2_world_vertex_shader =
    "attribute vec4 a_position;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_color;\n"
    "uniform vec3 u_zone_origin;\n"
    "uniform mat4 u_matrix;\n"
    "uniform vec2 u_clock;\n"
    "uniform vec4 u_tile_anim[64];\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec2 v_tile;\n"
    "varying vec2 v_wrap;\n"
    "vec3 es2_brightened(vec3 color) {\n"
    "    vec3 level = floor(pow((color * 255.0 + 0.5) / 256.0, vec3(u_clock.y)) * 256.0);\n"
    "    return level / 255.0 * step(0.001, color);\n"
    "}\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position.xyz + u_zone_origin, 1.0);\n"
    "    v_color = a_color;\n"
    "    float tile = a_position.w;\n"
    "    if (u_clock.y > 0.0 && tile < 0.5) v_color.rgb = es2_brightened(a_color.rgb);\n"
    "    float word = floor(tile * 0.25);\n"
    "    vec4 lane = vec4(equal(vec4(tile - word * 4.0), vec4(0.0, 1.0, 2.0, 3.0)));\n"
    "    float pair = dot(u_tile_anim[int(word)], lane);\n"
    "    float v = floor(pair * (1.0 / 256.0));\n"
    "    vec2 anim = (vec2(pair - v * 256.0, v) - 128.0) * (1.0 / 128.0);\n"
    "    v_texcoord = a_texcoord * (1.0 / 2048.0) + u_clock.x * anim;\n"
    "    v_wrap = step(0.001, abs(anim));\n"
    "    float row = floor(tile * (1.0 / 16.0));\n"
    "    v_tile = vec2(tile - row * 16.0, row) * " ES2_SHADER_ATLAS_CELL ";\n"
    "}\n";

#define ES2_WORLD_FRAGMENT_SAMPLE \
    "    vec2 local = mix(v_texcoord, fract(v_texcoord), v_wrap);\n" \
    "    local.x = clamp(local.x, 0.008, 0.992);\n" \
    "    local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "    vec4 c = v_color * texture2D(s_texture, v_tile + local * " ES2_SHADER_ATLAS_CELL ");\n"

static const char* const es2_world_plain_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec2 v_tile;\n"
    "varying vec2 v_wrap;\n"
    "void main() {\n"
    ES2_WORLD_FRAGMENT_SAMPLE
    "    gl_FragColor = c;\n"
    "}\n";

static const char* const es2_world_cutout_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec2 v_tile;\n"
    "varying vec2 v_wrap;\n"
    "void main() {\n"
    ES2_WORLD_FRAGMENT_SAMPLE
    "    if (c.a < 0.002) discard;\n"
    "    gl_FragColor = c;\n"
    "}\n";

/* Slot zero is an opaque white tile. All three vertices of a face carry
 * the same tile, so untextured faces can return their interpolated colour. */
#define ES2_WORLD_FRAGMENT_FAST_SAMPLE \
    "    vec4 c;\n" \
    "    if (v_tile.x == 0.0 && v_tile.y == 0.0) { c = v_color; }\n" \
    "    else {\n" \
    "        vec2 local = mix(v_texcoord, fract(v_texcoord), v_wrap);\n" \
    "        local.x = clamp(local.x, 0.008, 0.992);\n" \
    "        local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "        c = v_color * texture2D(s_texture, v_tile + local * " ES2_SHADER_ATLAS_CELL ");\n" \
    "    }\n"
static const char* const es2_world_fast_plain_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\nvarying vec4 v_color;\nvarying vec2 v_texcoord;\nvarying vec2 v_tile;\nvarying vec2 v_wrap;\nvoid main() {\n"
    ES2_WORLD_FRAGMENT_FAST_SAMPLE
    "    gl_FragColor = c;\n}\n";
static const char* const es2_world_fast_cutout_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\nvarying vec4 v_color;\nvarying vec2 v_texcoord;\nvarying vec2 v_tile;\nvarying vec2 v_wrap;\nvoid main() {\n"
    ES2_WORLD_FRAGMENT_FAST_SAMPLE
    "    if (c.a < 0.002) discard;\n    gl_FragColor = c;\n}\n";

/*
 * a_texinfo is the per-vertex sampler select (struct ES2VertexUI.sel): 0 the
 * sprite atlas (s_texture, unit 0), 1 the batch's texture (s_mask, unit 1 --
 * the name is the linker's convention for "the unit-1 sampler", see
 * es2_link_program), 2 flat colour. Both textures are sampled and mixed
 * rather than branched on: the select is constant across a quad, and two
 * fetches are cheaper on this class of GPU than a divergent branch would be
 * where it is not. It is what lets text, sprites and fills share one draw.
 */
static const char* const es2_ui_vertex_shader =
    "attribute vec3 a_position;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_color;\n"
    "attribute float a_texinfo;\n"
    "uniform mat4 u_matrix;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying float v_sel;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position.xy * a_position.z, 0.0, a_position.z);\n"
    "    v_color = a_color;\n"
    "    v_texcoord = a_texcoord;\n"
    "    v_sel = a_texinfo;\n"
    "}\n";

static const char* const es2_ui_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform sampler2D s_mask;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying float v_sel;\n"
    "void main() {\n"
    "    vec4 t = mix(texture2D(s_texture, v_texcoord), texture2D(s_mask, v_texcoord),\n"
    "                 clamp(v_sel, 0.0, 1.0));\n"
    "    vec4 c = v_color * mix(t, vec4(1.0), step(1.5, v_sel));\n"
    "    if (c.a < 0.002) discard;\n"
    "    gl_FragColor = c;\n"
    "}\n";

/*
 * The rotated, masked chrome sprites (minimap, compass): the source is sampled
 * through the rotated quad and the mask axis-aligned over the destination box.
 * u_mask_invert selects which side of the mask is the window, the way D3D9's
 * D3DTA_COMPLEMENT did on its second texture stage.
 */
static const char* const es2_rotmask_vertex_shader =
    "attribute vec3 a_position;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_color;\n"
    "attribute vec2 a_mask_texcoord;\n"
    "uniform mat4 u_matrix;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec2 v_mask_texcoord;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position.xy, 0.0, 1.0);\n"
    "    v_color = a_color;\n"
    "    v_texcoord = a_texcoord;\n"
    "    v_mask_texcoord = a_mask_texcoord;\n"
    "}\n";

static const char* const es2_rotmask_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform sampler2D s_mask;\n"
    "uniform float u_mask_invert;\n"
    "varying vec4 v_color;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec2 v_mask_texcoord;\n"
    "void main() {\n"
    "    vec4 c = v_color * texture2D(s_texture, v_texcoord);\n"
    "    float m = texture2D(s_mask, v_mask_texcoord).a;\n"
    "    c.a *= mix(m, 1.0 - m, u_mask_invert);\n"
    "    if (c.a < 0.002) discard;\n"
    "    gl_FragColor = c;\n"
    "}\n";

/*
 * Client scaling's present: the offscreen frame sampled onto the output rect.
 * Positions are clip space; alpha is forced opaque because the direct path
 * shows the colour whatever the frame's alpha channel holds.
 */
static const char* const es2_present_vertex_shader =
    "attribute vec3 a_position;\n"
    "attribute vec2 a_texcoord;\n"
    "varying vec2 v_texcoord;\n"
    "void main() {\n"
    "    gl_Position = vec4(a_position.xy, 0.0, 1.0);\n"
    "    v_texcoord = a_texcoord;\n"
    "}\n";

static const char* const es2_present_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "varying vec2 v_texcoord;\n"
    "void main() {\n"
    "    gl_FragColor = vec4(texture2D(s_texture, v_texcoord).rgb, 1.0);\n"
    "}\n";

/*
 * The interface layer composite (es2_ui_layer_composite): one quad over the
 * output rect sampling the layout-sized, premultiplied interface picture. The
 * vertex shader is the present's. u_filter 1 is linear (the texture's own
 * GL_LINEAR); 2 is Catmull-Rom bicubic over the 4x4 texel centres around the
 * sample, with the texture GL_NEAREST. Catmull-Rom overshoots, so the result
 * is clamped back into premultiplied range: alpha in [0,1], colour <= alpha.
 *
 * GLSL ES 1.00: the loops have constant bounds, and indexing a vec4 by a loop
 * index is a constant-index-expression (Appendix A), so WebGL1 accepts it.
 * u_filter is a float, compared with a margin, so no integer uniform meets
 * mediump rounding.
 */
static const char* const es2_ui_composite_fragment_shader =
    ES2_FRAGMENT_PRECISION_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform vec2 u_size;\n"
    "uniform float u_filter;\n"
    "varying vec2 v_texcoord;\n"
    "vec4 cr_weights(float t) {\n"
    "    float t2 = t * t;\n"
    "    float t3 = t2 * t;\n"
    "    return vec4(-0.5 * t3 + t2 - 0.5 * t,\n"
    "                1.5 * t3 - 2.5 * t2 + 1.0,\n"
    "                -1.5 * t3 + 2.0 * t2 + 0.5 * t,\n"
    "                0.5 * t3 - 0.5 * t2);\n"
    "}\n"
    "void main() {\n"
    "    vec4 c;\n"
    "    if (u_filter > 1.5) {\n"
    "        vec2 p = v_texcoord * u_size - 0.5;\n"
    "        vec2 base = floor(p);\n"
    "        vec2 f = p - base;\n"
    "        vec4 wx = cr_weights(f.x);\n"
    "        vec4 wy = cr_weights(f.y);\n"
    "        c = vec4(0.0);\n"
    "        for (int j = 0; j < 4; j++) {\n"
    "            vec4 row = vec4(0.0);\n"
    "            for (int i = 0; i < 4; i++) {\n"
    "                vec2 texel = clamp(base + vec2(float(i - 1), float(j - 1)),\n"
    "                                   vec2(0.0), u_size - 1.0);\n"
    "                row += texture2D(s_texture, (texel + 0.5) / u_size) * wx[i];\n"
    "            }\n"
    "            c += row * wy[j];\n"
    "        }\n"
    "        c.a = clamp(c.a, 0.0, 1.0);\n"
    "        c.rgb = clamp(c.rgb, vec3(0.0), vec3(c.a));\n"
    "    } else {\n"
    "        c = texture2D(s_texture, v_texcoord);\n"
    "    }\n"
    "    if (c.a < 0.002) discard;\n"
    "    gl_FragColor = c;\n"
    "}\n";

/* clang-format on */

#endif
