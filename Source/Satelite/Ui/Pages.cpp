#include "Pages.h"

namespace satelite::ui
{
namespace
{
std::function<juce::String (double)> hz() { return [] (double v) { return fmtHz (v); }; }
std::function<juce::String (double)> ms() { return [] (double v) { return juce::String (v, v < 10 ? 1 : 0) + " ms"; }; }
std::function<juce::String (double)> dbf() { return [] (double v) { return juce::String (v, 1) + " dB"; }; }

void sectionTitle (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& t)
{
    g.setColour (C::textDim);
    g.setFont (font (10.5f, true, 0.12f));
    g.drawText (t, r.removeFromTop (14), juce::Justification::centredLeft);
}
} // namespace

//==============================================================================
RedPage::RedPage (SateliteProcessor& p)
    : proc (p), strengthKnob (p.apvts, "bal_strength", "FUERZA", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; })
{
    view.setViewedComponent (&list, false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (8);
    addAndMakeVisible (view);
    balanceBtn.onClick = [this] { proc.balanceNow(); };
    undoBtn.onClick = [this]
    {
        const auto l = proc.undoLast();
        proc.lastMessage = l.isEmpty() ? juce::String ("Nada para deshacer") : "Deshecho: " + l;
    };
    addAndMakeVisible (balanceBtn);
    addAndMakeVisible (undoBtn);
    addAndMakeVisible (strengthKnob);
    rebuildRows();
}

void RedPage::rebuildRows()
{
    auto used = proc.network->usedSlots();
    auto key = [this] (int s)
    {
        auto& sl = proc.network->slot (s);
        const int set = sl.type.load() == kMixBus ? 99 : (sl.level.load() == kBus || sl.group.load() == kNinguno ? 0 : sl.group.load());
        return set * 100 + sl.type.load();
    };
    std::stable_sort (used.begin(), used.end(), [&] (int a, int b) { return key (a) < key (b); });

    std::vector<std::pair<int, juce::uint32>> keys;
    for (int s : used)
        keys.push_back ({ s, proc.network->slot (s).serial.load() * 10000u + (juce::uint32) key (s) });
    if (keys == rowKeys) return;
    rowKeys = keys;

    rows.clear();
    for (int s : used)
        list.addAndMakeVisible (rows.add (new NetRow (proc, s)));
    resized();
}

void RedPage::refresh()
{
    rebuildRows();
    for (auto* r : rows) r->refresh();
}

void RedPage::resized()
{
    auto r = getLocalBounds();
    footer = r.removeFromBottom (86);
    view.setBounds (r.reduced (4));
    auto f = footer.reduced (12, 10);
    strengthKnob.setBounds (f.removeFromLeft (70));
    f.removeFromLeft (12);
    balanceBtn.setBounds (f.removeFromLeft (200).withSizeKeepingCentre (200, 36));
    f.removeFromLeft (10);
    undoBtn.setBounds (f.removeFromLeft (120).withSizeKeepingCentre (120, 36));
    const int rowH = 46;
    list.setSize (juce::jmax (100, view.getWidth() - 10), juce::jmax (rowH, rows.size() * rowH));
    for (int i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, i * rowH, list.getWidth(), rowH);
}

void RedPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat());
    g.setColour (C::grid);
    g.drawHorizontalLine (footer.getY(), (float) footer.getX() + 10.0f, (float) footer.getRight() - 10.0f);
    g.setColour (C::textDim);
    g.setFont (font (10.5f, false));
    g.drawFittedText ("Controla el volumen de cualquier canal o bus desde aca. El balance respeta tu mezcla segun la fuerza "
                      "y se deshace con un clic.", footer.reduced (12, 10).withTrimmedLeft (420), juce::Justification::centredLeft, 3);
    if (rows.isEmpty())
        g.drawText ("Sin instancias en la Red", getLocalBounds(), juce::Justification::centred);
}

//==============================================================================
InputPage::InputPage (SateliteProcessor& p)
    : proc (p), trimKnob (p.apvts, "trim", "TRIM", [] (double v) { return fmtDb (v); }),
      autoBtn (p.apvts, "trim_auto", "GAIN STAGING AUTO"), polBtn (p.apvts, "pol", "POLARIDAD O/")
{
    addAndMakeVisible (trimKnob);
    addAndMakeVisible (autoBtn);
    addAndMakeVisible (polBtn);
}

void InputPage::resized()
{
    auto a = getLocalBounds().reduced (20, 40);
    trimKnob.setBounds (a.removeFromLeft (120).removeFromTop (120));
    a.removeFromLeft (20);
    auto b = a.removeFromLeft (200);
    autoBtn.setBounds (b.removeFromTop (36));
    b.removeFromTop (10);
    polBtn.setBounds (b.removeFromTop (36));
}

void InputPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "ENTRADA Y GAIN STAGING");
    auto info = getLocalBounds().reduced (20, 40).withTrimmedLeft (360);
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

//==============================================================================
CleanPage::CleanPage (SateliteProcessor& p)
    : proc (p), spectrum (p),
      hpfOn (p.apvts, "hpf_on", "HIGH-PASS"), lpfOn (p.apvts, "lpf_on", "LOW-PASS"), gateOn (p.apvts, "gate_on", "GATE"),
      hpfFreq (p.apvts, "hpf_freq", "FREC", hz()), lpfFreq (p.apvts, "lpf_freq", "FREC", hz()),
      gThr (p.apvts, "gate_thr", "UMBRAL", dbf()), gRatio (p.apvts, "gate_ratio", "RATIO", [] (double v) { return v >= 19.9 ? juce::String ("GATE") : juce::String (v, 1) + ":1"; }),
      gRange (p.apvts, "gate_range", "RANGO", dbf()), gAtt (p.apvts, "gate_att", "ATAQUE", ms()),
      gHold (p.apvts, "gate_hold", "HOLD", ms()), gRel (p.apvts, "gate_rel", "RELEASE", ms()),
      hpfSlope (p.apvts, "hpf_slope"), lpfSlope (p.apvts, "lpf_slope")
{
    spectrum.response = [this] (double f) { return proc.clean.magnitude (f); };
    spectrum.overlay = [this] (juce::Graphics& g, SpectrumView& v)
    {
        if (proc.getParam ("gate_on") < 0.5f) return;
        const float red = proc.clean.gate.reductionDb.load();
        g.setColour (C::warn);
        g.setFont (font (11.0f));
        g.drawText ("GATE " + juce::String (red, 1) + " dB", v.getLocalBounds().reduced (10, 8), juce::Justification::topRight);
    };
    addAndMakeVisible (spectrum);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &hpfOn, &lpfOn, &gateOn, &hpfFreq, &lpfFreq, &gThr, &gRatio, &gRange,
                                                                       &gAtt, &gHold, &gRel, &hpfSlope, &lpfSlope, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoClean, "Auto limpieza: " + proc.getInstanceName()); };
}

void CleanPage::refresh() { spectrum.repaint(); }

void CleanPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    spectrum.setBounds (r.removeFromTop (r.getHeight() - 150));
    r.removeFromTop (10);

    filtArea = r.removeFromLeft (310);
    auto f = filtArea;
    f.removeFromTop (18);
    auto colH = f.removeFromLeft (150), colL = f;
    hpfOn.setBounds (colH.removeFromTop (26).reduced (0, 0).withWidth (140));
    colH.removeFromTop (4);
    hpfSlope.setBounds (colH.removeFromBottom (24).withWidth (140));
    hpfFreq.setBounds (colH.withWidth (140));
    lpfOn.setBounds (colL.removeFromTop (26).withWidth (140));
    colL.removeFromTop (4);
    lpfSlope.setBounds (colL.removeFromBottom (24).withWidth (140));
    lpfFreq.setBounds (colL.withWidth (140));

    r.removeFromLeft (16);
    gateArea = r;
    auto gr = r;
    gr.removeFromTop (18);
    gateOn.setBounds (gr.removeFromTop (26).withWidth (110));
    gr.removeFromTop (4);
    KnobRow::layout (gr, { &gThr, &gRatio, &gRange, &gAtt, &gHold, &gRel }, juce::jmin (78, (gr.getWidth() - 30) / 6));
}

void CleanPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "LIMPIEZA - FILTROS Y GATE");
    sectionTitle (g, filtArea, "FILTROS");
    sectionTitle (g, gateArea, "GATE / EXPANSOR");
}
} // namespace satelite::ui
