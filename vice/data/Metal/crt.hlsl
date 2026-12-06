/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
cbuffer params : register(b0)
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
Texture2D<float4> frame0 : register(t0);
Texture2D<float4> frame1 : register(t1);
Texture2D<float4> history : register(t2);
Texture2D<float4> glow : register(t3);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 ps_afterglow(float4 pos : SV_Position) : SV_Target
{
    int3 p = int3(pos.xy, 0);
    float4 c = frame0.Load(p);
    float3 rgb = c.rgb;
    if (interlaced > 0.5) rgb = lerp(frame1.Load(p).rgb, c.rgb, c.a);
    if (mono > 0.5) rgb = dot(rgb, float3(0.299, 0.587, 0.114));
    float3 lit = pow(saturate(rgb), gamma);
    return float4(max(lit, history.Load(p).rgb * float3(decay, decay_g, decay_b)), 1.0);
}

float3 texel(int x, int y)
{
    return history.Load(int3(clamp(int2(x, y), int2(0, 0), int2(frame) - 1), 0)).rgb;
}

float3 line_at(float x, int y)
{
    float fx = x - 0.5;
    float x0 = floor(fx);
    float t = saturate((fx - x0 - 0.5) * sharpness + 0.5);
    return lerp(texel((int)x0, y), texel((int)x0 + 1, y), t);
}

float3 beam(float d, float3 c)
{
    float3 sigma = lerp(beam_dark, beam_bright, sqrt(c));
    sigma = max(sigma, c * 0.3989423);
    return c * exp(-0.5 * (d * d) / (sigma * sigma)) / (sigma * 2.5066283);
}

float3 scan_light(float2 s)
{
    float fy = s.y - 0.5;
    float y0 = floor(fy);
    float d = fy - y0;
    float3 l0 = line_at(s.x, int(y0));
    float3 l1 = line_at(s.x, int(y0) + 1);
    float3 flat_lines = lerp(l0, l1, saturate((d - 0.5) * sharpness + 0.5));
    float3 lines = beam(d, l0) + beam(1.0 - d, l1);
    return lerp(flat_lines, lines, scanlines);
}

float3 phosphor_at(float2 p)
{
    float n = mask_size;
    float x = p.x;
    float y = p.y;
    float gap = 0.0;
    if (mask_type > 2.5) {
        x += fmod(floor(y / n), 2.0) * floor(n * 0.5);
        if (n > 2.5 && fmod(y, n) > n - 1.5) gap = 1.0;
    } else if (mask_type > 1.5) {
        float h = n + 1.0;
        y += fmod(floor(x / n), 2.0) * floor(h * 0.5);
        if (fmod(y, h) > h - 1.5) gap = 1.0;
    }
    float k = fmod(x, n);
    float3 m;
    if (n < 2.5) {
        m = k < 0.5 ? float3(1.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    } else {
        float i = n > 3.5 && n < 4.5 ? k : floor(k * 3.0 / n);
        m = float3(step(abs(i), 0.5), step(abs(i - 1.0), 0.5), step(abs(i - 2.0), 0.5));
    }
    return m * (1.0 - gap);
}

float3 glow_blur(Texture2D<float4> src, float2 p, float2 dir)
{
    float sigma = frame.x * 0.02;
    float3 sum = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    [loop] for (int i = -24; i <= 24; i++) {
        float w = exp(-0.5 * (float)(i * i) / (sigma * sigma));
        int2 q = clamp((int2)(p + dir * (float)i), int2(0, 0), (int2)frame - 1);
        sum += src.Load(int3(q, 0)).rgb * w;
        wsum += w;
    }
    return sum / wsum;
}

float4 ps_glow_h(float4 pos : SV_Position) : SV_Target
{
    return float4(glow_blur(history, floor(pos.xy), float2(1.0, 0.0)), 1.0);
}

float4 ps_glow_v(float4 pos : SV_Position) : SV_Target
{
    return float4(glow_blur(glow, floor(pos.xy), float2(0.0, 1.0)), 1.0);
}

float3 glow_texel(int x, int y)
{
    return glow.Load(int3(clamp(int2(x, y), int2(0, 0), int2(frame) - 1), 0)).rgb;
}

float3 glow_at(float2 s)
{
    float2 f = s - 0.5;
    float2 i0 = floor(f);
    float2 t = f - i0;
    int x = int(i0.x);
    int y = int(i0.y);
    float3 top = lerp(glow_texel(x, y), glow_texel(x + 1, y), t.x);
    float3 bottom = lerp(glow_texel(x, y + 1), glow_texel(x + 1, y + 1), t.x);
    return lerp(top, bottom, t.y);
}

float4 ps_screen(float4 pos : SV_Position) : SV_Target
{
#ifdef VICE_OPENGL
    pos.y = view_height - pos.y;
#endif
    float2 size = rect.zw - rect.xy;
    float2 c = (pos.xy - rect.xy) / size * 2.0 - 1.0;
    bool inside = all(abs(c) <= 1.0);
    c *= 1.0 + curvature * c.yx * c.yx;
    float r = corner * min(size.x, size.y) * 0.5;
    float2 q = (abs(c) - 1.0) * size * 0.5 + r;
    float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
    float mask = saturate(0.5 - dist);
    float2 uv = lerp(c * 0.5 + 0.5, 0.5 - c * 0.5, flip);
    float2 s = uv * frame;
    float3 lit = scan_light(s);
    if (convergence > 0.0) {
        float off = convergence * (0.3 + 0.35 * dot(c, c));
        lit.r = scan_light(s + float2(off, 0.0)).r;
        lit.b = scan_light(s - float2(off, 0.0)).b;
    }
    float vig = 1.0 - vignette * (1.0 - (1.0 - 0.5 * c.x * c.x) * (1.0 - 0.5 * c.y * c.y));
    lit *= vig;
    if (mask_type > 0.5) {
        float3 ph = phosphor_at(floor(pos.xy));
        float3 on = lit * mask_light;
        float3 spill = max(on - 1.0, 0.0) * mask_spill;
        lit = lerp(lit * mask_dark + spill, min(on, 1.0), ph);
    }
    if (halation > 0.0) lit = lerp(lit, glow_at(s) * vig, halation);
    lit *= tint;
    float3 outside = inside ? float3(0.0, 0.0, 0.0) : bg.rgb;
    float3 rgb = pow(saturate(lit), 1.0 / gamma);
    return float4(lerp(outside, rgb, mask), 1.0);
}
