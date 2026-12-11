#include "PluginEditor.h"

using namespace satelite;
using namespace satelite::ui;

SateliteEditor::SateliteEditor (SateliteProcessor& p)
    : AudioProcessorEditor (p), proc (p), meter (p), muteBtn (p.apvts, "mute", "MUTE")
{
    setLookAndFeel (&lnf);

    nameEd.setFont (font (16.0f));
    nameEd.setJustification (juce::Justification::centredLeft);
    nameEd.setColour (juce::TextEditor::backgroundColourId, C::panelHi);
    nameEd.setColour (juce::TextEditor::textColourId, C::text);
    nameEd.setColour (juce::TextEditor::outlineColourId, C::stroke);
    nameEd.setColour (juce::TextEditor::focusedOutlineColourId, C::accent);
    nameEd.onReturnKey = nameEd.onFocusLost = [this] { proc.setInstanceName (nameEd.getText(), true); refreshIdentity(); };
    addAndMakeVisible (nameEd);

    for (int i = 0; i < 2; ++i) levelBox.addItem (kLevels[(size_t) i], i + 1);
    for (int i = 0; i < kNumTypes; ++i) typeBox.addItem (kTypes[(size_t) i].name, i + 1);
    for (int i = 0; i < kNumGroups; ++i) groupBox.addItem (kGroups[(size_t) i], i + 1);
    levelBox.onChange = [this] { proc.setLevel (levelBox.getSelectedId() - 1); refreshIdentity(); };
    typeBox.onChange = [this] { proc.setType (typeBox.getSelectedId() - 1); refreshIdentity(); };
    groupBox.onChange = [this] { proc.setGroup (groupBox.getSelectedId() - 1); };
    for (auto* b : { &levelBox, &typeBox, &groupBox }) addAndMakeVisible (b);

    analyzeBtn.onClick = [this] { proc.startAnalyze(); };
    addAndMakeVisible (analyzeBtn);
    peakBtn.setTooltip (juce::String::fromUTF8 ("Ajustar picos a -6: mueve todos los canales la misma cantidad para que el pico del master quede en -6 dBFS"));
    peakBtn.onClick = [this] { proc.requestPeakAdjust (juce::String::fromUTF8 ("bot\xc3\xb3n")); };
    addAndMakeVisible (peakBtn);

    auto addPage = [this] (const char* title, Page* page)
    {
        pages.add (page);
        addChildComponent (page);
        auto* b = tabs.add (new juce::TextButton (title));
        const int idx = tabs.size() - 1;
        b->setRadioGroupId (1001);
        b->setClickingTogglesState (true);
        b->onClick = [this, idx] { showTab (idx); };
        addAndMakeVisible (b);
    };
    addPage ("RED", new RedPage (proc));
    addPage ("ENTRADA", new InputPage (proc));
    addPage ("LIMPIEZA", new CleanPage (proc));
    addPage ("EQ", new EqPage (proc));
    addPage ("DINAMICA", new DynPage (proc));
    addPage ("COLOR", new ColorPage (proc));
    addPage ("ESTEREO", new StereoPage (proc));
    addPage ("ESPACIO", new SpacePage (proc));
    addPage ("GRAVES", new LowPage (proc));
    addPage ("MEZCLA", new MixPage (proc));
    addPage ("COPILOTO", new CopilotoPage (proc));

    faderSlider.setSliderStyle (juce::Slider::LinearVertical);
    faderSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    faderAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "fader", faderSlider);
    faderSlider.setDoubleClickReturnValue (true, 0.0);
    addAndMakeVisible (faderSlider);
    addAndMakeVisible (meter);
    addAndMakeVisible (muteBtn);

    setSize (1000, 620);
    refreshIdentity();
    showTab (0);
    startTimerHz (30);
}

SateliteEditor::~SateliteEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void SateliteEditor::refreshIdentity()
{
    if (! nameEd.hasKeyboardFocus (true))
        nameEd.setText (proc.getInstanceName(), false);
    levelBox.setSelectedId (proc.getLevel() + 1, juce::dontSendNotification);
    typeBox.setSelectedId (proc.getType() + 1, juce::dontSendNotification);
    groupBox.setSelectedId (proc.getGroup() + 1, juce::dontSendNotification);
    groupBox.setEnabled (proc.getLevel() == kCanal);
}

void SateliteEditor::showTab (int t)
{
    currentTab = juce::jlimit (0, pages.size() - 1, t);
    for (int i = 0; i < tabs.size(); ++i)
    {
        tabs[i]->setToggleState (i == currentTab, juce::dontSendNotification);
        pages[i]->setVisible (i == currentTab);
    }
    pages[currentTab]->refresh();
}

void SateliteEditor::timerCallback()
{
    pages[currentTab]->refresh();
    if (! nameEd.hasKeyboardFocus (true) && nameEd.getText() != proc.getInstanceName())
        refreshIdentity();
    if (typeBox.getSelectedId() != proc.getType() + 1) refreshIdentity();
    meter.repaint();

    juce::String s;
    if (proc.analyzeState.load() == SateliteProcessor::kMeasuring)
        s = "Analizando todas las instancias: " + juce::String (juce::roundToInt (proc.analyzeProgress.load() * 100.0f))
            + " %  -  reproduci la parte mas completa del tema";
    else if (proc.trimAutoState.load() == 1)
        s = "Gain staging: midiendo la entrada (" + juce::String (proc.activeSeconds.load(), 0) + " / 6 s con senal)";
    else
        s = proc.lastMessage;
    if (proc.getSlot() < 0) s = "Red llena (64 instancias): esta instancia funciona sola";
    if (s != status) { status = s; repaint (statusArea); }
    const auto m = proc.masterStatus();
    if (m != masterText) { masterText = m; repaint (masterArea); }
    peakBtn.setToggleState (proc.network->peakBusy.load() != 0, juce::dontSendNotification);
    analyzeBtn.setToggleState (proc.analyzeState.load() == SateliteProcessor::kMeasuring, juce::dontSendNotification);
    repaint (stripArea.withHeight (70));
}

void SateliteEditor::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto header = r.removeFromTop (44);
    header.removeFromLeft (190);   // logo
    analyzeBtn.setBounds (header.removeFromRight (130).reduced (0, 4));
    header.removeFromRight (8);
    peakBtn.setBounds (header.removeFromRight (120).reduced (0, 4));
    header.removeFromRight (10);
    nameEd.setBounds (header.removeFromLeft (180).reduced (0, 6));
    header.removeFromLeft (10);
    const int w = (header.getWidth() - 20) / 3;
    levelBox.setBounds (header.removeFromLeft (w - 40).reduced (0, 7));
    header.removeFromLeft (10);
    typeBox.setBounds (header.removeFromLeft (w + 10).reduced (0, 7));
    header.removeFromLeft (10);
    groupBox.setBounds (header.reduced (0, 7));

    r.removeFromTop (10);
    statusArea = r.removeFromBottom (24);
    masterArea = r.removeFromBottom (20);
    r.removeFromBottom (6);

    stripArea = r.removeFromRight (170);
    r.removeFromRight (12);
    {
        auto s = stripArea.reduced (12, 12);
        s.removeFromTop (60);
        muteBtn.setBounds (s.removeFromBottom (30));
        s.removeFromBottom (8);
        meter.setBounds (s.removeFromRight (40));
        s.removeFromRight (8);
        faderSlider.setBounds (s);
    }

    auto tabBar = r.removeFromTop (32);
    const int tw = juce::jmin (110, (tabBar.getWidth() - 6 * tabs.size()) / juce::jmax (1, tabs.size()));
    for (auto* t : tabs) { t->setBounds (tabBar.removeFromLeft (tw).reduced (0, 2)); tabBar.removeFromLeft (6); }
    r.removeFromTop (8);
    for (auto* pg : pages) pg->setBounds (r);
}

void SateliteEditor::paint (juce::Graphics& g)
{
    g.fillAll (C::bg);
    auto r = getLocalBounds().reduced (14);
    auto header = r.removeFromTop (44);
    g.setColour (C::text);
    g.setFont (font (22.0f, true, 0.08f));
    g.drawText ("SATELITE", header.removeFromLeft (118), juce::Justification::centredLeft);
    g.setColour (C::accent);
    g.setFont (font (11.0f, true, 0.1f));
    g.drawText (".BYMATOO", header.removeFromLeft (70), juce::Justification::centredLeft);

    panel (g, stripArea.toFloat(), "SALIDA");
    {
        auto s = stripArea.reduced (14, 28).removeFromTop (40);
        g.setColour (C::text);
        g.setFont (font (18.0f));
        g.drawText (fmtDb (proc.getParam ("fader")), s.removeFromTop (22), juce::Justification::centredLeft);
        g.setColour (C::textDim);
        g.setFont (font (10.5f, false));
        g.drawText ("Corto plazo " + fmtLufs (proc.outLoudness.shortTerm.load()) + " LUFS", s, juce::Justification::centredLeft);
    }

    if (masterText.isNotEmpty())
    {
        g.setColour (masterText.contains ("en -6") ? C::text : C::accent);
        g.setFont (font (11.5f, true));
        g.drawText (masterText, masterArea, juce::Justification::centredLeft);
    }
    g.setColour (C::textDim);
    g.setFont (font (11.0f, false));
    g.drawText (status, statusArea, juce::Justification::centredLeft);
    g.drawText ("ID " + proc.getUidText() + "  -  Red: " + juce::String ((int) proc.network->usedSlots().size()) + " instancias  -  latencia "
                    + juce::String (proc.getLatencySamples()),
                statusArea, juce::Justification::centredRight);
}
