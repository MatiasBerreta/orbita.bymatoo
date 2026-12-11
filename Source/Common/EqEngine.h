#pragma once

// EQ paramétrico de mastering (fase mínima): 6 bandas SVF (Simper/TPT, estables al modular),
// cada una en Stereo, Mid o Side, y opcionalmente dinámica (corta/realza solo cuando la banda
// supera el umbral). Sin allocations en process().

#include <array>
#include <cmath>
#include <complex>

namespace orbita
{
enum class BandType { lowShelf = 0, bell = 1, highShelf = 2 };
enum class BandMode { stereo = 0, mid = 1, side = 2 };

struct BandSettings
{
    bool on = false;
    BandType type = BandType::bell;
    float freq = 1000.0f, gainDb = 0.0f, q = 0.7f;
    BandMode mode = BandMode::stereo;
    bool dynamic = false;
    float thresholdDb = -30.0f;   // nivel de la banda (dBFS) a partir del cual actúa
};

//==============================================================================
// Respuesta analógica equivalente (bilinear con prewarp): la misma que realiza el SVF.
inline double bandMagnitudeDb (const BandSettings& b, double f, double sr)
{
    if (! b.on || std::fabs (b.gainDb) < 1.0e-4f) return 0.0;
    const double pi = 3.14159265358979323846;
    const double A = std::pow (10.0, b.gainDb / 40.0);
    const double w = std::tan (pi * std::fmin (f, sr * 0.4999) / sr) / std::tan (pi * b.freq / sr);
    const std::complex<double> s (0.0, w);
    const double q = b.q;
    std::complex<double> h;
    switch (b.type)
    {
        case BandType::bell:
            h = (s * s + s * (A / q) + 1.0) / (s * s + s / (A * q) + 1.0);
            break;
        case BandType::lowShelf:
        {
            const double sa = std::sqrt (A);
            h = A * (s * s + (sa / q) * s + A) / (A * s * s + (sa / q) * s + 1.0);
            break;
        }
        case BandType::highShelf:
        {
            const double sa = std::sqrt (A);
            h = A * (A * s * s + (sa / q) * s + 1.0) / (s * s + (sa / q) * s + A);
            break;
        }
    }
    return 20.0 * std::log10 (std::abs (h) + 1.0e-30);
}

//==============================================================================
class SvfBand
{
public:
    void reset() { ic1 = ic2 = 0.0; }

    void set (BandType type, double freq, double gainDb, double q, double sr)
    {
        const double pi = 3.14159265358979323846;
        const double A = std::pow (10.0, gainDb / 40.0);
        double g = std::tan (pi * std::fmin (freq, sr * 0.49) / sr);
        double k = 1.0 / q;
        switch (type)
        {
            case BandType::bell:
                k = 1.0 / (q * A);
                m0 = 1.0; m1 = k * (A * A - 1.0); m2 = 0.0;
                break;
            case BandType::lowShelf:
                g /= std::sqrt (A);
                m0 = 1.0; m1 = k * (A - 1.0); m2 = A * A - 1.0;
                break;
            case BandType::highShelf:
                g *= std::sqrt (A);
                m0 = A * A; m1 = k * (1.0 - A) * A; m2 = 1.0 - A * A;
                break;
        }
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    double process (double v0)
    {
        const double v3 = v0 - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return m0 * v0 + m1 * v1 + m2 * v2;
    }

private:
    double a1 = 1, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0, ic1 = 0, ic2 = 0;
};

// Pasa-banda (para medir la energía de una banda dinámica)
class SvfBandpass
{
public:
    void reset() { ic1 = ic2 = 0.0; }
    void set (double freq, double q, double sr)
    {
        const double pi = 3.14159265358979323846;
        const double g = std::tan (pi * std::fmin (freq, sr * 0.49) / sr), k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k)); a2 = g * a1; a3 = g * a2; kk = k;
    }
    double process (double v0)
    {
        const double v3 = v0 - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return kk * v1;   // ganancia unitaria en el centro
    }
private:
    double a1 = 1, a2 = 0, a3 = 0, kk = 1, ic1 = 0, ic2 = 0;
};

//==============================================================================
class EqEngine
{
public:
    static constexpr int kBands = 6;
    static constexpr int kCtrlInterval = 16;   // recalcula coeficientes de bandas dinámicas cada 16 muestras

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        attack = 1.0 - std::exp (-1.0 / (0.005 * sr));
        releaseC = 1.0 - std::exp (-1.0 / (0.080 * sr));
        reset();
    }

    void reset()
    {
        for (auto& b : filt) for (auto& f : b) f.reset();
        for (auto& d : det) d.reset();
        env.fill (0.0);
        dynGain.fill (0.0f);
        ctr = 0;
    }

    // staticOnly=false: todas las bandas. Con fase lineal, el FIR hace las bandas estáticas y acá
    // solo corren las dinámicas (skipStatic=true).
    void setBands (const std::array<BandSettings, kBands>& b, bool skipStatic)
    {
        bands = b;
        skip = skipStatic;
        for (int i = 0; i < kBands; ++i)
        {
            if (! bands[(size_t) i].dynamic)
                for (auto& f : filt[(size_t) i])
                    f.set (bands[(size_t) i].type, bands[(size_t) i].freq, bands[(size_t) i].gainDb, bands[(size_t) i].q, sr);
            det[(size_t) i].set (bands[(size_t) i].freq, std::fmax (0.5, bands[(size_t) i].q), sr);
        }
    }

    // Opera en M/S: m y s se procesan en el lugar.
    void process (float* m, float* s, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            if (ctr == 0) updateDynamic();
            ctr = (ctr + 1) % kCtrlInterval;

            double vm = m[i], vs = s[i];
            for (int b = 0; b < kBands; ++b)
            {
                const auto& bs = bands[(size_t) b];
                if (! bs.on) continue;

                if (bs.dynamic)
                {
                    const double x = bs.mode == BandMode::side ? vs : (bs.mode == BandMode::mid ? vm : vm + 0.5 * vs);
                    const double y = det[(size_t) b].process (x);
                    const double a = std::fabs (y);
                    double& e = env[(size_t) b];
                    e += (a > e ? attack : releaseC) * (a - e);
                }
                else if (skip)
                    continue;

                auto& f = filt[(size_t) b];
                if (bs.mode != BandMode::side) vm = f[0].process (vm);
                if (bs.mode != BandMode::mid)  vs = f[1].process (vs);
            }
            m[i] = (float) vm;
            s[i] = (float) vs;
        }
    }

    // Ganancia actual de cada banda dinámica (dB) para la interfaz
    float getDynamicGain (int b) const { return dynGain[(size_t) b]; }

private:
    void updateDynamic()
    {
        for (int b = 0; b < kBands; ++b)
        {
            const auto& bs = bands[(size_t) b];
            if (! bs.on || ! bs.dynamic) continue;
            const double levelDb = 20.0 * std::log10 (env[(size_t) b] * 1.4142 + 1.0e-12);   // pico -> nivel de seno
            const double amount = std::fmin (1.0, std::fmax (0.0, (levelDb - bs.thresholdDb) / 6.0));   // rodilla de 6 dB
            const float g = (float) (bs.gainDb * amount);
            dynGain[(size_t) b] = g;
            for (auto& f : filt[(size_t) b])
                f.set (bs.type, bs.freq, g, bs.q, sr);
        }
    }

    double sr = 48000.0, attack = 0.01, releaseC = 0.001;
    std::array<BandSettings, kBands> bands {};
    std::array<std::array<SvfBand, 2>, kBands> filt {};
    std::array<SvfBandpass, kBands> det {};
    std::array<double, kBands> env {};
    std::array<float, kBands> dynGain {};
    bool skip = false;
    int ctr = 0;
};
} // namespace orbita
