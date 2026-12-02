/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#version 150
#if defined(GL_EXT_control_flow_attributes)
#extension GL_EXT_control_flow_attributes : require
#define SPIRV_CROSS_FLATTEN [[flatten]]
#define SPIRV_CROSS_BRANCH [[dont_flatten]]
#define SPIRV_CROSS_UNROLL [[unroll]]
#define SPIRV_CROSS_LOOP [[dont_unroll]]
#else
#define SPIRV_CROSS_FLATTEN
#define SPIRV_CROSS_BRANCH
#define SPIRV_CROSS_UNROLL
#define SPIRV_CROSS_LOOP
#endif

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
} _28;

uniform sampler2D SPIRV_Cross_CombinedparamSPIRV_Cross_DummySampler;

out vec4 _entryPointOutput;

vec3 glow_blur(vec2 p, vec2 dir, sampler2D SPIRV_Cross_CombinedsrcSPIRV_Cross_DummySampler)
{
    float sigma = _28.frame.x * 0.0199999995529651641845703125;
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    SPIRV_CROSS_LOOP
    for (int i = -24; i <= 24; i++)
    {
        float w = exp(((-0.5) * float(i * i)) / (sigma * sigma));
        ivec2 q = clamp(ivec2(p + (dir * float(i))), ivec2(0), ivec2(_28.frame) - ivec2(1));
        sum += (texelFetch(SPIRV_Cross_CombinedsrcSPIRV_Cross_DummySampler, ivec3(q, 0).xy, ivec3(q, 0).z).xyz * w);
        wsum += w;
    }
    return sum / vec3(wsum);
}

vec4 _ps_glow_v(vec4 pos)
{
    vec2 param = floor(pos.xy);
    vec2 param_1 = vec2(0.0, 1.0);
    return vec4(glow_blur(param, param_1, SPIRV_Cross_CombinedparamSPIRV_Cross_DummySampler), 1.0);
}

void main()
{
    vec4 pos = gl_FragCoord;
    vec4 param = pos;
    _entryPointOutput = _ps_glow_v(param);
}
