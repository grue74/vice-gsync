/*
 * residfp.cc - reSIDfp interface code.
 *
 * Written by
 *  Teemu Rantanen <tvr@cs.hut.fi>
 *  Dag Lem <resid@nimrod.no>
 *  Andreas Boose <viceteam@t-online.de>
 *  groepaz <groepaz@gmx.net>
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

#include "vice.h"

#if defined(HAVE_RESIDFP)

#ifdef _M_ARM
#undef _ARM_WINAPI_PARTITION_DESKTOP_SDK_AVAILABLE
#define _ARM_WINAPI_PARTITION_DESKTOP_SDK_AVAILABLE 1
#endif

extern "C" {

#include <string.h>

#include "sid/sid.h" /* sid_engine_t */
#include "lib.h"
#include "log.h"
#include "residfp.h"
#include "resources.h"
#include "sid-snapshot.h"
#include "types.h"

/*#define DEBUG_RESIDFP*/

#ifdef DEBUG_RESIDFP
#define DBG(x)  log_printf x
#else
#define DBG(x)
#endif

extern log_t sound_log;

} // extern "C"

#include "src/SID.h"

#include <chrono>

using namespace reSIDfp;

extern "C" {

struct sound_s
{
    /* speed factor */
    int factor;

    /* number of the SID, 0 for the first */
    int chipno;

    /* libresidfp does not have a public interface to the internal state of the
     * emulated SID, so we keep a mirror of the written register values here */
    int sid_register[0x20];

    /* resid sid implementation */
    reSIDfp::SID *sid;

    /* filter capacitor settings applied to this chip (see residfp_caps_gen) */
    unsigned int caps_gen;

    /* clock frequency and model, for the cutoff curve */
    double clock_hz;
    int is6581;
};

typedef struct sound_s sound_t;

/* Filter capacitors C1/C2, deviation from nominal in 0.1 %. Set from the
   resources (UI thread), applied by each chip before its next sound buffer,
   so that they can be changed while a tune plays without a SID re-init. */
static volatile int residfp_caps_c1 = 0;
static volatile int residfp_caps_c2 = 0;
static volatile int residfp_dac_ratio = 2200;
static volatile int residfp_dac_slope = 1000;
static volatile int residfp_vth_offset = 0;
static volatile int residfp_opamp_load = 0;
static volatile int residfp_leak = 0;
static volatile int residfp_env_leak = 1000;
static volatile int residfp_snake_scale = 1000;
static volatile int residfp_resonance_q = 1000;
static volatile int residfp_wave_offset = 896;
static volatile int residfp_dac_saturation = 1;
static volatile int residfp_voice_range = 1000;
static volatile int residfp_voice_dc = 0;
static volatile int residfp_summer_shift = 0;
static volatile int residfp_summer_spread = 0;
static volatile int residfp_curve_knots[RESIDFP_6581_CURVE_KNOTS];

/* cutoff curve for the UI, computed by one chip a few points per buffer */
#define CURVE_POINTS_PER_BUFFER 8
static sound_t *residfp_curve_owner = NULL;
static int residfp_curve_next = -1;          /* -1 idle, else next point (ref points first) */
static double residfp_curve_work[2 * RESIDFP_CURVE_POINTS];
static double residfp_curve_hz[RESIDFP_CURVE_POINTS];
static double residfp_curve_ref[RESIDFP_CURVE_POINTS];
static volatile int residfp_curve_count = 0;
static volatile unsigned int residfp_curve_serial = 0;
static int residfp_curve_sig[9];
static int residfp_curve_ref_valid = 0;

/* resonance strength and 6581 op-amp gain: tables shared by all chips, rebuilt
   on the sound side once the value has been still for TABLES_SETTLE_MS */
#define TABLES_SETTLE_MS 200
static volatile int residfp_res_strength = 1000;
static volatile int residfp_opamp_gain = 1000;
static volatile long long residfp_tables_changed_ms = 0;
static int residfp_res_strength_applied = -1;
static int residfp_opamp_gain_applied = -1;
/* 6581 output stage (volume divisor x100, follower kR x1000, body x1000) */
static volatile int residfp_out_div = 1200;
static volatile int residfp_out_kr = 0;
static volatile int residfp_out_body = 0;
static int residfp_out_applied[3] = { -1, -1, -1 };

static long long residfp_now_ms(void)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
}
static volatile unsigned int residfp_caps_gen = 1;

void residfp_set_filter_caps(int c1, int c2)
{
    residfp_caps_c1 = c1;
    residfp_caps_c2 = c2;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_dac_ratio(int ratio)
{
    residfp_dac_ratio = ratio;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_dac_slope(int slope)
{
    residfp_dac_slope = slope;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_opamp_load(int load)
{
    residfp_opamp_load = load;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_leak(int level, int env0)
{
    residfp_leak = level;
    residfp_env_leak = env0;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_vth_offset(int mv)
{
    residfp_vth_offset = mv;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_resonance_strength(int strength)
{
    residfp_res_strength = strength;
    residfp_tables_changed_ms = residfp_now_ms();
}

void residfp_set_opamp_gain(int gain)
{
    residfp_opamp_gain = gain;
    residfp_tables_changed_ms = residfp_now_ms();
}

void residfp_set_output_stage(int div, int kr, int body)
{
    residfp_out_div = div;
    residfp_out_kr = kr;
    residfp_out_body = body;
    residfp_tables_changed_ms = residfp_now_ms();
}

/* Rebuild the shared tables if their settings changed and have settled (the
   first time at once). Runs on the sound side, between buffers. */
static void residfp_apply_filter_tables(sound_t *psid)
{
    int strength = residfp_res_strength;
    int gain = residfp_opamp_gain;
    int first = residfp_res_strength_applied < 0;
    int out[3];
    int out_same;

    out[0] = residfp_out_div;
    out[1] = residfp_out_kr;
    out[2] = residfp_out_body;
    out_same = memcmp(out, residfp_out_applied, sizeof out) == 0;
    if (strength == residfp_res_strength_applied && gain == residfp_opamp_gain_applied
        && out_same) {
        return;
    }
    if (!first && residfp_now_ms() - residfp_tables_changed_ms < TABLES_SETTLE_MS) {
        return;
    }
    if (strength != residfp_res_strength_applied) {
        psid->sid->setFilterResonanceStrength(strength / 1000.0);
        residfp_res_strength_applied = strength;
    }
    if (gain != residfp_opamp_gain_applied) {
        psid->sid->setFilter6581OpampGain(gain / 1000.0);   /* rebuilds the volume too */
        residfp_opamp_gain_applied = gain;
    }
    if (!out_same) {
        psid->sid->setFilter6581OutputStage(out[0] / 100.0, out[1] / 1000.0, out[2] / 1000.0);
        memcpy(residfp_out_applied, out, sizeof out);
    }
    residfp_curve_ref_valid = 0;
    residfp_curve_next = 0;
}

void residfp_set_snake_scale(int scale)
{
    residfp_snake_scale = scale;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_resonance_q(int q)
{
    residfp_resonance_q = q;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_summer_spread(int spread)
{
    residfp_summer_spread = spread;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_voice_range(int range)
{
    residfp_voice_range = range;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_voice_dc(int mv)
{
    residfp_voice_dc = mv;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_summer_shift(int mv)
{
    residfp_summer_shift = mv;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_dac_saturation(int on)
{
    residfp_dac_saturation = on;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_wave_offset(int offset)
{
    residfp_wave_offset = offset;
    residfp_caps_gen = residfp_caps_gen + 1;
}

void residfp_set_curve_knot(int knot, int millivolts)
{
    if (knot >= 0 && knot < RESIDFP_6581_CURVE_KNOTS) {
        residfp_curve_knots[knot] = millivolts;
        residfp_caps_gen = residfp_caps_gen + 1;
    }
}

/* FC values of the curve points: every 32 FC, plus both sides of the cutoff
   DAC carries (255/256, 511/512, ...), where the 6581 cutoff drops */
static int residfp_curve_fcs[RESIDFP_CURVE_POINTS];
static int residfp_curve_npoints = 0;

static void residfp_curve_table(void)
{
    char used[2048];
    int fc;
    int n = 0;

    if (residfp_curve_npoints > 0) {
        return;
    }
    memset(used, 0, sizeof used);
    for (fc = 0; fc < 2048; fc += 32) {
        used[fc] = 1;
    }
    used[2047] = 1;
    for (fc = 256; fc < 2048; fc += 256) {
        used[fc - 1] = 1;
        used[fc] = 1;
    }
    for (fc = 0; fc < 2048 && n < RESIDFP_CURVE_POINTS; fc++) {
        if (used[fc]) {
            residfp_curve_fcs[n++] = fc;
        }
    }
    residfp_curve_npoints = n;
}

int residfp_curve_fc(int point)
{
    residfp_curve_table();
    if (point < 0 || point >= residfp_curve_npoints) {
        return 0;
    }
    return residfp_curve_fcs[point];
}

int residfp_get_6581_curve(double *hz, double *ref, unsigned int *serial)
{
    int n = residfp_curve_count;
    int i;

    for (i = 0; i < n; i++) {
        hz[i] = residfp_curve_hz[i];
        if (ref != NULL) {
            ref[i] = residfp_curve_ref[i];
        }
    }
    if (serial != NULL) {
        *serial = residfp_curve_serial;
    }
    return n;
}

/* Compute a few points of the cutoff curve (with and without the user
   shape) per sound buffer, so that the sound thread is never held up for
   long; publish the curve when all points are done. */
static void residfp_curve_step(sound_t *psid)
{
    static const double zero[RESIDFP_6581_CURVE_KNOTS] = { 0 };
    double shape[RESIDFP_6581_CURVE_KNOTS];
    unsigned int fcs[CURVE_POINTS_PER_BUFFER];
    int i;
    int n;
    int ref;
    int first;

    if (psid != residfp_curve_owner || residfp_curve_next < 0) {
        return;
    }
    if (!psid->is6581) {
        residfp_curve_count = 0;
        residfp_curve_serial = residfp_curve_serial + 1;
        residfp_curve_next = -1;
        return;
    }
    for (i = 0; i < RESIDFP_6581_CURVE_KNOTS; i++) {
        shape[i] = residfp_curve_knots[i];
    }
    /* points 0..P-1: reference (no shape), P..2P-1: with the shape */
    residfp_curve_table();
    first = residfp_curve_next;
    ref = first < residfp_curve_npoints;
    n = (ref ? residfp_curve_npoints : 2 * residfp_curve_npoints) - first;
    if (n > CURVE_POINTS_PER_BUFFER) {
        n = CURVE_POINTS_PER_BUFFER;
    }
    for (i = 0; i < n; i++) {
        fcs[i] = (unsigned int)residfp_curve_fc((first + i) % residfp_curve_npoints);
    }
    if (ref) {
        /* the reference needs the shape off for a moment (between buffers) */
        psid->sid->setFilter6581CurveShape(zero);
        psid->sid->estimate6581Cutoffs(fcs, n, psid->clock_hz, &residfp_curve_work[first]);
        psid->sid->setFilter6581CurveShape(shape);
    } else {
        psid->sid->estimate6581Cutoffs(fcs, n, psid->clock_hz, &residfp_curve_work[first]);
    }
    residfp_curve_next = first + n;
    if (residfp_curve_next >= 2 * residfp_curve_npoints) {
        for (i = 0; i < residfp_curve_npoints; i++) {
            residfp_curve_ref[i] = residfp_curve_work[i];
            residfp_curve_hz[i] = residfp_curve_work[residfp_curve_npoints + i];
        }
        residfp_curve_count = residfp_curve_npoints;
        residfp_curve_serial = residfp_curve_serial + 1;
        residfp_curve_next = -1;
    }
}

static void residfp_apply_filter_caps(sound_t *psid)
{
    unsigned int gen = residfp_caps_gen;

    residfp_apply_filter_tables(psid);

    if (psid->caps_gen != gen) {
        psid->caps_gen = gen;
        psid->sid->setFilterCapacitors(1.0 + residfp_caps_c1 / 1000.0,
                                       1.0 + residfp_caps_c2 / 1000.0);
        psid->sid->setFilter6581DacSlope(residfp_dac_slope / 1000.0);
        psid->sid->setFilter6581DacRatio(residfp_dac_ratio / 1000.0);
        psid->sid->setFilter6581SnakeScale(residfp_snake_scale / 1000.0);
        psid->sid->setFilter6581VthOffset(residfp_vth_offset / 1000.0);
        psid->sid->setFilter6581OpampLoad(residfp_opamp_load / 1000.0);
        psid->sid->setEnvLeak6581(residfp_env_leak / 1000.0);  /* first: rebuilds the DACs */
        psid->sid->setLeak6581(residfp_leak / 1000.0);
        psid->sid->setFilter6581ResonanceQ(residfp_resonance_q / 1000.0);
        psid->sid->setOffset6581Value((unsigned int)residfp_wave_offset);
        psid->sid->setWaveDacSaturation(residfp_dac_saturation != 0);
        psid->sid->setFilter6581VoiceRange(residfp_voice_range / 1000.0);
        psid->sid->setFilter6581VoiceDC(residfp_voice_dc / 1000.0);
        psid->sid->setFilter6581SummerShift(residfp_summer_shift / 1000.0);
        psid->sid->setFilter6581SummerSpread(residfp_summer_spread / 1000.0);
        {
            double shape[RESIDFP_6581_CURVE_KNOTS];
            int i;

            for (i = 0; i < RESIDFP_6581_CURVE_KNOTS; i++) {
                shape[i] = residfp_curve_knots[i];
            }
            psid->sid->setFilter6581CurveShape(shape);
        }
        if (psid == residfp_curve_owner) {
            /* the reference curve (without the shape) only needs redoing when
               something else than the shape changed; dragging a knot then
               only recomputes the shaped half */
            int sig[9];
            int same;

            sig[0] = residfp_caps_c1;
            sig[1] = residfp_caps_c2;
            sig[2] = residfp_dac_ratio;
            sig[3] = residfp_snake_scale;
            sig[4] = residfp_resonance_q;
            sig[5] = residfp_wave_offset;
            sig[6] = residfp_voice_range;
            sig[7] = residfp_dac_slope;
            sig[8] = residfp_vth_offset;
            same = residfp_curve_ref_valid && memcmp(sig, residfp_curve_sig, sizeof sig) == 0;
            memcpy(residfp_curve_sig, sig, sizeof sig);
            residfp_curve_ref_valid = 1;
            if (!same) {
                residfp_curve_next = 0;
            } else if (residfp_curve_next < 0 || residfp_curve_next >= residfp_curve_npoints) {
                residfp_curve_table();
                residfp_curve_next = residfp_curve_npoints;
            }
        }
    }
    residfp_curve_step(psid);
}

/* manage temporary buffers. if the requested size is smaller or equal to the
 * size of the already allocated buffer, reuse it.  */
static short *buf = NULL;

static int blen = 0;

static short *getbuf(int len)
{
    if ((buf == NULL) || (blen < len)) {
        if (buf) {
            lib_free(buf);
        }
        blen = len;
        buf = (short *)lib_calloc(len, 1);
    }
    return buf;
}

static sound_t *residfp_open(uint8_t *sidstate, int chipno)
{
    sound_t *psid;
    int i;

    DBG(("residfp_open"));

    psid = new sound_t;
    psid->chipno = chipno;
    psid->sid = new reSIDfp::SID;
    psid->caps_gen = 0;
    psid->clock_hz = 985248.0;
    psid->is6581 = 0;

    for (i = 0x00; i <= 0x18; i++) {
        psid->sid->write(i, sidstate[i]);
    }

    return psid;
}

static int residfp_init(sound_t *psid, int speed, int cycles_per_sec, int factor)
{
    SamplingMethod method;
    char model_text[100];
    char method_text[100];
    double curve, range = 0.5f;

    int filters_enabled, model, sampling;
    int curve_6581_int = RESIDFP_6581_FILTER_CURVE_DEFAULT;
    int range_6581_int = RESIDFP_6581_FILTER_RANGE_DEFAULT;
    int curve_8580_int = RESIDFP_8580_FILTER_CURVE_DEFAULT;
    int combined_strength_int = RESIDFP_COMBINED_WAVEFORM_STRENGTH_DEFAULT;
    int old_caps = 0;

    DBG(("residfp_init"));

    CombinedWaveforms combined_table[3] = { WEAK, AVERAGE, STRONG };

    if (resources_get_int("SidFilters", &filters_enabled) < 0) {
        return 0;
    }

    model = sid_get_chip_model(psid->chipno);
    /*printf("residfp_init SidFilters:%d SidModel:%d\n", filters_enabled, model);*/

    /*
     * Don't even think about changing this to fast during warp :)
     * the resampled result is visible to the emulator.
     */
    if (resources_get_int("SidResidSampling", &sampling) < 0) {
        return 0;
    }

    if (resources_get_int("SidResidCombinedWaveformStrength", &combined_strength_int) < 0) {
        return 0;
    }

    if (resources_get_int("SidResid6581OldCaps", &old_caps) < 0) {
        return 0;
    }

    if ((model == 1) || (model == 2)) {
        /* 8580 */
        if (resources_get_int("SidResid8580FilterCurve", &curve_8580_int) < 0) {
            return 0;
        }
        curve = ((double)curve_8580_int) / RESIDFP_8580_FILTER_CURVE_ONE;
    } else {
        /* 6581 */
        if (resources_get_int("SidResid6581FilterCurve", &curve_6581_int) < 0) {
            return 0;
        }

        if (resources_get_int("SidResid6581FilterRange", &range_6581_int) < 0) {
            return 0;
        }
        curve = ((double)curve_6581_int) / RESIDFP_6581_FILTER_CURVE_ONE;
        range = ((double)range_6581_int) / RESIDFP_6581_FILTER_RANGE_ONE;
    }
    /*printf("residfp_init range int %d curve int:%d %d curve:%f range:%f\n",
           range_6581_int, curve_6581_int, curve_8580_int, curve, range);*/

    psid->factor = factor;

    switch (model) {
        default:
        case 0:
            psid->sid->setChipModel(MOS6581);
            psid->sid->input(0);
            psid->sid->setFilter6581Curve(curve);
            psid->sid->setFilter6581Range(range);
            strcpy(model_text, "MOS6581");
            break;
        case 1:
            psid->sid->setChipModel(CSG8580);
            psid->sid->input(0);
            /* upstream passed the 8580 curve to the 6581 filter here, so the
               8580 filter curve setting did nothing without digi boost */
            psid->sid->setFilter8580Curve(curve);
            strcpy(model_text, "MOS8580");
            break;
        case 2:
            psid->sid->setChipModel(CSG8580);
            psid->sid->input(-32768);
            psid->sid->setFilter8580Curve(curve);
            strcpy(model_text, "MOS8580 + digi boost");
            break;
    }
    psid->sid->enableFilter(filters_enabled ? true : false);
    /* FIXME: also handle CAPS330 ("Galway C128") */
    psid->sid->set6581caps(old_caps ? CAPS2200 : CAPS470);
    psid->sid->setCombinedWaveforms(combined_table[combined_strength_int]);
    psid->clock_hz = (double)cycles_per_sec;
    psid->is6581 = (model == 0);
    if (residfp_curve_owner == NULL || psid->chipno == 0) {
        residfp_curve_owner = psid;
    }
    psid->caps_gen = 0;
    if (psid == residfp_curve_owner) {
        residfp_curve_ref_valid = 0;
    }
    residfp_apply_filter_caps(psid);

    switch (sampling) {
        default:
        case 0: /* "fast" */
            method = NONE;
            strcpy(method_text, "raw 1MHz output");
            break;
        case 1: /* "interpolating" */
            method = DECIMATE;
            strcpy(method_text, "linear interpolating");
            break;
        case 2: /* "resampling" */
        case 3: /* "fast resample" */
            method = RESAMPLE;
            sprintf(method_text, "SINC resampling");
            break;
    }

    psid->sid->setSamplingParameters(cycles_per_sec, method, speed);

    /* psid->sid->enable_raw_debug_output(rawoutput); */

    log_message(sound_log, "reSIDfp: %s, filter %s, sampling rate %dHz - %s",
                model_text,
                filters_enabled ? "on" : "off",
                speed, method_text);

    return 1;
}

static void residfp_close(sound_t *psid)
{
    if (residfp_curve_owner == psid) {
        residfp_curve_owner = NULL;
        residfp_curve_next = -1;
        residfp_curve_count = 0;
        residfp_curve_serial = residfp_curve_serial + 1;
    }
    delete psid->sid;
    delete psid;

    if (buf) {
        lib_free(buf);
        buf = NULL;
    }
}

static uint8_t residfp_read(sound_t *psid, uint16_t addr)
{
    return psid->sid->read(addr);
}

static void residfp_store(sound_t *psid, uint16_t addr, uint8_t byte)
{
    psid->sid_register[addr & 0x1f] = byte;
    psid->sid->write(addr, byte);
}

static void residfp_reset(sound_t *psid, CLOCK cpu_clk)
{
    psid->sid->reset();
}

#ifdef SOUND_SYSTEM_FLOAT
/* FIXME */
static int residfp_calculate_samples(sound_t *psid, float *pbuf, int nr, CLOCK *delta_t)
{
    short *tmp_buf;
    int retval;
    int int_delta_t_original = (int)*delta_t;
    int int_delta_t = (int)*delta_t;
    int i;

    residfp_apply_filter_caps(psid);

    /* Advance digital SID state while low-speed playback is muted. */
    if (sound_not_sensible_speed_to_play()) {
        psid->sid->clockDigital((unsigned int)*delta_t);
        *delta_t = 0;
        /* clockDigial does not have a return value */
        return 0;
    }

    /* Tried not to mess with resid during 64-bit conversion. clock(...) wants to modify *delta_t ... */

    if (psid->factor == 1000) {
        tmp_buf = getbuf(2 * nr);
        retval = psid->sid->clock(int_delta_t, tmp_buf, nr, 0);
        (*delta_t) += int_delta_t - int_delta_t_original;
        for (i = 0; i < nr; i++) {
            pbuf[i] = tmp_buf[i] / 32767.0;
        }
        return retval;
    }

    tmp_buf = getbuf(2 * nr * psid->factor / 1000);
    retval = psid->sid->clock(int_delta_t, tmp_buf, nr * psid->factor / 1000, 0) * 1000 / psid->factor;
    (*delta_t) += int_delta_t - int_delta_t_original;
    for (i = 0; i < nr; i++) {
        pbuf[i] = tmp_buf[i] / 32767.0;
    }

    return retval;
}
#else
static int residfp_calculate_samples(sound_t *psid, short *pbuf, int nr, int interleave, CLOCK *delta_t)
{
    short *tmp_buf;
    int retval = 0;
    int int_delta_t = (int)*delta_t;

    residfp_apply_filter_caps(psid);

    /* Advance digital SID state while low-speed playback is muted. */
    if (sound_not_sensible_speed_to_play()) {
        psid->sid->clockDigital((unsigned int)*delta_t);
        *delta_t = 0;
        /* clockDigial does not have a return value */
        return 0;
    }

    /* Tried not to mess with resid during 64-bit conversion. clock(...) wants to modify *delta_t ... */
    if ((nr > 0) && (int_delta_t > 0)) {
        if (psid->factor == 1000) {
            tmp_buf = getbuf(2 * nr);

            /* CAUTION: unlike ReSID; this does NOT return the number of cycles "left to do" in int_delta_t */
            retval = psid->sid->clock(int_delta_t, tmp_buf);
            if (retval > 0) {
                int n, p = 0;
                for (n = 0; n < retval; n++) {
                    pbuf[p] = tmp_buf[n];
                    p += interleave;
                }
            }
            (*delta_t) = 0;
            return retval;
        }

        /* Used when SID does not run at system clock ("SID card") */
        tmp_buf = getbuf(2 * nr * psid->factor / 1000);
        retval = psid->sid->clock(int_delta_t, tmp_buf);
        if (retval > 0) {
            int n, p = 0;
            for (n = 0; n < retval; n++) {
                pbuf[p] = tmp_buf[n];
                p += interleave;
            }
        }
    }
    (*delta_t) = 0;
    return retval;
}
#endif

static char *residfp_dump_state(sound_t *psid)
{
    char strbuf[0x400];
    /* when sound is disabled *psid is NULL */
    if (psid && psid->sid) {
        /*state = psid->sid->read_state();*/
        psid->sid_register[25] = psid->sid->read(0x19);
        psid->sid_register[26] = psid->sid->read(0x1a);
        psid->sid_register[27] = psid->sid->read(0x1b);
        psid->sid_register[28] = psid->sid->read(0x1c);
    } else {
        return lib_strdup("no state available when sound is disabled.");
    }
    sprintf(strbuf,
            "FREQ:   %04x %04x %04x\n"
            "PULSE:  %04x %04x %04x\n"
            "CTRL:     %02x   %02x   %02x\n"
            "ADSR:   %04x %04x %04x\n"
            "FILTER: %04x RES: %02x MODE/VOL: %02x\n"
            "ADC: %02x %02x\n"
            "OSC3: %02x ENV3: %02x\n",
            ((psid->sid_register[(0 * 7) + 1] << 8) | psid->sid_register[(0 * 7) + 0]) & 0xffff,
            ((psid->sid_register[(1 * 7) + 1] << 8) | psid->sid_register[(1 * 7) + 0]) & 0xffff,
            ((psid->sid_register[(2 * 7) + 1] << 8) | psid->sid_register[(2 * 7) + 0]) & 0xffff,
            ((psid->sid_register[(0 * 7) + 3] << 8) | psid->sid_register[(0 * 7) + 2]) & 0xffff,
            ((psid->sid_register[(1 * 7) + 3] << 8) | psid->sid_register[(1 * 7) + 2]) & 0xffff,
            ((psid->sid_register[(2 * 7) + 3] << 8) | psid->sid_register[(2 * 7) + 2]) & 0xffff,
            (psid->sid_register[(0 * 7) + 4]) & 0xff,
            (psid->sid_register[(1 * 7) + 4]) & 0xff,
            (psid->sid_register[(2 * 7) + 4]) & 0xff,
            ((psid->sid_register[(0 * 7) + 5] << 8) | psid->sid_register[(0 * 7) + 6]) & 0xffff,
            ((psid->sid_register[(1 * 7) + 5] << 8) | psid->sid_register[(1 * 7) + 6]) & 0xffff,
            ((psid->sid_register[(2 * 7) + 5] << 8) | psid->sid_register[(2 * 7) + 6]) & 0xffff,
            ((psid->sid_register[22] << 8) | psid->sid_register[21]) & 0xffff,
            (psid->sid_register[23]) & 0xff,
            (psid->sid_register[24]) & 0xff,
            (psid->sid_register[25]) & 0xff,
            (psid->sid_register[26]) & 0xff,
            (psid->sid_register[27]) & 0xff,
            (psid->sid_register[28]) & 0xff
            );
    return lib_strdup(strbuf);
}

static void residfp_state_read(sound_t *psid, sid_snapshot_state_t *sid_state)
{
    unsigned int i;

    /* when sound is disabled *psid is NULL */
    if (psid) {
        /*state = psid->sid->read_state();*/
        psid->sid_register[25] = psid->sid->read(0x19);
        psid->sid_register[26] = psid->sid->read(0x1a);
        psid->sid_register[27] = psid->sid->read(0x1b);
        psid->sid_register[28] = psid->sid->read(0x1c);
    }

    for (i = 0; i < 0x20; i++) {
        sid_state->sid_register[i] = (uint8_t)psid->sid_register[i];
    }

#if 0
    sid_state->bus_value = (uint8_t)state.bus_value;
    sid_state->bus_value_ttl = (uint32_t)state.bus_value_ttl;
    for (i = 0; i < 3; i++) {
        sid_state->accumulator[i] = (uint32_t)state.accumulator[i];
        sid_state->shift_register[i] = (uint32_t)state.shift_register[i];
        sid_state->rate_counter[i] = (uint16_t)state.rate_counter[i];
        sid_state->rate_counter_period[i] = (uint16_t)state.rate_counter_period[i];
        sid_state->exponential_counter[i] = (uint16_t)state.exponential_counter[i];
        sid_state->exponential_counter_period[i] = (uint16_t)state.exponential_counter_period[i];
        sid_state->envelope_counter[i] = (uint8_t)state.envelope_counter[i];
        sid_state->envelope_state[i] = (uint8_t)state.envelope_state[i];
        sid_state->hold_zero[i] = (uint8_t)state.hold_zero[i];
        sid_state->envelope_pipeline[i] = (uint8_t)state.envelope_pipeline[i];
        sid_state->shift_pipeline[i] = (uint8_t)state.shift_pipeline[i];
        sid_state->shift_register_reset[i] = (uint32_t)state.shift_register_reset[i];
        sid_state->floating_output_ttl[i] = (uint32_t)state.floating_output_ttl[i];
        sid_state->pulse_output[i] = (uint16_t)state.pulse_output[i];
    }
    sid_state->write_pipeline = (uint8_t)state.write_pipeline;
    sid_state->write_address = (uint8_t)state.write_address;
    sid_state->voice_mask = (uint8_t)state.voice_mask;
#endif
}

static void residfp_state_write(sound_t *psid, sid_snapshot_state_t *sid_state)
{
    unsigned int i;

    for (i = 0; i < 0x20; i++) {
        psid->sid_register[i] = (char)sid_state->sid_register[i];
    }

#if 0
    state.bus_value = (reg8)sid_state->bus_value;
    state.bus_value_ttl = (cycle_count)sid_state->bus_value_ttl;
    for (i = 0; i < 3; i++) {
        state.accumulator[i] = (reg24)sid_state->accumulator[i];
        state.shift_register[i] = (reg24)sid_state->shift_register[i];
        state.rate_counter[i] = (reg16)sid_state->rate_counter[i];
        if (sid_state->rate_counter_period[i]) {
            state.rate_counter_period[i] = (reg16)sid_state->rate_counter_period[i];
        }
        state.exponential_counter[i] = (reg16)sid_state->exponential_counter[i];
        if (sid_state->exponential_counter_period[i]) {
            state.exponential_counter_period[i] = (reg16)sid_state->exponential_counter_period[i];
        }
        state.envelope_counter[i] = (reg8)sid_state->envelope_counter[i];
        state.envelope_state[i] = (EnvelopeGenerator::State)sid_state->envelope_state[i];
        state.hold_zero[i] = (sid_state->hold_zero[i] != 0);
        state.envelope_pipeline[i] = (cycle_count)sid_state->envelope_pipeline[i];
        state.shift_pipeline[i] = (cycle_count)sid_state->shift_pipeline[i];
        state.shift_register_reset[i] = (cycle_count)sid_state->shift_register_reset[i];
        state.floating_output_ttl[i] = (cycle_count)sid_state->floating_output_ttl[i];
        state.pulse_output[i] = (reg16)sid_state->pulse_output[i];
    }
    state.write_pipeline = (cycle_count)sid_state->write_pipeline;
    state.write_address = (reg8)sid_state->write_address;
    state.voice_mask = (reg4)sid_state->voice_mask;

    psid->sid->write_state((const reSID::SID::State)state);
#endif
}

sid_engine_t residfp_hooks =
{
    residfp_open,
    residfp_init,
    residfp_close,
    residfp_read,
    residfp_store,
    residfp_reset,
    residfp_calculate_samples,
    residfp_dump_state,
    residfp_state_read,
    residfp_state_write
};

} // extern "C"

#endif
