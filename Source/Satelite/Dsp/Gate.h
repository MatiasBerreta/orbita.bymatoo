#pragma once

// Gate / expansor hacia abajo, estéreo enlazado, sin lookahead (latencia 0).
// Ratio 1..20 (20 = gate). Rango = atenuación máxima. Además lleva un histograma de niveles
// (ventanas de 10 ms) para que el modo automático encuentre el piso de ruido.

#include <array>
#include <atomic>
#include <cmath>

namespace satelite::dsp
{
class Gate
{
public:
    struct Settings
    {
        bool on = false;
        float thresholdDb = -50.0f, ratio = 2.0f, rangeDb = 18.0f;
        float attackMs = 1.0f, holdMs = 30.0f, releaseMs = 120.0f;
    };

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        env = 0.0; gainDb = 0.0; holdLeft = 0; winAcc = 0.0; winCount = 0;
        winLen = (int) (0.01 * sr);
        detRel = std::exp (-1.0 / (0.005 * sr));
        resetHistogram();
    }

    void setSettings (const Settings& s) { set = s; }

    void resetHistogram() { histReset.store (true); }

    void process (float* const* x, int numCh, int n)
    {
        if (histReset.exchange (false))
            for (auto& h : hist) h.store (0);

        const double att = std::exp (-1.0 / (std::fmax (0.05, set.attackMs) * 0.001 * sr));
        const double rel = std::exp (-1.0 / (std::fmax (1.0, set.releaseMs) * 0.001 * sr));
        const int holdSamples = (int) (set.holdMs * 0.001 * sr);
        float minG = 1.0f;

        for (int i = 0; i < n; ++i)
        {
            double a = 0.0;
            for (int ch = 0; ch < numCh; ++ch) a = std::fmax (a, std::fabs ((double) x[ch][i]));
            env = a > env ? a : a + detRel * (env - a);

            // histograma (siempre, aunque el gate esté apagado)
            winAcc += a * a;
            if (++winCount >= winLen)
            {
                const double db = winAcc > 0 ? 10.0 * std::log10 (winAcc / winCount) : -200.0;
                const int bin = (int) std::floor (db + 100.0);
                if (bin >= 0 && bin < (int) hist.size()) hist[(size_t) bin].fetch_add (1);
                winAcc = 0.0; winCount = 0;
            }

            if (! set.on && gainDb > -0.001) { gainDb = 0.0; continue; }   // apagado: sale suave, sin saltos

            const double lvl = env > 1.0e-10 ? 20.0 * std::log10 (env) : -200.0;
            double target = 0.0;
            if (set.on && lvl < set.thresholdDb)
                target = std::fmax (-(double) set.rangeDb, (lvl - set.thresholdDb) * (set.ratio - 1.0));
            if (target >= -0.01) holdLeft = holdSamples;

            if (target > gainDb) gainDb = target + att * (gainDb - target);            // abre rápido
            else if (holdLeft > 0) --holdLeft;                                          // retiene
            else gainDb = target + rel * (gainDb - target);                             // cierra suave

            const float g = (float) std::pow (10.0, gainDb / 20.0);
            minG = std::fmin (minG, g);
            for (int ch = 0; ch < numCh; ++ch) x[ch][i] *= g;
        }
        reductionDb.store (set.on ? (float) (20.0 * std::log10 (std::fmax (1.0e-5f, minG))) : 0.0f);
    }

    // Percentil (0..1) de los niveles de 10 ms registrados, en dBFS RMS. -200 si no hay datos.
    float percentileDb (double p) const
    {
        long long tot = 0;
        for (auto& h : hist) tot += h.load();
        if (tot < 50) return -200.0f;
        long long acc = 0;
        for (size_t b = 0; b < hist.size(); ++b)
        {
            acc += hist[b].load();
            if ((double) acc >= p * (double) tot) return (float) b - 100.0f;
        }
        return 0.0f;
    }

    std::atomic<float> reductionDb { 0.0f };

private:
    Settings set;
    double sr = 48000.0, env = 0.0, gainDb = 0.0, detRel = 0.99, winAcc = 0.0;
    int holdLeft = 0, winCount = 0, winLen = 480;
    std::array<std::atomic<int>, 110> hist {};
    std::atomic<bool> histReset { false };
};
} // namespace satelite::dsp
