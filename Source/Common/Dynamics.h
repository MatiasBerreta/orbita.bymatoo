#pragma once

// Dinámica de mastering (sin dependencias de JUCE, sin allocations en process()):
//  1. Transient shaper (ataque / sustain)
//  2. Multibanda 3-5 bandas con crossover de fase lineal (máscaras complementarias en STFT:
//     la suma de las bandas reconstruye la señal exacta), compresión hacia abajo y hacia arriba,
//     en Stereo enlazado o Mid/Side
//  3. De-esser (banda dinámica o shelf ancho)
//  4. Glue (compresor de bus, sidechain sin graves cuando el anti-bombeo está activo)
//  5. Mezcla paralela (dry alineado con la latencia del crossover)
// Anti-bombeo: si la reducción oscila más de 2 dB en medio segundo, alarga el release (hasta x3).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>
#include "Fft.h"
#include "EqEngine.h"

namespace orbita
{
inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

//==============================================================================
struct CompSettings
{
    float threshold = -20.0f, ratio = 2.0f, attackMs = 10.0f, releaseMs = 120.0f, makeupDb = 0.0f;
    float upwardDb = 0.0f;   // compresión hacia arriba: realce máximo de las partes bajas
    float kneeDb = 6.0f;
};

// Calcula la ganancia (dB) a partir del nivel RMS de la señal de detección.
class GainComputer
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        rmsCoef = 1.0 - std::exp (-1.0 / (0.005 * sr));
        pumpDecay = 6.0 / sr;   // las referencias de oscilación caen 6 dB/s
        reset();
    }

    void reset() { power = 0.0; gr = 0.0; up = 0.0; grHi = grLo = 0.0; relScale = 1.0; }

    void set (const CompSettings& s, bool antiPump)
    {
        cs = s;
        anti = antiPump;
        att = 1.0 - std::exp (-1.0 / (std::max (0.05, (double) s.attackMs) * 0.001 * sr));
        relBase = std::max (5.0, (double) s.releaseMs) * 0.001 * sr;
    }

    // x2 = potencia instantánea de la señal de detección. Devuelve la ganancia total en dB.
    double tick (double x2)
    {
        power += rmsCoef * (x2 - power);
        const double level = 10.0 * std::log10 (power + 1.0e-20) + 3.0103;   // nivel de pico de un seno equivalente

        // curva estática con rodilla suave
        const double over = level - cs.threshold, k = cs.kneeDb, slope = 1.0 / std::max (1.0, (double) cs.ratio) - 1.0;
        double target = 0.0;
        if (over > k * 0.5) target = slope * over;
        else if (over > -k * 0.5) target = slope * (over + k * 0.5) * (over + k * 0.5) / (2.0 * k);

        const double rel = 1.0 - std::exp (-1.0 / (relBase * relScale));
        gr += (target < gr ? att : rel) * (target - gr);

        // compresión hacia arriba: entre (umbral - 12 dB) y -60 dBFS
        double upTarget = 0.0;
        const double upThr = cs.threshold - 12.0;
        if (cs.upwardDb > 0.0f && level < upThr && level > -60.0)
            upTarget = std::min ((double) cs.upwardDb, (upThr - level) * 0.5);
        up += (upTarget > up ? rel : att) * (upTarget - up);

        // detector de bombeo
        grHi = std::max (gr, grHi - pumpDecay);
        grLo = std::min (gr, grLo + pumpDecay);
        const double pump = grHi - grLo;
        const double wantScale = anti && pump > 2.0 ? std::min (3.0, 1.0 + (pump - 2.0) * 0.5) : 1.0;
        relScale += 0.0005 * (wantScale - relScale);

        return gr + up + cs.makeupDb;
    }

    double reductionDb() const { return -gr; }
    double pumpDb() const { return grHi - grLo; }

private:
    double sr = 48000.0, rmsCoef = 0.01, att = 0.01, relBase = 5000.0, relScale = 1.0, pumpDecay = 0.0001;
    double power = 0.0, gr = 0.0, up = 0.0, grHi = 0.0, grLo = 0.0;
    CompSettings cs;
    bool anti = false;
};

//==============================================================================
// Separador en bandas por STFT con máscaras complementarias (fase lineal, latencia = N).
class BandSplitter
{
public:
    static constexpr int kMaxBands = 5;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        N = sr <= 50000.0 ? 4096 : (sr <= 100000.0 ? 8192 : 16384);
        hop = N / 4;
        fft.prepare (N);
        win.resize ((size_t) N);
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < N; ++i) win[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
        for (auto& b : in) b.assign ((size_t) N, 0.0f);
        for (auto& ch : out) for (auto& b : ch) b.assign ((size_t) N, 0.0f);
        for (auto& s : spec) s.assign ((size_t) N, {});
        work.assign ((size_t) N, {});
        for (auto& m : masks) m.assign ((size_t) N / 2 + 1, 0.0f);
        prevLow.assign ((size_t) N / 2 + 1, 0.0f);
        lastX.fill (-1.0f);
        lastBands = -1;
        reset();
    }

    void reset()
    {
        for (auto& b : in) std::fill (b.begin(), b.end(), 0.0f);
        for (auto& ch : out) for (auto& b : ch) std::fill (b.begin(), b.end(), 0.0f);
        pos = hopCount = 0;
    }

    int getLatency() const { return N; }

    void setCrossovers (int numBands, const std::array<float, kMaxBands - 1>& x)
    {
        if (numBands == lastBands && x == lastX) return;
        bands = std::clamp (numBands, 1, kMaxBands);
        lastBands = numBands;
        lastX = x;
        const double pi = 3.14159265358979323846, width = 0.5;   // transición de media octava
        const int bins = N / 2 + 1;
        std::fill (prevLow.begin(), prevLow.end(), 0.0f);
        for (int b = 0; b < bands; ++b)
        {
            for (int k = 0; k < bins; ++k)
            {
                float low = 1.0f;
                if (b < bands - 1)
                {
                    const double f = std::max (1.0, k * sr / N);
                    const double t = std::clamp (std::log2 (f / std::max (20.0f, x[(size_t) b])) / width, -0.5, 0.5);
                    low = (float) (0.5 - 0.5 * std::sin (pi * t));
                }
                masks[(size_t) b][(size_t) k] = low - prevLow[(size_t) k];
                prevLow[(size_t) k] = low;
            }
        }
    }

    int getNumBands() const { return bands; }

    // Empuja una muestra estéreo y devuelve las bandas de la muestra de salida (retrasada N).
    void tick (float l, float r, std::array<std::array<float, kMaxBands>, 2>& bandOut)
    {
        in[0][(size_t) pos] = l;
        in[1][(size_t) pos] = r;
        for (int ch = 0; ch < 2; ++ch)
            for (int b = 0; b < bands; ++b)
            {
                auto& o = out[(size_t) ch][(size_t) b];
                bandOut[(size_t) ch][(size_t) b] = o[(size_t) pos];
                o[(size_t) pos] = 0.0f;
            }
        pos = (pos + 1) % N;
        if (++hopCount >= hop)
        {
            hopCount = 0;
            frame();
        }
    }

private:
    void frame()
    {
        const float scale = 0.5f / (float) N;
        const int bins = N / 2 + 1;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& s = spec[(size_t) ch];
            for (int k = 0; k < N; ++k)
                s[(size_t) k] = { in[(size_t) ch][(size_t) ((pos + k) % N)] * win[(size_t) k], 0.0f };
            fft.transform (s.data(), false);

            for (int b = 0; b < bands; ++b)
            {
                const auto& m = masks[(size_t) b];
                for (int k = 0; k < bins; ++k)
                {
                    work[(size_t) k] = s[(size_t) k] * m[(size_t) k];
                    if (k > 0 && k < N / 2) work[(size_t) (N - k)] = s[(size_t) (N - k)] * m[(size_t) k];
                }
                fft.transform (work.data(), true);
                auto& o = out[(size_t) ch][(size_t) b];
                for (int k = 0; k < N; ++k)
                    o[(size_t) ((pos + k) % N)] += work[(size_t) k].real() * win[(size_t) k] * scale;
            }
        }
    }

    double sr = 48000.0;
    int N = 4096, hop = 1024, pos = 0, hopCount = 0, bands = 3, lastBands = -1;
    Fft fft;
    std::vector<float> win;
    std::array<std::vector<float>, 2> in;
    std::array<std::array<std::vector<float>, kMaxBands>, 2> out;
    std::array<std::vector<std::complex<float>>, 2> spec;
    std::vector<std::complex<float>> work;
    std::array<std::vector<float>, kMaxBands> masks;
    std::vector<float> prevLow;
    std::array<float, kMaxBands - 1> lastX {};
};

//==============================================================================
class TransientShaper
{
public:
    void prepare (double sr)
    {
        auto c = [sr] (double ms) { return 1.0 - std::exp (-1.0 / (ms * 0.001 * sr)); };
        pre = c (4.0); fastA = c (1.0); slowA = c (30.0); relShort = c (60.0); relLong = c (300.0); smooth = c (2.0);
        reset();
    }
    void reset() { pw = 0.0; e1 = e2 = e3 = e4 = -120.0; g = 0.0; }

    // attack / sustain en -1..+1. Devuelve la ganancia lineal para esta muestra.
    // Los seguidores trabajan en dB sobre la potencia suavizada: en régimen estable convergen
    // al mismo valor (ganancia 0 dB) y solo difieren en ataques (rápido vs lento) y colas.
    float tick (float l, float r, float attack, float sustain)
    {
        pw += pre * (std::max ((double) l * l, (double) r * r) - pw);
        const double lv = 10.0 * std::log10 (pw + 1.0e-12);
        auto follow = [lv] (double& e, double up, double down) { e += (lv > e ? up : down) * (lv - e); };
        follow (e1, fastA, relShort);
        follow (e2, slowA, relShort);
        follow (e3, fastA, relLong);
        follow (e4, fastA, relShort);
        const double trans = std::clamp (e1 - e2, 0.0, 12.0);
        const double sus = std::clamp (e3 - e4, 0.0, 12.0);
        const double target = std::clamp (attack * trans + sustain * sus, -12.0, 12.0);
        g += smooth * (target - g);
        return (float) dbToGain (g);
    }

private:
    double pre = 0.01, fastA = 0.1, slowA = 0.01, relShort = 0.001, relLong = 0.0001, smooth = 0.01;
    double pw = 0, e1 = -120, e2 = -120, e3 = -120, e4 = -120, g = 0;
};

//==============================================================================
class DeEsser
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        att = 1.0 - std::exp (-1.0 / (0.001 * sr));
        rel = 1.0 - std::exp (-1.0 / (0.060 * sr));
        reset();
    }
    void reset() { det.reset(); for (auto& f : filt) f.reset(); env = 0.0; ctr = 0; cut = 0.0f; }

    void set (float freq, float thresholdDb, float rangeDb, bool wide)
    {
        f0 = freq; thr = thresholdDb; range = rangeDb; isWide = wide;
        det.set (freq, 1.5, sr);
    }

    void process (float* l, float* r, int n)
    {
        const bool mono = (l == r);
        for (int i = 0; i < n; ++i)
        {
            const double a = std::fabs (det.process (0.5 * (l[i] + r[i])));
            env += (a > env ? att : rel) * (a - env);
            if (ctr == 0)
            {
                const double level = 20.0 * std::log10 (env * 1.4142 + 1.0e-12);
                cut = (float) std::clamp ((level - thr) * 0.7, 0.0, (double) range);
                for (auto& f : filt) f.set (isWide ? BandType::highShelf : BandType::bell, f0, -cut, isWide ? 0.7 : 1.5, sr);
            }
            ctr = (ctr + 1) % 16;
            l[i] = (float) filt[0].process (l[i]);
            if (! mono) r[i] = (float) filt[1].process (r[i]);
        }
    }

    float currentCutDb() const { return cut; }

private:
    double sr = 48000.0, att = 0.1, rel = 0.001, env = 0.0;
    SvfBandpass det;
    std::array<SvfBand, 2> filt;
    float f0 = 6500.0f, thr = -24.0f, range = 6.0f, cut = 0.0f;
    bool isWide = false;
    int ctr = 0;
};

//==============================================================================
struct DynamicsSettings
{
    bool transOn = false;
    float transAttack = 0.0f, transSustain = 0.0f;   // -1..+1

    bool mbOn = false, midSide = false;
    int numBands = 4;
    std::array<float, BandSplitter::kMaxBands - 1> crossovers { 120.0f, 500.0f, 2500.0f, 8000.0f };
    std::array<CompSettings, BandSplitter::kMaxBands> bands {};

    bool deessOn = false, deessWide = false;
    float deessFreq = 6500.0f, deessThr = -24.0f, deessRange = 6.0f;

    bool glueOn = false;
    CompSettings glue {};

    bool antiPump = true;
    float mix = 1.0f;   // 0 = seco, 1 = todo procesado
};

class DynamicsEngine
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        splitter.prepare (sr);
        for (auto& ch : bandComp) for (auto& c : ch) c.prepare (sr);
        glueComp.prepare (sr);
        trans.prepare (sr);
        deess.prepare (sr);
        dry.assign ((size_t) splitter.getLatency(), {});
        hpCoef = 1.0 - std::exp (-2.0 * 3.14159265358979323846 * 90.0 / sr);
        reset();
    }

    void reset()
    {
        splitter.reset();
        for (auto& ch : bandComp) for (auto& c : ch) c.reset();
        glueComp.reset();
        trans.reset();
        deess.reset();
        std::fill (dry.begin(), dry.end(), std::array<float, 2> {});
        dryPos = 0;
        hp1 = hp2 = 0.0;
    }

    // El crossover de fase lineal agrega latencia (N muestras): solo está en la cadena
    // cuando la multibanda está activa. Se cambia desde el hilo de mensajes.
    int getLatency() const { return splitActive.load() ? splitter.getLatency() : 0; }
    void setSplitActive (bool on) { splitActive.store (on); }
    bool isSplitActive() const { return splitActive.load(); }

    void setSettings (const DynamicsSettings& s)
    {
        st = s;
        splitter.setCrossovers (s.numBands, s.crossovers);
        for (int b = 0; b < BandSplitter::kMaxBands; ++b)
            for (auto& ch : bandComp) ch[(size_t) b].set (s.bands[(size_t) b], s.antiPump);
        glueComp.set (s.glue, s.antiPump);
        deess.set (s.deessFreq, s.deessThr, s.deessRange, s.deessWide);
    }

    void process (float* l, float* r, int n)
    {
        const bool mono = (l == r);
        const bool split = splitActive.load();
        if (split != lastSplit)
        {
            lastSplit = split;
            splitter.reset();
            std::fill (dry.begin(), dry.end(), std::array<float, 2> {});
            dryPos = 0;
        }
        const int nb = split ? splitter.getNumBands() : 0;
        std::array<std::array<float, BandSplitter::kMaxBands>, 2> bo {};
        float maxGr[BandSplitter::kMaxBands] {};
        float glueMax = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            const float inL = l[i], inR = mono ? l[i] : r[i];

            // dry alineado con la latencia del crossover
            float dl = inL, dr = inR;
            if (split)
            {
                auto& d = dry[(size_t) dryPos];
                dl = d[0]; dr = d[1];
                d = { inL, inR };
                dryPos = (dryPos + 1) % (int) dry.size();
            }

            // 1 · transientes
            float xl = inL, xr = inR;
            if (st.transOn)
            {
                const float g = trans.tick (xl, xr, st.transAttack, st.transSustain);
                xl *= g; xr *= g;
            }

            // 2 · multibanda
            float yl = split ? 0.0f : xl, yr = split ? 0.0f : xr;
            if (split) splitter.tick (xl, xr, bo);
            for (int b = 0; b < nb; ++b)
            {
                float bl = bo[0][(size_t) b], br = bo[1][(size_t) b];
                if (st.mbOn)
                {
                    if (st.midSide)
                    {
                        float m = 0.5f * (bl + br), s = 0.5f * (bl - br);
                        m *= (float) dbToGain (bandComp[0][(size_t) b].tick ((double) m * m));
                        s *= (float) dbToGain (bandComp[1][(size_t) b].tick ((double) s * s));
                        bl = m + s; br = m - s;
                    }
                    else
                    {
                        const double p = std::max ((double) bl * bl, (double) br * br);
                        const float g = (float) dbToGain (bandComp[0][(size_t) b].tick (p));
                        bl *= g; br *= g;
                    }
                    maxGr[b] = std::max (maxGr[b], (float) bandComp[0][(size_t) b].reductionDb());
                }
                yl += bl; yr += br;
            }

            // 3 · de-esser
            if (st.deessOn)
            {
                float* pl = &yl; float* pr = &yr;
                deess.process (pl, mono ? pl : pr, 1);
            }

            // 4 · glue (sidechain sin graves con anti-bombeo)
            if (st.glueOn)
            {
                double sc = 0.5 * (yl + yr);
                if (st.antiPump)
                {
                    hp1 += hpCoef * (sc - hp1); sc -= hp1;
                    hp2 += hpCoef * (sc - hp2); sc -= hp2;
                }
                const float g = (float) dbToGain (glueComp.tick (sc * sc));
                yl *= g; yr *= g;
                glueMax = std::max (glueMax, (float) glueComp.reductionDb());
            }

            // 5 · paralelo
            l[i] = dl + st.mix * (yl - dl);
            if (! mono) r[i] = dr + st.mix * (yr - dr);
        }

        for (int b = 0; b < BandSplitter::kMaxBands; ++b) bandGr[(size_t) b].store (b < nb ? maxGr[b] : 0.0f);
        glueGr.store (glueMax);
        deessCut.store (st.deessOn ? deess.currentCutDb() : 0.0f);
        float pump = st.glueOn ? (float) glueComp.pumpDb() : 0.0f;
        if (st.mbOn) pump = std::max (pump, (float) bandComp[0][0].pumpDb());
        pumpDb.store (pump);
    }

    std::array<std::atomic<float>, BandSplitter::kMaxBands> bandGr {};
    std::atomic<float> glueGr { 0.0f }, deessCut { 0.0f }, pumpDb { 0.0f };

private:
    double sr = 48000.0, hpCoef = 0.01, hp1 = 0.0, hp2 = 0.0;
    DynamicsSettings st;
    BandSplitter splitter;
    std::array<std::array<GainComputer, BandSplitter::kMaxBands>, 2> bandComp;
    GainComputer glueComp;
    TransientShaper trans;
    DeEsser deess;
    std::vector<std::array<float, 2>> dry;
    int dryPos = 0;
    std::atomic<bool> splitActive { true };
    bool lastSplit = true;
};
} // namespace orbita
