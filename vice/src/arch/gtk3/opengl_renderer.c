/**
 * \file opengl_renderer.c
 * \brief   OpenGL renderer for the GTK3 backend.
 *
 * \author Michael C. Martin <mcmartin@gmail.com>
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

#include "vice.h"

#include "opengl_renderer.h"

#include <assert.h>
#include <gtk/gtk.h>
#include <math.h>

#ifdef MACOS_COMPILE
#include <CoreGraphics/CGDirectDisplay.h>
#endif

#include "archdep.h"
#include "crt_shader_params.h"
#include "lib.h"
#include "log.h"
#include "machine.h"
#include "monitor.h"
#include "palette.h"
#include "render_queue.h"
#include "screenshot.h"
#include "resources.h"
#include "sysfile.h"
#include "ui.h"
#include "uistatusbar.h"
#include "util.h"
#include "vsync.h"
#include "vsyncapi.h"

#ifdef MACOS_COMPILE
#include "macOS-util.h"
#endif

log_t opengl_log = LOG_DEFAULT;

#define GL_CAPTURE_IDLE         0
#define GL_CAPTURE_REQUESTED    1
#define GL_CAPTURE_DONE         2
#define GL_CAPTURE_FAILED       3

#define CANVAS_LOCK() pthread_mutex_lock(&canvas->lock)
#define CANVAS_UNLOCK() pthread_mutex_unlock(&canvas->lock)
#define RENDER_LOCK() pthread_mutex_lock(&context->render_lock)
#define RENDER_UNLOCK() pthread_mutex_unlock(&context->render_lock)

typedef vice_opengl_renderer_context_t context_t;

static void on_widget_realized(GtkWidget *widget, gpointer data);
static void on_widget_unrealized(GtkWidget *widget, gpointer data);
static void on_widget_resized(GtkWidget *widget, GdkRectangle *allocation, gpointer data);
static void on_widget_monitors_changed(GdkScreen *screen, gpointer data);
#ifdef MACOS_COMPILE
static void on_top_level_widget_resized(GtkWidget *widget, GdkRectangle *allocation, gpointer data);
#endif
static void render(void *job_data, void *pool_data);

static GLuint create_shader(GLenum shader_type, const char *text);
static GLuint create_shader_program(char *vertex_shader_filename, char *fragment_shader_filename);

/** \brief Raw geometry for the machine screen.
 *
 * The first sixteen elements describe a rectangle the size of the
 * entire display area, and the last eight assign texture coordinates
 * to each corner.
 */
static float vertexData[16 + 8] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 0.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
         1.0f,  1.0f, 0.0f, 1.0f,
        /* normal */
        0.0f,  1.0f,
        1.0f,  1.0f,
        0.0f,  0.0f,
        1.0f,  0.0f
};

static const float vertexDataPatches[4][8] = {
    { 0.0f, 1.0f,  1.0f, 1.0f,  0.0f, 0.0f,  1.0f, 0.0f },  /* normal */
    { 1.0f, 1.0f,  0.0f, 1.0f,  1.0f, 0.0f,  0.0f, 0.0f },  /* flip x */
    { 0.0f, 0.0f,  1.0f, 0.0f,  0.0f, 1.0f,  1.0f, 1.0f,},  /* flip y */
    { 1.0f, 0.0f,  0.0f, 0.0f,  1.0f, 1.0f,  0.0f, 1.0f },  /* flip x & y */
};

static const float model_matrix[2][16] = {
    { /* ident, no rotation */
      1.0f,   0.0f, 0.0f, 0.0f,
      0.0f,   1.0f, 0.0f, 0.0f,
      0.0f,   0.0f, 1.0f, 0.0f,
      0.0f,   0.0f, 0.0f, 1.0f
    }, {
      /* rotated 90 degr clockwise */
      0.0f,   1.0f, 0.0f, 0.0f,
     -1.0f,   0.0f, 0.0f, 0.0f,
      0.0f,   0.0f, 1.0f, 0.0f,
      0.0f,   0.0f, 0.0f, 1.0f
    }
};

/**/

static void vice_opengl_initialise_canvas(video_canvas_t *canvas)
{
    context_t *context;

    CANVAS_LOCK();

    opengl_log = log_open("OpenGL");

    /* First initialise the context_t that we'll need everywhere */
    context = lib_calloc(1, sizeof(context_t));
    context->cached_vsync_resource = -1;
#ifdef OPENGL_PACING
    opengl_pacing_init(&context->pacing);
#endif
    opengl_present_stats_init(&context->present_stats);

    context->canvas_lock_ptr = &canvas->lock;
    pthread_mutex_init(&context->render_lock, NULL);
    pthread_mutex_init(&context->capture_lock, NULL);
    pthread_cond_init(&context->capture_cond, NULL);
    context->render_queue = render_queue_create();

    canvas->renderer_context = context;

    g_signal_connect(canvas->event_box, "realize", G_CALLBACK (on_widget_realized), canvas);
    g_signal_connect(canvas->event_box, "unrealize", G_CALLBACK (on_widget_unrealized), canvas);
    g_signal_connect_unlocked(canvas->event_box, "size-allocate", G_CALLBACK(on_widget_resized), canvas);

    CANVAS_UNLOCK();
}

static void vice_opengl_destroy_context(video_canvas_t *canvas)
{
    context_t *context;

    CANVAS_LOCK();

    context = canvas->renderer_context;

    /* Release all backbuffers on the render queue and delloc it */
    render_queue_destroy(context->render_queue);
    context->render_queue = NULL;

    pthread_mutex_destroy(&context->render_lock);
    pthread_mutex_destroy(&context->capture_lock);
    pthread_cond_destroy(&context->capture_cond);

    lib_free(context);

    canvas->renderer_context = NULL;

    CANVAS_UNLOCK();
}

static void on_widget_realized(GtkWidget *widget, gpointer data)
{
    video_canvas_t *canvas = data;
    context_t *context = canvas->renderer_context;
    GtkAllocation allocation;
    gint gtk_scale;

    CANVAS_LOCK();

    gtk_widget_get_allocation(widget, &allocation);
    context->native_view_width  = allocation.width;
    context->native_view_height = allocation.height;

    gtk_scale = gtk_widget_get_scale_factor(widget);
    context->gl_backing_layer_width     = context->native_view_width  * gtk_scale;
    context->gl_backing_layer_height    = context->native_view_height * gtk_scale;

    /* Create a native child window to render onto */
    vice_opengl_renderer_create_child_view(widget, context);

    /* OpenGL initialisation */
    vice_opengl_renderer_make_current(context);

    if (!context->gl_context_is_legacy) {
        context->shader_builtin             = create_shader_program("viewport.vert", "builtin.frag");
        context->shader_builtin_interlaced  = create_shader_program("viewport.vert", "builtin-interlaced.frag");
        context->shader_bicubic             = create_shader_program("viewport.vert", "bicubic.frag");
        context->shader_bicubic_interlaced  = create_shader_program("viewport.vert", "bicubic-interlaced.frag");

        glGenBuffers(1, &context->vbo);
        glBindBuffer(GL_ARRAY_BUFFER, context->vbo);
#if 0
        /* FIXME: we should really do flipx/flipy in the shader instead */
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertexData), vertexData, GL_STATIC_DRAW);
#else
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertexData), vertexData, GL_DYNAMIC_DRAW);
#endif
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glGenVertexArrays(1, &context->vao);
    }

    glGenTextures(1, &context->current_frame_texture);
    glGenTextures(1, &context->previous_frame_texture);

    /* GPU CRT shader objects belong to the GL context: created when first used */
    context->crt_program_afterglow = 0;
    context->crt_program_screen = 0;
    context->crt_program_glow = 0;
    context->crt_fbo = 0;
    context->crt_history_width = 0;
    context->crt_history_height = 0;
    context->crt_failed = false;
    context->capture_fbo = 0;
    context->capture_texture = 0;
    context->capture_texture_width = 0;
    context->capture_texture_height = 0;

    vice_opengl_renderer_clear_current(context);

    /* Create an exclusive single thread 'pool' for executing render jobs */
    context->render_thread = render_thread_create(render, canvas);

    /* Monitor display DPI changes */
    g_signal_connect_unlocked(gtk_widget_get_screen(widget), "monitors_changed", G_CALLBACK(on_widget_monitors_changed), canvas);

#ifdef MACOS_COMPILE
    /* Due to the weird inverted native co-ordinates on macOS, we also need to layout when the window size changes */
    g_signal_connect_unlocked(gtk_widget_get_toplevel(canvas->event_box), "size-allocate", G_CALLBACK(on_top_level_widget_resized), canvas);
#endif
    CANVAS_UNLOCK();
}

static void on_widget_unrealized(GtkWidget *widget, gpointer data)
{
    video_canvas_t *canvas = data;
    context_t *context = canvas->renderer_context;

    g_signal_handlers_disconnect_by_func(gtk_widget_get_screen(widget), G_CALLBACK(on_widget_monitors_changed), canvas);

#ifdef MACOS_COMPILE
    g_signal_handlers_disconnect_by_func(gtk_widget_get_toplevel(canvas->event_box), G_CALLBACK(on_top_level_widget_resized), canvas);
#endif

    CANVAS_LOCK();

    /* Remove and dealloc the child view */
    vice_opengl_renderer_destroy_child_view(context);

    CANVAS_UNLOCK();
}

/** The underlying GtkDrawingArea has changed size (possibly before being realised) */
static void on_widget_resized(GtkWidget *widget, GtkAllocation *allocation, gpointer data)
{
    video_canvas_t *canvas = data;
    context_t *context;
    gint gtk_scale;

    CANVAS_LOCK();

    context = canvas->renderer_context;
    if (!context) {
        CANVAS_UNLOCK();
        return;
    }

    /* Set the background colour */
    if (ui_is_fullscreen_from_canvas(canvas)) {
        context->native_view_bg_r = 0.0f;
        context->native_view_bg_g = 0.0f;
        context->native_view_bg_b = 0.0f;
    } else {
        context->native_view_bg_r = 0.5f;
        context->native_view_bg_g = 0.5f;
        context->native_view_bg_b = 0.5f;
    }

    context->native_view_x      = allocation->x;
    context->native_view_y      = allocation->y;
    context->native_view_width  = allocation->width;
    context->native_view_height = allocation->height;

    gtk_scale = gtk_widget_get_scale_factor(widget);
    context->gl_backing_layer_width     = allocation->width    * gtk_scale;
    context->gl_backing_layer_height    = allocation->height   * gtk_scale;

    CANVAS_UNLOCK();

    /* Update the size of the native child window to match the gtk drawing area */
    vice_opengl_renderer_resize_child_view(widget, context);
}

static void invoke_widget_layout(video_canvas_t *canvas)
{
    context_t *context;
    GtkAllocation allocation;

    CANVAS_LOCK();

    context = canvas->renderer_context;
    if (!context) {
        CANVAS_UNLOCK();
        return;
    }

    CANVAS_UNLOCK();

    gtk_widget_get_allocation(canvas->event_box, &allocation);
    on_widget_resized(canvas->event_box, &allocation, canvas);
}

static void on_widget_monitors_changed(GdkScreen *screen, gpointer data)
{
    invoke_widget_layout(data);
}

#ifdef MACOS_COMPILE
static void on_top_level_widget_resized(GtkWidget *top_level_widget, GtkAllocation *top_level_allocation, gpointer data)
{
    invoke_widget_layout(data);
}
#endif

/******/

/** \brief The emulated screen size or aspect ratio has changed */
static void vice_opengl_update_context(video_canvas_t *canvas, unsigned int width, unsigned int height)
{
    context_t *context;

    CANVAS_LOCK();

    context = canvas->renderer_context;

    context->emulated_width_next = width;
    context->emulated_height_next = height;
    context->pixel_aspect_ratio_next = canvas->geometry->pixel_aspect_ratio;

    CANVAS_UNLOCK();
}

/** \brief It's time to draw a complete emulated frame */
static void vice_opengl_refresh_rect(video_canvas_t *canvas,
                                     unsigned int xs, unsigned int ys,
                                     unsigned int xi, unsigned int yi,
                                     unsigned int w, unsigned int h)
{
    context_t *context;
    backbuffer_t *backbuffer;
    int pixel_data_size_bytes;

    CANVAS_LOCK();

    context = canvas->renderer_context;
    if (!context || !context->render_queue) {
        CANVAS_UNLOCK();
        return;
    }

    /* Obtain an unused backbuffer to render to */
    pixel_data_size_bytes = context->emulated_width_next * context->emulated_height_next * 4;
    backbuffer = render_queue_get_from_pool(context->render_queue, pixel_data_size_bytes);

    if (!backbuffer) {
        context->dropped_frames++;
        CANVAS_UNLOCK();
        return;
    }

    backbuffer->width = context->emulated_width_next;
    backbuffer->height = context->emulated_height_next;
    backbuffer->pixel_aspect_ratio = context->pixel_aspect_ratio_next;
    backbuffer->interlaced = canvas->videoconfig->interlaced;
    backbuffer->interlace_field = canvas->videoconfig->interlace_field;
    backbuffer->frame_tag = screenshot_frame_counter();

    CANVAS_UNLOCK();

    video_canvas_render(canvas, backbuffer->pixel_data, w, h, xs, ys, xi, yi, backbuffer->width * 4);
    backbuffer->completed_time_ms = opengl_pacing_now_ms();

    CANVAS_LOCK();
    if (context->render_thread) {
        render_queue_enqueue_for_display(context->render_queue, backbuffer);
        render_thread_push_job(context->render_thread, render_thread_render);
    } else {
        /* Thread no longer running, probably shutting down */
        render_queue_return_to_pool(context->render_queue, backbuffer);
    }
    CANVAS_UNLOCK();
}


#ifdef MACOS_COMPILE
static void macos_set_host_mouse_visibility(GtkWindow *gtk_window)
{
    /*
     * Without this, wiggle the mouse cases macOS to help you find the cursor by making it big.
     * Which sucks if we've set a blank cursor in mouse grab mode.
     *
     * Each frame, check if we've set a custom cursor, and if have, force hide the system mouse
     * so that the wiggle-to-find-mouse thing doesn't happen.
     *
     * But also unhide the mouse if the window loses focus.
     *
     * TODO: find a way to make this event driven on gdk window focus changes.
     */

    static bool hiding_mouse = false;

    bool should_hide_mouse = false;
    gboolean is_window_active;
    int mouse_grab;
    GList *list;
    GdkWindow *gdk_window;
    int i;

    is_window_active = gtk_window_is_active(gtk_window);
    resources_get_int("Mouse", &mouse_grab);

    if (mouse_grab && is_window_active) {

        should_hide_mouse = true;

        /*
         * Only hide the mouse if no secondary top levels are visible. For example it is
         * possible to make the emu window active when the settings dialog or monitor
         * are open, and hiding the mouse in these cases would be confusing.
         */

        for (list = gtk_window_list_toplevels(); list != NULL && should_hide_mouse; list = list->next) {

            gdk_window = gtk_widget_get_window(list->data);

            if (!gdk_window || !gdk_window_is_visible(gdk_window)) {
                continue;
            }

            /* There's a visible window, only allow the hide if the window is a primary ui window */
            should_hide_mouse = false;
            for (i = 0; i < NUM_WINDOWS; i++) {
                if (GTK_WINDOW(list->data) == GTK_WINDOW(ui_get_window_by_index(i))) {
                    should_hide_mouse = true;
                    break;
                }
            }
        }
    }

    if (should_hide_mouse) {
        if (!hiding_mouse) {
            CGDisplayHideCursor(kCGNullDirectDisplay);
            hiding_mouse = true;
        }
    } else {
        if (hiding_mouse) {
            CGDisplayShowCursor(kCGNullDirectDisplay);
            hiding_mouse = false;
        }
    }
}
#endif


static void vice_opengl_on_ui_frame_clock(GdkFrameClock *clock, video_canvas_t *canvas)
{
    context_t *context = canvas->renderer_context;

    ui_update_statusbars();

    CANVAS_LOCK();

    /* TODO we really shouldn't be setting this every frame! */
    gtk_widget_set_size_request(canvas->event_box, context->native_view_min_width, context->native_view_min_height);

    /*
     * Sometimes the OS wants to redraw part of the window. Haven't been able to
     * reliably detect those events in some linux environments so we don't trigger
     * a redraw on that sort of event. It's not as simple as catching the GTK draw
     * signal, because we have our own native Xlib window/NSView added over the top
     * of the GTK/GDK window.
     *
     * So, each GdkFrameClock event, check if we are currently paused, and if we
     * are, queue up a refresh of the existing emu frame.
     *
     * This ensures that resizing while paused doesn't glitch like busy win95,
     * and also fixes various issues on some crappy X11 setups :)
     */

    if (ui_pause_active() || monitor_is_inside_monitor() || machine_is_jammed()) {
        render_thread_push_job(context->render_thread, render_thread_render);
    }

#ifdef OPENGL_PACING
    /*
     * Refresh rate of the monitor showing the window, for frame pacing. GDK
     * (and AppKit) may only be used on this thread, so the render thread
     * reads the value stored here. Checked now and then, the window may move
     * to another monitor or the mode may change.
     */
    if (--context->display_check <= 0) {
#ifdef MACOS_COMPILE
        int hz = vice_opengl_renderer_get_display_hz(context);
#else
        GdkWindow *window = gtk_widget_get_window(canvas->event_box);
        int hz = 0;

        if (window != NULL) {
            GdkMonitor *monitor = gdk_display_get_monitor_at_window(gdk_window_get_display(window), window);
            if (monitor != NULL) {
                hz = (gdk_monitor_get_refresh_rate(monitor) + 500) / 1000; /* mHz */
            }
        }
#endif
        context->pacing.display_hz = hz;
        context->display_check = 60;
    }
#endif

#ifdef MACOS_COMPILE
    GtkWindow *window = GTK_WINDOW(gtk_widget_get_toplevel(canvas->event_box));

    CANVAS_UNLOCK();

    macos_set_host_mouse_visibility(window);
#else
    CANVAS_UNLOCK();
#endif
}

static void update_frame_textures(context_t *context, backbuffer_t *backbuffer)
{
    /*
     * Update the OpenGL texture with the new backbuffer bitmap
     */

    if (backbuffer->interlace_field != context->current_interlace_field) {
        /* Retain the previous texture to use in interlaced mode */
        GLuint swap_texture                 = context->previous_frame_texture;
        context->previous_frame_texture     = context->current_frame_texture;
        context->previous_frame_width       = context->current_frame_width;
        context->previous_frame_height      = context->current_frame_height;
        context->current_frame_texture      = swap_texture;
        context->current_interlace_field    = backbuffer->interlace_field;
    }

    context->current_frame_width    = backbuffer->width;
    context->current_frame_height   = backbuffer->height;
    context->interlaced             = backbuffer->interlaced;
    context->pixel_aspect_ratio     = backbuffer->pixel_aspect_ratio;

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, context->current_frame_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, backbuffer->width);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, backbuffer->width, backbuffer->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, backbuffer->pixel_data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
}

/*
 * GPU CRT shader (<CHIP>Filter = VIDEO_FILTER_GPU)
 *
 * The same two passes as in the DirectX renderer (directx_renderer_impl.cc,
 * keep them in step): VICE's own PAL/NTSC colour at 1x1 goes into an
 * afterglow pass at the emulated size (once per emulated frame, linear
 * light), then the screen pass adds curvature, rounded corners and
 * scanlines drawn as beams whose width grows with brightness.
 *
 * The technique follows the well known CRT shaders (crt-geom by cgwg,
 * Themaister and DOLLS; MAME's HLSL by Ryan Holtz and ImJezze); this is an
 * independent, simplified implementation. The sources are built in, so a
 * missing data file can't stop VICE from starting; if they fail to compile,
 * the normal renderer is used.
 */

/** \brief fullscreen triangle, no vertex data needed */
static const char crt_vertex_source[] =
    "#version 150\n"
    "void main()\n"
    "{\n"
    "    vec2 uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

/** \brief afterglow pass, drawn at the emulated frame size */
static const char crt_afterglow_source[] =
    "#version 150\n"
    "uniform sampler2D frame0;\n"     /* latest field / frame */
    "uniform sampler2D frame1;\n"     /* previous field */
    "uniform sampler2D history;\n"    /* previous afterglow result */
    "uniform vec3 decay;\n"
    "uniform float gamma;\n"
    "uniform float interlaced;\n"
    "uniform float mono;\n"
    "out vec4 output_color;\n"
    "void main()\n"
    "{\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    vec4 c = texelFetch(frame0, p, 0);\n"
    "    vec3 rgb = c.rgb;\n"
    "    if (interlaced > 0.5) {\n"
    "        /* lines of the other field have alpha 0 */\n"
    "        rgb = mix(texelFetch(frame1, p, 0).rgb, c.rgb, c.a);\n"
    "    }\n"
    "    if (mono > 0.5) {\n"
    "        /* monochrome monitor: the luma of the signal (the PAL/NTSC colour\n"
    "           was made with these weights, so this gives the chip's luma back) */\n"
    "        rgb = vec3(dot(rgb, vec3(0.299, 0.587, 0.114)));\n"
    "    }\n"
    "    vec3 lit = pow(clamp(rgb, 0.0, 1.0), vec3(gamma));\n"
    "    output_color = vec4(max(lit, texelFetch(history, p, 0).rgb * decay), 1.0);\n"
    "}\n";

/** \brief halation pass: one direction of a Gaussian blur (sigma 2 % of the
 *         frame width), drawn at the emulated frame size */
static const char crt_glow_source[] =
    "#version 150\n"
    "uniform sampler2D src;\n"
    "uniform vec2 frame;\n"
    "uniform vec2 dir;\n"
    "out vec4 output_color;\n"
    "void main()\n"
    "{\n"
    "    vec2 p = floor(gl_FragCoord.xy);\n"
    "    float sigma = frame.x * 0.02;\n"
    "    vec3 sum = vec3(0.0);\n"
    "    float wsum = 0.0;\n"
    "    for (int i = -24; i <= 24; i++) {\n"
    "        float fi = float(i);\n"
    "        float w = exp(-0.5 * fi * fi / (sigma * sigma));\n"
    "        ivec2 q = clamp(ivec2(p + dir * fi), ivec2(0), ivec2(frame) - 1);\n"
    "        sum += texelFetch(src, q, 0).rgb * w;\n"
    "        wsum += w;\n"
    "    }\n"
    "    output_color = vec4(sum / wsum, 1.0);\n"
    "}\n";

/** \brief screen pass, drawn at the window size */
static const char crt_screen_source[] =
    "#version 150\n"
    "uniform sampler2D history;\n"
    "uniform vec4 rect;\n"            /* picture: left, top, right, bottom (pixels from the top left) */
    "uniform vec4 bg;\n"
    "uniform vec2 frame;\n"
    "uniform vec2 flip;\n"
    "uniform float view_height;\n"
    "uniform float gamma;\n"
    "uniform float curvature;\n"
    "uniform float corner;\n"
    "uniform float scanlines;\n"
    "uniform float sharpness;\n"
    "uniform float beam_dark;\n"
    "uniform float beam_bright;\n"
    "uniform float mask_type;\n"
    "uniform float mask_size;\n"
    "uniform float mask_dark;\n"
    "uniform float mask_light;\n"
    "uniform float mask_spill;\n"
    "uniform float halation;\n"
    "uniform float vignette;\n"
    "uniform float convergence;\n"
    "uniform vec3 tint;\n"
    "uniform sampler2D glow;\n"
    "out vec4 output_color;\n"
    "\n"
    "vec3 texel(int x, int y)\n"
    "{\n"
    "    return texelFetch(history, clamp(ivec2(x, y), ivec2(0), ivec2(frame) - 1), 0).rgb;\n"
    "}\n"
    "\n"
    "vec3 line_at(float x, int y)\n"
    "{\n"
    "    float fx = x - 0.5;\n"
    "    float x0 = floor(fx);\n"
    "    float t = clamp((fx - x0 - 0.5) * sharpness + 0.5, 0.0, 1.0);\n"
    "    return mix(texel(int(x0), y), texel(int(x0) + 1, y), t);\n"
    "}\n"
    "\n"
    "vec3 beam(float d, vec3 c)\n"
    "{\n"
    "    vec3 sigma = mix(vec3(beam_dark), vec3(beam_bright), sqrt(c));\n"
    /* a line never peaks above its own brightness: a too bright line spreads
       its light into the neighbouring lines instead of clipping */
    "    sigma = max(sigma, c * 0.3989423);\n"
    "    return c * exp(-0.5 * (d * d) / (sigma * sigma)) / (sigma * 2.5066283);\n"
    "}\n"
    "\n"
    "/* light of the scanlines at frame position s (texels), linear */\n"
    "vec3 scan_light(vec2 s)\n"
    "{\n"
    "    /* the two lines around this point */\n"
    "    float fy = s.y - 0.5;\n"
    "    float y0 = floor(fy);\n"
    "    float d = fy - y0;\n"
    "    vec3 l0 = line_at(s.x, int(y0));\n"
    "    vec3 l1 = line_at(s.x, int(y0) + 1);\n"
    "\n"
    "    vec3 flat_lines = mix(l0, l1, clamp((d - 0.5) * sharpness + 0.5, 0.0, 1.0));\n"
    "    vec3 lines = beam(d, l0) + beam(1.0 - d, l1);\n"
    "    return mix(flat_lines, lines, scanlines);\n"
    "}\n"
    "/* phosphors at window pixel p: 1 for each colour channel with a phosphor\n"
    "   there, 0 elsewhere (and in the dark rows of slot and dot masks); has to\n"
    "   match crt_shader_mask_params() */\n"
    "vec3 phosphor_at(vec2 p)\n"
    "{\n"
    "    float n = mask_size;\n"
    "    float x = p.x;\n"
    "    float y = p.y;\n"
    "    float gap = 0.0;\n"
    "    if (mask_type > 2.5) {\n"
    "        /* dot mask: rows of triads, every other row shifted half a triad */\n"
    "        x += mod(floor(y / n), 2.0) * floor(n * 0.5);\n"
    "        if (n > 2.5 && mod(y, n) > n - 1.5) {\n"
    "            gap = 1.0;\n"
    "        }\n"
    "    } else if (mask_type > 1.5) {\n"
    "        /* slot mask: stripes broken every n + 1 rows, staggered per triad */\n"
    "        float h = n + 1.0;\n"
    "        y += mod(floor(x / n), 2.0) * floor(h * 0.5);\n"
    "        if (mod(y, h) > h - 1.5) {\n"
    "            gap = 1.0;\n"
    "        }\n"
    "    }\n"
    "    float k = mod(x, n);\n"
    "    vec3 m;\n"
    "    if (n < 2.5) {\n"
    "        /* 2 pixels: magenta, green */\n"
    "        m = k < 0.5 ? vec3(1.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);\n"
    "    } else {\n"
    "        /* 3 and 6 pixels: red, green, blue stripes; 4 pixels: RGB + black */\n"
    "        float i = n > 3.5 && n < 4.5 ? k : floor(k * 3.0 / n);\n"
    "        m = vec3(step(abs(i), 0.5), step(abs(i - 1.0), 0.5), step(abs(i - 2.0), 0.5));\n"
    "    }\n"
    "    return m * (1.0 - gap);\n"
    "}\n"
    "\n"
    "/* the blurred picture at frame position s (texels), bilinear */\n"
    "vec3 glow_texel(int x, int y)\n"
    "{\n"
    "    return texelFetch(glow, clamp(ivec2(x, y), ivec2(0), ivec2(frame) - 1), 0).rgb;\n"
    "}\n"
    "\n"
    "vec3 glow_at(vec2 s)\n"
    "{\n"
    "    vec2 f = s - 0.5;\n"
    "    vec2 i0 = floor(f);\n"
    "    vec2 t = f - i0;\n"
    "    int x = int(i0.x);\n"
    "    int y = int(i0.y);\n"
    "    vec3 top = mix(glow_texel(x, y), glow_texel(x + 1, y), t.x);\n"
    "    vec3 bottom = mix(glow_texel(x, y + 1), glow_texel(x + 1, y + 1), t.x);\n"
    "    return mix(top, bottom, t.y);\n"
    "}\n"
    "\n"
    "void main()\n"
    "{\n"
    "    vec2 pos = vec2(gl_FragCoord.x, view_height - gl_FragCoord.y);\n"
    "    vec2 size = rect.zw - rect.xy;\n"
    "    vec2 c = (pos - rect.xy) / size * 2.0 - 1.0;\n"
    "    bool inside = all(lessThanEqual(abs(c), vec2(1.0)));\n"
    "\n"
    "    c *= 1.0 + curvature * c.yx * c.yx;\n"
    "\n"
    "    float r = corner * min(size.x, size.y) * 0.5;\n"
    "    vec2 q = (abs(c) - 1.0) * size * 0.5 + r;\n"
    "    float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "    float mask = clamp(0.5 - dist, 0.0, 1.0);\n"
    "\n"
    "    vec2 uv = c * 0.5 + 0.5;\n"
    "    uv = mix(uv, 1.0 - uv, flip);\n"
    "    vec2 s = uv * frame;\n"
    "\n"
    "    vec3 lit = scan_light(s);\n"
    "    if (convergence > 0.0) {\n"
    "        /* misconvergence: the red and blue beams land a little beside the\n"
    "           green one, more towards the edges */\n"
    "        float off = convergence * (0.3 + 0.35 * dot(c, c));\n"
    "        lit.r = scan_light(s + vec2(off, 0.0)).r;\n"
    "        lit.b = scan_light(s - vec2(off, 0.0)).b;\n"
    "    }\n"
    "    /* vignette: the tube is darker towards the edges and corners */\n"
    "    float vig = 1.0 - vignette * (1.0 - (1.0 - 0.5 * c.x * c.x) * (1.0 - 0.5 * c.y * c.y));\n"
    "    lit *= vig;\n"
    "    /* phosphor mask: each pixel shows only its phosphors, brightened so the\n"
    "       average stays the same; light above 1.0 goes to the dark pixels */\n"
    "    if (mask_type > 0.5) {\n"
    "        vec3 ph = phosphor_at(floor(pos));\n"
    "        vec3 on = lit * mask_light;\n"
    "        vec3 spill = max(on - 1.0, 0.0) * mask_spill;\n"
    "        lit = mix(lit * mask_dark + spill, min(on, 1.0), ph);\n"
    "    }\n"
    "\n"
    "    /* halation: light scattered in the tube glass, over the phosphor mask */\n"
    "    if (halation > 0.0) {\n"
    "        lit = mix(lit, glow_at(s) * vig, halation);\n"
    "    }\n"
    "    /* monochrome monitor: the luma in the colour of its phosphor */\n"
    "    lit *= tint;\n"
    "\n"
    "    vec3 outside = inside ? vec3(0.0) : bg.rgb;\n"
    "    vec3 rgb = pow(clamp(lit, 0.0, 1.0), vec3(1.0 / gamma));\n"
    "    output_color = vec4(mix(outside, rgb, mask), 1.0);\n"
    "}\n";

/** \brief Compile and link one CRT shader program, 0 on failure (logged) */
static GLuint crt_create_program(const char *fragment_source, const char *name)
{
    const char *sources[2] = { crt_vertex_source, fragment_source };
    GLenum types[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
    GLuint shaders[2];
    GLuint program;
    GLint status = GL_FALSE;
    char info_log[1024];
    int i;

    program = glCreateProgram();
    for (i = 0; i < 2; i++) {
        shaders[i] = glCreateShader(types[i]);
        glShaderSource(shaders[i], 1, &sources[i], NULL);
        glCompileShader(shaders[i]);
        glGetShaderiv(shaders[i], GL_COMPILE_STATUS, &status);
        if (status == GL_FALSE) {
            glGetShaderInfoLog(shaders[i], sizeof(info_log), NULL, info_log);
            log_error(opengl_log, "GPU CRT shader %s failed to compile:\n%s", name, info_log);
        }
        glAttachShader(program, shaders[i]);
    }
    if (status != GL_FALSE) {
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &status);
        if (status == GL_FALSE) {
            glGetProgramInfoLog(program, sizeof(info_log), NULL, info_log);
            log_error(opengl_log, "GPU CRT shader %s failed to link:\n%s", name, info_log);
        }
    }
    for (i = 0; i < 2; i++) {
        glDetachShader(program, shaders[i]);
        glDeleteShader(shaders[i]);
    }
    if (status == GL_FALSE) {
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

/** \brief Create the CRT shader programs and framebuffer (once per GL context) */
static bool crt_create(context_t *context)
{
    if (context->crt_program_screen) {
        return true;
    }
    if (context->crt_failed || context->gl_context_is_legacy) {
        return false;
    }
    context->crt_failed = true; /* until it all worked */

    context->crt_program_afterglow = crt_create_program(crt_afterglow_source, "afterglow");
    context->crt_program_screen    = crt_create_program(crt_screen_source, "screen");
    context->crt_program_glow      = crt_create_program(crt_glow_source, "halation");
    if (!context->crt_program_afterglow || !context->crt_program_screen || !context->crt_program_glow) {
        if (context->crt_program_afterglow) {
            glDeleteProgram(context->crt_program_afterglow);
        }
        if (context->crt_program_screen) {
            glDeleteProgram(context->crt_program_screen);
        }
        if (context->crt_program_glow) {
            glDeleteProgram(context->crt_program_glow);
        }
        context->crt_program_afterglow = 0;
        context->crt_program_screen = 0;
        context->crt_program_glow = 0;
        return false;
    }
    glGenFramebuffers(1, &context->crt_fbo);
    glGenTextures(2, context->crt_history_texture);
    glGenTextures(2, context->crt_glow_texture);

    log_message(opengl_log, "GPU CRT shader ready");
    context->crt_failed = false;
    return true;
}

/** \brief Size the afterglow history for the current frame, cleared to black */
static bool crt_prepare_history(context_t *context)
{
    const GLfloat black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    GLuint textures[4];
    int i;

    if (context->current_frame_width == 0 || context->current_frame_height == 0) {
        return false;
    }
    if (context->crt_history_width == context->current_frame_width
        && context->crt_history_height == context->current_frame_height) {
        return true;
    }

    /* afterglow history and halation blur: same size, format and sampling */
    textures[0] = context->crt_history_texture[0];
    textures[1] = context->crt_history_texture[1];
    textures[2] = context->crt_glow_texture[0];
    textures[3] = context->crt_glow_texture[1];
    glBindFramebuffer(GL_FRAMEBUFFER, context->crt_fbo);
    for (i = 0; i < 4; i++) {
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, context->current_frame_width, context->current_frame_height,
                     0, GL_RGBA, GL_FLOAT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               textures[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log_error(opengl_log, "GPU CRT shader: afterglow framebuffer not usable");
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glBindTexture(GL_TEXTURE_2D, 0);
            context->crt_failed = true;
            return false;
        }
        glClearBufferfv(GL_COLOR, 0, black);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    log_message(opengl_log, "GPU CRT shader, emulated frame %ux%u",
                context->current_frame_width, context->current_frame_height);
    context->crt_history_width  = context->current_frame_width;
    context->crt_history_height = context->current_frame_height;
    context->crt_history_current = 0;
    return true;
}

/** \brief Bind a texture to a texture unit and a sampler uniform */
static void crt_bind_texture(GLuint program, const char *name, int unit, GLuint texture)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(glGetUniformLocation(program, name), unit);
}

/** \brief Unbind the textures used by a pass */
static void crt_unbind_textures(void)
{
    int i;

    for (i = 3; i >= 0; i--) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

/**
 * \brief Afterglow pass: mix the new emulated frame into the history
 *
 * Done once per emulated frame, so the fade speed doesn't depend on the
 * display refresh rate (presenting a frame twice).
 */
static void crt_afterglow_pass(video_canvas_t *canvas, context_t *context)
{
    GLuint program = context->crt_program_afterglow;
    int next = context->crt_history_current ^ 1;
    double refresh = vsync_get_refresh_frequency();
    double frame_ms = refresh > 1.0 ? 1000.0 / refresh : 20.0;
    int afterglow = canvas->videoconfig->crt_shader_afterglow;
    float decay[3];
    float tint[3];
    int mono = crt_shader_monitor_tint(canvas->videoconfig->crt_shader_monitor, tint);
    GLint viewport[4];

    /* restored afterwards: on macOS the window viewport is only set by the system */
    glGetIntegerv(GL_VIEWPORT, viewport);

    glBindFramebuffer(GL_FRAMEBUFFER, context->crt_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           context->crt_history_texture[next], 0);
    glViewport(0, 0, context->crt_history_width, context->crt_history_height);
    glDisable(GL_BLEND);

    glUseProgram(program);
    crt_bind_texture(program, "frame0", 0, context->current_frame_texture);
    crt_bind_texture(program, "frame1", 1, context->interlaced ? context->previous_frame_texture
                                                               : context->current_frame_texture);
    crt_bind_texture(program, "history", 2, context->crt_history_texture[context->crt_history_current]);
    /* a monochrome tube has one phosphor: all of the light fades alike */
    crt_shader_afterglow_decay(afterglow, mono ? 0 : canvas->videoconfig->crt_shader_afterglow_colour,
                               frame_ms, decay);
    glUniform3f(glGetUniformLocation(program, "decay"), decay[0], decay[1], decay[2]);
    glUniform1f(glGetUniformLocation(program, "gamma"), 2.2f);
    glUniform1f(glGetUniformLocation(program, "interlaced"), context->interlaced ? 1.0f : 0.0f);
    glUniform1f(glGetUniformLocation(program, "mono"), mono ? 1.0f : 0.0f);

    glBindVertexArray(context->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    crt_unbind_textures();
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);

    context->crt_history_current = next;
}

/**
 * \brief Halation passes: blur the afterglow result, horizontally then vertically
 *
 * At the emulated frame size, so cheap; done for every render while halation
 * is on, so a changed setting shows even while paused.
 */
static void crt_glow_passes(context_t *context)
{
    GLuint program = context->crt_program_glow;
    GLint viewport[4];
    int pass;

    /* restored afterwards: on macOS the window viewport is only set by the system */
    glGetIntegerv(GL_VIEWPORT, viewport);

    glBindFramebuffer(GL_FRAMEBUFFER, context->crt_fbo);
    glViewport(0, 0, context->crt_history_width, context->crt_history_height);
    glDisable(GL_BLEND);
    glUseProgram(program);
    glUniform2f(glGetUniformLocation(program, "frame"),
                (float)context->crt_history_width, (float)context->crt_history_height);
    glBindVertexArray(context->vao);

    for (pass = 0; pass < 2; pass++) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               context->crt_glow_texture[pass], 0);
        crt_bind_texture(program, "src", 0,
                         pass == 0 ? context->crt_history_texture[context->crt_history_current]
                                   : context->crt_glow_texture[0]);
        glUniform2f(glGetUniformLocation(program, "dir"), pass == 0 ? 1.0f : 0.0f, pass == 0 ? 0.0f : 1.0f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        crt_unbind_textures();
    }

    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
}

/** \brief Screen pass: draw the afterglow result with the CRT look (viewport already set) */
static void crt_screen_pass_rect(video_canvas_t *canvas, context_t *context, float left, float top,
                                 float pic_w, float pic_h, float view_h, bool capture)
{
    GLuint program = context->crt_program_screen;
    video_render_config_t *config = canvas->videoconfig;
    float sharpness = pic_w / (float)context->crt_history_width * 0.5f;
    int mask_size = config->crt_shader_mask_size;
    float beam_dark;
    float beam_bright;
    crt_shader_mask_t mask;
    float tint[3];
    /* a monochrome tube has one beam and one phosphor: no mask, no misconvergence */
    int mono = crt_shader_monitor_tint(config->crt_shader_monitor, tint);

    glUseProgram(program);
    crt_bind_texture(program, "history", 0, context->crt_history_texture[context->crt_history_current]);
    crt_bind_texture(program, "glow", 1, context->crt_glow_texture[1]);
    glUniform4f(glGetUniformLocation(program, "rect"), left, top, left + pic_w, top + pic_h);
    if (capture) {
        /* a screenshot is black around the tube, whatever the window's colour */
        glUniform4f(glGetUniformLocation(program, "bg"), 0.0f, 0.0f, 0.0f, 1.0f);
    } else {
        glUniform4f(glGetUniformLocation(program, "bg"),
                    context->native_view_bg_r, context->native_view_bg_g, context->native_view_bg_b, 1.0f);
    }
    glUniform2f(glGetUniformLocation(program, "frame"),
                (float)context->crt_history_width, (float)context->crt_history_height);
    glUniform2f(glGetUniformLocation(program, "flip"),
                config->flipx ? 1.0f : 0.0f, config->flipy ? 1.0f : 0.0f);
    glUniform1f(glGetUniformLocation(program, "view_height"), view_h);
    glUniform1f(glGetUniformLocation(program, "gamma"), 2.2f);
    glUniform1f(glGetUniformLocation(program, "curvature"),
                config->crt_shader_curved ? (float)config->crt_shader_curvature * (0.12f / 100.0f) : 0.0f);
    glUniform1f(glGetUniformLocation(program, "corner"), (float)config->crt_shader_corner * (0.12f / 100.0f));
    glUniform1f(glGetUniformLocation(program, "scanlines"), (float)config->crt_shader_scanlines / 100.0f);
    glUniform1f(glGetUniformLocation(program, "sharpness"), sharpness > 1.0f ? sharpness : 1.0f);
    crt_shader_beam_sigmas(config->crt_shader_beam_width, config->crt_shader_beam_grow,
                           &beam_dark, &beam_bright);
    glUniform1f(glGetUniformLocation(program, "beam_dark"), beam_dark);
    glUniform1f(glGetUniformLocation(program, "beam_bright"), beam_bright);
    /* a capture (1080 lines) gets a 3 pixel RGB triad unless a size is set:
       "auto" would pick the 2 pixel magenta/green mask there */
    if (capture && mask_size != 2 && mask_size != 3 && mask_size != 4 && mask_size != 6) {
        mask_size = 3;
    }
    crt_shader_mask_params(mono ? 0 : config->crt_shader_mask_type, config->crt_shader_mask,
                           mask_size, config->crt_shader_bloom, pic_h, &mask);
    glUniform1f(glGetUniformLocation(program, "mask_type"), mask.type);
    glUniform1f(glGetUniformLocation(program, "mask_size"), mask.size);
    glUniform1f(glGetUniformLocation(program, "mask_dark"), mask.dark);
    glUniform1f(glGetUniformLocation(program, "mask_light"), mask.light);
    glUniform1f(glGetUniformLocation(program, "mask_spill"), mask.spill);
    glUniform1f(glGetUniformLocation(program, "halation"), (float)config->crt_shader_halation * (0.5f / 100.0f));
    glUniform1f(glGetUniformLocation(program, "vignette"), (float)config->crt_shader_vignette / 100.0f);
    glUniform1f(glGetUniformLocation(program, "convergence"),
                mono ? 0.0f : (float)config->crt_shader_convergence / 100.0f);
    glUniform3f(glGetUniformLocation(program, "tint"), tint[0], tint[1], tint[2]);

    glDisable(GL_BLEND);
    glBindVertexArray(context->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    crt_unbind_textures();
    glUseProgram(0);
}

/** \brief Screen pass into the window, the picture scaled by scale_x/y */
static void crt_screen_pass(video_canvas_t *canvas, context_t *context, float scale_x, float scale_y)
{
    float view_w = (float)context->gl_backing_layer_width;
    float view_h = (float)context->gl_backing_layer_height;
    float pic_w = view_w * scale_x;
    float pic_h = view_h * scale_y;

    crt_screen_pass_rect(canvas, context, (view_w - pic_w) * 0.5f, (view_h - pic_h) * 0.5f,
                         pic_w, pic_h, view_h, false);
}

/**
 * \brief Draw the screen pass into the capture framebuffer and read it back
 *
 * The picture keeps the window's aspect ratio (aspect), centred in width x
 * height. Uses the afterglow (and halation) results of the current frame.
 * Leaves the window's framebuffer bound again.
 */
static bool crt_capture(video_canvas_t *canvas, context_t *context, float aspect,
                        unsigned int width, unsigned int height, unsigned char *rgb)
{
    unsigned char *rows;
    float pic_w;
    float pic_h;
    unsigned int x;
    unsigned int y;
    bool ok = true;

    if (context->capture_texture_width != width || context->capture_texture_height != height) {
        if (!context->capture_fbo) {
            glGenFramebuffers(1, &context->capture_fbo);
        }
        if (!context->capture_texture) {
            glGenTextures(1, &context->capture_texture);
        }
        glBindTexture(GL_TEXTURE_2D, context->capture_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
        context->capture_texture_width = width;
        context->capture_texture_height = height;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, context->capture_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           context->capture_texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        log_error(opengl_log, "GPU CRT shader capture framebuffer is not complete");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return false;
    }
    glViewport(0, 0, (GLsizei)width, (GLsizei)height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    /* the picture as large as fits, centred */
    if (aspect > (float)width / (float)height) {
        pic_w = (float)width;
        pic_h = (float)width / aspect;
    } else {
        pic_h = (float)height;
        pic_w = (float)height * aspect;
    }
    crt_screen_pass_rect(canvas, context, ((float)width - pic_w) * 0.5f, ((float)height - pic_h) * 0.5f,
                         pic_w, pic_h, (float)height, true);

    /* read back: GL rows go bottom up */
    rows = lib_malloc((size_t)width * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)width, (GLsizei)height, GL_RGBA, GL_UNSIGNED_BYTE, rows);
    if (glGetError() != GL_NO_ERROR) {
        log_error(opengl_log, "GPU CRT shader capture readback failed");
        ok = false;
    } else {
        for (y = 0; y < height; y++) {
            const unsigned char *src = rows + (size_t)(height - 1 - y) * width * 4;
            unsigned char *dst = rgb + (size_t)y * width * 3;

            for (x = 0; x < width; x++) {
                dst[x * 3]     = src[x * 4];
                dst[x * 3 + 1] = src[x * 4 + 1];
                dst[x * 3 + 2] = src[x * 4 + 2];
            }
        }
    }
    lib_free(rows);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    vice_opengl_renderer_set_viewport(context);
    return ok;
}

/** \brief Shader video: capture this new frame into the stream (render thread) */
static void crt_stream_capture(video_canvas_t *canvas, context_t *context, float scale_x, float scale_y)
{
    float aspect = ((float)context->gl_backing_layer_width * scale_x)
                   / ((float)context->gl_backing_layer_height * scale_y);
    uint8_t *slot;

    if (!screenshot_shader_stream_active()) {
        return;
    }
    slot = screenshot_shader_stream_slot();
    if (slot == NULL) {
        return;
    }
    if (crt_capture(canvas, context, aspect > 0.0f ? aspect : 4.0f / 3.0f,
                    SCREENSHOT_SHADER_WIDTH, SCREENSHOT_SHADER_HEIGHT, slot)) {
        screenshot_shader_stream_commit(slot, context->current_frame_tag);
    } else {
        screenshot_shader_stream_cancel(slot);
    }
}

/**
 * \brief Do a shader capture if one was asked for (render thread)
 *
 * \param[in]   possible    the GPU shader drew this frame; else the
 *                          request fails at once
 */
static void crt_capture_if_requested(video_canvas_t *canvas, context_t *context,
                                     float scale_x, float scale_y, bool possible)
{
    float aspect = ((float)context->gl_backing_layer_width * scale_x)
                   / ((float)context->gl_backing_layer_height * scale_y);
    bool ok;

    pthread_mutex_lock(&context->capture_lock);
    if (context->capture_state == GL_CAPTURE_REQUESTED) {
        ok = possible && context->capture_rgb != NULL
             && crt_capture(canvas, context, aspect > 0.0f ? aspect : 4.0f / 3.0f,
                            context->capture_width, context->capture_height,
                            context->capture_rgb);
        context->capture_state = ok ? GL_CAPTURE_DONE : GL_CAPTURE_FAILED;
        pthread_cond_broadcast(&context->capture_cond);
    }
    pthread_mutex_unlock(&context->capture_lock);
}

static void legacy_render(video_canvas_t *canvas, float scale_x, float scale_y)
{
    /* Used when OpenGL 3.2+ is NOT available */

    int filter;
    GLuint gl_filter;
    int flipidx;

    float u1;
    float v1;
    float u2;
    float v2;

    vice_opengl_renderer_context_t *context = (vice_opengl_renderer_context_t *)canvas->renderer_context;
    filter = canvas->videoconfig->glfilter;

    /* update texture coords according to flipx/flipy */
    flipidx = canvas->videoconfig->flipx | (canvas->videoconfig->flipy << 1);
    u1 = vertexDataPatches[flipidx][4];
    v1 = vertexDataPatches[flipidx][5];
    u2 = vertexDataPatches[flipidx][2];
    v2 = vertexDataPatches[flipidx][3];

    /* We only support builtin linear and nearest on legacy OpenGL contexts */
    gl_filter = filter ? GL_LINEAR : GL_NEAREST;

    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);
    glActiveTexture(GL_TEXTURE0);

    /* Save the current matrix. */
    glPushMatrix();

    if (canvas->videoconfig->rotate) {
        glRotatef(270.0f, 0, 0, 1); /* rotate 90degr clockwise */
    }

    if (context->interlaced) {
        glBindTexture(GL_TEXTURE_2D, context->previous_frame_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter);

        glBegin(GL_TRIANGLE_STRIP);
        glTexCoord2f(u1, v2);
        glVertex2f(-scale_x, -scale_y);
        glTexCoord2f(u2, v2);
        glVertex2f(scale_x, -scale_y);
        glTexCoord2f(u1, v1);
        glVertex2f(-scale_x, scale_y);
        glTexCoord2f(u2, v1);
        glVertex2f(scale_x, scale_y);
        glEnd();

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    glBindTexture(GL_TEXTURE_2D, context->current_frame_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter);

    glBegin(GL_TRIANGLE_STRIP);
    glTexCoord2f(u1, v2);
    glVertex2f(-scale_x, -scale_y);
    glTexCoord2f(u2, v2);
    glVertex2f(scale_x, -scale_y);
    glTexCoord2f(u1, v1);
    glVertex2f(-scale_x, scale_y);
    glTexCoord2f(u2, v1);
    glVertex2f(scale_x, scale_y);
    glEnd();

    if(context->interlaced) {
        glDisable(GL_BLEND);
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);

    /* Reset the current matrix to the one that was saved. */
    glPopMatrix();
}

static void modern_render(video_canvas_t *canvas, float scale_x, float scale_y)
{
    /* Used when OpenGL 3.2+ is available */

    int filter;
    int flipidx;
    static int flipidxlast;
    GLint gl_filter;

    GLuint program;
    GLuint position_attribute;
    GLuint tex_coord_attribute;
    GLuint scale_uniform;
    GLuint view_size_uniform;
    GLuint source_size_uniform;
    GLuint this_frame_uniform;
    GLuint rotation_uniform;
    GLuint last_frame_uniform = 0;

    vice_opengl_renderer_context_t *context = (vice_opengl_renderer_context_t *)canvas->renderer_context;
    filter = canvas->videoconfig->glfilter;

    /* update texture coords according to flipx/flipy */
    flipidx = canvas->videoconfig->flipx | (canvas->videoconfig->flipy << 1);
    if (flipidxlast != flipidx) {
        memcpy(&vertexData[16], &vertexDataPatches[flipidx], sizeof(float) * 8);
    }

    /* For shader filters, we start with nearest neighbor. So only use linear if directly requested. */
    gl_filter = (filter == VIDEO_GLFILTER_BILINEAR) ?  GL_LINEAR : GL_NEAREST;

    /* Choose the appropriate shader */
    if (context->interlaced) {
        if (filter == VIDEO_GLFILTER_BICUBIC) {
            program = context->shader_bicubic_interlaced;
        } else {
            program = context->shader_builtin_interlaced;
        }
    } else {
        if (filter == VIDEO_GLFILTER_BICUBIC) {
            program = context->shader_bicubic;
        } else {
            program = context->shader_builtin;
        }
    }

    glUseProgram(program);

    position_attribute  = glGetAttribLocation(program, "position");
    tex_coord_attribute = glGetAttribLocation(program, "tex");
    scale_uniform       = glGetUniformLocation(program, "scale");
    view_size_uniform   = glGetUniformLocation(program, "view_size");
    source_size_uniform = glGetUniformLocation(program, "source_size");
    this_frame_uniform  = glGetUniformLocation(program, "this_frame");
    rotation_uniform    = glGetUniformLocation(program, "rotation");

    if (context->interlaced) {
        last_frame_uniform  = glGetUniformLocation(program, "last_frame");
    }

    glDisable(GL_BLEND);
    glBindVertexArray(context->vao);
    glBindBuffer(GL_ARRAY_BUFFER, context->vbo);

    if (flipidxlast != flipidx) {
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertexData), vertexData);
    }

    flipidxlast = flipidx;

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(position_attribute,  4, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribPointer(tex_coord_attribute, 2, GL_FLOAT, GL_FALSE, 0, (void*)64);

    glUniform4f(scale_uniform, scale_x, scale_y, 1.0f, 1.0f);
    glUniform2f(view_size_uniform, context->native_view_width, context->native_view_height);
    glUniform2f(source_size_uniform, context->current_frame_width, context->current_frame_height);

    glUniformMatrix4fv(rotation_uniform, 1, GL_FALSE, model_matrix[canvas->videoconfig->rotate]);

    if (context->interlaced) {
        glUniform1i(last_frame_uniform, 0);
        glUniform1i(this_frame_uniform, 1);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, context->previous_frame_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter);

        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, context->current_frame_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter);
    } else {
        glUniform1i(this_frame_uniform, 0);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, context->current_frame_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter);
    }

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (context->interlaced) {
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
    } else {
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    glDisableVertexAttribArray(position_attribute);
    glDisableVertexAttribArray(tex_coord_attribute);

    glUseProgram(0);
}

#ifdef VICE_RENDERER_TEST
static void opengl_test_fixture(video_canvas_t *canvas)
{
    context_t *live = canvas->renderer_context;
    context_t context = *live;
    video_canvas_t fixture_canvas = *canvas;
    video_render_config_t config = *canvas->videoconfig;
    unsigned char pixels[] = {
        255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 64,
        11, 22, 33, 0, 44, 55, 66, 200, 77, 88, 99, 255
    };
    unsigned char actual[sizeof(pixels)];
    GLuint framebuffer, output;
    backbuffer_t buffer = {0};
    fixture_canvas.renderer_context = &context;
    fixture_canvas.videoconfig = &config;
    config.glfilter = VIDEO_GLFILTER_NEAREST;
    config.rotate = config.flipx = config.flipy = 0;
    context.native_view_width = 3;
    context.native_view_height = 2;
    context.current_interlace_field = 0;
    buffer.width = 3;
    buffer.height = 2;
    buffer.pixel_data = pixels;
    glGenTextures(1, &context.current_frame_texture);
    update_frame_textures(&context, &buffer);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 3, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) archdep_vice_exit(1);
    glViewport(0, 0, 3, 2);
    modern_render(&fixture_canvas, 1, 1);
    glReadPixels(0, 0, 3, 2, GL_RGBA, GL_UNSIGNED_BYTE, actual);
    if (memcmp(actual, pixels + 12, 12) != 0 || memcmp(actual + 12, pixels, 12) != 0) {
        log_error(LOG_DEFAULT, "OpenGL fixture: RGBA pixel mismatch");
        archdep_vice_exit(1);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &context.current_frame_texture);
    glViewport(0, 0, live->gl_backing_layer_width, live->gl_backing_layer_height);
    log_message(LOG_DEFAULT, "OpenGL fixture: exact RGBA pixels passed");
}
#endif

static void render(void *job_data, void *pool_data)
{
    render_job_t job = (render_job_t)vice_ptr_to_int(job_data);
    video_canvas_t *canvas = pool_data;
    vice_opengl_renderer_context_t *context = (vice_opengl_renderer_context_t *)canvas->renderer_context;
    backbuffer_t *backbuffer;
    int vsync = 1;
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    bool new_frame = false;
    bool gpu_shader;
    double present_at_ms = 0.0;
    bool showing_repeat = false;
    double completed_ms = 0.0;
    unsigned int queued = 0;
    unsigned int dropped;
    double ready_ms;
#ifdef OPENGL_PACING
    double repeat_at_ms = 0.0;
#endif

    if (job == render_thread_init) {
        archdep_thread_init();
#ifdef VICE_RENDERER_TEST
        if (getenv("VICE_RENDERER_FIXTURE")) {
            vice_opengl_renderer_make_current(context);
            opengl_test_fixture(canvas);
            vice_opengl_renderer_clear_current(context);
        }
#endif
#ifdef OPENGL_PACING
        opengl_pacing_thread_init();
#endif

#if defined(MACOS_COMPILE)
        vice_macos_set_render_thread_priority();
#elif defined(LINUX_COMPILE)
        /* TODO: Linux thread prio stuff, need root or some 'capability' though */
#else
        /* TODO: BSD thread prio stuff */
#endif

        log_verbose(opengl_log, "Render thread initialised");
        return;
    }

    if (job == render_thread_shutdown) {
        archdep_thread_shutdown();
        log_verbose(opengl_log, "Render thread shutdown");
        return;
    }

    CANVAS_LOCK();
    backbuffer = render_queue_dequeue_for_display(context->render_queue);
    dropped = context->dropped_frames;
    if (backbuffer) {
        completed_ms = backbuffer->completed_time_ms;
        queued = render_queue_length(context->render_queue);
    }

    if (context->render_skip) {
        if (backbuffer) {
            render_queue_return_to_pool(context->render_queue, backbuffer);
        }
        CANVAS_UNLOCK();
        return;
    }

    RENDER_LOCK();

    vice_opengl_renderer_make_current(context);

#ifdef OPENGL_PACING
    /*
     * Frame pacing (VSync on): each new emulated frame is presented on a
     * steady clock instead of whenever the emulator, driven by the audio
     * device, happens to deliver it. Redraws without a new frame (paused,
     * monitor, resizing) are shown at once and don't touch the pacing.
     */
    if (backbuffer && canvas->videoconfig->vsync && canvas->videoconfig->frame_pacing
        && !vsync_get_warp_mode()) {
        double refresh = vsync_get_refresh_frequency();
        present_at_ms = opengl_pacing_schedule(&context->pacing, completed_ms, queued,
            opengl_pacing_now_ms(), refresh > 1.0 ? 1000.0 / refresh : 20.0,
            RENDER_QUEUE_MAX_BACKBUFFERS);
        if (opengl_pacing_should_double(&context->pacing, canvas->videoconfig->frame_doubling)) {
            repeat_at_ms = present_at_ms + context->pacing.period_ms * 0.5;
        }
    } else if (backbuffer) {
        opengl_pacing_stop(&context->pacing);
    }
#endif

    if (backbuffer) {
        context->current_frame_tag = backbuffer->frame_tag;
        /* Upload the frame(s) to the GPU and then return it */
        update_frame_textures(context, backbuffer);
        render_queue_return_to_pool(context->render_queue, backbuffer);
        new_frame = true;
    }

    /*
     * Recalculate layout
     */

    if (canvas->videoconfig->aspect_mode != VIDEO_ASPECT_MODE_NONE) {
        float viewport_aspect;
        float emulated_aspect;

        if (canvas->videoconfig->rotate) {
            /* rotate aspect 90 degr too */
            viewport_aspect = (float)context->native_view_height / (float)context->native_view_width;
        } else {
            viewport_aspect = (float)context->native_view_width / (float)context->native_view_height;
        }
        emulated_aspect = (float)context->current_frame_width / (float)context->current_frame_height;

        if (canvas->videoconfig->aspect_mode == VIDEO_ASPECT_MODE_TRUE) {
            emulated_aspect *= context->pixel_aspect_ratio;
        } else {
            emulated_aspect *= canvas->videoconfig->aspect_ratio;
        }

        if (emulated_aspect < viewport_aspect) {
            scale_x = emulated_aspect / viewport_aspect;
            scale_y = 1.0f;
        } else {
            scale_x = 1.0f;
            scale_y = viewport_aspect / emulated_aspect;
        }
    }

    canvas->screen_display_w = (float)context->native_view_width  * scale_x;
    canvas->screen_display_h = (float)context->native_view_height * scale_y;
    canvas->screen_origin_x = ((float)context->native_view_width  - canvas->screen_display_w) / 2.0;
    canvas->screen_origin_y = ((float)context->native_view_height - canvas->screen_display_h) / 2.0;

    /* Calculate the minimum drawing area size to be enforced by gtk */
    if (canvas->videoconfig->aspect_mode == VIDEO_ASPECT_MODE_TRUE) {
        context->native_view_min_width  = ceil((float)context->current_frame_width * context->pixel_aspect_ratio);
        context->native_view_min_height = context->current_frame_height;
    } else {
        context->native_view_min_width  = context->current_frame_width;
        context->native_view_min_height = context->current_frame_height;
    }

    context->last_render_time = tick_now();

    CANVAS_UNLOCK();

    /* GPU CRT shader: the afterglow pass once per new emulated frame */
    gpu_shader = canvas->videoconfig->filter == VIDEO_FILTER_GPU
                 && !canvas->videoconfig->rotate
                 && crt_create(context)
                 && crt_prepare_history(context);
    if (gpu_shader && new_frame) {
        crt_afterglow_pass(canvas, context);
    }
    if (gpu_shader && canvas->videoconfig->crt_shader_halation > 0) {
        crt_glow_passes(context);
    }

    vice_opengl_renderer_set_viewport(context);

    /* Enable or disable vsync as needed */
    vsync = canvas->videoconfig->vsync;

    if (vsync != context->cached_vsync_resource) {
        vice_opengl_renderer_set_vsync(context, vsync ? true : false);
        context->cached_vsync_resource = vsync;
    }

#ifdef OPENGL_PACING
draw_frame:
#endif
    /* Begin with a cleared framebuffer */
    glClearColor(context->native_view_bg_r, context->native_view_bg_g, context->native_view_bg_b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    /* Invoke the appropriate renderer */
    if (gpu_shader) {
        crt_screen_pass(canvas, context, scale_x, scale_y);
#ifndef MACOS_COMPILE
        if (!showing_repeat)
#endif
        {
            crt_capture_if_requested(canvas, context, scale_x, scale_y, true);
            if (new_frame) {
                crt_stream_capture(canvas, context, scale_x, scale_y);
            }
        }
    } else if (context->gl_context_is_legacy) {
        legacy_render(canvas, scale_x, scale_y);
    } else {
        modern_render(canvas, scale_x, scale_y);
    }
    if (!gpu_shader) {
        /* no GPU shader picture: a capture request fails */
        crt_capture_if_requested(canvas, context, scale_x, scale_y, false);
    }

#ifdef OPENGL_PACING
    if (present_at_ms > 0.0) {
        /* Frame pacing: draw it completely, then show it on the steady clock */
        glFinish();
        if (!showing_repeat) {
            opengl_pacing_ready(&context->pacing, context->pacing.planned_ms, completed_ms,
                opengl_pacing_now_ms() - context->pacing.dequeued_ms);
        }
        opengl_pacing_wait_until(present_at_ms);
    }
#endif

    ready_ms = context->present_stats.file ? opengl_pacing_now_ms() : 0.0;
    vice_opengl_renderer_present_backbuffer(context);
    glFinish();
    if (context->present_stats.file) {
        opengl_present_stats_record(&context->present_stats,
                                    showing_repeat ? OPENGL_PRESENT_REPEAT
                                    : backbuffer ? OPENGL_PRESENT_NEW : OPENGL_PRESENT_REDRAW,
                                    completed_ms, present_at_ms, ready_ms, opengl_pacing_now_ms(),
                                    queued, dropped);
    }

#ifdef OPENGL_PACING
    /*
     * Show the same frame again half a frame later on a fast display (keeps a
     * VRR display well above its minimum refresh rate), unless running late
     * and the next frame is due. The back buffer is undefined after a swap,
     * so the frame is drawn again.
     */
    if (repeat_at_ms > 0.0 && opengl_pacing_now_ms() < context->pacing.next_ms) {
        present_at_ms = repeat_at_ms;
        repeat_at_ms = 0.0;
        showing_repeat = true;
        goto draw_frame;
    }
#endif

    vice_opengl_renderer_clear_current(context);

    RENDER_UNLOCK();
}

static void vice_opengl_set_palette(video_canvas_t *canvas)
{
    int i;
    video_render_color_tables_t *color_tables = &canvas->videoconfig->color_tables;
    struct palette_s *palette = canvas ? canvas->palette : NULL;

    if (!palette) {
        return;
    }

    for (i = 0; i < palette->num_entries; i++) {
        palette_entry_t color = palette->entries[i];
        uint32_t color_code = color.red | (color.green << 8) | (color.blue << 16) | (0xffU << 24);
        video_render_setphysicalcolor(canvas->videoconfig, i, color_code, 32);
    }

#ifdef WORDS_BIGENDIAN
    for (i = 0; i < 256; i++) {
        video_render_setrawrgb(color_tables, i, i << 24, i << 16, i << 8);
    }
    video_render_setrawalpha(color_tables, 0xffU);
#else
    for (i = 0; i < 256; i++) {
        video_render_setrawrgb(color_tables, i, i, i << 8, i << 16);
    }
    video_render_setrawalpha(color_tables, 0xffU << 24);
#endif
    video_render_initraw(canvas->videoconfig);
}

/******/

/** \brief Compile a shader.
 *
 *  If the shader cannot be compiled, error messages from OpenGL will
 *  be dumped to stdout.
 *
 *  \param shader_type The kind of shader being compiled. Must be
 *                     either GL_VERTEX_SHADER or GL_FRAGMENT_SHADER.
 *  \param text        The shader source.
 *  \return The identifier of the shader.
 */
static GLuint create_shader(GLenum shader_type, const char *text)
{
    GLuint shader = glCreateShader(shader_type);
    GLint status = 0;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE) {
        GLint info_log_length;
        GLchar *info_log;
        const char *shader_type_name = NULL;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &info_log_length);
        info_log = lib_malloc(sizeof(GLchar) * (info_log_length + 1));
        glGetShaderInfoLog(shader, info_log_length, NULL, info_log);

        switch(shader_type) {
            case GL_VERTEX_SHADER:
                shader_type_name = "vertex";
                break;
            case GL_FRAGMENT_SHADER:
                shader_type_name = "fragment";
                break;
            default:
                shader_type_name = "unknown";
                break;
        }

        log_error(opengl_log, "Compile failure in %s shader:\n%s\n", shader_type_name, info_log);
        lib_free(info_log);

        archdep_vice_exit(1);
    }

    return shader;
}

/** \brief Compile and return a gl program for the given vertext and fragment shader files.
 */
static GLuint create_shader_program(char *vertex_shader_filename, char *fragment_shader_filename)
{
    char *vertex_shader;
    char *fragment_shader;
    GLuint program;
    GLuint vert;
    GLuint frag;
    GLint status;
    FILE *fd;
    char *path;

    /* Load the vertex shader */

    fd = sysfile_open(vertex_shader_filename, "GLSL", &path, "rb");
    if (fd == NULL) {
        log_error(opengl_log, "Could not open vertex shader: %s", vertex_shader_filename);
        archdep_vice_exit(1);
    }

    log_message(opengl_log, "Loading vertex shader: %s", path);

    if (util_file_load_string(fd, &vertex_shader)) {
        log_error(opengl_log, "Could not read vertex shader: %s", path);
        fclose(fd);
        lib_free(path);
        archdep_vice_exit(1);
    }
    fclose(fd);
    lib_free(path);

    /* Load the fragment shader */

    fd = sysfile_open(fragment_shader_filename, "GLSL", &path, "rb");
    if (fd == NULL) {
        log_error(opengl_log, "Could not open fragment shader: %s", fragment_shader_filename);
        archdep_vice_exit(1);
    }

    log_message(opengl_log, "Loading fragment shader: %s", path);

    if (util_file_load_string(fd, &fragment_shader)) {
        log_error(opengl_log, "Could not read fragment shader: %s", path);
        fclose(fd);
        lib_free(path);
        lib_free(vertex_shader);
        archdep_vice_exit(1);
    }
    fclose(fd);
    lib_free(path);

    vert = create_shader(GL_VERTEX_SHADER, vertex_shader);
    frag = create_shader(GL_FRAGMENT_SHADER, fragment_shader);

    program = glCreateProgram();
    glAttachShader(program, vert);
    glAttachShader(program, frag);
    glLinkProgram(program);
    glGetProgramiv (program, GL_LINK_STATUS, &status);
    if (status == GL_FALSE) {
        GLint info_log_length;
        GLchar *info_log;

        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &info_log_length);
        info_log = lib_malloc(sizeof(GLchar) * (info_log_length + 1));
        glGetProgramInfoLog(program, info_log_length, NULL, info_log);
        log_error(opengl_log, "Linker failure: %s\n", info_log);
        lib_free(info_log);
        lib_free(fragment_shader);
        lib_free(vertex_shader);
        archdep_vice_exit(1);
    }

    glDeleteShader(frag);
    glDeleteShader(vert);
    lib_free(fragment_shader);
    lib_free(vertex_shader);

    return program;
}

/******/

/** \brief Draw the GPU shader picture at width x height and read it back
 *
 * Asks the render thread for it and waits (up to 2 seconds). Called from the
 * emulation thread (vsync callback, monitor); the render thread is kicked, so
 * it also works while the emulation is paused.
 *
 * \return 0 on success, -1 if not possible
 */
static int vice_opengl_capture_shader(video_canvas_t *canvas, unsigned int width,
                                      unsigned int height, uint8_t *rgb)
{
    context_t *context = canvas->renderer_context;
    struct timespec deadline;
    int rc;

    if (!context || canvas->videoconfig->filter != VIDEO_FILTER_GPU) {
        return -1;
    }

    pthread_mutex_lock(&context->capture_lock);
    context->capture_width = width;
    context->capture_height = height;
    context->capture_rgb = rgb;
    context->capture_state = GL_CAPTURE_REQUESTED;

    CANVAS_LOCK();
    if (context->render_thread) {
        render_thread_push_job(context->render_thread, render_thread_render);
    }
    CANVAS_UNLOCK();

    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 2;
    while (context->capture_state == GL_CAPTURE_REQUESTED) {
        if (pthread_cond_timedwait(&context->capture_cond, &context->capture_lock, &deadline) != 0) {
            break;  /* timed out */
        }
    }
    rc = context->capture_state == GL_CAPTURE_DONE ? 0 : -1;
    if (rc < 0) {
        log_error(opengl_log, "GPU shader capture %s",
                  context->capture_state == GL_CAPTURE_REQUESTED ? "timed out" : "failed");
    }
    context->capture_state = GL_CAPTURE_IDLE;
    context->capture_rgb = NULL;
    pthread_mutex_unlock(&context->capture_lock);
    return rc;
}

vice_renderer_backend_t vice_opengl_backend = {
    vice_opengl_initialise_canvas,
    vice_opengl_update_context,
    vice_opengl_destroy_context,
    vice_opengl_refresh_rect,
    vice_opengl_on_ui_frame_clock,
    vice_opengl_set_palette,
    vice_opengl_capture_shader
};
