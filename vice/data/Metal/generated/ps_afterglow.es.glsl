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
} _46;

uniform highp sampler2D SPIRV_Cross_Combinedframe0SPIRV_Cross_DummySampler;
uniform highp sampler2D SPIRV_Cross_Combinedframe1SPIRV_Cross_DummySampler;
uniform highp sampler2D SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler;

layout(location = 0) out highp vec4 _entryPointOutput;

highp vec4 _ps_afterglow(highp vec4 pos)
{
    ivec3 p = ivec3(ivec2(pos.xy), 0);
    highp vec4 c = texelFetch(SPIRV_Cross_Combinedframe0SPIRV_Cross_DummySampler, p.xy, p.z);
    highp vec3 rgb = c.xyz;
    if (_46.interlaced > 0.5)
    {
        rgb = mix(texelFetch(SPIRV_Cross_Combinedframe1SPIRV_Cross_DummySampler, p.xy, p.z).xyz, c.xyz, vec3(c.w));
    }
    if (_46.mono > 0.5)
    {
        rgb = vec3(dot(rgb, vec3(0.2989999949932098388671875, 0.58700001239776611328125, 0.114000000059604644775390625)));
    }
    highp vec3 lit = pow(clamp(rgb, vec3(0.0), vec3(1.0)), vec3(_46.gamma));
    return vec4(max(lit, texelFetch(SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler, p.xy, p.z).xyz * vec3(_46.decay, _46.decay_g, _46.decay_b)), 1.0);
}

void main()
{
    highp vec4 pos = gl_FragCoord;
    highp vec4 param = pos;
    _entryPointOutput = _ps_afterglow(param);
}
