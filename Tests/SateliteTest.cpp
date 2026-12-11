// Tests de SATELITE: DSP de la instancia, Red entre instancias, gain staging, balance y deshacer.
// Al final guarda capturas PNG de la interfaz con varias instancias en la Red.
#include "../Source/Satelite/PluginProcessor.h"
#include "../Source/Satelite/PluginEditor.h"
#include <cstdio>
#include <functional>
using satelite::EqModule;
using satelite::LowModule;

static int failures = 0;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) std::printf ("  ok    " __VA_ARGS__);               \
        else { std::printf ("  FALLA " __VA_ARGS__); ++failures; }    \
        std::printf ("\n");                                           \
    } while (0)

static constexpr double kSr = 48000.0;
static constexpr int kBlock = 512;

static void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

static void snap (juce::Component& c, const juce::String& name)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
    juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile (name);
    f.deleteFile();
    juce::FileOutputStream os (f);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("  captura %s\n", f.getFullPathName().toRawUTF8());
}

static std::unique_ptr<SateliteProcessor> makeProc (const juce::String& trackName, juce::uint32 colour)
{
    auto p = std::make_unique<SateliteProcessor>();
    p->setPlayConfigDetails (2, 2, kSr, kBlock);
    p->prepareToPlay (kSr, kBlock);
    juce::AudioProcessor::TrackProperties tp;
    tp.name = trackName;
    tp.colour = juce::Colour (colour);
    p->updateTrackProperties (tp);
    p->tick();
    return p;
}

static void setP (SateliteProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

// Fuentes sintéticas de un tema psy a 140 BPM
struct Source
{
    enum Kind { Kick, Bass, Hat, Lead, Pad } kind;
    float gainDb;
    double phase = 0.0;
    juce::Random rng { 11 };
    float lp = 0.0f;

    void render (juce::AudioBuffer<float>& b, long long t0)
    {
        const double beat = 60.0 / 140.0, pi = juce::MathConstants<double>::pi;
        const float g = juce::Decibels::decibelsToGain (gainDb);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double ts = (double) (t0 + i) / kSr;
            const double inBeat = std::fmod (ts, beat), six = std::fmod (ts, beat / 4.0);
            const int step = (int) (inBeat / (beat / 4.0));
            double l = 0.0, r = 0.0;
            switch (kind)
            {
                case Kick: { phase += 2 * pi * (45.0 + 105.0 * std::exp (-inBeat * 30.0)) / kSr; l = r = std::sin (phase) * std::exp (-inBeat * 7.0); break; }
                case Bass: { phase += 2 * pi * 55.0 / kSr; l = r = (step == 0 ? 0.0 : std::exp (-six * 18.0)) * std::tanh (2.0 * std::sin (phase)); break; }
                case Hat:  { const float n = rng.nextFloat() * 2 - 1; lp += 0.5f * (n - lp); l = r = (step == 2 ? std::exp (-six * 60.0) : 0.0) * (n - lp); break; }
                case Lead: { phase += 2 * pi * 440.0 / kSr; l = std::sin (phase) * 0.6; r = std::sin (phase * 1.002) * 0.6; break; }
                case Pad:  { phase += 2 * pi * 220.0 / kSr; l = 0.4 * std::sin (phase); r = 0.4 * std::sin (phase * 1.004); break; }
            }
            b.setSample (0, i, (float) (l * g));
            b.setSample (1, i, (float) (r * g));
        }
    }
};

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::MidiBuffer midi;
    std::setvbuf (stdout, nullptr, _IONBF, 0);   // si algo se cae, el log queda completo

    //==========================================================================
    std::printf ("Balance (función pura)\n");
    {
        using namespace satelite;
        std::vector<BalanceEntry> e (3);
        e[0].id = 0; e[0].type = kKick;   e[0].activeLufs = -10.0f;
        e[1].id = 1; e[1].type = kBajo;   e[1].activeLufs = -10.0f;
        e[2].id = 2; e[2].type = kHatPerc; e[2].activeLufs = -10.0f;
        BalanceSettings bs; bs.strength = 1.0f;
        computeBalance (e, bs);
        CHECK (std::fabs (e[0].newFaderDb - 1.5f) < 0.01f, "kick +1.5 dB (%.2f)", e[0].newFaderDb);
        CHECK (std::fabs (e[1].newFaderDb) < 0.01f, "bajo queda en 0 (%.2f)", e[1].newFaderDb);
        CHECK (std::fabs (e[2].newFaderDb + 6.0f) < 0.01f, "hat limitado a -6 dB por pasada (%.2f)", e[2].newFaderDb);

        bs.strength = 0.0f;
        computeBalance (e, bs);
        CHECK (! e[0].changed && ! e[1].changed && ! e[2].changed, "fuerza 0 no toca nada");

        // canales de un grupo con su bus: se comparan entre ellos, no con el resto
        std::vector<BalanceEntry> g (3);
        g[0].id = 0; g[0].level = kBus;   g[0].type = kDrums;    g[0].activeLufs = -12.0f;
        g[1].id = 1; g[1].level = kCanal; g[1].type = kClapSnare; g[1].group = kGDrums; g[1].activeLufs = -12.0f;
        g[2].id = 2; g[2].level = kCanal; g[2].type = kHatPerc;   g[2].group = kGDrums; g[2].activeLufs = -12.0f;
        bs.strength = 1.0f;
        computeBalance (g, bs);
        CHECK (! g[0].changed, "bus solo en su conjunto: no se mueve");
        CHECK (std::fabs ((g[1].newFaderDb - g[2].newFaderDb) - 6.0f) < 0.01f, "clap vs hat dentro del grupo: 6 dB (pasada limitada)");

        CHECK (std::fabs (gainStagingTrim (-30.0f, -20.0f) - 12.0f) < 0.01f, "gain staging +12 dB a -18 LUFS");
        CHECK (std::fabs (gainStagingTrim (-30.0f, -8.0f) - 2.0f) < 0.01f, "gain staging frenado por el pico (-6 dBFS)");
        CHECK (guessType ("Kick 2") == kKick && guessType ("SUB BASS") == kBajo && guessType ("Hi Hat") == kHatPerc
               && guessType ("Lead Acid") == kLead && guessType ("Vocal Chop") == kVoz && guessType ("Drums") == kDrums,
               "tipo adivinado por el nombre de la pista");
    }

    //==========================================================================
    std::printf ("DSP de una instancia\n");
    {
        auto p = makeProc ("Test", 0xffff8800);
        CHECK (p->getLatencySamples() == 0, "latencia 0");
        juce::AudioBuffer<float> b (2, kBlock);
        auto run = [&] (float v)
        {
            for (int k = 0; k < 20; ++k) { for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (b.getWritePointer (ch), v, kBlock); p->processBlock (b, midi); }
            return b.getSample (0, kBlock - 1);
        };
        CHECK (std::fabs (run (0.5f) - 0.5f) < 1e-5f, "unitario por defecto");
        setP (*p, "fader", -6.0f);
        CHECK (std::fabs (run (0.5f) - 0.5f * juce::Decibels::decibelsToGain (-6.0f)) < 1e-4f, "fader -6 dB");
        setP (*p, "pol", 1.0f);
        CHECK (run (0.5f) < 0.0f, "polaridad invertida");
        setP (*p, "mute", 1.0f);
        CHECK (std::fabs (run (0.5f)) < 1e-6f, "mute");
        setP (*p, "mute", 0.0f); setP (*p, "pol", 0.0f); setP (*p, "fader", -48.0f);
        CHECK (std::fabs (run (0.5f)) < 1e-6f, "fader al minimo = -inf");

        // rampa sin saltos al invertir polaridad a mitad de bloque
        setP (*p, "fader", 0.0f);
        run (0.5f);
        setP (*p, "pol", 1.0f);
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (b.getWritePointer (ch), 0.5f, kBlock);
        p->processBlock (b, midi);
        float maxJump = 0.0f;
        for (int i = 1; i < kBlock; ++i) maxJump = juce::jmax (maxJump, std::fabs (b.getSample (0, i) - b.getSample (0, i - 1)));
        CHECK (maxJump < 0.01f, "cambio de polaridad con rampa (salto max %.4f)", maxJump);
        CHECK (p->getType() == satelite::kOtro, "nombre 'Test' no adivina tipo");
    }

    //==========================================================================
    std::printf ("Limpieza: filtros y gate\n");
    {
        auto p = makeProc ("Filtro", 0xff888888);
        setP (*p, "hpf_on", 1.0f); setP (*p, "hpf_freq", 200.0f); setP (*p, "hpf_slope", 1.0f);
        auto toneDb = [&] (double hz)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            double ph = 0.0, peak = 0.0;
            for (int k = 0; k < 60; ++k)
            {
                for (int i = 0; i < kBlock; ++i) { ph += 2 * juce::MathConstants<double>::pi * hz / kSr; b.setSample (0, i, (float) (0.5 * std::sin (ph))); b.setSample (1, i, (float) (0.5 * std::sin (ph))); }
                p->processBlock (b, midi);
                if (k > 40) peak = juce::jmax (peak, (double) b.getMagnitude (0, 0, kBlock));
            }
            return 20.0 * std::log10 (peak / 0.5);
        };
        const double a50 = toneDb (50.0), a1k = toneDb (1000.0);
        CHECK (a50 < -40.0, "HPF 200 Hz 24 dB/oct: 50 Hz a %.1f dB", a50);
        CHECK (std::fabs (a1k) < 0.3, "HPF: 1 kHz intacto (%.2f dB)", a1k);
        CHECK (std::fabs (20 * std::log10 (p->clean.magnitude (200.0)) + 3.0) < 0.3, "HPF: -3 dB en la frecuencia de corte");
        setP (*p, "hpf_on", 0.0f);
        setP (*p, "lpf_on", 1.0f); setP (*p, "lpf_freq", 2000.0f); setP (*p, "lpf_slope", 0.0f);
        const double l8k = toneDb (8000.0), l200 = toneDb (200.0);
        CHECK (l8k < -20.0 && std::fabs (l200) < 0.3, "LPF 2 kHz 12 dB/oct: 8 kHz a %.1f dB, 200 Hz a %.2f dB", l8k, l200);
        setP (*p, "lpf_on", 0.0f);

        // gate: ruido de fondo -60 dBFS entre golpes de -6 dBFS
        setP (*p, "gate_on", 1.0f); setP (*p, "gate_thr", -40.0f); setP (*p, "gate_ratio", 20.0f); setP (*p, "gate_range", 40.0f);
        juce::AudioBuffer<float> b (2, kBlock);
        juce::Random rng (3);
        double tailRms = 0.0; int tailN = 0;
        for (int k = 0; k < 200; ++k)
        {
            const bool hit = (k % 50) < 5;
            for (int i = 0; i < kBlock; ++i)
            {
                const float v = (hit ? 0.5f : 0.001f) * (rng.nextFloat() * 2 - 1);
                b.setSample (0, i, v); b.setSample (1, i, v);
            }
            p->processBlock (b, midi);
            if (! hit && (k % 50) > 20) { tailRms += b.getRMSLevel (0, 0, kBlock); ++tailN; }
        }
        const double tail = 20 * std::log10 (tailRms / tailN + 1e-12);
        CHECK (tail < -85.0, "gate: el ruido entre golpes baja a %.1f dBFS", tail);
    }

    //==========================================================================
    std::printf ("EQ: campana, M/S, dinamica, anti-choque y resonancias\n");
    {
        auto p = makeProc ("EqTest", 0xff888888);
        // tono estéreo: mismo (mono) o en contrafase (solo Side)
        auto toneDb = [&] (double hz, double amp, bool antiPhase)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            double ph = 0.0, peak = 0.0;
            for (int k = 0; k < 80; ++k)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    ph += 2 * juce::MathConstants<double>::pi * hz / kSr;
                    const float v = (float) (amp * std::sin (ph));
                    b.setSample (0, i, v); b.setSample (1, i, antiPhase ? -v : v);
                }
                p->processBlock (b, midi);
                if (k > 60) peak = juce::jmax (peak, (double) b.getMagnitude (0, 0, kBlock));
            }
            return 20.0 * std::log10 (peak / amp);
        };
        setP (*p, "eq1_on", 1.0f); setP (*p, "eq1_shape", 1.0f); setP (*p, "eq1_freq", 1000.0f);
        setP (*p, "eq1_gain", 6.0f); setP (*p, "eq1_q", 1.0f);
        const double g1k = toneDb (1000.0, 0.25, false), g100 = toneDb (100.0, 0.25, false);
        CHECK (std::fabs (g1k - 6.0) < 0.2, "campana +6 dB en 1 kHz (%.2f)", g1k);
        CHECK (std::fabs (g100) < 0.5, "campana: 100 Hz casi intacto (%.2f)", g100);

        setP (*p, "eq1_ms", 2.0f); setP (*p, "eq1_gain", -12.0f);   // solo Side
        const double mono = toneDb (1000.0, 0.25, false), side = toneDb (1000.0, 0.25, true);
        CHECK (std::fabs (mono) < 0.2 && std::fabs (side + 12.0) < 0.3, "M/S: corte en Side no toca el mono (%.2f / %.2f)", mono, side);

        setP (*p, "eq1_ms", 0.0f); setP (*p, "eq1_gain", -6.0f); setP (*p, "eq1_dyn", 1.0f); setP (*p, "eq1_thr", -25.0f);
        const double quiet = toneDb (1000.0, 0.01, false), loud = toneDb (1000.0, 0.5, false);
        CHECK (std::fabs (quiet) < 0.5, "EQ dinamica: senal baja sin corte (%.2f)", quiet);
        CHECK (loud < -5.0, "EQ dinamica: senal fuerte cortada (%.2f)", loud);
        setP (*p, "eq1_on", 0.0f);

        // resonancia en 3 kHz sobre ruido
        setP (*p, "res_on", 1.0f); setP (*p, "res_depth", 6.0f);
        juce::AudioBuffer<float> b (2, kBlock);
        juce::Random rng (5);
        double ph = 0.0;
        for (int k = 0; k < 200; ++k)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                ph += 2 * juce::MathConstants<double>::pi * 3000.0 / kSr;
                const float v = 0.05f * (rng.nextFloat() * 2 - 1) + 0.2f * (float) std::sin (ph);
                b.setSample (0, i, v); b.setSample (1, i, v);
            }
            p->processBlock (b, midi);
            if (k % 8 == 0) p->tick();
        }
        bool found = false;
        for (int r = 0; r < EqModule::kNumRes; ++r)
            if (std::fabs (p->eq.resFreq[(size_t) r].load() / 3000.0f - 1.0f) < 0.05f && p->eq.resGainNow (r) < -1.0f) found = true;
        CHECK (found, "supresor de resonancias encuentra y corta 3 kHz");
        setP (*p, "res_on", 0.0f);
    }
    //==========================================================================
    std::printf ("Dinamica: compresor, paralela, multibanda, clipper, transientes\n");
    {
        auto p = makeProc ("DynTest", 0xff888888);
        auto toneOut = [&] (double hz, double amp, int blocks = 120)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            double ph = 0.0, sumSq = 0.0, peak = 0.0; long cnt = 0;
            for (int k = 0; k < blocks; ++k)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    ph += 2 * juce::MathConstants<double>::pi * hz / kSr;
                    const float v = (float) (amp * std::sin (ph));
                    b.setSample (0, i, v); b.setSample (1, i, v);
                }
                p->processBlock (b, midi);
                if (k > blocks * 3 / 4)
                    for (int i = 0; i < kBlock; ++i) { const double y = b.getSample (0, i); sumSq += y * y; ++cnt; peak = juce::jmax (peak, std::fabs (y)); }
            }
            return std::make_pair (10.0 * std::log10 (sumSq / cnt / (amp * amp * 0.5)), peak);
        };
        setP (*p, "comp_on", 1.0f); setP (*p, "comp_thr", -20.0f); setP (*p, "comp_ratio", 4.0f);
        setP (*p, "comp_knee", 0.0f); setP (*p, "comp_att", 1.0f); setP (*p, "comp_makeup", 0.0f); setP (*p, "comp_mix", 100.0f);
        const double gr = toneOut (1000.0, 0.5).first;
        CHECK (std::fabs (gr + 8.25) < 1.0, "compresor 4:1, 11 dB sobre el umbral: %.2f dB (teorico -8.25)", gr);
        setP (*p, "comp_mix", 50.0f);
        const double par = toneOut (1000.0, 0.5).first;
        CHECK (par > gr + 3.0 && par < -1.0, "paralela 50 %%: %.2f dB (menos reduccion, mismo color)", par);
        setP (*p, "comp_on", 0.0f); setP (*p, "comp_mix", 100.0f);

        setP (*p, "mb_on", 1.0f);
        bool flat = true;
        for (double f : { 50.0, 120.0, 1000.0, 2500.0, 8000.0 }) { const double d = toneOut (f, 0.25).first; if (std::fabs (d) > 0.15) flat = false; }
        CHECK (flat, "multibanda sin compresion: suma plana (LR4)");
        setP (*p, "mb_low_on", 1.0f); setP (*p, "mb_low_thr", -30.0f); setP (*p, "mb_low_ratio", 10.0f);
        const double sub = toneOut (50.0, 0.5).first, mid = toneOut (1000.0, 0.5).first;
        CHECK (sub < -6.0 && std::fabs (mid) < 0.3, "multibanda: solo el sub se comprime (50 Hz %.1f dB, 1 kHz %.2f dB)", sub, mid);
        setP (*p, "mb_on", 0.0f); setP (*p, "mb_low_on", 0.0f);

        setP (*p, "clip_on", 1.0f); setP (*p, "clip_thr", -6.0f); setP (*p, "clip_soft", 1.0f);
        const double pk = toneOut (100.0, 1.0).second;
        CHECK (pk < 0.505, "clipper suave a -6 dBFS: pico %.3f", pk);
        setP (*p, "clip_on", 0.0f);

        // transientes: +6 dB de ataque levanta los golpes
        auto pulsePeak = [&]
        {
            juce::AudioBuffer<float> b (2, kBlock);
            double peak = 0.0;
            for (int k = 0; k < 100; ++k)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const int t = (k * kBlock + i) % 12000;
                    const float v = (float) (0.3 * std::exp (-t / 2000.0) * std::sin (2 * juce::MathConstants<double>::pi * 80.0 * t / kSr));
                    b.setSample (0, i, v); b.setSample (1, i, v);
                }
                p->processBlock (b, midi);
                if (k > 50) peak = juce::jmax (peak, (double) b.getMagnitude (0, 0, kBlock));
            }
            return peak;
        };
        const double before = pulsePeak();
        setP (*p, "ts_on", 1.0f); setP (*p, "ts_att", 6.0f);
        const double after = pulsePeak();
        CHECK (after > before * 1.25, "transient shaper: ataque +6 dB sube el golpe (%.3f -> %.3f)", before, after);
        setP (*p, "ts_on", 0.0f);
    }
    //==========================================================================
    std::printf ("Color: saturacion y de-esser\n");
    {
        using namespace satelite;
        auto p = makeProc ("ColorTest", 0xff888888);
        // genera una señal, la procesa y devuelve la salida del último cuarto (canal izquierdo)
        auto runSig = [&] (std::function<float (long)> gen, int blocks)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            std::vector<float> in, out;
            for (int k = 0; k < blocks; ++k)
            {
                for (int i = 0; i < kBlock; ++i) { const float v = gen ((long) k * kBlock + i); b.setSample (0, i, v); b.setSample (1, i, v); }
                if (k >= blocks * 3 / 4) for (int i = 0; i < kBlock; ++i) in.push_back (b.getSample (0, i));
                p->processBlock (b, midi);
                if (k >= blocks * 3 / 4) for (int i = 0; i < kBlock; ++i) out.push_back (b.getSample (0, i));
            }
            return std::make_pair (in, out);
        };
        auto level = [] (const std::vector<float>& v, double hz)   // Goertzel: amplitud en dB
        {
            const double w = 2 * juce::MathConstants<double>::pi * hz / kSr, cw = 2 * std::cos (w);
            double s1 = 0, s2 = 0;
            for (float x : v) { const double s0 = x + cw * s1 - s2; s2 = s1; s1 = s0; }
            const double mag = std::sqrt (s1 * s1 + s2 * s2 - cw * s1 * s2) * 2.0 / (double) v.size();
            return 20.0 * std::log10 (mag + 1e-12);
        };
        auto rmsDb = [] (const std::vector<float>& v) { double a = 0; for (float x : v) a += x * x; return 10 * std::log10 (a / v.size() + 1e-20); };
        auto sine = [] (double hz, double amp) { return [hz, amp] (long t) { return (float) (amp * std::sin (2 * juce::MathConstants<double>::pi * hz * t / kSr)); }; };

        // apagado: transparente
        {
            auto r = runSig (sine (100.0, 0.5), 40);
            double d = 0; for (size_t i = 0; i < r.first.size(); ++i) d = juce::jmax (d, (double) std::fabs (r.first[i] - r.second[i]));
            CHECK (d < 1e-6, "color apagado: salida identica (%.2g)", d);
        }
        // cinta: armónicos impares, nivel compensado
        setP (*p, "sat_on", 1.0f); setP (*p, "sat_mode", 0.0f); setP (*p, "sat_drive", 12.0f); setP (*p, "sat_mix", 100.0f);
        setP (*p, "sat_tone", 0.0f); setP (*p, "sat_comp", 1.0f);
        {
            auto r = runSig (sine (100.0, 0.5), 900);   // ~10 s: la compensación fina converge
            const double h1 = level (r.second, 100.0), h3 = level (r.second, 300.0), h2 = level (r.second, 200.0);
            CHECK (h3 - h1 > -40.0 && h3 - h1 < -10.0, "cinta: 3er armonico a %.1f dB del fundamental", h3 - h1);
            CHECK (h2 - h1 < -60.0, "cinta: simetrica, sin 2do armonico (%.1f dB)", h2 - h1);
            const double dl = rmsDb (r.second) - rmsDb (r.first);
            CHECK (std::fabs (dl) < 1.0, "cinta: nivel compensado (%.2f dB)", dl);
        }
        // válvula: armónicos pares
        setP (*p, "sat_mode", 1.0f);
        {
            auto r = runSig (sine (100.0, 0.5), 200);
            const double h1 = level (r.second, 100.0), h2 = level (r.second, 200.0);
            CHECK (h2 - h1 > -40.0, "valvula: 2do armonico a %.1f dB (calidez)", h2 - h1);
            double mean = 0; for (size_t i = 0; i < 24000; ++i) mean += r.second[i]; mean /= 24000.0;   // 50 ciclos exactos de 100 Hz
            CHECK (std::fabs (mean) < 0.002, "valvula: sin continua (%.4f)", mean);
        }
        // aliasing: 7 kHz con drive alto, la ADAA mantiene el alias en 3*7k-48k (=27 kHz -> 21 kHz) bajo
        setP (*p, "sat_mode", 2.0f); setP (*p, "sat_drive", 18.0f);
        {
            auto r = runSig (sine (7000.0, 0.5), 200);
            const double h1 = level (r.second, 7000.0);
            double worst = -300;
            for (double f : { 1000.0, 3000.0, 5000.0, 11000.0 }) worst = juce::jmax (worst, level (r.second, f) - h1);
            CHECK (worst < -35.0, "transistor 18 dB a 7 kHz: aliasing en zonas inarmonicas %.1f dB", worst);
        }
        setP (*p, "sat_on", 0.0f); setP (*p, "sat_drive", 3.0f);
        runSig (sine (100.0, 0.0), 10);

        // de-esser: voz (300 Hz) con eses (ráfagas de 7 kHz)
        setP (*p, "ds_on", 1.0f); setP (*p, "ds_freq", 5000.0f); setP (*p, "ds_thr", -8.0f); setP (*p, "ds_range", 10.0f);
        {
            auto r = runSig (sine (300.0, 0.3), 60);
            double d = 0; for (size_t i = 0; i < r.first.size(); ++i) d = juce::jmax (d, (double) std::fabs (r.first[i] - r.second[i]));
            CHECK (d < 0.003, "de-esser: la voz sin eses no se toca (dif max %.4f)", d);
        }
        auto ess = [] (long t)
        {
            const double v = 0.1 * std::sin (2 * juce::MathConstants<double>::pi * 300.0 * t / kSr);
            const double es = 0.3 * std::sin (2 * juce::MathConstants<double>::pi * 7000.0 * t / kSr);
            return (float) (v + es);
        };
        {
            auto r = runSig (ess, 60);
            const double red = level (r.second, 7000.0) - level (r.first, 7000.0);
            const double voice = level (r.second, 300.0) - level (r.first, 300.0);
            CHECK (red < -5.0, "de-esser: la ese baja %.1f dB", red);
            CHECK (std::fabs (voice) < 0.5, "de-esser: la voz debajo queda (%.2f dB)", voice);
            CHECK (p->color.dsNow.load() < -5.0f, "de-esser: medidor %.1f dB", p->color.dsNow.load());
        }
        setP (*p, "ds_on", 0.0f);

        // auto: voz con de-esser, hat sin color, bajo con válvula
        AutoContext c; c.type = kVoz;
        auto has = [] (const Changes& ch, const char* id, float v) { for (auto& x : ch) if (x.first == id) return std::fabs (x.second - v) < 0.01f; return false; };
        CHECK (has (ColorModule::autoSettings (c), "ds_on", 1.0f), "auto color: la voz lleva de-esser");
        c.type = kHatPerc;
        CHECK (has (ColorModule::autoSettings (c), "sat_on", 0.0f), "auto color: hats sin saturacion");
        c.type = kBajo;
        CHECK (has (ColorModule::autoSettings (c), "sat_mode", 1.0f), "auto color: bajo con valvula (armonicos)");
    }
    //==========================================================================
    std::printf ("Estereo: paneo, ancho, correlacion, reparto\n");
    {
        using namespace satelite;
        auto p = makeProc ("StereoTest", 0xff888888);
        // L y R independientes; devuelve la última muestra procesada de cada lado y corre 30 bloques
        auto run = [&] (float l, float r, int blocks = 30)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            for (int k = 0; k < blocks; ++k)
            {
                for (int i = 0; i < kBlock; ++i) { b.setSample (0, i, l); b.setSample (1, i, r); }
                p->processBlock (b, midi);
            }
            return std::make_pair (b.getSample (0, kBlock - 1), b.getSample (1, kBlock - 1));
        };
        auto o = run (0.5f, 0.1f);
        CHECK (std::fabs (o.first - 0.5f) < 1e-6f && std::fabs (o.second - 0.1f) < 1e-6f, "estereo neutro: no toca nada");
        setP (*p, "width", 0.0f);
        o = run (0.5f, 0.1f);
        CHECK (std::fabs (o.first - 0.3f) < 1e-4f && std::fabs (o.second - 0.3f) < 1e-4f, "ancho 0 %%: mono (%.3f / %.3f)", o.first, o.second);
        setP (*p, "width", 200.0f);
        o = run (0.5f, 0.1f);
        CHECK (std::fabs (o.first - 0.7f) < 1e-4f && std::fabs (o.second + 0.1f) < 1e-4f, "ancho 200 %%: Side x2 (%.3f / %.3f)", o.first, o.second);
        setP (*p, "width", 100.0f); setP (*p, "pan", 100.0f);
        o = run (0.5f, 0.5f);
        CHECK (std::fabs (o.first) < 1e-4f && std::fabs (o.second - 0.5f) < 1e-4f, "paneo 100 R: izquierda muda, derecha en 0 dB");
        setP (*p, "pan", -50.0f);
        o = run (0.5f, 0.5f);
        CHECK (std::fabs (o.first - 0.5f) < 1e-4f && std::fabs (o.second - 0.5f * std::cos (0.25 * juce::MathConstants<double>::pi)) < 1e-3f,
               "paneo 50 L: derecha -3 dB (%.3f)", o.second);
        setP (*p, "pan", 0.0f);
        // correlación con una señal alterna (no continua)
        auto runSine = [&] (bool invert)
        {
            juce::AudioBuffer<float> b (2, kBlock);
            double ph = 0;
            for (int k = 0; k < 200; ++k)
            {
                for (int i = 0; i < kBlock; ++i) { ph += 0.05; const float v = (float) (0.3 * std::sin (ph)); b.setSample (0, i, v); b.setSample (1, i, invert ? -v : v); }
                p->processBlock (b, midi);
            }
        };
        runSine (false);
        CHECK (p->stereo.corrIn.load() > 0.98f, "correlacion mono: %.2f", p->stereo.corrIn.load());
        p->stereo.resetLearning();
        runSine (true);
        CHECK (p->stereo.corrIn.load() < -0.98f, "correlacion fase invertida: %.2f", p->stereo.corrIn.load());
        p->runAuto (SateliteProcessor::kAutoStereo, "test");
        CHECK (p->getParam ("width") <= 70.5f, "auto estereo: fuente en contrafase, ancho cerrado a %.0f %%", p->getParam ("width"));
    }
    {
        // dos percusiones en la Red: se reparten en el panorama; el kick queda al centro
        using namespace satelite;
        auto a = makeProc ("Perc 1", 0xff00ff00);
        auto b2 = makeProc ("Perc 2", 0xff00ff00);
        auto k = makeProc ("Kick", 0xffff0000);
        CHECK (a->getType() == kHatPerc && b2->getType() == kHatPerc, "'Perc' se reconoce como percusion");
        a->runAuto (SateliteProcessor::kAutoStereo, "t"); b2->runAuto (SateliteProcessor::kAutoStereo, "t"); k->runAuto (SateliteProcessor::kAutoStereo, "t");
        const float pa = a->getParam ("pan"), pb = b2->getParam ("pan");
        CHECK (pa * pb < 0.0f && std::fabs (std::fabs (pa) - 40.0f) < 0.5f, "percusiones repartidas: %.0f / %.0f", pa, pb);
        CHECK (std::fabs (k->getParam ("pan")) < 0.01f && std::fabs (k->getParam ("width") - 100.0f) < 0.01f, "kick al centro, ancho 100 %%");
    }
    //==========================================================================
    std::printf ("Espacio: reverb, pre-delay, delay al BPM, ducking de colas\n");
    {
        using namespace satelite;
        auto p = makeProc ("SpaceTest", 0xff888888);
        p->useTestHost = true; p->testHost.bpm = 120.0; p->testHost.playing = true;
        // procesa 'total' muestras de una señal y devuelve el retorno (salida - entrada) de cada canal
        auto wetOf = [&] (std::function<float (long)> gen, long total)
        {
            std::array<std::vector<float>, 2> wet;
            juce::AudioBuffer<float> b (2, kBlock);
            for (long t0 = 0; t0 < total; t0 += kBlock)
            {
                std::vector<float> in ((size_t) kBlock);
                for (int i = 0; i < kBlock; ++i) { in[(size_t) i] = gen (t0 + i); b.setSample (0, i, in[(size_t) i]); b.setSample (1, i, in[(size_t) i]); }
                p->processBlock (b, midi);
                for (int c = 0; c < 2; ++c) for (int i = 0; i < kBlock; ++i) wet[(size_t) c].push_back (b.getSample (c, i) - in[(size_t) i]);
            }
            return wet;
        };
        auto silence = [&] { wetOf ([] (long) { return 0.0f; }, (long) (kSr * 1)); };
        auto impulse = [] (long t) { return t == 0 ? 0.5f : 0.0f; };
        auto energyDb = [] (const std::vector<float>& v, double t0, double t1)
        {
            double e = 0; long n = 0;
            for (long i = (long) (t0 * kSr); i < (long) (t1 * kSr) && i < (long) v.size(); ++i, ++n) e += v[(size_t) i] * (double) v[(size_t) i];
            return 10 * std::log10 (e / juce::jmax (1L, n) + 1e-30);
        };

        setP (*p, "rv_on", 1.0f); setP (*p, "rv_send", 0.0f); setP (*p, "rv_decay", 1.0f); setP (*p, "rv_size", 60.0f);
        setP (*p, "rv_pre", 0.0f); setP (*p, "rv_presync", 0.0f); setP (*p, "rv_hp", 20.0f); setP (*p, "rv_lp", 20000.0f);
        setP (*p, "rv_damp", 20000.0f); setP (*p, "rv_duck", 0.0f);
        wetOf ([] (long) { return 0.0f; }, 4096);   // fundido de entrada
        {
            auto w = wetOf (impulse, (long) (kSr * 2.0));
            const double e1 = energyDb (w[0], 0.20, 0.30), e2 = energyDb (w[0], 0.70, 0.80);
            const double slope = (e2 - e1) / 0.5;   // dB/s; RT60 = 1 s -> -60 dB/s
            CHECK (slope < -45.0 && slope > -80.0, "reverb decay 1 s: caida %.1f dB/s (teorico -60)", slope);
            double corr = 0, el = 0, er = 0;
            for (long i = (long) (0.1 * kSr); i < (long) (0.6 * kSr); ++i) { corr += w[0][(size_t) i] * (double) w[1][(size_t) i]; el += w[0][(size_t) i] * (double) w[0][(size_t) i]; er += w[1][(size_t) i] * (double) w[1][(size_t) i]; }
            const double c = corr / std::sqrt (el * er + 1e-30);
            CHECK (std::fabs (c) < 0.6, "reverb estereo: L/R decorrelados (%.2f)", c);
        }
        silence();
        // pre-delay 100 ms: nada antes
        setP (*p, "rv_pre", 100.0f);
        silence();
        {
            auto w = wetOf (impulse, (long) (kSr * 0.5));
            long first = -1;
            for (size_t i = 0; i < w[0].size(); ++i) if (std::fabs (w[0][i]) > 1e-5f) { first = (long) i; break; }
            CHECK (first >= (long) (0.1 * kSr), "pre-delay 100 ms: el retorno arranca en %.1f ms", 1000.0 * first / kSr);
        }
        setP (*p, "rv_presync", 3.0f);   // 1/16 a 120 BPM = 125 ms
        wetOf ([] (long) { return 0.0f; }, 2048);
        CHECK (std::fabs (p->space.preDelayMs.load() - 125.0f) < 0.5f, "pre-delay sincronizado 1/16 a 120 BPM: %.1f ms", p->space.preDelayMs.load());
        setP (*p, "rv_presync", 0.0f); setP (*p, "rv_pre", 0.0f);
        // sin graves: el retorno de 50 Hz casi no existe
        setP (*p, "rv_hp", 400.0f);
        silence();
        {
            auto sine = [] (double hz) { return [hz] (long t) { return (float) (0.3 * std::sin (2 * juce::MathConstants<double>::pi * hz * t / kSr)); }; };
            const double low = energyDb (wetOf (sine (50.0), (long) kSr)[0], 0.5, 1.0);
            silence();
            const double mid = energyDb (wetOf (sine (2000.0), (long) kSr)[0], 0.5, 1.0);
            CHECK (mid - low > 25.0, "reverb sin graves: 50 Hz %.1f dB por debajo de 2 kHz", mid - low);
        }
        // ducking de colas: con la pista sonando fuerte, el retorno baja
        setP (*p, "rv_hp", 20.0f); setP (*p, "rv_duck", 12.0f);
        {
            auto noiseBurst = [] (long t) { juce::Random r ((juce::int64) t * 7919); return (t % 48000) < 24000 ? (float) (0.4 * (r.nextFloat() * 2 - 1)) : 0.0f; };
            wetOf (noiseBurst, (long) (kSr * 0.5));
            CHECK (p->space.duckNow.load() < -10.0f, "ducking de colas con la pista sonando: %.1f dB", p->space.duckNow.load());
        }
        setP (*p, "rv_on", 0.0f); setP (*p, "rv_duck", 0.0f);
        silence();

        // delay 1/4 a 120 BPM = 500 ms
        setP (*p, "dl_on", 1.0f); setP (*p, "dl_send", 0.0f); setP (*p, "dl_time", 7.0f); setP (*p, "dl_fb", 50.0f); setP (*p, "dl_pp", 0.0f);
        setP (*p, "dl_hp", 20.0f); setP (*p, "dl_lp", 20000.0f); setP (*p, "dl_duck", 0.0f);
        wetOf ([] (long) { return 0.0f; }, 8192);
        {
            auto w = wetOf (impulse, (long) (kSr * 1.2));
            size_t pk = 0;
            for (size_t i = 0; i < (size_t) (0.75 * kSr); ++i) if (std::fabs (w[0][i]) > std::fabs (w[0][pk])) pk = i;
            CHECK (std::abs ((long) pk - 24000) <= 2, "delay 1/4 a 120 BPM: eco en %.1f ms", 1000.0 * pk / kSr);
            size_t pk2 = (size_t) (0.75 * kSr);
            for (size_t i = pk2; i < w[0].size(); ++i) if (std::fabs (w[0][i]) > std::fabs (w[0][pk2])) pk2 = i;
            const double ratio = std::fabs (w[0][pk2]) / std::fabs (w[0][pk]);
            CHECK (std::abs ((long) pk2 - 48000) <= 3 && ratio > 0.2 && ratio < 0.6, "realimentacion 50 %%: segundo eco en %.0f ms a %.2f", 1000.0 * pk2 / kSr, ratio);
        }
        silence(); silence();
        setP (*p, "dl_pp", 1.0f);
        silence();
        {
            auto w = wetOf (impulse, (long) (kSr * 1.2));
            const float l1 = std::fabs (w[0][24000]), r1 = std::fabs (w[1][24000]), r2 = std::fabs (w[1][48000]);
            CHECK (l1 > 0.1f && r1 < 1e-4f && r2 > 0.03f, "ping-pong: primer eco a la izquierda, segundo a la derecha");
        }
        setP (*p, "dl_on", 0.0f);

        // automático: planos de profundidad
        AutoContext c; c.bpm = 140.0;
        auto get = [] (const Changes& ch, const char* id) { for (auto& x : ch) if (x.first == id) return x.second; return -999.0f; };
        c.type = kKick;
        CHECK (get (SpaceModule::autoSettings (c), "rv_on") == 0.0f, "auto espacio: kick seco");
        c.type = kVoz;
        const auto v = SpaceModule::autoSettings (c);
        c.type = kPad;
        const auto pd = SpaceModule::autoSettings (c);
        CHECK (get (v, "rv_on") == 1.0f && get (v, "dl_on") == 1.0f && get (v, "rv_presync") > 0.0f, "auto espacio: voz con reverb, delay y pre-delay sincronizado");
        CHECK (get (pd, "rv_send") > get (v, "rv_send") && get (pd, "rv_decay") > get (v, "rv_decay") && get (pd, "rv_lp") < get (v, "rv_lp") + 0.1f,
               "auto espacio: el pad va al fondo (mas envio, mas cola, mas oscuro)");
    }
    //==========================================================================
    std::printf ("Mezcla: rider, salida, A/B igualado, secciones, headroom, pedidos en texto\n");
    {
        using namespace satelite;
        auto p = makeProc ("MixTest", 0xff888888);
        auto rmsOf = [] (const std::vector<float>& v, size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; ++i) e += v[i] * (double) v[i]; return 10 * std::log10 (e / (double) (b - a) + 1e-20); };
        auto runL = [&] (SateliteProcessor& q, std::function<float (long)> gen, long total, std::vector<float>* in = nullptr)
        {
            std::vector<float> out;
            juce::AudioBuffer<float> b (2, kBlock);
            for (long t0 = 0; t0 < total; t0 += kBlock)
            {
                for (int i = 0; i < kBlock; ++i) { const float v = gen (t0 + i); b.setSample (0, i, v); b.setSample (1, i, v); if (in) in->push_back (v); }
                q.processBlock (b, midi);
                for (int i = 0; i < kBlock; ++i) out.push_back (b.getSample (0, i));
                if ((t0 / kBlock) % 6 == 0) q.tick();
            }
            return out;
        };
        // rider: frases que alternan -20 y -8 dBFS cada 2 s
        setP (*p, "rd_on", 1.0f); setP (*p, "rd_range", 6.0f); setP (*p, "rd_speed", 200.0f); setP (*p, "rd_target", 0.0f);
        {
            const long seg = (long) (2 * kSr);
            auto gen = [seg] (long t) { const double a = ((t / seg) % 2 == 0) ? 0.1 : 0.4; return (float) (a * std::sin (2 * juce::MathConstants<double>::pi * 300.0 * t / kSr)); };
            std::vector<float> in;
            auto out = runL (*p, gen, seg * 10, &in);
            const size_t a0 = (size_t) (seg * 8 + seg / 2), a1 = (size_t) (seg * 9), b0 = (size_t) (seg * 9 + seg / 2), b1 = (size_t) (seg * 10);
            const double inDiff = rmsOf (in, b0, b1) - rmsOf (in, a0, a1), outDiff = rmsOf (out, b0, b1) - rmsOf (out, a0, a1);
            CHECK (outDiff < inDiff - 6.0, "rider: salto de %.1f dB queda en %.1f dB", inDiff, outDiff);
        }
        setP (*p, "rd_on", 0.0f);
        runL (*p, [] (long) { return 0.0f; }, 4096);
        // salida
        setP (*p, "out_gain", -6.0f);
        {
            auto out = runL (*p, [] (long) { return 0.5f; }, (long) kSr);
            CHECK (std::fabs (out.back() - 0.5f * juce::Decibels::decibelsToGain (-6.0f)) < 1e-3f, "salida -6 dB (%.3f)", out.back());
        }
        setP (*p, "out_gain", 0.0f);
        // A/B: el proceso suena 6 dB más fuerte (trim); el original se iguala
        setP (*p, "trim", 6.0f);
        {
            juce::Random rng (3);
            auto noise = [&rng] (long) { return (float) (0.1 * (rng.nextFloat() * 2 - 1)); };
            for (int k = 0; k < 12; ++k) { runL (*p, noise, (long) (0.5 * kSr)); p->tick(); }
            CHECK (std::fabs (p->mix.abMatchDb.load() - 6.0f) < 0.7f, "A/B: el procesado suena +%.1f dB (trim +6)", p->mix.abMatchDb.load());
            const auto procOut = runL (*p, noise, (long) kSr);
            setP (*p, "ab", 1.0f);
            const auto abOut = runL (*p, noise, (long) kSr);
            const double d = rmsOf (abOut, abOut.size() / 2, abOut.size()) - rmsOf (procOut, procOut.size() / 2, procOut.size());
            CHECK (std::fabs (d) < 0.8, "A/B: el original suena al mismo loudness (%.2f dB)", d);
            setP (*p, "ab", 0.0f);
        }
        setP (*p, "trim", 0.0f);
        // headroom del mix bus: picos a -6 dBFS
        p->setType (kMixBus);
        p->tick();
        runL (*p, [] (long) { return 0.0f; }, 8192);   // que termine la rampa del trim
        p->mix.resetMeasurement();
        runL (*p, [] (long t) { return (float) (0.25 * std::sin (2 * juce::MathConstants<double>::pi * 100.0 * t / kSr)); }, (long) kSr);
        p->runAuto (SateliteProcessor::kAutoMix, "t");
        CHECK (std::fabs (p->getParam ("out_gain") - 6.0f) < 0.3f, "mix bus: salida +%.1f dB para picos en -6 dBFS", p->getParam ("out_gain"));
    }
    {
        // secciones y pedidos en texto con 3 instancias
        using namespace satelite;
        auto kick = makeProc ("Kick", 0xffff0000);
        auto lead = makeProc ("Lead", 0xff00ffff);
        auto hat = makeProc ("Hat", 0xffffff00);
        Source ks { Source::Kick, -6.0f }, ls { Source::Lead, -12.0f };
        juce::AudioBuffer<float> b (2, kBlock);
        long long t = 0;
        auto play = [&] (int blocks, bool kickOn)
        {
            for (int k = 0; k < blocks; ++k, t += kBlock)
            {
                if (kickOn) ks.render (b, t); else b.clear();
                kick->processBlock (b, midi);
                ls.render (b, t); lead->processBlock (b, midi);
                b.clear(); hat->processBlock (b, midi);
                if (k % 6 == 0) { kick->tick(); lead->tick(); hat->tick(); }
            }
        };
        setP (*lead, "sec_on", 1.0f); setP (*lead, "sec_drop", 3.0f); setP (*lead, "sec_break", -4.0f);
        play (260, true);
        CHECK (lead->mix.section.load() == MixModule::kSecDrop, "seccion: con kick = drop");
        CHECK (std::fabs (lead->mix.sectionGainNow.load() - 3.0f) < 0.1f, "lead en el drop: %+.1f dB", lead->mix.sectionGainNow.load());
        play (600, false);
        CHECK (lead->mix.section.load() == MixModule::kSecBreak, "seccion: sin kick = break");
        CHECK (std::fabs (lead->mix.sectionGainNow.load() + 4.0f) < 0.1f, "lead en el break: %+.1f dB", lead->mix.sectionGainNow.load());

        // pedidos
        const float hatF = hat->getParam ("fader");
        auto r1 = kick->runCommand (juce::String::fromUTF8 ("Bajá un poco el hat"));
        hat->tick();
        CHECK (std::fabs (hat->getParam ("fader") - (hatF - 2.0f)) < 0.05f, "pedido 'baja un poco el hat': %s", r1.toRawUTF8());
        setP (*lead, "sec_drop", 0.0f); lead->tick();
        auto r2 = kick->runCommand (juce::String::fromUTF8 ("subí el lead 3 dB en el drop"));
        lead->tick();
        CHECK (std::fabs (lead->getParam ("sec_drop") - 3.0f) < 0.05f && lead->getParam ("sec_on") > 0.5f, "pedido 'subi el lead 3 dB en el drop': %s", r2.toRawUTF8());
        auto r3 = kick->runCommand (juce::String::fromUTF8 ("¡muteá el kick!"));
        CHECK (kick->getParam ("mute") > 0.5f, "pedido 'mutea el kick': %s", r3.toRawUTF8());
        kick->undoLast(); kick->tick();
        CHECK (kick->getParam ("mute") < 0.5f, "deshacer el pedido desmutea");
        auto r4 = kick->runCommand ("subi el violin");
        CHECK (r4.startsWith ("No"), "pedido sin destino: %s", r4.toRawUTF8());
        kick->undoLast(); lead->tick();
        CHECK (std::fabs (lead->getParam ("sec_drop")) < 0.05f, "deshacer devuelve el drop del lead a 0");
    }
    {
        // anti-choque: voz (manda) y pad en la misma zona
        auto voz = makeProc ("Vocal", 0xffffffff);
        auto pad = makeProc ("Pad", 0xff444444);
        setP (*pad, "unmask_on", 1.0f); setP (*pad, "unmask_amt", 4.0f);
        juce::AudioBuffer<float> bv (2, kBlock), bp (2, kBlock);
        juce::Random rng (9);
        double ph = 0.0;
        auto run = [&] (int blocks, bool vozOn)
        {
            for (int k = 0; k < blocks; ++k)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    ph += 2 * juce::MathConstants<double>::pi * 1000.0 / kSr;
                    const float tone = (float) std::sin (ph) * 0.2f, n = 0.02f * (rng.nextFloat() * 2 - 1);
                    bv.setSample (0, i, vozOn ? tone + n : 0.0f); bv.setSample (1, i, vozOn ? tone + n : 0.0f);
                    bp.setSample (0, i, tone * 0.8f + n); bp.setSample (1, i, tone * 0.8f + n);
                }
                voz->processBlock (bv, midi);
                pad->processBlock (bp, midi);
                if (k % 6 == 0) { voz->tick(); pad->tick(); }
            }
        };
        run (300, true);
        const bool hit = pad->eq.unmaskWith == voz->getSlot() && std::fabs (std::log2 (pad->eq.unmaskFreq.load() / 1000.0f)) < 0.3f;
        CHECK (hit, "anti-choque: el pad detecta a la voz en %.0f Hz", pad->eq.unmaskFreq.load());
        CHECK (pad->eq.unmaskGainNow() < -2.0f, "anti-choque: corta mientras la voz suena (%.1f dB)", pad->eq.unmaskGainNow());
        run (120, false);
        CHECK (pad->eq.unmaskGainNow() > -0.5f, "anti-choque: suelta cuando la voz calla (%.1f dB)", pad->eq.unmaskGainNow());
        CHECK (voz->eq.unmaskWith < 0, "la voz (mas prioridad) no se corta");
    }

    //==========================================================================
    std::printf ("Graves: groove del kick, ducking predictivo, fase kick/bajo, mono\n");
    {
        auto kick = makeProc ("Kick", 0xffff0000);
        auto bass = makeProc ("Bass", 0xffffff00);
        for (auto* pr : { kick.get(), bass.get() })
        {
            pr->useTestHost = true;
            pr->testHost.playing = true; pr->testHost.bpm = 140.0; pr->testHost.ppq = 0.0; pr->testHost.timeSamples = 0;
        }
        // el bajo es el kick con la polaridad invertida (cancelación total en los graves)
        Source ks { Source::Kick, -3.0f };
        juce::AudioBuffer<float> bk (2, kBlock), bb (2, kBlock);
        long long t = 0;
        const int blocks = (int) (8 * 4 * 60.0 / 140.0 * kSr / kBlock);   // 8 compases
        for (int k = 0; k < blocks; ++k, t += kBlock)
        {
            ks.render (bk, t);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < kBlock; ++i) bb.setSample (c, i, -bk.getSample (c, i));
            kick->processBlock (bk, midi);
            bass->processBlock (bb, midi);
            if (k % 10 == 0) { kick->tick(); bass->tick(); }
        }
        juce::Thread::sleep (1100);
        kick->tick(); bass->tick();
        auto& g = kick->network->groove;
        CHECK (g.owner.load() == kick->getSlot(), "el kick es el dueno del groove");
        CHECK (g.pattern.load() == 0x1111u, "patron aprendido: 4 en el piso (0x%04X)", (unsigned) g.pattern.load());
        CHECK (g.fundamentalHz.load() > 38.0f && g.fundamentalHz.load() < 70.0f, "nota del kick: %.1f Hz", g.fundamentalHz.load());
        juce::Thread::sleep (2100);
        bass->tick();
        CHECK (bass->low.phaseValid && bass->low.phaseCorr0 < -0.8f, "fase: kick y bajo se cancelan (correlacion %.2f)", bass->low.phaseCorr0);
        bass->runAuto (SateliteProcessor::kAutoLow, "test graves");
        CHECK (bass->getParam ("pol") > 0.5f, "auto graves: invierte la polaridad del bajo");
        CHECK (bass->getParam ("duck_on") > 0.5f, "auto graves: ducking del bajo prendido");

        // ducking predictivo: tono constante en el bajo, se mide la ganancia sobre el golpe y entre golpes
        setP (*bass, "duck_src", 2.0f); setP (*bass, "duck_depth", 12.0f); setP (*bass, "duck_low", 0.0f);
        setP (*bass, "duck_att", 2.0f); setP (*bass, "duck_hold", 10.0f); setP (*bass, "duck_rel", 80.0f);
        setP (*bass, "pol", 0.0f); setP (*bass, "mono_on", 0.0f); setP (*bass, "hpf_on", 0.0f);
        const double spb = 60.0 / 140.0 * kSr;   // muestras por negra
        bass->testHost.ppq = 0.0; bass->testHost.timeSamples = 0;
        double onHit = 1.0, between = 0.0;
        for (int k = 0; k < 200; ++k)
        {
            for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill (bb.getWritePointer (c), 0.25f, kBlock);
            const double ppq0 = bass->testHost.ppq;
            bass->processBlock (bb, midi);
            if (k < 40) continue;
            for (int i = 0; i < kBlock; ++i)
            {
                const double ppq = ppq0 + i / spb, frac = ppq - std::floor (ppq);
                const double gl = bb.getSample (0, i) / 0.25;
                if (frac < 0.01) onHit = juce::jmin (onHit, gl);
                if (frac > 0.6 && frac < 0.9) between = juce::jmax (between, gl);
            }
        }
        CHECK (20 * std::log10 (onHit) < -10.0, "ducking groove: -%.1f dB sobre el golpe", -20 * std::log10 (onHit));
        CHECK (between > 0.97, "ducking groove: libre entre golpes (%.3f)", between);
        CHECK (bass->low.duckSourceUsed.load() == LowModule::kSrcGroove, "ducking usa el groove del kick");

        // graves en mono: Side a 50 Hz desaparece, Side a 2 kHz queda
        setP (*bass, "duck_on", 0.0f); setP (*bass, "mono_on", 1.0f); setP (*bass, "mono_freq", 120.0f);
        auto sideLeft = [&] (double hz)
        {
            double ph = 0.0, pk = 0.0;
            for (int k = 0; k < 80; ++k)
            {
                for (int i = 0; i < kBlock; ++i) { ph += 2 * juce::MathConstants<double>::pi * hz / kSr; const float v = 0.3f * (float) std::sin (ph); bb.setSample (0, i, v); bb.setSample (1, i, -v); }
                bass->processBlock (bb, midi);
                if (k > 60) pk = juce::jmax (pk, (double) bb.getMagnitude (0, 0, kBlock));
            }
            return 20 * std::log10 (pk / 0.3 + 1e-9);
        };
        const double s50 = sideLeft (50.0), s2k = sideLeft (2000.0);
        CHECK (s50 < -20.0 && std::fabs (s2k) < 0.5, "graves en mono: Side 50 Hz %.1f dB, 2 kHz %.2f dB", s50, s2k);
    }

    //==========================================================================
    std::printf ("Red: 5 instancias, Analizar, balance y deshacer\n");
    {
        std::vector<std::unique_ptr<SateliteProcessor>> procs;
        std::vector<Source> srcs;
        procs.push_back (makeProc ("Kick", 0xffff5468)); srcs.push_back ({ Source::Kick, -4.0f });
        procs.push_back (makeProc ("Bass", 0xffffb547)); srcs.push_back ({ Source::Bass, -2.0f });
        procs.push_back (makeProc ("Hi Hat", 0xff5be38a)); srcs.push_back ({ Source::Hat, -6.0f });
        procs.push_back (makeProc ("Lead Acid", 0xff7b8cff)); srcs.push_back ({ Source::Lead, -8.0f });
        procs.push_back (makeProc ("Pad Atmo", 0xff3ee6cf)); srcs.push_back ({ Source::Pad, -3.0f });

        CHECK (procs[0]->network->usedSlots().size() == 5, "5 instancias en la Red");
        CHECK (procs[0]->getType() == satelite::kKick && procs[1]->getType() == satelite::kBajo
               && procs[2]->getType() == satelite::kHatPerc, "tipos tomados del nombre de la pista");

        // control remoto: desde el kick bajo el hat 3 dB
        const int hatSlot = procs[0]->network->findByName ("hat");
        CHECK (hatSlot == procs[2]->getSlot(), "buscar instancia por nombre ('hat')");
        procs[0]->setFaderOf (hatSlot, -3.0f);
        procs[2]->tick();
        CHECK (std::fabs (procs[2]->getParam ("fader") + 3.0f) < 0.05f, "fader remoto aplicado en la otra instancia");
        procs[0]->setFaderOf (hatSlot, 0.0f);
        procs[2]->tick();

        procs[0]->startAnalyze();
        for (auto& p : procs) p->tick();
        CHECK (procs[3]->analyzeState.load() == SateliteProcessor::kMeasuring, "Analizar llega a todas las instancias");

        juce::AudioBuffer<float> b (2, kBlock);
        long long t = 0;
        const int blocks = (int) (10.0 * kSr / kBlock);
        for (int k = 0; k < blocks; ++k, t += kBlock)
        {
            for (size_t i = 0; i < procs.size(); ++i) { srcs[i].render (b, t); procs[i]->processBlock (b, midi); }
            if (k % 20 == 0) for (auto& p : procs) p->tick();
        }
        juce::Thread::sleep (2100);
        for (int rep = 0; rep < 3; ++rep) for (auto& p : procs) p->tick();

        CHECK (procs[0]->analyzeState.load() == SateliteProcessor::kDone && procs[4]->analyzeState.load() == SateliteProcessor::kDone,
               "analisis terminado en todas");

        std::printf ("  %-10s %8s %8s %8s %8s %10s\n", "pista", "activo", "trim", "fader", "salida", "rel kick");
        const float kickOut = procs[0]->inLoudness.integrated.load() + procs[0]->getParam ("trim") + procs[0]->getParam ("fader");
        bool trimsOk = true;
        for (auto& p : procs)
        {
            const float act = p->inLoudness.integrated.load(), tr = p->getParam ("trim"), fd = p->getParam ("fader");
            const float out = act + tr + fd;
            std::printf ("  %-10s %8.1f %8.1f %8.1f %8.1f %10.1f\n", p->getInstanceName().toRawUTF8(), act, tr, fd, out, out - kickOut);
            const float staged = act + tr;
            const float pk = satk::gainToDb (p->inPeakMax.load()) + tr;
            if (! (std::fabs (staged + 18.0f) < 0.3f || std::fabs (pk + 6.0f) < 0.3f)) trimsOk = false;
        }
        CHECK (trimsOk, "gain staging: cada entrada a -18 LUFS o pico -6 dBFS");

        auto relErr = [&] (int i, float target)
        {
            const float out0 = procs[0]->inLoudness.integrated.load() + procs[0]->getParam ("trim") + procs[0]->getParam ("fader");
            const float out = procs[(size_t) i]->inLoudness.integrated.load() + procs[(size_t) i]->getParam ("trim") + procs[(size_t) i]->getParam ("fader");
            return std::fabs ((out - out0) - target);
        };
        const float before = std::fabs ((-2.0f) - (-4.0f) - (-1.5f));   // aprox. del error inicial del bajo
        juce::ignoreUnused (before);

        // segunda pasada de balance (fuerza 100 %) para llegar al objetivo
        setP (*procs[0], "bal_strength", 100.0f);
        procs[0]->balanceNow();
        for (auto& p : procs) p->tick();
        CHECK (relErr (1, -1.5f) < 0.6f, "bajo a -1.5 LU del kick (error %.2f)", relErr (1, -1.5f));
        CHECK (relErr (3, -4.0f) < 0.6f, "lead a -4 LU del kick (error %.2f)", relErr (3, -4.0f));
        CHECK (relErr (4, -10.0f) < 0.6f, "pad a -10 LU del kick (error %.2f)", relErr (4, -10.0f));

        // limpieza automática hecha por Analizar en cada instancia
        CHECK (procs[0]->getParam ("hpf_on") > 0.5f && procs[0]->getParam ("hpf_freq") < 30.0f, "kick: solo subsonico (%.0f Hz)", procs[0]->getParam ("hpf_freq"));
        CHECK (procs[2]->getParam ("hpf_on") > 0.5f && procs[2]->getParam ("hpf_freq") >= 199.0f && procs[2]->getParam ("hpf_freq") <= 451.0f,
               "hat: high-pass automatico en %.0f Hz", procs[2]->getParam ("hpf_freq"));
        CHECK (procs[4]->getParam ("lpf_on") > 0.5f, "pad sin agudos: low-pass automatico en %.0f Hz", procs[4]->getParam ("lpf_freq"));
        CHECK (procs[3]->getParam ("lpf_on") < 0.5f, "lead: sin low-pass");
        CHECK (procs[2]->getParam ("gate_on") > 0.5f, "hat con pausas: gate prendido (umbral %.1f dB)", procs[2]->getParam ("gate_thr"));
        CHECK (procs[4]->getParam ("gate_on") < 0.5f, "pad: sin gate");
        CHECK (procs[0]->getParam ("comp_on") > 0.5f && procs[0]->getParam ("comp_ratio") <= 2.5f, "kick: compresion suave");
        CHECK (procs[1]->getParam ("mb_on") > 0.5f && procs[1]->getParam ("mb_low_on") > 0.5f, "bajo: multibanda solo en el sub");
        CHECK (procs[2]->getParam ("comp_on") < 0.5f && procs[2]->getParam ("ts_on") > 0.5f, "hat: sin compresor, transientes ajustados");
        CHECK (procs[3]->getParam ("unmask_on") > 0.5f && procs[0]->getParam ("unmask_on") < 0.5f, "anti-choque en el lead, no en el kick");

        const auto labels = procs[0]->network->historyLabels();
        CHECK (labels.size() >= 2, "historial con %d cambios", (int) labels.size());

        // deshacer el último balance
        const float leadBefore = procs[3]->getParam ("fader");
        procs[1]->undoLast();
        for (auto& p : procs) p->tick();
        const float leadAfter = procs[3]->getParam ("fader");
        CHECK (std::fabs (leadAfter - leadBefore) > 0.05f, "deshacer revierte el balance (lead %.1f -> %.1f)", leadBefore, leadAfter);

        // deshacer otra vez: vuelve atrás TODO el Analizar (todas las instancias)
        procs[1]->undoLast();
        for (auto& p : procs) p->tick();
        bool allBack = true;
        for (auto& p : procs)
            if (std::fabs (p->getParam ("trim")) > 0.05f || std::fabs (p->getParam ("fader")) > 0.05f || p->getParam ("hpf_on") > 0.5f) allBack = false;
        CHECK (allBack, "deshacer Analizar: trims, faders y filtros vuelven en las 5 instancias");

        // capturas
        std::unique_ptr<juce::AudioProcessorEditor> ed (procs[0]->createEditor());
        for (int k = 0; k < 40; ++k, t += kBlock)
            for (size_t i = 0; i < procs.size(); ++i) { srcs[i].render (b, t); procs[i]->processBlock (b, midi); }
        for (auto& p : procs) p->tick();
        pump (300);
        snap (*ed, "satelite_red.png");
        if (auto* se = dynamic_cast<SateliteEditor*> (ed.get()))
        {
            for (int tab = 1; tab < se->getNumTabs(); ++tab)
            {
                se->showTab (tab); pump (200);
                snap (*ed, "satelite_tab" + juce::String (tab) + ".png");
            }
        }
        std::unique_ptr<juce::AudioProcessorEditor> edHat (procs[2]->createEditor());
        if (auto* se = dynamic_cast<SateliteEditor*> (edHat.get())) { se->showTab (2); pump (200); snap (*edHat, "satelite_hat_limpieza.png"); }
        edHat.reset();
        ed.reset();

        // borrar una instancia libera su lugar
        procs.pop_back();
        CHECK (procs[0]->network->usedSlots().size() == 4, "al borrar una instancia sale de la Red");
    }

    //==========================================================================
    // ASISTENTE: 30+ pedidos con lo esperado. En cada uno se verifica:
    //   1) cambió el canal correcto (y en la dirección pedida);
    //   2) ningún elemento quedó más bajo sin que se pidiera;
    //   3) ningún proceso automático pisó el cambio (balance, módulos AUTO).
    // Las respuestas de la IA son simuladas (CI no tiene API key): JSON con las mismas herramientas que usa Claude,
    // incluidas respuestas equivocadas a propósito.
    std::printf ("Asistente de mezcla (pedidos -> plan exacto -> verificacion)\n");
    {
        using namespace satelite;
        namespace ag = satelite::agent;
        auto U = [] (const char* s) { return juce::String::fromUTF8 (s); };
        auto J = [] (std::initializer_list<std::pair<const char*, juce::var>> kv)
        {
            auto* o = new juce::DynamicObject();
            for (auto& p : kv) o->setProperty (p.first, p.second);
            return juce::var (o);
        };
        auto aiReply = [&J] (const std::vector<std::pair<juce::String, juce::var>>& calls, const juce::String& text = {})
        {
            juce::Array<juce::var> content;
            content.add (J ({ { "type", "thinking" }, { "thinking", "" }, { "signature", "x" } }));
            if (text.isNotEmpty()) content.add (J ({ { "type", "text" }, { "text", text } }));
            int n = 0;
            for (auto& c : calls)
                content.add (J ({ { "type", "tool_use" }, { "id", "toolu_" + juce::String (++n) }, { "name", c.first }, { "input", c.second } }));
            return juce::JSON::toString (J ({ { "type", "message" }, { "role", "assistant" }, { "content", content },
                                              { "stop_reason", calls.empty() ? "end_turn" : "tool_use" } }), true);
        };

        const auto logFile = juce::File::getCurrentWorkingDirectory().getChildFile ("satelite-asistente-test.jsonl");
        logFile.deleteFile();

        struct Ch { const char* name; Source::Kind kind; float db; };
        const Ch defs[] { { "Kick", Source::Kick, -12.0f }, { "Bass", Source::Bass, -14.0f }, { "Hat", Source::Hat, -16.0f },
                          { "Lead", Source::Lead, -18.0f }, { "Pad", Source::Pad, -16.0f }, { "Vocal", Source::Lead, -20.0f },
                          { "Mix Bus", Source::Pad, 0.0f } };
        enum { KICK, BASS, HAT, LEAD, PAD, VOC, BUS };
        std::vector<std::unique_ptr<SateliteProcessor>> P;
        std::vector<Source> S;
        auto build = [&] (const std::vector<int>& order, const std::vector<juce::MemoryBlock>* states)
        {
            P.clear(); S.clear();
            P.resize (7);
            for (int i : order)
            {
                auto p = std::make_unique<SateliteProcessor>();
                p->setPlayConfigDetails (2, 2, kSr, kBlock);
                p->prepareToPlay (kSr, kBlock);
                if (states != nullptr) p->setStateInformation ((*states)[(size_t) i].getData(), (int) (*states)[(size_t) i].getSize());
                juce::AudioProcessor::TrackProperties tp;
                tp.name = defs[i].name;
                tp.colour = juce::Colours::orange;
                p->updateTrackProperties (tp);
                p->agentLogFile = logFile;
                p->tick();
                if (i == BUS && states == nullptr) { p->setType (kMixBus); p->setLevel (kBus); }
                P[(size_t) i] = std::move (p);
            }
            for (auto& d : defs) S.push_back ({ d.kind, d.db });
            S[VOC].phase = 0.3;
        };
        build ({ KICK, BASS, HAT, LEAD, PAD, VOC, BUS }, nullptr);

        juce::AudioBuffer<float> b (2, kBlock), bus (2, kBlock);
        long long t = 0;
        std::vector<std::unique_ptr<SateliteProcessor>> extra;   // pistas duplicadas
        std::vector<Source> extraSrc;
        bool kickOn = true;
        auto play = [&] (double seconds)
        {
            const int blocks = (int) (seconds * kSr / kBlock);
            for (int k = 0; k < blocks; ++k, t += kBlock)
            {
                bus.clear();
                for (int i = 0; i < BUS; ++i)
                {
                    S[(size_t) i].render (b, t);
                    if (i == KICK && ! kickOn) b.clear();
                    if (i == VOC) b.applyGain (0.8f);
                    P[(size_t) i]->processBlock (b, midi);
                    for (int ch = 0; ch < 2; ++ch) bus.addFrom (ch, 0, b, ch, 0, kBlock);
                }
                for (size_t e = 0; e < extra.size(); ++e)
                {
                    extraSrc[e].render (b, t);
                    extra[e]->processBlock (b, midi);
                    for (int ch = 0; ch < 2; ++ch) bus.addFrom (ch, 0, b, ch, 0, kBlock);
                }
                P[BUS]->processBlock (bus, midi);
                if (k % 6 == 0)
                {
                    for (auto& p : P) p->tick();
                    for (auto& p : extra) p->tick();
                }
            }
        };
        auto all = [&]
        {
            std::vector<SateliteProcessor*> v;
            for (auto& p : P) v.push_back (p.get());
            for (auto& p : extra) v.push_back (p.get());
            return v;
        };
        auto byUid = [&] (juce::uint32 u) -> SateliteProcessor*
        {
            for (auto* p : all()) if (p->getUid() == u) return p;
            return nullptr;
        };
        auto gainOf = [&] (SateliteProcessor* p) { return p->network->slot (p->getSlot()).gainDb.load(); };
        auto paramsOf = [&] (SateliteProcessor* p)
        {
            std::map<juce::String, float> m;
            for (auto* prm : p->getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm)) m[rp->getParameterID()] = rp->convertFrom0to1 (rp->getValue());
            return m;
        };
        auto idOf = [&] (int i) { return P[(size_t) i]->getUidText(); };
        auto canal = [&] (int i) { return std::pair<juce::String, juce::String> { idOf (i), defs[i].name }; };

        play (6.0);
        CHECK (P[KICK]->mix.section.load() == MixModule::kSecDrop, "suena el drop (kick)");
        {
            std::set<juce::uint32> ids;
            for (auto* p : all()) ids.insert (p->getUid());
            CHECK (ids.size() == 7 && ids.count (0) == 0, "cada instancia tiene un ID estable distinto (%s, %s, ...)", idOf (0).toRawUTF8(), idOf (1).toRawUTF8());
        }

        int requests = 0, passed = 0;
        struct Expect
        {
            std::vector<int> targets;        // canales que tienen que cambiar
            juce::String param;              // parámetro que tiene que moverse en el canal pedido ("" = cualquiera)
            int dir = 0;                     // +1 sube, -1 baja, 0 cualquiera
            bool lowerOk = false;            // se pidió bajar (o mutear) el canal
            bool room = false;               // pedido de presencia: se puede bajar o recortar a otros
            bool question = false;           // el pedido es ambiguo: no se cambia nada
            bool noChange = false;           // no se cambia nada (sin pregunta)
            std::vector<int> mustNotLower;   // canales que nunca bajan en este pedido
        };
        auto ask = [&] (int from, const juce::String& text, const juce::String& raw, Expect ex, bool autoCheck = true)
        {
            ++requests;
            std::map<SateliteProcessor*, std::map<juce::String, float>> before;
            std::map<SateliteProcessor*, float> gBefore;
            for (auto* p : all()) { before[p] = paramsOf (p); gBefore[p] = gainOf (p); }
            const auto r0 = P[(size_t) from]->agentSubmit (text, raw);
            for (int k = 0; k < 400 && P[(size_t) from]->agentBusy(); ++k) play (0.1);
            const auto r = P[(size_t) from]->agentLast();
            juce::StringArray why;

            if (ex.question || ex.noChange)
            {
                if (ex.question && r.question.isEmpty()) why.add ("no pregunto");
                for (auto* p : all())
                    if (paramsOf (p) != before[p]) why.add ("cambio " + p->getInstanceName() + " sin aplicar nada");
            }
            else
            {
                if (r.failed) why.add ("la verificacion fallo: " + r.details.joinIntoString (" / "));
                if (! r.question.isEmpty()) why.add ("pregunto: " + r.question);
                // 1) canal correcto y dirección
                for (int ti : ex.targets)
                {
                    auto* tp = ti < 100 ? P[(size_t) ti].get() : extra[(size_t) (ti - 100)].get();
                    bool hit = false;
                    for (auto& a : r.actions)
                        if (a.uid == tp->getUid() && ! a.makeup && (ex.param.isEmpty() || a.param == ex.param))
                        {
                            const float now = tp->getParam (a.param);
                            const float d = now - before[tp][a.param];
                            if (ex.dir == 0 || (ex.dir > 0 ? d > 0.01f : d < -0.01f)) hit = true;
                        }
                    if (! hit) why.add ("no cambio " + juce::String (ex.param) + " en " + tp->getInstanceName());
                }
                for (auto& a : r.actions)
                {
                    bool isTarget = false;
                    for (int ti : ex.targets)
                        isTarget |= (ti < 100 ? P[(size_t) ti].get() : extra[(size_t) (ti - 100)].get())->getUid() == a.uid;
                    const bool isBus = a.uid == P[BUS]->getUid() && a.param == "out_gain";
                    if (! isTarget && ! a.makeup && ! isBus && ! ex.room) why.add ("toco otro canal: " + a.channel + " " + a.param);
                    if (! isTarget && ex.room && a.after > a.before + 0.01f && a.param == "fader") why.add ("subio otro canal: " + a.channel);
                }
                // 2) nada más bajo sin pedirlo (ganancia medida de cada canal; el bus solo por headroom)
                for (auto* p : all())
                {
                    if (p == P[BUS].get()) continue;
                    bool target = false;
                    for (int ti : ex.targets) target |= (ti < 100 ? P[(size_t) ti].get() : extra[(size_t) (ti - 100)].get()) == p;
                    const float g0 = gBefore[p], g1 = gainOf (p);
                    if (g0 < -90.0f || g1 < -90.0f) { if (! (target && ex.lowerOk) && g1 < -90.0f && g0 > -90.0f) why.add (p->getInstanceName() + " quedo en silencio"); continue; }
                    if ((target && ex.lowerOk) || (! target && ex.room)) continue;
                    if (g1 - g0 < -0.6f) why.add (p->getInstanceName() + " bajo " + juce::String (g1 - g0, 1) + " dB sin pedirlo");
                }
                for (int ti : ex.mustNotLower)
                {
                    auto* p = P[(size_t) ti].get();
                    if (p->getParam ("fader") < before[p]["fader"] - 0.01f) why.add (p->getInstanceName() + ": bajo el fader");
                }
                // 3) los procesos automáticos no pisan lo que hizo la IA
                if (autoCheck)
                {
                    std::vector<std::pair<SateliteProcessor*, std::pair<juce::String, float>>> want;
                    for (auto& a : r.actions)
                        if (auto* p = byUid (a.uid)) want.push_back ({ p, { a.param, p->getParam (a.param) } });
                    P[KICK]->balanceNow();
                    for (auto* p : all()) p->tick();
                    for (auto& w : want) w.first->runAuto (SateliteProcessor::kAutoAll & ~SateliteProcessor::kAutoRef, "test auto");
                    for (auto* p : all()) p->tick();
                    for (auto& w : want)
                        if (std::fabs (w.first->getParam (w.second.first) - w.second.second) > 0.02f)
                            why.add ("un proceso automatico piso " + w.first->getInstanceName() + " " + w.second.first);
                    play (4.0);   // que se asiente la medición antes del próximo pedido
                }
            }
            const bool ok = why.isEmpty();
            if (ok) ++passed;
            CHECK (ok, "#%02d \"%s\"%s -> %s", requests, text.toRawUTF8(), raw.isNotEmpty() ? " [IA simulada]" : "",
                   ok ? (r.question.isNotEmpty() ? ("pregunta: " + r.question.upToFirstOccurrenceOf ("\n", false, false)).toRawUTF8()
                                                 : (r.lines.isEmpty() ? juce::String ("sin cambios") : r.lines.joinIntoString (" | ")).toRawUTF8())
                      : why.joinIntoString ("; ").toRawUTF8());
            if (ok && ! r.details.isEmpty() && ! ex.question && ! ex.noChange)
                for (auto& d : r.details) std::printf ("          %s\n", d.toRawUTF8());
            juce::ignoreUnused (r0);
            return r;
        };
        auto E = [] (std::vector<int> tg, const char* param, int dir) { Expect e; e.targets = tg; e.param = param; e.dir = dir; return e; };

        // ---- reglas locales (sin IA, sin internet)
        ask (HAT, U ("m\xc3\xa1s brillo al lead"), {}, E ({ LEAD }, "eq4_gain", +1));
        ask (KICK, "bajo mas gordo", {}, E ({ BASS }, "eq1_gain", +1));
        ask (LEAD, U ("que el kick pegue m\xc3\xa1s"), {}, E ({ KICK }, "ts_att", +1));
        { auto e = E ({ HAT }, "fader", -1); e.lowerOk = true; ask (KICK, U ("baj\xc3\xa1 2 dB el hat"), {}, e); }
        { auto e = E ({ VOC }, "sec_drop", +1); e.room = true; ask (PAD, "voz al frente en el drop", {}, e); }
        ask (BASS, U ("pads m\xc3\xa1s abiertos"), {}, E ({ PAD }, "width", +1));
        ask (HAT, U ("sub\xc3\xad 3 dB el lead"), {}, E ({ LEAD }, "fader", +1));
        { auto e = E ({ BASS }, "fader", +1); e.room = true; ask (KICK, "que el bajo protagonice", {}, e); }
        ask (LEAD, U ("menos brillo en el hat"), {}, E ({ HAT }, "eq4_gain", -1));
        ask (KICK, U ("m\xc3\xa1s reverb a la voz"), {}, E ({ VOC }, "rv_send", +1));
        { auto e = E ({ PAD }, "mute", +1); e.lowerOk = true; ask (HAT, U ("mute\xc3\xa1 el pad"), {}, e, false); }
        ask (HAT, U ("desmute\xc3\xa1 el pad"), {}, E ({ PAD }, "mute", -1));
        { auto e = E ({ LEAD }, "fader", +1); e.room = true; ask (BASS, U ("el lead m\xc3\xa1s presente"), {}, e); }
        { auto e = E ({ HAT }, "fader", +1); e.room = true; ask (PAD, U ("que se escuche m\xc3\xa1s el hat"), {}, e); }
        ask (VOC, U ("comprim\xc3\xad un poco m\xc3\xa1s el bajo"), {}, E ({ BASS }, "comp_thr", -1));
        ask (KICK, U ("m\xc3\xa1s calidez al pad"), {}, E ({ PAD }, "sat_drive", +1));
        { auto e = E ({ VOC }, "sec_break", -1); e.lowerOk = true; ask (LEAD, U ("baj\xc3\xa1 un poquito la voz en el break"), {}, e); }
        ask (BASS, U ("sub\xc3\xad los hats"), {}, E ({ HAT }, "fader", +1));
        ask (PAD, U ("m\xc3\xa1s delay al lead"), {}, E ({ LEAD }, "dl_send", +1));
        ask (HAT, U ("lead m\xc3\xa1s oscuro"), {}, E ({ LEAD }, "eq4_gain", -1));
        ask (KICK, U ("abr\xc3\xad la voz"), {}, E ({ VOC }, "width", +1));
        { Expect e; e.question = true; ask (KICK, U ("sub\xc3\xad el viol\xc3\xadn"), {}, e); }
        { Expect e; e.question = true; ask (KICK, U ("m\xc3\xa1s brillo"), {}, e); }

        // ---- IA simulada (las mismas herramientas que usa Claude)
        auto entender = [&] (const char* intent, std::vector<std::pair<juce::String, juce::String>> tg, const char* resumen)
        {
            juce::Array<juce::var> arr;
            for (auto& c : tg) arr.add (J ({ { "canal_id", c.first }, { "canal_nombre", c.second } }));
            return std::pair<juce::String, juce::var> { "entender_pedido", J ({ { "intencion", intent }, { "canales_objetivo", arr }, { "resumen", resumen } }) };
        };
        auto eqCall = [&] (std::pair<juce::String, juce::String> c, int band, const char* shape, float f, float g, float q, const char* why)
        {
            return std::pair<juce::String, juce::var> { "set_eq_band", J ({ { "canal_id", c.first }, { "canal_nombre", c.second }, { "banda", band }, { "forma", shape },
                                                                           { "frecuencia_hz", f }, { "ganancia_db", g }, { "q", q }, { "motivo", why } }) };
        };
        auto volCall = [&] (std::pair<juce::String, juce::String> c, float now, float db, const char* why)
        {
            return std::pair<juce::String, juce::var> { "set_volume", J ({ { "canal_id", c.first }, { "canal_nombre", c.second }, { "db_actual", now }, { "db_nuevo", db }, { "motivo", why } }) };
        };

        ask (KICK, U ("m\xc3\xa1s brillo al lead"),
             aiReply ({ entender ("tono", { canal (LEAD) }, "brillo al lead"), eqCall (canal (LEAD), 4, "agudo_shelf", 9000.0f, 3.0f, 0.7f, "aire arriba") }, "Le doy aire al lead."),
             E ({ LEAD }, "eq4_gain", +1));
        // la IA se equivoca: baja la voz en un pedido de presencia -> se rechaza; el recorte del pad (hacer lugar) queda
        {
            auto e = E ({ VOC }, "fader", 0); e.room = true; e.mustNotLower = { VOC }; e.targets = {};
            const float vf = P[VOC]->getParam ("fader"), pf = P[PAD]->getParam ("fader");
            const auto r = ask (BASS, "que la voz protagonice",
                                aiReply ({ entender ("presencia", { canal (VOC) }, "voz protagonista"), volCall (canal (VOC), vf, vf - 4.0f, "control"),
                                           volCall (canal (PAD), pf, pf - 2.0f, "hacer lugar") }), e);
            CHECK (P[VOC]->getParam ("fader") >= vf - 0.01f && r.notes.joinIntoString (" ").contains ("no pediste bajarlo"),
                   "  la IA quiso bajar la voz en un pedido de presencia: rechazado y avisado");
        }
        // la IA manda el ID de un canal con el nombre de otro -> pregunta
        { Expect e; e.question = true;
          ask (HAT, U ("m\xc3\xa1s brillo al lead"), aiReply ({ entender ("tono", { canal (LEAD) }, "brillo"), eqCall ({ idOf (PAD), "Lead" }, 4, "agudo_shelf", 8000.0f, 2.0f, 0.7f, "brillo") }), e); }
        // ID inexistente -> no se aplica nada
        { Expect e; e.noChange = true;
          ask (HAT, U ("m\xc3\xa1s brillo al lead"), aiReply ({ eqCall ({ "ZZ0000", "Lead" }, 4, "agudo_shelf", 8000.0f, 2.0f, 0.7f, "brillo") }), e); }
        // el productor nombra el hat y la IA quiere tocar el lead -> pregunta
        { Expect e; e.question = true;
          ask (KICK, U ("m\xc3\xa1s brillo al hat"), aiReply ({ entender ("tono", { canal (LEAD) }, "brillo"), eqCall (canal (LEAD), 4, "agudo_shelf", 8000.0f, 2.0f, 0.7f, "brillo") }), e); }
        // consulta: la IA contesta en texto, no se toca nada
        { Expect e; e.noChange = true;
          ask (KICK, U ("\xc2\xbf" "qu\xc3\xa9 pista est\xc3\xa1 m\xc3\xa1s fuerte?"), aiReply ({}, "El kick es el que manda, como tiene que ser."), e); }
        // tono + fader hacia abajo sin pedirlo -> el fader se rechaza, el EQ queda y el volumen se compensa
        {
            const float bf = P[BASS]->getParam ("fader");
            ask (LEAD, "bajo mas gordo",
                 aiReply ({ entender ("tono", { canal (BASS) }, "cuerpo al bajo"), eqCall (canal (BASS), 1, "grave_shelf", 90.0f, 5.0f, 0.7f, "cuerpo"),
                            volCall (canal (BASS), bf, bf - 3.0f, "compensar") }),
                 E ({ BASS }, "eq1_gain", +1));
        }
        // compresión con la herramienta de compresor
        ask (PAD, U ("que el hat est\xc3\xa9 m\xc3\xa1s controlado"),
             aiReply ({ entender ("dinamica", { canal (HAT) }, "controlar el hat"),
                        { "set_compressor", J ({ { "canal_id", idOf (HAT) }, { "canal_nombre", "Hat" }, { "umbral_db", -28.0f }, { "ratio", 3.0f },
                                                 { "ataque_ms", 10.0f }, { "release_ms", 80.0f }, { "mezcla_pct", 100.0f }, { "motivo", "controlar picos" } }) } }),
             E ({ HAT }, "", 0));
        // envío a la reverb
        ask (HAT, U ("dale m\xc3\xa1s profundidad al pad"),
             aiReply ({ entender ("espacio", { canal (PAD) }, "profundidad"),
                        { "set_send", J ({ { "canal_id", idOf (PAD) }, { "canal_nombre", "Pad" }, { "efecto", "reverb" }, { "envio_db", -6.0f }, { "motivo", "profundidad" } }) } }),
             E ({ PAD }, "rv_send", 0));
        // bajar explícito, con la IA
        {
            const float hf = P[HAT]->getParam ("fader");
            auto e = E ({ HAT }, "fader", -1); e.lowerOk = true;
            ask (BASS, U ("baj\xc3\xa1 1 dB el hat"), aiReply ({ entender ("volumen_bajar", { canal (HAT) }, "bajar hat"), volCall (canal (HAT), hf, hf - 1.0f, "pedido") }), e);
        }

        // ---- pista duplicada: mismo nombre, ID nuevo; el pedido ambiguo se pregunta y el ID elige el canal
        {
            juce::MemoryBlock st;
            P[LEAD]->getStateInformation (st);
            auto dup = std::make_unique<SateliteProcessor>();
            dup->setPlayConfigDetails (2, 2, kSr, kBlock);
            dup->prepareToPlay (kSr, kBlock);
            dup->setStateInformation (st.getData(), (int) st.getSize());
            juce::AudioProcessor::TrackProperties tp; tp.name = "Lead"; dup->updateTrackProperties (tp);
            dup->agentLogFile = logFile;
            dup->tick();
            CHECK (dup->getUid() != P[LEAD]->getUid() && dup->getUid() != 0, "pista duplicada: ID nuevo (%s, el original sigue %s)", dup->getUidText().toRawUTF8(), idOf (LEAD).toRawUTF8());
            CHECK (dup->countOrigin (kOrigUser) == 0, "duplicar no cuenta como cambio tuyo");
            extra.push_back (std::move (dup));
            extraSrc.push_back ({ Source::Lead, -20.0f });
            play (5.0);

            { Expect e; e.question = true;
              const auto r = ask (KICK, U ("m\xc3\xa1s brillo al lead"), {}, e);
              CHECK (r.options.size() == 2 && r.question.contains ("Lead"), "  pregunta cual de los dos Lead (con sus IDs)"); }
            // el productor contesta eligiendo uno (el texto de la opción lleva el ID)
            const float origB = P[LEAD]->getParam ("eq4_gain");
            const std::pair<juce::String, juce::String> dupC { extra[0]->getUidText(), "Lead" };
            ask (KICK, U ("m\xc3\xa1s brillo al Lead (ID ") + dupC.first + ")",
                 aiReply ({ entender ("tono", { dupC }, "brillo al duplicado"),
                            eqCall ({ extra[0]->getUidText(), "Lead" }, 4, "agudo_shelf", 7000.0f, 4.0f, 0.7f, "brillo") }),
                 E ({ 100 }, "eq4_gain", +1));
            CHECK (std::fabs (P[LEAD]->getParam ("eq4_gain") - origB) < 0.01f, "  el Lead original no se toco");
            const float dupB = extra[0]->getParam ("eq1_gain");
            ask (HAT, U ("m\xc3\xa1s cuerpo al Lead (ID ") + idOf (LEAD) + ")", {}, E ({ LEAD }, "eq1_gain", +1));
            CHECK (std::fabs (extra[0]->getParam ("eq1_gain") - dupB) < 0.01f, "  el duplicado no se toco");
        }

        // ---- confirmar antes de aplicar
        {
            const float before = P[PAD]->getParam ("width");
            auto r = P[KICK]->agentSubmit (U ("pads m\xc3\xa1s abiertos"), {}, true);
            for (auto* p : all()) p->tick();
            CHECK (r.pending && std::fabs (P[PAD]->getParam ("width") - before) < 0.01f, "confirmar: muestra el plan y no aplica nada (%s)", r.lines.joinIntoString (" | ").toRawUTF8());
            P[KICK]->agentDecide (false);
            for (auto* p : all()) p->tick();
            CHECK (P[KICK]->agentLast().cancelled && std::fabs (P[PAD]->getParam ("width") - before) < 0.01f, "confirmar: CANCELAR no aplica nada");
            P[KICK]->agentSubmit (U ("pads m\xc3\xa1s abiertos"), {}, true);
            P[KICK]->agentDecide (true);
            for (int k = 0; k < 400 && P[KICK]->agentBusy(); ++k) play (0.1);
            CHECK (P[PAD]->getParam ("width") > before + 1.0f && P[KICK]->agentLast().finished, "confirmar: APLICAR aplica el plan (%.0f -> %.0f %%)", before, P[PAD]->getParam ("width"));
        }

        // ---- deshacer un pedido completo (varios canales)
        {
            std::map<SateliteProcessor*, std::map<juce::String, float>> before;
            for (auto* p : all()) before[p] = paramsOf (p);
            const auto r = ask (KICK, U ("el bajo m\xc3\xa1s presente"), {}, [&] { auto e = E ({ BASS }, "fader", +1); e.room = true; return e; }(), false);
            int touched = 0;
            for (auto* p : all()) if (paramsOf (p) != before[p]) ++touched;
            CHECK (P[KICK]->agentUndo (r.group), "deshacer el pedido");
            for (int k = 0; k < 3; ++k) for (auto* p : all()) p->tick();
            bool back = true;
            for (auto* p : all())
                for (auto& kv : before[p])
                    if (std::fabs (p->getParam (kv.first) - kv.second) > 0.02f) back = false;
            CHECK (back && touched >= 1, "deshacer vuelve atras todo el pedido (%d canales tocados, compensaciones incluidas)", touched);
            play (4.0);
        }

        // ---- procesos automáticos contra lo que dejó la IA
        {
            const float before = P[LEAD]->getParam ("fader");
            // (hay dos "Lead": el pedido lleva el ID, como cuando contestás la pregunta)
            ask (KICK, U ("sub\xc3\xad 2 dB el Lead (ID ") + idOf (LEAD) + ")", {}, E ({ LEAD }, "fader", +1), false);
            const float aiFader = P[LEAD]->getParam ("fader");
            const int userBefore = P[LEAD]->countOrigin (kOrigUser);
            setP (*P[LEAD], "trim_auto", 1.0f);   // vos prendés el gain staging
            P[LEAD]->tick();
            play (8.0);
            CHECK (std::fabs (P[LEAD]->getParam ("fader") - aiFader) < 0.02f && aiFader > before, "gain staging no pisa el fader que subio la IA (%.1f dB)", aiFader);
            CHECK (P[LEAD]->countOrigin (kOrigUser) == userBefore + 1, "prender el gain staging cuenta como cambio tuyo (uno solo)");
            CHECK (P[LEAD]->isLocked ("fader") && P[LEAD]->blockedAutoChanges > 0, "fader del lead bloqueado: %d cambios automaticos rechazados", P[LEAD]->blockedAutoChanges);
            setP (*P[LEAD], "fader", aiFader - 1.0f);   // lo cambiás a mano: se libera
            P[LEAD]->tick();
            CHECK (! P[LEAD]->isLocked ("fader"), "si lo cambias a mano, se libera");
            setP (*P[LEAD], "trim_auto", 0.0f);
            P[LEAD]->tick();
            play (4.0);
        }

        // ---- el log de cada pedido
        {
            const auto& log = P[KICK]->agentLog;
            bool fields = log.size() > 0;
            for (auto& e : log)
                for (auto* k : { "pedido", "respuesta_ia", "plan", "aplicado", "mediciones", "resultado" })
                    if (! e.getDynamicObject()->hasProperty (k)) fields = false;
            juce::StringArray lines;
            logFile.readLines (lines);
            lines.removeEmptyStrings();
            CHECK (fields && lines.size() >= requests - 2, "log por pedido: texto, respuesta cruda de la IA, plan, cambios y mediciones (%d lineas)", lines.size());
            bool rawKept = false;
            for (auto& l : lines) if (l.contains ("toolu_") && l.contains ("set_eq_band")) rawKept = true;
            CHECK (rawKept, "el log guarda la respuesta cruda de la IA");
        }

        // ---- guardar, reabrir y reordenar
        {
            std::vector<juce::MemoryBlock> states (7);
            std::vector<juce::uint32> uids;
            std::vector<juce::StringArray> locks;
            for (int i = 0; i < 7; ++i) { P[(size_t) i]->getStateInformation (states[(size_t) i]); uids.push_back (P[(size_t) i]->getUid()); locks.push_back (P[(size_t) i]->lockedParams()); }
            const float bassF = P[BASS]->getParam ("fader");
            extra.clear(); extraSrc.clear();
            P.clear();
            build ({ BUS, VOC, PAD, LEAD, HAT, BASS, KICK }, &states);   // otro orden: otros lugares en la Red
            bool same = true, locksOk = true, noUser = true;
            for (int i = 0; i < 7; ++i)
            {
                same &= P[(size_t) i]->getUid() == uids[(size_t) i];
                locksOk &= P[(size_t) i]->lockedParams() == locks[(size_t) i];
                noUser &= P[(size_t) i]->countOrigin (kOrigUser) == 0 && P[(size_t) i]->trimAutoState.load() != 1;
            }
            CHECK (same, "reabrir en otro orden: cada canal conserva su ID");
            CHECK (locksOk, "reabrir: se conserva lo que bloqueo la IA");
            CHECK (noUser, "reabrir: la carga es del host (0 cambios tuyos, no se dispara nada)");
            play (6.0);
            CHECK (std::fabs (P[BASS]->getParam ("fader") - bassF) < 0.02f, "reabrir y reproducir: nada se corrige solo");
            ask (HAT, U ("m\xc3\xa1s brillo al bajo"),
                 aiReply ({ entender ("tono", { canal (BASS) }, "brillo"), eqCall ({ agent::uidText (uids[BASS]), "Bass" }, 4, "agudo_shelf", 6000.0f, 6.0f, 0.7f, "brillo") }),
                 E ({ BASS }, "eq4_gain", +1));
        }

        // ---- headroom: si algo pica, baja el bus de mezcla, nunca lo pedido
        {
            const float lf = P[LEAD]->getParam ("fader");
            const auto r = ask (KICK, U ("sub\xc3\xad 12 dB el lead"), {}, E ({ LEAD }, "fader", +1), false);
            const bool busTouched = std::fabs (P[BUS]->getParam ("out_gain")) > 0.01f;
            CHECK (P[LEAD]->getParam ("fader") > lf + 5.0f && (! busTouched || r.details.joinIntoString (" ").contains ("headroom")),
                   "headroom: el lead sube (%.1f -> %.1f dB)%s", lf, P[LEAD]->getParam ("fader"), busTouched ? " y baja la salida del bus de mezcla, con aviso" : "");
            P[KICK]->agentUndo (r.group);
            for (auto* p : all()) p->tick();
        }

        std::printf ("  ---- %d de %d pedidos pasaron\n", passed, requests);
        CHECK (requests >= 30 && passed == requests, "asistente: %d/%d pedidos correctos", passed, requests);
        P.clear(); extra.clear();
    }

    //==========================================================================
    std::printf ("Cambios fantasma (origen de cada cambio)\n");
    {
        using namespace satelite;
        // gain staging terminado + guardar + reabrir: no se vuelve a medir ni a corregir
        auto a = makeProc ("Bass", 0xff00ff00);
        Source src { Source::Bass, -20.0f };
        juce::AudioBuffer<float> b (2, kBlock);
        long long t = 0;
        auto run = [&] (SateliteProcessor& p, double s)
        {
            for (int k = 0; k < (int) (s * kSr / kBlock); ++k, t += kBlock) { src.render (b, t); p.processBlock (b, midi); if (k % 6 == 0) p.tick(); }
        };
        setP (*a, "trim_auto", 1.0f);
        a->tick();
        run (*a, 8.0);
        CHECK (a->trimAutoState.load() == 2, "gain staging hecho (trim %.1f dB)", a->getParam ("trim"));
        const float trim0 = a->getParam ("trim");
        CHECK (a->countOrigin (kOrigUser) == 1 && a->countOrigin (kOrigAuto) >= 1, "origen: 1 cambio tuyo (prenderlo) y el resto automatico");
        a->setGroup (kGDrums);   // grupo elegido a mano
        juce::MemoryBlock st;
        a->getStateInformation (st);
        a.reset();

        auto c = std::make_unique<SateliteProcessor>();
        c->setPlayConfigDetails (2, 2, kSr, kBlock);
        c->prepareToPlay (kSr, kBlock);
        c->tick();
        c->setStateInformation (st.getData(), (int) st.getSize());
        juce::AudioProcessor::TrackProperties tp; tp.name = "Bass"; c->updateTrackProperties (tp);
        c->tick();
        CHECK (c->countOrigin (kOrigUser) == 0 && c->countOrigin (kOrigHost) > 0, "cargar el proyecto: los cambios son del host (%d), ninguno tuyo", c->countOrigin (kOrigHost));
        CHECK (c->trimAutoState.load() == 2, "cargar con el gain staging prendido no lo vuelve a disparar");
        run (*c, 8.0);
        CHECK (std::fabs (c->getParam ("trim") - trim0) < 0.01f, "reproducir despues de cargar: el trim no se toca (%.1f dB)", c->getParam ("trim"));
        CHECK (c->getGroup() == kGDrums, "el nombre de la pista al cargar no pisa el grupo elegido a mano");
        tp.name = "Bass 2"; c->updateTrackProperties (tp); c->tick();
        CHECK (c->getGroup() == kGDrums && c->getInstanceName() == "Bass 2", "renombrar la pista cambia el nombre, no el grupo elegido");

        // los cambios propios del plugin no se confunden con los tuyos
        const int u0 = c->countOrigin (kOrigUser);
        c->runAuto (SateliteProcessor::kAutoAll & ~SateliteProcessor::kAutoRef, "auto");
        c->tick(); c->tick();
        CHECK (c->countOrigin (kOrigUser) == u0, "un AUTO del plugin no cuenta como cambio tuyo");
        setP (*c, "width", 140.0f);
        c->tick();
        CHECK (c->countOrigin (kOrigUser) == u0 + 1 && c->originLog.back().id == "width", "mover una perilla si cuenta como cambio tuyo");
        c.reset();

        // el análisis mide la misma sección: con kick, solo el drop
        auto kick = makeProc ("Kick", 0xffff0000);
        auto pad = makeProc ("Pad", 0xff0000ff);
        Source ks { Source::Kick, -10.0f }, ps { Source::Pad, -20.0f };
        juce::AudioBuffer<float> kb (2, kBlock), pb (2, kBlock);
        auto both = [&] (double s, bool kickOn, float padDb)
        {
            ps.gainDb = padDb;
            for (int k = 0; k < (int) (s * kSr / kBlock); ++k, t += kBlock)
            {
                ks.render (kb, t); if (! kickOn) kb.clear(); kick->processBlock (kb, midi);
                ps.render (pb, t); pad->processBlock (pb, midi);
                if (k % 6 == 0) { kick->tick(); pad->tick(); }
            }
        };
        both (8.0, true, -20.0f);
        const float dropLufs = pad->measuredLufs();
        both (3.0, false, -20.0f);  // entra el break
        both (8.0, false, -8.0f);   // y en el break el pad suena 12 dB más fuerte
        CHECK (pad->mix.section.load() == MixModule::kSecBreak, "suena el break");
        CHECK (std::fabs (pad->measuredLufs() - dropLufs) < 0.5f && pad->measuredSection() == 1,
               "medicion del pad: solo el drop (%.1f LUFS; con el break mezclado daria %.1f)", pad->measuredLufs(), pad->inLoudness.integrated.load());
        CHECK (pad->network->slot (pad->getSlot()).measuredSection.load() == 1, "la Red sabe en que seccion se midio");
    }

    //==========================================================================
    std::printf ("\nPicos del master a -6 dBFS (Main en el master, todos los canales se mueven lo mismo)\n");
    {
        using namespace satelite;
        // pura: el pico del tema completo, no el de lo que suena ahora
        {
            MasterPeaks m;
            for (int s = 0; s < 80; ++s) m.add (s, s >= 40 ? -3.0f : -15.0f);   // break suave, drop fuerte
            for (int s = 0; s < 40; ++s) m.add (s, -15.0f);                      // vuelve a sonar el break
            CHECK (std::fabs (m.peak() + 3.0f) < 0.01f, "MasterPeaks: el pico es el del tema completo aunque ahora suene el break (%.1f)", m.peak());
            m.shift (-3.0f);
            CHECK (std::fabs (m.peak() + 6.0f) < 0.01f, "MasterPeaks: mover todo -3 dB corre el pico exacto (%.1f)", m.peak());
            m.markStale();
            for (int s = 0; s < 30; ++s) m.add (s, -16.0f);                      // la mezcla cambió: +2 dB donde ya se volvió a escuchar
            bool est = false;
            const float p = m.peak (&est);
            CHECK (std::fabs (p - (-4.0f)) < 0.01f && est, "MasterPeaks: con la mezcla cambiada estima lo no escuchado (%.1f, estimado)", p);
            MasterPeaks r;
            CHECK (r.deserialize (m.serialize()) && std::fabs (r.peak() - m.peak()) < 0.01f, "MasterPeaks: se guarda con el proyecto");
        }

        const auto logFile = juce::File::getCurrentWorkingDirectory().getChildFile ("satelite-picos-test.jsonl");
        struct Def { const char* name; Source::Kind kind; float db; };
        const Def defs[] { { "Kick", Source::Kick, -9.0f }, { "Bass", Source::Bass, -12.0f }, { "Hat", Source::Hat, -14.0f },
                           { "Lead", Source::Lead, -17.0f }, { "Pad", Source::Pad, -16.0f } };
        constexpr int N = 5;
        enum { KICK, BASS, HAT, LEAD, PAD };
        const double kSong = 16.0;   // 8 s de break (sin kick ni bajo) + 8 s de drop, en loop

        std::vector<std::unique_ptr<SateliteProcessor>> C;
        std::unique_ptr<SateliteProcessor> M;
        std::vector<Source> S;
        float songDb = 0.0f;
        long long t = 0;
        float realPeak = -100.0f;    // pico real del master medido por la prueba (la suma que entra al Main)
        bool mainChanged = false;    // el Main no tiene que tocar el audio

        auto makeMain = [&] (const juce::MemoryBlock* st)
        {
            M = std::make_unique<SateliteProcessor>();
            M->setPlayConfigDetails (2, 2, kSr, kBlock);
            M->prepareToPlay (kSr, kBlock);
            if (st != nullptr) M->setStateInformation (st->getData(), (int) st->getSize());
            juce::AudioProcessor::TrackProperties tp; tp.name = "Main"; M->updateTrackProperties (tp);
            M->useTestHost = true; M->testHost.playing = true; M->testHost.bpm = 140.0; M->testHost.timeSamples = t % (long long) (kSong * kSr);
            M->tick();
        };
        auto makeChan = [&] (int i, const juce::MemoryBlock* st)
        {
            auto p = std::make_unique<SateliteProcessor>();
            p->setPlayConfigDetails (2, 2, kSr, kBlock);
            p->prepareToPlay (kSr, kBlock);
            if (st != nullptr) p->setStateInformation (st->getData(), (int) st->getSize());
            juce::AudioProcessor::TrackProperties tp; tp.name = defs[i].name; p->updateTrackProperties (tp);
            p->agentLogFile = logFile;
            p->tick();
            C[(size_t) i] = std::move (p);
        };
        auto buildAll = [&] (float gainDb)
        {
            C.clear(); M.reset(); S.clear();
            C.resize (N);
            for (int i = 0; i < N; ++i) makeChan (i, nullptr);
            makeMain (nullptr);
            for (auto& d : defs) S.push_back ({ d.kind, d.db });
            songDb = gainDb;
        };
        juce::AudioBuffer<float> b (2, kBlock), sum (2, kBlock), copy (2, kBlock);
        auto play = [&] (double seconds, bool measure = true)
        {
            const long long songLen = (long long) (kSong * kSr);
            for (int k = 0; k < (int) (seconds * kSr / kBlock); ++k, t += kBlock)
            {
                const long long pos = t % songLen;
                if (pos < kBlock)   // vuelve al principio del tema: cada pasada suena igual (como un tema real)
                {
                    if (M != nullptr) M->testHost.timeSamples = pos;
                    for (auto& src : S) { src.phase = 0.0; src.lp = 0.0f; src.rng = juce::Random (11); }
                }
                const bool drop = pos >= songLen / 2;
                sum.clear();
                for (int i = 0; i < N; ++i)
                {
                    S[(size_t) i].render (b, pos);
                    if (! drop && (i == KICK || i == BASS)) b.clear();
                    b.applyGain (juce::Decibels::decibelsToGain (songDb));
                    C[(size_t) i]->processBlock (b, midi);
                    for (int ch = 0; ch < 2; ++ch) sum.addFrom (ch, 0, b, ch, 0, kBlock);
                }
                if (measure) realPeak = juce::jmax (realPeak, juce::Decibels::gainToDecibels (sum.getMagnitude (0, kBlock), -100.0f));
                if (M != nullptr)
                {
                    copy.makeCopyOf (sum);
                    M->processBlock (sum, midi);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int s = 0; s < kBlock; ++s)
                            if (sum.getSample (ch, s) != copy.getSample (ch, s)) mainChanged = true;
                }
                if (k % 6 == 0) { for (auto& c : C) c->tick(); if (M != nullptr) M->tick(); }
            }
        };
        auto songPeak = [&] { realPeak = -100.0f; play (kSong); return realPeak; };   // una pasada completa del tema
        auto faders = [&] { std::vector<float> f; for (auto& c : C) f.push_back (c->getParam ("fader")); return f; };
        auto others = [&] (SateliteProcessor* p)
        {
            std::map<juce::String, float> m;
            for (auto* prm : p->getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
                    if (rp->getParameterID() != "fader") m[rp->getParameterID()] = rp->convertFrom0to1 (rp->getValue());
            return m;
        };
        auto settle = [&] (double maxSeconds)   // toca hasta que el Main termina de ajustar y verificar
        {
            for (double s = 0; s < maxSeconds; s += 0.5)
            {
                play (0.5);
                if (C[0]->network->peakBusy.load() == 0) return true;
            }
            return false;
        };
        auto printRow = [&] (const char* what, const std::vector<float>& f0, const std::vector<float>& f1, float m0, float m1)
        {
            std::printf ("        %s\n", what);
            for (int i = 0; i < N; ++i)
                std::printf ("          %-5s fader %+6.1f -> %+6.1f dB  (%+.1f)\n", defs[i].name, f0[(size_t) i], f1[(size_t) i], f1[(size_t) i] - f0[(size_t) i]);
            std::printf ("          MASTER pico %+6.1f -> %+6.1f dBFS\n", m0, m1);
        };
        auto sameShift = [&] (const std::vector<float>& f0, const std::vector<float>& f1, float& shift)
        {
            shift = f1[0] - f0[0];
            for (int i = 1; i < N; ++i) if (std::fabs ((f1[(size_t) i] - f0[(size_t) i]) - shift) > 0.02f) return false;
            return true;
        };

        // ---- temas de distinto volumen: solo se mueve el master; el balance queda idéntico
        int caso = 0;
        for (float g : { +8.0f, 0.0f, -9.0f })
        {
            ++caso;
            buildAll (g);
            CHECK (M->getType() == kMain && M->isMainInstance(), "tema %d (%+.0f dB): la pista \"Main\" es la instancia Main", caso, g);
            const float before = songPeak();
            const float measured = C[0]->network->masterPeakDb.load();
            CHECK (std::fabs (measured - before) < 0.3f, "tema %d: el Main mide el pico real del tema completo (%.1f vs %.1f dBFS)", caso, measured, before);
            play (4.0);   // ahora suena solo el break: el pico sigue siendo el del drop
            CHECK (std::fabs (C[0]->network->masterPeakDb.load() - before) < 0.3f, "tema %d: sonando el break, el pico sigue siendo el del tema completo", caso);

            const auto f0 = faders();
            std::vector<std::map<juce::String, float>> o0;
            for (auto& c : C) o0.push_back (others (c.get()));
            C[HAT]->requestPeakAdjust ("boton");
            const bool done = settle (40.0);
            const auto f1 = faders();
            const float after = songPeak();
            float shift = 0;
            printRow (("tema " + juce::String (caso) + " (" + juce::String (g, 0) + " dB): boton \"Picos a -6\"").toRawUTF8(), f0, f1, before, after);
            CHECK (done, "tema %d: el ajuste termino (ajuste + verificacion)", caso);
            CHECK (sameShift (f0, f1, shift) && std::fabs (shift - (-6.0f - before)) < 0.6f,
                   "tema %d: TODOS los canales se movieron lo mismo (%+.1f dB; faltaban %+.1f)", caso, shift, -6.0f - before);
            CHECK (std::fabs (after + 6.0f) <= 0.5f, "tema %d: el master quedo en -6 dBFS (%.2f, medido en todo el tema)", caso, after);
            bool same = true;
            for (int i = 0; i < N; ++i) same &= others (C[(size_t) i].get()) == o0[(size_t) i];
            CHECK (same, "tema %d: no toco nada mas que el fader de salida (EQ, compresion, envios, paneo iguales)", caso);
            bool noneAt6 = true;
            for (int i = 0; i < N; ++i) noneAt6 &= std::fabs ((f1[(size_t) i] - f0[(size_t) i]) - shift) < 0.02f;
            CHECK (noneAt6, "tema %d: ningun canal se llevo a -6 por separado (diferencias entre canales identicas)", caso);
            const auto rep = C[HAT]->peakReportLog.joinIntoString ("\n");
            CHECK (rep.contains ("Picos del master") && rep.contains ("Verificado"), "tema %d: el chat informa antes -> despues y lo verifica:\n%s", caso,
                   rep.replace ("\n", "\n          ").toRawUTF8());
            CHECK (! mainChanged, "tema %d: el Main no cambia el sonido (pasa el audio intacto)", caso);
        }

        // ---- sin bucles: después del ajuste no corre solo
        {
            const int peakBefore = [&] { int n = 0; for (auto& c : C) n += c->countOrigin (kOrigPeak); return n; }();
            const auto f0 = faders();
            play (30.0);
            const int peakAfter = [&] { int n = 0; for (auto& c : C) n += c->countOrigin (kOrigPeak); return n; }();
            CHECK (peakAfter == peakBefore && faders() == f0 && C[0]->network->peakBusy.load() == 0,
                   "sin bucles: 30 s mas de tema y el ajuste no vuelve a correr solo (%d cambios)", peakAfter - peakBefore);
            int userOrig = 0;
            for (auto& c : C) userOrig += c->countOrigin (kOrigUser);
            CHECK (userOrig == 0, "el ajuste de picos no se confunde con cambios tuyos (%d)", userOrig);
            C[KICK]->requestPeakAdjust ("boton");
            settle (20.0);
            CHECK (faders() == f0, "ya en -6: el boton no mueve nada (%s)", C[KICK]->lastPeakReport.toRawUTF8());
        }

        // ---- pedidos al asistente: primero lo pedido, después todo junto a -6 (sin deshacer lo pedido)
        {
            buildAll (0.0f);
            songPeak();
            C[HAT]->requestPeakAdjust ("boton");
            settle (40.0);
            struct Ped { int from; const char* text; int target; float relMin; };
            const Ped peds[] { { LEAD, "sub\xc3\xad 4 dB el lead", LEAD, 3.5f },
                               { PAD, "baj\xc3\xa1 3 dB el pad", PAD, -2.5f },
                               { KICK, "sub\xc3\xad 6 dB el kick", KICK, 5.5f },
                               { HAT, "m\xc3\xa1s brillo al hat", HAT, 0.0f } };
            int n = 0;
            for (auto& pd : peds)
            {
                ++n;
                const auto f0 = faders();
                const float m0 = C[0]->network->masterPeakDb.load();
                auto r = C[(size_t) pd.from]->agentSubmit (juce::String::fromUTF8 (pd.text));
                bool done = false;
                for (double s = 0; s < 120.0 && ! done; s += 0.5)
                {
                    play (0.5);
                    done = C[(size_t) pd.from]->agentLast().finished && C[0]->network->peakBusy.load() == 0;
                }
                const auto f1 = faders();
                const float after = songPeak();
                printRow ((juce::String ("pedido ") + juce::String (n) + ": \"" + juce::String::fromUTF8 (pd.text) + "\"").toRawUTF8(), f0, f1, m0, after);
                // lo pedido, relativo a los demás canales que no se tocaron (el ajuste los movió a todos igual)
                int ref = pd.target == KICK ? BASS : KICK;
                const float rel = (f1[(size_t) pd.target] - f1[(size_t) ref]) - (f0[(size_t) pd.target] - f0[(size_t) ref]);
                // (tono: el fader del hat compensa el brillo para mantener el volumen; eso no lo deshace el ajuste)
                const bool relOk = pd.relMin > 0 ? rel >= pd.relMin : pd.relMin < 0 ? rel <= pd.relMin : std::fabs (rel) < 6.0f;
                CHECK (done && r.question.isEmpty(), "pedido %d: aplicado, verificado y ajustado", n);
                CHECK (relOk, "pedido %d: lo pedido se mantiene despues del ajuste (%s %+.1f dB respecto de %s)", n, defs[pd.target].name, rel, defs[ref].name);
                CHECK (std::fabs (after + 6.0f) <= 0.5f, "pedido %d: el master vuelve a -6 dBFS (%.2f)", n, after);
            }
            // la IA también lo puede pedir (herramienta ajustar_picos_master), y el texto local lo entiende
            auto rr = C[LEAD]->agentSubmit (juce::String::fromUTF8 ("ajust\xc3\xa1 los picos del master a -6"));
            CHECK (rr.reply.contains ("-6") && rr.actions.empty(), "\"ajusta los picos del master\" -> ajuste de picos (%s)", rr.reply.upToFirstOccurrenceOf ("\n", false, false).toRawUTF8());
            settle (30.0);
            const auto tools = juce::JSON::toString (agent::toolDefinitions());
            CHECK (tools.contains ("ajustar_picos_master") && agent::systemPrompt().contains ("-6 dBFS"), "la IA conoce la regla y tiene la herramienta ajustar_picos_master");
            CHECK (! tools.contains ("\"strict\""), "herramientas sin strict (la API rechaza la gramatica de 13 herramientas estrictas)");
            CHECK (C[LEAD]->copilotoContext().contains ("Master: pico"), "la IA ve el pico del master en el contexto");
        }

        // ---- Analizar: después del análisis también queda en -6
        {
            const auto f0 = faders();
            C[BASS]->startAnalyze();
            bool done = false;
            for (double s = 0; s < 150.0 && ! done; s += 0.5)
            {
                play (0.5);
                done = C[BASS]->analyzeState.load() == SateliteProcessor::kDone && C[0]->network->peakBusy.load() == 0
                       && C[BASS]->peakReportLog.size() > 0;
            }
            const auto f1 = faders();
            const float after = songPeak();
            printRow ("Analizar", f0, f1, -6.0f, after);
            CHECK (done, "Analizar pide el ajuste de picos al terminar (estado %d, ajuste %d, avisos %d: %s)", (int) C[BASS]->analyzeState.load(),
                   C[0]->network->peakBusy.load(), C[BASS]->peakReportLog.size(), C[BASS]->peakReportLog.joinIntoString (" | ").toRawUTF8());
            CHECK (std::fabs (after + 6.0f) <= 0.5f, "despues de Analizar el master queda en -6 dBFS (%.2f)", after);
        }

        // ---- guardar y reabrir (en otro orden): no se ajusta solo, el pico del tema vuelve con el proyecto
        {
            std::vector<juce::MemoryBlock> st (N);
            juce::MemoryBlock ms;
            for (int i = 0; i < N; ++i) C[(size_t) i]->getStateInformation (st[(size_t) i]);
            M->getStateInformation (ms);
            const auto f0 = faders();
            const float pk0 = C[0]->network->masterPeakDb.load();
            C.clear(); M.reset();
            C.resize (N);
            makeMain (&ms);
            for (int i : { PAD, HAT, KICK, LEAD, BASS }) makeChan (i, &st[(size_t) i]);
            for (int k = 0; k < 20; ++k) { for (auto& c : C) c->tick(); M->tick(); }
            CHECK (faders() == f0, "reabrir: los faders quedan como se guardaron (no se reajusta al cargar)");
            CHECK (std::fabs (C[0]->network->masterPeakDb.load() - pk0) < 0.05f && C[0]->network->peakBusy.load() == 0,
                   "reabrir: el pico del tema vuelve con el proyecto (%.1f dBFS) sin volver a medir", C[0]->network->masterPeakDb.load());
            int orig = 0;
            for (auto& c : C) orig += c->countOrigin (kOrigUser) + c->countOrigin (kOrigPeak);
            CHECK (orig == 0, "reabrir: ningun cambio tuyo ni de picos inventado (%d)", orig);
            const float first = songPeak();   // primera pasada: los procesos adaptativos de cada canal arrancan de cero
            const float after = songPeak();
            CHECK (std::fabs (after + 6.0f) <= 0.5f && faders() == f0, "reabrir y tocar el tema: el master sigue en -6 dBFS (%.2f; primera pasada %.2f) y nada se movio", after, first);
            CHECK (std::fabs (C[0]->network->masterPeakDb.load() - after) < 0.3f, "reabrir: lo que muestra el Main coincide con el master real (%.1f)", C[0]->network->masterPeakDb.load());
            auto r = C[PAD]->agentSubmit (juce::String::fromUTF8 ("sub\xc3\xad 3 dB el pad"));
            bool done = false;
            for (double s = 0; s < 120.0 && ! done; s += 0.5) { play (0.5); done = C[PAD]->agentLast().finished && C[0]->network->peakBusy.load() == 0; }
            const float after2 = songPeak();
            CHECK (done && std::fabs (after2 + 6.0f) <= 0.5f, "reabrir + pedido: el master vuelve a -6 dBFS (%.2f)", after2);
        }

        // ---- sin Main: avisa y no inventa
        {
            M.reset();
            for (auto& c : C) c->tick();
            const auto f0 = faders();
            C[KICK]->requestPeakAdjust ("boton");
            play (2.0);
            CHECK (faders() == f0 && C[KICK]->lastPeakReport.contains ("Main"), "sin Main en el master: no mueve nada y explica como ponerlo");
        }
        C.clear();
        logFile.deleteFile();
    }

    std::printf (failures == 0 ? "\nTODO OK\n" : "\n%d FALLAS\n", failures);
    return failures == 0 ? 0 : 1;
}
