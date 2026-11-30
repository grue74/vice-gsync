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

    /// Vddt in the normalized voltage scale (for the spread correction).
    double nVddt = 0.;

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

    inline int32_t getNormalizedVoice(float v, uint8_t env) const
    {
        return m_fmc.getNormalizedVoice(v, env);
    }

    virtual int32_t getNormalizedMixerVoice(float v, uint8_t env) const = 0;

    /// summer table index with the input spread taken into account
    int32_t spreadSummerIndex(const int32_t* in, int n, int32_t sum) const;

public:
    /**
     * Summer spread strength, see summerSpread (0 = off).
     */
    void setSummerSpread(double strength)
    {
        summerSpread = strength < 0. ? 0. : (strength > 4. ? 4. : strength);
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
    Vbp = m_hpIntegrator.solve(Vhp);
    Vlp = m_bpIntegrator.solve(Vbp);

    int32_t Vfilt = 0;
    if (lp) Vfilt += Vlp;
    if (bp) Vfilt += Vbp;
    if (hp) Vfilt += Vhp;

    // Voltage summer for mixer input
    int32_t Vmix = 0;
    Vmix += filt1 ? 0 : getNormalizedMixerVoice(wav1, env1);
    Vmix += filt2 ? 0 : getNormalizedMixerVoice(wav2, env2);
    // Voice 3 is silenced by voice3off if it is not routed through the filter
    Vmix += (filt3 || voice3off) ? 0 : getNormalizedMixerVoice(wav3, env3);
    Vmix += filtE ? 0 : getNormalizedMixerVoice(extin, 0);
    Vmix += Vfilt;

    return currentVolume[currentMixer[Vmix]];
}

} // namespace reSIDfp

#endif

#endif
