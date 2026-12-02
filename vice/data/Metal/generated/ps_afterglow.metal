/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

struct params
{
    float4 rect;
    float4 bg;
    float2 frame;
    float2 flip;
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
    packed_float3 tint;
    float view_height;
};

struct vice_crt_ps_afterglow_out
{
    float4 _entryPointOutput [[color(0)]];
};

static inline __attribute__((always_inline))
float4 _ps_afterglow(thread const float4& pos, texture2d<float> frame0, constant params& _46, texture2d<float> frame1, texture2d<float> history)
{
    int3 p = int3(int2(pos.xy), 0);
    float4 c = frame0.read(uint2(p.xy), p.z);
    float3 rgb = c.xyz;
    if (_46.interlaced > 0.5)
    {
        rgb = mix(frame1.read(uint2(p.xy), p.z).xyz, c.xyz, float3(c.w));
    }
    if (_46.mono > 0.5)
    {
        rgb = float3(dot(rgb, float3(0.2989999949932098388671875, 0.58700001239776611328125, 0.114000000059604644775390625)));
    }
    float3 lit = powr(fast::clamp(rgb, float3(0.0), float3(1.0)), float3(_46.gamma));
    return float4(fast::max(lit, history.read(uint2(p.xy), p.z).xyz * float3(_46.decay, _46.decay_g, _46.decay_b)), 1.0);
}

fragment vice_crt_ps_afterglow_out vice_crt_ps_afterglow(constant params& _46 [[buffer(0)]], texture2d<float> frame0 [[texture(0)]], texture2d<float> frame1 [[texture(1)]], texture2d<float> history [[texture(2)]], float4 gl_FragCoord [[position]])
{
    vice_crt_ps_afterglow_out out = {};
    float4 pos = gl_FragCoord;
    float4 param = pos;
    out._entryPointOutput = _ps_afterglow(param, frame0, _46, frame1, history);
    return out;
}
