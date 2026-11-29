/** \file   crt_shader_params.h
 * \brief   Settings to shader values for the GPU CRT shader (both renderers)
 *
 * \author  Jarkko Lehti
 */

/*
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

#ifndef VICE_CRT_SHADER_PARAMS_H
#define VICE_CRT_SHADER_PARAMS_H

#include <math.h>

/** \brief  Scanline beam widths from the thickness and widening settings
 *
 * The beam of one raster line has a Gaussian vertical profile; its width
 * (sigma, in raster lines) goes from \a dark for a black line to \a bright
 * for a white one. Thickness 40 % and widening 80 % give 0.26 .. 0.50.
 * The shader widens a line further when it would otherwise peak above its
 * own brightness, so thin bright lines don't clip.
 *
 * \param[in]   width_pct   <CHIP>CRTShaderBeamWidth, 0 .. 100
 * \param[in]   grow_pct    <CHIP>CRTShaderBeamGrow, 0 .. 100
 * \param[out]  dark        beam width of a black line
 * \param[out]  bright      beam width of a white line
 */
static inline void crt_shader_beam_sigmas(int width_pct, int grow_pct,
                                          float *dark, float *bright)
{
    *dark = 0.16f + 0.26f * (float)width_pct / 100.0f;
    *bright = *dark + 0.30f * (float)grow_pct / 100.0f;
    if (*bright > 0.55f) {
        /* the shader only adds up the two nearest lines */
        *bright = 0.55f;
    }
}


/** \brief  Afterglow left after one emulated frame, per colour channel
 *
 * Real P22 phosphors don't fade equally: red is slowest, blue fastest. With
 * the colour setting at 100 % the green and blue fade times are 65 % and
 * 30 % of the red (= the afterglow setting); at 0 % all are the same.
 *
 * \param[in]   afterglow_ms    <CHIP>CRTShaderAfterglow, fade time constant
 * \param[in]   colour_pct      <CHIP>CRTShaderAfterglowColour, 0 .. 100
 * \param[in]   frame_ms        length of one emulated frame
 * \param[out]  decay           red, green, blue: light left after a frame
 */
static inline void crt_shader_afterglow_decay(int afterglow_ms, int colour_pct,
                                              double frame_ms, float decay[3])
{
    static const double fade[3] = { 1.0, 0.65, 0.3 };
    int i;

    for (i = 0; i < 3; i++) {
        double tau = (double)afterglow_ms * (1.0 - (double)colour_pct / 100.0 * (1.0 - fade[i]));
        decay[i] = tau > 0.0 ? (float)exp(-frame_ms / tau) : 0.0f;
    }
}


/** \brief  Phosphor colour of a monochrome monitor
 *
 * A monochrome tube shows only the brightness (luma) of the signal, in the
 * colour of its one phosphor: P4 white (slightly bluish), P1 green, P3 amber.
 * The colour is returned in linear light (display gamma 2.2), for the screen
 * shader to multiply the luma with.
 *
 * \param[in]   monitor     <CHIP>CRTShaderMonitor, 0 = colour, 1 = black & white,
 *                          2 = green, 3 = amber
 * \param[out]  tint        red, green, blue (1, 1, 1 for a colour monitor)
 *
 * \return  1 for a monochrome monitor, 0 for colour
 */
static inline int crt_shader_monitor_tint(int monitor, float tint[3])
{
    static const float phosphor[4][3] = {
        { 1.00f, 1.00f, 1.00f },    /* colour: unused */
        { 0.92f, 0.96f, 1.00f },    /* P4 white */
        { 0.20f, 1.00f, 0.40f },    /* P1 green, about #33ff66 */
        { 1.00f, 0.69f, 0.00f }     /* P3 amber, about #ffb000 */
    };
    int i;

    if (monitor < 1 || monitor > 3) {
        monitor = 0;
    }
    for (i = 0; i < 3; i++) {
        tint[i] = (float)pow((double)phosphor[monitor][i], 2.2);
    }
    return monitor != 0;
}


/** \brief  Phosphor mask values for the screen shader */
typedef struct crt_shader_mask_s {
    float type;     /**< 0 = off, 1 = aperture grille, 2 = slot mask, 3 = dot mask */
    float size;     /**< window pixels per phosphor triad (2, 3, 4 or 6) */
    float dark;     /**< light let through where a channel has no phosphor */
    float light;    /**< gain where it has one (keeps the average brightness) */
    float spill;    /**< share of the clipped light moved onto the dark pixels */
} crt_shader_mask_t;


/** \brief  Phosphor mask values from the mask settings
 *
 * Each colour channel lights a part \c f of the window pixels (its phosphor
 * stripes or dots). With dark = 1 - strength elsewhere, light =
 * (1 - (1 - f) * dark) / f keeps the average brightness. Light above 1.0 on
 * a phosphor pixel can't be shown; with bloom, that excess goes to the
 * channel's dark pixels instead (excess * f / (1 - f) each), so bright areas
 * keep their brightness and the mask fades there, as on a real tube.
 *
 * Has to match phosphor_at() in the shaders.
 *
 * \param[in]   type            <CHIP>CRTShaderMaskType, 0 .. 3
 * \param[in]   strength_pct    <CHIP>CRTShaderMask, 0 .. 100
 * \param[in]   size_setting    <CHIP>CRTShaderMaskSize, 0 = auto, 2, 3, 4, 6
 * \param[in]   bloom_pct       <CHIP>CRTShaderBloom, 0 .. 100
 * \param[in]   pic_height      picture height in window pixels (for auto size)
 * \param[out]  mask            shader values
 */
static inline void crt_shader_mask_params(int type, int strength_pct, int size_setting,
                                          int bloom_pct, float pic_height,
                                          crt_shader_mask_t *mask)
{
    int n = size_setting;
    float f;

    mask->type = 0.0f;
    mask->size = 3.0f;
    mask->dark = 1.0f;
    mask->light = 1.0f;
    mask->spill = 0.0f;
    if (type < 1 || type > 3 || strength_pct <= 0) {
        return;
    }
    if (n != 2 && n != 3 && n != 4 && n != 6) {
        /* auto: about 1/600 of the picture height, as on a 14" monitor */
        n = pic_height < 1100.0f ? 2 : (pic_height < 1800.0f ? 3 : 4);
    }

    /* part of the pixels lit for one channel: magenta/green, RGB + black, RGB */
    f = n == 2 ? 0.5f : (n == 4 ? 0.25f : 1.0f / 3.0f);
    if (type == 2) {
        /* slot mask: one dark row in every n + 1 */
        f *= (float)n / (float)(n + 1);
    } else if (type == 3 && n > 2) {
        /* dot mask: one dark row in every n */
        f *= (float)(n - 1) / (float)n;
    }

    mask->type = (float)type;
    mask->size = (float)n;
    mask->dark = 1.0f - (float)strength_pct / 100.0f;
    mask->light = (1.0f - (1.0f - f) * mask->dark) / f;
    mask->spill = (float)bloom_pct / 100.0f * f / (1.0f - f);
}

#endif
