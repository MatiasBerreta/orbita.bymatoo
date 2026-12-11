#pragma once

// Módulo 5 · GRAVES:
// - Ducking: bajo vs kick y música vs voz. Fuente: sidechain de Ableton (exacto), groove aprendido
//   del kick (predictivo, sincronizado al transporte, puede empezar a bajar antes del golpe) o
//   el nivel de la voz en la Red. Solo graves o banda completa.
// - Fase kick/bajo: correlación de los graves (<150 Hz) de las dos pistas en la misma posición del
//   tema; corrección con polaridad o un retardo fino (0..3 ms).
// - Graves en mono por debajo de una frecuencia.
// - El kick publica su groove (patrón de 16 pasos, corrimiento, decay) y su nota fundamental.

#include "ModuleBase.h"
#include "../Dsp/Filters.h"
#include "../Dsp/Dynamics.h"
#include "../Network.h"

namespace satelite
{
struct HostInfo
{
    bool playing = false;
    double bpm = 0.0, ppq = 0.0;     // ppq al comienzo del bloque
    long long timeSamples = -1;      // posición del tema en muestras al comienzo del bloque
};

class LowModule
{
public:
    enum Source { kSrcAuto = 0, kSrcSidechain, kSrcGroove, kSrcVoz };
    static constexpr int kRing = KickGroove::kRing;

    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "duck_on", "Ducking", false);
        addChoice (l, "duck_src", "Ducking fuente", { "Auto", "Sidechain de Ableton", "Kick (groove)", "Voz (Red)" }, 0);
        addFloat (l, "duck_depth", "Ducking profundidad", 0.0f, 24.0f, 6.0f, "dB");
        addFloat (l, "duck_att", "Ducking ataque", 0.5f, 50.0f, 2.0f, "ms", 5.0f);
        addFloat (l, "duck_hold", "Ducking hold", 0.0f, 200.0f, 10.0f, "ms", 30.0f, 0);
        addFloat (l, "duck_rel", "Ducking release", 20.0f, 800.0f, 90.0f, "ms", 150.0f, 0);
        addBool (l, "duck_low", "Ducking solo graves", true);
        addFloat (l, "duck_freq", "Ducking frecuencia", 40.0f, 400.0f, 150.0f, "Hz", 150.0f, 0);
        addBool (l, "mono_on", "Graves en mono", false);
        addFloat (l, "mono_freq", "Graves en mono hasta", 40.0f, 300.0f, 120.0f, "Hz", 120.0f, 0);
        addFloat (l, "phase_delay", "Retardo de fase", 0.0f, 3.0f, 0.0f, "ms", 0.0f, 2);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        duckOn.attach (s, "duck_on"); duckSrc.attach (s, "duck_src"); duckDepth.attach (s, "duck_depth");
        duckAtt.attach (s, "duck_att"); duckHold.attach (s, "duck_hold"); duckRel.attach (s, "duck_rel");
        duckLow.attach (s, "duck_low"); duckFreq.attach (s, "duck_freq");
        monoOn.attach (s, "mono_on"); monoFreq.attach (s, "mono_freq"); phaseDelay.attach (s, "phase_delay");
    }

    void prepare (double sampleRate, int)
    {
        sr = sampleRate;
        for (auto& d : delay) d.fill (0.0f);
        dPos = 0;
        monoLp.prepare (sr);
        for (auto& c : split) for (auto& b : c) b.clear();
        lpRing.prepare (sr);
        lpRing.set (dsp::ButterFilter::LowPass, 150.0, 4);
        scEnv = scMax = 0.0; vozAmt = 0.0; amtNow = 0.0; gainSm = 1.0;
        fastEnv = slowEnv = 0.0; sinceOnset = 1 << 30; runMax = 1.0e-3;
        onsetPeak = 0.0; decayTimer = -1;
        splitFreq = -1.0f;
        delaySm = phaseDelay() * 0.001 * sr;
        myRing.fill (0.0f);
        myRingLast.store (-1);
    }

    //==========================================================================
    // hilo de audio
    void process (float* const* x, int numCh, int n, const float* const* sc, int scCh, const HostInfo& host,
                  Network* net, int mySlot, int myType)
    {
        // ---- retardo fino de fase (0..3 ms, interpolación lineal; no se reporta como latencia a propósito:
        //      la idea es justamente correr esta pista respecto del kick)
        const double dTarget = juce::jlimit (0.0, 3.0, (double) phaseDelay()) * 0.001 * sr;
        const bool useDelay = dTarget > 0.01 || delaySm > 0.01;
        for (int i = 0; i < n; ++i)
        {
            delaySm += 0.001 * (dTarget - delaySm);
            for (int c = 0; c < numCh; ++c)
            {
                auto& d = delay[(size_t) c];
                d[(size_t) dPos] = x[c][i];
                if (useDelay)
                {
                    const double rp = dPos - delaySm;
                    const int i0 = (int) std::floor (rp);
                    const double fr = rp - i0;
                    const float a = d[(size_t) ((i0 % kDelay + kDelay) % kDelay)], b = d[(size_t) (((i0 + 1) % kDelay + kDelay) % kDelay)];
                    x[c][i] = (float) (a + fr * (b - a));
                }
            }
            dPos = (dPos + 1) % kDelay;
        }

        // ---- el kick publica su groove
        const bool isKick = myType == kKick || myType == kDrumsKick;
        if (isKick && net != nullptr && net->groove.owner.load() == mySlot)
            learnGroove (x, numCh, n, host, *net);

        // ---- ducking
        computeDuck (x, numCh, n, sc, scCh, host, net, myType);

        // ---- graves en mono (quita el Side por debajo de la frecuencia)
        const double monoT = monoOn.on() ? 1.0 : 0.0;
        if ((monoT > 0.0 || monoAmt > 1.0e-4) && numCh > 1)
        {
            // el Side pasa por un high-pass de 24 dB/oct; el Mid no se toca
            monoLp.set (dsp::ButterFilter::HighPass, monoFreq(), 4);
            for (int i = 0; i < n; ++i)
            {
                const float m = 0.5f * (x[0][i] + x[1][i]);
                const float s0 = 0.5f * (x[0][i] - x[1][i]);
                float s = s0;
                float* ptr = &s;
                monoLp.process (&ptr, 1, 1);
                monoAmt += 0.0005 * (monoT - monoAmt);   // fundido de ~40 ms
                s = (float) (s0 + monoAmt * (s - s0));
                x[0][i] = m + s; x[1][i] = m - s;
            }
        }

        // ---- graves de esta pista para el chequeo de fase
        if (host.playing && host.timeSamples >= 0)
        {
            for (int i = 0; i < n; ++i)
            {
                float v = numCh > 1 ? 0.5f * (x[0][i] + x[1][i]) : x[0][i];
                float* ptr = &v;
                lpRing.process (&ptr, 1, 1);
                const long long pos = host.timeSamples + i;
                myRing[(size_t) (pos & (kRing - 1))] = v;
                if (isKick && net != nullptr && net->groove.owner.load() == mySlot)
                    net->groove.ring[(size_t) (pos & (kRing - 1))] = v;
            }
            myRingLast.store (host.timeSamples + n - 1);
            if (isKick && net != nullptr && net->groove.owner.load() == mySlot)
                net->groove.ringLastPos.store (host.timeSamples + n - 1);
        }
    }

    //==========================================================================
    // hilo de mensajes (~15 Hz)
    void tick (Network& net, int mySlot, int myType, const dsp::Analyzer& an, double nowMs)
    {
        const bool isKick = myType == kKick || myType == kDrumsKick;
        auto& g = net.groove;
        if (mySlot >= 0)
        {
            int none = -1;
            if (isKick) g.owner.compare_exchange_strong (none, mySlot);
            else if (g.owner.load() == mySlot) { g.owner = -1; g.pattern = 0; }
        }

        // el dueño del groove consolida el patrón ~1 vez por segundo
        if (isKick && g.owner.load() == mySlot && nowMs - lastGrooveMs > 1000.0)
        {
            lastGrooveMs = nowMs;
            const double bars = barsSeen.load();
            if (bars >= 2.0)
            {
                juce::uint32 pat = 0;
                for (int s = 0; s < 16; ++s)
                    if (stepCount[(size_t) s].load() >= bars * 0.5) pat |= 1u << s;
                g.pattern = pat;
                const int on = onsetN.load();
                if (on > 0) g.offsetPpq = (float) (offsetAcc.load() / on);
                const int dn = decayN.load();
                if (dn > 0) g.decayMs = (float) (decayAcc.load() / dn);
            }
            // nota fundamental: pico del espectro promedio entre 30 y 120 Hz
            if (an.numFrames() > 20)
            {
                int best = -1; float bestDb = -300.0f;
                for (int b = an.hzToBin (30.0); b <= an.hzToBin (120.0); ++b)
                    if (an.binDb (b) > bestDb) { bestDb = an.binDb (b); best = b; }
                if (best > 0)
                {
                    const double a = an.binDb (best - 1), b0 = an.binDb (best), c = an.binDb (best + 1);
                    const double den = a - 2 * b0 + c;
                    const double off = std::fabs (den) > 1.0e-9 ? 0.5 * (a - c) / den : 0.0;
                    g.fundamentalHz = (float) an.binHz (best) + (float) (off * an.binHz (1));
                }
            }
        }

        // chequeo de fase contra el kick (en todo lo que no es kick), cada ~2 s
        if (! isKick && g.owner.load() >= 0 && nowMs - lastPhaseMs > 2000.0)
        {
            lastPhaseMs = nowMs;
            analysePhase (net);
        }
        else if (g.owner.load() < 0) phaseValid = false;

        // nivel de la voz en la Red (para el ducking música vs voz)
        float voz = -100.0f;
        for (int j : net.usedSlots())
            if (j != mySlot && net.slot (j).type.load() == kVoz && nowMs - net.slot (j).lastAudioMs.load() < 1000.0)
                voz = juce::jmax (voz, net.slot (j).meterDb.load());
        vozLevelDb.store (voz);

        // perfil de notas de esta pista (para la tonalidad del tema)
        if (mySlot >= 0 && nowMs - lastChromaMs > 1000.0 && an.numFrames() > 20)
        {
            lastChromaMs = nowMs;
            std::array<double, 12> ch {};
            const bool drums = myType == kKick || myType == kDrumsKick || myType == kDrums || myType == kHatPerc || myType == kClapSnare || myType == kFx;
            if (! drums)
                for (int b = an.hzToBin (50.0); b <= an.hzToBin (2000.0); ++b)
                {
                    const double f = an.binHz (b);
                    const int pc = (((int) std::lround (12.0 * std::log2 (f / 440.0)) + 9) % 12 + 12) % 12;
                    ch[(size_t) pc] += std::pow (10.0, an.binDb (b) / 20.0) * (myType == kBajo ? 2.0 : 1.0);
                }
            for (int k = 0; k < 12; ++k) net.slot (mySlot).chroma[(size_t) k].store ((float) ch[(size_t) k]);
        }
    }

    void resetLearning()
    {
        for (auto& s : stepCount) s.store (0);
        barsSeen.store (0.0); onsetN = 0; offsetAcc = 0.0; decayN = 0; decayAcc = 0.0;
    }

    //==========================================================================
    static Changes autoSettings (const AutoContext& c, const LowModule& self, Network* net, int mySlot)
    {
        Changes ch;
        const int t = c.type;
        bool vozInNet = false;
        if (net != nullptr)
            for (int j : net->usedSlots())
                if (j != mySlot && net->slot (j).type.load() == kVoz) vozInNet = true;

        if (t == kBajo)
        {
            float rel = 90.0f;
            if (net != nullptr && net->groove.pattern.load() != 0) rel = juce::jlimit (40.0f, 250.0f, net->groove.decayMs.load() * 0.8f);
            ch.push_back ({ "duck_on", 1.0f }); ch.push_back ({ "duck_src", (float) kSrcAuto });
            ch.push_back ({ "duck_depth", 6.0f }); ch.push_back ({ "duck_att", 2.0f }); ch.push_back ({ "duck_hold", 10.0f });
            ch.push_back ({ "duck_rel", rel }); ch.push_back ({ "duck_low", 1.0f }); ch.push_back ({ "duck_freq", 150.0f });
            // fase con el kick
            if (self.phaseValid)
            {
                if (self.phaseCorr0 < -0.15f && -self.phaseCorr0 > self.phaseBestCorr - 0.05f)
                    ch.push_back ({ "pol", c.state != nullptr && c.state->getRawParameterValue ("pol")->load() > 0.5f ? 0.0f : 1.0f });
                else if (self.phaseBestLag > 0 && self.phaseBestCorr > self.phaseCorr0 + 0.2f)
                    ch.push_back ({ "phase_delay", juce::jlimit (0.0f, 3.0f, (float) (1000.0 * self.phaseBestLag / c.sampleRate)) });
            }
        }
        else if ((t == kPad || t == kSynth || t == kLead || t == kFx) && vozInNet)
        {
            ch.push_back ({ "duck_on", 1.0f }); ch.push_back ({ "duck_src", (float) kSrcVoz });
            ch.push_back ({ "duck_depth", t == kLead ? 2.0f : 3.0f }); ch.push_back ({ "duck_att", 40.0f });
            ch.push_back ({ "duck_hold", 50.0f }); ch.push_back ({ "duck_rel", 300.0f }); ch.push_back ({ "duck_low", 0.0f });
        }
        else ch.push_back ({ "duck_on", 0.0f });

        const bool mono = t != kVoz;
        ch.push_back ({ "mono_on", mono ? 1.0f : 0.0f });
        ch.push_back ({ "mono_freq", t == kPad || t == kFx ? 150.0f : t == kKick || t == kBajo ? 100.0f : 120.0f });
        return ch;
    }

    // estado (para la interfaz y los tests)
    std::atomic<float> duckNowDb { 0.0f };
    std::atomic<int> duckSourceUsed { -1 };   // fuente efectiva
    std::atomic<float> vozLevelDb { -100.0f };
    bool phaseValid = false;                   // hilo de mensajes
    float phaseCorr0 = 0.0f, phaseBestCorr = 0.0f;
    int phaseBestLag = 0;

    // aprendizaje del groove (dueño)
    std::array<std::atomic<int>, 16> stepCount {};
    std::atomic<double> barsSeen { 0.0 }, offsetAcc { 0.0 }, decayAcc { 0.0 };
    std::atomic<int> onsetN { 0 }, decayN { 0 };

private:
    static constexpr int kDelay = 256;

    void learnGroove (float* const* x, int numCh, int n, const HostInfo& host, Network& net)
    {
        const double fa = std::exp (-1.0 / (0.001 * sr)), fr = std::exp (-1.0 / (0.03 * sr));
        const double sa = std::exp (-1.0 / (0.03 * sr)), srl = std::exp (-1.0 / (0.3 * sr));
        const double maxDecay = std::exp (-1.0 / (3.0 * sr));
        const bool timing = host.playing && host.bpm > 1.0;
        const double ppqPerSample = timing ? host.bpm / (60.0 * sr) : 0.0;
        for (int i = 0; i < n; ++i)
        {
            double a = 0.0;
            for (int c = 0; c < numCh; ++c) a = std::fmax (a, std::fabs ((double) x[c][i]));
            fastEnv = a > fastEnv ? a + fa * (fastEnv - a) : a + fr * (fastEnv - a);
            slowEnv = a > slowEnv ? a + sa * (slowEnv - a) : a + srl * (slowEnv - a);
            runMax = std::fmax (fastEnv, runMax * maxDecay);
            ++sinceOnset;

            if (fastEnv > 2.0 * slowEnv && fastEnv > 0.3 * runMax && sinceOnset > (int) (0.06 * sr))
            {
                sinceOnset = 0;
                onsetPeak = fastEnv; decayTimer = 0;
                if (timing)
                {
                    const double ppq = host.ppq + i * ppqPerSample;
                    const double stepF = std::fmod (ppq, 4.0) * 4.0;
                    const double r = std::round (stepF);
                    stepCount[(size_t) (((int) r) & 15)].fetch_add (1);
                    offsetAcc.store (offsetAcc.load() + (stepF - r) / 4.0);
                    onsetN.fetch_add (1);
                }
            }
            if (decayTimer >= 0)
            {
                onsetPeak = std::fmax (onsetPeak, fastEnv);
                ++decayTimer;
                if (fastEnv < onsetPeak * 0.25)   // -12 dB
                {
                    decayAcc.store (decayAcc.load() + 1000.0 * decayTimer / sr);
                    decayN.fetch_add (1);
                    decayTimer = -1;
                }
                else if (decayTimer > (int) sr) decayTimer = -1;
            }
        }
        if (timing) barsSeen.store (barsSeen.load() + n * ppqPerSample / 4.0);
        net.groove.liveEnv.store ((float) juce::jlimit (0.0, 1.0, fastEnv / std::fmax (1.0e-4, runMax)));
    }

    // amount 0..1 del ducking predicho por el groove para una posición (en negras)
    float grooveAmount (double ppq, double bpm, juce::uint32 pattern, double offsetPpq, double attS, double holdS, double relS) const
    {
        const double pos = std::fmod (ppq, 4.0);
        const double secPerQ = 60.0 / bpm;
        float amt = 0.0f;
        for (int s = 0; s < 16; ++s)
        {
            if (! (pattern & (1u << s))) continue;
            double d = pos - (s / 4.0 + offsetPpq);
            if (d < -2.0) d += 4.0;
            if (d >= 2.0) d -= 4.0;
            const double t = d * secPerQ;   // segundos desde el golpe (negativo = antes)
            double a = 0.0;
            if (t >= -attS && t < 0.0)   a = (t + attS) / attS;
            else if (t >= 0.0 && t <= holdS) a = 1.0;
            else if (t > holdS && t < holdS + relS) a = 0.5 * (1.0 + std::cos (juce::MathConstants<double>::pi * (t - holdS) / relS));
            amt = std::fmax (amt, (float) a);
        }
        return amt;
    }

    void computeDuck (float* const* x, int numCh, int n, const float* const* sc, int scCh, const HostInfo& host, Network* net, int myType)
    {
        if (! duckOn.on() && amtNow < 1.0e-4 && gainSm > 0.9999)
        {
            duckNowDb.store (0.0f); duckSourceUsed.store (-1);
            return;
        }
        const double attS = duckAtt() * 0.001, holdS = duckHold() * 0.001, relS = duckRel() * 0.001;
        const double ca = std::exp (-1.0 / (attS * sr)), cr = std::exp (-1.0 / (relS * sr));
        const double depth = duckOn.on() ? duckDepth() : 0.0;

        // ¿qué fuente se usa?
        int src = duckSrc.index();
        double scPeak = 0.0;
        if (sc != nullptr && scCh > 0)
            for (int c = 0; c < scCh; ++c) for (int i = 0; i < n; ++i) scPeak = std::fmax (scPeak, std::fabs ((double) sc[c][i]));
        if (scPeak > 1.0e-3) scSeen = (int) (2.0 * sr); else scSeen = juce::jmax (0, scSeen - n);
        const bool grooveOk = net != nullptr && net->groove.pattern.load() != 0 && host.playing && host.bpm > 1.0
                              && net->groove.owner.load() >= 0 && myType != kKick && myType != kDrumsKick;
        if (src == kSrcAuto) src = scSeen > 0 ? kSrcSidechain : grooveOk ? kSrcGroove : (net != nullptr && net->groove.owner.load() >= 0 ? -2 : -1);
        if (src == kSrcGroove && ! grooveOk) src = (net != nullptr && net->groove.owner.load() >= 0) ? -2 : -1;   // -2: envolvente en vivo de la Red
        duckSourceUsed.store (src);

        const juce::uint32 pat = net != nullptr ? net->groove.pattern.load() : 0u;
        const double off = net != nullptr ? net->groove.offsetPpq.load() : 0.0;
        const double ppqPerSample = host.bpm > 1.0 ? host.bpm / (60.0 * sr) : 0.0;
        const float live = net != nullptr ? net->groove.liveEnv.load() : 0.0f;
        const float vozDb = vozLevelDb.load();

        if (duckLow.on())
        {
            const float f = duckFreq();
            if (f != splitFreq)
            {
                splitFreq = f;
                const auto lp = dsp::design::lowpass (f, 0.70710678, sr), hp = dsp::design::highpass (f, 0.70710678, sr);
                for (auto& c : split) { c[0].c = c[1].c = lp; c[2].c = c[3].c = hp; }
            }
        }

        double minG = 1.0;
        for (int i = 0; i < n; ++i)
        {
            double target = 0.0;
            switch (src)
            {
                case kSrcSidechain:
                {
                    double a = 0.0;
                    for (int c = 0; c < scCh; ++c) a = std::fmax (a, std::fabs ((double) sc[c][i]));
                    scEnv = a > scEnv ? a + ca * (scEnv - a) : a + cr * (scEnv - a);
                    scMax = std::fmax (scEnv, scMax * 0.99999);
                    target = scMax > 1.0e-4 ? juce::jlimit (0.0, 1.0, scEnv / scMax) : 0.0;
                    break;
                }
                case kSrcGroove:
                    target = grooveAmount (host.ppq + i * ppqPerSample, host.bpm, pat, off, attS, holdS, relS);
                    break;
                case kSrcVoz:
                    target = juce::jlimit (0.0, 1.0, (vozDb + 40.0) / 25.0);
                    break;
                case -2:
                    target = live;
                    break;
                default: break;
            }
            // la fuente groove ya trae su forma; las demás se suavizan con ataque/release
            if (src == kSrcGroove) amtNow = target;
            else amtNow = target > amtNow ? target + ca * (amtNow - target) : target + cr * (amtNow - target);

            const double g = dsp::dbToLin (-depth * amtNow);
            gainSm += 0.02 * (g - gainSm);   // sin saltos al prender/apagar
            minG = std::fmin (minG, gainSm);
            if (duckLow.on())
            {
                for (int c = 0; c < numCh; ++c)
                {
                    auto& f = split[(size_t) c];
                    const float lo = f[1].process (f[0].process (x[c][i]));
                    const float hi = f[3].process (f[2].process (x[c][i]));
                    x[c][i] = (float) (lo * gainSm) + hi;   // LR4: las dos bandas suman plano (pasa-todo)
                }
            }
            else for (int c = 0; c < numCh; ++c) x[c][i] = (float) (x[c][i] * gainSm);
        }
        duckNowDb.store ((float) dsp::linToDb (minG));
    }

    void analysePhase (Network& net)
    {
        auto& g = net.groove;
        const long long kLast = g.ringLastPos.load(), mLast = myRingLast.load();
        if (kLast < 0 || mLast < 0) { phaseValid = false; return; }
        const long long end = juce::jmin (kLast, mLast) - 128;
        const int win = 8192, maxLag = 144;   // 3 ms a 48 kHz
        if (end - win - maxLag < juce::jmax (kLast, mLast) - kRing + 256) { phaseValid = false; return; }

        auto kv = [&g] (long long p) { return (double) g.ring[(size_t) (p & (kRing - 1))]; };
        auto mv = [this] (long long p) { return (double) myRing[(size_t) (p & (kRing - 1))]; };
        double ek = 0, em = 0;
        for (long long p = end - win; p < end; ++p) { ek += kv (p) * kv (p); em += mv (p) * mv (p); }
        if (ek < 1.0e-6 || em < 1.0e-6) { phaseValid = false; return; }
        const double norm = std::sqrt (ek * em);

        float c0 = 0.0f, best = -2.0f; int bestLag = 0;
        // lag > 0: esta pista tendría que atrasarse 'lag' muestras para alinearse con el kick
        for (int lag = -maxLag; lag <= maxLag; lag += 2)
        {
            double acc = 0.0;
            for (long long p = end - win; p < end; p += 2) acc += kv (p) * mv (p - lag);
            const float c = (float) (2.0 * acc / norm);
            if (lag == 0) c0 = c;
            if (c > best) { best = c; bestLag = lag; }
        }
        phaseCorr0 = c0; phaseBestCorr = best; phaseBestLag = bestLag; phaseValid = true;
    }

    PRef duckOn, duckSrc, duckDepth, duckAtt, duckHold, duckRel, duckLow, duckFreq, monoOn, monoFreq, phaseDelay;
    double sr = 48000.0;
    std::array<std::array<float, kDelay>, 2> delay {};
    int dPos = 0;
    double delaySm = 0.0;
    dsp::ButterFilter monoLp, lpRing;
    std::array<std::array<dsp::Biquad, 4>, 2> split {};
    float splitFreq = -1.0f;
    double scEnv = 0.0, scMax = 0.0, vozAmt = 0.0, amtNow = 0.0, gainSm = 1.0, monoAmt = 0.0;
    int scSeen = 0;
    double fastEnv = 0.0, slowEnv = 0.0, runMax = 1.0e-3, onsetPeak = 0.0;
    int sinceOnset = 1 << 30, decayTimer = -1;
    std::array<float, kRing> myRing {};
    std::atomic<long long> myRingLast { -1 };
    double lastGrooveMs = 0.0, lastPhaseMs = 0.0, lastChromaMs = 0.0;
};
} // namespace satelite
