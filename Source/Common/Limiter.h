#pragma once

// Clipper y limitador con lookahead (pensados para correr sobremuestreados).
// - Limitador estéreo enlazado: mínimo deslizante (hold) + release + filtro de caja de la misma
//   longitud que el lookahead. Garantiza que ninguna muestra supere el techo (sin overshoot).
// - Memoria reservada en prepare(), nada de allocations en process().

#include <algorithm>
#include <cmath>
#include <vector>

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
        float minGain = 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const float peak = std::max (std::fabs (l[i]), std::fabs (r[i]));
            const float req = (active && peak > ceiling) ? ceiling / peak : 1.0f;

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

private:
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
} // namespace orbita
