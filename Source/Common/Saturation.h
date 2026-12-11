#pragma once

// Saturación de mastering (sin JUCE, sin allocations en process()). Corre sobremuestreada
// (el procesador hace el up/down x4) para que los armónicos no generen aliasing.
//  - 3 bandas con crossovers Linkwitz-Riley 4 (200 Hz y 4 kHz); la banda grave pasa por el
//    allpass del segundo corte, así la suma de las bandas es plana en magnitud.
//  - Cada banda satura con su propia cantidad (exciter por banda).
//  - Curvas: cinta (tanh, impares suaves), válvula (asimétrica, pares), transistor (rodilla dura).
//    Todas tienen pendiente 1 en cero: las señales bajas pasan sin cambio de nivel.
//  - Exciter de aire: agrega solo los armónicos generados por la banda aguda.
//  - Sub-armónicos (a la frecuencia original): divisor de octava sobre el grave.

#include <algorithm>
#include <array>
#include <cmath>

namespace orbita
{
// SVF TPT (Simper) de 2 polos: entrega pasa-bajos y pasa-altos.
struct Svf2
{
    double a1 = 0, a2 = 0, a3 = 0, k = 1.41421356, ic1 = 0, ic2 = 0;

    void set (double f, double q, double sr)
    {
        const double g = std::tan (3.14159265358979323846 * std::min (f, sr * 0.49) / sr);
        k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() { ic1 = ic2 = 0.0; }
    inline void tick (double v0, double& lp, double& hp)
    {
        const double v3 = v0 - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        lp = v2;
        hp = v0 - k * v1 - v2;
    }
    inline double lp (double v0) { double l, h; tick (v0, l, h); return l; }
    inline double hp (double v0) { double l, h; tick (v0, l, h); return h; }
};

// Crossover Linkwitz-Riley de 4º orden (dos Butterworth en cascada).
struct LR4
{
    std::array<Svf2, 4> s;
    void set (double f, double sr) { for (auto& x : s) x.set (f, 0.70710678, sr); }
    void reset() { for (auto& x : s) x.reset(); }
    inline void split (double x, double& lo, double& hi)
    {
        lo = s[1].lp (s[0].lp (x));
        hi = s[3].hp (s[2].hp (x));
    }
};

enum class SatMode { tape = 0, tube = 1, transistor = 2 };

inline double shape (SatMode m, double u)
{
    switch (m)
    {
        case SatMode::tape:       return std::tanh (u);
        case SatMode::tube:       { constexpr double b = 0.35, tb = 0.33637554, d = 1.0 - tb * tb;   // tanh con bias: pares fuertes
                                    return (std::tanh (u + b) - tb) / d; }
        case SatMode::transistor: return u / std::pow (1.0 + std::pow (std::fabs (u), 2.5), 0.4);
    }
    return u;
}

struct SatSettings
{
    SatMode mode = SatMode::tape;
    float driveDb = 6.0f;
    std::array<float, 3> bandAmount { 1.0f, 1.0f, 1.0f };   // graves, medios, agudos (0..1)
    float excite = 0.0f;   // 0..1
};

class Saturator
{
public:
    static constexpr double kLowSplit = 200.0, kHighSplit = 4000.0;

    void prepare (double oversampledRate)
    {
        sr = oversampledRate;
        for (auto& c : ch)
        {
            c.x1.set (kLowSplit, sr);
            c.x2.set (kHighSplit, sr);
            c.apLow.set (kHighSplit, sr);
            c.exHp.set (6000.0, 0.70710678, sr);
            c.exHp2.set (6000.0, 0.70710678, sr);
        }
        dcCoef = 1.0 - std::exp (-2.0 * 3.14159265358979323846 * 5.0 / sr);
        reset();
    }

    void reset()
    {
        for (auto& c : ch) { c.x1.reset(); c.x2.reset(); c.apLow.reset(); c.exHp.reset(); c.exHp2.reset(); c.dc = 0.0; }
    }

    void setSettings (const SatSettings& s)
    {
        st = s;
        for (int b = 0; b < 3; ++b)
        {
            const double gdb = s.driveDb * std::clamp (s.bandAmount[(size_t) b], 0.0f, 1.0f);
            gain[(size_t) b] = std::pow (10.0, gdb / 20.0);
        }
    }

    // Devuelve la señal saturada (wet). El dry de referencia es la suma de las bandas (fase alineada).
    void process (float* l, float* r, int n, float* dryL = nullptr, float* dryR = nullptr)
    {
        float* io[2] { l, r };
        float* dry[2] { dryL, dryR };
        for (int c = 0; c < 2; ++c)
        {
            auto& s = ch[(size_t) c];
            float* x = io[c];
            for (int i = 0; i < n; ++i)
            {
                double low, rest, mid, high, a, b;
                s.x1.split (x[i], low, rest);
                s.x2.split (rest, mid, high);
                s.apLow.split (low, a, b);
                low = a + b;   // allpass del segundo corte

                if (dry[c] != nullptr) dry[c][i] = (float) (low + mid + high);

                double y = 0.0;
                const double bands[3] { low, mid, high };
                for (int k = 0; k < 3; ++k)
                {
                    const double g = gain[(size_t) k];
                    y += g > 1.0001 ? shape (st.mode, g * bands[k]) / g : bands[k];
                }
                if (st.excite > 0.0f)
                {
                    // función par: genera solo armónicos pares (2f, 4f...) y DC, nunca el fundamental;
                    // el pasa-altos de 4º orden saca el DC y deja solo el brillo nuevo
                    const double e = std::tanh (3.0 * high);
                    const double harm = 0.5 * e * e;
                    y += 0.6 * st.excite * s.exHp2.hp (s.exHp.hp (harm));
                }
                // sin DC (la válvula es asimétrica)
                s.dc += dcCoef * (y - s.dc);
                x[i] = (float) (y - s.dc);
            }
        }
    }

private:
    struct Channel { LR4 x1, x2, apLow; Svf2 exHp, exHp2; double dc = 0.0; };
    std::array<Channel, 2> ch;
    std::array<double, 3> gain { 1.0, 1.0, 1.0 };
    SatSettings st;
    double sr = 192000.0, dcCoef = 0.0001;
};

//==============================================================================
// Sub-armónicos: toma el grave (< 100 Hz), lo divide una octava con un flip-flop en los
// cruces por cero (con histéresis), le aplica la envolvente original y lo filtra a senoidal.
class SubHarmonic
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& f : inLp) f.set (100.0, 0.70710678, sr);
        for (auto& f : outLp) f.set (70.0, 0.70710678, sr);
        outHp.set (25.0, 0.70710678, sr);
        att = 1.0 - std::exp (-1.0 / (0.005 * sr));
        rel = 1.0 - std::exp (-1.0 / (0.080 * sr));
        reset();
    }

    void reset()
    {
        for (auto& f : inLp) f.reset();
        for (auto& f : outLp) f.reset();
        outHp.reset();
        env = 0.0; sign = 1.0; armed = true;
    }

    // amount 0..1. Suma el sub generado a ambos canales.
    void process (float* l, float* r, int n, float amount)
    {
        if (amount <= 0.0f) return;
        const bool mono = (l == r);
        for (int i = 0; i < n; ++i)
        {
            const double m = mono ? l[i] : 0.5 * ((double) l[i] + r[i]);
            const double lo = inLp[1].lp (inLp[0].lp (m));
            const double a = std::fabs (lo);
            env += (a > env ? att : rel) * (a - env);

            const double hyst = 0.15 * env;
            if (armed && lo > hyst) { sign = -sign; armed = false; }
            else if (! armed && lo < -hyst) armed = true;

            double sub = sign * env;
            sub = outLp[1].lp (outLp[0].lp (sub));
            sub = outHp.hp (sub);
            const float add = (float) (amount * 0.75 * sub);
            l[i] += add;
            if (! mono) r[i] += add;
        }
    }

private:
    double sr = 48000.0, att = 0.01, rel = 0.001, env = 0.0, sign = 1.0;
    bool armed = true;
    std::array<Svf2, 2> inLp, outLp;
    Svf2 outHp;
};
} // namespace orbita
