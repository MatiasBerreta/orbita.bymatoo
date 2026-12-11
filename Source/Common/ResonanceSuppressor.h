#pragma once

// Supresor de resonancias automático (STFT): compara cada bin con su entorno (~1/7 de octava)
// y atenúa solo los picos angostos que sobresalen más que el umbral. Mismo recorte en L y R
// (no mueve la imagen). Con profundidad 0 o apagado, reconstruye la señal exacta (misma latencia).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>
#include "Fft.h"

namespace orbita
{
class ResonanceSuppressor
{
public:
    static int fftSizeFor (double sr) { return sr <= 50000.0 ? 2048 : (sr <= 100000.0 ? 4096 : 8192); }

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        N = fftSizeFor (sr);
        hop = N / 4;
        fft.prepare (N);
        win.resize ((size_t) N);
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
        for (int ch = 0; ch < 2; ++ch)
        {
            inBuf[(size_t) ch].assign ((size_t) N, 0.0f);
            outBuf[(size_t) ch].assign ((size_t) N, 0.0f);
            spec[(size_t) ch].assign ((size_t) N, {});
        }
        const int bins = N / 2 + 1;
        db.assign ((size_t) bins, 0.0f);
        prefix.assign ((size_t) bins + 1, 0.0);
        cut.assign ((size_t) bins, 0.0f);
        display.assign ((size_t) bins, 0.0f);
        reset();
    }

    void reset()
    {
        for (auto& b : inBuf) std::fill (b.begin(), b.end(), 0.0f);
        for (auto& b : outBuf) std::fill (b.begin(), b.end(), 0.0f);
        std::fill (cut.begin(), cut.end(), 0.0f);
        pos = 0;
        hopCount = 0;
    }

    int getLatency() const { return N; }
    int getFftSize() const { return N; }
    double getSampleRate() const { return sr; }

    void setParams (bool enabled, float depthDb, float thresholdDb)
    {
        on = enabled;
        depth = depthDb;
        thresh = thresholdDb;
    }

    // l y r pueden ser el mismo puntero (mono)
    void process (float* l, float* r, int n)
    {
        const bool mono = (l == r);
        for (int i = 0; i < n; ++i)
        {
            inBuf[0][(size_t) pos] = l[i];
            inBuf[1][(size_t) pos] = r[i];
            const float yl = outBuf[0][(size_t) pos], yr = outBuf[1][(size_t) pos];
            outBuf[0][(size_t) pos] = 0.0f;
            outBuf[1][(size_t) pos] = 0.0f;
            l[i] = yl;
            if (! mono) r[i] = yr;
            pos = (pos + 1) % N;

            if (++hopCount >= hop)
            {
                hopCount = 0;
                processFrame (mono ? 1 : 2);
            }
        }
    }

    std::atomic<float> maxCutDb { 0.0f };
    std::atomic<float> maxCutHz { 0.0f };
    std::vector<float> display;   // recorte por bin (dB), solo para la interfaz

private:
    void processFrame (int numCh)
    {
        // pos apunta a la muestra más vieja del bloque de N
        for (int ch = 0; ch < numCh; ++ch)
            for (int k = 0; k < N; ++k)
            {
                const int idx = (pos + k) % N;
                spec[(size_t) ch][(size_t) k] = { inBuf[(size_t) ch][(size_t) idx] * win[(size_t) k], 0.0f };
            }
        for (int ch = 0; ch < numCh; ++ch)
            fft.transform (spec[(size_t) ch].data(), false);

        const int bins = N / 2 + 1;
        const double binHz = sr / N;
        float frameMax = -200.0f;
        for (int k = 0; k < bins; ++k)
        {
            double p = 0.0;
            for (int ch = 0; ch < numCh; ++ch) p += std::norm (spec[(size_t) ch][(size_t) k]);
            db[(size_t) k] = (float) (10.0 * std::log10 (p + 1.0e-20));
            frameMax = std::max (frameMax, db[(size_t) k]);
        }
        prefix[0] = 0.0;
        for (int k = 0; k < bins; ++k) prefix[(size_t) k + 1] = prefix[(size_t) k] + db[(size_t) k];

        float worst = 0.0f, worstHz = 0.0f;
        for (int k = 0; k < bins; ++k)
        {
            const double f = k * binHz;
            float target = 0.0f;
            if (on && depth > 0.0f && f > 180.0 && f < 18000.0 && db[(size_t) k] > frameMax - 60.0f)
            {
                const int h = std::max (2, (int) std::lround (k * 0.1));
                const int a = std::max (0, k - h), b = std::min (bins - 1, k + h);
                const double local = (prefix[(size_t) b + 1] - prefix[(size_t) a]) / (double) (b - a + 1);
                const float excess = (float) (db[(size_t) k] - local) - thresh;
                if (excess > 0.0f)
                {
                    target = std::min (depth, excess);
                    // entrada y salida suave del rango de trabajo
                    if (f < 300.0) target *= (float) ((f - 180.0) / 120.0);
                }
            }
            float& c = cut[(size_t) k];
            c += (target > c ? 0.6f : 0.12f) * (target - c);
            display[(size_t) k] = c;
            if (c > worst) { worst = c; worstHz = (float) f; }

            const float g = std::pow (10.0f, -c / 20.0f);
            for (int ch = 0; ch < numCh; ++ch)
            {
                spec[(size_t) ch][(size_t) k] *= g;
                if (k > 0 && k < N / 2) spec[(size_t) ch][(size_t) (N - k)] *= g;
            }
        }
        maxCutDb.store (worst);
        maxCutHz.store (worstHz);

        for (int ch = 0; ch < numCh; ++ch)
            fft.transform (spec[(size_t) ch].data(), true);

        // síntesis: ventana raíz de Hann, 75 % de solapamiento -> suma 2, más el 1/N de la IFFT
        const float scale = 0.5f / (float) N;
        for (int ch = 0; ch < numCh; ++ch)
            for (int k = 0; k < N; ++k)
            {
                const int idx = (pos + k) % N;
                outBuf[(size_t) ch][(size_t) idx] += spec[(size_t) ch][(size_t) k].real() * win[(size_t) k] * scale;
            }
        if (numCh == 1)
            std::copy (outBuf[0].begin(), outBuf[0].end(), outBuf[1].begin());
    }

    double sr = 48000.0;
    int N = 2048, hop = 512, pos = 0, hopCount = 0;
    Fft fft;
    std::vector<float> win;
    std::array<std::vector<float>, 2> inBuf, outBuf;
    std::array<std::vector<std::complex<float>>, 2> spec;
    std::vector<float> db, cut;
    std::vector<double> prefix;
    bool on = false;
    float depth = 6.0f, thresh = 6.0f;
};
} // namespace orbita
