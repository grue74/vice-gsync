/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#version 300 es
precision mediump float;
precision highp int;

layout(std140) uniform params
{
    highp vec4 rect;
    highp vec4 bg;
    highp vec2 frame;
    highp vec2 flip;
    highp float decay;
    highp float gamma;
    highp float interlaced;
    highp float curvature;
    highp float corner;
    highp float scanlines;
    highp float sharpness;
    highp float beam_dark;
    highp float beam_bright;
    highp float mask_type;
    highp float mask_size;
    highp float mask_dark;
    highp float mask_light;
    highp float mask_spill;
    highp float halation;
    highp float vignette;
    highp float decay_g;
    highp float decay_b;
    highp float convergence;
    highp float mono;
    highp vec3 tint;
    highp float view_height;
} _28;

uniform highp sampler2D SPIRV_Cross_CombinedparamSPIRV_Cross_DummySampler;

layout(location = 0) out highp vec4 _entryPointOutput;

highp vec3 glow_blur(highp vec2 p, highp vec2 dir, highp sampler2D SPIRV_Cross_CombinedsrcSPIRV_Cross_DummySampler)
{
    highp float sigma = _28.frame.x * 0.0199999995529651641845703125;
    highp vec3 sum = vec3(0.0);
    highp float wsum = 0.0;
    for (int i = -24; i <= 24; i++)
    {
        highp float w = exp(((-0.5) * float(i * i)) / (sigma * sigma));
        ivec2 q = clamp(ivec2(p + (dir * float(i))), ivec2(0), ivec2(_28.frame) - ivec2(1));
        sum += (texelFetch(SPIRV_Cross_CombinedsrcSPIRV_Cross_DummySampler, ivec3(q, 0).xy, ivec3(q, 0).z).xyz * w);
        wsum += w;
    }
    return sum / vec3(wsum);
}

highp vec4 _ps_glow_v(highp vec4 pos)
{
    highp vec2 param = floor(pos.xy);
    highp vec2 param_1 = vec2(0.0, 1.0);
    return vec4(glow_blur(param, param_1, SPIRV_Cross_CombinedparamSPIRV_Cross_DummySampler), 1.0);
}

void main()
{
    highp vec4 pos = gl_FragCoord;
    highp vec4 param = pos;
    _entryPointOutput = _ps_glow_v(param);
}
