#pragma once

// Analizador de espectro: el hilo de audio solo copia muestras a una cola sin bloqueo;
// la FFT y los promedios corren en el hilo de mensajes.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <cmath>
#include "../Network.h"

namespace satelite::dsp
{
class Analyzer
{
public:
    static constexpr int kOrder = 12, kSize = 1 << kOrder, kBins = kSize / 2 + 1, kHop = kSize / 2;

    Analyzer() : fft (kOrder), window ((size_t) kSize, juce::dsp::WindowingFunction<float>::hann, false)
    {
        fifoData.assign (1 << 16, 0.0f);
        ring.assign ((size_t) kSize, 0.0f);
        work.assign ((size_t) kSize * 2, 0.0f);
        avg.assign ((size_t) kBins, 0.0);
        recent.assign ((size_t) kBins, 0.0);
    }

    void prepare (double sampleRate) { sr = sampleRate; reset(); }

    void reset() { resetRequested.store (true); }

    // hilo de audio
    void push (const float* const* ch, int numCh, int n)
    {
        int s1, z1, s2, z2;
        fifo.prepareToWrite (n, s1, z1, s2, z2);
        auto put = [&] (int start, int size, int off)
        {
            for (int i = 0; i < size; ++i)
            {
                float v = ch[0][off + i];
                if (numCh > 1) v = 0.5f * (v + ch[1][off + i]);
                fifoData[(size_t) (start + i)] = v;
            }
        };
        put (s1, z1, 0);
        put (s2, z2, z1);
        fifo.finishedWrite (z1 + z2);
    }

    // hilo de mensajes: procesa lo acumulado. Devuelve true si hubo FFT nuevas.
    bool update()
    {
        if (resetRequested.exchange (false))
        {
            std::fill (avg.begin(), avg.end(), 0.0);
            std::fill (recent.begin(), recent.end(), 0.0);
            frames = 0;
        }
        bool any = false;
        int s1, z1, s2, z2;
        const int ready = fifo.getNumReady();
        fifo.prepareToRead (ready, s1, z1, s2, z2);
        auto take = [&] (int start, int size)
        {
            for (int i = 0; i < size; ++i)
            {
                ring[(size_t) ringPos] = fifoData[(size_t) (start + i)];
                ringPos = (ringPos + 1) % kSize;
                if (++sinceHop >= kHop) { sinceHop = 0; runFft(); any = true; }
            }
        };
        take (s1, z1);
        take (s2, z2);
        fifo.finishedRead (z1 + z2);
        return any;
    }

    // Promedio de largo plazo en dB por bin (potencia), con inclinación opcional de dB/oct
    float binDb (int bin, bool longTerm = true) const
    {
        const auto& a = longTerm ? avg : recent;
        const double p = longTerm ? (frames > 0 ? a[(size_t) bin] / (double) frames : 0.0) : a[(size_t) bin];
        return p > 1.0e-20 ? (float) (10.0 * std::log10 (p)) : -200.0f;
    }

    double binHz (int bin) const { return bin * sr / kSize; }
    int hzToBin (double hz) const { return juce::jlimit (0, kBins - 1, (int) std::lround (hz * kSize / sr)); }
    long long numFrames() const { return frames; }

    // Nivel en dB de una banda [lo, hi] (suma de potencia, promedio de largo plazo)
    float bandDb (double lo, double hi, bool longTerm = true) const
    {
        double e = 0.0;
        for (int b = juce::jmax (1, hzToBin (lo)); b <= hzToBin (hi); ++b)
        {
            const auto& a = longTerm ? avg : recent;
            e += longTerm ? (frames > 0 ? a[(size_t) b] / (double) frames : 0.0) : a[(size_t) b];
        }
        return e > 1.0e-20 ? (float) (10.0 * std::log10 (e)) : -200.0f;
    }

    // Frecuencia por debajo de la cual queda la fracción 'frac' de la energía total (20 Hz..20 kHz)
    double cumulativeHz (double frac) const
    {
        double tot = 0.0;
        const int b0 = hzToBin (20.0), b1 = hzToBin (juce::jmin (20000.0, sr * 0.49));
        for (int b = b0; b <= b1; ++b) tot += avg[(size_t) b];
        if (tot <= 0.0) return 0.0;
        double acc = 0.0;
        for (int b = b0; b <= b1; ++b)
        {
            acc += avg[(size_t) b];
            if (acc >= frac * tot) return binHz (b);
        }
        return binHz (b1);
    }

    // 32 bandas para la Red
    void fillBands (std::array<std::atomic<float>, satelite::kBands>& out, bool longTerm = true) const
    {
        for (int k = 0; k < satelite::kBands; ++k)
        {
            const double c = satelite::bandCentreHz (k), lo = c / 1.122, hi = c * 1.122;
            out[(size_t) k].store (bandDb (lo, hi, longTerm));
        }
    }

private:
    void runFft()
    {
        for (int i = 0; i < kSize; ++i)
            work[(size_t) i] = ring[(size_t) ((ringPos + i) % kSize)];
        window.multiplyWithWindowingTable (work.data(), (size_t) kSize);
        fft.performFrequencyOnlyForwardTransform (work.data(), true);
        const double norm = 2.0 / (kSize * 0.5);   // ventana de Hann: ganancia coherente 0,5
        for (int b = 0; b < kBins; ++b)
        {
            const double m = work[(size_t) b] * norm;
            const double p = m * m;
            avg[(size_t) b] += p;
            recent[(size_t) b] += 0.25 * (p - recent[(size_t) b]);
        }
        ++frames;
    }

    juce::dsp::FFT fft;
    juce::dsp::WindowingFunction<float> window;
    juce::AbstractFifo fifo { 1 << 16 };
    std::vector<float> fifoData, ring, work;
    std::vector<double> avg, recent;
    int ringPos = 0, sinceHop = 0;
    long long frames = 0;
    double sr = 48000.0;
    std::atomic<bool> resetRequested { false };
};
} // namespace satelite::dsp
