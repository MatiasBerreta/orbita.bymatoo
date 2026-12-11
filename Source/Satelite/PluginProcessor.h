#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include "Core/LoudnessMeter.h"
#include "Core/PeakMeters.h"
#include "Network.h"
#include "Balance.h"

//==============================================================================
class SateliteProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    SateliteProcessor();
    ~SateliteProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SATELITE.BYMATOO"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    void updateTrackProperties (const TrackProperties& properties) override;

    //==============================================================================
    juce::AudioProcessorValueTreeState apvts;
    juce::SharedResourcePointer<satelite::Network> network;
    int getSlot() const { return slotIndex; }

    // Identidad (hilo de mensajes)
    juce::String getInstanceName() const;
    void setInstanceName (const juce::String& n, bool userEdited);
    int getLevel() const { return apvts.state.getProperty ("level", (int) satelite::kCanal); }
    int getType() const  { return apvts.state.getProperty ("type", (int) satelite::kOtro); }
    int getGroup() const { return apvts.state.getProperty ("group", (int) satelite::kNinguno); }
    void setLevel (int v) { apvts.state.setProperty ("level", v, nullptr); }
    void setType (int v)  { apvts.state.setProperty ("type", v, nullptr); apvts.state.setProperty ("typeSet", true, nullptr); }
    void setGroup (int v) { apvts.state.setProperty ("group", v, nullptr); }
    juce::Colour getTrackColour() const { return juce::Colour ((juce::uint32) (juce::int64) apvts.state.getProperty ("colour", (juce::int64) 0xff3ee6cf)); }

    // Parámetros en dB, desde el hilo de mensajes (notifica al host: Ableton lo ve y lo graba)
    float getParam (const juce::String& id) const { return apvts.getRawParameterValue (id)->load(); }
    void setParam (const juce::String& id, float value);

    // Control de cualquier instancia de la Red (la propia o una remota)
    void setFaderOf (int slot, float db);
    void setMuteOf (int slot, bool m);

    // Análisis y balance
    void startAnalyze();                 // analiza todas las instancias y balancea
    void balanceNow();                   // balance con lo medido hasta ahora
    juce::String undoLast() { return network->undo(); }

    enum AnalyzeState { kIdle = 0, kMeasuring, kDone };
    std::atomic<int> analyzeState { kIdle };
    std::atomic<float> analyzeProgress { 0.0f };
    std::atomic<int> trimAutoState { 0 };   // 0 apagado, 1 midiendo, 2 fijado
    juce::String lastMessage;               // hilo de mensajes

    // Medición (se lee desde la interfaz)
    satk::LoudnessMeter inLoudness, outLoudness;
    std::atomic<float> inPeakMax { 0.0f };          // lineal, desde el último análisis
    std::atomic<float> activeSeconds { 0.0f };
    std::array<std::atomic<float>, 2> outMeterDb { { -100.0f, -100.0f } };   // con caída de 20 dB/s
    std::array<std::atomic<float>, 2> outPeakHoldDb { { -100.0f, -100.0f } };
    std::atomic<float> outClip { 0.0f };

    void tick();   // trabajo del hilo de mensajes (lo llama el timer; público para los tests)

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override { tick(); }
    void publish();
    void applyCommands();
    void resetMeasurement();
    void coordinateAnalyze();
    std::vector<satelite::BalanceEntry> collectEntries();
    void applyBalance (std::vector<satelite::BalanceEntry>& entries, const juce::String& label, bool withGainStaging);

    int slotIndex = -1;
    std::atomic<float> *trim = nullptr, *trimAuto = nullptr, *pol = nullptr, *fader = nullptr, *mute = nullptr,
                       *strength = nullptr;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gain;
    double sr = 48000.0, activeHold = 0.0;
    std::atomic<bool> resetRequested { false };
    juce::uint32 seenAnalyzeSerial = 0;
    bool lastTrimAuto = false;
    double holdTimerMs[2] {};

    juce::SpinLock trackLock;
    juce::String pendingTrackName;
    juce::uint32 pendingTrackColour = 0;
    bool trackDirty = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SateliteProcessor)
};
