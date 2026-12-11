#pragma once

// Análisis del tema para "Analizar y masterizar" (sin JUCE).
//  - El hilo de audio solo empuja muestras mono y la potencia del side a un ring buffer lock-free.
//  - El hilo de mensajes saca ventanas de 8192 muestras, calcula el espectro en tercios de octava
//    y guarda una fila por ventana (espectro + nivel), para luego quedarse con las partes fuertes
//    (los drops) y detectar secciones.
//  - Estilos con curva tonal objetivo y ajustes de cadena sugeridos.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>
#include "Fft.h"

namespace orbita
{
constexpr int kThirdBands = 31;   // 20 Hz .. 20 kHz

inline double thirdCentre (int b) { return 1000.0 * std::pow (2.0, (b - 17) / 3.0); }   // b = 17 -> 1 kHz

//==============================================================================
struct StyleProfile
{
    const char* name;
    int targetIndex;                          // índice en la lista de objetivos de loudness
    std::array<std::pair<float, float>, 7> curve;   // (Hz, dB) puntos de la curva tonal relativa
    float glueRatio, glueGr;                  // ratio y reducción buscada (dB)
    int satMode; float satDrive;              // 0 cinta, 1 válvula, 2 transistor
    float monoFreq, widthHigh;                // Hz, %
    float limiterRelease;                     // ms
};

inline const std::array<StyleProfile, 6> kStyles { {
    { "Psytrance Progresivo", 0, { { { 30, 3.0f }, { 60, 3.5f }, { 150, 1.0f }, { 400, -1.0f }, { 2000, 0.0f }, { 8000, 0.5f }, { 16000, 0.5f } } },
      2.0f, 1.5f, 0, 4.0f, 140.0f, 115.0f, 60.0f },
    { "Psytrance Full-On", 1, { { { 30, 2.5f }, { 60, 3.0f }, { 150, 1.0f }, { 400, -1.0f }, { 2000, 0.5f }, { 8000, 1.5f }, { 16000, 1.5f } } },
      2.5f, 2.0f, 2, 5.0f, 140.0f, 120.0f, 40.0f },
    { "Techno", 8, { { { 30, 2.5f }, { 60, 3.0f }, { 150, 1.0f }, { 400, -0.5f }, { 2000, -0.5f }, { 8000, -0.5f }, { 16000, -1.0f } } },
      2.0f, 1.5f, 0, 4.0f, 120.0f, 110.0f, 80.0f },
    { "House", 8, { { { 30, 1.5f }, { 60, 2.5f }, { 150, 1.0f }, { 400, 0.0f }, { 2000, 0.5f }, { 8000, 0.5f }, { 16000, 0.0f } } },
      2.0f, 1.5f, 1, 3.0f, 110.0f, 110.0f, 100.0f },
    { "Pop", 3, { { { 30, 0.0f }, { 60, 1.5f }, { 150, 0.5f }, { 400, -0.5f }, { 2000, 1.0f }, { 8000, 1.0f }, { 16000, 1.5f } } },
      2.0f, 1.0f, 1, 3.0f, 100.0f, 110.0f, 120.0f },
    { "Hip-Hop / Trap", 3, { { { 30, 3.0f }, { 60, 3.5f }, { 150, 1.0f }, { 400, -1.0f }, { 2000, 0.5f }, { 8000, 0.5f }, { 16000, 0.5f } } },
      2.0f, 1.0f, 1, 4.0f, 120.0f, 105.0f, 80.0f },
} };

// Curva objetivo de un estilo en el centro de una banda (interpolación en log-frecuencia).
inline double styleCurveDb (const StyleProfile& s, double f)
{
    const auto& c = s.curve;
    if (f <= c.front().first) return c.front().second;
    if (f >= c.back().first) return c.back().second;
    for (size_t i = 1; i < c.size(); ++i)
        if (f <= c[i].first)
        {
            const double t = std::log (f / c[i - 1].first) / std::log ((double) c[i].first / c[i - 1].first);
            return c[i - 1].second + t * (c[i].second - c[i - 1].second);
        }
    return 0.0;
}

//==============================================================================
class TrackAnalyzer
{
public:
    static constexpr int kFft = 8192, kRing = 1 << 17, kMaxFrames = 12000;

    struct Frame { std::array<float, kThirdBands> bands; float rmsDb; float sideRatio; };

    TrackAnalyzer()
    {
        ring.assign ((size_t) kRing, 0.0f);
        sideRing.assign ((size_t) kRing, 0.0f);
        frames.reserve ((size_t) kMaxFrames);
        fft.prepare (kFft);
        win.resize ((size_t) kFft);
        buf.resize ((size_t) kFft);
        for (int i = 0; i < kFft; ++i)
            win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * i / (kFft - 1)));
        scratch.resize ((size_t) kFft);
    }

    void prepare (double sampleRate) { sr = sampleRate; clear(); }

    // Message thread
    void clear()
    {
        frames.clear();
        readPos = writePos.load();
        hopFill = 0;
    }

    // Audio thread: mono = (L+R)/2, side = (L-R)/2. Si el ring se llena, se descarta (no bloquea).
    void push (const float* l, const float* r, int n)
    {
        if (! enabled.load (std::memory_order_relaxed)) return;
        int w = writePos.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            const float lv = l[i], rv = r != nullptr ? r[i] : l[i];
            ring[(size_t) w] = 0.5f * (lv + rv);
            sideRing[(size_t) w] = 0.5f * (lv - rv);
            w = (w + 1) & (kRing - 1);
        }
        writePos.store (w, std::memory_order_release);
    }

    std::atomic<bool> enabled { false };

    // Message thread: procesa lo que haya. Devuelve cuántas ventanas nuevas se agregaron.
    int pull()
    {
        const int w = writePos.load (std::memory_order_acquire);
        int added = 0;
        while (readPos != w)
        {
            scratch[(size_t) hopFill] = ring[(size_t) readPos];
            sideAcc += (double) sideRing[(size_t) readPos] * sideRing[(size_t) readPos];
            midAcc += (double) ring[(size_t) readPos] * ring[(size_t) readPos];
            readPos = (readPos + 1) & (kRing - 1);
            if (++hopFill == kFft)
            {
                analyseFrame();
                // solapamiento 50 %
                std::copy (scratch.begin() + kFft / 2, scratch.end(), scratch.begin());
                hopFill = kFft / 2;
                ++added;
            }
        }
        return added;
    }

    const std::vector<Frame>& getFrames() const { return frames; }
    double secondsAnalysed() const { return frames.size() * (kFft / 2) / sr; }

    // Segundos de audio "con música" (no silencio).
    double secondsWithSignal() const
    {
        int c = 0;
        for (auto& f : frames) c += f.rmsDb > -50.0f ? 1 : 0;
        return c * (kFft / 2) / sr;
    }

    struct Result
    {
        bool valid = false;
        std::array<float, kThirdBands> loudSpectrum {};   // dB, con inclinación +1.5 dB/oct, media 0 entre 100 Hz y 8 kHz
        float maxRmsDb = -100.0f, sideRatio = 0.0f;       // S²/M² en las partes fuertes
        int drops = 0, breaks = 0;
        float dropSeconds = 0.0f;
    };

    Result compute() const
    {
        Result r;
        if (frames.size() < 8) return r;
        float mx = -100.0f;
        for (auto& f : frames) mx = std::max (mx, f.rmsDb);
        r.maxRmsDb = mx;

        // espectro promedio de las ventanas fuertes (a menos de 6 dB del máximo)
        std::array<double, kThirdBands> acc {};
        double side = 0.0;
        int n = 0;
        for (auto& f : frames)
            if (f.rmsDb >= mx - 6.0f)
            {
                for (int b = 0; b < kThirdBands; ++b) acc[(size_t) b] += std::pow (10.0, f.bands[(size_t) b] / 10.0);
                side += f.sideRatio;
                ++n;
            }
        if (n == 0) return r;
        double mean = 0.0; int mc = 0;
        for (int b = 0; b < kThirdBands; ++b)
        {
            const double f = thirdCentre (b);
            const double db = 10.0 * std::log10 (acc[(size_t) b] / n + 1.0e-20) + 1.5 * std::log2 (f / 1000.0);
            r.loudSpectrum[(size_t) b] = (float) db;
            if (f >= 100.0 && f <= 8000.0) { mean += db; ++mc; }
        }
        for (auto& v : r.loudSpectrum) v -= (float) (mean / std::max (1, mc));
        r.sideRatio = (float) (side / n);

        // secciones: nivel suavizado (~2 s); drop >= max-4 dB, break < max-9 dB
        const int smooth = std::max (1, (int) std::lround (2.0 * sr / (kFft / 2)));
        int state = 0;   // 0 ninguno, 1 drop, -1 break
        int dropFrames = 0;
        for (size_t i = 0; i < frames.size(); ++i)
        {
            double s = 0.0; int c = 0;
            for (size_t j = i >= (size_t) smooth ? i - (size_t) smooth + 1 : 0; j <= i; ++j) { s += std::pow (10.0, frames[j].rmsDb / 10.0); ++c; }
            const double lv = 10.0 * std::log10 (s / c + 1.0e-20);
            if (lv >= mx - 4.0) { if (state != 1) { ++r.drops; state = 1; } ++dropFrames; }
            else if (lv < mx - 9.0 && lv > -50.0) { if (state != -1) { ++r.breaks; state = -1; } }
        }
        r.dropSeconds = (float) (dropFrames * (kFft / 2) / sr);
        r.valid = true;
        return r;
    }

private:
    void analyseFrame()
    {
        double e = 0.0;
        for (int i = 0; i < kFft; ++i)
        {
            const float x = scratch[(size_t) i];
            e += (double) x * x;
            buf[(size_t) i] = { x * win[(size_t) i], 0.0f };
        }
        Frame fr {};
        fr.rmsDb = (float) (10.0 * std::log10 (e / kFft + 1.0e-20) + 3.0103);
        fr.sideRatio = (float) (sideAcc / (midAcc + 1.0e-20));
        sideAcc = midAcc = 0.0;
        if (frames.size() >= (size_t) kMaxFrames) return;

        fft.transform (buf.data(), false);
        const double binHz = sr / kFft;
        for (int b = 0; b < kThirdBands; ++b)
        {
            const double fc = thirdCentre (b), lo = fc / std::pow (2.0, 1.0 / 6.0), hi = fc * std::pow (2.0, 1.0 / 6.0);
            int k0 = std::max (1, (int) std::ceil (lo / binHz)), k1 = std::min (kFft / 2 - 1, (int) std::floor (hi / binHz));
            double p = 0.0;
            if (k1 < k0)
            {
                const int k = std::clamp ((int) std::lround (fc / binHz), 1, kFft / 2 - 1);
                p = std::norm (buf[(size_t) k]) * (hi - lo) / binHz;
            }
            else
                for (int k = k0; k <= k1; ++k) p += std::norm (buf[(size_t) k]);
            fr.bands[(size_t) b] = (float) (10.0 * std::log10 (p / ((double) kFft * kFft) + 1.0e-20));
        }
        frames.push_back (fr);
    }

    double sr = 48000.0;
    std::vector<float> ring, sideRing, win, scratch;
    std::vector<std::complex<float>> buf;
    std::atomic<int> writePos { 0 };
    int readPos = 0, hopFill = 0;
    double sideAcc = 0.0, midAcc = 0.0;
    std::vector<Frame> frames;
    Fft fft;
};
} // namespace orbita
