#ifndef VICE_CRT_SHADER_CONSTANTS_H
#define VICE_CRT_SHADER_CONSTANTS_H

typedef struct {
    float rect[4], bg[4], frame[2], flip[2];
    float decay, gamma, interlaced, curvature;
    float corner, scanlines, sharpness, beam_dark;
    float beam_bright, mask_type, mask_size, mask_dark;
    float mask_light, mask_spill, halation, vignette;
    float decay_g, decay_b, convergence, mono;
    float tint[3], view_height;
} crt_shader_constants_t;

#endif
