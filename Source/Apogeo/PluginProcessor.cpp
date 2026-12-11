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
    return layout;
}

bool ApogeoProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void ApogeoProcessor::prepareToPlay (double sampleRate, int)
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
    setLatencySamples (0);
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
