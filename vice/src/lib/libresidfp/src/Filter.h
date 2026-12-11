/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2011-2026 Leandro Nini <drfiemost@users.sourceforge.net>
 * Copyright 2007-2010 Antti Lankila
 * Copyright 2004 Dag Lem <resid@nimrod.no>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#ifndef FILTER_H
#define FILTER_H

#include "FilterModelConfig.h"
#include "Integrator.h"
#include "Voice.h"

#include "siddefs-fp.h"

#include <cmath>

namespace reSIDfp
{

/**
 * SID filter base class
 */
class Filter
{
    friend class State;

private:
    uint16_t* mixer;
    uint16_t* summer;
    uint16_t* resonance;
    uint16_t* volume;

    const FilterModelConfig& m_fmc;

    const Integrator& m_hpIntegrator;

    const Integrator& m_bpIntegrator;

    /// Current filter/voice mixer setting.
    uint16_t* currentMixer = nullptr;

    /// Filter input summer setting.
    uint16_t* currentSummer = nullptr;

    /// Filter resonance value.
    uint16_t* currentResonance = nullptr;

    /// Current volume amplifier setting.
    uint16_t* currentVolume = nullptr;

    /// Filter highpass state.
    int32_t Vhp = 0;

    /// Filter bandpass state.
    int32_t Vbp = 0;

    /// Filter lowpass state.
    int32_t Vlp = 0;

    /// Filter external input.
    float extin = 0;

    /// Filter cutoff frequency.
    uint16_t fc = 0;

    /// Routing to filter or outside filter
    //@{
    bool filt1 = false;
    bool filt2 = false;
    bool filt3 = false;
    bool filtE = false;
    //@}

    /// Switch voice 3 off.
    bool voice3off = false;

    /**
     * Summer spread strength (0 = off, the classic model; 1 = full).
     * The summer table treats all its input transistors as one, fed the
     * average input. Each transistor really conducts ~ (Vddt - v_k)^2, and
     * sum (b - v_k)^2 = n (b - avg)^2 + sum (v_k - avg)^2: the spread of
     * the inputs is missing, the more so the more voices are filtered.
     */
    double summerSpread = 0.;

    /**
     * Mixer spread strength (0 = off): the same correction for the audio
     * mixer, whose table also treats its "on" inputs (unrouted voices and
     * the selected filter outputs) as one transistor. Real chips mix
     * several filter modes quieter than the plain sum (fork test program
     * 18, 2026-12-08). nMixIn = the mixer's input count.
     */
    double mixerSpread = 0.;
    int nMixIn = 0;

    /// op-amp output loading (6581): strength (0 = off) and the tables
    float opampLoad = 0.f;
    const float* loadInvHead = nullptr;
    const float* loadGain = nullptr;
    const double* loadK = nullptr;

    /// move an op-amp output by the current flowing into it (raw integrator
    /// units, + = into the output) through its closed-loop output resistance
    inline int32_t loaded(int32_t v, int32_t iIn, float beta) const
    {
        const int idx = v < 0 ? 0 : (v > 65535 ? 65535 : v);
        const float k = opampLoad * static_cast<float>(*loadK);
        const float dv = k * static_cast<float>(iIn) * loadInvHead[idx]
            / (1.f + loadGain[idx] * beta);
        int32_t r = v + static_cast<int32_t>(dv);
        return r < 0 ? 0 : (r > 65535 ? 65535 : r);
    }

    /// Vddt in the normalized voltage scale (for the spread correction).
    double nVddt = 0.;

    /**
     * Oscillator leak (6581; leak test v2 of the fork's filter test, 2026-12-04/05).
     * A running oscillator leaks into the output whatever its envelope, its
     * routing, 3off or the filter mode: one path into the mixer sum (through
     * the volume), one added after the volume with the opposite sign; they
     * cancel near volume 3. Both carry the sum of the voices' waveform DAC
     * outputs, high-passed at ~5 Hz (a stopped oscillator leaks no DC: no
     * volume-register "digi" from the leak), each voice weighted by its
     * waveform. A voice routed into the filter leaks x (1 - routed * its own
     * envelope / 255) x a factor for the number of routed voices (leakCount:
     * 1, 0.5, 0.16 - leak tests v3/v4, 2026-12-05: a second routed voice
     * lowers the others' leak whether it plays, sits at envelope 0 or is
     * stopped). 0 = off.
     */
    double leakThru = 0., leakPast = 0.;
    float leakTri = 1.f, leakPulse = 1.f, leakNoise = 1.f, leakRouted = 0.f;
    float leakCount[4] = {1.f, 1.f, 0.5f, 0.16f};   // by the number of routed voices
    bool leakOn = false;
    double leakK = 0.;              // mixer units per waveform DAC unit (lazy)
    float leakLp[3] = {0.f, 0.f, 0.f};

    /// Highpass, bandpass, and lowpass filter modes.
    //@{
    bool hp = false;
    bool bp = false;
    bool lp = false;
    //@}

private:
    /// Current volume.
    uint8_t vol = 0;

    /// Filter enabled.
    bool enabled = true;

    /// Selects which inputs to route through filter.
    uint8_t filt = 0;

protected:
    /**
     * Update filter cutoff frequency.
     */
    virtual void updateCenterFrequency() = 0;

    /**
     * Update filter resonance.
     *
     * @param res the new resonance value
     */
    void updateResonance(uint8_t res) { currentResonance = resonance + (res * (1<<16)); }

    /// summer table for a number of filtered inputs, resonance table (for estimates)
    const uint16_t* getSummerTable(int inputs) const;
    const uint16_t* getResonanceTable(int res) const { return resonance + (res * (1<<16)); }

    /**
     * Mixing configuration modified (offsets change)
     */
    void updateMixing();

    /**
     * Get the filter cutoff register value
     */
    inline unsigned int getFC() const { return static_cast<unsigned int>(fc); }

    virtual void restartIntegrators() = 0;

    inline int32_t getNormalizedMixerVoiceDC(float v, uint8_t env) const
    {
        return m_fmc.getNormalizedMixerVoiceDC(v, env);
    }

    inline int32_t getNormalizedVoice(float v, uint8_t env) const
    {
        return m_fmc.getNormalizedVoice(v, env);
    }

    virtual int32_t getNormalizedMixerVoice(float v, uint8_t env) const = 0;

    /// summer table index with the input spread taken into account
    int32_t spreadSummerIndex(const int32_t* in, int n, int32_t sum) const;
    int32_t spreadIndex(const int32_t* in, int n, int32_t sum, double strength) const;

public:
    /**
     * Summer spread strength, see summerSpread (0 = off).
     */
    /// op-amp output loading strength (1 = die estimate, 0 = off) and the
    /// 6581 config's tables
    /**
     * Oscillator leak: thru / past = the two paths' strengths (0 = off),
     * tri / pulse / noise = those waveforms' weight against the sawtooth,
     * routed = a routed voice's reduction per full envelope of its own.
     */
    void setLeak(double thru, double past, float tri, float pulse, float noise, float routed)
    {
        leakThru = thru;
        leakPast = past;
        leakTri = tri;
        leakPulse = pulse;
        leakNoise = noise;
        leakRouted = routed;
        leakOn = thru != 0. || past != 0.;
        leakK = 0.;     // the envelope DAC may have changed
    }

    void setOpampLoad(double strength, const float* invHead, const float* gain, const double* k)
    {
        loadInvHead = invHead;
        loadGain = gain;
        loadK = k;
        opampLoad = static_cast<float>(strength < 0. ? 0. : (strength > 8. ? 8. : strength));
    }

    void setSummerSpread(double strength)
    {
        summerSpread = strength < 0. ? 0. : (strength > 4. ? 4. : strength);
        nVddt = m_fmc.getNormalizedVddt();
    }

    void setMixerSpread(double strength)
    {
        mixerSpread = strength < 0. ? 0. : (strength > 4. ? 4. : strength);
        nVddt = m_fmc.getNormalizedVddt();
    }

    Filter(const FilterModelConfig& fmc,
           const Integrator& hpIntegrator,
           const Integrator& bpIntegrator);

    virtual ~Filter() = default;

    /**
     * Set the two external filter capacitors relative to their nominal
     * value (1.0 = nominal; 1.1 = 10 % larger).
     *
     * @param c1 CAP1A/B, on the integrator producing the lowpass output
     * @param c2 CAP2A/B, on the integrator producing the bandpass output
     */
    virtual void setCapacitors(double c1, double c2) = 0;

    /**
     * SID clocking - 1 cycle
     *
     * @param voice1 voice 1 in
     * @param voice2 voice 2 in
     * @param voice3 voice 3 in
     * @return filtered output, unsigned 16 bit
     */
    uint16_t clock(Voice& voice1, Voice& voice2, Voice& voice3);

    /**
     * Enable filter.
     *
     * @param enable
     */
    void enable(bool enable);

    /**
     * SID reset.
     */
    void reset();

    /**
     * Write Frequency Cutoff Low register.
     *
     * @param fc_lo Frequency Cutoff Low-Byte
     */
    void writeFC_LO(uint8_t fc_lo);

    /**
     * Write Frequency Cutoff High register.
     *
     * @param fc_hi Frequency Cutoff High-Byte
     */
    void writeFC_HI(uint8_t fc_hi);

    /**
     * Write Resonance/Filter register.
     *
     * @param res_filt Resonance/Filter
     */
    void writeRES_FILT(uint8_t res_filt);

    /**
     * Write filter Mode/Volume register.
     *
     * @param mode_vol Filter Mode/Volume
     */
    void writeMODE_VOL(uint8_t mode_vol);

    /**
     * Apply a signal to EXT-IN
     *
     * @param input a signed 16 bit sample
     */
    void input(int16_t input) { extin = input/65535.f; }

    void restart() { restartIntegrators(); Vhp = 0; Vlp = 0; Vbp = 0; }
};

} // namespace reSIDfp

#if RESIDFP_INLINING || defined(FILTER_CPP)

namespace reSIDfp
{

RESIDFP_INLINE
uint16_t Filter::clock(Voice& voice1, Voice& voice2, Voice& voice3)
{
    // Waveform outputs
    const float wav1 = voice1.output();
    const float wav2 = voice2.output();
    const float wav3 = voice3.output();

    // Envelope outputs
    const uint8_t env1 = voice1.envelope()->output();
    const uint8_t env2 = voice2.envelope()->output();
    const uint8_t env3 = voice3.envelope()->output();

    // Voltage summer for filter input
    const int32_t vin1 = filt1 ? getNormalizedVoice(wav1, env1) : 0;
    const int32_t vin2 = filt2 ? getNormalizedVoice(wav2, env2) : 0;
    const int32_t vin3 = filt3 ? getNormalizedVoice(wav3, env3) : 0;
    const int32_t vinE = filtE ? getNormalizedVoice(extin, 0) : 0;
    const int32_t vres = currentResonance[Vbp];
    int32_t Vsum = vin1 + vin2 + vin3 + vinE + Vlp + vres;

    if (unlikely(summerSpread > 0.))
    {
        int32_t in[6];
        int n = 0;
        if (filt1) in[n++] = vin1;
        if (filt2) in[n++] = vin2;
        if (filt3) in[n++] = vin3;
        if (filtE) in[n++] = vinE;
        in[n++] = Vlp;
        in[n++] = vres;
        Vsum = spreadSummerIndex(in, n, Vsum);
    }

    // Filter
    Vhp = currentSummer[Vsum];
    if (unlikely(opampLoad > 0.f))
    {
        // summer output sources the HP->BP integrator's current; feedback
        // fraction 1/(1 + inputs) (all summer "resistors" about equal)
        const int nin = 2 + filt1 + filt2 + filt3 + filtE;
        Vhp = loaded(Vhp, -m_hpIntegrator.getLastCurrent(), 1.f / (1 + nin));
        Vbp = m_hpIntegrator.solve(Vhp);
        // BP op-amp: sinks its own capacitor current, sources the next VCR's
        Vbp = loaded(Vbp, m_hpIntegrator.getLastCurrent() - m_bpIntegrator.getLastCurrent(), 1.f);
        Vlp = m_bpIntegrator.solve(Vbp);
        Vlp = loaded(Vlp, m_bpIntegrator.getLastCurrent(), 1.f);
    }
    else
    {
        Vbp = m_hpIntegrator.solve(Vhp);
        Vlp = m_bpIntegrator.solve(Vbp);
    }

    int32_t Vfilt = 0;
    if (lp) Vfilt += Vlp;
    if (bp) Vfilt += Vbp;
    if (hp) Vfilt += Vhp;

    // Voltage summer for mixer input
    // each voice's mixer level once (the mixer spread needs them again)
    const int32_t vmix1 = filt1 ? 0 : getNormalizedMixerVoice(wav1, env1);
    const int32_t vmix2 = filt2 ? 0 : getNormalizedMixerVoice(wav2, env2);
    // Voice 3 is silenced by voice3off if it is not routed through the filter
    const int32_t vmix3 = (filt3 || voice3off) ? 0 : getNormalizedMixerVoice(wav3, env3);
    const int32_t vmixE = filtE ? 0 : getNormalizedMixerVoice(extin, 0);
    int32_t Vmix = vmix1 + vmix2 + vmix3 + vmixE + Vfilt;

    if (unlikely(mixerSpread > 0.) && nMixIn > 1)
    {
        int32_t in[7];
        int n = 0;
        if (!filt1) in[n++] = vmix1;
        if (!filt2) in[n++] = vmix2;
        if (!(filt3 || voice3off)) in[n++] = vmix3;
        if (!filtE) in[n++] = vmixE;
        if (lp) in[n++] = Vlp;
        if (bp) in[n++] = Vbp;
        if (hp) in[n++] = Vhp;
        Vmix = spreadIndex(in, n, Vmix, mixerSpread);
    }

    if (unlikely(leakOn))
    {
        // mixer units per waveform DAC unit at full envelope: a leak of 1
        // is the voice itself at full level
        if (leakK == 0.)
            leakK = (getNormalizedMixerVoice(voice1.envFull(), 255)
                - getNormalizedMixerVoice(-voice1.envFull(), 255)) / 2.;
        Voice* const vv[3] = { &voice1, &voice2, &voice3 };
        const bool routed[3] = { filt1, filt2, filt3 };
        const float cn = leakCount[(filt1 ? 1 : 0) + (filt2 ? 1 : 0) + (filt3 ? 1 : 0)];
        float s = 0.f;
        for (int i = 0; i < 3; i++)
        {
            const float w = vv[i]->wavOut();
            leakLp[i] += (w - leakLp[i]) * 3.2e-5f;   // ~5 Hz at 1 MHz
            const uint8_t wf = vv[i]->wave()->getWaveform();
            const float g = wf == 1 ? leakTri : (wf == 4 ? leakPulse : (wf == 8 ? leakNoise : 1.f));
            float rf = 1.f;
            if (routed[i])
            {
                rf = 1.f - leakRouted * static_cast<float>(vv[i]->envelope()->output()) / 255.f;
                rf = (rf < 0.f ? 0.f : rf) * cn;
            }
            s += rf * g * (w - leakLp[i]);
        }
        Vmix += static_cast<int32_t>(std::lround(leakThru * leakK * s));
        const int32_t out = currentVolume[currentMixer[Vmix]]
            + static_cast<int32_t>(std::lround(leakPast * leakK * s));
        return static_cast<uint16_t>(out < 0 ? 0 : (out > 65535 ? 65535 : out));
    }

    return currentVolume[currentMixer[Vmix]];
}

} // namespace reSIDfp

#endif

#endif
