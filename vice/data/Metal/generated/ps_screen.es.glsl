#version 300 es
/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * GPU CRT shader by Jarkko Lehti, part of VICE.
 */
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
} _61;

uniform highp sampler2D SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler;
uniform highp sampler2D SPIRV_Cross_CombinedglowSPIRV_Cross_DummySampler;

layout(location = 0) out highp vec4 _entryPointOutput;

highp vec3 texel(int x, int y)
{
    return texelFetch(SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).xy, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).z).xyz;
}

highp vec3 line_at(highp float x, int y)
{
    highp float fx = x - 0.5;
    highp float x0 = floor(fx);
    highp float t = clamp((((fx - x0) - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0);
    int param = int(x0);
    int param_1 = y;
    int param_2 = int(x0) + 1;
    int param_3 = y;
    return mix(texel(param, param_1), texel(param_2, param_3), vec3(t));
}

highp vec3 beam(highp float d, highp vec3 c)
{
    highp vec3 sigma = mix(vec3(_61.beam_dark), vec3(_61.beam_bright), sqrt(c));
    sigma = max(sigma, c * 0.398942291736602783203125);
    return (c * exp(vec3((-0.5) * (d * d)) / (sigma * sigma))) / (sigma * 2.5066282749176025390625);
}

highp vec3 scan_light(highp vec2 s)
{
    highp float fy = s.y - 0.5;
    highp float y0 = floor(fy);
    highp float d = fy - y0;
    highp float param = s.x;
    int param_1 = int(y0);
    highp vec3 l0 = line_at(param, param_1);
    highp float param_2 = s.x;
    int param_3 = int(y0) + 1;
    highp vec3 l1 = line_at(param_2, param_3);
    highp vec3 flat_lines = mix(l0, l1, vec3(clamp(((d - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0)));
    highp float param_4 = d;
    highp vec3 param_5 = l0;
    highp float param_6 = 1.0 - d;
    highp vec3 param_7 = l1;
    highp vec3 lines = beam(param_4, param_5) + beam(param_6, param_7);
    return mix(flat_lines, lines, vec3(_61.scanlines));
}

highp vec3 phosphor_at(highp vec2 p)
{
    highp float n = _61.mask_size;
    highp float x = p.x;
    highp float y = p.y;
    highp float gap = 0.0;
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
            highp float h = n + 1.0;
            y += (mod(floor(x / n), 2.0) * floor(h * 0.5));
            if (mod(y, h) > (h - 1.5))
            {
                gap = 1.0;
            }
        }
    }
    highp float k = mod(x, n);
    highp vec3 m;
    if (n < 2.5)
    {
        bvec3 _319 = bvec3(k < 0.5);
        m = vec3(_319.x ? vec3(1.0, 0.0, 1.0).x : vec3(0.0, 1.0, 0.0).x, _319.y ? vec3(1.0, 0.0, 1.0).y : vec3(0.0, 1.0, 0.0).y, _319.z ? vec3(1.0, 0.0, 1.0).z : vec3(0.0, 1.0, 0.0).z);
    }
    else
    {
        highp float i = ((n > 3.5) && (n < 4.5)) ? k : floor((k * 3.0) / n);
        m = vec3(step(abs(i), 0.5), step(abs(i - 1.0), 0.5), step(abs(i - 2.0), 0.5));
    }
    return m * (1.0 - gap);
}

highp vec3 glow_texel(int x, int y)
{
    return texelFetch(SPIRV_Cross_CombinedglowSPIRV_Cross_DummySampler, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).xy, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).z).xyz;
}

highp vec3 glow_at(highp vec2 s)
{
    highp vec2 f = s - vec2(0.5);
    highp vec2 i0 = floor(f);
    highp vec2 t = f - i0;
    int x = int(i0.x);
    int y = int(i0.y);
    int param = x;
    int param_1 = y;
    int param_2 = x + 1;
    int param_3 = y;
    highp vec3 top = mix(glow_texel(param, param_1), glow_texel(param_2, param_3), vec3(t.x));
    int param_4 = x;
    int param_5 = y + 1;
    int param_6 = x + 1;
    int param_7 = y + 1;
    highp vec3 bottom = mix(glow_texel(param_4, param_5), glow_texel(param_6, param_7), vec3(t.x));
    return mix(top, bottom, vec3(t.y));
}

highp vec4 _ps_screen(inout highp vec4 pos)
{
    pos.y = _61.view_height - pos.y;
    highp vec2 size = _61.rect.zw - _61.rect.xy;
    highp vec2 c = (((pos.xy - _61.rect.xy) / size) * 2.0) - vec2(1.0);
    bool inside = all(lessThanEqual(abs(c), vec2(1.0)));
    c *= (vec2(1.0) + ((c.yx * _61.curvature) * c.yx));
    highp float r = (_61.corner * min(size.x, size.y)) * 0.5;
    highp vec2 q = (((abs(c) - vec2(1.0)) * size) * 0.5) + vec2(r);
    highp float dist = (length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0)) - r;
    highp float mask = clamp(0.5 - dist, 0.0, 1.0);
    highp vec2 uv = mix((c * 0.5) + vec2(0.5), vec2(0.5) - (c * 0.5), _61.flip);
    highp vec2 s = uv * _61.frame;
    highp vec2 param = s;
    highp vec3 lit = scan_light(param);
    if (_61.convergence > 0.0)
    {
        highp float off = _61.convergence * (0.300000011920928955078125 + (0.3499999940395355224609375 * dot(c, c)));
        highp vec2 param_1 = s + vec2(off, 0.0);
        lit.x = scan_light(param_1).x;
        highp vec2 param_2 = s - vec2(off, 0.0);
        lit.z = scan_light(param_2).z;
    }
    highp float vig = 1.0 - (_61.vignette * (1.0 - ((1.0 - ((0.5 * c.x) * c.x)) * (1.0 - ((0.5 * c.y) * c.y)))));
    lit *= vig;
    if (_61.mask_type > 0.5)
    {
        highp vec2 param_3 = floor(pos.xy);
        highp vec3 ph = phosphor_at(param_3);
        highp vec3 on = lit * _61.mask_light;
        highp vec3 spill = max(on - vec3(1.0), vec3(0.0)) * _61.mask_spill;
        lit = mix((lit * _61.mask_dark) + spill, min(on, vec3(1.0)), ph);
    }
    if (_61.halation > 0.0)
    {
        highp vec2 param_4 = s;
        lit = mix(lit, glow_at(param_4) * vig, vec3(_61.halation));
    }
    lit *= _61.tint;
    bvec3 _684 = bvec3(inside);
    highp vec3 outside = vec3(_684.x ? vec3(0.0).x : _61.bg.xyz.x, _684.y ? vec3(0.0).y : _61.bg.xyz.y, _684.z ? vec3(0.0).z : _61.bg.xyz.z);
    highp vec3 rgb = pow(clamp(lit, vec3(0.0), vec3(1.0)), vec3(1.0 / _61.gamma));
    return vec4(mix(outside, rgb, vec3(mask)), 1.0);
}

void main()
{
    highp vec4 pos = gl_FragCoord;
    highp vec4 param = pos;
    highp vec4 _716 = _ps_screen(param);
    _entryPointOutput = _716;
}
