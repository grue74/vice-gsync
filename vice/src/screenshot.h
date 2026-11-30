/*
 * screenshot.h - Create a screenshot.
 *
 * Written by
 *  Andreas Boose <viceteam@t-online.de>
 *  Marco van den Heuvel <blackystardust68@yahoo.com>
 *
 * This file is part of VICE, the Versatile Commodore Emulator.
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

#ifndef VICE_SCREENSHOT_H
#define VICE_SCREENSHOT_H

#include "vice.h"
#include <stdio.h>

#include "types.h"
#include "viewport.h"

/* Default quickscreenshot format, must be one of the
 * valid / available gfxoutput driver formats
 */
#ifdef HAVE_PNG
#define SCREENSHOT_DEFAULT_QUICKSCREENSHOT_FORMAT "PNG"
#else
#define SCREENSHOT_DEFAULT_QUICKSCREENSHOT_FORMAT "BMP"
#endif

struct palette_s;
struct video_canvas_s;
struct gfxoutputdrv_data_s;

typedef struct screenshot_s {
    struct video_canvas_s *canvas;

    struct palette_s *palette;
    uint8_t *color_map;
    uint8_t *draw_buffer;
    unsigned int draw_buffer_line_size;

    /* Screen size we actually want to save.  */
    unsigned int width;
    unsigned int height;

    /* Overall screen size.  */
    unsigned int max_width;
    unsigned int max_height;

    /* Size of the uncropped full screen.  */
    unsigned int debug_width;
    unsigned int debug_height;

    /* Size of the completely cropped full screen.  */
    unsigned int inner_width;
    unsigned int inner_height;

    /* First and last displayed line.  */
    unsigned int first_displayed_line;
    unsigned int last_displayed_line;

    /* Position of the graphics area. */
    position_t gfx_position;

    /* Offset to the overall screen.  */
    unsigned int x_offset;
    unsigned int y_offset;

    /* Offset to the unbordered screen, from the uncropped size.  */
    unsigned int debug_offset_x;
    unsigned int debug_offset_y;

    /* Pixel size.  */
    unsigned int size_width;
    unsigned int size_height;

    /* DPI */
    unsigned int dpi_x;
    unsigned int dpi_y;

    /* Upper left corner of viewport.  */
    unsigned int first_displayed_col;

    /* The picture with normal borders (BorderMode "normal"), whatever the
       border mode is: x from the left of the screen (like width), y as an
       absolute raster line (like first_displayed_line). Used for CSDb
       screenshots; chips without one give the whole displayed screen. */
    unsigned int normal_x;
    unsigned int normal_y;
    unsigned int normal_width;
    unsigned int normal_height;

    /* GPU shader video frame: an RGB24 picture (width x height) to use
       instead of the draw buffer, and its emulated frame number + 1
       (0 = not a shader stream frame) */
    const uint8_t *rgb24;
    uint64_t frame_tag;

    /* Line data convert function.  */
    void (*convert_line)(struct screenshot_s *screenshot, uint8_t *data,
                         unsigned int line, unsigned int mode);

    /* Pointer for graphics outout driver internal data.  */
    struct gfxoutputdrv_data_s *gfxoutputdrv_data;

    /* native screenshot chip ID */
    char *chipid;

    /* native screenshot video regs */
    uint8_t *video_regs;

    /* native screenshot screen */
    uint8_t *screen_ptr;

    /* native screenshot chargen */
    uint8_t *chargen_ptr;

    /* native screenshot bitmap */
    uint8_t *bitmap_ptr;

    /* native screenshot low part bitmap */
    uint8_t *bitmap_low_ptr;

    /* native screenshot high part bitmap */
    uint8_t *bitmap_high_ptr;

    /* native screenshot color ram */
    uint8_t *color_ram_ptr;
} screenshot_t;

#define SCREENSHOT_MODE_PALETTE 0
#define SCREENSHOT_MODE_RGB32   1
#define SCREENSHOT_MODE_RGB24   2

/* Functions called by external emulator code.  */
int screenshot_init(void);
void screenshot_shutdown(void);
int screenshot_save(const char *drvname, const char *filename, struct video_canvas_s *canvas);
int screenshot_record(void);
void screenshot_stop_recording(void);
int screenshot_is_recording(void);
void screenshot_prepare_reopen(void);
void screenshot_try_reopen(void);
const char *screenshot_get_fext_for_format(const char *format);
const char *screenshot_get_quickscreenshot_format(void);
char *screenshot_create_datetime_string(void);
char *screenshot_create_quickscreenshot_filename(const char *format);
int screenshot_resources_init(void);
int screenshot_cmdline_options_init(void);
void screenshot_ui_auto_screenshot(void);
int screenshot_save_csdb(const char *filename, struct video_canvas_s *canvas);

/* GPU CRT shader capture: fixed size of shader screenshots and videos */
#define SCREENSHOT_SHADER_WIDTH     1440
#define SCREENSHOT_SHADER_HEIGHT    1080

/** \brief  Draw the GPU CRT shader picture of a canvas at width x height
 *          into rgb (RGB24, width * height * 3 bytes); 0 on success.
 *          Set by UIs with a GPU shader (GTK3); NULL elsewhere. */
typedef int (*screenshot_shader_capture_t)(struct video_canvas_s *canvas,
                                           unsigned int width, unsigned int height,
                                           uint8_t *rgb);
void screenshot_set_shader_capture(screenshot_shader_capture_t func);
int screenshot_save_shader(const char *drvname, const char *filename,
                           struct video_canvas_s *canvas);
void screenshot_ui_shader_screenshot(void);

/* Emulated frames counted by screenshot_record(): the number of the frame
   being emulated now (renderers tag their frames with it). */
uint64_t screenshot_frame_counter(void);

/* GPU shader video: while a recording with RecordShaderVideo runs, the
   renderer draws every new frame once more at SCREENSHOT_SHADER_WIDTH x
   SCREENSHOT_SHADER_HEIGHT into a buffer from the stream (render thread);
   screenshot_record() hands them to the video driver in order. */
int screenshot_shader_stream_active(void);
uint8_t *screenshot_shader_stream_slot(void);
void screenshot_shader_stream_commit(uint8_t *slot, uint64_t frame);
void screenshot_shader_stream_cancel(uint8_t *slot);
void screenshot_ui_csdb_screenshot(void);

#ifdef FEATURE_CPUMEMHISTORY
int memmap_screenshot_save(const char *drvname, const char *filename, int x_size, int y_size, uint8_t *gfx, uint8_t *palette);
#endif

#endif
