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
    float3 tint;
    float view_height;
};

struct vice_crt_vs_main_out
{
    float4 gl_Position [[position]];
};

static inline __attribute__((always_inline))
float4 _vs_main(thread const uint& id)
{
    float2 uv = float2(float((id << uint(1)) & 2u), float(id & 2u));
    return float4((uv * float2(2.0, -2.0)) + float2(-1.0, 1.0), 0.0, 1.0);
}

vertex vice_crt_vs_main_out vice_crt_vs_main(uint gl_VertexIndex [[vertex_id]])
{
    vice_crt_vs_main_out out = {};
    uint id = gl_VertexIndex;
    uint param = id;
    out.gl_Position = _vs_main(param);
    return out;
}
