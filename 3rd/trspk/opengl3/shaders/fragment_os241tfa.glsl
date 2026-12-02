#version 150 core

// The OpenGL (Post-TFA OSRS) renderer's world fragment stage: fragment.glsl,
// with the texcoord found along the eye ray when the face has a texture
// projector, and the slot, scroll and cutout from the vertex stage's slot
// table read (vertex_os241tfa.glsl) instead of the vertex.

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

in vec4 v_color;
in vec2 v_texcoord;
flat in int v_slot;
flat in int v_anim;
flat in int v_cutout;
in vec3 v_ray;
in float v_ray_on;

uniform sampler2D s_atlas;

out vec4 frag_color;

void main() {
    if (v_slot < 0) {
        frag_color = vec4(v_color.rgb, v_color.a);
        return;
    }
    int atlas_id = v_slot;
    bool cutout = v_cutout != 0;
    int enc = v_anim;
    float anim_u = 0.0;
    float anim_v = 0.0;
    if (enc > 0) {
        if (enc < 257) {
            int mag_u = enc - 1;
            anim_u = float(mag_u) / 256.0;
        } else {
            int mag_v = enc - 257;
            anim_v = float(mag_v) / 256.0;
        }
    }
    const float TEX_DIM = 128.0;
    float atlas_dim = ubo.uAtlasDim;
    float cols = atlas_dim / TEX_DIM;
    float du = TEX_DIM / atlas_dim;
    float dv = du;
    float col = mod(float(atlas_id), cols);
    float row = floor(float(atlas_id) / cols);
    vec4 ta = vec4(col * du, row * dv, du, dv);
    // The eye-ray texcoord when the face has a projector (vertex stage); a ray
    // parallel to the plane reads texel 0,0, as the client's does. u is
    // clamped and v wraps below, as the client clamps u and wraps v.
    vec2 local = v_texcoord;
    if (v_ray_on > 0.5)
        local = v_ray.z == 0.0 ? vec2(0.0) : -v_ray.xy / v_ray.z;
    float clk = ubo.uClock;
    if (anim_u > 0.0) local.x += clk * anim_u;
    if (anim_v > 0.0) local.y -= clk * anim_v;
    local.x = clamp(local.x, 0.008, 0.992);
    local.y = clamp(fract(local.y), 0.008, 0.992);
    vec2 uv_atlas = ta.xy + local * ta.zw;
    vec4 texColor = texture(s_atlas, uv_atlas);
    vec3 finalColor = mix(v_color.rgb, texColor.rgb * v_color.rgb, 1.0);
    float finalAlpha = v_color.a;
    if (cutout) {
        if (texColor.a < 0.5) discard;
    }
    frag_color = vec4(finalColor, finalAlpha);
}
