#version 150 core

// The OpenGL (Post-TFA OSRS) renderer's world vertex stage: vertex.glsl, plus
// the rev-241 client's depth key (as vertex_os235sailing.glsl) and its
// eye-ray texel lookup. Linked only for a handle made by
// ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa.
//
// One program, three vertex arrays (opengl3/opengl3_os241tfa_vertex.h):
//   COMMON     (16 bytes) a face whose texture lies in its own plane: int16
//              x, y, z and the bias/cell word, RGBA8, an s3.11 texcoord. Its
//              projector inputs are not arrays: they read the constant zero
//              set at init, so U = 0 and the baked texcoord holds.
//   PROJECTOR  (32 bytes) any other textured world face, and every face of a
//              model group: the same 12 bytes, then P less the corner, U, V
//              as ten int16 (short4, short4, short2). Its texcoord is not an
//              array and reads the constant set at init.
//   WIDGET     (40 bytes) a widget model: floats, projector off.
// Every input is a float: the int16 arrays are converted exactly, and the
// widget feeds floats to the same inputs.

// The world block, and after it the slot table: per atlas slot, 16 bits --
// its texture's scroll (the uv_mode code the vertex used to carry, bits
// 0..9), cutout (bit 14) and landed (bit 15). Written when a texture lands or
// goes (gl3_texture_slot_land), so a face baked before its texture arrived
// shows it as soon as it does, without a re-bake. In the world block's
// buffer, past what the other GL3 programs declare: Apple's GL read a second
// block bound at 1 as zeros in the vertex stage (2026-12-02).
layout(std140) uniform TRSPK_UboWorld {
    mat4 u_modelViewMatrix;
    mat4 u_projectionMatrix;
    float uClock;
    float uAtlasDim;
    float uAtlasSlots;
    float uDepthBias;
    vec4 uEye;
    uvec4 u_slot_words[128];
} ubo;

in vec4 a_position;
in vec4 a_color;
in vec2 a_texcoord;
in vec4 a_proj_a;
in vec4 a_proj_b;
in vec2 a_proj_c;

// Where a ZONE's vertices are placed (core/trspk_zone.h): its origin less the
// presented window's base, set as a zone's buffer is bound and zero for every
// other one (gl3_bind_draw_binding). An exact integer: a multiple of 1,024.
uniform vec3 u_zone_origin;

out vec4 v_color;
out vec2 v_texcoord;
// The atlas slot to sample, or -1: untextured, or its texture not landed.
flat out int v_slot;
flat out int v_anim;
flat out int v_cutout;
// The client's texel lookup [class171.method5476]: the texel is where the eye
// ray through the pixel meets the projector plane P + u*U + v*V. With
// r = corner - eye and Prel = P - corner, Cramer's rule gives
//   u = -dot(r, Prel x V) / dot(r, U x V),  v = -dot(r, U x Prel) / dot(r, U x V)
// and all three dots are linear in position, so perspective-correct
// interpolation gives each pixel exact values; the fragment stage divides.
// v_ray_on is 0 for a face with no projector: it keeps its baked texcoord.
out vec3 v_ray;
out float v_ray_on;

// The rev-241 client's depth key at camera depth 76, one unit past its pole
// at 75: the nearest key the OSRS pass maps (window depth 1).
const float OSRS_KEY_MAX = 150.75377 / 1.0100503 + 1.0100503;

// The player's brightness (toridraw_brightness.h). The vertices hold an
// untextured face's colour as it is at the default one; uEye.w is the exponent
// from there, and 0 at the default: then it is not touched. (A level of 0..255
// stands for itself and a half, for it was cut off when it was made.) A
// texture's texels are sent anew instead.
vec3 brightened(vec3 color) {
    vec3 level = floor(pow((color * 255.0 + 0.5) / 256.0, vec3(ubo.uEye.w)) * 256.0);
    return level / 255.0 * step(0.001, color);
}

void main() {
    int word = int(a_position.w);
    // Twice the face's raw bias (rev 241, class174.field2408 * 2).
    float bias2 = float(2 * (word & 31));
    int cell = (word >> 5) & 2047;
    vec3 a_proj_p = a_proj_a.xyz;
    vec3 a_proj_u = vec3(a_proj_a.w, a_proj_b.xy);
    vec3 a_proj_v = vec3(a_proj_b.zw, a_proj_c.x);
    vec3 position = a_position.xyz + u_zone_origin;
    vec4 wp = vec4(position, 1.0);
    gl_Position = ubo.u_projectionMatrix * ubo.u_modelViewMatrix * wp;
    // uDepthBias 2: the OSRS pass ("OpenGL (Post-TFA OSRS)"). The client keys
    // each corner at 150.75377 / ((z - 2*bias - 75) * 1.0100503) + 1.0100503
    // and interpolates the key linearly across the screen, as the hardware
    // does NDC z; the pass clears to 0 and tests GREATER, so window depth =
    // key / OSRS_KEY_MAX keeps the client's order and its tie rule. Corners
    // inside the pole get the client's negative key, below the clear, and
    // are clipped. docs/archive/2026-10/toridraw_rszbuffer.md.
    if (ubo.uDepthBias > 1.5) {
        float osrs_depth = gl_Position.w - bias2;
        float scaled = (osrs_depth - 75.0) * 1.0100503;
        if (abs(scaled) < 1.0e-4) scaled = -1.0e-4;
        float key = 150.75377 / scaled + 1.0100503;
        gl_Position.z = min(2.0 * key / OSRS_KEY_MAX - 1.0, 1.0) * gl_Position.w;
    }
    // The face's depth bias under the plain depth pass: its camera depth less
    // the bias decides the depth test, its position does not move. Clip z is
    // rebuilt from the biased depth, clamped to [-w, w] so a bias never clips
    // or unclips a corner.
    else if (ubo.uDepthBias > 0.5 && bias2 != 0.0) {
        float depth = gl_Position.w;
        float biased = max(depth - bias2, 1.0);
        float ndc = ubo.u_projectionMatrix[2][2] + ubo.u_projectionMatrix[3][2] / biased;
        gl_Position.z = clamp(ndc, -1.0, 1.0) * depth;
    }
    v_color = a_color;
    v_texcoord = a_texcoord * (1.0 / 2048.0);
    v_slot = -1;
    v_anim = 0;
    v_cutout = 0;
    if (cell > 0) {
        int slot = cell - 1;
        uint pair = ubo.u_slot_words[slot >> 3][(slot >> 1) & 3];
        int info = int((pair >> uint((slot & 1) * 16)) & 65535u);
        if ((info & 32768) != 0) {
            v_slot = slot;
            v_anim = info & 1023;
            v_cutout = (info >> 14) & 1;
        }
    }
    if (ubo.uEye.w > 0.0 && v_slot < 0) v_color.rgb = brightened(a_color.rgb);
    vec3 r = position - ubo.uEye.xyz;
    v_ray = vec3(dot(r, cross(a_proj_p, a_proj_v)),
                 dot(r, cross(a_proj_u, a_proj_p)),
                 dot(r, cross(a_proj_u, a_proj_v)));
    v_ray_on = dot(a_proj_u, a_proj_u) > 0.0 ? 1.0 : 0.0;
}
