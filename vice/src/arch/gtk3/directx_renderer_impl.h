/**
 * \file directx_renderer.h
 * \brief   DirectX-based renderer for the GTK3 backend.
 *
 * \author David Hogan <david.q.hogan@gmail.com>
 */

/* This file is part of VICE, the Versatile Commodore Emulator.
 * See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */
#ifndef VICE_DIRECTX_RENDERER_IMPL_H
#define VICE_DIRECTX_RENDERER_IMPL_H

#include "vice.h"

#ifdef WINDOWS_COMPILE

#include <windows.h>

#include <d3d11_1.h>
#include <d2d1_1.h>
#include <glib.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "render_thread.h"

/** \brief Blocks of frame pacing history (see PACING_BLOCKS in directx_renderer_impl.cc) */
#define PACING_HISTORY_BLOCKS 6

/** \brief Rendering context for the DirectX backend.
 *  \sa video_canvas_s::renderer_context */
typedef struct vice_directx_renderer_context_s {
    /** \brief needed to coordinate access to the context between vice and main threads */
    pthread_mutex_t *canvas_lock_ptr;

    /** \brief used to coordinate access to native rendering resources */
    pthread_mutex_t render_lock;

    /** \brief A 'pool' of one thread used to render backbuffers via directx */
    render_thread_t render_thread;

    /** \brief A queue of backbuffers ready for painting to the widget */
    void *render_queue;

    /** \brief native child window for DirectX to draw on */
    HWND window;

    /** \brief minimum size for the drawing area, based on emu and aspect ratio settings */
    unsigned int window_min_width;

    /** \brief minimum size for the drawing area, based on emu and aspect ratio settings */
    unsigned int window_min_height;

    /* So many DirectX */
    ID3D11Device1 *d3d_device;
    ID3D11DeviceContext1 *d3d_device_context;
    IDXGIDevice1 *dxgi_device;
    ID2D1Factory1 *d2d_factory;
    ID2D1Device *d2d_device;
    ID2D1DeviceContext *d2d_device_context;
    ID2D1Effect *d2d_effect_strip_alpha;
    ID2D1Effect *d2d_effect_premultiply_alpha;
    ID2D1Effect *d2d_effect_combine;
    ID2D1Effect *d2d_effect_scale;

    IDXGIAdapter *dxgi_adapter;
    IDXGIFactory2 *dxgi_factory;
    IDXGISwapChain1 *d3d_swap_chain;
    IDXGISurface *dxgi_surface;
    ID2D1Bitmap1 *dxgi_bitmap;

    /** \brief Direct2D bitmap used to get emu bitmap into the GPU */
    ID2D1Bitmap *render_bitmap;

    /** \brief size of the current gpu bitmap in pixels */
    unsigned int bitmap_width;

    /** \brief size of the current gpu bitmap in pixels */
    unsigned int bitmap_height;

    /** \brief Direct2D bitmap used to retain the last frame */
    ID2D1Bitmap *previous_frame_render_bitmap;

    /** \brief size of the current gpu bitmap in pixels */
    unsigned int previous_frame_bitmap_width;

    /** \brief size of the current gpu bitmap in pixels */
    unsigned int previous_frame_bitmap_height;

    /** \brief Where emu bitmap gets placed on the target surface */
    D2D1_RECT_F render_dest_rect;

    /** \brief Background colour */
    D2D1_COLOR_F render_bg_colour;

    /** \brief location of the directx viewport in window pixels */
    unsigned int viewport_x;

    /** \brief size of the directx viewport in window pixels */
    unsigned int viewport_y;

    /** \brief size of the directx viewport in window pixels */
    unsigned int viewport_width;

    /** \brief size of the directx viewport in window pixels */
    unsigned int viewport_height;

    /** \brief used to signal that the viewport has resized */
    bool resized;

    /** \brief aspect ratio of each pixel in the current gpu bitmap */
    float pixel_aspect_ratio;

    /** \brief size of the next emulated frame */
    unsigned int emulated_width_next;

    /** \brief size of the NEXT emulated frame */
    unsigned int emulated_height_next;

    /** \brief pixel aspect ratio of the next emulated frame */
    float pixel_aspect_ratio_next;

    /** \brief if the next render should use interlaced mode */
    bool interlaced;

    /** \brief the even/odd of the most recent interlaced field */
    int current_interlace_field;

    /** \brief swap chain uses the flip presentation model (needed for VRR / G-Sync in windowed mode) */
    bool flip_model;

    /** \brief swap chain was created with DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING */
    bool allow_tearing;

    /** \brief don't try flip model again after it failed once */
    bool flip_model_failed;

    /**
     * \brief when to try creating the swap chain again after it failed (ms)
     *
     * It fails when the window can't be shown (e.g. no interactive desktop).
     * The device is kept and the swap chain retried now and then: recreating
     * everything every frame costs a whole core and stalls the emulator.
     */
    double swap_chain_retry_ms;

    /** \brief the missing swap chain / render target has been logged */
    bool swap_chain_failure_logged;

    /*
     * Frame pacing. The emulator is paced by the audio device and delivers
     * frames in bursts (several ms of jitter). With VSync on, presents are
     * spread out evenly at the measured emulated frame rate instead, so a
     * variable refresh rate display gets a steady rhythm.
     */

    /** \brief high resolution waitable timer used by the render thread */
    HANDLE pacing_timer;

    /** \brief when the next frame should be presented (ms), 0 = not started */
    double pacing_next_ms;

    /** \brief the steady clock's time for the frame being shown (ms) */
    double pacing_planned_ms;

    /** \brief when the render thread took the frame being shown (ms) */
    double pacing_dequeued_ms;

    /** \brief paced frames since the pacing (re)started, up to PACING_WARMUP_FRAMES */
    int pacing_frames;

    /** \brief time between emulated frames used for pacing (ms) */
    double pacing_period_ms;

    /** \brief measured time between emulated frames, slowly averaged (ms) */
    double pacing_measured_ms;

    /** \brief clock shift still to be done, positive = later (ms) */
    double pacing_adjust_ms;

    /** \brief clock shift done since the pacing started (ms) */
    double pacing_shift_ms;

    /** \brief completion time of the previous frame (ms) */
    double pacing_last_completed_ms;

    /** \brief least slack seen in the current window, without shifts (ms) */
    double pacing_min_wait_ms;

    /** \brief frames seen in the current window */
    int pacing_window_frames;

    /** \brief least slack of each recent block of frames, without shifts (ms) */
    double pacing_block_min_ms[PACING_HISTORY_BLOCKS];

    /** \brief block of pacing_block_min_ms[] filled next */
    int pacing_block_index;

    /** \brief refresh rate of the display showing the window (Hz), 0 = unknown */
    int pacing_display_hz;

    /** \brief paced frames until the display refresh rate is checked again */
    int pacing_display_check;

    /*
     * CRT beam simulation (<CHIP>CRTBeamSim). Each frame is first scaled into
     * crt_source by Direct2D, then a pixel shader draws several subframes from
     * it into the back buffer, lighting the rows like a rolling CRT scan.
     */

    /** \brief the scaled emulated frame, render target for Direct2D, shader input */
    ID3D11Texture2D *crt_source_texture;

    /** \brief shader view of crt_source_texture */
    ID3D11ShaderResourceView *crt_source_srv;

    /** \brief Direct2D view of crt_source_texture */
    ID2D1Bitmap1 *crt_source_bitmap;

    /** \brief the swap chain back buffer as a D3D render target */
    ID3D11RenderTargetView *crt_backbuffer_rtv;

    /** \brief fullscreen triangle vertex shader */
    ID3D11VertexShader *crt_vertex_shader;

    /** \brief rolling scan pixel shader */
    ID3D11PixelShader *crt_pixel_shader;

    /** \brief shader parameters */
    ID3D11Buffer *crt_constants;

    /** \brief shaders could not be created, don't try again */
    bool crt_failed;

    /** \brief <CHIP>CRTBeamPersistence for the frame being drawn (%) */
    int crt_persistence;

    /** \brief <CHIP>CRTBeamDecay for the frame being drawn (%) */
    int crt_decay;

    /** \brief subframes per frame last logged */
    int crt_logged_subframes;

    /*
     * GPU CRT shader (<CHIP>Filter = VIDEO_FILTER_GPU). The emulated frame
     * (VICE's PAL colour, 1x1) goes into a texture at its own size. An
     * afterglow pass mixes it with the decayed previous result (linear
     * light, once per emulated frame), then the screen pass draws it with
     * curvature, rounded corners and scanlines into the back buffer, or into
     * crt_source_texture when the beam simulation is on as well.
     */

    /** \brief emulated frame at its own size: [0] = latest field, [1] = the one before */
    ID3D11Texture2D *shader_frame_texture[2];

    /** \brief shader views of shader_frame_texture */
    ID3D11ShaderResourceView *shader_frame_srv[2];

    /** \brief size of shader_frame_texture in pixels */
    unsigned int shader_frame_width[2];

    /** \brief size of shader_frame_texture in pixels */
    unsigned int shader_frame_height[2];

    /** \brief afterglow results, linear light, used in turn */
    ID3D11Texture2D *shader_history_texture[2];

    /** \brief shader views of shader_history_texture */
    ID3D11ShaderResourceView *shader_history_srv[2];

    /** \brief render target views of shader_history_texture */
    ID3D11RenderTargetView *shader_history_rtv[2];

    /** \brief size of shader_history_texture in pixels */
    unsigned int shader_history_width;

    /** \brief size of shader_history_texture in pixels */
    unsigned int shader_history_height;

    /** \brief shader_history_texture holding the latest result */
    int shader_history_current;

    /** \brief shader_history_texture is cleared and holds a result */
    bool shader_history_valid;

    /** \brief fullscreen triangle vertex shader */
    ID3D11VertexShader *shader_vertex_shader;

    /** \brief afterglow pass */
    ID3D11PixelShader *shader_afterglow_ps;

    /** \brief screen pass: curvature, corners, scanlines */
    ID3D11PixelShader *shader_screen_ps;

    /** \brief halation blur passes: horizontal, vertical */
    ID3D11PixelShader *shader_glow_h_ps;
    ID3D11PixelShader *shader_glow_v_ps;

    /** \brief halation: [0] blurred horizontally, [1] in both directions */
    ID3D11Texture2D *shader_glow_texture[2];
    ID3D11ShaderResourceView *shader_glow_srv[2];
    ID3D11RenderTargetView *shader_glow_rtv[2];

    /** \brief parameters of both passes */
    ID3D11Buffer *shader_constants;

    /** \brief crt_source_texture as a render target (screen pass with beam simulation) */
    ID3D11RenderTargetView *shader_crt_source_rtv;

    /** \brief shaders could not be created, don't try again */
    bool shader_failed;

    /*
     * GPU shader capture (screenshots, videos): another thread asks for it
     * (capture_state = 1), the render thread draws the screen pass once more
     * into capture_texture at capture_width x capture_height, reads it back
     * into capture_rgb and sets capture_state to 2 (done) or 3 (failed).
     * capture_lock is held by the render thread for the whole capture.
     */
    pthread_mutex_t capture_lock;
    pthread_cond_t capture_cond;
    int capture_state;
    unsigned int capture_width;
    unsigned int capture_height;
    unsigned char *capture_rgb;

    /** \brief capture render target and its CPU readable copy */
    ID3D11Texture2D *capture_texture;
    ID3D11RenderTargetView *capture_rtv;
    ID3D11Texture2D *capture_staging;
    unsigned int capture_texture_width;
    unsigned int capture_texture_height;

    /** \brief emulated frame number of the frame on the GPU (shader videos) */
    uint64_t current_frame_tag;

} vice_directx_renderer_context_t;

#define DX_CAPTURE_IDLE         0
#define DX_CAPTURE_REQUESTED    1
#define DX_CAPTURE_DONE         2
#define DX_CAPTURE_FAILED       3

double vice_directx_now_ms(void);

void vice_directx_impl_log_windows_error(const char *prefix);

void vice_directx_destroy_context_impl(vice_directx_renderer_context_t *context);

void vice_directx_impl_async_render(void *pool_data, void *job_data);

#ifdef __cplusplus
} /* extern "C" { */
#endif

#endif /* #ifdef WINDOWS_COMPILE */

#endif /* #ifndef VICE_DIRECTX_RENDERER_IMPL_H */
