#include "vice.h"
#include <stdint.h>
#include <stdlib.h>
#include <emscripten.h>
#include "videoarch.h"
#include "video.h"
#include "palette.h"
#include "resources.h"
#include "autostart.h"
#include "kbdbuf.h"
#include "vsync.h"
#include "viewport.h"
#include "../gtk3/crt_shader_params.h"

extern uint8_t mem_ram[];
int wasm_peek(int address);
void wasm_type(const char *text);
int wasm_load(const char *path);
void wasm_end_frame(void);
void wasm_warp(int enabled);
int wasm_resource(const char *name, int value);
int wasm_get_resource(const char *name);
void wasm_crt_params(int height, double frame_ms);
static uint8_t *pixels;
static unsigned int allocated;
static video_canvas_t *active_canvas;

EM_JS(void, browser_params, (const float *values, int count), {
    Module.onCRTParams(Array.from(HEAPF32.subarray(values >> 2, (values >> 2) + count)));
});

EMSCRIPTEN_KEEPALIVE int wasm_resource(const char *name, int value)
{
    return resources_set_int(name, value);
}

EMSCRIPTEN_KEEPALIVE int wasm_get_resource(const char *name)
{
    int value;
    return resources_get_int(name, &value) < 0 ? -1 : value;
}

EMSCRIPTEN_KEEPALIVE void wasm_crt_params(int height, double frame_ms)
{
    video_render_config_t *c = active_canvas->videoconfig;
    crt_shader_mask_t mask;
    float dark, bright, tint[3], decay[3];
    int mono = crt_shader_monitor_tint(c->crt_shader_monitor, tint);
    crt_shader_beam_sigmas(c->crt_shader_beam_width, c->crt_shader_beam_grow, &dark, &bright);
    crt_shader_mask_params(mono ? 0 : c->crt_shader_mask_type, c->crt_shader_mask,
                          c->crt_shader_mask_size, c->crt_shader_bloom, height, &mask);
    crt_shader_afterglow_decay(c->crt_shader_afterglow, mono ? 0 : c->crt_shader_afterglow_colour,
                              frame_ms, decay);
    float values[] = {
        c->crt_shader_curved ? c->crt_shader_curvature * 0.0012f : 0,
        c->crt_shader_corner * 0.0012f, c->crt_shader_scanlines / 100.0f,
        dark, bright, mask.type, mask.size, mask.dark, mask.light, mask.spill,
        c->crt_shader_halation * 0.005f, c->crt_shader_vignette / 100.0f,
        mono ? 0 : c->crt_shader_convergence / 100.0f,
        tint[0], tint[1], tint[2], decay[0], decay[1], decay[2], (float)mono
    };
    browser_params(values, sizeof(values) / sizeof(values[0]));
}

EM_JS(void, browser_video, (const uint8_t *data, int width, int height), {
    Module.onVideo(HEAPU8.subarray(data, data + width * height * 4), width, height);
});

EM_ASYNC_JS(void, browser_frame, (double hz, int warp), {
    await Module.onFrame(hz, warp);
});

EMSCRIPTEN_KEEPALIVE int wasm_peek(int address) { return mem_ram[address & 65535]; }
EMSCRIPTEN_KEEPALIVE void wasm_type(const char *text) { kbdbuf_feed(text); }
EMSCRIPTEN_KEEPALIVE int wasm_load(const char *path) { return autostart_autodetect(path, NULL, 0, AUTOSTART_MODE_RUN); }
EMSCRIPTEN_KEEPALIVE void wasm_warp(int enabled) { vsync_set_warp_mode(enabled); }
void wasm_end_frame(void) { browser_frame(vsync_get_refresh_frequency(), vsync_get_warp_mode()); }
int video_arch_get_active_chip(void) { return VIDEO_CHIP_VICII; }
void video_arch_canvas_init(video_canvas_t *canvas) { }
int video_arch_cmdline_options_init(void) { return 0; }
int video_arch_resources_init(void) { return 0; }
void video_arch_resources_shutdown(void) { }
char video_canvas_can_resize(video_canvas_t *canvas) { return 1; }
video_canvas_t *video_canvas_create(video_canvas_t *canvas, unsigned int *width, unsigned int *height, int mapped)
{
    canvas->created = 1;
    active_canvas = canvas;
    return canvas;
}
void video_canvas_destroy(video_canvas_t *canvas) { free(pixels); pixels = NULL; allocated = 0; }
void video_canvas_resize(video_canvas_t *canvas, char resize_canvas) { }
int video_canvas_set_palette(video_canvas_t *canvas, palette_t *palette)
{
    unsigned int i;
    canvas->palette = palette;
    for (i = 0; i < palette->num_entries; ++i) {
        palette_entry_t *p = &palette->entries[i];
        video_render_setphysicalcolor(canvas->videoconfig, i,
            p->red | (p->green << 8) | (p->blue << 16) | 0xff000000, 32);
    }
    for (i = 0; i < 256; ++i) {
        video_render_setrawrgb(&canvas->videoconfig->color_tables, i, i, i << 8, i << 16);
    }
    video_render_setrawalpha(&canvas->videoconfig->color_tables, 0xff000000);
    video_render_initraw(canvas->videoconfig);
    return 0;
}
void video_canvas_refresh(video_canvas_t *canvas, unsigned int xs, unsigned int ys,
                          unsigned int xi, unsigned int yi, unsigned int w, unsigned int h)
{
    w = canvas->draw_buffer->canvas_width;
    h = canvas->draw_buffer->canvas_height;
    xs = canvas->viewport->first_x + canvas->geometry->extra_offscreen_border_left;
    ys = canvas->viewport->first_line;
    unsigned int size = w * h * 4;
    if (!canvas->created || !w || !h) return;
    if (size > allocated) {
        pixels = realloc(pixels, size);
        if (!pixels) abort();
        allocated = size;
    }
    video_canvas_render(canvas, pixels, w, h, xs, ys, 0, 0, w * 4);
    browser_video(pixels, w, h);
}
int video_init(void) { return 0; }
void video_shutdown(void) { }
