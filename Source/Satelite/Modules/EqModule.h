#pragma once

// Módulo 3 · EQ: 4 bandas (shelf/campana/shelf) en Stereo, Mid o Side, cada una puede ser dinámica;
// banda ANTI-CHOQUE que corta solo cuando otra instancia más prioritaria suena en la misma zona;
// SUPRESOR DE RESONANCIAS automático (4 cortes dinámicos angostos que siguen los picos).
// Todo en fase mínima, latencia 0. Se procesa en M/S (exacto para filtros lineales).

#include "ModuleBase.h"
#include "../Dsp/Filters.h"
#include "../Network.h"

namespace satelite
{
class EqModule
{
public:
    static constexpr int kNumBands = 4, kNumRes = 4, kSub = 32;
    enum Shape { kLowShelf = 0, kBell, kHighShelf };
    enum Ms { kStereo = 0, kMid, kSide };

    static juce::String bandId (int b, const char* what) { return "eq" + juce::String (b + 1) + "_" + what; }

    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "eq_on", "EQ", true);
        const float defF[kNumBands] { 100.0f, 400.0f, 3000.0f, 10000.0f };
        const int defShape[kNumBands] { kLowShelf, kBell, kBell, kHighShelf };
        for (int b = 0; b < kNumBands; ++b)
        {
            const auto n = "EQ " + juce::String (b + 1) + " ";
            l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { bandId (b, "on"), 1 }, n + "on", false));
            l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { bandId (b, "shape"), 1 }, n + "forma",
                                                                 juce::StringArray { "Shelf bajo", "Campana", "Shelf alto" }, defShape[b]));
            juce::NormalisableRange<float> fr (20.0f, 20000.0f); fr.setSkewForCentre (1000.0f);
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { bandId (b, "freq"), 1 }, n + "frecuencia", fr, defF[b],
                                                                juce::AudioParameterFloatAttributes().withLabel ("Hz")));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { bandId (b, "gain"), 1 }, n + "ganancia",
                                                                juce::NormalisableRange<float> (-18.0f, 18.0f, 0.1f), 0.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("dB")));
            juce::NormalisableRange<float> qr (0.3f, 10.0f); qr.setSkewForCentre (1.0f);
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { bandId (b, "q"), 1 }, n + "Q", qr, 0.9f));
            l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { bandId (b, "ms"), 1 }, n + "M/S",
                                                                 juce::StringArray { "Stereo", "Mid", "Side" }, 0));
            l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { bandId (b, "dyn"), 1 }, n + "dinamica", false));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { bandId (b, "thr"), 1 }, n + "umbral",
                                                                juce::NormalisableRange<float> (-70.0f, 0.0f, 0.1f), -30.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("dB")));
        }
        addBool (l, "unmask_on", "Anti-choque", false);
        addFloat (l, "unmask_amt", "Anti-choque corte max", 0.0f, 9.0f, 3.0f, "dB");
        addBool (l, "res_on", "Supresor de resonancias", false);
        addFloat (l, "res_depth", "Resonancias profundidad", 0.0f, 12.0f, 4.0f, "dB");
        addFloat (l, "res_sens", "Resonancias sensibilidad", 0.0f, 100.0f, 50.0f, "%", 0.0f, 0);
        addFloat (l, "res_lo", "Resonancias desde", 100.0f, 2000.0f, 300.0f, "Hz", 500.0f, 0);
        addFloat (l, "res_hi", "Resonancias hasta", 2000.0f, 16000.0f, 10000.0f, "Hz", 6000.0f, 0);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        on.attach (s, "eq_on");
        for (int b = 0; b < kNumBands; ++b)
        {
            auto& p = bp[(size_t) b];
            p.on.p = s.getRawParameterValue (bandId (b, "on")); p.shape.p = s.getRawParameterValue (bandId (b, "shape"));
            p.freq.p = s.getRawParameterValue (bandId (b, "freq")); p.gain.p = s.getRawParameterValue (bandId (b, "gain"));
            p.q.p = s.getRawParameterValue (bandId (b, "q")); p.ms.p = s.getRawParameterValue (bandId (b, "ms"));
            p.dyn.p = s.getRawParameterValue (bandId (b, "dyn")); p.thr.p = s.getRawParameterValue (bandId (b, "thr"));
        }
        unmaskOn.attach (s, "unmask_on"); unmaskAmt.attach (s, "unmask_amt");
        resOn.attach (s, "res_on"); resDepth.attach (s, "res_depth"); resSens.attach (s, "res_sens");
        resLo.attach (s, "res_lo"); resHi.attach (s, "res_hi");
    }

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        xf.prepare (maxBlock);
        for (auto& b : bands) b.reset();
        unmask.reset(); for (auto& r : res) r.reset();
        envCoefA = std::exp (-1.0 / (0.005 * sr));
        envCoefR = std::exp (-1.0 / (0.08 * sr));
        smooth = 1.0 - std::exp (-(double) kSub / (0.03 * sr));   // ganancias dinámicas: ~30 ms
        wasOn = false;
    }

    // ---------------------------------------------------------------- hilo de audio
    void process (float* const* x, int numCh, int n)
    {
        const bool isOn = on.on();
        if (! isOn && ! wasOn) return;
        const bool fading = isOn != wasOn && xf.fits (n);
        if (fading) xf.store (x, numCh, n);
        wasOn = isOn;

        // lee los parámetros una vez por bloque
        for (int b = 0; b < kNumBands; ++b)
        {
            auto& p = bp[(size_t) b];
            auto& d = bands[(size_t) b];
            d.active = (p.on.on() && std::fabs (p.gain()) > 0.01f) || d.curGain != 0.0;
            d.shape = p.shape.index(); d.freq = p.freq(); d.q = p.q(); d.gain = p.on.on() ? p.gain() : 0.0f;
            d.ms = p.ms.index(); d.dynamic = p.dyn.on(); d.thr = p.thr();
            if (d.shape == kBell && (d.freq != d.detFreq || d.q != d.detQ))
            {
                d.det.c = dsp::design::bandpass (d.freq, d.q, sr);
                d.detFreq = d.freq; d.detQ = d.q;
            }
        }
        unmask.active = unmaskOn.on() || unmask.curGain != 0.0;
        unmask.freq = unmaskFreq.load(); unmask.q = 1.4f; unmask.shape = kBell; unmask.ms = kStereo;
        unmask.gain = unmaskOn.on() ? -unmaskAmt() * unmaskDepth.load() : 0.0f;
        for (int r = 0; r < kNumRes; ++r)
        {
            auto& rb = res[(size_t) r];
            rb.active = resOn.on() || rb.curGain != 0.0;
            rb.freq = resFreq[(size_t) r].load(); rb.q = 6.0f; rb.shape = kBell; rb.ms = kStereo;
            rb.gain = resOn.on() ? -resDepth() * resAmount[(size_t) r].load() : 0.0f;
        }

        const bool stereo = numCh > 1;
        for (int start = 0; start < n; start += kSub)
        {
            const int len = juce::jmin (kSub, n - start);
            float* l = x[0] + start;
            float* r = stereo ? x[1] + start : nullptr;

            // a M/S
            if (stereo)
                for (int i = 0; i < len; ++i) { const float m = 0.5f * (l[i] + r[i]), s = 0.5f * (l[i] - r[i]); l[i] = m; r[i] = s; }

            for (auto& d : bands) runBand (d, l, r, len, true);
            runBand (unmask, l, r, len, false);
            for (auto& rb : res) runBand (rb, l, r, len, false);

            if (stereo)
                for (int i = 0; i < len; ++i) { const float m = l[i], s = r[i]; l[i] = m + s; r[i] = m - s; }
        }

        if (fading) xf.blend (x, numCh, n, isOn);
    }

    // Respuesta en magnitud (Mid/Stereo) con las ganancias actuales, para dibujar
    double magnitude (double f) const
    {
        if (! on.on()) return 1.0;
        double m = 1.0;
        for (auto& d : bands) if (d.active && d.ms != kSide) m *= d.coeffsFor (d.curGain, sr).magnitude (f, sr);
        if (unmask.active) m *= unmask.coeffsFor (unmask.curGain, sr).magnitude (f, sr);
        for (auto& r : res) if (r.active) m *= r.coeffsFor (r.curGain, sr).magnitude (f, sr);
        return m;
    }

    // Ganancias actuales (para la interfaz)
    float bandGainNow (int b) const { return (float) bands[(size_t) b].curGain; }
    float unmaskGainNow() const { return (float) unmask.curGain; }
    float resGainNow (int r) const { return (float) res[(size_t) r].curGain; }

    // ---------------------------------------------------------------- hilo de mensajes
    // Anti-choque: busca la zona donde una instancia más prioritaria y esta se pisan, y corta ahí
    // solo mientras la otra está sonando. Se llama ~15 veces por segundo.
    void updateUnmask (Network& net, int mySlot, int myType, const dsp::Analyzer& an)
    {
        if (mySlot < 0 || ! unmaskOn.on() || an.numFrames() < 4)
        {
            unmaskDepth.store (0.0f);
            unmaskWith = -1;
            return;
        }
        auto& me = net.slot (mySlot);
        const int myPrio = priorityOf (myType);
        const double now = juce::Time::getMillisecondCounterHiRes();

        float bestScore = -1.0e9f; int bestBand = -1, bestSlot = -1;
        for (int j : net.usedSlots())
        {
            if (j == mySlot) continue;
            auto& o = net.slot (j);
            if (priorityOf (o.type.load()) <= myPrio || o.type.load() == kMixBus || now - o.lastAudioMs.load() > 1000.0) continue;
            // bandas importantes del otro: dentro de 10 dB de su máximo (100 Hz..8 kHz)
            float oMax = -200.0f;
            for (int k = 0; k < kBands; ++k)
                if (bandCentreHz (k) >= 100.0f && bandCentreHz (k) <= 8000.0f) oMax = juce::jmax (oMax, o.spectrum[(size_t) k].load());
            for (int k = 0; k < kBands; ++k)
            {
                const float fc = bandCentreHz (k);
                if (fc < 100.0f || fc > 8000.0f) continue;
                const float ol = o.spectrum[(size_t) k].load(), ml = me.spectrum[(size_t) k].load();
                if (ol < oMax - 10.0f || ol < -70.0f || ml < -70.0f) continue;
                const float score = juce::jmin (ol, ml) - 0.5f * std::fabs (ol - ml);
                if (score > bestScore) { bestScore = score; bestBand = k; bestSlot = j; }
            }
        }

        if (bestBand < 0) { unmaskDepth.store (0.0f); unmaskWith = -1; return; }

        // frecuencia con histéresis: solo se mueve si la zona cambia de verdad
        const float f = bandCentreHz (bestBand);
        if (std::fabs (std::log2 (f / unmaskFreq.load())) > 0.25f || unmaskWith != bestSlot)
            unmaskFreq.store (f);
        unmaskWith = bestSlot;

        // profundidad: cuánto está sonando el otro ahora en esa zona respecto de su promedio
        auto& o = net.slot (bestSlot);
        const float live = o.liveSpectrum[(size_t) bestBand].load(), avg = o.spectrum[(size_t) bestBand].load();
        unmaskDepth.store (juce::jlimit (0.0f, 1.0f, (live - (avg - 9.0f)) / 9.0f));
    }

    // Supresor de resonancias: picos angostos sobre el espectro suavizado
    void updateResonances (const dsp::Analyzer& an)
    {
        if (! resOn.on() || an.numFrames() < 4)
        {
            for (auto& a : resAmount) a.store (0.0f);
            return;
        }
        const double lo = resLo(), hi = juce::jmin ((double) resHi(), sr * 0.45);
        const float sens = resSens() / 100.0f;
        const float trig = 9.0f - 6.0f * sens;    // dB sobre el espectro suavizado para empezar a cortar

        struct Peak { double f; float excess; };
        std::array<Peak, kNumRes> found {};
        int nFound = 0;

        const int b0 = an.hzToBin (lo), b1 = an.hzToBin (hi);
        for (int b = b0 + 1; b < b1; ++b)
        {
            const float v = an.binDb (b, false);
            if (v < an.binDb (b - 1, false) || v < an.binDb (b + 1, false) || v < -90.0f) continue;
            // promedio en un tercio de octava alrededor (sin el pico)
            const double fc = an.binHz (b);
            const int w0 = an.hzToBin (fc / 1.26), w1 = an.hzToBin (fc * 1.26);
            double e = 0.0; int cnt = 0;
            for (int k = w0; k <= w1; ++k) if (std::abs (k - b) > 2) { e += std::pow (10.0, an.binDb (k, false) / 10.0); ++cnt; }
            if (cnt == 0) continue;
            const float excess = v - (float) (10.0 * std::log10 (e / cnt + 1.0e-30));
            if (excess < trig) continue;
            // guarda los 4 más fuertes (separados al menos 1/3 de octava)
            bool merged = false;
            for (int i = 0; i < nFound; ++i)
                if (std::fabs (std::log2 (found[(size_t) i].f / fc)) < 0.33)
                {
                    if (excess > found[(size_t) i].excess) found[(size_t) i] = { fc, excess };
                    merged = true; break;
                }
            if (merged) continue;
            if (nFound < kNumRes) found[(size_t) nFound++] = { fc, excess };
            else
            {
                int weakest = 0;
                for (int i = 1; i < kNumRes; ++i) if (found[(size_t) i].excess < found[(size_t) weakest].excess) weakest = i;
                if (excess > found[(size_t) weakest].excess) found[(size_t) weakest] = { fc, excess };
            }
        }

        // asigna cada pico a la banda más cercana en frecuencia (menos saltos)
        std::array<bool, kNumRes> used {};
        for (int i = 0; i < kNumRes; ++i)
        {
            if (i >= nFound) continue;
            int best = -1; double bestD = 1e9;
            for (int r = 0; r < kNumRes; ++r)
                if (! used[(size_t) r])
                {
                    const double d = std::fabs (std::log2 (found[(size_t) i].f / juce::jmax (20.0f, resFreq[(size_t) r].load())));
                    if (d < bestD) { bestD = d; best = r; }
                }
            used[(size_t) best] = true;
            if (bestD > 0.1 || resAmount[(size_t) best].load() < 0.05f) resFreq[(size_t) best].store ((float) found[(size_t) i].f);
            resAmount[(size_t) best].store (juce::jlimit (0.0f, 1.0f, (found[(size_t) i].excess - trig) / 9.0f + 0.3f));
        }
        for (int r = 0; r < kNumRes; ++r) if (! used[(size_t) r]) resAmount[(size_t) r].store (0.0f);
    }

    // ---------------------------------------------------------------- automático
    static Changes autoSettings (const AutoContext& c)
    {
        Changes ch;
        const int t = c.type;
        ch.push_back ({ "eq_on", 1.0f });
        for (int b = 0; b < kNumBands; ++b) ch.push_back ({ bandId (b, "on"), 0.0f });

        if (c.hasSpectrum())
        {
            const auto& a = *c.analyzer;
            // nivel con inclinación de 4,5 dB/oct (una mezcla equilibrada queda plana)
            auto lvl = [&a] (double lo, double hi)
            {
                const double fc = std::sqrt (lo * hi);
                return a.bandDb (lo, hi) - 10.0f * (float) std::log10 (hi - lo) + 4.5f * (float) std::log2 (fc / 1000.0);
            };
            // mismo método para la zona de barro y la de estridencia
            auto findBump = [&] (double lo, double hi, double& fOut, float& bump)
            {
                bump = -100.0f; fOut = std::sqrt (lo * hi);
                for (double f = lo; f <= hi; f *= 1.12)
                {
                    const float centre = lvl (f / 1.12, f * 1.12);
                    const float around = 0.5f * (lvl (f / 2.0, f / 1.4) + lvl (f * 1.4, f * 2.0));
                    if (centre - around > bump) { bump = centre - around; fOut = f; }
                }
            };

            const bool lowEnd = t == kKick || t == kBajo || t == kDrumsKick || t == kMixBus;
            double f; float bump;
            // Barro (200-500 Hz), excepto en kick y bajo donde esa zona la define el sonido
            findBump (200.0, 500.0, f, bump);
            if (! lowEnd && bump > 2.5f && a.bandDb (200.0, 500.0) > -80.0f)
            {
                const float cut = -juce::jlimit (1.5f, 4.5f, 0.6f * bump);
                ch.push_back ({ bandId (1, "on"), 1.0f });   ch.push_back ({ bandId (1, "shape"), (float) kBell });
                ch.push_back ({ bandId (1, "freq"), (float) f }); ch.push_back ({ bandId (1, "gain"), cut });
                ch.push_back ({ bandId (1, "q"), 1.2f });     ch.push_back ({ bandId (1, "ms"), (float) kStereo });
                ch.push_back ({ bandId (1, "dyn"), 1.0f });
                ch.push_back ({ bandId (1, "thr"), juce::jlimit (-70.0f, 0.0f, a.bandDb (f / 1.3, f * 1.3) + c.levelOffset - 3.0f) });
            }
            // Estridencia (2-5 kHz)
            findBump (2000.0, 5000.0, f, bump);
            if (bump > 2.5f && a.bandDb (2000.0, 5000.0) > -80.0f)
            {
                const float cut = -juce::jlimit (1.5f, 4.5f, 0.6f * bump);
                ch.push_back ({ bandId (2, "on"), 1.0f });   ch.push_back ({ bandId (2, "shape"), (float) kBell });
                ch.push_back ({ bandId (2, "freq"), (float) f }); ch.push_back ({ bandId (2, "gain"), cut });
                ch.push_back ({ bandId (2, "q"), 2.0f });     ch.push_back ({ bandId (2, "ms"), (float) kStereo });
                ch.push_back ({ bandId (2, "dyn"), 1.0f });
                ch.push_back ({ bandId (2, "thr"), juce::jlimit (-70.0f, 0.0f, a.bandDb (f / 1.2, f * 1.2) + c.levelOffset - 3.0f) });
            }
            // Aire suave en voz y leads si les falta arriba de 8 kHz
            if ((t == kVoz || t == kLead) && lvl (8000.0, 16000.0) < lvl (1000.0, 4000.0) - 6.0f && a.bandDb (8000.0, 16000.0) > -90.0f)
            {
                ch.push_back ({ bandId (3, "on"), 1.0f });   ch.push_back ({ bandId (3, "shape"), (float) kHighShelf });
                ch.push_back ({ bandId (3, "freq"), 10000.0f }); ch.push_back ({ bandId (3, "gain"), 1.5f });
                ch.push_back ({ bandId (3, "q"), 0.7f });     ch.push_back ({ bandId (3, "ms"), (float) kStereo });
                ch.push_back ({ bandId (3, "dyn"), 0.0f });
            }
            // Pads y synths anchos: graves fuera del Side (más foco en mono)
            if (t == kPad || t == kSynth || t == kFx)
            {
                ch.push_back ({ bandId (0, "on"), 1.0f });   ch.push_back ({ bandId (0, "shape"), (float) kLowShelf });
                ch.push_back ({ bandId (0, "freq"), 250.0f }); ch.push_back ({ bandId (0, "gain"), -6.0f });
                ch.push_back ({ bandId (0, "q"), 0.7f });     ch.push_back ({ bandId (0, "ms"), (float) kSide });
                ch.push_back ({ bandId (0, "dyn"), 0.0f });
            }
        }

        const bool unm = ! (t == kKick || t == kDrumsKick || t == kBajo || t == kMixBus);
        ch.push_back ({ "unmask_on", unm ? 1.0f : 0.0f });
        ch.push_back ({ "unmask_amt", t == kPad || t == kFx ? 4.0f : 3.0f });
        const bool resT = t == kLead || t == kSynth || t == kVoz || t == kPad || t == kHatPerc || t == kClapSnare || t == kFx;
        ch.push_back ({ "res_on", resT ? 1.0f : 0.0f });
        ch.push_back ({ "res_depth", t == kVoz ? 3.0f : 4.0f });
        ch.push_back ({ "res_lo", t == kHatPerc ? 2000.0f : 300.0f });
        ch.push_back ({ "res_hi", 10000.0f });
        return ch;
    }

    int unmaskWith = -1;                 // instancia con la que choca (hilo de mensajes)
    std::atomic<float> unmaskFreq { 1000.0f }, unmaskDepth { 0.0f };
    std::array<std::atomic<float>, kNumRes> resFreq { { 1000.0f, 2000.0f, 3000.0f, 4000.0f } }, resAmount {};

private:
    struct Band
    {
        bool active = false, dynamic = false;
        int shape = kBell, ms = kStereo;
        float freq = 1000.0f, q = 1.0f, gain = 0.0f, thr = -30.0f;
        double curGain = 0.0, env = 0.0, lastGain = 1.0e9;
        dsp::Biquad fm, fs, det;
        float detFreq = -1.0f, detQ = -1.0f, cf = -1.0f, cq = -1.0f;
        int cs = -1;

        void reset() { fm.clear(); fs.clear(); det.clear(); curGain = 0.0; env = 0.0; lastGain = 1.0e9; }

        dsp::Coeffs coeffsFor (double g, double sr) const
        {
            switch (shape)
            {
                case kLowShelf:  return dsp::design::lowShelf (freq, q, g, sr);
                case kHighShelf: return dsp::design::highShelf (freq, q, g, sr);
                default:         return dsp::design::peak (freq, q, g, sr);
            }
        }
    };

    void runBand (Band& d, float* m, float* s, int len, bool canBeDynamic)
    {
        if (! d.active) return;
        double target = d.gain;
        if (canBeDynamic && d.dynamic && d.shape == kBell)
        {
            // detector: banda de la propia señal (Mid), RMS con ataque 5 ms / release 80 ms
            for (int i = 0; i < len; ++i)
            {
                const double y = d.det.process (m[i]);
                const double e = y * y;
                d.env = e > d.env ? e + envCoefA * (d.env - e) : e + envCoefR * (d.env - e);
            }
            const double lvl = d.env > 1.0e-12 ? 10.0 * std::log10 (d.env) : -120.0;
            target = d.gain * juce::jlimit (0.0, 1.0, (lvl - d.thr) / 6.0);
        }
        d.curGain += smooth * (target - d.curGain);
        if (std::fabs (d.curGain) < 0.005 && std::fabs (target) < 0.005) { d.curGain = 0.0; d.active = false; return; }
        if (std::fabs (d.curGain - d.lastGain) > 0.01 || d.freq != d.cf || d.q != d.cq || d.shape != d.cs)
        {
            const auto c = d.coeffsFor (d.curGain, sr);
            d.fm.c = c; d.fs.c = c;
            d.lastGain = d.curGain; d.cf = d.freq; d.cq = d.q; d.cs = d.shape;
        }
        if (d.ms != kSide) for (int i = 0; i < len; ++i) m[i] = d.fm.process (m[i]);
        if (s != nullptr && d.ms != kMid) for (int i = 0; i < len; ++i) s[i] = d.fs.process (s[i]);
    }

    PRef on, unmaskOn, unmaskAmt, resOn, resDepth, resSens, resLo, resHi;
    struct BandParams { PRef on, shape, freq, gain, q, ms, dyn, thr; };
    std::array<BandParams, kNumBands> bp;
    std::array<Band, kNumBands> bands;
    Band unmask;
    std::array<Band, kNumRes> res;
    Crossfade xf;
    double sr = 48000.0, envCoefA = 0.99, envCoefR = 0.999, smooth = 0.1;
    bool wasOn = false;
};
} // namespace satelite
