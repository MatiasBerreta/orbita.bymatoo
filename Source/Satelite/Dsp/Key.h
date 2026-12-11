#pragma once

// Tonalidad: perfil de notas (chroma) desde el espectro promedio y correlación con los perfiles
// de Krumhansl-Kessler para las 24 tonalidades. También la nota (y los cents) de una frecuencia.

#include <array>
#include <cmath>
#include <juce_core/juce_core.h>

namespace satelite::dsp
{
inline const char* const kNoteNames[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

struct KeyResult
{
    int tonic = -1;          // 0 = C
    bool minor = false;
    float confidence = 0.0f; // correlación (0..1)
    juce::String name() const
    {
        if (tonic < 0) return "--";
        return juce::String (kNoteNames[tonic]) + (minor ? " menor" : " mayor");
    }
};

inline KeyResult detectKey (const std::array<float, 12>& chroma)
{
    static const double major[12] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minor[12] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    double sum = 0.0;
    for (float c : chroma) sum += c;
    KeyResult best;
    if (sum <= 1.0e-12) return best;

    auto corr = [&] (const double* prof, int shift)
    {
        double mx = 0, mp = 0;
        for (int i = 0; i < 12; ++i) { mx += chroma[(size_t) i]; mp += prof[i]; }
        mx /= 12; mp /= 12;
        double num = 0, dx = 0, dp = 0;
        for (int i = 0; i < 12; ++i)
        {
            const double x = chroma[(size_t) ((i + shift) % 12)] - mx, pp = prof[i] - mp;
            num += x * pp; dx += x * x; dp += pp * pp;
        }
        return dx > 0 && dp > 0 ? num / std::sqrt (dx * dp) : 0.0;
    };
    double bestC = -2.0;
    for (int k = 0; k < 12; ++k)
        for (int m = 0; m < 2; ++m)
        {
            const double c = corr (m ? minor : major, k);
            if (c > bestC) { bestC = c; best.tonic = k; best.minor = m == 1; }
        }
    best.confidence = (float) juce::jmax (0.0, bestC);
    return best;
}

// Nota más cercana a una frecuencia y desvío en cents
inline void noteOf (double hz, int& note, float& cents)
{
    const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
    const double r = std::round (midi);
    note = ((int) r % 12 + 12) % 12;
    cents = (float) ((midi - r) * 100.0);
}

// Distancia en semitonos (−6..+5) de una nota a la tónica
inline int semitonesTo (int note, int tonic)
{
    int d = (note - tonic) % 12;
    if (d < 0) d += 12;
    return d > 6 ? d - 12 : d;
}
} // namespace satelite::dsp
