#pragma once

// Módulo 8 · ESPACIO: reverb y delay internos, como envíos dentro de la pista (salida = seco + retorno).
// Reverb: difusores pasa-todo + red de retardos con realimentación (FDN de 8 líneas, matriz de
// Householder), decay en segundos, tamaño, amortiguación de agudos, pre-delay libre o sincronizado.
// Delay: sincronizado al BPM de Ableton (1/32 a 1/2, con puntillo y tresillo), ping-pong, filtros en la
// realimentación. Los dos retornos tienen EQ propia (sin graves: no ensucian el low end) y ducking de
// colas: bajan mientras la pista suena y se abren en los huecos (profundidad sin perder claridad).
// Planos de profundidad del automático: adelante (voz, lead: poca reverb, pre-delay largo),
// medio (synths), fondo (pads, FX: más reverb, más oscura). Kick y bajo, secos.
// Sin latencia: todo el proceso es causal.

#include "ModuleBase.h"
#include "../Dsp/Dynamics.h"

namespace satelite
{
class SpaceModule
{
public:
    static constexpr int kNumDivs = 10;
    static juce::StringArray divNames() { return { "1/32", "1/16", "1/16 punt.", "1/8 tresillo", "1/8", "1/8 punt.", "1/4 tresillo", "1/4", "1/4 punt.", "1/2" }; }
    static double divBeats (int i)
    {
        static const double b[kNumDivs] { 0.125, 0.25, 0.375, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0, 1.0, 1.5, 2.0 };
        return b[juce::jlimit (0, kNumDivs - 1, i)];
    }

    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "rv_on", "Reverb", false);
        addFloat (l, "rv_send", "Reverb envío", -40.0f, 0.0f, -18.0f, "dB");
        addFloat (l, "rv_decay", "Reverb decay", 0.2f, 10.0f, 1.8f, "s", 2.0f, 2);
        addFloat (l, "rv_size", "Reverb tamaño", 0.0f, 100.0f, 60.0f, "%", 0.0f, 0);
        addFloat (l, "rv_damp", "Reverb amortiguación", 1000.0f, 20000.0f, 8000.0f, "Hz", 6000.0f, 0);
        addFloat (l, "rv_pre", "Reverb pre-delay", 0.0f, 250.0f, 20.0f, "ms", 40.0f, 0);
        addChoice (l, "rv_presync", "Reverb pre-delay sinc.", { "Libre", "1/64", "1/32", "1/16" }, 0);
        addFloat (l, "rv_hp", "Reverb sin graves", 20.0f, 1000.0f, 250.0f, "Hz", 200.0f, 0);
        addFloat (l, "rv_lp", "Reverb sin agudos", 1000.0f, 20000.0f, 9000.0f, "Hz", 6000.0f, 0);
        addFloat (l, "rv_duck", "Reverb ducking", 0.0f, 24.0f, 6.0f, "dB");
        addFloat (l, "rv_width", "Reverb ancho", 0.0f, 100.0f, 100.0f, "%", 0.0f, 0);

        addBool (l, "dl_on", "Delay", false);
        addFloat (l, "dl_send", "Delay envío", -40.0f, 0.0f, -20.0f, "dB");
        addChoice (l, "dl_time", "Delay tiempo", divNames(), 5);
        addFloat (l, "dl_fb", "Delay realimentación", 0.0f, 90.0f, 30.0f, "%", 0.0f, 0);
        addBool (l, "dl_pp", "Delay ping-pong", true);
        addFloat (l, "dl_hp", "Delay sin graves", 20.0f, 2000.0f, 400.0f, "Hz", 300.0f, 0);
        addFloat (l, "dl_lp", "Delay sin agudos", 1000.0f, 20000.0f, 6000.0f, "Hz", 6000.0f, 0);
        addFloat (l, "dl_duck", "Delay ducking", 0.0f, 24.0f, 8.0f, "dB");
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        rvOn.attach (s, "rv_on"); rvSend.attach (s, "rv_send"); rvDecay.attach (s, "rv_decay"); rvSize.attach (s, "rv_size");
        rvDamp.attach (s, "rv_damp"); rvPre.attach (s, "rv_pre"); rvPreSync.attach (s, "rv_presync"); rvHp.attach (s, "rv_hp");
        rvLp.attach (s, "rv_lp"); rvDuck.attach (s, "rv_duck"); rvWidth.attach (s, "rv_width");
        dlOn.attach (s, "dl_on"); dlSend.attach (s, "dl_send"); dlTime.attach (s, "dl_time"); dlFb.attach (s, "dl_fb");
        dlPp.attach (s, "dl_pp"); dlHp.attach (s, "dl_hp"); dlLp.attach (s, "dl_lp"); dlDuck.attach (s, "dl_duck");
    }

    void prepare (double sampleRate, int)
    {
        sr = sampleRate;
        const double scale = sr / 48000.0;
        // pre-delay: hasta 250 ms (o 1/16 a 40 BPM = 375 ms)
        preBuf.assign ((size_t) (0.5 * sr) + 4, { 0.0f, 0.0f });
        preW = 0;
        for (int i = 0; i < kLines; ++i)
        {
            lines[(size_t) i].buf.assign ((size_t) (kBaseLen[i] * 1.25 * scale) + 4, 0.0f);
            lines[(size_t) i].w = 0; lines[(size_t) i].lp = 0.0;
        }
        for (int i = 0; i < kDiff; ++i)
        {
            const int len = juce::jmax (1, (int) (kDiffLen[i] * scale));
            for (int c = 0; c < 2; ++c) { diff[(size_t) c][(size_t) i].buf.assign ((size_t) len, 0.0f); diff[(size_t) c][(size_t) i].w = 0; }
        }
        // delay: hasta 2 negras a 40 BPM = 3 s
        for (auto& d : dlBuf) d.assign ((size_t) (3.2 * sr) + 4, 0.0f);
        dlW = 0;
        dlSamples = -1.0;
        for (auto& b : rvHpF) b.clear();
        for (auto& b : rvLpF) b.clear();
        for (auto& b : dlHpF) b.clear();
        for (auto& b : dlLpF) b.clear();
        lastRv = {}; lastDl = {};
        rvAmt = dlAmt = 0.0;
        fade = 1.0 - std::exp (-1.0 / (0.03 * sr));
        envAtt = std::exp (-1.0 / (0.005 * sr)); envRel = std::exp (-1.0 / (0.250 * sr));
        env = 0.0; duckGain = 1.0;
        timeSmooth = 1.0 - std::exp (-1.0 / (0.08 * sr));
        sizeNow = -1.0;
        offNow = 1.0; offSmooth = 1.0 - std::exp (-1.0 / (0.5 * sr));
    }

    void process (float* const* x, int numCh, int n, double bpm)
    {
        const double rT = rvOn.on() ? 1.0 : 0.0, dT = dlOn.on() ? 1.0 : 0.0;
        if (rT + dT == 0.0 && rvAmt + dlAmt < 1.0e-5)
        {
            if (rvAmt + dlAmt > 0.0) clearTails();
            rvAmt = dlAmt = 0.0; duckNow.store (0.0f); return;
        }
        if (bpm < 20.0 || bpm > 400.0) bpm = 120.0;
        const double beat = 60.0 / bpm;
        updateReverb (beat);
        updateDelay (beat);

        const double rvG = dsp::dbToLin (rvSend()), dlG = dsp::dbToLin (dlSend());
        const double offT = dsp::dbToLin (sendOffsetDb.load());   // secciones: más espacio en el break
        const double rvDuckDb = rvDuck(), dlDuckDb = dlDuck();
        const double fb = dlFb() / 100.0;
        const bool pp = dlPp.on();
        const double w = rvWidth() / 100.0;
        const int preLen = (int) preBuf.size(), dlLen = (int) dlBuf[0].size();
        double minDuck = 0.0;

        for (int i = 0; i < n; ++i)
        {
            rvAmt += fade * (rT - rvAmt); dlAmt += fade * (dT - dlAmt);
            offNow += offSmooth * (offT - offNow);
            const float inL = x[0][i], inR = numCh > 1 ? x[1][i] : inL;

            // ducking de colas: el seco empuja, los huecos abren (umbral relativo al nivel de trabajo -18 LUFS)
            const double a = std::fmax (std::fabs (inL), std::fabs (inR));
            env = a > env ? a + envAtt * (env - a) : a + envRel * (env - a);
            const double eDb = dsp::linToDb (env + 1.0e-9);
            const double k = juce::jlimit (0.0, 1.0, (eDb + 40.0) / 22.0);   // -40 dBFS libre, -18 dBFS ducking completo

            double outL = 0.0, outR = 0.0;
            // ---------------- reverb
            if (rvAmt > 1.0e-5)
            {
                preBuf[(size_t) preW] = { inL, inR };
                int rp = preW - preDelay; if (rp < 0) rp += preLen;
                const auto pre = preBuf[(size_t) rp];
                if (++preW >= preLen) preW = 0;
                double l = pre[0], r = pre[1];
                // EQ del envío: sin graves ni agudos ANTES de la cola (así la cola ya nace limpia)
                l = rvLpF[0].process (rvHpF[0].process ((float) l)); r = rvLpF[1].process (rvHpF[1].process ((float) r));
                for (int d = 0; d < kDiff; ++d) { l = diff[0][(size_t) d].process (l); r = diff[1][(size_t) d].process (r); }
                // FDN
                std::array<double, kLines> y {};
                double sum = 0.0;
                for (int j = 0; j < kLines; ++j) { y[(size_t) j] = lines[(size_t) j].read(); sum += y[(size_t) j]; }
                const double h = 2.0 / kLines * sum;
                for (int j = 0; j < kLines; ++j)
                {
                    auto& ln = lines[(size_t) j];
                    double fbv = (y[(size_t) j] - h) * ln.g;
                    ln.lp = fbv + dampCoef * (ln.lp - fbv);
                    const double inj = ((j & 1) ? r : l) * ((j & 2) ? -0.5 : 0.5);
                    ln.write (ln.lp + inj);
                }
                double wl = (y[0] + y[2] + y[4] + y[6] - 0.5 * (y[1] - y[3] + y[5] - y[7])) * 0.5;
                double wr = (y[1] + y[3] + y[5] + y[7] - 0.5 * (y[0] - y[2] + y[4] - y[6])) * 0.5;
                const double m = 0.5 * (wl + wr), s = 0.5 * (wl - wr) * w;
                wl = m + s; wr = m - s;
                const double dg = dsp::dbToLin (-rvDuckDb * k);
                const double gg = rvG * rvAmt * dg * offNow;
                outL += wl * gg; outR += wr * gg;
                minDuck = std::fmin (minDuck, -rvDuckDb * k);
            }
            // ---------------- delay
            if (dlAmt > 1.0e-5)
            {
                dlSamples += timeSmooth * (dlTarget - dlSamples);
                const double rp = dlW - dlSamples;
                const double tl = readFrac (dlBuf[0], rp), tr = readFrac (dlBuf[1], rp);
                double fl = tl * fb, fr = tr * fb;
                fl = dlLpF[0].process (dlHpF[0].process ((float) fl)); fr = dlLpF[1].process (dlHpF[1].process ((float) fr));
                fl = std::tanh (fl); fr = std::tanh (fr);   // la realimentación nunca se dispara
                const double mono = 0.5 * (inL + inR);
                double wL, wR;
                if (pp) { wL = mono + fr; wR = fl; }
                else    { wL = inL + fl;  wR = inR + fr; }
                // el envío también pasa por los filtros (repeticiones sin graves desde la primera)
                dlBuf[0][(size_t) dlW] = (float) wL; dlBuf[1][(size_t) dlW] = (float) wR;
                if (++dlW >= dlLen) dlW = 0;
                const double fl0 = dlLpF[2].process (dlHpF[2].process ((float) tl)), fr0 = dlLpF[3].process (dlHpF[3].process ((float) tr));
                const double dg = dsp::dbToLin (-dlDuckDb * k);
                const double gg = dlG * dlAmt * dg * offNow;
                outL += fl0 * gg; outR += fr0 * gg;
                minDuck = std::fmin (minDuck, -dlDuckDb * k);
            }
            x[0][i] = (float) (inL + outL);
            if (numCh > 1) x[1][i] = (float) (inR + outR);
        }
        duckNow.store ((float) minDuck);
    }

    // ---------------------------------------------------------------- automático
    static Changes autoSettings (const AutoContext& c)
    {
        Changes ch;
        struct Plane { bool rv; float send, decay, size, pre; int preSync; float hp, lp, duck; bool dl; int div; float dlSend, fb, dlDuck; };
        Plane p { false, -18, 1.8f, 60, 20, 0, 250, 9000, 6, false, 5, -20, 30, 8 };
        switch (c.type)
        {
            // adelante: poca reverb, pre-delay largo (la voz queda pegada al oyente y la cola detrás)
            case kVoz:       p = { true, -18.0f, 1.8f, 60.0f, 0.0f, 2, 300.0f, 7000.0f, 8.0f, true, 5, -22.0f, 25.0f, 10.0f }; break;
            case kLead:      p = { true, -20.0f, 1.5f, 55.0f, 0.0f, 2, 350.0f, 8000.0f, 6.0f, true, 5, -24.0f, 30.0f, 8.0f }; break;
            case kClapSnare: p = { true, -20.0f, 1.2f, 45.0f, 10.0f, 0, 300.0f, 8000.0f, 6.0f, false, 5, -20.0f, 30.0f, 8.0f }; break;
            case kHatPerc:   p = { true, -26.0f, 0.8f, 30.0f, 0.0f, 1, 500.0f, 10000.0f, 4.0f, false, 5, -20.0f, 30.0f, 8.0f }; break;
            // medio
            case kSynth:     p = { true, -20.0f, 1.6f, 60.0f, 0.0f, 1, 300.0f, 8000.0f, 6.0f, false, 5, -20.0f, 30.0f, 8.0f }; break;
            // fondo: más reverb, más oscura, sin pre-delay
            case kPad:       p = { true, -14.0f, 3.0f, 85.0f, 0.0f, 0, 250.0f, 6000.0f, 3.0f, false, 5, -20.0f, 30.0f, 8.0f }; break;
            case kFx:        p = { true, -14.0f, 4.0f, 90.0f, 0.0f, 0, 250.0f, 7000.0f, 3.0f, true, 7, -18.0f, 40.0f, 4.0f }; break;
            default:         break;   // kick, bajo, drums, mix bus: secos
        }
        ch.push_back ({ "rv_on", p.rv ? 1.0f : 0.0f });
        if (p.rv)
        {
            // decay en relación al tempo: a más BPM, colas más cortas (que respiren entre golpes)
            float decay = p.decay;
            if (c.bpm > 40.0) decay = juce::jlimit (0.3f, 8.0f, decay * (float) std::sqrt (128.0 / c.bpm));
            ch.push_back ({ "rv_send", p.send });
            ch.push_back ({ "rv_decay", decay });
            ch.push_back ({ "rv_size", p.size });
            ch.push_back ({ "rv_pre", p.pre });
            ch.push_back ({ "rv_presync", (float) p.preSync });
            ch.push_back ({ "rv_hp", p.hp });
            ch.push_back ({ "rv_lp", p.lp });
            ch.push_back ({ "rv_damp", p.lp });
            ch.push_back ({ "rv_duck", p.duck });
            ch.push_back ({ "rv_width", 100.0f });
        }
        ch.push_back ({ "dl_on", p.dl ? 1.0f : 0.0f });
        if (p.dl)
        {
            ch.push_back ({ "dl_time", (float) p.div });
            ch.push_back ({ "dl_send", p.dlSend });
            ch.push_back ({ "dl_fb", p.fb });
            ch.push_back ({ "dl_pp", 1.0f });
            ch.push_back ({ "dl_hp", 400.0f });
            ch.push_back ({ "dl_lp", 5000.0f });
            ch.push_back ({ "dl_duck", p.dlDuck });
        }
        return ch;
    }

    std::atomic<float> duckNow { 0.0f };
    std::atomic<float> sendOffsetDb { 0.0f };   // lo fija el módulo de secciones
    std::atomic<float> delayMs { 0.0f }, preDelayMs { 0.0f };

private:
    static constexpr int kLines = 8, kDiff = 4;
    static constexpr int kBaseLen[kLines] { 1123, 1361, 1597, 1811, 2053, 2251, 2467, 2713 };
    static constexpr int kDiffLen[kDiff] { 142, 107, 379, 277 };

    struct Line
    {
        std::vector<float> buf;
        int w = 0, len = 1;
        double g = 0.5, lp = 0.0;
        inline double read() const { int r = w - len; if (r < 0) r += (int) buf.size(); return buf[(size_t) r]; }
        inline void write (double v) { buf[(size_t) w] = (float) v; if (++w >= (int) buf.size()) w = 0; }
    };
    struct Allpass
    {
        std::vector<float> buf;
        int w = 0;
        inline double process (double x)
        {
            const double d = buf[(size_t) w];
            const double v = x + 0.6 * d;
            buf[(size_t) w] = (float) v;
            if (++w >= (int) buf.size()) w = 0;
            return d - 0.6 * v;
        }
    };

    static double readFrac (const std::vector<float>& b, double pos)
    {
        const int size = (int) b.size();
        while (pos < 0.0) pos += size;
        const int i0 = (int) pos;
        const double f = pos - i0;
        const int i1 = (i0 + 1) % size;
        return b[(size_t) (i0 % size)] * (1.0 - f) + b[(size_t) i1] * f;
    }

    void clearTails()
    {
        for (auto& ln : lines) { std::fill (ln.buf.begin(), ln.buf.end(), 0.0f); ln.lp = 0.0; }
        for (auto& ch : diff) for (auto& d : ch) std::fill (d.buf.begin(), d.buf.end(), 0.0f);
        for (auto& p : preBuf) p = { 0.0f, 0.0f };
        for (auto& d : dlBuf) std::fill (d.begin(), d.end(), 0.0f);
        for (auto& b : rvHpF) b.clear();
        for (auto& b : rvLpF) b.clear();
        for (auto& b : dlHpF) b.clear();
        for (auto& b : dlLpF) b.clear();
    }

    void updateReverb (double beat)
    {
        const std::array<float, 6> now { rvDecay(), rvSize(), rvDamp(), rvHp(), rvLp(), (float) rvPreSync.index() };
        int pre;
        const int sync = rvPreSync.index();
        if (sync > 0) pre = (int) (beat * (sync == 1 ? 1.0 / 16.0 : sync == 2 ? 1.0 / 8.0 : 1.0 / 4.0) * sr);
        else pre = (int) (rvPre() * 0.001 * sr);
        preDelay = juce::jlimit (0, (int) preBuf.size() - 2, pre);
        preDelayMs.store ((float) (1000.0 * preDelay / sr));
        if (now == lastRv) return;
        lastRv = now;
        const double scale = (0.4 + 0.8 * now[1] / 100.0) * sr / 48000.0;   // tamaño 0 % = 0,4x, 100 % = 1,2x
        if (std::fabs (scale - sizeNow) > 1.0e-6)
        {
            sizeNow = scale;
            for (int i = 0; i < kLines; ++i)
                lines[(size_t) i].len = juce::jlimit (1, (int) lines[(size_t) i].buf.size() - 1, (int) (kBaseLen[i] * scale));
        }
        for (int i = 0; i < kLines; ++i)
            lines[(size_t) i].g = std::pow (10.0, -3.0 * lines[(size_t) i].len / (juce::jmax (0.1f, now[0]) * sr));
        dampCoef = std::exp (-2.0 * juce::MathConstants<double>::pi * juce::jlimit (500.0, sr * 0.45, (double) now[2]) / sr);
        const auto hp = dsp::design::highpass (juce::jlimit (20.0, sr * 0.45, (double) now[3]), 0.7071, sr);
        const auto lp = dsp::design::lowpass (juce::jlimit (200.0, sr * 0.45, (double) now[4]), 0.7071, sr);
        for (auto& b : rvHpF) b.c = hp;
        for (auto& b : rvLpF) b.c = lp;
    }

    void updateDelay (double beat)
    {
        dlTarget = juce::jlimit (1.0, (double) dlBuf[0].size() - 4.0, divBeats (dlTime.index()) * beat * sr);
        if (dlSamples < 0.0 || dlAmt < 1.0e-3) dlSamples = dlTarget;   // al prender: sin glissando
        delayMs.store ((float) (1000.0 * dlTarget / sr));
        const std::array<float, 2> now { dlHp(), dlLp() };
        if (now == lastDl) return;
        lastDl = now;
        const auto hp = dsp::design::highpass (juce::jlimit (20.0, sr * 0.45, (double) now[0]), 0.7071, sr);
        const auto lp = dsp::design::lowpass (juce::jlimit (200.0, sr * 0.45, (double) now[1]), 0.7071, sr);
        for (auto& b : dlHpF) b.c = hp;
        for (auto& b : dlLpF) b.c = lp;
    }

    PRef rvOn, rvSend, rvDecay, rvSize, rvDamp, rvPre, rvPreSync, rvHp, rvLp, rvDuck, rvWidth;
    PRef dlOn, dlSend, dlTime, dlFb, dlPp, dlHp, dlLp, dlDuck;

    std::vector<std::array<float, 2>> preBuf;
    int preW = 0, preDelay = 0;
    std::array<Line, kLines> lines;
    std::array<std::array<Allpass, kDiff>, 2> diff;
    std::array<std::vector<float>, 2> dlBuf;
    int dlW = 0;
    double dlSamples = -1.0, dlTarget = 1000.0;
    std::array<dsp::Biquad, 2> rvHpF {}, rvLpF {};
    std::array<dsp::Biquad, 4> dlHpF {}, dlLpF {};
    std::array<float, 6> lastRv {};
    std::array<float, 2> lastDl {};
    double sr = 48000.0, fade = 0.001, rvAmt = 0.0, dlAmt = 0.0, dampCoef = 0.5, sizeNow = -1.0;
    double envAtt = 0.9, envRel = 0.99, env = 0.0, duckGain = 1.0, timeSmooth = 0.001, offNow = 1.0, offSmooth = 0.001;
};
} // namespace satelite
