#pragma once

// Imagen estéreo de mastering (sin JUCE, sin allocations, latencia 0).
//  - Trabaja en M/S. Separa en 3 bandas con Linkwitz-Riley 4 (corte de graves y de agudos);
//    M y S pasan por el mismo filtrado, así con todo en 100 % el resultado es transparente
//    (solo un allpass igual en L y R, magnitud plana).
//  - Ancho por banda (0 a 200 %). Graves mono: el side de la banda grave se anula.
//  - Corrección de correlación: si la correlación cae por debajo del mínimo, baja el side
//    lo justo para volver al mínimo (rápido al bajar, lento al soltar).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include "Saturation.h"   // Svf2, LR4

namespace orbita
{
struct StereoSettings
{
    bool monoBass = true;
    float lowSplit = 120.0f, highSplit = 4000.0f;
    std::array<float, 3> width { 1.0f, 1.0f, 1.0f };   // graves, medios, agudos (0..2)
    bool corrFix = false;
    float corrMin = 0.0f;   // -0.5..0.5
};

class StereoImager
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        lastLow = lastHigh = -1.0f;
        powCoef = 1.0 - std::exp (-1.0 / (0.3 * sr));
        attCoef = 1.0 - std::exp (-1.0 / (0.05 * sr));
        relCoef = 1.0 - std::exp (-1.0 / (0.5 * sr));
        smoothCoef = 1.0 - std::exp (-1.0 / (0.02 * sr));
        reset();
    }

    void reset()
    {
        for (auto& p : paths) { p.a.reset(); p.b.reset(); p.ap.reset(); }
        m2 = s2 = lm2 = ls2 = 0.0;
        k = 1.0;
    }

    void setSettings (const StereoSettings& s)
    {
        st = s;
        if (s.lowSplit != lastLow || s.highSplit != lastHigh)
        {
            lastLow = s.lowSplit;
            lastHigh = std::max (s.highSplit, s.lowSplit * 2.0f);
            for (auto& p : paths)
            {
                p.a.set (lastLow, sr);
                p.b.set (lastHigh, sr);
                p.ap.set (lastHigh, sr);
            }
        }
    }

    void process (float* l, float* r, int n)
    {
        if (l == r) return;   // mono: no hay imagen que tocar
        const double tw[3] { st.monoBass ? 0.0 : st.width[0], st.width[1], st.width[2] };
        double minK = 1.0;
        for (int i = 0; i < n; ++i)
        {
            for (int b = 0; b < 3; ++b) cw[b] += smoothCoef * (tw[b] - cw[b]);
            const double wl = cw[0], wm = cw[1], wh = cw[2];
            const double m = 0.5 * ((double) l[i] + r[i]), s = 0.5 * ((double) l[i] - r[i]);
            double mLow, mMid, mHigh, sLow, sMid, sHigh;
            split (paths[0], m, mLow, mMid, mHigh);
            split (paths[1], s, sLow, sMid, sHigh);

            const double mo = mLow + mMid + mHigh;
            double so = wl * sLow + wm * sMid + wh * sHigh;

            // correlación de graves (para avisos): sobre la banda grave original
            lm2 += powCoef * (mLow * mLow - lm2);
            ls2 += powCoef * (sLow * sLow - ls2);

            if (st.corrFix)
            {
                m2 += powCoef * (mo * mo - m2);
                s2 += powCoef * (so * so - s2);
                // corr = (M² - S²) / (M² + S²) >= c  ->  S² <= M² (1 - c) / (1 + c)
                const double c = std::clamp ((double) st.corrMin, -0.9, 0.9);
                const double allowed = m2 * (1.0 - c) / (1.0 + c);
                const double target = s2 > 1.0e-12 ? std::min (1.0, std::sqrt (allowed / s2)) : 1.0;   // s2 medido antes de aplicar k
                k += (target < k ? attCoef : relCoef) * (target - k);
            }
            else
                k += relCoef * (1.0 - k);
            so *= k;
            minK = std::min (minK, k);

            l[i] = (float) (mo + so);
            r[i] = (float) (mo - so);
        }
        sideReductionDb.store ((float) (-20.0 * std::log10 (std::max (1.0e-4, minK))));
        lowCorrelation.store ((float) ((lm2 - ls2) / (lm2 + ls2 + 1.0e-12)));
    }

    std::atomic<float> sideReductionDb { 0.0f }, lowCorrelation { 1.0f };

private:
    struct Path { LR4 a, b, ap; };

    static void split (Path& p, double x, double& low, double& mid, double& high)
    {
        double rest, l1, l2;
        p.a.split (x, low, rest);
        p.b.split (rest, mid, high);
        p.ap.split (low, l1, l2);
        low = l1 + l2;
    }

    double sr = 48000.0, powCoef = 0.0001, attCoef = 0.001, relCoef = 0.0001;
    double m2 = 0, s2 = 0, lm2 = 0, ls2 = 0, k = 1.0, smoothCoef = 0.001;
    double cw[3] { 1.0, 1.0, 1.0 };
    float lastLow = -1.0f, lastHigh = -1.0f;
    std::array<Path, 2> paths;
    StereoSettings st;
};
} // namespace orbita
