#ifndef VICE_WASM_UI_VIDEO_H
#define VICE_WASM_UI_VIDEO_H
#include "videoarch.h"
static inline int ui_set_aspect_mode(int value, video_canvas_t *canvas) { canvas->videoconfig->aspect_mode = value; return 0; }
static inline int ui_set_aspect_ratio(double value, video_canvas_t *canvas) { canvas->videoconfig->aspect_ratio = value; return 0; }
static inline int ui_set_glfilter(int value, video_canvas_t *canvas) { canvas->videoconfig->glfilter = value; return 0; }
static inline int ui_set_flipx(int value, video_canvas_t *canvas) { canvas->videoconfig->flipx = value; return 0; }
static inline int ui_set_flipy(int value, video_canvas_t *canvas) { canvas->videoconfig->flipy = value; return 0; }
static inline int ui_set_rotate(int value, video_canvas_t *canvas) { canvas->videoconfig->rotate = value; return 0; }
static inline int ui_set_vsync(int value, video_canvas_t *canvas) { canvas->videoconfig->vsync = value; return 0; }
#endif
