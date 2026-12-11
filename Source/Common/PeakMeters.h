#pragma once

// Sample peak, true peak (sobremuestreo x4, ITU-R BS.1770-4 anexo 2) y correlación de fase.

#include <array>
#include <atomic>
#include <cmath>

namespace orbita
{
inline float gainToDb (float g, float floorDb = -100.0f)
{
    return g > 0.0f ? std::fmax (floorDb, 20.0f * std::log10 (g)) : floorDb;
}

//==============================================================================
class TruePeakMeter
{
public:
    static constexpr int kPhases = 4;
    static constexpr int kTapsPerPhase = 16;

    TruePeakMeter() { design(); }

    void reset()
    {
        for (auto& h : history) h.fill (0.0f);
        pos = 0;
        for (auto& p : truePeak) p.store (0.0f);
        for (auto& p : samplePeak) p.store (0.0f);
    }

    void process (const float* const* channels, int numChannels, int numSamples)
    {
        numChannels = numChannels > 2 ? 2 : numChannels;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto& h = history[(size_t) ch];
            int p = pos;
            float tp = truePeak[(size_t) ch].load(), sp = samplePeak[(size_t) ch].load();

            for (int i = 0; i < numSamples; ++i)
            {
                const float x = channels[ch][i];
                sp = std::fmax (sp, std::fabs (x));

                p = (p + 1) % kTapsPerPhase;
                h[(size_t) p] = x;

                for (int ph = 0; ph < kPhases; ++ph)
                {
                    float y = 0.0f;
                    for (int j = 0; j < kTapsPerPhase; ++j)
                        y += coeffs[(size_t) ph][(size_t) j] * h[(size_t) ((p - j + kTapsPerPhase) % kTapsPerPhase)];
                    tp = std::fmax (tp, std::fabs (y));
                }
            }
            truePeak[(size_t) ch].store (std::fmax (tp, sp));
            samplePeak[(size_t) ch].store (sp);
            if (ch == numChannels - 1) pos = p;
        }
    }

    float truePeakDb() const    { return gainToDb (std::fmax (truePeak[0].load(), truePeak[1].load())); }
    float samplePeakDb() const  { return gainToDb (std::fmax (samplePeak[0].load(), samplePeak[1].load())); }

    std::array<std::atomic<float>, 2> truePeak {}, samplePeak {};

    const std::array<std::array<float, kTapsPerPhase>, kPhases>& coefficients() const { return coeffs; }

private:
    void design()
    {
        // sinc con ventana de Kaiser, corte en la Nyquist original, 64 taps en total
        const int n = kPhases * kTapsPerPhase;
        const double pi = 3.14159265358979323846;
        const double beta = 7.0;
        auto bessel0 = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
            return sum;
        };

        std::array<double, kPhases * kTapsPerPhase> h {};
        const double centre = (n - 1) / 2.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = ((double) i - centre) / (double) kPhases;
            const double sinc = std::fabs (t) < 1e-12 ? 1.0 : std::sin (pi * t) / (pi * t);
            const double r = ((double) i - centre) / centre;
            const double w = bessel0 (beta * std::sqrt (std::fmax (0.0, 1.0 - r * r))) / bessel0 (beta);
            h[(size_t) i] = sinc * w;
        }

        // cada fase con ganancia DC unitaria
        for (int ph = 0; ph < kPhases; ++ph)
        {
            double sum = 0.0;
            for (int j = 0; j < kTapsPerPhase; ++j) sum += h[(size_t) (ph + j * kPhases)];
            for (int j = 0; j < kTapsPerPhase; ++j)
                coeffs[(size_t) ph][(size_t) j] = (float) (h[(size_t) (ph + j * kPhases)] / sum);
        }
    }

    std::array<std::array<float, kTapsPerPhase>, kPhases> coeffs {};
    std::array<std::array<float, kTapsPerPhase>, 2> history {};
    int pos = 0;
};

//==============================================================================
// Correlación de fase (-1 .. +1), promedio exponencial de ~300 ms
class CorrelationMeter
{
public:
    void prepare (double sampleRate)
    {
        coef = 1.0 - std::exp (-1.0 / (0.3 * sampleRate));
        lr = ll = rr = 0.0;
        value.store (1.0f);
    }

    void process (const float* l, const float* r, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            lr += coef * ((double) l[i] * r[i] - lr);
            ll += coef * ((double) l[i] * l[i] - ll);
            rr += coef * ((double) r[i] * r[i] - rr);
        }
        const double d = std::sqrt (ll * rr);
        value.store (d > 1.0e-12 ? (float) (lr / d) : 1.0f);
    }

    std::atomic<float> value { 1.0f };

private:
    double coef = 0.001, lr = 0, ll = 0, rr = 0;
};
} // namespace orbita
