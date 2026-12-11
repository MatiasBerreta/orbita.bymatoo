#pragma once

// Clipper y limitador con lookahead (pensados para correr sobremuestreados).
// - Limitador estéreo enlazado: mínimo deslizante (hold) + release + filtro de caja de la misma
//   longitud que el lookahead. Garantiza que ninguna muestra supere el techo (sin overshoot).
// - Memoria reservada en prepare(), nada de allocations en process().

#include <algorithm>
#include <cmath>
#include <vector>
#include "PeakMeters.h"

namespace orbita
{
//==============================================================================
struct Clipper
{
    // soft: lineal hasta el 70 % del umbral, después curva tanh que tiende al umbral
    static float soft (float x, float thr)
    {
        const float a = std::fabs (x), knee = 0.7f * thr;
        if (a <= knee) return x;
        const float y = knee + (thr - knee) * std::tanh ((a - knee) / (thr - knee));
        return x < 0.0f ? -y : y;
    }

    static float hard (float x, float thr) { return std::clamp (x, -thr, thr); }
};

//==============================================================================
class LookaheadLimiter
{
public:
    // lookahead en muestras (a la frecuencia a la que corre); latencia = lookahead
    void prepare (double sampleRate, int lookaheadSamples, int maxBlock)
    {
        sr = sampleRate;
        win = std::max (1, lookaheadSamples) + 1;   // hold y caja de "win" muestras -> retardo win-1
        cap = win + 1;
        dqVal.assign ((size_t) cap, 1.0f);
        dqIdx.assign ((size_t) cap, 0);
        box.assign ((size_t) win, 1.0);
        for (auto& d : delay) d.assign ((size_t) win, 0.0f);
        gainOut.assign ((size_t) std::max (1, maxBlock), 1.0f);
        reset();
    }

    void reset()
    {
        head = tail = size = 0;
        count = 0;
        std::fill (box.begin(), box.end(), 1.0);
        boxSum = (double) win;
        boxPos = 0;
        env = 1.0f;
        for (auto& d : delay) std::fill (d.begin(), d.end(), 0.0f);
        delayPos = 0;
        sinceRecompute = 0;
    }

    int getLatency() const { return win - 1; }

    void setParams (float ceilingLinear, float releaseMs)
    {
        ceiling = ceilingLinear;
        relCoef = 1.0f - std::exp (-1.0f / (std::max (1.0f, releaseMs) * 0.001f * (float) sr));
    }

    // l y r pueden ser el mismo puntero (mono). active=false: solo retardo (misma latencia).
    // Devuelve la reducción máxima del bloque en dB (positiva).
    float process (float* l, float* r, int n, bool active)
    {
        return run (l, r, n, [&] (int i)
        {
            const float peak = std::max (std::fabs (l[i]), std::fabs (r[i]));
            return (active && peak > ceiling) ? ceiling / peak : 1.0f;
        });
    }

    // Igual, pero con la ganancia máxima permitida por muestra ya calculada (req[i] <= 1).
    float processWithRequirement (float* l, float* r, const float* req, int n)
    {
        return run (l, r, n, [req] (int i) { return req[i]; });
    }

private:
    template <typename ReqFn>
    float run (float* l, float* r, int n, ReqFn reqAt)
    {
        float minGain = 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const float req = reqAt (i);

            const float held = pushMin (req);
            env = std::min (held, env + relCoef * (1.0f - env));

            boxSum += (double) env - box[(size_t) boxPos];
            box[(size_t) boxPos] = env;
            boxPos = (boxPos + 1) % win;
            if (++sinceRecompute >= 65536) recomputeBox();
            const float g = std::min (1.0f, (float) (boxSum / (double) win));

            const float dl = delay[0][(size_t) delayPos], dr = delay[1][(size_t) delayPos];
            delay[0][(size_t) delayPos] = l[i];
            delay[1][(size_t) delayPos] = r[i];
            delayPos = (delayPos + 1) % (win - 1 > 0 ? win - 1 : 1);

            l[i] = dl * g;
            if (r != l) r[i] = dr * g;
            minGain = std::min (minGain, g);
        }
        return minGain < 1.0f ? -20.0f * std::log10 (minGain) : 0.0f;
    }

    float pushMin (float v)
    {
        while (size > 0 && dqVal[(size_t) ((tail - 1 + cap) % cap)] >= v)
        {
            tail = (tail - 1 + cap) % cap;
            --size;
        }
        dqVal[(size_t) tail] = v;
        dqIdx[(size_t) tail] = count;
        tail = (tail + 1) % cap;
        ++size;
        while (dqIdx[(size_t) head] <= count - win)
        {
            head = (head + 1) % cap;
            --size;
        }
        ++count;
        return dqVal[(size_t) head];
    }

    void recomputeBox()
    {
        boxSum = 0.0;
        for (double b : box) boxSum += b;
        sinceRecompute = 0;
    }

    double sr = 192000.0;
    int win = 2, cap = 3;
    std::vector<float> dqVal;
    std::vector<long long> dqIdx;
    int head = 0, tail = 0, size = 0;
    long long count = 0;

    std::vector<double> box;
    double boxSum = 0.0;
    int boxPos = 0, sinceRecompute = 0;

    std::vector<float> delay[2];
    int delayPos = 0;
    std::vector<float> gainOut;

    float env = 1.0f, ceiling = 1.0f, relCoef = 0.001f;
};

//==============================================================================
// Etapa final de true peak (a la frecuencia original, después de bajar del sobremuestreo).
// Detecta los picos entre muestras con el mismo interpolador x4 que el medidor (BS.1770) y
// los controla con un limitador de lookahead corto. Corrige el overshoot del filtro de bajada.
class TruePeakStage
{
public:
    static constexpr int kAlign = 10;   // retardo del audio para alinearlo con la detección
    static constexpr int kHold = 7;

    void prepare (double sampleRate, int maxBlock)
    {
        coeffs = TruePeakMeter().coefficients();
        lim.prepare (sampleRate, std::max (4, (int) std::lround (0.0005 * sampleRate)), maxBlock);
        lim.setParams (1.0f, 30.0f);
        req.assign ((size_t) std::max (1, maxBlock), 1.0f);
        reset();
    }

    void reset()
    {
        for (auto& h : hist) h.fill (0.0f);
        for (auto& a : align) a.fill (0.0f);
        holdBuf.fill (1.0f);
        histPos = alignPos = holdPos = 0;
        lim.reset();
    }

    int getLatency() const { return kAlign + lim.getLatency(); }

    void setRelease (float ms) { releaseMs = ms; }

    // n <= maxBlock. l y r pueden ser el mismo puntero (mono).
    float process (float* l, float* r, int n, float ceilingLinear, bool active)
    {
        lim.setParams (1.0f, releaseMs);
        const bool mono = (l == r);
        for (int i = 0; i < n; ++i)
        {
            // estimación del pico real alrededor de la muestra (i - 8)
            histPos = (histPos + 1) % TruePeakMeter::kTapsPerPhase;
            hist[0][(size_t) histPos] = l[i];
            hist[1][(size_t) histPos] = r[i];
            float est = 0.0f;
            for (int ch = 0; ch < (mono ? 1 : 2); ++ch)
                for (int ph = 0; ph < TruePeakMeter::kPhases; ++ph)
                {
                    float y = 0.0f;
                    for (int j = 0; j < TruePeakMeter::kTapsPerPhase; ++j)
                        y += coeffs[(size_t) ph][(size_t) j]
                           * hist[(size_t) ch][(size_t) ((histPos - j + TruePeakMeter::kTapsPerPhase) % TruePeakMeter::kTapsPerPhase)];
                    est = std::max (est, std::fabs (y));
                }

            float rq = (active && est > ceilingLinear) ? ceilingLinear / est : 1.0f;

            // hold corto para cubrir la incertidumbre de alineación
            holdBuf[(size_t) holdPos] = rq;
            holdPos = (holdPos + 1) % kHold;
            for (float v : holdBuf) rq = std::min (rq, v);

            // audio retrasado kAlign muestras; su propio pico también cuenta
            const float dl = align[0][(size_t) alignPos], dr = align[1][(size_t) alignPos];
            align[0][(size_t) alignPos] = l[i];
            align[1][(size_t) alignPos] = r[i];
            alignPos = (alignPos + 1) % kAlign;
            const float sp = std::max (std::fabs (dl), std::fabs (dr));
            if (active && sp > ceilingLinear) rq = std::min (rq, ceilingLinear / sp);

            l[i] = dl;
            if (! mono) r[i] = dr;
            req[(size_t) i] = rq;
        }
        return lim.processWithRequirement (l, r, req.data(), n);
    }

private:
    std::array<std::array<float, TruePeakMeter::kTapsPerPhase>, TruePeakMeter::kPhases> coeffs {};
    std::array<std::array<float, TruePeakMeter::kTapsPerPhase>, 2> hist {};
    std::array<std::array<float, kAlign>, 2> align {};
    std::array<float, kHold> holdBuf {};
    int histPos = 0, alignPos = 0, holdPos = 0;
    std::vector<float> req;
    LookaheadLimiter lim;
    float releaseMs = 30.0f;
};
} // namespace orbita
