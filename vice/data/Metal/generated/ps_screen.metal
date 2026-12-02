/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Implementation of the GLSL mod() function, which is slightly different than Metal fmod()
template<typename Tx, typename Ty>
inline Tx mod(Tx x, Ty y)
{
    return x - y * floor(x / y);
}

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

struct vice_crt_ps_screen_out
{
    float4 _entryPointOutput [[color(0)]];
};

static inline __attribute__((always_inline))
float3 texel(thread const int& x, thread const int& y, texture2d<float> history, constant params& _61)
{
    return history.read(uint2(int3(clamp(int2(x, y), int2(0), int2(_61.frame) - int2(1)), 0).xy), int3(clamp(int2(x, y), int2(0), int2(_61.frame) - int2(1)), 0).z).xyz;
}

static inline __attribute__((always_inline))
float3 line_at(thread const float& x, thread const int& y, texture2d<float> history, constant params& _61)
{
    float fx = x - 0.5;
    float x0 = floor(fx);
    float t = fast::clamp((((fx - x0) - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0);
    int param = int(x0);
    int param_1 = y;
    int param_2 = int(x0) + 1;
    int param_3 = y;
    return mix(texel(param, param_1, history, _61), texel(param_2, param_3, history, _61), float3(t));
}

static inline __attribute__((always_inline))
float3 beam(thread const float& d, thread const float3& c, constant params& _61)
{
    float3 sigma = mix(float3(_61.beam_dark), float3(_61.beam_bright), sqrt(c));
    sigma = fast::max(sigma, c * 0.398942291736602783203125);
    return (c * exp(float3((-0.5) * (d * d)) / (sigma * sigma))) / (sigma * 2.5066282749176025390625);
}

static inline __attribute__((always_inline))
float3 scan_light(thread const float2& s, texture2d<float> history, constant params& _61)
{
    float fy = s.y - 0.5;
    float y0 = floor(fy);
    float d = fy - y0;
    float param = s.x;
    int param_1 = int(y0);
    float3 l0 = line_at(param, param_1, history, _61);
    float param_2 = s.x;
    int param_3 = int(y0) + 1;
    float3 l1 = line_at(param_2, param_3, history, _61);
    float3 flat_lines = mix(l0, l1, float3(fast::clamp(((d - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0)));
    float param_4 = d;
    float3 param_5 = l0;
    float param_6 = 1.0 - d;
    float3 param_7 = l1;
    float3 lines = beam(param_4, param_5, _61) + beam(param_6, param_7, _61);
    return mix(flat_lines, lines, float3(_61.scanlines));
}

static inline __attribute__((always_inline))
float3 phosphor_at(thread const float2& p, constant params& _61)
{
    float n = _61.mask_size;
    float x = p.x;
    float y = p.y;
    float gap = 0.0;
    if (_61.mask_type > 2.5)
    {
        x += (mod(floor(y / n), 2.0) * floor(n * 0.5));
        if ((n > 2.5) && (mod(y, n) > (n - 1.5)))
        {
            gap = 1.0;
        }
    }
    else
    {
        if (_61.mask_type > 1.5)
        {
            float h = n + 1.0;
            y += (mod(floor(x / n), 2.0) * floor(h * 0.5));
            if (mod(y, h) > (h - 1.5))
            {
                gap = 1.0;
            }
        }
    }
    float k = mod(x, n);
    float3 m;
    if (n < 2.5)
    {
        m = select(float3(0.0, 1.0, 0.0), float3(1.0, 0.0, 1.0), bool3(k < 0.5));
    }
    else
    {
        float i = ((n > 3.5) && (n < 4.5)) ? k : floor((k * 3.0) / n);
        m = float3(step(abs(i), 0.5), step(abs(i - 1.0), 0.5), step(abs(i - 2.0), 0.5));
    }
    return m * (1.0 - gap);
}

static inline __attribute__((always_inline))
float3 glow_texel(thread const int& x, thread const int& y, constant params& _61, texture2d<float> glow)
{
    return glow.read(uint2(int3(clamp(int2(x, y), int2(0), int2(_61.frame) - int2(1)), 0).xy), int3(clamp(int2(x, y), int2(0), int2(_61.frame) - int2(1)), 0).z).xyz;
}

static inline __attribute__((always_inline))
float3 glow_at(thread const float2& s, constant params& _61, texture2d<float> glow)
{
    float2 f = s - float2(0.5);
    float2 i0 = floor(f);
    float2 t = f - i0;
    int x = int(i0.x);
    int y = int(i0.y);
    int param = x;
    int param_1 = y;
    int param_2 = x + 1;
    int param_3 = y;
    float3 top = mix(glow_texel(param, param_1, _61, glow), glow_texel(param_2, param_3, _61, glow), float3(t.x));
    int param_4 = x;
    int param_5 = y + 1;
    int param_6 = x + 1;
    int param_7 = y + 1;
    float3 bottom = mix(glow_texel(param_4, param_5, _61, glow), glow_texel(param_6, param_7, _61, glow), float3(t.x));
    return mix(top, bottom, float3(t.y));
}

static inline __attribute__((always_inline))
float4 _ps_screen(thread const float4& pos, texture2d<float> history, constant params& _61, texture2d<float> glow)
{
    float2 size = _61.rect.zw - _61.rect.xy;
    float2 c = (((pos.xy - _61.rect.xy) / size) * 2.0) - float2(1.0);
    bool inside = all(abs(c) <= float2(1.0));
    c *= (float2(1.0) + ((c.yx * _61.curvature) * c.yx));
    float r = (_61.corner * fast::min(size.x, size.y)) * 0.5;
    float2 q = (((abs(c) - float2(1.0)) * size) * 0.5) + float2(r);
    float dist = (length(fast::max(q, float2(0.0))) + fast::min(fast::max(q.x, q.y), 0.0)) - r;
    float mask = fast::clamp(0.5 - dist, 0.0, 1.0);
    float2 uv = mix((c * 0.5) + float2(0.5), float2(0.5) - (c * 0.5), _61.flip);
    float2 s = uv * _61.frame;
    float2 param = s;
    float3 lit = scan_light(param, history, _61);
    if (_61.convergence > 0.0)
    {
        float off = _61.convergence * (0.300000011920928955078125 + (0.3499999940395355224609375 * dot(c, c)));
        float2 param_1 = s + float2(off, 0.0);
        lit.x = scan_light(param_1, history, _61).x;
        float2 param_2 = s - float2(off, 0.0);
        lit.z = scan_light(param_2, history, _61).z;
    }
    float vig = 1.0 - (_61.vignette * (1.0 - ((1.0 - ((0.5 * c.x) * c.x)) * (1.0 - ((0.5 * c.y) * c.y)))));
    lit *= vig;
    if (_61.mask_type > 0.5)
    {
        float2 param_3 = floor(pos.xy);
        float3 ph = phosphor_at(param_3, _61);
        float3 on = lit * _61.mask_light;
        float3 spill = fast::max(on - float3(1.0), float3(0.0)) * _61.mask_spill;
        lit = mix((lit * _61.mask_dark) + spill, fast::min(on, float3(1.0)), ph);
    }
    if (_61.halation > 0.0)
    {
        float2 param_4 = s;
        lit = mix(lit, glow_at(param_4, _61, glow) * vig, float3(_61.halation));
    }
    lit *= float3(_61.tint);
    float3 outside = select(_61.bg.xyz, float3(0.0), bool3(inside));
    float3 rgb = powr(fast::clamp(lit, float3(0.0), float3(1.0)), float3(1.0 / _61.gamma));
    return float4(mix(outside, rgb, float3(mask)), 1.0);
}

fragment vice_crt_ps_screen_out vice_crt_ps_screen(constant params& _61 [[buffer(0)]], texture2d<float> history [[texture(2)]], texture2d<float> glow [[texture(3)]], float4 gl_FragCoord [[position]])
{
    vice_crt_ps_screen_out out = {};
    float4 pos = gl_FragCoord;
    float4 param = pos;
    out._entryPointOutput = _ps_screen(param, history, _61, glow);
    return out;
}
