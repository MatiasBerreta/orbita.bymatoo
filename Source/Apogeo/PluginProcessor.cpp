#include "PluginProcessor.h"
#include "PluginEditor.h"

ApogeoProcessor::ApogeoProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "APOGEO", createLayout())
{
    targetParam = apvts.getRawParameterValue ("target");
    ceilingParam = apvts.getRawParameterValue ("ceiling");
    inGain = apvts.getRawParameterValue ("in_gain");
    inAuto = apvts.getRawParameterValue ("in_auto");
    dcOn = apvts.getRawParameterValue ("dc_on");
    subOn = apvts.getRawParameterValue ("sub_on");
    subFreq = apvts.getRawParameterValue ("sub_freq");
    subSlope = apvts.getRawParameterValue ("sub_slope");
    polL = apvts.getRawParameterValue ("pol_l");
    polR = apvts.getRawParameterValue ("pol_r");
    balance = apvts.getRawParameterValue ("balance");
    loudOn = apvts.getRawParameterValue ("loud_on");
    drive = apvts.getRawParameterValue ("drive");
    clipOn = apvts.getRawParameterValue ("clip_on");
    clipMode = apvts.getRawParameterValue ("clip_mode");
    clipThr = apvts.getRawParameterValue ("clip_thr");
    release = apvts.getRawParameterValue ("release");
    loudAuto = apvts.getRawParameterValue ("loud_auto");
    scopeL.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
    scopeR.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
    startTimerHz (4);
}

void ApogeoProcessor::updateInputStage()
{
    orbita::InputStage::Settings s;
    s.gainDb = inGain->load();
    s.dcRemove = dcOn->load() > 0.5f;
    s.subsonic = subOn->load() > 0.5f;
    s.subFreq = subFreq->load();
    s.subOrder = 2 << juce::jlimit (0, 2, (int) std::lround (subSlope->load()));   // 2, 4, 8
    s.invertL = polL->load() > 0.5f;
    s.invertR = polR->load() > 0.5f;
    s.balance = balance->load() / 100.0f;
    inputStage.setSettings (s);
}

// Gain staging automático (hilo de mensajes): lleva la entrada a -18 LUFS integrados,
// sin dejar el true peak por encima de -3 dBTP. Límite de seguridad: ±18 dB.
void ApogeoProcessor::timerCallback()
{
    autoLoudnessStep();

    const bool autoOn = inAuto->load() > 0.5f;
    if (autoOn && ! lastAuto)
    {
        inResetRequested.store (true);
        autoSince = juce::Time::getMillisecondCounterHiRes();
    }
    lastAuto = autoOn;
    if (! autoOn)
        return;

    const float integ = inLoudness.integrated.load();
    const bool enoughTime = juce::Time::getMillisecondCounterHiRes() - autoSince > 3000.0;
    if (integ <= -70.0f || ! enoughTime)
        return;

    float g = -18.0f - integ;
    g = juce::jmin (g, -3.0f - inTruePeak.truePeakDb());
    g = juce::jlimit (-18.0f, 18.0f, g);
    autoGainDb.store (g);

    if (auto* p = apvts.getParameter ("in_gain"))
        if (std::fabs (p->convertFrom0to1 (p->getValue()) - g) > 0.1f)
            p->setValueNotifyingHost (p->convertTo0to1 (g));
}

//==============================================================================
// Loudness final: empuje -> sobremuestreo x4 -> clipper -> limitador con lookahead -> bajada.
// La latencia es siempre la misma (aunque el limitador esté apagado), así Ableton nunca re-sincroniza.
void ApogeoProcessor::processLoudness (juce::AudioBuffer<float>& buffer, int numCh)
{
    if (oversampler == nullptr)
        return;

    const int n = buffer.getNumSamples();
    const bool on = loudOn->load() > 0.5f;
    const double sr = currentSampleRate.load();

    // empuje (drive) suavizado
    const double target = on ? juce::Decibels::decibelsToGain ((double) drive->load()) : 1.0;
    const double coef = 1.0 - std::exp (-1.0 / (0.05 * sr));
    float* l = buffer.getWritePointer (0);
    float* r = numCh > 1 ? buffer.getWritePointer (1) : nullptr;
    double g = driveGain;
    for (int i = 0; i < n; ++i)
    {
        g += coef * (target - g);
        l[i] = (float) (l[i] * g);
        if (r != nullptr) r[i] = (float) (r[i] * g);
    }
    driveGain = g;

    const float ceilDb = ceilingParam->load();
    const float ceilOs = juce::Decibels::decibelsToGain (ceilDb - 0.1f);
    const float ceilTp = juce::Decibels::decibelsToGain (ceilDb - 0.05f);
    const float clipT = juce::Decibels::decibelsToGain (ceilDb + clipThr->load());
    const bool doClip = on && clipOn->load() > 0.5f;
    const bool softClip = clipMode->load() < 0.5f;
    limiter.setParams (ceilOs, release->load());

    float gr = 0.0f;
    for (int start = 0; start < n; start += maxBlock)
    {
        const int len = juce::jmin (maxBlock, n - start);
        juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), (size_t) numCh, (size_t) start, (size_t) len);
        auto up = oversampler->processSamplesUp (block);
        float* ul = up.getChannelPointer (0);
        float* ur = numCh > 1 ? up.getChannelPointer (1) : ul;
        const int un = (int) up.getNumSamples();

        if (doClip)
            for (float* p : { ul, ur })
            {
                for (int i = 0; i < un; ++i)
                    p[i] = softClip ? orbita::Clipper::soft (p[i], clipT) : orbita::Clipper::hard (p[i], clipT);
                if (ur == ul) break;
            }

        gr = juce::jmax (gr, limiter.process (ul, ur, un, on));
        oversampler->processSamplesDown (block);

        // etapa final de true peak (picos entre muestras que deja el filtro de bajada)
        float* bl = buffer.getWritePointer (0) + start;
        float* br = numCh > 1 ? buffer.getWritePointer (1) + start : bl;
        gr = juce::jmax (gr, tpStage.process (bl, br, len, ceilTp, on));
    }

    // seguro final a nivel de muestra
    if (on)
    {
        const float c = juce::Decibels::decibelsToGain (ceilDb);
        for (int ch = 0; ch < numCh; ++ch)
            juce::FloatVectorOperations::clip (buffer.getWritePointer (ch), buffer.getReadPointer (ch), -c, c, n);
    }

    if (gr > grForUi.load()) grForUi.store (gr);
    if (gr > grForTimer.load()) grForTimer.store (gr);
}

// AUTO LOUDNESS (hilo de mensajes): sube o baja el empuje para que las partes fuertes (drops)
// lleguen al objetivo. Si el limitador ya reduce más de 6 dB, deja de subir para no aplastar el kick.
void ApogeoProcessor::autoLoudnessStep()
{
    grHoldTimer = juce::jmax (grForTimer.exchange (0.0f), grHoldTimer - 0.75f);
    grRecentDb.store (grHoldTimer);

    const bool autoOn = loudAuto->load() > 0.5f && loudOn->load() > 0.5f;
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (! autoOn)
    {
        loudAutoState.store (0);
        lastLoudAuto = false;
        return;
    }
    if (! lastLoudAuto)
    {
        lastLoudAuto = true;
        loudAutoSince = now;
        loudMaxShortTerm = -100.0f;
        loudAutoState.store (1);
    }

    const float st = loudness.shortTerm.load();
    if (st <= -70.0f || now - loudAutoSince < 3000.0)
    {
        loudAutoState.store (1);
        return;
    }

    loudMaxShortTerm = juce::jmax (st, loudMaxShortTerm - 0.05f);
    if (st < loudMaxShortTerm - 4.0f || now - lastLoudAdjust < 750.0)
        return;   // parte tranquila (intro / break) o esperando que se asiente el último ajuste

    const float err = getTargetLufs() - st;
    if (std::fabs (err) < 0.3f)
    {
        loudAutoState.store (3);
        return;
    }

    const float step = juce::jlimit (-1.5f, 1.5f, 0.6f * err);
    if (step > 0.0f && grHoldTimer > 6.0f)
    {
        loudAutoState.store (4);
        return;
    }

    if (auto* p = apvts.getParameter ("drive"))
    {
        const float cur = p->convertFrom0to1 (p->getValue());
        const float next = juce::jlimit (0.0f, 18.0f, cur + step);
        if (std::fabs (next - cur) > 0.05f)
            p->setValueNotifyingHost (p->convertTo0to1 (next));
        else if (step > 0.0f)
        {
            loudAutoState.store (4);   // llegó al máximo de seguridad (+18 dB)
            return;
        }
    }
    lastLoudAdjust = now;
    loudAutoState.store (2);
}

juce::AudioProcessorValueTreeState::ParameterLayout ApogeoProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    juce::StringArray targets;
    for (const auto& t : apogeo::kTargets)
        targets.add (t.name);

    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "target", 1 }, "Target", targets, 0));
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "ceiling", 1 }, "TP Ceiling",
        juce::NormalisableRange<float> (-3.0f, -0.1f, 0.1f), -1.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dBTP")));

    // 1 · Entrada
    using juce::ParameterID;
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "in_gain", 1 }, "Input Gain",
        juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "in_auto", 1 }, "Auto Gain", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "dc_on", 1 }, "DC Removal", true));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "sub_on", 1 }, "Subsonic", true));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "sub_freq", 1 }, "Subsonic Freq",
        juce::NormalisableRange<float> (10.0f, 60.0f, 0.5f, 0.6f), 25.0f, juce::AudioParameterFloatAttributes().withLabel ("Hz")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "sub_slope", 1 }, "Subsonic Slope",
        juce::StringArray { "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 1));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "pol_l", 1 }, "Invert L", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "pol_r", 1 }, "Invert R", false));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "balance", 1 }, "Balance",
        juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));

    // Loudness final
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "loud_on", 1 }, "Limiter", true));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "drive", 1 }, "Drive",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "clip_on", 1 }, "Clipper", true));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "clip_mode", 1 }, "Clip Mode",
        juce::StringArray { "Suave", "Duro" }, 0));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "clip_thr", 1 }, "Clip Threshold",
        juce::NormalisableRange<float> (0.0f, 6.0f, 0.1f), 1.5f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "release", 1 }, "Release",
        juce::NormalisableRange<float> (5.0f, 500.0f, 1.0f, 0.4f), 80.0f, juce::AudioParameterFloatAttributes().withLabel ("ms")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "loud_auto", 1 }, "Auto Loudness", false));
    return layout;
}

bool ApogeoProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void ApogeoProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate.store (sampleRate);
    loudness.prepare (sampleRate);
    truePeak.reset();
    inLoudness.prepare (sampleRate);
    inTruePeak.reset();
    inputStage.prepare (sampleRate);
    updateInputStage();
    correlation.prepare (sampleRate);
    for (auto& p : blockPeak) p.store (0.0f);
    for (auto& d : dcOffset) d.store (0.0f);
    dcState = {};
    dcCoef = 1.0 - std::exp (-1.0 / (2.0 * sampleRate));   // media móvil de ~2 s
    scopeFifo.reset();
    // loudness final: sobremuestreo x4 (FIR de fase lineal) + lookahead de 1,5 ms
    maxBlock = juce::jmax (32, samplesPerBlock);
    oversampler = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    oversampler->initProcessing ((size_t) maxBlock);
    lookaheadBase = juce::jmax (1, (int) std::lround (0.0015 * sampleRate));
    limiter.prepare (sampleRate * 4.0, lookaheadBase * 4, maxBlock * 4);
    tpStage.prepare (sampleRate, maxBlock);
    driveGain = juce::Decibels::decibelsToGain ((double) drive->load());
    grForUi.store (0.0f);
    grForTimer.store (0.0f);

    const int lat = (int) std::lround (oversampler->getLatencyInSamples()) + lookaheadBase + tpStage.getLatency();
    latencySamples.store (lat);
    setLatencySamples (lat);
}

float ApogeoProcessor::getTargetLufs() const
{
    const int i = juce::jlimit (0, (int) apogeo::kTargets.size() - 1, (int) std::lround (targetParam->load()));
    return apogeo::kTargets[(size_t) i].lufs;
}

void ApogeoProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numIn = getTotalNumInputChannels();
    for (int ch = numIn; ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    const int n = buffer.getNumSamples();
    const int numCh = juce::jmin (2, buffer.getNumChannels());
    if (n == 0 || numCh == 0)
        return;

    if (resetRequested.exchange (false))
    {
        loudness.resetIntegrated();
        truePeak.reset();
        inLoudness.resetIntegrated();
        inTruePeak.reset();
    }
    if (inResetRequested.exchange (false))
    {
        inLoudness.resetIntegrated();
        inTruePeak.reset();
    }

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm())
                hostBpm.store (*bpm);

    const float* chans[2] { buffer.getReadPointer (0), buffer.getReadPointer (numCh > 1 ? 1 : 0) };

    // medición de la entrada cruda (DC offset incluido)
    inLoudness.process (chans, numCh, n);
    inTruePeak.process (chans, numCh, n);
    for (int ch = 0; ch < numCh; ++ch)
    {
        double dc = dcState[(size_t) ch];
        for (int i = 0; i < n; ++i)
            dc += dcCoef * ((double) chans[ch][i] - dc);
        dcState[(size_t) ch] = dc;
        dcOffset[(size_t) ch].store ((float) dc);
    }

    // 1 · Entrada
    updateInputStage();
    inputStage.process (buffer.getArrayOfWritePointers(), numCh, n);

    // (próximos módulos: EQ, dinámica, saturación, estéreo)

    // 6 · Loudness final
    processLoudness (buffer, numCh);

    // medición de la salida
    loudness.process (chans, numCh, n);
    truePeak.process (chans, numCh, n);
    correlation.process (chans[0], chans[1], n);

    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = chans[ch];
        float pk = 0.0f;
        for (int i = 0; i < n; ++i)
            pk = std::fmax (pk, std::fabs (x[i]));
        if (pk > blockPeak[(size_t) ch].load())
            blockPeak[(size_t) ch].store (pk);
    }

    // espectro / goniómetro
    int start1, size1, start2, size2;
    scopeFifo.prepareToWrite (n, start1, size1, start2, size2);
    if (size1 > 0)
    {
        std::copy (chans[0], chans[0] + size1, scopeL.begin() + start1);
        std::copy (chans[1], chans[1] + size1, scopeR.begin() + start1);
    }
    if (size2 > 0)
    {
        std::copy (chans[0] + size1, chans[0] + size1 + size2, scopeL.begin() + start2);
        std::copy (chans[1] + size1, chans[1] + size1 + size2, scopeR.begin() + start2);
    }
    scopeFifo.finishedWrite (size1 + size2);
}

int ApogeoProcessor::popScope (float* l, float* r, int maxSamples)
{
    int start1, size1, start2, size2;
    scopeFifo.prepareToRead (maxSamples, start1, size1, start2, size2);
    if (size1 > 0)
    {
        std::copy (scopeL.begin() + start1, scopeL.begin() + start1 + size1, l);
        std::copy (scopeR.begin() + start1, scopeR.begin() + start1 + size1, r);
    }
    if (size2 > 0)
    {
        std::copy (scopeL.begin() + start2, scopeL.begin() + start2 + size2, l + size1);
        std::copy (scopeR.begin() + start2, scopeR.begin() + start2 + size2, r + size1);
    }
    scopeFifo.finishedRead (size1 + size2);
    return size1 + size2;
}

void ApogeoProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void ApogeoProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* ApogeoProcessor::createEditor()
{
    return new ApogeoEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ApogeoProcessor();
}
