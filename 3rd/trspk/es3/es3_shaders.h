#ifndef TRSPK_ES3_SHADERS_H
#define TRSPK_ES3_SHADERS_H

/*
 * GLSL ES 3.00 -- the version a WebGL2 context compiles.
 *
 * Every program here is the GLES2 renderer's program
 * (platform_androidarmv7_renderer_opengles2_shaders.h) expressed in ES 3.00 and using the
 * three things ES 1.00 does not have:
 *
 *   layout(location = N) in    the attribute index is declared in the
 *                              shader, so no glBindAttribLocation before
 *                              the link and no chance of two programs
 *                              disagreeing about slot 3.
 *   uniform WorldBlock         the world pass's matrix and clock in one
 *                              std140 block bound to binding point 0. On
 *                              ES2 a uniform belongs to a PROGRAM object,
 *                              so the matrix has to be re-sent to each of
 *                              the four world programs; here the pass
 *                              uploads it once and all four read it.
 *   uvec4 texinfo              the tile/scroll word arrives as integers
 *                              (glVertexAttribIPointer) instead of four
 *                              normalised floats the shader has to scale
 *                              back up by 255.
 *
 * The sampling formula, the two fragment variants and the perspective
 * trick below are unchanged from the ES2 renderer, deliberately: they are
 * the parity reference, and a picture that differs between the two lanes is
 * a bug in one of them.
 *
 * ## The world
 *
 * One atlas, bound once per pass. A vertex carries its face's LOCAL texture
 * coordinate and which tile (the Sailing vertex also a four-byte word saying
 * how the texture scrolls; the others read the tile's scroll from the table);
 * the fragment shader wraps, clamps and maps that into the tile.
 * The clamp to [0.008, 0.992] and the unconditional fract() on v are the
 * GL3 formula verbatim, and the tile margin is what keeps a
 * linear-interpolated coordinate from sampling the neighbouring tile.
 *
 * Two fragment variants, split on `discard`:
 *
 *   plain    no discard at all, so the hardware keeps early depth rejection
 *            for the bulk opaque world pass.
 *   cutout   discards fragments whose alpha is below 1/255 -- the alpha test
 *            D3D9 runs (ALPHAREF 1, GREATEREQUAL). Cutout textures, the
 *            blended pass, the painter path and every UI draw use it.
 *
 * ## The UI
 *
 * The 2D vertex carries (x, y, w): w is 1 for every ordinary quad and the
 * view depth for a widget-model triangle. Multiplying x and y back up by w
 * makes the hardware's perspective divide land the vertex at (x, y) while
 * its varyings interpolate with 1/w -- D3D9's XYZRHW vertex, and what keeps
 * a chathead's texture from swimming.
 */

/* clang-format off */

/* 128 / 2048: one tile's extent in atlas coordinates. Spelled once here and
 * checked against the atlas constants in the core. */
#define ES3_SHADER_ATLAS_CELL "0.0625"

/* The binding point the world block is attached to, spelled in both the
 * shader text and es3_link_program. */
#define ES3_WORLD_BLOCK_BINDING 0

#define ES3_VERTEX_PREAMBLE "#version 300 es\n"

#define ES3_FRAGMENT_PREAMBLE \
    "#version 300 es\n" \
    "precision highp float;\n" \
    "precision highp sampler2D;\n"

/*
 * The world uniform block, std140, shared by all four world programs.
 * `u_clock` is the texture animation clock in ticks; std140 pads the block
 * to a vec4 boundary, and the padding is named so both halves of the ABI
 * are visible (es3_world_block_upload writes exactly this).
 */
/*
 * The player's brightness (toridraw_brightness.h). The vertices hold an
 * untextured face's colour as it is at the default one; u_clock_pad.z is the
 * exponent from there, and 0 at the default: then it is not touched. (A level of
 * 0..255 stands for itself and a half, for it was cut off when it was made.) A
 * texture's texels are sent anew instead: the white tile, 0, is the one of a
 * face that has none.
 */
#define ES3_WORLD_BRIGHTNESS \
    "#define u_brightness (u_clock_pad.z)\n" \
    "vec3 es3_brightened(vec3 color) {\n" \
    "    vec3 level = floor(pow((color * 255.0 + 0.5) / 256.0, vec3(u_brightness)) * 256.0);\n" \
    "    return level / 255.0 * step(0.001, color);\n" \
    "}\n"

#define ES3_WORLD_BLOCK \
    "layout(std140) uniform WorldBlock {\n" \
    "    mat4 u_matrix;\n" \
    "    vec4 u_clock_pad;\n" \
    "    vec4 u_eye_unused;\n" \
    "    uvec4 u_tile_anim[32];\n" \
    "};\n" \
    "#define u_clock (u_clock_pad.x)\n" \
    ES3_WORLD_BRIGHTNESS \
    "vec2 es3_cell_anim(uint tile) {\n" \
    "    uint word = u_tile_anim[tile >> 3u][(tile >> 1u) & 3u];\n" \
    "    uint pair = (word >> ((tile & 1u) * 16u)) & 65535u;\n" \
    "    return (vec2(float(pair & 255u), float(pair >> 8u)) - 128.0) * (1.0 / 128.0);\n" \
    "}\n" \
    "vec2 es3_tile_anim(uvec4 info) {\n" \
    "    if (info.z != 255u || info.w != 255u) return (vec2(info.zw) - 128.0) * (1.0 / 128.0);\n" \
    "    return es3_cell_anim(info.y * 16u + info.x);\n" \
    "}\n"

/*
 * Where a ZONE's vertices are placed (core/trspk_zone.h): its origin less the
 * presented window's base, a uniform the renderer sets as it binds a zone's
 * buffer and zeroes for every other binding (es3_zone_origin_apply). The
 * position stays an exact integer: the origin is a multiple of 1,024.
 *
 * A uniform, never a constant attribute (one that is never enabled as an array):
 * Adreno 320's driver writes a constant attribute out for every vertex between
 * the first and the last a draw names, at every draw, into memory it takes from
 * the kernel. 600 draws of a far view: 115 ms and 20,000 page faults a second
 * that way, 8.5 ms and 230 this way (Moto X, painter, 2026-12-29).
 */
#define ES3_WORLD_ZONE_ORIGIN "uniform vec3 u_zone_origin;\n"

/*
 * The painter's and the depth renderer's world vertex: the 16-byte one the
 * WebGL1 / GLES2 renderer bakes (struct TRSPK_VertexGLES2V16, gles2/
 * gles2_os1_vertex.h). a_pos is x, y, z and the atlas tile (row * 16 + col,
 * 0 the white one) as four int16 read as INTEGERS (glVertexAttribIPointer),
 * so the position reaches the matrix as the exact integer it was baked from;
 * a_texcoord is the face's local texcoord in s3.11 (GL_SHORT, unnormalized).
 * No vertex carries its scroll: it is the tile's, from u_tile_anim (tile 0 is
 * never a texture's and stays still), as on the ES2 lane.
 */
static const char* const es3_world_vertex_shader =
    ES3_VERTEX_PREAMBLE
    "layout(location = 0) in ivec4 a_pos;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "layout(location = 2) in vec4 a_color;\n"
    ES3_WORLD_ZONE_ORIGIN
    ES3_WORLD_BLOCK
    "out vec4 v_color;\n"
    "out vec2 v_texcoord;\n"
    "out vec2 v_tile;\n"
    "out vec2 v_wrap;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(vec3(a_pos.xyz) + u_zone_origin, 1.0);\n"
    "    v_color = a_color;\n"
    "    uint tile = uint(a_pos.w) & 255u;\n"
    "    if (u_brightness > 0.0 && tile == 0u) v_color.rgb = es3_brightened(a_color.rgb);\n"
    "    vec2 anim = es3_cell_anim(tile);\n"
    "    v_texcoord = a_texcoord * (1.0 / 2048.0) + u_clock * anim;\n"
    "    v_wrap = step(0.001, abs(anim));\n"
    "    v_tile = vec2(float(tile & 15u), float(tile >> 4u)) * " ES3_SHADER_ATLAS_CELL ";\n"
    "}\n";

#define ES3_WORLD_FRAGMENT_IN \
    "uniform sampler2D s_texture;\n" \
    "in vec4 v_color;\n" \
    "in vec2 v_texcoord;\n" \
    "in vec2 v_tile;\n" \
    "in vec2 v_wrap;\n" \
    "out vec4 fragColor;\n"

#define ES3_WORLD_FRAGMENT_SAMPLE \
    "    vec2 local = mix(v_texcoord, fract(v_texcoord), v_wrap);\n" \
    "    local.x = clamp(local.x, 0.008, 0.992);\n" \
    "    local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "    vec4 c = v_color * texture(s_texture, v_tile + local * " ES3_SHADER_ATLAS_CELL ");\n"

static const char* const es3_world_plain_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_FRAGMENT_SAMPLE
    "    fragColor = c;\n"
    "}\n";

static const char* const es3_world_cutout_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_FRAGMENT_SAMPLE
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

/* Slot zero is an opaque white tile. All three vertices of a face carry
 * the same tile, so untextured faces can return their interpolated colour
 * without a texture fetch at all. */
#define ES3_WORLD_FRAGMENT_FAST_SAMPLE \
    "    vec4 c;\n" \
    "    if (v_tile.x == 0.0 && v_tile.y == 0.0) { c = v_color; }\n" \
    "    else {\n" \
    "        vec2 local = mix(v_texcoord, fract(v_texcoord), v_wrap);\n" \
    "        local.x = clamp(local.x, 0.008, 0.992);\n" \
    "        local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "        c = v_color * texture(s_texture, v_tile + local * " ES3_SHADER_ATLAS_CELL ");\n" \
    "    }\n"

static const char* const es3_world_fast_plain_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_FRAGMENT_FAST_SAMPLE
    "    fragColor = c;\n"
    "}\n";

static const char* const es3_world_fast_cutout_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_FRAGMENT_FAST_SAMPLE
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

/*
 * The WebGL 2 (Sailing OSRS) renderer's world vertex stage:
 * es3_world_vertex_shader, plus the rev-241 client's depth key (docs/archive/2026-10/toridraw_rszbuffer.md).
 *
 * The client keys each corner at
 *
 *     key = 150.75377 / ((z - 2*bias - 75) * 1.0100503) + 1.0100503
 *
 * where z is the corner's camera depth and bias its face's
 * RSCache_Model.face_z_offsets byte (a_bias), and interpolates the key
 * linearly across the screen. Larger is nearer; its buffer clears to 0 and
 * a pixel is written only where its key is strictly greater.
 *
 * NDC depth is what the hardware interpolates linearly across the screen, so
 * writing an affine map of the key there per vertex gives every pixel the
 * client's key (up to the map), and the depth test keeps the early rejection
 * a written gl_FragDepth would lose. The renderer clears to 0 and tests
 * GL_GREATER, so window depth = key / KEY_MAX keeps the client's order and
 * its tie rule.
 *
 * KEY_MAX is the key at z = 76, one unit past the formula's pole at 75.
 * Nearer corners -- and any a large bias pulls there -- clamp to window depth
 * 1, the nearest there is. Corners at or inside the pole get the negative
 * key the client gives them, below the cleared 0, which never wins, and the
 * hardware clips those below NDC -1: the client draws nothing that near
 * either. The projection puts camera depth in clip w (es3_zbuffer_setup_projection).
 *
 * u_clock_pad.y is 0 for a pass that cannot be keyed this way (a parallel
 * projection has no depth in w): the matrix's own depth row stands, and the
 * renderer tests it the standard way for that pass.
 */
static const char* const es3_world_os235sailing_vertex_shader =
    ES3_VERTEX_PREAMBLE
    "layout(location = 0) in vec3 a_position;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "layout(location = 2) in vec4 a_color;\n"
    "layout(location = 3) in uvec4 a_texinfo;\n"
    "layout(location = 4) in int a_bias;\n"
    ES3_WORLD_ZONE_ORIGIN
    ES3_WORLD_BLOCK
    "out vec4 v_color;\n"
    "out vec2 v_texcoord;\n"
    "out vec2 v_tile;\n"
    "out vec2 v_wrap;\n"
    "const float KEY_MAX = 150.75377 / 1.0100503 + 1.0100503;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position + u_zone_origin, 1.0);\n"
    "    if (u_clock_pad.y > 0.5) {\n"
    "        float depth = gl_Position.w - 2.0 * float(a_bias);\n"
    "        float scaled = (depth - 75.0) * 1.0100503;\n"
    "        if (abs(scaled) < 1.0e-4) scaled = -1.0e-4;\n"
    "        float key = 150.75377 / scaled + 1.0100503;\n"
    "        gl_Position.z = min(2.0 * key / KEY_MAX - 1.0, 1.0) * gl_Position.w;\n"
    "    }\n"
    "    v_color = a_color;\n"
    "    if (u_brightness > 0.0 && a_texinfo.x + a_texinfo.y == 0u)\n"
    "        v_color.rgb = es3_brightened(a_color.rgb);\n"
    "    vec2 anim = es3_tile_anim(a_texinfo);\n"
    "    v_texcoord = a_texcoord + u_clock * anim;\n"
    "    v_wrap = step(0.001, abs(anim));\n"
    "    v_tile = vec2(a_texinfo.xy) * " ES3_SHADER_ATLAS_CELL ";\n"
    "}\n";

/*
 * The WebGL 2 (Post-TFA OSRS) renderer's world programs: the Sailing ones'
 * depth key (es3_world_os235sailing_vertex_shader, above) plus the client's
 * eye-ray texel lookup, from the projector its vertex carries
 * (es3_os241tfa_vertex.h).
 */
/*
 * Its world block: the shared one, plus the eye (es3_world_block_upload
 * writes 24 floats; the other world programs declare only the first 20). Its
 * vertices carry no scroll bytes: a cell's scroll is always the table's
 * (slot 0, the white tile, is never a texture's and stays still).
 */
#define ES3_WORLD_OS241TFA_BLOCK \
    "layout(std140) uniform WorldBlock {\n" \
    "    mat4 u_matrix;\n" \
    "    vec4 u_clock_pad;\n" \
    "    vec4 u_eye;\n" \
    "    uvec4 u_tile_anim[32];\n" \
    "};\n" \
    "#define u_clock (u_clock_pad.x)\n" \
    ES3_WORLD_BRIGHTNESS \
    "vec2 es3_cell_anim(uint tile) {\n" \
    "    uint word = u_tile_anim[tile >> 3u][(tile >> 1u) & 3u];\n" \
    "    uint pair = (word >> ((tile & 1u) * 16u)) & 65535u;\n" \
    "    return (vec2(float(pair & 255u), float(pair >> 8u)) - 128.0) * (1.0 / 128.0);\n" \
    "}\n"

/*
 * And its texel lookup, the client's [class171.method5476]: a textured
 * pixel's texel is where the eye ray through it meets the face's texture
 * projector plane, P + u*U + v*V, not where the corner was dropped onto that
 * plane at bake time. Those agree for a face lying in the plane and nowhere
 * else (es3_os241tfa_vertex.h): such a face is a COMMON vertex and keeps its
 * baked texcoord; the rest are PROJECTOR vertices and do the lookup.
 *
 * With r = corner - eye and Q = P - eye = r + Prel, Cramer's rule on
 * eye + t*r = P + u*U + v*V gives
 *     u = -dot(r, Prel x V) / dot(r, U x V)
 *     v = -dot(r, U x Prel) / dot(r, U x V)
 * (the r x r terms vanish). All three dots are linear in the position across
 * the face, so the hardware's perspective-correct interpolation hands every
 * pixel its exact values, and the fragment stage only divides.
 *
 * A vertex stage for each of the two vertices, over the same fragment stages:
 * each declares the attributes its vertex has, and what it has not is a
 * constant of the shader's -- U = 0 for a common vertex, which then takes the
 * texcoord, as a face with no projector always did; the texcoord of the white
 * tile's centre for a projector one. (One stage for both, with the missing
 * attributes disabled, reads constant attributes: ES3_WORLD_ZONE_ORIGIN.)
 * a_pos is x, y, z and a word of the depth bias (low byte,
 * signed) and the atlas cell (high byte), all 16-bit integers; the texcoord is
 * s3.11.
 */
#define ES3_WORLD_OS241TFA_COMMON_IN \
    "layout(location = 1) in vec2 a_texcoord;\n" \
    "const vec4 a_proj_a = vec4(0.0);\n" \
    "const vec4 a_proj_b = vec4(0.0);\n" \
    "const vec2 a_proj_c = vec2(0.0);\n"
/* The projector's ten int16 as short4 + short4 + short2
 * (es3_specify_world_layout_os241tfa_projector): every one a format D3D11
 * binds as it is, where three short3s made ANGLE convert the buffer on the
 * CPU. The texcoord: 0.5, 0.5 in s3.11, what an untextured face bakes. */
#define ES3_WORLD_OS241TFA_PROJECTOR_IN \
    "const vec2 a_texcoord = vec2(1024.0);\n" \
    "layout(location = 5) in vec4 a_proj_a;\n" \
    "layout(location = 6) in vec4 a_proj_b;\n" \
    "layout(location = 7) in vec2 a_proj_c;\n"

#define ES3_WORLD_OS241TFA_VERTEX(IN) \
    ES3_VERTEX_PREAMBLE \
    "layout(location = 0) in ivec4 a_pos;\n" \
    "layout(location = 2) in vec4 a_color;\n" \
    IN \
    ES3_WORLD_ZONE_ORIGIN \
    ES3_WORLD_OS241TFA_BLOCK \
    "out vec4 v_color;\n" \
    "out vec2 v_texcoord;\n" \
    "out vec2 v_tile;\n" \
    "out vec2 v_wrap;\n" \
    "out vec3 v_ray;\n" \
    "out vec3 v_ray_anim;\n" \
    "const float KEY_MAX = 150.75377 / 1.0100503 + 1.0100503;\n" \
    "void main() {\n" \
    "    vec3 position = vec3(a_pos.xyz) + u_zone_origin;\n" \
    "    int bias = (a_pos.w << 24) >> 24;\n" \
    "    uint cell = uint(a_pos.w >> 8) & 255u;\n" \
    "    vec3 a_proj_p = a_proj_a.xyz;\n" \
    "    vec3 a_proj_u = vec3(a_proj_a.w, a_proj_b.xy);\n" \
    "    vec3 a_proj_v = vec3(a_proj_b.zw, a_proj_c.x);\n" \
    "    gl_Position = u_matrix * vec4(position, 1.0);\n" \
    "    if (u_clock_pad.y > 0.5) {\n" \
    "        float depth = gl_Position.w - 2.0 * float(bias);\n" \
    "        float scaled = (depth - 75.0) * 1.0100503;\n" \
    "        if (abs(scaled) < 1.0e-4) scaled = -1.0e-4;\n" \
    "        float key = 150.75377 / scaled + 1.0100503;\n" \
    "        gl_Position.z = min(2.0 * key / KEY_MAX - 1.0, 1.0) * gl_Position.w;\n" \
    "    }\n" \
    "    v_color = a_color;\n" \
    "    if (u_brightness > 0.0 && cell == 0u) v_color.rgb = es3_brightened(a_color.rgb);\n" \
    "    vec2 anim = es3_cell_anim(cell);\n" \
    "    v_texcoord = a_texcoord * (1.0 / 2048.0) + u_clock * anim;\n" \
    "    v_wrap = step(0.001, abs(anim));\n" \
    "    v_tile = vec2(float(cell & 15u), float(cell >> 4u)) * " ES3_SHADER_ATLAS_CELL ";\n" \
    "    vec3 r = position - u_eye.xyz;\n" \
    "    v_ray = vec3(dot(r, cross(a_proj_p, a_proj_v)),\n" \
    "                 dot(r, cross(a_proj_u, a_proj_p)),\n" \
    "                 dot(r, cross(a_proj_u, a_proj_v)));\n" \
    "    v_ray_anim = vec3(u_clock * anim, dot(a_proj_u, a_proj_u) > 0.0 ? 1.0 : 0.0);\n" \
    "}\n"

static const char* const es3_world_os241tfa_vertex_shader = ES3_WORLD_OS241TFA_VERTEX(ES3_WORLD_OS241TFA_COMMON_IN);
static const char* const es3_world_os241tfa_projector_vertex_shader = ES3_WORLD_OS241TFA_VERTEX(ES3_WORLD_OS241TFA_PROJECTOR_IN);

/* The OSRS fragment programs: the shared samplers, from the eye-ray texcoord
 * when the face has a projector. u is clamped and v wraps in the sampling
 * below, as the client clamps u to 0..127 texels and wraps v; a ray parallel
 * to the plane reads texel 0,0, as the client's does. */
#define ES3_WORLD_OS241TFA_FRAGMENT_IN \
    ES3_WORLD_FRAGMENT_IN \
    "in vec3 v_ray;\n" \
    "in vec3 v_ray_anim;\n"

#define ES3_WORLD_OS241TFA_TEXCOORD \
    "    vec2 tc = v_texcoord;\n" \
    "    if (v_ray_anim.z > 0.5) {\n" \
    "        tc = v_ray.z == 0.0 ? vec2(0.0) : -v_ray.xy / v_ray.z;\n" \
    "        tc += v_ray_anim.xy;\n" \
    "    }\n"

#define ES3_WORLD_OS241TFA_FRAGMENT_SAMPLE \
    ES3_WORLD_OS241TFA_TEXCOORD \
    "    vec2 local = mix(tc, fract(tc), v_wrap);\n" \
    "    local.x = clamp(local.x, 0.008, 0.992);\n" \
    "    local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "    vec4 c = v_color * texture(s_texture, v_tile + local * " ES3_SHADER_ATLAS_CELL ");\n"

#define ES3_WORLD_OS241TFA_FRAGMENT_FAST_SAMPLE \
    "    vec4 c;\n" \
    "    if (v_tile.x == 0.0 && v_tile.y == 0.0) { c = v_color; }\n" \
    "    else {\n" \
    ES3_WORLD_OS241TFA_TEXCOORD \
    "        vec2 local = mix(tc, fract(tc), v_wrap);\n" \
    "        local.x = clamp(local.x, 0.008, 0.992);\n" \
    "        local.y = clamp(fract(local.y), 0.008, 0.992);\n" \
    "        c = v_color * texture(s_texture, v_tile + local * " ES3_SHADER_ATLAS_CELL ");\n" \
    "    }\n"

static const char* const es3_world_os241tfa_plain_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_OS241TFA_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_OS241TFA_FRAGMENT_SAMPLE
    "    fragColor = c;\n"
    "}\n";

static const char* const es3_world_os241tfa_cutout_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_OS241TFA_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_OS241TFA_FRAGMENT_SAMPLE
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

static const char* const es3_world_os241tfa_fast_plain_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_OS241TFA_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_OS241TFA_FRAGMENT_FAST_SAMPLE
    "    fragColor = c;\n"
    "}\n";

static const char* const es3_world_os241tfa_fast_cutout_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    ES3_WORLD_OS241TFA_FRAGMENT_IN
    "void main() {\n"
    ES3_WORLD_OS241TFA_FRAGMENT_FAST_SAMPLE
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";


/*
 * a_texinfo is the per-vertex sampler select (struct ES3VertexUI.sel): 0
 * the sprite atlas (s_texture, unit 0), 1 a FONT ATLAS (s_mask, unit 1 -- the
 * name is the linker's convention for "the unit-1 sampler"), 2 flat colour.
 * Both textures are sampled and mixed rather than branched on: the select is
 * constant across a quad, and two fetches are cheaper than a divergent branch
 * where it is not. It is what lets text, sprites and fills share one draw.
 *
 * Select 1 is a font and nothing else, which the 2D stack guarantees: the
 * only quad that names a unit-1 texture is a glyph
 * (es3_ui_draw_font_glyph), and a quad naming a different unit-1 texture
 * ends the batch. That is why the fetch can take the coverage out of `.r`:
 * the atlas is single-channel GL_R8 here, where the ES2 renderer spends two
 * bytes a texel on GL_LUMINANCE_ALPHA. It cannot be a swizzled GL_R8 read as
 * `.a` instead -- WebGL2 is one of the places ES 3.0's texture swizzle did
 * NOT survive into, and asking for it is an INVALID_ENUM per texture.
 *
 * This layout reads slot 3 as a FLOAT, not as the world's uvec4, which is
 * why the two layouts sit in separate vertex array objects here.
 */
static const char* const es3_ui_vertex_shader =
    ES3_VERTEX_PREAMBLE
    "layout(location = 0) in vec3 a_position;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "layout(location = 2) in vec4 a_color;\n"
    "layout(location = 3) in float a_texinfo;\n"
    "uniform mat4 u_matrix;\n"
    "out vec4 v_color;\n"
    "out vec2 v_texcoord;\n"
    "out float v_sel;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position.xy * a_position.z, 0.0, a_position.z);\n"
    "    v_color = a_color;\n"
    "    v_texcoord = a_texcoord;\n"
    "    v_sel = a_texinfo;\n"
    "}\n";

static const char* const es3_ui_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform sampler2D s_mask;\n"
    "in vec4 v_color;\n"
    "in vec2 v_texcoord;\n"
    "in float v_sel;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec4 glyph = vec4(1.0, 1.0, 1.0, texture(s_mask, v_texcoord).r);\n"
    "    vec4 t = mix(texture(s_texture, v_texcoord), glyph, clamp(v_sel, 0.0, 1.0));\n"
    "    vec4 c = v_color * mix(t, vec4(1.0), step(1.5, v_sel));\n"
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

/*
 * The rotated, masked chrome sprites (minimap, compass): the source is
 * sampled through the rotated quad and the mask axis-aligned over the
 * destination box. u_mask_invert selects which side of the mask is the
 * window, the way D3D9's D3DTA_COMPLEMENT did on its second texture stage.
 *
 * The mask coordinate is slot 3 again, as a vec2 -- a third reading of that
 * slot, and a third vertex array object.
 */
static const char* const es3_rotmask_vertex_shader =
    ES3_VERTEX_PREAMBLE
    "layout(location = 0) in vec3 a_position;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "layout(location = 2) in vec4 a_color;\n"
    "layout(location = 3) in vec2 a_mask_texcoord;\n"
    "uniform mat4 u_matrix;\n"
    "out vec4 v_color;\n"
    "out vec2 v_texcoord;\n"
    "out vec2 v_mask_texcoord;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_position.xy, 0.0, 1.0);\n"
    "    v_color = a_color;\n"
    "    v_texcoord = a_texcoord;\n"
    "    v_mask_texcoord = a_mask_texcoord;\n"
    "}\n";

/*
 * The mask texture is single-channel GL_R8 here, not GL_LUMINANCE_ALPHA:
 * ES3 dropped the luminance formats and gives sized ones instead, so the
 * coverage the ES2 shader reads out of `.a` is read out of `.r`.
 */
static const char* const es3_rotmask_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform sampler2D s_mask;\n"
    "uniform float u_mask_invert;\n"
    "in vec4 v_color;\n"
    "in vec2 v_texcoord;\n"
    "in vec2 v_mask_texcoord;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec4 c = v_color * texture(s_texture, v_texcoord);\n"
    "    float m = texture(s_mask, v_mask_texcoord).r;\n"
    "    c.a *= mix(m, 1.0 - m, u_mask_invert);\n"
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

/*
 * Client scaling's present: the offscreen frame sampled onto the output
 * rect. Positions are clip space; alpha is forced opaque because the direct
 * path shows the colour whatever the frame's alpha channel holds.
 */
static const char* const es3_present_vertex_shader =
    ES3_VERTEX_PREAMBLE
    "layout(location = 0) in vec3 a_position;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "out vec2 v_texcoord;\n"
    "void main() {\n"
    "    gl_Position = vec4(a_position.xy, 0.0, 1.0);\n"
    "    v_texcoord = a_texcoord;\n"
    "}\n";

static const char* const es3_present_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "in vec2 v_texcoord;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragColor = vec4(texture(s_texture, v_texcoord).rgb, 1.0);\n"
    "}\n";

/*
 * The interface layer composite (es3_ui_layer_composite): one quad over
 * the output rect sampling the layout-sized, premultiplied interface
 * picture. The vertex shader is the present's. u_filter 1 is linear (the
 * texture's own GL_LINEAR); 2 is Catmull-Rom bicubic over the 4x4 texel
 * centres around the sample, with the texture GL_NEAREST. Catmull-Rom
 * overshoots, so the result is clamped back into premultiplied range: alpha
 * in [0,1], colour <= alpha.
 *
 * ES 3.00 lets the taps be texelFetch with an integer coordinate, which is
 * what the loop actually wants: no division by the size per tap, no
 * half-texel bias to get right, and no filtering state to depend on.
 */
static const char* const es3_ui_composite_fragment_shader =
    ES3_FRAGMENT_PREAMBLE
    "uniform sampler2D s_texture;\n"
    "uniform vec2 u_size;\n"
    "uniform float u_filter;\n"
    "in vec2 v_texcoord;\n"
    "out vec4 fragColor;\n"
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
    "        ivec2 last = ivec2(u_size) - 1;\n"
    "        ivec2 origin = ivec2(base);\n"
    "        c = vec4(0.0);\n"
    "        for (int j = 0; j < 4; j++) {\n"
    "            vec4 row = vec4(0.0);\n"
    "            for (int i = 0; i < 4; i++) {\n"
    "                ivec2 texel = clamp(origin + ivec2(i - 1, j - 1), ivec2(0), last);\n"
    "                row += texelFetch(s_texture, texel, 0) * wx[i];\n"
    "            }\n"
    "            c += row * wy[j];\n"
    "        }\n"
    "        c.a = clamp(c.a, 0.0, 1.0);\n"
    "        c.rgb = clamp(c.rgb, vec3(0.0), vec3(c.a));\n"
    "    } else {\n"
    "        c = texture(s_texture, v_texcoord);\n"
    "    }\n"
    "    if (c.a < 0.002) discard;\n"
    "    fragColor = c;\n"
    "}\n";

/* clang-format on */

#endif
