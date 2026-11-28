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

#endif
