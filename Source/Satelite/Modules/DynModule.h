#pragma once

// Módulo 4 · DINÁMICA: transient shaper → compresor (con mezcla paralela estilo New York) →
// multibanda de 3 bandas (por ejemplo, controlar solo el sub del bajo) → clipper suave.
// Todo sin latencia. Cada sección entra y sale con un fundido de ~20 ms (sin clicks).

#include "ModuleBase.h"
#include "../Dsp/Dynamics.h"

namespace satelite
{
class DynModule
{
public:
    static constexpr const char* kBandNames[3] { "low", "mid", "high" };
    static juce::String mbId (int b, const char* w) { return juce::String ("mb_") + kBandNames[b] + "_" + w; }

    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "ts_on", "Transientes", false);
        addFloat (l, "ts_att", "Transientes ataque", -12.0f, 12.0f, 0.0f, "dB");
        addFloat (l, "ts_sus", "Transientes sustain", -12.0f, 12.0f, 0.0f, "dB");

        addBool (l, "comp_on", "Compresor", false);
        addFloat (l, "comp_thr", "Comp umbral", -60.0f, 0.0f, -20.0f, "dB");
        addFloat (l, "comp_ratio", "Comp ratio", 1.0f, 20.0f, 2.0f, ":1", 4.0f);
        addFloat (l, "comp_att", "Comp ataque", 0.1f, 100.0f, 10.0f, "ms", 10.0f);
        addFloat (l, "comp_rel", "Comp release", 10.0f, 1000.0f, 100.0f, "ms", 120.0f, 0);
        addFloat (l, "comp_knee", "Comp knee", 0.0f, 12.0f, 6.0f, "dB");
        addBool (l, "comp_autorel", "Comp release auto", true);
        addFloat (l, "comp_makeup", "Comp makeup", -6.0f, 24.0f, 0.0f, "dB");
        addFloat (l, "comp_mix", "Comp mezcla (paralela)", 0.0f, 100.0f, 100.0f, "%", 0.0f, 0);

        addBool (l, "mb_on", "Multibanda", false);
        addFloat (l, "mb_f1", "Multibanda corte 1", 40.0f, 500.0f, 120.0f, "Hz", 120.0f, 0);
        addFloat (l, "mb_f2", "Multibanda corte 2", 500.0f, 10000.0f, 2500.0f, "Hz", 2500.0f, 0);
        addFloat (l, "mb_att", "Multibanda ataque", 0.5f, 100.0f, 10.0f, "ms", 10.0f);
        addFloat (l, "mb_rel", "Multibanda release", 10.0f, 1000.0f, 120.0f, "ms", 120.0f, 0);
        const char* names[3] { "graves", "medios", "agudos" };
        for (int b = 0; b < 3; ++b)
        {
            const juce::String n = juce::String ("MB ") + names[b] + " ";
            l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { mbId (b, "on"), 1 }, n + "on", false));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { mbId (b, "thr"), 1 }, n + "umbral",
                                                                juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -20.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("dB")));
            juce::NormalisableRange<float> rr (1.0f, 20.0f); rr.setSkewForCentre (4.0f);
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { mbId (b, "ratio"), 1 }, n + "ratio", rr, 3.0f));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { mbId (b, "gain"), 1 }, n + "ganancia",
                                                                juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("dB")));
        }

        addBool (l, "clip_on", "Clipper", false);
        addFloat (l, "clip_thr", "Clipper umbral", -24.0f, 0.0f, -1.0f, "dBFS");
        addBool (l, "clip_soft", "Clipper suave", true);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        tsOn.attach (s, "ts_on"); tsAtt.attach (s, "ts_att"); tsSus.attach (s, "ts_sus");
        cOn.attach (s, "comp_on"); cThr.attach (s, "comp_thr"); cRatio.attach (s, "comp_ratio"); cAtt.attach (s, "comp_att");
        cRel.attach (s, "comp_rel"); cKnee.attach (s, "comp_knee"); cAuto.attach (s, "comp_autorel"); cMakeup.attach (s, "comp_makeup");
        cMix.attach (s, "comp_mix");
        mbOn.attach (s, "mb_on"); mbF1.attach (s, "mb_f1"); mbF2.attach (s, "mb_f2"); mbAtt.attach (s, "mb_att"); mbRel.attach (s, "mb_rel");
        for (int b = 0; b < 3; ++b)
        {
            mbBand[(size_t) b].on.p = s.getRawParameterValue (mbId (b, "on"));
            mbBand[(size_t) b].thr.p = s.getRawParameterValue (mbId (b, "thr"));
            mbBand[(size_t) b].ratio.p = s.getRawParameterValue (mbId (b, "ratio"));
            mbBand[(size_t) b].gain.p = s.getRawParameterValue (mbId (b, "gain"));
        }
        clOn.attach (s, "clip_on"); clThr.attach (s, "clip_thr"); clSoft.attach (s, "clip_soft");
    }

    void prepare (double sampleRate, int)
    {
        sr = sampleRate;
        ts.prepare (sr); comp.prepare (sr); xo.prepare (sr);
        for (auto& c : mbComp) c.prepare (sr);
        clip.reset();
        fade = 1.0 - std::exp (-1.0 / (0.02 * sr));
        tsAmt = cAmt = mbAmt = clAmt = 0.0;
    }

    void process (float* const* x, int numCh, int n)
    {
        const double tsT = tsOn.on() ? 1.0 : 0.0, cT = cOn.on() ? 1.0 : 0.0, mbT = mbOn.on() ? 1.0 : 0.0, clT = clOn.on() ? 1.0 : 0.0;
        if (tsT + cT + mbT + clT == 0.0 && tsAmt + cAmt + mbAmt + clAmt < 1.0e-4)
        {
            tsAmt = cAmt = mbAmt = clAmt = 0.0;
            grComp.store (0.0f); for (auto& g : grMb) g.store (0.0f); tsNow.store (0.0f); clipNow.store (0.0f);
            return;
        }

        // ajustes del bloque
        dsp::Compressor::Settings cs;
        cs.thresholdDb = cThr(); cs.ratio = cRatio(); cs.attackMs = cAtt(); cs.releaseMs = cRel(); cs.kneeDb = cKnee();
        cs.autoRelease = cAuto.on();
        comp.setSettings (cs);
        const float makeup = (float) dsp::dbToLin (cMakeup()), mix = cMix() / 100.0f;
        const float tA = tsAtt(), tS = tsSus();
        xo.setFrequencies (mbF1(), juce::jmax (mbF1() * 2.0f, mbF2()));
        std::array<float, 3> bandGain {};
        std::array<bool, 3> bandOn {};
        for (int b = 0; b < 3; ++b)
        {
            dsp::Compressor::Settings ms;
            ms.thresholdDb = mbBand[(size_t) b].thr(); ms.ratio = mbBand[(size_t) b].ratio();
            ms.attackMs = mbAtt() * (b == 0 ? 2.0f : b == 1 ? 1.0f : 0.5f);   // graves más lentos, agudos más rápidos
            ms.releaseMs = mbRel() * (b == 0 ? 1.5f : b == 1 ? 1.0f : 0.7f);
            ms.kneeDb = 6.0f; ms.autoRelease = true;
            mbComp[(size_t) b].setSettings (ms);
            bandOn[(size_t) b] = mbBand[(size_t) b].on.on();
            bandGain[(size_t) b] = (float) dsp::dbToLin (mbBand[(size_t) b].gain());
        }
        const float clipT = (float) dsp::dbToLin (clThr());
        const bool soft = clSoft.on();

        double maxGr = 0.0, maxTs = 0.0, clipped = 0.0;
        std::array<double, 3> maxMb {};
        for (int i = 0; i < n; ++i)
        {
            tsAmt += fade * (tsT - tsAmt); cAmt += fade * (cT - cAmt); mbAmt += fade * (mbT - mbAmt); clAmt += fade * (clT - clAmt);

            // transient shaper
            if (tsAmt > 1.0e-4)
            {
                float det = 0.0f;
                for (int c = 0; c < numCh; ++c) det = std::fmax (det, std::fabs (x[c][i]));
                const float g = ts.gainFor (det, (float) (tA * tsAmt), (float) (tS * tsAmt));
                for (int c = 0; c < numCh; ++c) x[c][i] *= g;
                maxTs = std::fabs (ts.currentDb()) > std::fabs (maxTs) ? ts.currentDb() : maxTs;
            }

            // compresor + paralela
            if (cAmt > 1.0e-4)
            {
                float det = 0.0f;
                for (int c = 0; c < numCh; ++c) det = std::fmax (det, std::fabs (x[c][i]));
                const float g = comp.gainFor (det);
                const float wet = (float) (mix * cAmt);
                const float k = (1.0f - wet) + wet * g * makeup;
                for (int c = 0; c < numCh; ++c) x[c][i] *= k;
                maxGr = std::fmin (maxGr, comp.currentGrDb());
            }

            // multibanda
            if (mbAmt > 1.0e-4)
            {
                float lo[2] {}, mi[2] {}, hi[2] {};
                for (int c = 0; c < numCh; ++c) xo.split (c, x[c][i], lo[c], mi[c], hi[c]);
                float g[3] { 1.0f, 1.0f, 1.0f };
                float* parts[3] { lo, mi, hi };
                for (int b = 0; b < 3; ++b)
                {
                    float det = 0.0f;
                    for (int c = 0; c < numCh; ++c) det = std::fmax (det, std::fabs (parts[b][c]));
                    const float gc = mbComp[(size_t) b].gainFor (det);
                    g[b] = (bandOn[(size_t) b] ? gc : 1.0f) * bandGain[(size_t) b];
                    if (bandOn[(size_t) b]) maxMb[(size_t) b] = std::fmin (maxMb[(size_t) b], mbComp[(size_t) b].currentGrDb());
                }
                for (int c = 0; c < numCh; ++c)
                {
                    const float proc = lo[c] * g[0] + mi[c] * g[1] + hi[c] * g[2];
                    x[c][i] = (float) (x[c][i] + mbAmt * (proc - x[c][i]));
                }
            }

            // clipper (ADAA)
            if (clAmt > 1.0e-4)
                for (int c = 0; c < numCh; ++c)
                {
                    const float in = x[c][i];
                    const float y = clip.process (c, in, clipT, soft);
                    clipped = std::fmax (clipped, std::fabs (in) - std::fabs (y));
                    x[c][i] = (float) (in + clAmt * (y - in));
                }
        }
        grComp.store ((float) maxGr);
        for (int b = 0; b < 3; ++b) grMb[(size_t) b].store ((float) maxMb[(size_t) b]);
        tsNow.store ((float) maxTs);
        clipNow.store ((float) dsp::linToDb (1.0 + clipped / juce::jmax (1.0e-6f, clipT)));
    }

    // ---------------------------------------------------------------- automático
    static Changes autoSettings (const AutoContext& c)
    {
        Changes ch;
        const int t = c.type;
        const float L = c.levelP90;            // nivel alto típico (RMS de 10 ms)
        const bool haveLevel = L > -80.0f;

        struct Style { bool comp; float ratio, gr, att, rel, mix; float tsA, tsS; bool clip; bool mb; };
        Style s { false, 2, 0, 10, 100, 100, 0, 0, false, false };
        switch (t)
        {
            case kKick:      s = { true, 2.0f, 2.0f, 20.0f, 60.0f, 100.0f, 2.0f, -1.0f, false, false }; break;
            case kDrumsKick:
            case kDrums:     s = { true, 6.0f, 6.0f, 5.0f, 80.0f, 35.0f, 0.0f, 0.0f, true, false }; break;   // paralela New York
            case kClapSnare: s = { true, 3.0f, 3.0f, 8.0f, 80.0f, 100.0f, 3.0f, 0.0f, false, false }; break;
            case kHatPerc:   s = { false, 2.0f, 0.0f, 10.0f, 80.0f, 100.0f, 1.5f, -2.0f, false, false }; break;
            case kBajo:      s = { true, 3.0f, 3.0f, 10.0f, 80.0f, 100.0f, 0.0f, 0.0f, false, true }; break;
            case kVoz:       s = { true, 3.0f, 4.0f, 5.0f, 80.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
            case kLead:      s = { true, 2.5f, 3.0f, 15.0f, 100.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
            case kSynth:     s = { true, 2.0f, 2.0f, 20.0f, 120.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
            case kPad:       s = { true, 2.0f, 2.0f, 40.0f, 200.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
            case kMixBus:    s = { true, 2.0f, 1.5f, 30.0f, 100.0f, 100.0f, 0.0f, 0.0f, false, false }; break;   // glue
            case kFx:        s = { false, 2.0f, 0.0f, 10.0f, 100.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
            default:         s = { true, 2.0f, 2.0f, 15.0f, 100.0f, 100.0f, 0.0f, 0.0f, false, false }; break;
        }

        const bool comp = s.comp && haveLevel && s.gr > 0.0f;
        ch.push_back ({ "comp_on", comp ? 1.0f : 0.0f });
        if (comp)
        {
            const float thr = juce::jlimit (-60.0f, -1.0f, L - s.gr / (1.0f - 1.0f / s.ratio));
            ch.push_back ({ "comp_thr", thr });
            ch.push_back ({ "comp_ratio", s.ratio });
            ch.push_back ({ "comp_att", s.att });
            ch.push_back ({ "comp_rel", s.rel });
            ch.push_back ({ "comp_knee", 6.0f });
            ch.push_back ({ "comp_autorel", 1.0f });
            ch.push_back ({ "comp_mix", s.mix });
            ch.push_back ({ "comp_makeup", s.gr * (s.mix < 99.0f ? 0.7f : 0.5f) });
        }

        const bool tsOnNow = std::fabs (s.tsA) > 0.01f || std::fabs (s.tsS) > 0.01f;
        ch.push_back ({ "ts_on", tsOnNow ? 1.0f : 0.0f });
        ch.push_back ({ "ts_att", s.tsA });
        ch.push_back ({ "ts_sus", s.tsS });

        // multibanda: en el bajo, solo los graves (sub parejo)
        const bool mb = s.mb && c.hasSpectrum();
        ch.push_back ({ "mb_on", mb ? 1.0f : 0.0f });
        if (mb)
        {
            const float f1 = 100.0f;
            const float lowLvl = c.analyzer->bandDb (20.0, f1) + c.levelOffset;
            ch.push_back ({ "mb_f1", f1 });
            ch.push_back ({ "mb_f2", 2500.0f });
            ch.push_back ({ mbId (0, "on"), 1.0f });
            ch.push_back ({ mbId (0, "ratio"), 4.0f });
            ch.push_back ({ mbId (0, "thr"), juce::jlimit (-60.0f, -1.0f, lowLvl + 1.0f) });
            ch.push_back ({ mbId (0, "gain"), 1.0f });
            ch.push_back ({ mbId (1, "on"), 0.0f });
            ch.push_back ({ mbId (2, "on"), 0.0f });
        }

        // clipper suave en drums: afeita ~2 dB de picos
        const bool clipNowOn = s.clip && c.peakDb > -60.0f;
        ch.push_back ({ "clip_on", clipNowOn ? 1.0f : 0.0f });
        if (clipNowOn)
        {
            ch.push_back ({ "clip_thr", juce::jlimit (-24.0f, 0.0f, c.peakDb + c.trimDb - 2.0f) });
            ch.push_back ({ "clip_soft", 1.0f });
        }
        return ch;
    }

    std::atomic<float> grComp { 0.0f }, tsNow { 0.0f }, clipNow { 0.0f };
    std::array<std::atomic<float>, 3> grMb {};

private:
    PRef tsOn, tsAtt, tsSus, cOn, cThr, cRatio, cAtt, cRel, cKnee, cAuto, cMakeup, cMix, mbOn, mbF1, mbF2, mbAtt, mbRel, clOn, clThr, clSoft;
    struct MbParams { PRef on, thr, ratio, gain; };
    std::array<MbParams, 3> mbBand;
    dsp::TransientShaper ts;
    dsp::Compressor comp;
    std::array<dsp::Compressor, 3> mbComp;
    dsp::Crossover3 xo;
    dsp::AdaaClipper clip;
    double sr = 48000.0, fade = 0.001, tsAmt = 0.0, cAmt = 0.0, mbAmt = 0.0, clAmt = 0.0;
};
} // namespace satelite
