/*
 * sid-cmdline-options.c - SID command line options.
 *
 * Written by
 *  Teemu Rantanen <tvr@cs.hut.fi>
 *  Ettore Perazzoli <ettore@comm2000.it>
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

#include "vice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdline.h"
#include "hardsid.h"
#include "lib.h"
#include "machine.h"
#include "resources.h"
#include "sid.h"
#include "sid-cmdline-options.h"
#include "sid-resources.h"
#include "util.h"

#ifdef HAVE_CATWEASELMKIII
#include "catweaselmkiii.h"
#endif

#ifdef HAVE_HARDSID
#include "hardsid.h"
#endif

#ifdef HAVE_PARSID
#include "parsid.h"
#endif

#include "hardsidusb.h"
#ifdef HAVE_USBSID
#include "usbsid.h"
#endif

static char *sid2_address_range = NULL;
static char *sid3_address_range = NULL;
static char *sid4_address_range = NULL;
static char *sid5_address_range = NULL;
static char *sid6_address_range = NULL;
static char *sid7_address_range = NULL;
static char *sid8_address_range = NULL;
static char *sid9_address_range = NULL;
static char *sid10_address_range = NULL;

struct engine_s {
    const char *name;
    int engine;
};

int sid_common_set_engine_model(const char *param, void *extra_param);

static const struct engine_s engine_match[] = {
#ifdef HAVE_FASTSID
    { "0", SID_FASTSID_6581 },
    { "fast", SID_FASTSID_6581 },
    { "fastold", SID_FASTSID_6581 },
    { "fast6581", SID_FASTSID_6581 },
    { "1", SID_FASTSID_8580 },
    { "fastnew", SID_FASTSID_8580 },
    { "fast8580", SID_FASTSID_8580 },
#endif
#ifdef HAVE_RESID
    { "256", SID_RESID_6581 },
    { "resid", SID_RESID_6581 },
    { "residold", SID_RESID_6581 },
    { "resid6581", SID_RESID_6581 },
    { "257", SID_RESID_8580 },
    { "residnew", SID_RESID_8580 },
    { "resid8580", SID_RESID_8580 },
    { "258", SID_RESID_8580D },
    { "residdigital", SID_RESID_8580D },
    { "residd", SID_RESID_8580D },
    { "residnewd", SID_RESID_8580D },
    { "resid8580d", SID_RESID_8580D },
    { "260", SID_RESID_DTVSID },
    { "dtv", SID_RESID_DTVSID },
    { "c64dtv", SID_RESID_DTVSID },
    { "dtvsid", SID_RESID_DTVSID },
#endif
#ifdef HAVE_CATWEASELMKIII
    { "512", SID_CATWEASELMKIII },
    { "catweaselmkiii", SID_CATWEASELMKIII },
    { "catweasel3", SID_CATWEASELMKIII },
    { "catweasel", SID_CATWEASELMKIII },
    { "cwmkiii", SID_CATWEASELMKIII },
    { "cw3", SID_CATWEASELMKIII },
    { "cw", SID_CATWEASELMKIII },
#endif
#ifdef HAVE_HARDSID
    { "768", SID_HARDSID },
    { "hardsid", SID_HARDSID },
    { "hard", SID_HARDSID },
    { "hs", SID_HARDSID },
#endif
/* CAUTION: actually 3 "engines", one per LPT */
#ifdef HAVE_PARSID
#if !defined(WINDOWS_COMPILE) || (defined(WINDOWS_COMPILE) && defined(HAVE_LIBIEEE1284))
    { "1024", SID_PARSID },
    { "parsid", SID_PARSID },
    { "par", SID_PARSID },
    { "lpt", SID_PARSID },
#endif
#endif
#ifdef HAVE_HARDSIDUSB
    { "2304", SID_HARDSIDUSB_6581 },
    { "hardsidusb", SID_HARDSIDUSB_6581 },
    { "hsusb", SID_HARDSIDUSB_6581 },
    { "hsusb6581", SID_HARDSIDUSB_6581 },
    { "2305", SID_HARDSIDUSB_8580 },
    { "hsusb8580", SID_HARDSIDUSB_8580 },
#endif
#ifdef HAVE_USBSID
    { "1792", SID_USBSID },
    { "usbsid", SID_USBSID },
    { "usbs", SID_USBSID },
    { "us", SID_USBSID },
#endif
#ifdef HAVE_RESIDFP
    { "2048", SID_RESIDFP_6581 },
    { "residfp", SID_RESIDFP_6581 },
    { "residfpold", SID_RESIDFP_6581 },
    { "residfp6581", SID_RESIDFP_6581 },
    { "2049", SID_RESIDFP_8580 },
    { "residfpnew", SID_RESIDFP_8580 },
    { "residfp8580", SID_RESIDFP_8580 },
    { "2050", SID_RESIDFP_8580D },
    { "residfpdigital", SID_RESIDFP_8580D },
    { "residfpd", SID_RESIDFP_8580D },
    { "residfpnewd", SID_RESIDFP_8580D },
    { "residfp8580d", SID_RESIDFP_8580D },
#endif
    { NULL, -1 }
};

#ifdef HAVE_USBSID
int us_setparam(const char *param, void *extra_param)
{
    if ((!strcmp(((char *)extra_param), "rw")) && (strlen(param) >= 1)) {
        int r = atoi(param);
        resources_set_int("SidUSBSIDReadMode", r);
        usbsid_set_readmode(r);
    }
    if ((!strcmp(((char *)extra_param), "audio")) && (strlen(param) >= 1)) {
        int a = atoi(param);
        resources_set_int("SidUSBSIDAudioMode", a);
        usbsid_set_audiomode(a);
    }
    if ((!strcmp(((char *)extra_param), "diff")) && (strlen(param) >= 1)) {
        int d = atoi(param);
        resources_set_int("SidUSBSIDDiffSize", d);
        usbsid_set_diffsize(d);
    }
    if ((!strcmp(((char *)extra_param), "buff")) && (strlen(param) >= 1)) {
        int b = atoi(param);
        resources_set_int("SidUSBSIDBufferSize", b);
        usbsid_set_buffsize(b);
    }
    return 0;
}
#endif

int sid_common_set_engine_model(const char *param, void *extra_param)
{
    int engine;
    int model;
    int temp = -1;
    int i = 0;

    if (!param) {
        return -1;
    }

    do {
        if (strcmp(engine_match[i].name, param) == 0) {
            temp = engine_match[i].engine;
        }
        i++;
    } while ((temp == -1) && (engine_match[i].name != NULL));

    if (temp == -1) {
        return -1;
    }

    engine = (temp >> 8) & 0xff;
    model = temp & 0xff;

    return sid_set_engine_model(engine, model);
}

static cmdline_option_t sidengine_cmdline_options[] =
{
    { "-sidenginemodel", CALL_FUNCTION, CMDLINE_ATTRIB_NEED_ARGS,
      sid_common_set_engine_model, NULL, NULL, NULL,
      "<engine and model>", NULL },
    /* extra options that only set either the engine or the model - this removes
       the need for complex special case handling when reconstructing the cmdline */
    { "-sidengine", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidEngine", NULL,
      "<engine>", NULL },
    { "-sidmodel", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidModel", NULL,
      "<model>", NULL },
    CMDLINE_LIST_END
};

#if defined (HAVE_RESID) || defined (HAVE_RESIDFP)
static cmdline_option_t siddtvengine_cmdline_options[] =
{
    { "-sidenginemodel", CALL_FUNCTION, CMDLINE_ATTRIB_NEED_ARGS,
      sid_common_set_engine_model, NULL, NULL, NULL,
      "<engine and model>", NULL },
    /* extra options that only set either the engine or the model - this removes
       the need for complex special case handling when reconstructing the cmdline */
    { "-sidengine", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidEngine", NULL,
      "<engine>", NULL },
    { "-sidmodel", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidModel", NULL,
      "<model>", NULL },
    CMDLINE_LIST_END
};

static const cmdline_option_t resid_cmdline_options[] =
{
    { "-residsamp", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidSampling", NULL,
      "<method>", "reSID sampling method (0: fast, 1: interpolating, 2: resampling, 3: fast resampling)" },
#ifdef HAVE_RESID
    { "-residpass", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidPassband", NULL,
      "<percent>", "reSID resampling passband in percentage of total bandwidth (0 - 90)" },
    { "-residgain", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidGain", NULL,
      "<percent>", "reSID gain in percent (90 - 100)" },
    { "-residfilterbias", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidFilterBias", NULL,
      "<number>", "reSID filter bias setting, which can be used to adjust DAC bias in millivolts.", },
    { "-resid8580pass", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid8580Passband", NULL,
      "<percent>", "reSID 8580 resampling passband in percentage of total bandwidth (0 - 90)" },
    { "-resid8580gain", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid8580Gain", NULL,
      "<percent>", "reSID 8580 gain in percent (90 - 100)" },
    { "-resid8580filterbias", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid8580FilterBias", NULL,
      "<number>", "reSID 8580 filter bias setting, which can be used to adjust DAC bias in millivolts.", },
    { "-residrawoutput", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidResidEnableRawOutput", (void *)1, NULL, "Enable writing raw reSID output to resid.raw, 16bit little endian data (WARNING: 1MiB per second)." },
    { "+residrawoutput", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidResidEnableRawOutput", (void *)0, NULL, "Disable writing raw reSID output to resid.raw." },
#endif
#ifdef HAVE_RESIDFP
    { "-resid6581oldcaps", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidResid6581OldCaps", (void *)1, NULL, "Use old 6581 2200pf caps." },
    { "+resid6581oldcaps", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidResid6581OldCaps", (void *)0, NULL, "Do not use old 6581 2200pf caps." },
    { "-resid6581filtercurve", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581FilterCurve", NULL,
      "<number>", "reSIDfp 6581 filter curve setting (0..1000).", },
    { "-resid6581filterrange", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581FilterRange", NULL,
      "<number>", "reSIDfp 6581 filter range setting (0..1000).", },
    { "-resid8580filtercurve", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid8580FilterCurve", NULL,
      "<number>", "reSIDfp 8580 filter curve setting (0..1000).", },
    { "-residcombinedwaveformstrength", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidCombinedWaveformStrength", NULL,
      "<number>", "reSIDfp strength of combined waveforms (0..2).", },
    { "-residfilterc1", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidFilterC1", NULL,
      "<number>", "reSIDfp filter capacitor C1 (CAP1, lowpass) deviation in 0.1 % (-200..200).", },
    { "-residfilterc2", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidFilterC2", NULL,
      "<number>", "reSIDfp filter capacitor C2 (CAP2, bandpass) deviation in 0.1 % (-200..200).", },
    { "-resid6581dacratio", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581DacRatio", NULL,
      "<number>", "reSIDfp 6581 cutoff DAC 2R/R ratio x1000 (1900..2600, 2200 default, 2000 = linear).", },
    { "-resid6581vthoffset", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581VthOffset", NULL,
      "<mV>", "reSIDfp 6581 threshold voltage offset in mV for the snake and VCRs (-500..500, 0 default = classic; higher = darker).", },
    { "-resid6581dacslope", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581DacSlope", NULL,
      "<number>", "reSIDfp 6581 cutoff DAC slope x1000 (500..2000, 1000 default = 2.63 V over the FC range; higher = steeper cutoff curve).", },
    { "-resid6581snake", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581Snake", NULL,
      "<number>", "reSIDfp 6581 snake resistor W/L scale x1000 (250..4000, 1000 default; higher = higher cutoff floor).", },
    { "-resid6581voicerange", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581VoiceRange", NULL,
      "<number>", "reSIDfp 6581 voice signal swing at the filter / mixer x1000 (500..3000, 1000 default = 1.5 V; more = harder filter drive).", },
    { "-resid6581voicedc", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581VoiceDC", NULL,
      "<number>", "reSIDfp 6581 voice DC offset in mV (-2000..2000, 0 default = 5 V base; more = filter loses more gain with several filtered voices).", },
    { "-resid6581summershift", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581SummerShift", NULL,
      "<number>", "reSIDfp 6581 filter summer op-amp working point, mV down (-1000..1000, 0 default; more = silent voices routed into the filter cost more gain).", },
    { "-resid6581dacsaturation", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581DacSaturation", NULL,
      "<0-1>", "reSIDfp 6581 waveform DAC saturation (1 default = on; 0 = off, as on a real 6581R4AR).", },
    { "-resid6581summerspread", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581SummerSpread", NULL,
      "<number>", "reSIDfp 6581 filter summer input spread x1000 (0..2000, 0 default = classic; more = more distortion with several filtered voices).", },
    { "-resid6581resonanceq", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581ResonanceQ", NULL,
      "<number>", "reSIDfp 6581 resonance Q scale x1000 (500..2000, 1000 default; at every resonance value, cutoff unchanged).", },
    { "-resid6581waveoffset", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581WaveOffset", NULL,
      "<number>", "reSIDfp 6581 waveform DAC zero level, raw DAC value (384..1792, 896 default; sets the voice DC level into the filter).", },
    { "-resid6581curvek0", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK0", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 0: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek1", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK1", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 256: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek2", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK2", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 512: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek3", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK3", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 768: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek4", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK4", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 1024: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek5", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK5", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 1280: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek6", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK6", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 1536: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek7", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK7", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 1792: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-resid6581curvek8", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581CurveK8", NULL,
      "<mV>", "reSIDfp 6581 cutoff curve shape at FC 2047: cutoff DAC offset in mV (-1000..1000, 0 default; higher = higher cutoff there).", },
    { "-residresonancestrength", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResidResonanceStrength", NULL,
      "<number>", "reSIDfp resonance strength x1000, both models (250..4000, 1000 default; 2000 = double Q).", },
    { "-resid6581opampgain", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581OpampGain", NULL,
      "<number>", "reSIDfp 6581 op-amp gain x1000 (500..2500, 1000 default; higher = more resonance, higher cutoff).", },
    { "-resid6581opampload", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581OpampLoad", NULL,
      "<number>", "reSIDfp 6581 op-amp output loading x1000 (0..8000, 0 default = off; 1000 = die estimate).", },
    { "-resid6581leaklevel", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581LeakLevel", NULL,
      "<number>", "reSIDfp 6581 oscillator leak x1000 (0..4000, 0 default = off; 1000 = the fork's leak test fit).", },
    { "-resid6581leakenv0", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581LeakEnv0", NULL,
      "<number>", "reSIDfp 6581 envelope DAC level 0 x1000, the routed envelope-0 leak (0..4000, 1000 default = classic).", },
    { "-resid6581volumediv", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581VolumeDiv", NULL,
      "<number>", "reSIDfp 6581 volume gain divisor x100 (600..1600, 1200 default = vol/12; the die gives ~980).", },
    { "-resid6581outputstage", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581OutputStage", NULL,
      "<number>", "reSIDfp 6581 output source follower k*Rext x1000 (0..10000, 0 default = none; ~1300 from the die).", },
    { "-resid6581outputbody", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidResid6581OutputBody", NULL,
      "<number>", "reSIDfp 6581 output follower body effect gamma x1000 (0..2000, 0 default = none).", },
#endif
    CMDLINE_LIST_END
};
#endif


#ifdef HAVE_HARDSID
/* FIXME: options are not documented */
static const cmdline_option_t hardsid_cmdline_options[] =
{
    { "-hardsidmain", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDMain", NULL,
      "<device>", "Set the HardSID device for the main SID output" },
    { "-hardsidright", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDRight", NULL,
      "<device>", "Set the HardSID device for the right SID output" },
    CMDLINE_LIST_END
};
#endif

#ifdef HAVE_USBSID
static const cmdline_option_t usbsid_cmdline_options[] =
{

    { "-usreadmode", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidUSBSIDReadMode", NULL,
      "<1 or 0>", "Enable USBSID-Pico read mode (disables cycled writing & digiplay)" },
    { "-usaudiomode", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidUSBSIDAudioMode", NULL,
      "<1 or 0>", "Set USBSID-Pico PCB (v1.3) audio mode to Stereo (1) or Mono (0) (default)" },
    { "-usdiffsize", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidUSBSIDDiffSize", NULL,
      "<number divisable by 8>", "Set USBSID-Pico write buffer head -> tail diff size (default: 64)" },
    { "-usbuffsize", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidUSBSIDBufferSize", NULL,
      "<number divisable by 8>", "Set USBSID-Pico write buffer size (default: 8192)" },
    CMDLINE_LIST_END
};
#endif

static cmdline_option_t stereo_cmdline_options[] =
{
    { "-sidextra", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidStereo", NULL,
      "<amount>", "amount of extra SID chips. (0..7)" },
    { "-sid2address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid2AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid3address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid3AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid4address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid4AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid5address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid5AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid6address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid6AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid7address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid7AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid8address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid8AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid9address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid9AddressStart", NULL,
      "<Base address>", NULL },
    { "-sid10address", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "Sid10AddressStart", NULL,
      "<Base address>", NULL },
    { "-sidpanning", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidPanning", (void *)1,
      NULL, "Stereo output: place each SID with its own pan (-sidpan, -sid2pan, ...)" },
    { "+sidpanning", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidPanning", (void *)0,
      NULL, "Stereo output: classic layout (SID #1 left, SID #2 right, ...)" },
    { "-sidpan", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidPan", NULL,
      "<-100..100>", "Pan of the first SID (-100: left, 0: middle, 100: right)" },
    CMDLINE_LIST_END
};

/* template for -sid2pan and up, registered once for each SID but the first */
static cmdline_option_t sid_pan_cmdline_options[] =
{
    { NULL, SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, NULL, NULL,
      "<-100..100>", "Pan of that SID (-100: left, 0: middle, 100: right)" },
    CMDLINE_LIST_END
};

/* template for -sid2profile / -sid2profiledata and up */
static cmdline_option_t sid_profile_cmdline_options[] =
{
    { NULL, SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, NULL, NULL,
      "<Name>", "Own reSIDfp 6581 chip profile of that SID (name; empty: the settings of the first SID)" },
    { NULL, SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, NULL, NULL,
      "<Values>", "Values of that SID's own chip profile: \"Resource=value;...\" (others: default)" },
    CMDLINE_LIST_END
};

static int sid_profile_cmdline_options_init(void)
{
    int chipno;
    int result;

    for (chipno = 1; chipno < SOUND_SIDS_MAX; chipno++) {
        sid_profile_cmdline_options[0].name = lib_msprintf("-sid%dprofile", chipno + 1);
        sid_profile_cmdline_options[0].resource_name = lib_msprintf("Sid%dProfile", chipno + 1);
        sid_profile_cmdline_options[1].name = lib_msprintf("-sid%dprofiledata", chipno + 1);
        sid_profile_cmdline_options[1].resource_name = lib_msprintf("Sid%dProfileData", chipno + 1);
        result = cmdline_register_options(sid_profile_cmdline_options);
        lib_free(sid_profile_cmdline_options[0].name);
        lib_free(sid_profile_cmdline_options[0].resource_name);
        lib_free(sid_profile_cmdline_options[1].name);
        lib_free(sid_profile_cmdline_options[1].resource_name);
        if (result < 0) {
            return -1;
        }
    }
    return 0;
}

static int sid_pan_cmdline_options_init(void)
{
    int chipno;
    int result;

    for (chipno = 1; chipno < SOUND_SIDS_MAX; chipno++) {
        sid_pan_cmdline_options[0].name = lib_msprintf("-sid%dpan", chipno + 1);
        sid_pan_cmdline_options[0].resource_name = lib_msprintf("Sid%dPan", chipno + 1);
        result = cmdline_register_options(sid_pan_cmdline_options);
        lib_free(sid_pan_cmdline_options[0].name);
        lib_free(sid_pan_cmdline_options[0].resource_name);
        if (result < 0) {
            return -1;
        }
    }
    return 0;
}

/* template for -sid2model and up, registered once for each SID but the first */
static cmdline_option_t sid_chip_model_cmdline_options[] =
{
    { NULL, SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, NULL, NULL,
      "<Model>", "Set the model of that SID (-1: same as the first SID, 0: 6581, 1: 8580, 2: 8580 + digi boost)" },
    CMDLINE_LIST_END
};

static int sid_chip_model_cmdline_options_init(void)
{
    int chipno;
    int result;

    for (chipno = 1; chipno < SOUND_SIDS_MAX; chipno++) {
        sid_chip_model_cmdline_options[0].name = lib_msprintf("-sid%dmodel", chipno + 1);
        sid_chip_model_cmdline_options[0].resource_name = lib_msprintf("Sid%dModel", chipno + 1);
        result = cmdline_register_options(sid_chip_model_cmdline_options);
        lib_free(sid_chip_model_cmdline_options[0].name);
        lib_free(sid_chip_model_cmdline_options[0].resource_name);
        if (result < 0) {
            return -1;
        }
    }
    return 0;
}

static const cmdline_option_t common_cmdline_options[] =
{
    { "-sidfilters", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidFilters", (void *)1,
      NULL, "Emulate SID filters" },
    { "+sidfilters", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "SidFilters", (void *)0,
      NULL, "Do not emulate SID filters" },
    CMDLINE_LIST_END
};

static char *generate_sid_address_range(int nr)
{
    char *temp1, *temp2, *temp3;

    switch (nr) {
        case 2:
            temp3 = lib_strdup("Specify base address for 2nd SID. (");
            break;
        case 3:
            temp3 = lib_strdup("Specify base address for 3rd SID. (");
            break;
        case 4:
            temp3 = lib_strdup("Specify base address for 4th SID. (");
            break;
        case 5:
            temp3 = lib_strdup("Specify base address for 5th SID. (");
            break;
        case 6:
            temp3 = lib_strdup("Specify base address for 6th SID. (");
            break;
        case 7:
            temp3 = lib_strdup("Specify base address for 7th SID. (");
            break;
        case 8:
            temp3 = lib_strdup("Specify base address for 8th SID. (");
            break;
        case 9:
            temp3 = lib_strdup("Specify base address for 9th SID. (");
            break;
        default:
        case 10:
            temp3 = lib_strdup("Specify base address for 10th SID. (");
            break;
    }

    /* $d400: shares the address with the first SID, both get the writes */
    temp1 = util_gen_hex_address_list(0xd400, 0xd500, 0x20);
    temp2 = util_concat(temp3, temp1, "/", NULL);
    lib_free(temp3);
    lib_free(temp1);
    temp3 = temp2;

    if (machine_class == VICE_MACHINE_C128) {
        temp1 = util_gen_hex_address_list(0xd700, 0xd800, 0x20);
    } else {
        temp1 = util_gen_hex_address_list(0xd500, 0xd800, 0x20);
    }

    temp2 = util_concat(temp3, temp1, "/", NULL);
    lib_free(temp3);
    lib_free(temp1);
    temp3 = temp2;

    temp1 = util_gen_hex_address_list(0xde00, 0xe000, 0x20);
    temp2 = util_concat(temp3, temp1, ")", NULL);
    lib_free(temp3);
    lib_free(temp1);

    return temp2;
}

static char *sid_return = NULL;
static char *sid_return_engine = NULL;
static char *sid_return_model = NULL;

static char *build_sid_cmdline_option(int sid_type)
{
    char *old, *new;

    if (sid_return) {
        return sid_return;
    }

    /* start building up the command-line */
    old = lib_strdup("Specify SID engine and model (");

#ifdef HAVE_FASTSID
    /* add fast sid options */
    new = util_concat(old, "0: FastSID 6581, 1: FastSID 8580", NULL);
    lib_free(old);
    old = new;
#endif

#ifdef HAVE_RESID
    /* add resid options if available */
    if (sid_type != SIDTYPE_SIDCART) {
#ifdef HAVE_FASTSID
        new = util_concat(old, ", 256: ReSID 6581, 257: ReSID 8580, 258: ReSID 8580 + digiboost", NULL);
#else
        new = util_concat(old, "256: ReSID 6581, 257: ReSID 8580, 258: ReSID 8580 + digiboost", NULL);
#endif
        lib_free(old);
        old = new;
    }

    /* add residdtv options if available */
    if (sid_type == SIDTYPE_SIDDTV) {
        new = util_concat(old, ", 260: DTVSID", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_CATWEASELMKIII
    /* add catweasel options if available */
    if (catweaselmkiii_available()) {
        new = util_concat(old, ", 512: Catweasel", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_HARDSID
    /* add hardsid options if available */
    if (hardsid_available()) {
        new = util_concat(old, ", 768: HardSID", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_PARSID
#if !defined(WINDOWS_COMPILE) || (defined(WINDOWS_COMPILE) && defined(HAVE_LIBIEEE1284))
    /* add parsid options if available */
    if (parsid_available()) {
        new = util_concat(old, ", 1024: ParSID in par port 1, 1280: ParSID in par port 2, 1536: ParSID in par port 3", NULL);
        lib_free(old);
        old = new;
    }
#endif
#endif

#ifdef HAVE_USBSID
    /* add usbsid options if available */
    if (usbsid_available()) {
        new = util_concat(old, ", 1792: USBSID-Pico", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_HARDSIDUSB
    if (sid_type == SIDTYPE_SID && hardsidusb_machine_supported()) {
        new = util_concat(old, ", 2304: HardSID USB 6581, 2305: HardSID USB 8580", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_RESIDFP
    /* add residfp options if available */
    if (sid_type != SIDTYPE_SIDCART) {
        new = util_concat(old, ", 2048: ReSIDfp 6581, 2049: ReSIDfp 8580, 2050: ReSIDfp 8580 + digiboost", NULL);
        lib_free(old);
        old = new;
    }
#endif

    /* add ending bracket */
    new = util_concat(old, ")", NULL);
    lib_free(old);

    sid_return = new;

    return sid_return;
}

static char *build_sid_engine_cmdline_option(int sid_type)
{
    char *old, *new;

    if (sid_return_engine) {
        return sid_return_engine;
    }

    /* start building up the command-line */
    old = lib_strdup("Specify SID engine (");

#ifdef HAVE_FASTSID
    /* add fast sid options */
    new = util_concat(old, "0: FastSID", NULL);
    lib_free(old);
    old = new;
#endif

#ifdef HAVE_RESID
    /* add resid options if available */
    if (sid_type != SIDTYPE_SIDCART) {
#ifdef HAVE_FASTSID
        new = util_concat(old, ", 1: ReSID", NULL);
#else
        new = util_concat(old, "1: ReSID", NULL);
#endif
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_CATWEASELMKIII
    /* add catweasel options if available */
    if (catweaselmkiii_available()) {
        new = util_concat(old, ", 2: Catweasel", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_HARDSID
    /* add hardsid options if available */
    if (hardsid_available()) {
        new = util_concat(old, ", 3: HardSID", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_PARSID
#if !defined(WINDOWS_COMPILE) || (defined(WINDOWS_COMPILE) && defined(HAVE_LIBIEEE1284))
    /* add parsid options if available */
    if (parsid_available()) {
        new = util_concat(old, ", 4: ParSID Port 1, 5: ParSID Port 2, 6: ParSID Port 3", NULL);
        lib_free(old);
        old = new;
    }
#endif
#endif

#ifdef HAVE_USBSID
    /* add usbsid options if available */
    if (usbsid_available()) {
        new = util_concat(old, ", 7: USBSID-Pico", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_HARDSIDUSB
    if (sid_type == SIDTYPE_SID && hardsidusb_machine_supported()) {
        new = util_concat(old, ", 9: HardSID USB", NULL);
        lib_free(old);
        old = new;
    }
#endif

#ifdef HAVE_RESIDFP
    /* add residfp options if available */
    if (sid_type != SIDTYPE_SIDCART) {
        new = util_concat(old, ", 8: ReSIDfp", NULL);
        lib_free(old);
        old = new;
    }
#endif

    /* add ending bracket */
    new = util_concat(old, ")", NULL);
    lib_free(old);

    sid_return_engine = new;

    return sid_return_engine;
}

static char *build_sid_model_cmdline_option(int sid_type)
{
    char *old, *new;

    if (sid_return_model) {
        return sid_return_model;
    }

    /* start building up the command-line */
    old = lib_strdup("Specify SID model (");

#if defined(HAVE_FASTSID) && !defined(HAVE_RESID) && !defined(HAVE_RESIDFP)
    /* add fast sid options */
    new = util_concat(old, "0: 6581, 1: 8580", NULL);
    lib_free(old);
    old = new;
#elif defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    /* add resid options if available */
    if (sid_type != SIDTYPE_SIDCART) {
        new = util_concat(old, "0: 6581, 1: 8580, 2: 8580 + digiboost", NULL);
        lib_free(old);
        old = new;
    }

    /* add residdtv options if available */
    if (sid_type == SIDTYPE_SIDDTV) {
        new = util_concat(old, ", 3: DTVSID", NULL);
        lib_free(old);
        old = new;
    }
#endif

    /* add ending bracket */
    new = util_concat(old, ")", NULL);
    lib_free(old);

    sid_return_model = new;

    return sid_return_model;
}

int sid_cmdline_options_init(int sid_type)
{
#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    if (sid_type == SIDTYPE_SIDDTV) {
        siddtvengine_cmdline_options[0].description = build_sid_cmdline_option(SIDTYPE_SIDDTV);
        siddtvengine_cmdline_options[1].description = build_sid_engine_cmdline_option(SIDTYPE_SIDDTV);
        siddtvengine_cmdline_options[2].description = build_sid_model_cmdline_option(SIDTYPE_SIDDTV);
        if (cmdline_register_options(siddtvengine_cmdline_options) < 0) {
            return -1;
        }
    } else {
        sidengine_cmdline_options[0].description = build_sid_cmdline_option(sid_type);
        sidengine_cmdline_options[1].description = build_sid_engine_cmdline_option(sid_type);
        sidengine_cmdline_options[2].description = build_sid_model_cmdline_option(sid_type);
        if (cmdline_register_options(sidengine_cmdline_options) < 0) {
            return -1;
        }
    }
#else
    sidengine_cmdline_options[0].description = build_sid_cmdline_option(sid_type);
    sidengine_cmdline_options[1].description = build_sid_engine_cmdline_option(sid_type);
    sidengine_cmdline_options[2].description = build_sid_model_cmdline_option(sid_type);
    if (cmdline_register_options(sidengine_cmdline_options) < 0) {
        return -1;
    }
#endif

#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    if (cmdline_register_options(resid_cmdline_options) < 0) {
        return -1;
    }
#endif

#ifdef HAVE_USBSID
    if (cmdline_register_options(usbsid_cmdline_options) < 0) {
        return -1;
    }
#endif

#ifdef HAVE_HARDSID
    if (hardsid_available()) {
        if (cmdline_register_options(hardsid_cmdline_options) < 0) {
            return -1;
        }
    }
#endif

#ifdef HAVE_HARDSIDUSB
    if (hardsidusb_cmdline_options_init() < 0) {
        return -1;
    }
#endif

    if ((machine_class != VICE_MACHINE_C64DTV) &&
        (machine_class != VICE_MACHINE_VIC20) &&
        (machine_class != VICE_MACHINE_PLUS4) &&
        (machine_class != VICE_MACHINE_PET) &&
        (machine_class != VICE_MACHINE_CBM5x0) &&
        (machine_class != VICE_MACHINE_CBM6x0)) {

        sid2_address_range = generate_sid_address_range(2);
        sid3_address_range = generate_sid_address_range(3);
        sid4_address_range = generate_sid_address_range(4);
        sid5_address_range = generate_sid_address_range(5);
        sid6_address_range = generate_sid_address_range(6);
        sid7_address_range = generate_sid_address_range(7);
        sid8_address_range = generate_sid_address_range(8);
        sid9_address_range = generate_sid_address_range(9);
        sid10_address_range = generate_sid_address_range(10);

        stereo_cmdline_options[1].description = sid2_address_range;
        stereo_cmdline_options[2].description = sid3_address_range;
        stereo_cmdline_options[3].description = sid4_address_range;
        stereo_cmdline_options[4].description = sid5_address_range;
        stereo_cmdline_options[5].description = sid6_address_range;
        stereo_cmdline_options[6].description = sid7_address_range;
        stereo_cmdline_options[7].description = sid8_address_range;
        stereo_cmdline_options[8].description = sid9_address_range;
        stereo_cmdline_options[9].description = sid10_address_range;

        if (cmdline_register_options(stereo_cmdline_options) < 0) {
            return -1;
        }
        if (sid_chip_model_cmdline_options_init() < 0) {
            return -1;
        }
        if (sid_pan_cmdline_options_init() < 0) {
            return -1;
        }
        if (sid_profile_cmdline_options_init() < 0) {
            return -1;
        }
    }
    return cmdline_register_options(common_cmdline_options);
}

void sid_cmdline_options_shutdown(void)
{
#ifdef HAVE_HARDSIDUSB
    hardsidusb_resources_shutdown();
#endif
    /* sidengine_cmdline_options[0].description */
    if (sid_return) {
        lib_free(sid_return);
        sid_return = NULL;
    }
    /* sidengine_cmdline_options[1].description */
    if (sid_return_engine) {
        lib_free(sid_return_engine);
        sid_return_engine = NULL;
    }
    /* sidengine_cmdline_options[2].description */
    if (sid_return_model) {
        lib_free(sid_return_model);
        sid_return_model = NULL;
    }
    if (sid2_address_range) {
        lib_free(sid2_address_range);
        sid2_address_range = NULL;
    }
    if (sid3_address_range) {
        lib_free(sid3_address_range);
        sid3_address_range = NULL;
    }
    if (sid4_address_range) {
        lib_free(sid4_address_range);
        sid4_address_range = NULL;
    }
    if (sid5_address_range) {
        lib_free(sid5_address_range);
        sid5_address_range = NULL;
    }
    if (sid6_address_range) {
        lib_free(sid6_address_range);
        sid6_address_range = NULL;
    }
    if (sid7_address_range) {
        lib_free(sid7_address_range);
        sid7_address_range = NULL;
    }
    if (sid8_address_range) {
        lib_free(sid8_address_range);
        sid8_address_range = NULL;
    }
    if (sid9_address_range) {
        lib_free(sid9_address_range);
        sid9_address_range = NULL;
    }
    if (sid10_address_range) {
        lib_free(sid10_address_range);
        sid10_address_range = NULL;
    }
}
