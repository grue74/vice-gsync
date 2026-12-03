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
} _61;

uniform sampler2D SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler;
uniform sampler2D SPIRV_Cross_CombinedglowSPIRV_Cross_DummySampler;

out vec4 _entryPointOutput;

vec3 texel(int x, int y)
{
    return texelFetch(SPIRV_Cross_CombinedhistorySPIRV_Cross_DummySampler, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).xy, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).z).xyz;
}

vec3 line_at(float x, int y)
{
    float fx = x - 0.5;
    float x0 = floor(fx);
    float t = clamp((((fx - x0) - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0);
    int param = int(x0);
    int param_1 = y;
    int param_2 = int(x0) + 1;
    int param_3 = y;
    return mix(texel(param, param_1), texel(param_2, param_3), vec3(t));
}

vec3 beam(float d, vec3 c)
{
    vec3 sigma = mix(vec3(_61.beam_dark), vec3(_61.beam_bright), sqrt(c));
    sigma = max(sigma, c * 0.398942291736602783203125);
    return (c * exp(vec3((-0.5) * (d * d)) / (sigma * sigma))) / (sigma * 2.5066282749176025390625);
}

vec3 scan_light(vec2 s)
{
    float fy = s.y - 0.5;
    float y0 = floor(fy);
    float d = fy - y0;
    float param = s.x;
    int param_1 = int(y0);
    vec3 l0 = line_at(param, param_1);
    float param_2 = s.x;
    int param_3 = int(y0) + 1;
    vec3 l1 = line_at(param_2, param_3);
    vec3 flat_lines = mix(l0, l1, vec3(clamp(((d - 0.5) * _61.sharpness) + 0.5, 0.0, 1.0)));
    float param_4 = d;
    vec3 param_5 = l0;
    float param_6 = 1.0 - d;
    vec3 param_7 = l1;
    vec3 lines = beam(param_4, param_5) + beam(param_6, param_7);
    return mix(flat_lines, lines, vec3(_61.scanlines));
}

vec3 phosphor_at(vec2 p)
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
    vec3 m;
    if (n < 2.5)
    {
        bvec3 _319 = bvec3(k < 0.5);
        m = vec3(_319.x ? vec3(1.0, 0.0, 1.0).x : vec3(0.0, 1.0, 0.0).x, _319.y ? vec3(1.0, 0.0, 1.0).y : vec3(0.0, 1.0, 0.0).y, _319.z ? vec3(1.0, 0.0, 1.0).z : vec3(0.0, 1.0, 0.0).z);
    }
    else
    {
        float i = ((n > 3.5) && (n < 4.5)) ? k : floor((k * 3.0) / n);
        m = vec3(step(abs(i), 0.5), step(abs(i - 1.0), 0.5), step(abs(i - 2.0), 0.5));
    }
    return m * (1.0 - gap);
}

vec3 glow_texel(int x, int y)
{
    return texelFetch(SPIRV_Cross_CombinedglowSPIRV_Cross_DummySampler, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).xy, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(_61.frame) - ivec2(1)), 0).z).xyz;
}

vec3 glow_at(vec2 s)
{
    vec2 f = s - vec2(0.5);
    vec2 i0 = floor(f);
    vec2 t = f - i0;
    int x = int(i0.x);
    int y = int(i0.y);
    int param = x;
    int param_1 = y;
    int param_2 = x + 1;
    int param_3 = y;
    vec3 top = mix(glow_texel(param, param_1), glow_texel(param_2, param_3), vec3(t.x));
    int param_4 = x;
    int param_5 = y + 1;
    int param_6 = x + 1;
    int param_7 = y + 1;
    vec3 bottom = mix(glow_texel(param_4, param_5), glow_texel(param_6, param_7), vec3(t.x));
    return mix(top, bottom, vec3(t.y));
}

vec4 _ps_screen(inout vec4 pos)
{
    pos.y = _61.view_height - pos.y;
    vec2 size = _61.rect.zw - _61.rect.xy;
    vec2 c = (((pos.xy - _61.rect.xy) / size) * 2.0) - vec2(1.0);
    bool inside = all(lessThanEqual(abs(c), vec2(1.0)));
    c *= (vec2(1.0) + ((c.yx * _61.curvature) * c.yx));
    float r = (_61.corner * min(size.x, size.y)) * 0.5;
    vec2 q = (((abs(c) - vec2(1.0)) * size) * 0.5) + vec2(r);
    float dist = (length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0)) - r;
    float mask = clamp(0.5 - dist, 0.0, 1.0);
    vec2 uv = mix((c * 0.5) + vec2(0.5), vec2(0.5) - (c * 0.5), _61.flip);
    vec2 s = uv * _61.frame;
    vec2 param = s;
    vec3 lit = scan_light(param);
    if (_61.convergence > 0.0)
    {
        float off = _61.convergence * (0.300000011920928955078125 + (0.3499999940395355224609375 * dot(c, c)));
        vec2 param_1 = s + vec2(off, 0.0);
        lit.x = scan_light(param_1).x;
        vec2 param_2 = s - vec2(off, 0.0);
        lit.z = scan_light(param_2).z;
    }
    float vig = 1.0 - (_61.vignette * (1.0 - ((1.0 - ((0.5 * c.x) * c.x)) * (1.0 - ((0.5 * c.y) * c.y)))));
    lit *= vig;
    if (_61.mask_type > 0.5)
    {
        vec2 param_3 = floor(pos.xy);
        vec3 ph = phosphor_at(param_3);
        vec3 on = lit * _61.mask_light;
        vec3 spill = max(on - vec3(1.0), vec3(0.0)) * _61.mask_spill;
        lit = mix((lit * _61.mask_dark) + spill, min(on, vec3(1.0)), ph);
    }
    if (_61.halation > 0.0)
    {
        vec2 param_4 = s;
        lit = mix(lit, glow_at(param_4) * vig, vec3(_61.halation));
    }
    lit *= _61.tint;
    bvec3 _684 = bvec3(inside);
    vec3 outside = vec3(_684.x ? vec3(0.0).x : _61.bg.xyz.x, _684.y ? vec3(0.0).y : _61.bg.xyz.y, _684.z ? vec3(0.0).z : _61.bg.xyz.z);
    vec3 rgb = pow(clamp(lit, vec3(0.0), vec3(1.0)), vec3(1.0 / _61.gamma));
    return vec4(mix(outside, rgb, vec3(mask)), 1.0);
}

void main()
{
    vec4 pos = gl_FragCoord;
    vec4 param = pos;
    vec4 _716 = _ps_screen(param);
    _entryPointOutput = _716;
}
