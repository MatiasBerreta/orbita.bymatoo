#pragma once

// Procesadores de dinámica sin latencia: compresor (estéreo enlazado, RMS/pico, knee suave,
// release automático de dos tiempos para evitar bombeo), crossover Linkwitz-Riley de 3 bandas,
// transient shaper y clipper suave con antialiasing por antiderivada (ADAA, sin sobremuestreo).

#include <array>
#include <atomic>
#include <cmath>
#include "Filters.h"

namespace satelite::dsp
{
inline double dbToLin (double db) { return std::pow (10.0, db / 20.0); }
inline double linToDb (double g)  { return g > 1.0e-12 ? 20.0 * std::log10 (g) : -240.0; }

//==============================================================================
class Compressor
{
public:
    struct Settings
    {
        float thresholdDb = -20.0f, ratio = 2.0f, attackMs = 10.0f, releaseMs = 100.0f, kneeDb = 6.0f;
        bool autoRelease = true, rmsDetector = true;
    };

    void prepare (double sampleRate) { sr = sampleRate; reset(); }
    void reset() { rms = 0.0; grDb = 0.0; slowGr = 0.0; fastGr = 0.0; }
    void setSettings (const Settings& s)
    {
        set = s;
        att = std::exp (-1.0 / (std::fmax (0.05, s.attackMs) * 0.001 * sr));
        rel = std::exp (-1.0 / (std::fmax (5.0, s.releaseMs) * 0.001 * sr));
        relSlow = std::exp (-1.0 / (std::fmax (5.0, s.releaseMs) * 6.0 * 0.001 * sr));
        attSlow = std::exp (-1.0 / (std::fmax (0.05, s.attackMs) * 10.0 * 0.001 * sr));
        rmsCoef = std::exp (-1.0 / (0.005 * sr));
    }

    // Curva estática: reducción (dB, <= 0) para un nivel de entrada
    double staticGain (double inDb) const
    {
        const double t = set.thresholdDb, r = std::fmax (1.0, (double) set.ratio), k = set.kneeDb;
        const double over = inDb - t;
        if (k > 0.0 && std::fabs (over) <= k * 0.5)
            return (1.0 / r - 1.0) * (over + k * 0.5) * (over + k * 0.5) / (2.0 * k);
        return over > 0.0 ? over * (1.0 / r - 1.0) : 0.0;
    }

    // Calcula la ganancia (lineal) para una muestra de detección (máximo de los canales)
    inline float gainFor (float detector)
    {
        double lvlDb;
        if (set.rmsDetector)
        {
            rms = detector * (double) detector + rmsCoef * (rms - detector * (double) detector);
            lvlDb = 10.0 * std::log10 (rms + 1.0e-24);
        }
        else lvlDb = linToDb (std::fabs (detector));

        const double target = staticGain (lvlDb);
        fastGr = target + (target < fastGr ? att : rel) * (fastGr - target);
        if (set.autoRelease)
        {
            // dos tiempos: un pico suelto suelta rápido; la compresión sostenida suelta lento (sin bombeo)
            slowGr = target + (target < slowGr ? attSlow : relSlow) * (slowGr - target);
            grDb = std::fmin (fastGr, slowGr);
        }
        else grDb = fastGr;
        return (float) dbToLin (grDb);
    }

    double currentGrDb() const { return grDb; }

private:
    Settings set;
    double sr = 48000.0, att = 0.99, rel = 0.999, relSlow = 0.9999, attSlow = 0.999, rmsCoef = 0.99;
    double rms = 0.0, grDb = 0.0, slowGr = 0.0, fastGr = 0.0;
};

//==============================================================================
// Linkwitz-Riley 24 dB/oct de 3 bandas. Suma plana en magnitud (la banda baja pasa por un
// pasa-todo en el segundo corte para quedar en fase con las otras dos).
class Crossover3
{
public:
    void prepare (double sampleRate) { sr = sampleRate; f1d = f2d = -1.0; for (auto& c : ch) c = {}; }

    void setFrequencies (double f1, double f2)
    {
        if (f1 == f1d && f2 == f2d) return;
        f1d = f1; f2d = f2;
        const double q = 0.70710678;
        const auto lp1 = design::lowpass (f1, q, sr), hp1 = design::highpass (f1, q, sr);
        const auto lp2 = design::lowpass (f2, q, sr), hp2 = design::highpass (f2, q, sr);
        for (auto& c : ch)
        {
            c.lp1a.c = c.lp1b.c = lp1; c.hp1a.c = c.hp1b.c = hp1;
            c.lp2a.c = c.lp2b.c = lp2; c.hp2a.c = c.hp2b.c = hp2;
            c.apLp.c = c.apLp2.c = lp2; c.apHp.c = c.apHp2.c = hp2;
        }
    }

    inline void split (int channel, float x, float& low, float& mid, float& high)
    {
        auto& c = ch[(size_t) channel];
        float l = c.lp1b.process (c.lp1a.process (x));
        const float rest = c.hp1b.process (c.hp1a.process (x));
        mid = c.lp2b.process (c.lp2a.process (rest));
        high = c.hp2b.process (c.hp2a.process (rest));
        // pasa-todo LR4 en f2 = LP4 + HP4
        low = c.apLp2.process (c.apLp.process (l)) + c.apHp2.process (c.apHp.process (l));
    }

private:
    struct Ch { Biquad lp1a, lp1b, hp1a, hp1b, lp2a, lp2b, hp2a, hp2b, apLp, apLp2, apHp, apHp2; };
    std::array<Ch, 2> ch {};
    double sr = 48000.0, f1d = -1.0, f2d = -1.0;
};

//==============================================================================
class TransientShaper
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        fastA = std::exp (-1.0 / (0.0005 * sr)); fastR = std::exp (-1.0 / (0.020 * sr));
        slowA = std::exp (-1.0 / (0.020 * sr));  slowR = std::exp (-1.0 / (0.200 * sr));
        smooth = std::exp (-1.0 / (0.002 * sr));
        fast = slow = 0.0; gDb = 0.0;
    }

    // attackDb / sustainDb: -12..+12 dB
    inline float gainFor (float detector, float attackDb, float sustainDb)
    {
        const double a = std::fabs (detector);
        fast = a > fast ? a + fastA * (fast - a) : a + fastR * (fast - a);
        slow = a > slow ? a + slowA * (slow - a) : a + slowR * (slow - a);
        const double diff = linToDb (fast + 1.0e-9) - linToDb (slow + 1.0e-9);
        double target = 0.0;
        if (diff > 0.0) target = attackDb * std::fmin (1.0, diff / 6.0);
        else            target = sustainDb * std::fmin (1.0, -diff / 6.0);
        if (slow < 1.0e-5) target = 0.0;   // silencio: no levanta ruido
        gDb = target + smooth * (gDb - target);
        return (float) dbToLin (gDb);
    }

    double currentDb() const { return gDb; }

private:
    double sr = 48000.0, fastA = 0.9, fastR = 0.99, slowA = 0.99, slowR = 0.999, smooth = 0.9;
    double fast = 0.0, slow = 0.0, gDb = 0.0;
};

//==============================================================================
// Clipper suave (tanh) o duro con ADAA de primer orden: reduce el aliasing sin sobremuestreo.
class AdaaClipper
{
public:
    void reset() { for (auto& p : prev) p = 0.0; for (auto& p : prevF) p = 0.0; }

    // drive lineal: lleva el umbral a 1.0
    inline float process (int ch, float xIn, float threshold, bool soft)
    {
        const double x = xIn / threshold;
        double y;
        const double d = x - prev[(size_t) ch];
        const double F = soft ? F1soft (x) : F1hard (x);
        if (std::fabs (d) > 1.0e-6) y = (F - prevF[(size_t) ch]) / d;
        else y = soft ? std::tanh (0.5 * (x + prev[(size_t) ch])) : std::fmax (-1.0, std::fmin (1.0, 0.5 * (x + prev[(size_t) ch])));
        prev[(size_t) ch] = x;
        prevF[(size_t) ch] = F;
        return (float) (y * threshold);
    }

private:
    static double F1soft (double x) { const double a = std::fabs (x); return a > 30.0 ? a - 0.69314718 : std::log (std::cosh (x)); }
    static double F1hard (double x) { return std::fabs (x) <= 1.0 ? 0.5 * x * x : std::fabs (x) - 0.5; }
    std::array<double, 2> prev {}, prevF {};
};
} // namespace satelite::dsp
