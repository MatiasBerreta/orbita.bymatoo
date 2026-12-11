#include "PluginEditor.h"

using namespace satelite;
using namespace satk::ui;
namespace C = satk::ui::Colours;

namespace
{
juce::String fmtDb (double v) { return v <= -47.95 ? juce::String ("-inf") : (v > 0 ? "+" : "") + juce::String (v, 1) + " dB"; }
juce::String fmtLufs (float v) { return v <= -69.9f ? juce::String ("--") : juce::String (v, 1); }

juce::Colour levelColour (float db)
{
    if (db > -0.5f) return C::danger;
    if (db > -6.0f) return C::warn;
    return C::good;
}
} // namespace

//==============================================================================
namespace satelite::ui
{
void SatLnf::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                               juce::Slider::SliderStyle style, juce::Slider& s)
{
    using namespace juce;
    auto r = Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
    const bool vertical = style == Slider::LinearVertical;
    const float zero = vertical ? (float) s.getPositionOfValue (0.0) : (float) s.getPositionOfValue (0.0);

    if (vertical)
    {
        auto track = r.withSizeKeepingCentre (4.0f, r.getHeight());
        g.setColour (C::stroke);
        g.fillRoundedRectangle (track, 2.0f);
        g.setColour (s.isEnabled() ? C::accent : C::textDim);
        g.fillRoundedRectangle (track.withTop (pos).withBottom (r.getBottom()), 2.0f);
        g.setColour (C::textDim.withAlpha (0.6f));
        g.drawHorizontalLine ((int) zero, r.getCentreX() - 14.0f, r.getCentreX() + 14.0f);
        auto cap = Rectangle<float> (r.getCentreX() - 16.0f, pos - 9.0f, 32.0f, 18.0f);
        g.setColour (C::panelHi.brighter (0.15f));
        g.fillRoundedRectangle (cap, 4.0f);
        g.setColour (C::text);
        g.fillRect (cap.withSizeKeepingCentre (22.0f, 2.0f));
        g.setColour (C::stroke.brighter (0.3f));
        g.drawRoundedRectangle (cap, 4.0f, 1.0f);
    }
    else
    {
        auto track = r.withSizeKeepingCentre (r.getWidth(), 4.0f);
        g.setColour (C::stroke);
        g.fillRoundedRectangle (track, 2.0f);
        g.setColour (s.isEnabled() ? C::accent.withAlpha (0.85f) : C::textDim);
        g.fillRoundedRectangle (track.withRight (pos), 2.0f);
        g.setColour (C::textDim.withAlpha (0.7f));
        g.drawVerticalLine ((int) zero, r.getCentreY() - 7.0f, r.getCentreY() + 7.0f);
        g.setColour (C::text);
        g.fillRoundedRectangle (Rectangle<float> (pos - 4.0f, r.getCentreY() - 7.0f, 8.0f, 14.0f), 2.5f);
    }
}

//==============================================================================
float StereoMeter::dbToY (float db, juce::Rectangle<float> r)
{
    const float p = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);   // -60 .. +6 dB
    return r.getBottom() - p * r.getHeight();
}

void StereoMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    auto top = r.removeFromTop (12.0f);
    g.setColour (proc.outClip.load() > 0.5f ? C::danger : C::panelHi);
    g.fillRoundedRectangle (top.reduced (2.0f, 1.0f), 3.0f);

    r.removeFromTop (4.0f);
    const float bw = (r.getWidth() - 4.0f) / 2.0f;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto bar = juce::Rectangle<float> (r.getX() + ch * (bw + 4.0f), r.getY(), bw, r.getHeight());
        g.setColour (C::bg);
        g.fillRoundedRectangle (bar, 2.0f);
        const float db = proc.outMeterDb[(size_t) ch].load();
        const float y = dbToY (db, bar);
        juce::ColourGradient grad (C::danger, bar.getX(), dbToY (0.0f, bar), C::good, bar.getX(), dbToY (-30.0f, bar), false);
        grad.addColour (0.25, C::warn);
        g.setGradientFill (grad);
        g.fillRect (bar.withTop (y));
        const float hold = proc.outPeakHoldDb[(size_t) ch].load();
        if (hold > -60.0f)
        {
            g.setColour (levelColour (hold));
            g.fillRect (bar.getX(), dbToY (hold, bar) - 1.0f, bar.getWidth(), 2.0f);
        }
    }
    g.setColour (C::bg.withAlpha (0.7f));
    for (float d : { 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -36.0f, -48.0f })
        g.fillRect (r.getX(), dbToY (d, r), r.getWidth(), 1.0f);
}

//==============================================================================
NetRow::NetRow (SateliteProcessor& p, int s) : slot (s), proc (p)
{
    fader.setSliderStyle (juce::Slider::LinearHorizontal);
    fader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    fader.setRange (-48.0, 12.0, 0.1);
    fader.setSkewFactor (1.3);
    fader.setDoubleClickReturnValue (true, 0.0);
    fader.onValueChange = [this] { if (fader.isMouseButtonDown()) proc.setFaderOf (slot, (float) fader.getValue()); repaint(); };
    fader.onDragEnd = [this] { proc.setFaderOf (slot, (float) fader.getValue()); };
    addAndMakeVisible (fader);
    muteBtn.setClickingTogglesState (true);
    muteBtn.onClick = [this] { proc.setMuteOf (slot, muteBtn.getToggleState()); };
    addAndMakeVisible (muteBtn);
    refresh();
}

void NetRow::refresh()
{
    auto& s = proc.network->slot (slot);
    meterDb = s.meterDb;
    lufs = s.activeLufs;
    name = s.name;
    colour = juce::Colour (s.colour.load());
    const int t = juce::jlimit (0, kNumTypes - 1, s.type.load());
    sub = juce::String (kLevels[(size_t) juce::jlimit (0, 1, s.level.load())]) + " · " + kTypes[(size_t) t].name;
    if (s.level.load() == kCanal && s.group.load() != kNinguno)
        sub << " · " << kGroups[(size_t) juce::jlimit (0, kNumGroups - 1, s.group.load())];
    if (! fader.isMouseButtonDown())
        fader.setValue (s.faderDb.load(), juce::dontSendNotification);
    muteBtn.setToggleState (s.muted.load(), juce::dontSendNotification);
    repaint();
}

void NetRow::resized()
{
    auto r = getLocalBounds().reduced (8, 6);
    muteBtn.setBounds (r.removeFromRight (30).withSizeKeepingCentre (30, 24));
    r.removeFromRight (72);   // valor del fader
    fader.setBounds (r.removeFromRight (juce::jmax (120, r.getWidth() / 3)));
}

void NetRow::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 2.0f);
    const bool mine = slot == proc.getSlot();
    g.setColour (mine ? C::panelHi.brighter (0.05f) : C::panelHi);
    g.fillRoundedRectangle (r, 7.0f);
    if (mine)
    {
        g.setColour (C::accent.withAlpha (0.6f));
        g.drawRoundedRectangle (r.reduced (0.5f), 7.0f, 1.0f);
    }
    g.setColour (colour);
    g.fillRoundedRectangle (r.removeFromLeft (5.0f).reduced (0.0f, 6.0f), 2.0f);

    auto txt = r.reduced (10.0f, 4.0f);
    const float fx = (float) fader.getX();
    auto textCol = txt.withRight (fx - 120.0f);
    g.setColour (C::text);
    g.setFont (font (13.0f));
    g.drawText (name, textCol.removeFromTop (txt.getHeight() * 0.55f), juce::Justification::bottomLeft, true);
    g.setColour (C::textDim);
    g.setFont (font (10.5f, false));
    g.drawText (sub, textCol, juce::Justification::topLeft, true);

    // medidor + loudness activo
    auto m = juce::Rectangle<float> (fx - 112.0f, txt.getCentreY() - 3.0f, 70.0f, 6.0f);
    g.setColour (C::bg);
    g.fillRoundedRectangle (m, 2.0f);
    const float p = juce::jlimit (0.0f, 1.0f, (meterDb + 60.0f) / 66.0f);
    g.setColour (levelColour (meterDb));
    g.fillRoundedRectangle (m.withWidth (m.getWidth() * p), 2.0f);
    g.setColour (C::textDim);
    g.setFont (font (10.0f, false));
    g.drawText (fmtLufs (lufs), juce::Rectangle<float> (fx - 40.0f, txt.getY(), 36.0f, txt.getHeight()), juce::Justification::centredRight);

    g.setColour (C::text);
    g.setFont (font (12.0f));
    g.drawText (fmtDb (fader.getValue()), juce::Rectangle<float> ((float) fader.getRight() + 4.0f, txt.getY(), 68.0f, txt.getHeight()),
                juce::Justification::centred);
}
} // namespace satelite::ui

//==============================================================================
SateliteEditor::SateliteEditor (SateliteProcessor& p)
    : AudioProcessorEditor (p), proc (p),
      strengthKnob (p.apvts, "bal_strength", "FUERZA", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      trimKnob (p.apvts, "trim", "TRIM", [] (double v) { return fmtDb (v); }),
      trimAutoBtn (p.apvts, "trim_auto", "GAIN STAGING AUTO"),
      polBtn (p.apvts, "pol", "POLARIDAD O/"),
      meter (p),
      muteBtn (p.apvts, "mute", "MUTE")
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

    for (auto* t : { "RED", "ENTRADA" })
    {
        auto* b = tabs.add (new juce::TextButton (t));
        const int idx = tabs.size() - 1;
        b->setRadioGroupId (1001);
        b->setClickingTogglesState (true);
        b->onClick = [this, idx] { showTab (idx); };
        addAndMakeVisible (b);
    }

    netView.setViewedComponent (&netList, false);
    netView.setScrollBarsShown (true, false);
    netView.setScrollBarThickness (8);
    addChildComponent (netView);
    balanceBtn.onClick = [this] { proc.balanceNow(); };
    undoBtn.onClick = [this]
    {
        const auto l = proc.undoLast();
        proc.lastMessage = l.isEmpty() ? juce::String ("Nada para deshacer") : "Deshecho: " + l;
    };
    for (juce::Component* c : { (juce::Component*) &balanceBtn, (juce::Component*) &undoBtn, (juce::Component*) &strengthKnob })
        addChildComponent (c);

    for (juce::Component* c : { (juce::Component*) &trimKnob, (juce::Component*) &trimAutoBtn, (juce::Component*) &polBtn })
        addChildComponent (c);

    faderSlider.setSliderStyle (juce::Slider::LinearVertical);
    faderSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    faderAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "fader", faderSlider);
    faderSlider.setDoubleClickReturnValue (true, 0.0);
    addAndMakeVisible (faderSlider);
    addAndMakeVisible (meter);
    addAndMakeVisible (muteBtn);

    setSize (1000, 620);
    refreshIdentity();
    rebuildRows();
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
    currentTab = t;
    for (int i = 0; i < tabs.size(); ++i)
        tabs[i]->setToggleState (i == t, juce::dontSendNotification);
    const bool red = t == 0, in = t == 1;
    for (juce::Component* c : { (juce::Component*) &netView, (juce::Component*) &balanceBtn, (juce::Component*) &undoBtn,
                                (juce::Component*) &strengthKnob })
        c->setVisible (red);
    for (juce::Component* c : { (juce::Component*) &trimKnob, (juce::Component*) &trimAutoBtn, (juce::Component*) &polBtn })
        c->setVisible (in);
    resized();
    repaint();
}

void SateliteEditor::rebuildRows()
{
    // buses y canales sueltos primero, después los canales de cada grupo
    auto used = proc.network->usedSlots();
    std::stable_sort (used.begin(), used.end(), [this] (int a, int b)
    {
        auto key = [this] (int s)
        {
            auto& sl = proc.network->slot (s);
            const int set = sl.type.load() == kMixBus ? 99 : (sl.level.load() == kBus || sl.group.load() == kNinguno ? 0 : sl.group.load());
            return set * 100 + sl.type.load();
        };
        return key (a) < key (b);
    });

    std::vector<std::pair<int, juce::uint32>> keys;
    for (int s : used) keys.push_back ({ s, (juce::uint32) (proc.network->slot (s).serial.load() * 1000u
                                                            + (juce::uint32) proc.network->slot (s).type.load() * 10u
                                                            + (juce::uint32) proc.network->slot (s).group.load()) });
    if (keys == rowKeys) return;
    rowKeys = keys;

    rows.clear();
    for (int s : used)
        netList.addAndMakeVisible (rows.add (new satelite::ui::NetRow (proc, s)));
    resized();
}

void SateliteEditor::timerCallback()
{
    rebuildRows();
    for (auto* r : rows) r->refresh();
    if (! nameEd.hasKeyboardFocus (true) && nameEd.getText() != proc.getInstanceName())
        refreshIdentity();
    if (typeBox.getSelectedId() != proc.getType() + 1) refreshIdentity();
    meter.repaint();

    juce::String s;
    if (proc.analyzeState.load() == SateliteProcessor::kMeasuring)
        s = "Analizando todas las instancias: " + juce::String (juce::roundToInt (proc.analyzeProgress.load() * 100.0f))
            + " %  ·  reproduci la parte mas completa del tema";
    else if (proc.trimAutoState.load() == 1)
        s = "Gain staging: midiendo la entrada (" + juce::String (proc.activeSeconds.load(), 0) + " / 6 s con senal)";
    else
        s = proc.lastMessage;
    if (proc.getSlot() < 0) s = "Red llena (64 instancias): esta instancia funciona sola";
    if (s != status) { status = s; repaint (statusArea); }
    analyzeBtn.setToggleState (proc.analyzeState.load() == SateliteProcessor::kMeasuring, juce::dontSendNotification);

    if (currentTab == 1) repaint (inputArea);
    repaint (stripArea.withHeight (60));
}

void SateliteEditor::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto header = r.removeFromTop (44);
    header.removeFromLeft (190);   // logo
    analyzeBtn.setBounds (header.removeFromRight (150).reduced (0, 4));
    header.removeFromRight (10);
    nameEd.setBounds (header.removeFromLeft (200).reduced (0, 6));
    header.removeFromLeft (10);
    const int w = (header.getWidth() - 20) / 3;
    levelBox.setBounds (header.removeFromLeft (w - 40).reduced (0, 7));
    header.removeFromLeft (10);
    typeBox.setBounds (header.removeFromLeft (w + 10).reduced (0, 7));
    header.removeFromLeft (10);
    groupBox.setBounds (header.reduced (0, 7));

    r.removeFromTop (10);
    statusArea = r.removeFromBottom (24);
    r.removeFromBottom (8);

    stripArea = r.removeFromRight (170);
    r.removeFromRight (12);
    {
        auto s = stripArea.reduced (12, 12);
        s.removeFromTop (60);   // números
        muteBtn.setBounds (s.removeFromBottom (30));
        s.removeFromBottom (8);
        meter.setBounds (s.removeFromRight (40));
        s.removeFromRight (8);
        faderSlider.setBounds (s);
    }

    bodyArea = r;
    auto tabBar = r.removeFromTop (32);
    for (auto* t : tabs) { t->setBounds (tabBar.removeFromLeft (110).reduced (0, 2)); tabBar.removeFromLeft (6); }
    r.removeFromTop (8);

    // RED
    netArea = r;
    {
        auto n = r;
        netFooter = n.removeFromBottom (86);
        netView.setBounds (n.reduced (4));
        auto f = netFooter.reduced (12, 10);
        strengthKnob.setBounds (f.removeFromLeft (70));
        f.removeFromLeft (12);
        balanceBtn.setBounds (f.removeFromLeft (200).withSizeKeepingCentre (200, 36));
        f.removeFromLeft (10);
        undoBtn.setBounds (f.removeFromLeft (120).withSizeKeepingCentre (120, 36));
        const int rowH = 46;
        netList.setSize (netView.getWidth() - 10, juce::jmax (rowH, rows.size() * rowH));
        for (int i = 0; i < rows.size(); ++i)
            rows[i]->setBounds (0, i * rowH, netList.getWidth(), rowH);
    }

    // ENTRADA
    inputArea = r;
    {
        auto a = r.reduced (20, 40);
        auto k = a.removeFromLeft (120);
        trimKnob.setBounds (k.removeFromTop (120));
        a.removeFromLeft (20);
        auto b = a.removeFromLeft (200);
        trimAutoBtn.setBounds (b.removeFromTop (36));
        b.removeFromTop (10);
        polBtn.setBounds (b.removeFromTop (36));
    }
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

    // tira del canal
    panel (g, stripArea.toFloat(), "SALIDA");
    {
        auto s = stripArea.reduced (14, 28).removeFromTop (40);
        const float f = proc.getParam ("fader");
        g.setColour (C::text);
        g.setFont (font (18.0f));
        g.drawText (fmtDb (f), s.removeFromTop (22), juce::Justification::centredLeft);
        g.setColour (C::textDim);
        g.setFont (font (10.5f, false));
        const float st = proc.outLoudness.shortTerm.load();
        g.drawText ("Corto plazo " + fmtLufs (st) + " LUFS", s, juce::Justification::centredLeft);
    }

    if (currentTab == 0)
    {
        panel (g, netArea.toFloat());
        g.setColour (C::grid);
        g.drawHorizontalLine (netFooter.getY(), (float) netFooter.getX() + 10.0f, (float) netFooter.getRight() - 10.0f);
        g.setColour (C::textDim);
        g.setFont (font (10.5f, false));
        g.drawFittedText ("Controla el volumen de cualquier canal o bus desde aca. El balance respeta tu mezcla segun la fuerza y se deshace con un clic.",
                          netFooter.reduced (12, 10).withTrimmedLeft (420), juce::Justification::centredLeft, 3);
        if (rows.isEmpty())
        {
            g.drawText ("Sin instancias en la Red", netArea, juce::Justification::centred);
        }
    }
    else if (currentTab == 1)
    {
        panel (g, inputArea.toFloat(), "ENTRADA Y GAIN STAGING");
        auto info = inputArea.reduced (20, 40).withTrimmedLeft (360);
        g.setFont (font (12.0f, false));
        auto line = [&] (const juce::String& k, const juce::String& v)
        {
            auto row = info.removeFromTop (24);
            g.setColour (C::textDim);
            g.drawText (k, row.removeFromLeft (180), juce::Justification::centredLeft);
            g.setColour (C::text);
            g.drawText (v, row, juce::Justification::centredLeft);
        };
        line ("Loudness activo de entrada", fmtLufs (proc.inLoudness.integrated.load()) + " LUFS");
        line ("Pico de entrada", juce::String (satk::gainToDb (proc.inPeakMax.load()), 1) + " dBFS");
        line ("Segundos con senal", juce::String (proc.activeSeconds.load(), 1) + " s");
        line ("Objetivo", "-18 LUFS activos, pico <= -6 dBFS");
        info.removeFromTop (12);
        g.setColour (C::textDim);
        g.drawFittedText ("El gain staging ajusta el TRIM y compensa el fader: el nivel que sale no cambia, pero todo lo que procesa "
                          "el plugin trabaja en su punto justo.", info.removeFromTop (60), juce::Justification::topLeft, 3);
    }

    g.setColour (C::textDim);
    g.setFont (font (11.0f, false));
    g.drawText (status, statusArea, juce::Justification::centredLeft);
    g.drawText ("Red: " + juce::String ((int) proc.network->usedSlots().size()) + " instancias  ·  latencia 0",
                statusArea, juce::Justification::centredRight);
}
