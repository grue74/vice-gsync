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

struct vice_crt_ps_glow_h_out
{
    float4 _entryPointOutput [[color(0)]];
};

static inline __attribute__((always_inline))
float3 glow_blur(texture2d<float> src, thread const float2& p, thread const float2& dir, constant params& _28)
{
    float sigma = _28.frame.x * 0.0199999995529651641845703125;
    float3 sum = float3(0.0);
    float wsum = 0.0;
    for (int i = -24; i <= 24; i++)
    {
        float w = exp(((-0.5) * float(i * i)) / (sigma * sigma));
        int2 q = clamp(int2(p + (dir * float(i))), int2(0), int2(_28.frame) - int2(1));
        sum += (src.read(uint2(int3(q, 0).xy), int3(q, 0).z).xyz * w);
        wsum += w;
    }
    return sum / float3(wsum);
}

static inline __attribute__((always_inline))
float4 _ps_glow_h(thread const float4& pos, constant params& _28, texture2d<float> history)
{
    float2 param = floor(pos.xy);
    float2 param_1 = float2(1.0, 0.0);
    return float4(glow_blur(history, param, param_1, _28), 1.0);
}

fragment vice_crt_ps_glow_h_out vice_crt_ps_glow_h(constant params& _28 [[buffer(0)]], texture2d<float> history [[texture(2)]], float4 gl_FragCoord [[position]])
{
    vice_crt_ps_glow_h_out out = {};
    float4 pos = gl_FragCoord;
    float4 param = pos;
    out._entryPointOutput = _ps_glow_h(param, _28, history);
    return out;
}
