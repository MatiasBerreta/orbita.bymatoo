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
    scopeL.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
    scopeR.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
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
    }

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm())
                hostBpm.store (*bpm);

    // Módulo 1: solo medición, el audio pasa intacto.
    const float* chans[2] { buffer.getReadPointer (0), buffer.getReadPointer (numCh > 1 ? 1 : 0) };

    loudness.process (chans, numCh, n);
    truePeak.process (chans, numCh, n);
    correlation.process (chans[0], chans[1], n);

    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = chans[ch];
        float pk = 0.0f;
        double dc = dcState[(size_t) ch];
        for (int i = 0; i < n; ++i)
        {
            pk = std::fmax (pk, std::fabs (x[i]));
            dc += dcCoef * ((double) x[i] - dc);
        }
        dcState[(size_t) ch] = dc;
        dcOffset[(size_t) ch].store ((float) dc);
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
