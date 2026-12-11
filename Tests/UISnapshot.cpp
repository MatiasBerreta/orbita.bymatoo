// Prueba de punta a punta: pasa ~20 s de un "tema" sintético (kick, bajo, hats y pad estéreo)
// por processBlock, deja correr la interfaz y guarda capturas PNG del editor.
#include "../Source/Apogeo/PluginProcessor.h"
#include "../Source/Apogeo/PluginEditor.h"

static void pump (int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

static void snap (juce::Component& c, const juce::String& name)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
    juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile (name);
    f.deleteFile();
    juce::FileOutputStream os (f);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("wrote %s\n", f.getFullPathName().toRawUTF8());
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const double sr = 48000.0;
    const int block = 512;
    const double pi = juce::MathConstants<double>::pi;

    auto proc = std::make_unique<ApogeoProcessor>();
    proc->setPlayConfigDetails (2, 2, sr, block);
    proc->prepareToPlay (sr, block);

    // EQ de ejemplo (graves -2 dB, banda 5 +2 dB dinámica) y supresor activo
    auto setP = [&] (const juce::String& id, float v) { if (auto* p = proc->apvts.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    setP ("b1_on", 1.0f); setP ("b1_gain", -2.0f);
    setP ("b3_on", 1.0f); setP ("b3_gain", -3.0f); setP ("b3_freq", 350.0f);
    setP ("b5_on", 1.0f); setP ("b5_gain", 2.0f); setP ("b6_on", 1.0f); setP ("b6_gain", 1.5f);
    setP ("res_on", 1.0f);
    setP ("sat_on", 1.0f); setP ("sat_drive", 6.0f);
    setP ("st_on", 1.0f); setP ("st_w_high", 130.0f);
    proc->startAnalysis();   // "Analizar y masterizar" mientras suena el tema

    // empuje de +10 dB contra el limitador (techo -1 dBTP)
    if (auto* d = proc->apvts.getParameter ("drive"))
        d->setValueNotifyingHost (d->convertTo0to1 (10.0f));

    std::unique_ptr<juce::AudioProcessorEditor> ed (proc->createEditor());
    pump (200);
    snap (*ed, "ui_empty.png");

    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    juce::Random rng (7);
    const double beat = 60.0 / 140.0;
    double padPhase = 0.0, kickPhase = 0.0, bassPhase = 0.0;
    float hatLp = 0.0f;
    long long t = 0;

    const int blocks = (int) (20.0 * sr / block);
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < block; ++i, ++t)
        {
            const double ts = (double) t / sr;
            const double inBeat = std::fmod (ts, beat);
            const double sixteenth = std::fmod (ts, beat / 4.0);

            // kick: barrido 150 -> 45 Hz
            const double kf = 45.0 + 105.0 * std::exp (-inBeat * 30.0);
            kickPhase += 2.0 * pi * kf / sr;
            const double kick = 0.9 * std::sin (kickPhase) * std::exp (-inBeat * 7.0);

            // bajo rodante psy: 3 de cada 4 semicorcheas
            bassPhase += 2.0 * pi * 55.0 / sr;
            const int step = (int) (inBeat / (beat / 4.0));
            const double bassEnv = step == 0 ? 0.0 : std::exp (-sixteenth * 18.0);
            const double bass = 0.45 * std::tanh (2.0 * std::sin (bassPhase)) * bassEnv;

            // hats: ruido agudo en las corcheas en contratiempo
            const float n = rng.nextFloat() * 2.0f - 1.0f;
            hatLp += 0.5f * (n - hatLp);
            const double hatEnv = (step == 2) ? std::exp (-sixteenth * 60.0) : 0.0;
            const double hat = 0.18 * (n - hatLp) * hatEnv;

            // pad estéreo con desafinación
            padPhase += 2.0 * pi * 220.0 / sr;
            const double padL = 0.06 * (std::sin (padPhase) + 0.5 * std::sin (padPhase * 1.5 + 0.3));
            const double padR = 0.06 * (std::sin (padPhase * 1.003) + 0.5 * std::sin (padPhase * 1.497));

            buf.setSample (0, i, (float) (kick + bass + hat * 0.8 + padL));
            buf.setSample (1, i, (float) (kick + bass + hat * 1.0 + padR));
        }
        proc->processBlock (buf, midi);
        if (b % 8 == 0)
            pump (30);
    }
    pump (300);

    std::printf ("integrated %.2f LUFS, short-term %.2f, LRA %.2f, TP %.2f dBTP, corr %.2f\n",
                 proc->loudness.integrated.load(), proc->loudness.shortTerm.load(), proc->loudness.lra.load(),
                 proc->truePeak.truePeakDb(), proc->correlation.value.load());
    snap (*ed, "ui_playing.png");
    proc->finishAnalysis();
    pump (200);
    for (auto& p : proc->problems) std::printf ("  problema: %s\n", p.toRawUTF8());

    // referencia sintética (ruido con más agudos y más ancha): analizar, instalar e igualar
    {
        juce::AudioBuffer<float> refBuf (2, (int) (15.0 * sr));
        juce::Random rnd (7);
        float lpL = 0.0f, lpR = 0.0f;
        for (int i = 0; i < refBuf.getNumSamples(); ++i)
        {
            const float a = rnd.nextFloat() * 2.0f - 1.0f, b = rnd.nextFloat() * 2.0f - 1.0f;
            lpL += 0.2f * (a - lpL); lpR += 0.2f * (b - lpR);
            refBuf.setSample (0, i, 0.25f * (lpL + 0.3f * a) + 0.2f * (float) std::sin (2.0 * pi * 55.0 * i / sr));
            refBuf.setSample (1, i, 0.25f * (lpR + 0.3f * b) + 0.2f * (float) std::sin (2.0 * pi * 55.0 * i / sr));
        }
        proc->installReference (ApogeoProcessor::analyseReference (refBuf, sr, "Referencia sintetica"));
        const auto* ref = proc->getReference();
        std::printf ("referencia: %.2f LUFS, TP %.2f, side %.2f\n", ref->lufs, ref->truePeak, ref->sideRatio);
        proc->matchAll();
        std::printf ("igualado: ancho medios %.0f %%, objetivo %.1f LUFS\n",
                     proc->apvts.getRawParameterValue ("st_w_mid")->load(), proc->getTargetLufs());
        if (std::abs (proc->getTargetLufs() - juce::jlimit (-20.0f, -4.0f, ref->lufs)) > 0.01f)
        {
            std::printf ("FALLA: el objetivo no sigue a la referencia\n");
            return 1;
        }
        pump (300);
    }

    // COPILOTO con API simulada (sin red ni key real): catálogo real de APOGEO, límites y deshacer
    {
        auto& cp = proc->getCopiloto();
        orbita::copiloto::Settings cs;
        cs.apiKey = "sk-ant-test";
        cp.setSettingsForTest (cs);
        const float g0 = proc->apvts.getRawParameterValue ("b5_gain")->load();
        const float c0 = proc->apvts.getRawParameterValue ("ceiling")->load();
        const float m0 = proc->apvts.getRawParameterValue ("mon_mode")->load();
        bool contextOk = false;
        cp.setTransport ([&contextOk] (const orbita::copiloto::Settings&, const juce::String& body, juce::String& resp, orbita::copiloto::Connection&)
        {
            contextOk = body.contains ("Salida: integrado") && body.contains ("b5_gain") && ! body.contains ("mon_mode |");
            resp = R"({"content":[{"type":"text","text":"Listo."},{"type":"tool_use","id":"t1","name":"aplicar_cambios","input":{"explicacion":"Mas aire arriba y techo seguro.","cambios":[)"
                   R"({"instancia":"","parametro":"b5_gain","valor":12,"motivo":"aire"},)"
                   R"({"instancia":"","parametro":"ceiling","valor":0,"motivo":"techo"},)"
                   R"({"instancia":"","parametro":"mon_mode","valor":3,"motivo":"no permitido"}]}}],"stop_reason":"tool_use"})";
            return 200;
        });
        cp.send (juce::String::fromUTF8 ("m\xc3\xa1s aire arriba"));
        cp.waitIdle (5000);
        const float g1 = proc->apvts.getRawParameterValue ("b5_gain")->load();
        const float c1 = proc->apvts.getRawParameterValue ("ceiling")->load();
        const float m1 = proc->apvts.getRawParameterValue ("mon_mode")->load();
        std::printf ("copiloto: b5_gain %.2f -> %.2f, techo %.2f -> %.2f, mon_mode %.0f -> %.0f, contexto %s\n",
                     g0, g1, c0, c1, m0, m1, contextOk ? "ok" : "MAL");
        if (! contextOk || std::abs (g1 - juce::jmin (6.0f, g0 + 6.0f)) > 0.01f || std::abs (c1 + 0.1f) > 0.01f || m1 != m0)
        {
            std::printf ("FALLA: COPILOTO no respeta los limites de APOGEO\n");
            return 1;
        }
        auto* apEd = dynamic_cast<ApogeoEditor*> (ed.get());
        if (apEd != nullptr) apEd->showCopiloto (true);
        pump (300);
        snap (*ed, "ui_apogeo_copiloto.png");
        cp.undo();
        if (std::abs (proc->apvts.getRawParameterValue ("b5_gain")->load() - g0) > 0.01f
            || std::abs (proc->apvts.getRawParameterValue ("ceiling")->load() - c0) > 0.01f)
        {
            std::printf ("FALLA: deshacer de COPILOTO no restaura\n");
            return 1;
        }
        if (apEd != nullptr) apEd->showCopiloto (false);
        pump (100);
    }

    // una captura por pestaña de módulo
    int tab = 0;
    for (auto* c : ed->getChildren())
        if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getRadioGroupId() == 4201)
        {
            b->triggerClick();
            pump (150);
            snap (*ed, "ui_tab" + juce::String (++tab) + ".png");
        }

    const float tp = proc->truePeak.truePeakDb();
    std::printf ("latencia %d muestras, true peak de salida %.2f dBTP (techo -1.0)\n", proc->getLatencySamples(), tp);
    if (tp > -0.9f)
    {
        std::printf ("FALLA: el true peak supera el techo\n");
        return 1;
    }

    ed.reset();
    proc->releaseResources();
    return 0;
}
