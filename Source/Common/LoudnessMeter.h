#pragma once

// Medidor de loudness ITU-R BS.1770-4 / EBU R128 (Tech 3341 y 3342).
// - Ponderación K (pre-filtro + RLB) calculada para cualquier sample rate.
// - Momentáneo (400 ms), corto plazo (3 s), integrado con gating absoluto y relativo, LRA.
// - Memoria constante (histogramas de 0,1 LU): apto para el hilo de audio, sin allocations en process().

#include <array>
#include <atomic>
#include <cmath>
#include <limits>

namespace orbita
{
class LoudnessMeter
{
public:
    static constexpr float kSilence = -100.0f;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        designKWeighting();
        samplesPerBlock = (int) std::lround (sampleRate / 10.0);   // 100 ms
        resetAll();
    }

    // Borra el integrado, el LRA y los máximos (el momentáneo/corto plazo siguen).
    void resetIntegrated()
    {
        gatingHist.fill ({});
        lraHist.fill (0);
        maxMomentary.store (kSilence);
        maxShortTerm.store (kSilence);
        integrated.store (kSilence);
        lra.store (0.0f);
    }

    void resetAll()
    {
        for (auto& c : chans) { c.pre.clear(); c.rlb.clear(); }
        blockAcc = 0.0;
        blockFill = 0;
        blocks.fill (0.0);
        blockPos = 0;
        blocksSeen = 0;
        momentary.store (kSilence);
        shortTerm.store (kSilence);
        resetIntegrated();
    }

    // Canales: 1 (mono) o 2 (L/R, peso 1 cada uno).
    void process (const float* const* channels, int numChannels, int numSamples)
    {
        numChannels = numChannels > 2 ? 2 : numChannels;
        for (int i = 0; i < numSamples; ++i)
        {
            double sum = 0.0;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto& c = chans[(size_t) ch];
                const double y = c.rlb.process (c.pre.process ((double) channels[ch][i]));
                sum += y * y;
            }
            blockAcc += sum;

            if (++blockFill >= samplesPerBlock)
                finishBlock();
        }
    }

    // Lecturas (cualquier hilo)
    std::atomic<float> momentary { kSilence }, shortTerm { kSilence }, integrated { kSilence };
    std::atomic<float> lra { 0.0f };
    std::atomic<float> maxMomentary { kSilence }, maxShortTerm { kSilence };

    static double energyToLufs (double e) { return e > 0.0 ? -0.691 + 10.0 * std::log10 (e) : (double) kSilence; }
    static double lufsToEnergy (double l) { return std::pow (10.0, (l + 0.691) / 10.0); }

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() { z1 = z2 = 0.0; }
    };

    struct Channel { Biquad pre, rlb; };

    void designKWeighting()
    {
        const double pi = 3.14159265358979323846;

        // Etapa 1: high shelf (efecto de la cabeza)
        {
            const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
            const double K  = std::tan (pi * f0 / sr);
            const double Vh = std::pow (10.0, G / 20.0);
            const double Vb = std::pow (Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            for (auto& c : chans)
            {
                c.pre.b0 = (Vh + Vb * K / Q + K * K) / a0;
                c.pre.b1 = 2.0 * (K * K - Vh) / a0;
                c.pre.b2 = (Vh - Vb * K / Q + K * K) / a0;
                c.pre.a1 = 2.0 * (K * K - 1.0) / a0;
                c.pre.a2 = (1.0 - K / Q + K * K) / a0;
            }
        }
        // Etapa 2: high-pass RLB
        {
            const double f0 = 38.13547087602444, Q = 0.5003270373238773;
            const double K  = std::tan (pi * f0 / sr);
            const double a0 = 1.0 + K / Q + K * K;
            for (auto& c : chans)
            {
                c.rlb.b0 = 1.0; c.rlb.b1 = -2.0; c.rlb.b2 = 1.0;
                c.rlb.a1 = 2.0 * (K * K - 1.0) / a0;
                c.rlb.a2 = (1.0 - K / Q + K * K) / a0;
            }
        }
    }

    // Histograma: bins de 0,1 LU entre -70 y +5 LUFS
    static constexpr double kHistMin = -70.0, kHistStep = 0.1;
    static constexpr int kBins = 750;

    struct GateBin { double energy = 0.0; long long count = 0; };

    static int binFor (double lufs)
    {
        const int b = (int) std::floor ((lufs - kHistMin) / kHistStep);
        return b < 0 ? -1 : (b >= kBins ? kBins - 1 : b);
    }

    void finishBlock()
    {
        blocks[(size_t) blockPos] = blockAcc / (double) samplesPerBlock;
        blockPos = (blockPos + 1) % (int) blocks.size();
        blockAcc = 0.0;
        blockFill = 0;
        ++blocksSeen;

        auto meanOfLast = [this] (int n)
        {
            double e = 0.0;
            for (int k = 1; k <= n; ++k)
                e += blocks[(size_t) ((blockPos - k + (int) blocks.size()) % (int) blocks.size())];
            return e / (double) n;
        };

        // Momentáneo: 4 bloques de 100 ms. Es también el bloque de gating (75 % de solapamiento).
        if (blocksSeen >= 4)
        {
            const double e = meanOfLast (4);
            const double l = energyToLufs (e);
            momentary.store ((float) l);
            if (l > maxMomentary.load()) maxMomentary.store ((float) l);

            if (l > kHistMin)
            {
                const int b = binFor (l);
                gatingHist[(size_t) b].energy += e;
                gatingHist[(size_t) b].count += 1;
            }
            updateIntegrated();
        }

        // Corto plazo: 30 bloques (3 s)
        if (blocksSeen >= 30)
        {
            const double e = meanOfLast (30);
            const double l = energyToLufs (e);
            shortTerm.store ((float) l);
            if (l > maxShortTerm.load()) maxShortTerm.store ((float) l);

            if (l > kHistMin)
                lraHist[(size_t) binFor (l)] += 1;
            updateLra();
        }
    }

    void updateIntegrated()
    {
        double e = 0.0; long long n = 0;
        for (const auto& b : gatingHist) { e += b.energy; n += b.count; }
        if (n == 0) { integrated.store (kSilence); return; }

        const double relGate = energyToLufs (e / (double) n) - 10.0;
        const int startBin = binFor (relGate);

        e = 0.0; n = 0;
        for (int b = startBin < 0 ? 0 : startBin; b < kBins; ++b)
        {
            e += gatingHist[(size_t) b].energy;
            n += gatingHist[(size_t) b].count;
        }
        integrated.store (n > 0 ? (float) energyToLufs (e / (double) n) : kSilence);
    }

    void updateLra()
    {
        // gate relativo -20 LU sobre la media (en energía) de los valores de corto plazo
        double e = 0.0; long long n = 0;
        for (int b = 0; b < kBins; ++b)
        {
            const long long c = lraHist[(size_t) b];
            if (c == 0) continue;
            e += (double) c * lufsToEnergy (kHistMin + ((double) b + 0.5) * kHistStep);
            n += c;
        }
        if (n == 0) { lra.store (0.0f); return; }

        const double gate = energyToLufs (e / (double) n) - 20.0;
        const int startBin = binFor (gate) < 0 ? 0 : binFor (gate);

        long long total = 0;
        for (int b = startBin; b < kBins; ++b) total += lraHist[(size_t) b];
        if (total < 2) { lra.store (0.0f); return; }

        auto percentile = [&] (double p)
        {
            const long long target = (long long) std::floor (p * (double) (total - 1));
            long long acc = 0;
            for (int b = startBin; b < kBins; ++b)
            {
                acc += lraHist[(size_t) b];
                if (acc > target) return kHistMin + ((double) b + 0.5) * kHistStep;
            }
            return kHistMin + (double) kBins * kHistStep;
        };

        lra.store ((float) (percentile (0.95) - percentile (0.10)));
    }

    double sr = 48000.0;
    int samplesPerBlock = 4800;
    std::array<Channel, 2> chans;

    double blockAcc = 0.0;
    int blockFill = 0;
    std::array<double, 30> blocks {};
    int blockPos = 0;
    long long blocksSeen = 0;

    std::array<GateBin, kBins> gatingHist {};
    std::array<long long, kBins> lraHist {};
};
} // namespace orbita
