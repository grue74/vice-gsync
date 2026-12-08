/*
 * residfp.h - reSIDfp interface code.
 *
 * Written by
 *  Teemu Rantanen <tvr@cs.hut.fi>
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

#ifndef VICE_RESIDFP_H
#define VICE_RESIDFP_H

#include "types.h"

extern sid_engine_t residfp_hooks;

/* Set the filter capacitor deviations (0.1 % units) of all reSIDfp chips.
   Takes effect at the next sound buffer, also while playing. */
void residfp_set_filter_caps(int c1, int c2);

/* Set the 6581 cutoff DAC 2R/R ratio (x1000) of all reSIDfp chips, live. */
void residfp_set_dac_ratio(int ratio);

/* Set the 6581 snake W/L scale (x1000) of all reSIDfp chips, live. */
void residfp_set_snake_scale(int scale);

/* Set the 6581 voice range (x1000) of all reSIDfp chips, live. */
void residfp_set_voice_range(int range);

/* Set the 6581 voice DC offset (mV) of all reSIDfp chips, live. */
void residfp_set_voice_dc(int mv);

/* Turn the 6581 waveform DAC saturation of all reSIDfp chips on/off, live. */
void residfp_set_dac_saturation(int on);

/* Set the 6581 filter summer op-amp shift (mV) of all reSIDfp chips, live. */
void residfp_set_summer_shift(int mv);

/* Set the 6581 filter summer spread (x1000) of all reSIDfp chips, live. */
void residfp_set_summer_spread(int spread);

/* Set the 6581 audio mixer spread (x1000) of all reSIDfp chips, live. */
void residfp_set_mixer_spread(int spread);

/* Set the 6581 cutoff DAC slope (x1000) of all reSIDfp chips, live. */
void residfp_set_dac_slope(int slope);

/* Set the 6581 threshold voltage offset (mV) of all reSIDfp chips, live. */
void residfp_set_vth_offset(int mv);

/* Set the 6581 op-amp output loading (x1000, 0 = off) of all reSIDfp chips, live. */
void residfp_set_opamp_load(int load);

/* Set the 6581 oscillator leak (x1000, 0 = off) and the envelope DAC level 0
   (x1000, 1000 = classic) of all reSIDfp chips, live. */
void residfp_set_leak(int level, int env0);

/* Set the 6581 resonance Q scale (x1000) of all reSIDfp chips, live. */
void residfp_set_resonance_q(int q);

/* Set the 6581 waveform DAC zero level (raw DAC input) of all reSIDfp
   chips, live. */
void residfp_set_wave_offset(int offset);

/* Set one knot (0..8) of the 6581 cutoff curve shape, in mV, live. */
void residfp_set_curve_knot(int knot, int millivolts);

/* The 6581 cutoff curve of the playing chip, for showing it: cutoff in Hz
   at up to RESIDFP_CURVE_POINTS FC values (residfp_curve_fc(), rising; every
   32 FC plus both sides of each cutoff DAC carry), with the curve
   shape (hz) and without it (ref; NULL to skip). Computed on the sound
   side a moment after a setting changes; *serial changes with every new
   curve. Returns the number of points, 0 when no reSIDfp 6581 plays. */
#define RESIDFP_CURVE_POINTS 80
int residfp_get_6581_curve(double *hz, double *ref, unsigned int *serial);
int residfp_curve_fc(int point);

/* Set the resonance strength (x1000, both models) and the 6581 op-amp gain
   (x1000). These rebuild tables shared by all chips (~50 ms each), so they
   are applied once the value has stayed the same for a moment. */
void residfp_set_resonance_strength(int strength);
void residfp_set_opamp_gain(int gain);

/* Set the 6581 output stage: volume divisor x100 (1200 = classic), output
   follower k*Rext x1000 (0 = none, classic), its body effect x1000. Shared
   tables, applied like the op-amp gain. */
void residfp_set_output_stage(int div, int kr, int body);

#endif
