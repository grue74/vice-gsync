/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#version 300 es

layout(std140) uniform params
{
    vec4 rect;
    vec4 bg;
    vec2 frame;
    vec2 flip;
    float decay;
    float gamma;
    float interlaced;
    float curvature;
    float corner;
    float scanlines;
    float sharpness;
    float beam_dark;
    float beam_bright;
    float mask_type;
    float mask_size;
    float mask_dark;
    float mask_light;
    float mask_spill;
    float halation;
    float vignette;
    float decay_g;
    float decay_b;
    float convergence;
    float mono;
    vec3 tint;
    float view_height;
} _55;

vec4 _vs_main(uint id)
{
    vec2 uv = vec2(float((id << uint(1)) & 2u), float(id & 2u));
    return vec4((uv * vec2(2.0, -2.0)) + vec2(-1.0, 1.0), 0.0, 1.0);
}

void main()
{
    uint id = uint(gl_VertexID);
    uint param = id;
    gl_Position = _vs_main(param);
}
