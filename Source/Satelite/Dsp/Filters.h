#pragma once

// Biquads (forma directa transpuesta II, estado en double) y diseños RBJ / Butterworth.
// Fase mínima, sin latencia, sin memoria nueva en process().

#include <array>
#include <cmath>
#include <complex>

namespace satelite::dsp
{
constexpr double kPi = 3.14159265358979323846;

struct Coeffs
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    // Respuesta en magnitud (lineal) a la frecuencia f
    double magnitude (double f, double sr) const
    {
        const std::complex<double> z = std::polar (1.0, -2.0 * kPi * f / sr);
        const auto num = b0 + b1 * z + b2 * z * z;
        const auto den = 1.0 + a1 * z + a2 * z * z;
        return std::abs (num / den);
    }
};

struct Biquad
{
    Coeffs c;
    double z1 = 0, z2 = 0;

    inline float process (float xf)
    {
        const double x = xf;
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return (float) y;
    }
    void clear() { z1 = z2 = 0.0; }
};

namespace design
{
inline Coeffs normalise (double b0, double b1, double b2, double a0, double a1, double a2)
{
    return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
}

inline double clampFreq (double f, double sr) { return std::fmin (std::fmax (f, 5.0), sr * 0.49); }

inline Coeffs lowpass (double f, double q, double sr)
{
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q);
    return normalise ((1 - cw) / 2, 1 - cw, (1 - cw) / 2, 1 + al, -2 * cw, 1 - al);
}

inline Coeffs highpass (double f, double q, double sr)
{
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q);
    return normalise ((1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + al, -2 * cw, 1 - al);
}

inline Coeffs peak (double f, double q, double gainDb, double sr)
{
    const double A = std::pow (10.0, gainDb / 40.0);
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q);
    return normalise (1 + al * A, -2 * cw, 1 - al * A, 1 + al / A, -2 * cw, 1 - al / A);
}

inline Coeffs lowShelf (double f, double q, double gainDb, double sr)
{
    const double A = std::pow (10.0, gainDb / 40.0);
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q), sa = 2 * std::sqrt (A) * al;
    return normalise (A * ((A + 1) - (A - 1) * cw + sa), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - sa),
                      (A + 1) + (A - 1) * cw + sa, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - sa);
}

inline Coeffs highShelf (double f, double q, double gainDb, double sr)
{
    const double A = std::pow (10.0, gainDb / 40.0);
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q), sa = 2 * std::sqrt (A) * al;
    return normalise (A * ((A + 1) + (A - 1) * cw + sa), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - sa),
                      (A + 1) - (A - 1) * cw + sa, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - sa);
}

inline Coeffs bandpass (double f, double q, double sr)
{
    const double w = 2 * kPi * clampFreq (f, sr) / sr, cw = std::cos (w), al = std::sin (w) / (2 * q);
    return normalise (al, 0, -al, 1 + al, -2 * cw, 1 - al);
}

// Q de cada sección de un Butterworth de orden 2, 4 u 8
inline const double* butterworthQs (int order, int& sections)
{
    static const double q2[] { 0.70710678 };
    static const double q4[] { 0.54119610, 1.30656296 };
    static const double q8[] { 0.50979558, 0.60134489, 0.89997622, 2.56291545 };
    sections = order >= 8 ? 4 : order >= 4 ? 2 : 1;
    return order >= 8 ? q8 : order >= 4 ? q4 : q2;
}
} // namespace design

// Filtro Butterworth pasa-altos o pasa-bajos de 12/24/48 dB/oct, hasta 2 canales.
class ButterFilter
{
public:
    enum Kind { HighPass, LowPass };

    void prepare (double sampleRate) { sr = sampleRate; reset(); designed = -1.0; }
    void reset() { for (auto& ch : st) for (auto& b : ch) b.clear(); }

    void set (Kind k, double freq, int order)
    {
        if (k == kind && freq == designed && order == designedOrder) return;
        kind = k; designed = freq; designedOrder = order;
        const double* qs = design::butterworthQs (order, nSec);
        for (int s = 0; s < nSec; ++s)
        {
            const auto c = kind == HighPass ? design::highpass (freq, qs[s], sr) : design::lowpass (freq, qs[s], sr);
            for (auto& ch : st) ch[(size_t) s].c = c;
        }
    }

    void process (float* const* x, int numCh, int n)
    {
        for (int ch = 0; ch < numCh && ch < 2; ++ch)
            for (int s = 0; s < nSec; ++s)
            {
                auto& b = st[(size_t) ch][(size_t) s];
                float* d = x[ch];
                for (int i = 0; i < n; ++i) d[i] = b.process (d[i]);
            }
    }

    double magnitude (double f) const
    {
        double m = 1.0;
        for (int s = 0; s < nSec; ++s) m *= st[0][(size_t) s].c.magnitude (f, sr);
        return m;
    }

private:
    double sr = 48000.0, designed = -1.0;
    int designedOrder = -1, nSec = 1;
    Kind kind = HighPass;
    std::array<std::array<Biquad, 4>, 2> st {};
};
} // namespace satelite::dsp
