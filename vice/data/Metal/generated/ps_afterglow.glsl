/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#version 150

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
} _46;

uniform sampler2D SPIRV_Cross_Combinedframe0SPIRV_Cross_DummySampler;
uniform sampler2D SPIRV_Cross_Combinedframe1SPIRV_Cross_DummySampler;
uniform sampler2D SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler;

out vec4 _entryPointOutput;

vec4 _ps_afterglow(vec4 pos)
{
    ivec3 p = ivec3(ivec2(pos.xy), 0);
    vec4 c = texelFetch(SPIRV_Cross_Combinedframe0SPIRV_Cross_DummySampler, p.xy, p.z);
    vec3 rgb = c.xyz;
    if (_46.interlaced > 0.5)
    {
        rgb = mix(texelFetch(SPIRV_Cross_Combinedframe1SPIRV_Cross_DummySampler, p.xy, p.z).xyz, c.xyz, vec3(c.w));
    }
    if (_46.mono > 0.5)
    {
        rgb = vec3(dot(rgb, vec3(0.2989999949932098388671875, 0.58700001239776611328125, 0.114000000059604644775390625)));
    }
    vec3 lit = pow(clamp(rgb, vec3(0.0), vec3(1.0)), vec3(_46.gamma));
    return vec4(max(lit, texelFetch(SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler, p.xy, p.z).xyz * vec3(_46.decay, _46.decay_g, _46.decay_b)), 1.0);
}

void main()
{
    vec4 pos = gl_FragCoord;
    vec4 param = pos;
    _entryPointOutput = _ps_afterglow(param);
}
