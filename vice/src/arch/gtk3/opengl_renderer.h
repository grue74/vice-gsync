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
#ifndef VICE_OPENGL_RENDERER_H
#define VICE_OPENGL_RENDERER_H

#include "vice.h"

#include <GL/glew.h>

#ifndef MACOS_COMPILE
#include <X11/Xlib.h>
#include <GL/glxew.h>
#endif

#if !defined(MACOS_COMPILE) || defined(USE_MACOS_PACING)
/** \brief Frame pacing and frame doubling with VSync on (see opengl_pacing.c) */
#define OPENGL_PACING
#endif

#include "opengl_pacing.h"
#include "opengl_present_stats.h"

#include <stdbool.h>

#include "render_thread.h"
#include "videoarch.h"

/** \brief A renderer that uses OpenGL to render to a native child window.
 *
 * Because OpenGL + GTK3 just doesn't work that well, this.
 */
extern vice_renderer_backend_t vice_opengl_backend;

/** \brief Rendering context for the OpenGL backend.
 *  \sa video_canvas_s::renderer_context */
typedef struct vice_opengl_renderer_context_s {
    /** \brief needed to coordinate access to the context between vice and main threads */
    pthread_mutex_t *canvas_lock_ptr;

    /** \brief used to coordinate access to native rendering resources */
    pthread_mutex_t render_lock;

    /** \brief While true, render jobs will be skipped. Used during resize on macOS. */
    bool render_skip;

    /** \brief A 'pool' of one thread used to render backbuffers */
    render_thread_t render_thread;

    /** \brief A queue of backbuffers ready for painting to the widget */
    void *render_queue;

#ifdef MACOS_COMPILE
    /** \brief native child window for OpenGL to draw on */
    void *native_view;
#else
    /** \brief connection to the x server */
    Display *x_display;

    /** \brief native child window for OpenGL to draw on */
    Window x_overlay_window;

    /** \brief native graphics context for OpenGL to draw on */
    GC x_overlay_graphics_context;

    /** \brief OpenGL graphics context */
    GLXContext gl_context;
#endif
    /** \brief Less than OpenGL 3.2 uses the legacy renderer */
    bool gl_context_is_legacy;

    /** \brief size of the backing layer in pixels. Can be higher than native_view_width (high dpi) */
    unsigned int gl_backing_layer_width;

    /** \brief size of the backing layer in pixels. Can be higher than native_view_height (high dpi) */
    unsigned int gl_backing_layer_height;

    /** \brief location of the native view in gtk coordinates (which are not pixels) */
    int native_view_x;

    /** \brief location of the native view in gtk coordinates (which are not pixels) */
    int native_view_y;

    /** \brief size of the native view in gtk coordinates (which are not pixels) */
    unsigned int native_view_width;

    /** \brief size of the native view in gtk coordinates (which are not pixels) */
    unsigned int native_view_height;

    /** \brief minimum size for the drawing area, based on emu and aspect ratio settings */
    unsigned int native_view_min_width;

    /** \brief minimum size for the drawing area, based on emu and aspect ratio settings */
    unsigned int native_view_min_height;

    /** \brief background colour for the native view */
    float native_view_bg_r;

    /** \brief background colour for the native view */
    float native_view_bg_g;

    /** \brief background colour for the native view */
    float native_view_bg_b;

    /** \brief GLSL shader */
    GLuint shader_builtin;

    /** \brief GLSL shader */
    GLuint shader_builtin_interlaced;

    /** \brief GLSL shader */
    GLuint shader_bicubic;

    /** \brief GLSL shader */
    GLuint shader_bicubic_interlaced;

    /** \brief The vertex buffer object that holds our vertex data. */
    GLuint vbo;

    /** \brief The vertex array object that gives structure to our vertex data. */
    GLuint vao;

    /** \brief The texture identifier for the GPU's copy of our  machine display. */
    GLuint current_frame_texture;
    unsigned int current_frame_width;
    unsigned int current_frame_height;
    bool interlaced;
    int current_interlace_field;
    float pixel_aspect_ratio;

    /** \brief The texture identifier for the GPU's copy of our  machine display. */
    GLuint previous_frame_texture;
    unsigned int previous_frame_width;
    unsigned int previous_frame_height;

    /** \brief size of the next frame to be emulated */
    unsigned int emulated_width_next;

    /** \brief size of the next frame to be emulated */
    unsigned int emulated_height_next;

    /** \brief pixel aspect ratio of the next frame to be emulated */
    float pixel_aspect_ratio_next;

    /** \brief when the last frame was rendered */
    unsigned long last_render_time;

    /** \brief cached value of the vsync resource to avoid setting it each frame */
    unsigned long cached_vsync_resource;

    /*
     * GPU CRT shader (<CHIP>Filter = VIDEO_FILTER_GPU), see opengl_renderer.c.
     * Same passes as the DirectX renderer: afterglow at the emulated size into
     * crt_history_texture (used in turn), then the screen pass.
     */

    /** \brief afterglow pass program, 0 = not created */
    GLuint crt_program_afterglow;

    /** \brief screen pass program, 0 = not created */
    GLuint crt_program_screen;

    /** \brief halation blur program (one direction per pass), 0 = not created */
    GLuint crt_program_glow;

    /** \brief halation: [0] blurred horizontally, [1] in both directions */
    GLuint crt_glow_texture[2];

    /** \brief framebuffer object for drawing into crt_history_texture */
    GLuint crt_fbo;

    /** \brief afterglow results, linear light */
    GLuint crt_history_texture[2];

    /** \brief size of crt_history_texture, 0 = not created */
    unsigned int crt_history_width;

    /** \brief size of crt_history_texture, 0 = not created */
    unsigned int crt_history_height;

    /** \brief crt_history_texture holding the latest result */
    int crt_history_current;

    /** \brief the shaders could not be created, don't try again */
    bool crt_failed;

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

    /** \brief capture framebuffer and its texture, 0 = not created */
    GLuint capture_fbo;
    GLuint capture_texture;
    unsigned int capture_texture_width;
    unsigned int capture_texture_height;

    /** \brief emulated frame number of the frame on the GPU (shader videos) */
    uint64_t current_frame_tag;

#ifdef OPENGL_PACING
    /** \brief frame pacing with VSync on (see opengl_pacing.c) */
    opengl_pacing_t pacing;

    /** \brief UI frame clock ticks until the monitor refresh rate is checked again */
    int display_check;
#endif

    /** \brief present timing log (see opengl_present_stats.c) */
    opengl_present_stats_t present_stats;

    /** \brief frames dropped because the render queue was full */
    unsigned int dropped_frames;

} vice_opengl_renderer_context_t;

void vice_opengl_renderer_create_child_view(GtkWidget *widget, vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_resize_child_view(GtkWidget *widget, vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_destroy_child_view(vice_opengl_renderer_context_t *context);

void vice_opengl_renderer_make_current(vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_set_viewport(vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_set_vsync(vice_opengl_renderer_context_t *context, bool enable_vsync);
void vice_opengl_renderer_render(vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_present_backbuffer(vice_opengl_renderer_context_t *context);
void vice_opengl_renderer_clear_current(vice_opengl_renderer_context_t *context);
#if defined(MACOS_COMPILE) && defined(OPENGL_PACING)
int vice_opengl_renderer_get_display_hz(vice_opengl_renderer_context_t *context);
#endif

#endif /* #ifndef VICE_OPENGL_RENDERER_H */
