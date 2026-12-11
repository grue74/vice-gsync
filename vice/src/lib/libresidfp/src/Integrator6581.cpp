/*
 * This file is part of libsidplayfp, a SID player engine.
 *
 * Copyright 2014 Leandro Nini <drfiemost@users.sourceforge.net>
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

#include "Integrator6581.h"

#include <cstdint>

#include <cmath>

namespace reSIDfp
{

int32_t Integrator6581::solve(int32_t vi) const
{
    // Make sure Vgst>0 so we're not in subthreshold mode
    assert(vx < nVddt);

    // Check that transistor is actually in triode mode
    // Vds < Vgs - Vth
    assert(vi < nVddt);

    if (nVthOffset != 0 || slopeMilli != 1000)
        return solveVth(vi);

    // "Snake" voltages for triode mode calculation.
    const uint32_t Vgst = nVddt - vx;
    const uint32_t Vgdt = nVddt - vi;

    const uint32_t Vgst_2 = Vgst * Vgst;
    const uint32_t Vgdt_2 = Vgdt * Vgdt;

    // "Snake" current, scaled by (1/m)*2^13*m*2^16*m*2^16*2^-15 = m*2^30.
    // The current factor is taken with 6 more bits (2^19, then >> 6): at
    // 2^13 it is only ~19 and truncated to an integer, so the snake current
    // (and with it FilterRange and the snake scale) moved in ~5 % steps.
    // 2^19 keeps it below 65536 (uint16) even at uCox 40, 330 pF caps and
    // snake x10 (~29000); the product needs 64 bits (~2^32).
    const int64_t n_I_snake64 = static_cast<int64_t>(fmc.getNormalizedCurrentFactor<19>(wlSnake))
        * (static_cast<int32_t>(Vgst_2 - Vgdt_2) >> 15);
    const int32_t n_I_snake = static_cast<int32_t>(n_I_snake64 >> 6);

    // VCR gate voltage.       // Scaled by m*2^16
    // Vg = Vddt - sqrt(((Vddt - Vw)^2 + Vgdt^2)/2)
    const int32_t nVg = static_cast<int32_t>(fmc.getVcr_nVg((nVddt_Vw_2 + (Vgdt_2 >> 1)) >> 16));
#ifdef SLOPE_FACTOR
    const double nVp = static_cast<double>(nVg - nVt) / n; // Pinch-off voltage
    const int32_t kVgt = static_cast<int32_t>(nVp + 0.5) - nVmin;
#else
    const int32_t kVgt = (nVg - nVt) - nVmin;
#endif

    // VCR voltages for EKV model table lookup.
    const int32_t kVgt_Vs = (kVgt - vx) - INT16_MIN;
    assert((kVgt_Vs >= 0) && (kVgt_Vs <= UINT16_MAX));
    const int32_t kVgt_Vd = (kVgt - vi) - INT16_MIN;
    assert((kVgt_Vd >= 0) && (kVgt_Vd <= UINT16_MAX));

    // VCR current, scaled by m*2^15*2^15 = m*2^30
    const uint32_t If = static_cast<uint32_t>(fmc.getVcr_n_Ids_term(kVgt_Vs)) << 15;
    const uint32_t Ir = static_cast<uint32_t>(fmc.getVcr_n_Ids_term(kVgt_Vd)) << 15;
#ifdef SLOPE_FACTOR
    const double iVcr = static_cast<double>(If - Ir);
    const int32_t n_I_vcr = static_cast<int32_t>(iVcr * n);
#else
    const int32_t n_I_vcr = If - Ir;
#endif

#ifdef SLOPE_FACTOR
    // estimate new slope factor based on gate voltage
    constexpr double gamma = 1.0;   // body effect factor
    constexpr double phi = 0.8;     // bulk Fermi potential
    const double Vp = nVp / fmc.getN16();
    n = 1. + (gamma / (2. * std::sqrt(Vp + phi + 4. * fmc.getUt())));
    assert((n > 1.2) && (n < 1.8));
#endif

    // Change in capacitor charge.
    lastI = n_I_snake + n_I_vcr;
    vc += charge(n_I_snake + n_I_vcr);

    // vx = g(vc)
    const int32_t tmp = (vc >> 15) - INT16_MIN;
    assert(tmp <= UINT16_MAX);
    vx = fmc.getOpampRev(tmp);

    // Return vo.
    return vx - (vc >> 14);
}

/*
 * solve() with a threshold voltage offset. nVddt / nVt are moved by the
 * offset; nVddt may be above the 16 bit scale (lower Vth), so the snake is
 * computed in 64 bits and the VCR gate voltage with the exact formula
 * (the table holds it for the nominal Vddt only). Table indices are
 * clamped. SLOPE_FACTOR is not supported here.
 */
int32_t Integrator6581::solveVth(int32_t vi) const
{
    const int64_t Vddt = nVddtShifted;
    const int64_t Vgst = Vddt > vx ? Vddt - vx : 0;
    const int64_t Vgdt = Vddt > vi ? Vddt - vi : 0;
    const int64_t Vgst_2 = Vgst * Vgst;
    const int64_t Vgdt_2 = Vgdt * Vgdt;

    const int64_t n_I_snake64 = static_cast<int64_t>(fmc.getNormalizedCurrentFactor<19>(wlSnake))
        * ((Vgst_2 - Vgdt_2) >> 15);
    const int32_t n_I_snake = static_cast<int32_t>(n_I_snake64 >> 6);

    if (gateVw != lastVw || gateVddt != Vddt)
    {
        gateGen++;
        gateVw = lastVw;
        gateVddt = static_cast<int32_t>(Vddt);
    }
    // key: generation (>= 1) above Vgdt (< 2^32), never 0 = an empty slot
    const int64_t gateKey = (gateGen << 32) | static_cast<int64_t>(static_cast<uint32_t>(Vgdt));
    GateMemo& memo = gateMemo[static_cast<uint32_t>(Vgdt) & (GATE_MEMO_SIZE - 1)];
    int32_t nVgEff;
    if (memo.key == gateKey)
    {
        nVgEff = memo.nVgEff;
    }
    else
    {
        // VCR gate voltage, exact: Vg = Vddt - sqrt(((Vddt - Vw)^2 + Vgdt^2)/2)
        const double dVw = static_cast<double>(Vddt - lastVw);
        const double nVgd = static_cast<double>(Vddt)
            - std::sqrt((dVw * dVw + static_cast<double>(Vgdt_2)) * 0.5);
        const int32_t nVg = static_cast<int32_t>(nVgd + 0.5);
        // EKV slope factor n on the gate's MOVEMENT only (slopeMilli = n x
        // 1000): the gate follows the signal through its bias circuit (Vgdt),
        // and with n > 1 that tracking moves the channel 1/n as much. Around the
        // rest point (vi at the op-amp working point) the gate drive is the
        // classic one, so the cutoff calibration stays; louder signals open the
        // VCR more (a real 6581's resonance peak rises ~2.4x from sustain 3 to
        // 15, the classic model's ~1.75x).
        nVgEff = nVg;
        if (slopeMilli != 1000)
        {
            const double qVgdt = static_cast<double>(Vddt - nVrest);
            const double nVgq = static_cast<double>(Vddt)
                - std::sqrt((dVw * dVw + qVgdt * qVgdt) * 0.5);
            nVgEff = static_cast<int32_t>(nVgq + (nVgd - nVgq) * 1000. / slopeMilli + 0.5);
        }
        memo.key = gateKey;
        memo.nVgEff = nVgEff;
    }
    const int32_t kVgt = (nVgEff - nVtShifted) - nVmin;

    int32_t kVgt_Vs = (kVgt - vx) - INT16_MIN;
    int32_t kVgt_Vd = (kVgt - vi) - INT16_MIN;
    if (kVgt_Vs < 0) kVgt_Vs = 0; else if (kVgt_Vs > UINT16_MAX) kVgt_Vs = UINT16_MAX;
    if (kVgt_Vd < 0) kVgt_Vd = 0; else if (kVgt_Vd > UINT16_MAX) kVgt_Vd = UINT16_MAX;

    const uint32_t If = static_cast<uint32_t>(fmc.getVcr_n_Ids_term(kVgt_Vs)) << 15;
    const uint32_t Ir = static_cast<uint32_t>(fmc.getVcr_n_Ids_term(kVgt_Vd)) << 15;
    const int32_t n_I_vcr = If - Ir;

    lastI = n_I_snake + n_I_vcr;
    vc += charge(n_I_snake + n_I_vcr);

    int32_t tmp = (vc >> 15) - INT16_MIN;
    if (tmp < 0) tmp = 0; else if (tmp > UINT16_MAX) tmp = UINT16_MAX;
    vx = fmc.getOpampRev(tmp);

    return vx - (vc >> 14);
}

} // namespace reSIDfp
