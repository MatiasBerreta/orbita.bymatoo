#pragma once

// Salida y monitoreo (sin JUCE, sin allocations en process()):
//  - Dither TPDF a 16 o 24 bit, con noise shaping opcional de 2º orden (1 - z^-1)^2:
//    el ruido se corre a los agudos, donde el oído es menos sensible.
//  - Monitoreo (solo para escuchar, NUNCA para exportar): modo (mono, mid, side, L, R),
//    solo de banda, simulador de sistemas de reproducción y códec simulado.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "EqEngine.h"
#include "Saturation.h"   // Svf2, LR4

namespace orbita
{
class Dither
{
public:
    void reset() { e1 = { 0.0, 0.0 }; e2 = { 0.0, 0.0 }; }

    // bits = 0 (apagado), 16 o 24
    void process (float* const* ch, int numCh, int n, int bits, bool shaping)
    {
        if (bits <= 0) return;
        const double lsb = 1.0 / (double) (1u << (bits - 1));
        for (int c = 0; c < std::min (numCh, 2); ++c)
        {
            float* x = ch[c];
            for (int i = 0; i < n; ++i)
            {
                const double v = shaping ? x[i] - 2.0 * e1[(size_t) c] + e2[(size_t) c] : (double) x[i];
                const double d = (rand01() - rand01()) * lsb;   // TPDF de ±1 LSB
                double q = std::round ((v + d) / lsb) * lsb;
                q = std::clamp (q, -1.0, 1.0 - lsb);
                e2[(size_t) c] = e1[(size_t) c];
                e1[(size_t) c] = q - v;
                x[i] = (float) q;
            }
        }
    }

private:
    double rand01()
    {
        state ^= state << 13; state ^= state >> 7; state ^= state << 17;
        return (double) (state >> 11) * (1.0 / 9007199254740992.0);
    }
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    std::array<double, 2> e1 { 0.0, 0.0 }, e2 { 0.0, 0.0 };
};

//==============================================================================
class Monitor
{
public:
    enum Mode { stereo = 0, mono, mid, side, left, right };
    enum Solo { all = 0, lows, mids, highs };
    enum Sim { none = 0, club, car, phone, laptop, earbuds };
    enum Codec { noCodec = 0, mp3, aac };

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& c : ch) { c.x1.set (120.0, sr); c.x2.set (4000.0, sr); }
        lastSim = lastCodec = -1;
        reset();
    }

    void reset()
    {
        for (auto& c : ch)
        {
            c.x1.reset(); c.x2.reset();
            for (auto& f : c.eq) f.reset();
            for (auto& f : c.hp) f.reset();
            for (auto& f : c.lp) f.reset();
            for (auto& f : c.codecLp) f.reset();
        }
        sideHf.reset();
    }

    bool isActive (int mode, int solo, int sim, int codec) const { return mode != stereo || solo != all || sim != none || codec != noCodec; }

    void process (float* l, float* r, int n, int mode, int solo, int sim, int codec)
    {
        configure (sim, codec);
        for (int i = 0; i < n; ++i)
        {
            double L = l[i], R = r[i];

            // códec simulado: corte de agudos y side de agudos reducido (joint stereo)
            if (codec != noCodec)
            {
                if (codec == mp3)
                {
                    const double m = 0.5 * (L + R);
                    double s = 0.5 * (L - R);
                    double lo, hi;
                    sideHf.tick (s, lo, hi);
                    s = lo + 0.35 * hi;
                    L = m + s; R = m - s;
                }
                for (auto& f : ch[0].codecLp) L = f.lp (L);
                for (auto& f : ch[1].codecLp) R = f.lp (R);
            }

            // simulador: algunos sistemas son mono
            if (sim == phone) { const double m = 0.5 * (L + R); L = R = m; }
            if (sim != none)
            {
                L = filterSim (ch[0], L);
                R = filterSim (ch[1], R);
            }

            // solo de banda (crossover Linkwitz-Riley)
            if (solo != all)
            {
                L = band (ch[0], L, solo);
                R = band (ch[1], R, solo);
            }

            switch (mode)
            {
                case mono:  { const double m = 0.5 * (L + R); L = R = m; break; }
                case mid:   { const double m = 0.5 * (L + R); L = R = m; break; }
                case side:  { const double s = 0.5 * (L - R); L = s; R = -s; break; }
                case left:  R = L; break;
                case right: L = R; break;
                default: break;
            }
            l[i] = (float) L;
            r[i] = (float) R;
        }
    }

private:
    struct Chan
    {
        LR4 x1, x2;
        std::array<SvfBand, 3> eq;
        std::array<Svf2, 2> hp, lp;
        std::array<Svf2, 2> codecLp;
        int numEq = 0, numHp = 0, numLp = 0;
    };

    double band (Chan& c, double x, int solo)
    {
        double low, rest, mid, high;
        c.x1.split (x, low, rest);
        c.x2.split (rest, mid, high);
        return solo == lows ? low : (solo == mids ? mid : high);
    }

    static double filterSim (Chan& c, double x)
    {
        for (int i = 0; i < c.numHp; ++i) x = c.hp[(size_t) i].hp (x);
        for (int i = 0; i < c.numLp; ++i) x = c.lp[(size_t) i].lp (x);
        for (int i = 0; i < c.numEq; ++i) x = c.eq[(size_t) i].process (x);
        return x;
    }

    void configure (int sim, int codec)
    {
        if (codec != lastCodec)
        {
            lastCodec = codec;
            const double fc = codec == mp3 ? 16000.0 : 19000.0;
            for (auto& c : ch) for (auto& f : c.codecLp) f.set (fc, 0.70710678, sr);
            sideHf.set (11000.0, 0.70710678, sr);
        }
        if (sim == lastSim) return;
        lastSim = sim;
        struct Eq { BandType t; double f, g, q; };
        auto setup = [&] (double hpF, int hpN, double lpF, int lpN, std::initializer_list<Eq> eqs)
        {
            for (auto& c : ch)
            {
                c.numHp = hpN; c.numLp = lpN; c.numEq = (int) eqs.size();
                for (auto& f : c.hp) f.set (hpF, 0.70710678, sr);
                for (auto& f : c.lp) f.set (lpF, 0.70710678, sr);
                int k = 0;
                for (auto& e : eqs) c.eq[(size_t) k++].set (e.t, e.f, e.g, e.q, sr);
            }
        };
        switch (sim)
        {
            case club:    setup (30.0, 2, 16000.0, 1, { { BandType::lowShelf, 70.0, 4.0, 0.7 }, { BandType::highShelf, 9000.0, -2.0, 0.7 } }); break;
            case car:     setup (35.0, 1, 15000.0, 1, { { BandType::lowShelf, 90.0, 4.0, 0.7 }, { BandType::bell, 300.0, -2.0, 1.0 }, { BandType::bell, 3000.0, 1.5, 1.0 } }); break;
            case phone:   setup (450.0, 2, 9000.0, 2, { { BandType::bell, 2500.0, 4.0, 0.8 } }); break;
            case laptop:  setup (220.0, 2, 14000.0, 1, { { BandType::bell, 3000.0, 3.0, 0.9 } }); break;
            case earbuds: setup (60.0, 1, 18000.0, 1, { { BandType::highShelf, 6000.0, 3.0, 0.7 }, { BandType::lowShelf, 100.0, 2.0, 0.7 } }); break;
            default:      setup (20.0, 0, 20000.0, 0, {}); break;
        }
    }

    double sr = 48000.0;
    std::array<Chan, 2> ch;
    Svf2 sideHf;
    int lastSim = -1, lastCodec = -1;
};
} // namespace orbita
