#version 150 core

layout(std140) uniform TRSPK_UboWorld {
    mat4 u_modelViewMatrix;
    mat4 u_projectionMatrix;
    float uClock;
    float uAtlasDim;
    float uAtlasSlots;
    float uDepthBias;
    vec4 uEye;
} ubo;

in vec4 a_position;
in vec4 a_color;
in vec2 a_texcoord;
in float a_tex_id;
in float a_uv_mode;

// Where a ZONE's vertices are placed (core/trspk_zone.h): its origin less the
// presented window's base, set as a zone's buffer is bound and zero for every
// other one (gl3_bind_draw_binding). An exact integer: a multiple of 1,024.
uniform vec3 u_zone_origin;

out vec4 v_color;
out vec2 v_texcoord;
out float v_tex_id;
out float v_uv_pack;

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
    vec4 wp = vec4(a_position.xyz + u_zone_origin, 1.0);
    gl_Position = ubo.u_projectionMatrix * ubo.u_modelViewMatrix * wp;
    // The face's depth bias (rev 241, class174.field2408 * 2, baked into w):
    // its camera depth less the bias decides the depth test, its position
    // does not move. The depth projection has w = camera depth, so clip z is
    // rebuilt from the biased depth, clamped to [-w, w] so a bias never
    // clips or unclips a corner.
    if (ubo.uDepthBias > 0.5 && a_position.w != 0.0) {
        float depth = gl_Position.w;
        float biased = max(depth - a_position.w, 1.0);
        float ndc = ubo.u_projectionMatrix[2][2] + ubo.u_projectionMatrix[3][2] / biased;
        gl_Position.z = clamp(ndc, -1.0, 1.0) * depth;
    }
    v_color = a_color;
    if (ubo.uEye.w > 0.0 && a_tex_id < -0.5) v_color.rgb = brightened(a_color.rgb);
    v_texcoord = a_texcoord;
    v_tex_id = a_tex_id;
    v_uv_pack = a_uv_mode;
}
