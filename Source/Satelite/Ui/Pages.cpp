#include "Pages.h"
#include "../Dsp/Key.h"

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
    askBox.setTextToShowWhenEmpty ("Pedido: bajale un poco al hat, subi el lead en el drop...", C::textDim);
    askBox.setFont (font (13.0f, false));
    askBox.setColour (juce::TextEditor::backgroundColourId, C::bg);
    askBox.setColour (juce::TextEditor::textColourId, C::text);
    askBox.setColour (juce::TextEditor::outlineColourId, C::grid);
    askBox.onReturnKey = [this] { ask(); };
    askBtn.onClick = [this] { ask(); };
    addAndMakeVisible (askBox);
    addAndMakeVisible (askBtn);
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

void RedPage::ask()
{
    const auto text = askBox.getText().trim();
    if (text.isEmpty()) return;
    askReply = proc.runCommand (text);
    askBox.clear();
    rebuildRows();
    repaint();
}

void RedPage::resized()
{
    auto r = getLocalBounds();
    footer = r.removeFromBottom (86);
    askArea = r.removeFromBottom (58).reduced (12, 6);
    {
        auto a = askArea.removeFromTop (26);
        askBtn.setBounds (a.removeFromRight (90));
        a.removeFromRight (8);
        askBox.setBounds (a);
    }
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
    g.setColour (askReply.startsWith ("No ") ? C::warn : C::accent);
    g.setFont (font (11.0f));
    g.drawFittedText (askReply.isEmpty() ? juce::String ("Pedile cambios en castellano: \"baja un poco el hat\", \"subi el lead en el drop\", \"mutea las voces\".")
                                         : askReply, askArea.withTrimmedTop (2), juce::Justification::centredLeft, 2);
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
//==============================================================================
EqPage::EqPage (SateliteProcessor& p)
    : proc (p), spectrum (p),
      eqOn (p.apvts, "eq_on", "EQ"), unmaskOn (p.apvts, "unmask_on", "ANTI-CHOQUE"), resOn (p.apvts, "res_on", "RESONANCIAS"),
      unmaskAmt (p.apvts, "unmask_amt", "CORTE MAX", dbf()), resDepth (p.apvts, "res_depth", "PROFUND.", dbf()),
      resSens (p.apvts, "res_sens", "SENSIB.", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      resLo (p.apvts, "res_lo", "DESDE", hz()), resHi (p.apvts, "res_hi", "HASTA", hz())
{
    spectrum.response = [this] (double f) { return proc.eq.magnitude (f) * proc.clean.magnitude (f); };
    addAndMakeVisible (spectrum);
    addAndMakeVisible (handles);
    for (int b = 0; b < EqModule::kNumBands; ++b)
    {
        auto* btn = bandBtns.add (new juce::TextButton (juce::String (b + 1)));
        btn->setRadioGroupId (2001);
        btn->setClickingTogglesState (true);
        btn->onClick = [this, b] { selectBand (b); };
        addAndMakeVisible (btn);
    }
    for (juce::Component* c : std::initializer_list<juce::Component*> { &eqOn, &unmaskOn, &resOn, &unmaskAmt, &resDepth, &resSens, &resLo, &resHi, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoEq, "Auto EQ: " + proc.getInstanceName()); };
    selectBand (0);
}

void EqPage::selectBand (int b)
{
    band = b;
    for (int i = 0; i < bandBtns.size(); ++i) bandBtns[i]->setToggleState (i == b, juce::dontSendNotification);
    auto id = [b] (const char* w) { return EqModule::bandId (b, w); };
    bOn = std::make_unique<Toggle> (proc.apvts, id ("on"), "BANDA " + juce::String (b + 1));
    bDyn = std::make_unique<Toggle> (proc.apvts, id ("dyn"), "DINAMICA");
    bFreq = std::make_unique<Knob> (proc.apvts, id ("freq"), "FREC", hz());
    bGain = std::make_unique<Knob> (proc.apvts, id ("gain"), "GANANCIA", [] (double v) { return fmtDb (v); });
    bQ = std::make_unique<Knob> (proc.apvts, id ("q"), "Q", [] (double v) { return juce::String (v, 2); });
    bThr = std::make_unique<Knob> (proc.apvts, id ("thr"), "UMBRAL", dbf());
    bShape = std::make_unique<ChoiceBox> (proc.apvts, id ("shape"));
    bMs = std::make_unique<ChoiceBox> (proc.apvts, id ("ms"));
    for (juce::Component* c : std::initializer_list<juce::Component*> { bOn.get(), bDyn.get(), bFreq.get(), bGain.get(), bQ.get(), bThr.get(), bShape.get(), bMs.get() })
        addAndMakeVisible (c);
    resized();
    handles.repaint();
}

void EqPage::refresh()
{
    spectrum.repaint();
    handles.repaint();
    repaint (unmaskArea);
}

void EqPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    top.removeFromRight (8);
    eqOn.setBounds (top.removeFromRight (70));
    r.removeFromTop (6);
    auto spec = r.removeFromTop (r.getHeight() - 160);
    spectrum.setBounds (spec);
    handles.setBounds (spec);
    r.removeFromTop (8);

    bandArea = r.removeFromLeft (r.getWidth() - 330);
    {
        auto a = bandArea;
        auto row = a.removeFromTop (26);
        for (auto* b : bandBtns) { b->setBounds (row.removeFromLeft (30)); row.removeFromLeft (4); }
        row.removeFromLeft (8);
        if (bOn) bOn->setBounds (row.removeFromLeft (90));
        row.removeFromLeft (6);
        if (bShape) bShape->setBounds (row.removeFromLeft (110));
        row.removeFromLeft (6);
        if (bMs) bMs->setBounds (row.removeFromLeft (80));
        row.removeFromLeft (6);
        if (bDyn) bDyn->setBounds (row.removeFromLeft (90));
        a.removeFromTop (6);
        if (bFreq) KnobRow::layout (a, { bFreq.get(), bGain.get(), bQ.get(), bThr.get() }, 76);
    }
    r.removeFromLeft (12);
    unmaskArea = r.removeFromTop (78);
    {
        auto a = unmaskArea;
        unmaskOn.setBounds (a.removeFromLeft (120).removeFromTop (26));
        unmaskAmt.setBounds (a.removeFromLeft (70));
    }
    resArea = r;
    {
        auto a = resArea;
        a.removeFromTop (4);
        resOn.setBounds (a.removeFromTop (24).withWidth (120));
        KnobRow::layout (a, { &resDepth, &resSens, &resLo, &resHi }, 62);
    }
}

void EqPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "EQ - M/S, DINAMICA, ANTI-CHOQUE Y RESONANCIAS");
    g.setColour (C::textDim);
    g.setFont (font (10.5f, false));
    auto info = unmaskArea.withTrimmedLeft (196);
    juce::String t = "Sin choques";
    if (proc.getParam ("unmask_on") > 0.5f && proc.eq.unmaskWith >= 0)
    {
        const auto other = proc.network->slot (proc.eq.unmaskWith).name;
        t = "Choca con " + other + "\nen " + fmtHz (proc.eq.unmaskFreq.load()) + "\ncorte ahora " + juce::String (proc.eq.unmaskGainNow(), 1) + " dB";
    }
    g.drawFittedText (t, info, juce::Justification::centredLeft, 3);
}

juce::Point<float> EqPage::Handles::posOf (int b) const
{
    const float f = owner.proc.getParam (EqModule::bandId (b, "freq"));
    const float gdb = owner.proc.getParam (EqModule::bandId (b, "gain"));
    return { owner.spectrum.xForHz (f), owner.spectrum.yForGain (gdb) };
}

void EqPage::Handles::paint (juce::Graphics& g)
{
    for (int b = 0; b < EqModule::kNumBands; ++b)
    {
        const bool on = owner.proc.getParam (EqModule::bandId (b, "on")) > 0.5f;
        const auto pt = posOf (b);
        const bool sel = b == owner.band;
        g.setColour (on ? (sel ? C::accent : C::accent.withAlpha (0.6f)) : C::textDim.withAlpha (0.5f));
        g.fillEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre (pt));
        g.setColour (C::bg);
        g.setFont (font (10.0f));
        g.drawText (juce::String (b + 1), juce::Rectangle<float> (16.0f, 16.0f).withCentre (pt), juce::Justification::centred);
        if (owner.proc.getParam (EqModule::bandId (b, "dyn")) > 0.5f && on)
        {
            g.setColour (C::warn);
            const float now = owner.proc.eq.bandGainNow (b);
            g.drawEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ pt.x, owner.spectrum.yForGain (now) }), 1.5f);
        }
    }
    // resonancias: marcas en las frecuencias que se están cortando
    if (owner.proc.getParam ("res_on") > 0.5f)
        for (int r = 0; r < EqModule::kNumRes; ++r)
        {
            const float gnow = owner.proc.eq.resGainNow (r);
            if (gnow > -0.2f) continue;
            const float x = owner.spectrum.xForHz (owner.proc.eq.resFreq[(size_t) r].load());
            g.setColour (C::danger.withAlpha (0.8f));
            g.fillRect (x - 1.0f, owner.spectrum.yForGain (0.0f), 2.0f, owner.spectrum.yForGain (gnow) - owner.spectrum.yForGain (0.0f));
        }
}

void EqPage::Handles::mouseDown (const juce::MouseEvent& e)
{
    dragging = -1;
    float best = 14.0f;
    for (int b = 0; b < EqModule::kNumBands; ++b)
    {
        const float d = posOf (b).getDistanceFrom (e.position);
        if (d < best) { best = d; dragging = b; }
    }
    if (dragging >= 0)
    {
        owner.selectBand (dragging);
        owner.proc.setParam (EqModule::bandId (dragging, "on"), 1.0f);
        for (auto* w : { "freq", "gain" }) if (auto* p = owner.proc.apvts.getParameter (EqModule::bandId (dragging, w))) p->beginChangeGesture();
    }
}

void EqPage::Handles::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0) return;
    const double f = juce::jlimit (20.0, 20000.0, owner.spectrum.hzForX (e.position.x));
    const float gdb = juce::jlimit (-18.0f, 18.0f, (0.5f - e.position.y / (float) getHeight()) / 0.45f * 24.0f);
    if (auto* p = owner.proc.apvts.getParameter (EqModule::bandId (dragging, "freq"))) p->setValueNotifyingHost (p->convertTo0to1 ((float) f));
    if (auto* p = owner.proc.apvts.getParameter (EqModule::bandId (dragging, "gain"))) p->setValueNotifyingHost (p->convertTo0to1 (gdb));
    repaint();
}

void EqPage::Handles::mouseUp (const juce::MouseEvent&)
{
    if (dragging >= 0)
        for (auto* w : { "freq", "gain" }) if (auto* p = owner.proc.apvts.getParameter (EqModule::bandId (dragging, w))) p->endChangeGesture();
    dragging = -1;
}

void EqPage::Handles::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    if (auto* p = owner.proc.apvts.getParameter (EqModule::bandId (owner.band, "q")))
    {
        const float q = owner.proc.getParam (EqModule::bandId (owner.band, "q")) * (w.deltaY > 0 ? 1.1f : 0.9f);
        p->setValueNotifyingHost (p->convertTo0to1 (juce::jlimit (0.3f, 10.0f, q)));
    }
}

//==============================================================================
DynPage::DynPage (SateliteProcessor& p)
    : proc (p),
      compOn (p.apvts, "comp_on", "COMPRESOR"), autoRel (p.apvts, "comp_autorel", "REL AUTO"), tsOn (p.apvts, "ts_on", "TRANSIENTES"),
      mbOn (p.apvts, "mb_on", "MULTIBANDA"), clipOn (p.apvts, "clip_on", "CLIPPER"), clipSoft (p.apvts, "clip_soft", "SUAVE"),
      cThr (p.apvts, "comp_thr", "UMBRAL", dbf()), cRatio (p.apvts, "comp_ratio", "RATIO", [] (double v) { return juce::String (v, 1) + ":1"; }),
      cAtt (p.apvts, "comp_att", "ATAQUE", ms()), cRel (p.apvts, "comp_rel", "RELEASE", ms()), cKnee (p.apvts, "comp_knee", "KNEE", dbf()),
      cMakeup (p.apvts, "comp_makeup", "MAKEUP", dbf()),
      cMix (p.apvts, "comp_mix", "MEZCLA", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      tsAtt (p.apvts, "ts_att", "ATAQUE", [] (double v) { return fmtDb (v); }), tsSus (p.apvts, "ts_sus", "SUSTAIN", [] (double v) { return fmtDb (v); }),
      mbF1 (p.apvts, "mb_f1", "CORTE 1", hz()), mbF2 (p.apvts, "mb_f2", "CORTE 2", hz()),
      mbAtt (p.apvts, "mb_att", "ATAQUE", ms()), mbRel (p.apvts, "mb_rel", "RELEASE", ms()),
      clThr (p.apvts, "clip_thr", "UMBRAL", dbf())
{
    const char* names[3] { "GRAVES", "MEDIOS", "AGUDOS" };
    for (int b = 0; b < 3; ++b)
    {
        addAndMakeVisible (mbBandOn.add (new Toggle (p.apvts, DynModule::mbId (b, "on"), names[b])));
        addAndMakeVisible (mbKnobs.add (new Knob (p.apvts, DynModule::mbId (b, "thr"), "UMBRAL", dbf())));
        addAndMakeVisible (mbKnobs.add (new Knob (p.apvts, DynModule::mbId (b, "ratio"), "RATIO", [] (double v) { return juce::String (v, 1) + ":1"; })));
        addAndMakeVisible (mbKnobs.add (new Knob (p.apvts, DynModule::mbId (b, "gain"), "GAN.", [] (double v) { return fmtDb (v); })));
    }
    for (juce::Component* c : std::initializer_list<juce::Component*> { &compOn, &autoRel, &tsOn, &mbOn, &clipOn, &clipSoft, &cThr, &cRatio, &cAtt,
                                                                       &cRel, &cKnee, &cMakeup, &cMix, &tsAtt, &tsSus, &mbF1, &mbF2, &mbAtt,
                                                                       &mbRel, &clThr, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoDyn, "Auto dinamica: " + proc.getInstanceName()); };
}

void DynPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    const int kw = 62;

    compArea = r.removeFromTop (112);
    {
        auto a = compArea;
        auto head = a.removeFromTop (24);
        compOn.setBounds (head.removeFromLeft (120));
        head.removeFromLeft (6);
        autoRel.setBounds (head.removeFromLeft (100));
        compMeter = head.removeFromRight (160).reduced (0, 6);
        a.removeFromTop (4);
        KnobRow::layout (a, { &cThr, &cRatio, &cAtt, &cRel, &cKnee, &cMakeup, &cMix }, kw);
    }
    r.removeFromTop (8);
    auto row2 = r.removeFromTop (112);
    tsArea = row2.removeFromLeft (row2.getWidth() / 2 - 6);
    row2.removeFromLeft (12);
    clipArea = row2;
    {
        auto a = tsArea;
        tsOn.setBounds (a.removeFromTop (24).withWidth (120));
        a.removeFromTop (4);
        KnobRow::layout (a, { &tsAtt, &tsSus }, kw);
        auto c = clipArea;
        auto head = c.removeFromTop (24);
        clipOn.setBounds (head.removeFromLeft (100));
        head.removeFromLeft (6);
        clipSoft.setBounds (head.removeFromLeft (80));
        clipMeter = head.removeFromRight (100).reduced (0, 6);
        c.removeFromTop (4);
        KnobRow::layout (c, { &clThr }, kw);
    }
    r.removeFromTop (8);
    mbArea = r;
    {
        auto a = mbArea;
        auto left = a.removeFromLeft (2 * kw + 10);
        mbOn.setBounds (left.removeFromTop (24).withWidth (120));
        left.removeFromTop (4);
        auto l1 = left.removeFromTop (left.getHeight() / 2);
        KnobRow::layout (l1, { &mbF1, &mbF2 }, kw);
        KnobRow::layout (left, { &mbAtt, &mbRel }, kw);
        a.removeFromLeft (12);
        const int colW = a.getWidth() / 3;
        for (int b = 0; b < 3; ++b)
        {
            auto col = a.removeFromLeft (colW).reduced (4, 0);
            auto head = col.removeFromTop (24);
            mbBandOn[b]->setBounds (head.removeFromLeft (90));
            mbMeters[(size_t) b] = head.reduced (4, 7);
            col.removeFromTop (4);
            KnobRow::layout (col.removeFromTop (80), { mbKnobs[b * 3], mbKnobs[b * 3 + 1], mbKnobs[b * 3 + 2] }, juce::jmin (kw, (col.getWidth() - 12) / 3));
        }
    }
}

void DynPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "DINAMICA");
    auto grBar = [&g] (juce::Rectangle<int> r, float grDb, const juce::String& label)
    {
        if (r.isEmpty()) return;
        g.setColour (C::bg);
        g.fillRoundedRectangle (r.toFloat(), 3.0f);
        const float p = juce::jlimit (0.0f, 1.0f, -grDb / 18.0f);
        g.setColour (C::warn);
        g.fillRoundedRectangle (r.toFloat().withWidth (r.getWidth() * p), 3.0f);
        g.setColour (C::text);
        g.setFont (font (10.0f));
        g.drawText (label + " " + juce::String (grDb, 1) + " dB", r, juce::Justification::centred);
    };
    grBar (compMeter, proc.dyn.grComp.load(), "GR");
    grBar (clipMeter, -proc.dyn.clipNow.load(), "CLIP");
    for (int b = 0; b < 3; ++b) grBar (mbMeters[(size_t) b], proc.dyn.grMb[(size_t) b].load(), "GR");
    g.setColour (C::grid);
    for (auto r : { tsArea, mbArea }) g.drawHorizontalLine (r.getY() - 4, (float) r.getX(), (float) r.getRight());
}

//==============================================================================
ColorPage::ColorPage (SateliteProcessor& p)
    : proc (p),
      dsOn (p.apvts, "ds_on", "DE-ESSER"), satOn (p.apvts, "sat_on", "SATURACION"), satComp (p.apvts, "sat_comp", "COMPENSAR NIVEL"),
      satMode (p.apvts, "sat_mode"),
      dsFreq (p.apvts, "ds_freq", "DESDE", hz()), dsThr (p.apvts, "ds_thr", "UMBRAL", dbf()), dsRange (p.apvts, "ds_range", "RANGO", dbf()),
      satDrive (p.apvts, "sat_drive", "DRIVE", dbf()),
      satMix (p.apvts, "sat_mix", "MEZCLA", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      satTone (p.apvts, "sat_tone", "TONO", [] (double v) { return fmtDb (v); })
{
    for (juce::Component* c : std::initializer_list<juce::Component*> { &dsOn, &satOn, &satComp, &satMode, &dsFreq, &dsThr, &dsRange,
                                                                       &satDrive, &satMix, &satTone, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoColor, "Auto color: " + proc.getInstanceName()); };
}

void ColorPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    const int kw = 62;
    dsArea = r.removeFromTop (120);
    {
        auto a = dsArea;
        auto head = a.removeFromTop (24);
        dsOn.setBounds (head.removeFromLeft (110));
        dsMeter = head.removeFromRight (180).reduced (0, 6);
        a.removeFromTop (4);
        KnobRow::layout (a.removeFromLeft (3 * (kw + 6)), { &dsFreq, &dsThr, &dsRange }, kw);
    }
    r.removeFromTop (10);
    satArea = r.removeFromTop (120);
    {
        auto a = satArea;
        auto head = a.removeFromTop (24);
        satOn.setBounds (head.removeFromLeft (120));
        head.removeFromLeft (6);
        satMode.setBounds (head.removeFromLeft (140));
        head.removeFromLeft (6);
        satComp.setBounds (head.removeFromLeft (150));
        satMeter = head.removeFromRight (180).reduced (0, 6);
        a.removeFromTop (4);
        KnobRow::layout (a.removeFromLeft (3 * (kw + 6)), { &satDrive, &satMix, &satTone }, kw);
    }
}

void ColorPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "COLOR");
    auto bar = [&g] (juce::Rectangle<int> r, float db, float full, juce::Colour col, const juce::String& label)
    {
        if (r.isEmpty()) return;
        g.setColour (C::bg);
        g.fillRoundedRectangle (r.toFloat(), 3.0f);
        g.setColour (col);
        g.fillRoundedRectangle (r.toFloat().withWidth (r.getWidth() * juce::jlimit (0.0f, 1.0f, std::fabs (db) / full)), 3.0f);
        g.setColour (C::text);
        g.setFont (font (10.0f));
        g.drawText (label + " " + juce::String (db, 1) + " dB", r, juce::Justification::centred);
    };
    bar (dsMeter, proc.color.dsNow.load(), 12.0f, C::warn, "SIBILANCIA");
    bar (satMeter, proc.color.satNow.load(), 6.0f, C::accent, "COLOR");
    g.setColour (C::grid);
    g.drawHorizontalLine (satArea.getY() - 5, (float) satArea.getX(), (float) satArea.getRight());
    g.setColour (C::textDim);
    g.setFont (font (11.0f));
    const int textX = 3 * 68 + 30;
    g.drawFittedText ("Cinta: redondea picos, suave. Valvula: armonicos pares, calidez. Transistor: mas presencia y mordida. "
                      "Sin sobremuestreo (antialiasing por antiderivada): latencia 0.",
                      satArea.withTrimmedTop (34).withTrimmedLeft (textX).withTrimmedRight (10), juce::Justification::topLeft, 4);
    g.drawFittedText ("Deteccion relativa: actua cuando la banda alta se acerca al nivel total (las eses), sin importar el volumen de la pista.",
                      dsArea.withTrimmedTop (34).withTrimmedLeft (textX).withTrimmedRight (10), juce::Justification::topLeft, 4);
}

//==============================================================================
StereoPage::StereoPage (SateliteProcessor& p)
    : proc (p),
      pan (p.apvts, "pan", "PANEO", [] (double v) { const int i = juce::roundToInt (v); return i == 0 ? juce::String ("C") : (i < 0 ? juce::String (-i) + " L" : juce::String (i) + " R"); }),
      width (p.apvts, "width", "ANCHO", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; })
{
    for (juce::Component* c : std::initializer_list<juce::Component*> { &pan, &width, &autoBtn, &centreBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoStereo, "Auto estereo: " + proc.getInstanceName()); };
    centreBtn.onClick = [this] { proc.setParam ("pan", 0.0f); proc.setParam ("width", 100.0f); };
}

void StereoPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    top.removeFromRight (6);
    centreBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (10);
    knobArea = r.removeFromTop (110);
    KnobRow::layout (knobArea.withWidth (2 * 90), { &pan, &width }, 80);
    r.removeFromTop (14);
    corrInArea = r.removeFromTop (26).withWidth (juce::jmin (520, r.getWidth()));
    r.removeFromTop (10);
    corrOutArea = r.removeFromTop (26).withWidth (corrInArea.getWidth());
    r.removeFromTop (14);
    infoArea = r.removeFromTop (60);
}

void StereoPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "ESTEREO");
    auto corrBar = [&g] (juce::Rectangle<int> r, float corr, const juce::String& label)
    {
        auto lab = r.removeFromLeft (90);
        g.setColour (C::textDim);
        g.setFont (font (11.0f));
        g.drawText (label, lab, juce::Justification::centredLeft);
        g.setColour (C::bg);
        g.fillRoundedRectangle (r.toFloat(), 3.0f);
        const float cx = (float) r.getCentreX(), v = juce::jlimit (-1.0f, 1.0f, corr);
        const float x = cx + v * r.getWidth() * 0.5f;
        g.setColour (v < 0.0f ? C::warn : C::accent);
        g.fillRoundedRectangle (juce::Rectangle<float> (juce::jmin (cx, x), (float) r.getY() + 3.0f, std::fabs (x - cx), (float) r.getHeight() - 6.0f), 2.0f);
        g.setColour (C::grid);
        g.drawVerticalLine ((int) cx, (float) r.getY(), (float) r.getBottom());
        g.setColour (C::text);
        g.setFont (font (10.0f));
        g.drawText ("-1", r.reduced (6, 0), juce::Justification::centredLeft);
        g.drawText ("+1", r.reduced (6, 0), juce::Justification::centredRight);
        g.drawText (juce::String (corr, 2), r, juce::Justification::centred);
    };
    corrBar (corrInArea, proc.stereo.corrIn.load(), "CORREL. ENTRADA");
    corrBar (corrOutArea, proc.stereo.corrOut.load(), "CORREL. SALIDA");
    g.setColour (C::textDim);
    g.setFont (font (11.0f));
    const float lc = proc.stereo.longCorrelationIn();
    juce::String info = "Correlacion +1 = mono, 0 = muy abierto, negativa = se cancela en mono (revisar fase).";
    if (lc < 0.0f) info << "\nOjo: la entrada promedia " << juce::String (lc, 2) << ". El automatico cierra el ancho.";
    info << "\nLos graves se vuelven mono en la pestana GRAVES, despues del ancho.";
    g.drawFittedText (info, infoArea, juce::Justification::topLeft, 4);
}

//==============================================================================
SpacePage::SpacePage (SateliteProcessor& p)
    : proc (p),
      rvOn (p.apvts, "rv_on", "REVERB"), dlOn (p.apvts, "dl_on", "DELAY"), dlPp (p.apvts, "dl_pp", "PING-PONG"),
      preSync (p.apvts, "rv_presync"), dlTime (p.apvts, "dl_time"),
      rvSend (p.apvts, "rv_send", "ENVIO", dbf()), rvDecay (p.apvts, "rv_decay", "DECAY", [] (double v) { return juce::String (v, 2) + " s"; }),
      rvSize (p.apvts, "rv_size", "TAMANO", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      rvDamp (p.apvts, "rv_damp", "AMORTIG.", hz()), rvPre (p.apvts, "rv_pre", "PRE-DELAY", ms()),
      rvHp (p.apvts, "rv_hp", "SIN GRAVES", hz()), rvLp (p.apvts, "rv_lp", "SIN AGUDOS", hz()),
      rvDuck (p.apvts, "rv_duck", "DUCKING", dbf()),
      rvWidth (p.apvts, "rv_width", "ANCHO", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      dlSend (p.apvts, "dl_send", "ENVIO", dbf()),
      dlFb (p.apvts, "dl_fb", "REALIM.", [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
      dlHp (p.apvts, "dl_hp", "SIN GRAVES", hz()), dlLp (p.apvts, "dl_lp", "SIN AGUDOS", hz()), dlDuck (p.apvts, "dl_duck", "DUCKING", dbf())
{
    for (juce::Component* c : std::initializer_list<juce::Component*> { &rvOn, &dlOn, &dlPp, &preSync, &dlTime, &rvSend, &rvDecay, &rvSize, &rvDamp,
                                                                       &rvPre, &rvHp, &rvLp, &rvDuck, &rvWidth, &dlSend, &dlFb, &dlHp, &dlLp,
                                                                       &dlDuck, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoSpace, "Auto espacio: " + proc.getInstanceName()); };
}

void SpacePage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    const int kw = 62;
    rvArea = r.removeFromTop (124);
    {
        auto a = rvArea;
        auto head = a.removeFromTop (24);
        rvOn.setBounds (head.removeFromLeft (100));
        head.removeFromLeft (8);
        preSync.setBounds (head.removeFromLeft (110));
        head.removeFromLeft (10);
        rvInfo = head.removeFromLeft (260);
        duckMeter = head.removeFromRight (170).reduced (0, 6);
        a.removeFromTop (4);
        KnobRow::layout (a, { &rvSend, &rvDecay, &rvSize, &rvDamp, &rvPre, &rvHp, &rvLp, &rvDuck, &rvWidth }, kw);
    }
    r.removeFromTop (10);
    dlArea = r.removeFromTop (124);
    {
        auto a = dlArea;
        auto head = a.removeFromTop (24);
        dlOn.setBounds (head.removeFromLeft (100));
        head.removeFromLeft (8);
        dlTime.setBounds (head.removeFromLeft (130));
        head.removeFromLeft (8);
        dlPp.setBounds (head.removeFromLeft (110));
        head.removeFromLeft (10);
        dlInfo = head.removeFromLeft (260);
        a.removeFromTop (4);
        KnobRow::layout (a.removeFromLeft (5 * (kw + 6)), { &dlSend, &dlFb, &dlHp, &dlLp, &dlDuck }, kw);
    }
}

void SpacePage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "ESPACIO");
    g.setColour (C::textDim);
    g.setFont (font (11.0f));
    g.drawText ("pre-delay " + juce::String (proc.space.preDelayMs.load(), 1) + " ms", rvInfo, juce::Justification::centredLeft);
    const double bpm = proc.hostBpm.load();
    g.drawText ("tiempo " + juce::String (proc.space.delayMs.load(), 1) + " ms" + (bpm > 0.0 ? "  (" + juce::String (bpm, 1) + " BPM)" : juce::String ("  (120 BPM por defecto)")),
                dlInfo, juce::Justification::centredLeft);
    if (! duckMeter.isEmpty())
    {
        const float d = proc.space.duckNow.load();
        g.setColour (C::bg);
        g.fillRoundedRectangle (duckMeter.toFloat(), 3.0f);
        g.setColour (C::accent2);
        g.fillRoundedRectangle (duckMeter.toFloat().withWidth (duckMeter.getWidth() * juce::jlimit (0.0f, 1.0f, -d / 24.0f)), 3.0f);
        g.setColour (C::text);
        g.setFont (font (10.0f));
        g.drawText ("COLAS " + juce::String (d, 1) + " dB", duckMeter, juce::Justification::centred);
    }
    g.setColour (C::grid);
    g.drawHorizontalLine (dlArea.getY() - 5, (float) dlArea.getX(), (float) dlArea.getRight());
    g.setColour (C::textDim);
    g.setFont (font (11.0f));
    auto info = getLocalBounds().reduced (12).withTop (dlArea.getBottom() + 10);
    g.drawFittedText ("Los retornos se suman dentro de la pista (antes del fader). Sin graves desde el envio: la cola no ensucia el low end. "
                      "El ducking baja las colas mientras la pista suena y las abre en los huecos.",
                      info, juce::Justification::topLeft, 3);
}

//==============================================================================
MixPage::MixPage (SateliteProcessor& p)
    : proc (p),
      rdOn (p.apvts, "rd_on", "RIDER"), secOn (p.apvts, "sec_on", "SECCIONES"), abBtn (p.apvts, "ab", "A/B: ORIGINAL"),
      refOn (p.apvts, "ref_on", "REFERENCIA (SIDECHAIN)"),
      rdTarget (p.apvts, "rd_target", "OBJETIVO", [] (double v) { return fmtDb (v); }), rdRange (p.apvts, "rd_range", "RANGO", dbf()),
      rdSpeed (p.apvts, "rd_speed", "VELOCIDAD", ms()),
      secDrop (p.apvts, "sec_drop", "DROP", [] (double v) { return fmtDb (v); }),
      secBreak (p.apvts, "sec_break", "BREAK", [] (double v) { return fmtDb (v); }),
      secSpace (p.apvts, "sec_space", "ESPACIO BREAK", [] (double v) { return fmtDb (v); }),
      outGain (p.apvts, "out_gain", "SALIDA", [] (double v) { return fmtDb (v); })
{
    for (juce::Component* c : std::initializer_list<juce::Component*> { &rdOn, &secOn, &abBtn, &refOn, &rdTarget, &rdRange, &rdSpeed, &secDrop,
                                                                       &secBreak, &secSpace, &outGain, &autoBtn, &matchBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoMix, "Auto mezcla: " + proc.getInstanceName()); };
    matchBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoRef, "Igualar tono a la referencia: " + proc.getInstanceName()); };
}

void MixPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    const int kw = 62;
    auto row = r.removeFromTop (118);
    rdArea = row.removeFromLeft (row.getWidth() / 2 - 6);
    row.removeFromLeft (12);
    secArea = row;
    {
        auto a = rdArea;
        auto head = a.removeFromTop (24);
        rdOn.setBounds (head.removeFromLeft (90));
        rdMeter = head.removeFromRight (150).reduced (0, 6);
        a.removeFromTop (4);
        KnobRow::layout (a, { &rdTarget, &rdRange, &rdSpeed }, kw);
        auto b = secArea;
        auto h2 = b.removeFromTop (24);
        secOn.setBounds (h2.removeFromLeft (110));
        secInfo = h2.reduced (8, 0);
        b.removeFromTop (4);
        KnobRow::layout (b, { &secDrop, &secBreak, &secSpace }, kw);
    }
    r.removeFromTop (8);
    auto row2 = r;
    outArea = row2.removeFromLeft (row2.getWidth() / 2 - 6);
    row2.removeFromLeft (12);
    refArea = row2;
    {
        auto a = outArea;
        auto head = a.removeFromTop (24);
        abBtn.setBounds (head.removeFromLeft (140));
        abInfo = head.reduced (8, 0);
        a.removeFromTop (4);
        outGain.setBounds (a.removeFromLeft (kw).removeFromTop (86));
        auto b = refArea;
        auto h2 = b.removeFromTop (24);
        refOn.setBounds (h2.removeFromLeft (190));
        matchBtn.setBounds (h2.removeFromRight (120));
        b.removeFromTop (6);
        refGraph = b.removeFromTop (juce::jmin (130, b.getHeight()));
    }
}

void MixPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "MEZCLA");
    g.setFont (font (10.0f));
    if (! rdMeter.isEmpty())
    {
        const float d = proc.mix.riderNow.load();
        g.setColour (C::bg);
        g.fillRoundedRectangle (rdMeter.toFloat(), 3.0f);
        const float cx = (float) rdMeter.getCentreX(), x = cx + juce::jlimit (-1.0f, 1.0f, d / 12.0f) * rdMeter.getWidth() * 0.5f;
        g.setColour (C::accent);
        g.fillRoundedRectangle (juce::Rectangle<float> (juce::jmin (cx, x), (float) rdMeter.getY(), std::fabs (x - cx), (float) rdMeter.getHeight()), 3.0f);
        g.setColour (C::text);
        g.drawText ("RIDE " + fmtDb (d), rdMeter, juce::Justification::centred);
    }
    const int sec = proc.mix.section.load();
    g.setColour (C::textDim);
    g.setFont (font (11.0f));
    g.drawText (juce::String ("ahora: ") + (sec == MixModule::kSecDrop ? "DROP (con kick)" : sec == MixModule::kSecBreak ? "BREAK / INTRO (sin kick)" : "sin kick en la Red")
                    + "  " + fmtDb (proc.mix.sectionGainNow.load()),
                secInfo, juce::Justification::centredLeft);
    g.drawText ("igualado " + fmtDb (proc.mix.abMatchDb.load()) + (proc.mix.abOn() ? "  (escuchando el original)" : ""), abInfo, juce::Justification::centredLeft);
    const float pk = (float) satelite::dsp::linToDb (proc.mix.prePeak.load());
    auto outText = outArea.withTrimmedTop (34).withTrimmedLeft (80);
    g.drawFittedText ("Pico antes de la salida: " + (pk > -99.0f ? juce::String (pk, 1) + " dBFS" : juce::String ("-")) +
                      ". En el mix bus el automatico deja los picos cerca de -6 dBFS (headroom para el master). "
                      "El A/B compara contra el original al mismo loudness.", outText, juce::Justification::topLeft, 5);

    // referencia: diferencia de tono por octava
    if (! refGraph.isEmpty())
    {
        g.setColour (C::bg);
        g.fillRoundedRectangle (refGraph.toFloat(), 4.0f);
        std::array<float, SateliteProcessor::kRefBands> d {};
        const bool ok = proc.referenceDiff (d);
        const int nb = SateliteProcessor::kRefBands;
        const float bw = refGraph.getWidth() / (float) nb, cy = (float) refGraph.getCentreY(), half = refGraph.getHeight() * 0.5f - 14.0f;
        g.setColour (C::grid);
        g.drawHorizontalLine ((int) cy, (float) refGraph.getX(), (float) refGraph.getRight());
        for (int b = 0; b < nb; ++b)
        {
            const float v = ok ? juce::jlimit (-6.0f, 6.0f, d[(size_t) b]) : 0.0f;
            const float x = refGraph.getX() + b * bw + 4.0f, h = v / 6.0f * half;
            g.setColour (v >= 0.0f ? C::accent : C::accent2);
            g.fillRect (juce::Rectangle<float> (x, h >= 0.0f ? cy - h : cy, bw - 8.0f, std::fabs (h)));
            g.setColour (C::textDim);
            g.setFont (font (9.0f));
            const double lo = SateliteProcessor::refBandLo (b);
            g.drawText (lo >= 1000.0 ? juce::String (lo / 1000.0, 0) + "k" : juce::String (juce::roundToInt (lo)), juce::Rectangle<float> (x - 4.0f, (float) refGraph.getBottom() - 13.0f, bw, 12.0f), juce::Justification::centred);
        }
        g.setColour (C::textDim);
        g.setFont (font (10.0f));
        g.drawText (ok ? "arriba: la referencia tiene mas (dB por octava, alineado en medios)" : "conecta la referencia al sidechain y dale play",
                    refGraph.withHeight (14).translated (6, 2), juce::Justification::centredLeft);
    }
    g.setColour (C::grid);
    g.drawHorizontalLine (outArea.getY() - 4, (float) outArea.getX(), (float) refArea.getRight());
}

//==============================================================================
LowPage::LowPage (SateliteProcessor& p)
    : proc (p),
      duckOn (p.apvts, "duck_on", "DUCKING"), duckLow (p.apvts, "duck_low", "SOLO GRAVES"), monoOn (p.apvts, "mono_on", "GRAVES EN MONO"),
      polBtn (p.apvts, "pol", "POLARIDAD O/"), duckSrc (p.apvts, "duck_src"),
      depth (p.apvts, "duck_depth", "PROFUND.", dbf()), att (p.apvts, "duck_att", "ATAQUE", ms()), hold (p.apvts, "duck_hold", "HOLD", ms()),
      rel (p.apvts, "duck_rel", "RELEASE", ms()), freq (p.apvts, "duck_freq", "HASTA", hz()), monoFreq (p.apvts, "mono_freq", "HASTA", hz()),
      phaseDelay (p.apvts, "phase_delay", "RETARDO", [] (double v) { return juce::String (v, 2) + " ms"; })
{
    for (juce::Component* c : std::initializer_list<juce::Component*> { &duckOn, &duckLow, &monoOn, &polBtn, &duckSrc, &depth, &att, &hold, &rel,
                                                                       &freq, &monoFreq, &phaseDelay, &autoBtn })
        addAndMakeVisible (c);
    autoBtn.onClick = [this] { proc.runAuto (SateliteProcessor::kAutoLow, "Auto graves: " + proc.getInstanceName()); };
}

void LowPage::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (22);
    autoBtn.setBounds (top.removeFromRight (90));
    r.removeFromTop (6);
    const int kw = 62;
    duckArea = r.removeFromTop (130);
    {
        auto a = duckArea;
        auto head = a.removeFromTop (24);
        duckOn.setBounds (head.removeFromLeft (110));
        head.removeFromLeft (6);
        duckSrc.setBounds (head.removeFromLeft (190));
        head.removeFromLeft (6);
        duckLow.setBounds (head.removeFromLeft (110));
        a.removeFromTop (4);
        auto knobs = a.removeFromLeft (5 * (kw + 6));
        KnobRow::layout (knobs, { &depth, &att, &hold, &rel, &freq }, kw);
        duckInfo = a.reduced (10, 0);
    }
    r.removeFromTop (8);
    auto row = r.removeFromTop (120);
    phaseArea = row.removeFromLeft (row.getWidth() / 2 - 6);
    row.removeFromLeft (12);
    monoArea = row;
    {
        auto a = phaseArea;
        auto head = a.removeFromTop (24);
        polBtn.setBounds (head.removeFromLeft (120));
        a.removeFromTop (4);
        phaseDelay.setBounds (a.removeFromLeft (kw));
        phaseInfo = a.reduced (10, 0);
        auto m = monoArea;
        monoOn.setBounds (m.removeFromTop (24).withWidth (150));
        m.removeFromTop (4);
        monoFreq.setBounds (m.removeFromLeft (kw));
    }
    r.removeFromTop (8);
    keyArea = r;
}

void LowPage::paint (juce::Graphics& g)
{
    panel (g, getLocalBounds().toFloat(), "GRAVES - DUCKING, FASE, MONO Y TONALIDAD");
    auto& net = *proc.network;
    g.setFont (font (11.0f, false));

    // ducking
    {
        auto a = duckInfo;
        static const char* srcNames[] { "Auto", "Sidechain de Ableton", "Groove del kick (predictivo)", "Voz (Red)" };
        const int used = proc.low.duckSourceUsed.load();
        juce::String src = used >= 0 && used < 4 ? srcNames[used] : used == -2 ? "Kick en vivo (sin transporte)" : "sin fuente";
        g.setColour (C::text);
        g.drawText ("Fuente: " + src, a.removeFromTop (18), juce::Justification::centredLeft);
        g.drawText ("Ducking ahora: " + juce::String (proc.low.duckNowDb.load(), 1) + " dB", a.removeFromTop (18), juce::Justification::centredLeft);
        // patrón del kick (16 pasos)
        const auto pat = net.groove.pattern.load();
        a.removeFromTop (6);
        auto cells = a.removeFromTop (16);
        g.setColour (C::textDim);
        g.drawText ("Kick:", cells.removeFromLeft (40), juce::Justification::centredLeft);
        for (int s2 = 0; s2 < 16; ++s2)
        {
            auto c = cells.removeFromLeft (14).reduced (1);
            g.setColour ((pat >> s2) & 1u ? C::accent : (s2 % 4 == 0 ? C::stroke.brighter (0.3f) : C::stroke));
            g.fillRoundedRectangle (c.toFloat(), 2.0f);
        }
        g.setColour (C::textDim);
        if (pat != 0)
            g.drawText ("decay " + juce::String (net.groove.decayMs.load(), 0) + " ms", a.removeFromTop (18), juce::Justification::centredLeft);
        else
            g.drawText (net.groove.owner.load() >= 0 ? "Aprendiendo el groove: reproduci el tema" : "Sin instancia de tipo Kick en la Red",
                        a.removeFromTop (18), juce::Justification::centredLeft);
    }

    // fase kick-bajo
    {
        auto a = phaseInfo;
        g.setColour (C::textDim);
        g.drawText ("Fase contra el kick (graves < 150 Hz)", a.removeFromTop (18), juce::Justification::centredLeft);
        if (proc.low.phaseValid)
        {
            const float c0 = proc.low.phaseCorr0;
            g.setColour (c0 < -0.1f ? C::danger : c0 < 0.2f ? C::warn : C::good);
            g.drawText ("Correlacion " + juce::String (c0, 2) + (c0 < -0.1f ? "  (se cancelan)" : c0 < 0.2f ? "  (floja)" : "  (bien)"),
                        a.removeFromTop (18), juce::Justification::centredLeft);
            g.setColour (C::textDim);
            g.drawText ("Mejor: " + juce::String (proc.low.phaseBestCorr, 2) + " con "
                            + juce::String (1000.0 * proc.low.phaseBestLag / proc.getSampleRateSafe(), 2) + " ms",
                        a.removeFromTop (18), juce::Justification::centredLeft);
        }
        else g.drawText ("Reproduci el tema con kick y esta pista sonando", a.removeFromTop (18), juce::Justification::centredLeft);
    }

    // tonalidad del tema y afinación del kick
    {
        std::array<float, 12> chroma {};
        for (int j : net.usedSlots())
            for (int k = 0; k < 12; ++k) chroma[(size_t) k] += net.slot (j).chroma[(size_t) k].load();
        const auto key = dsp::detectKey (chroma);
        auto a = keyArea.reduced (0, 4);
        g.setColour (C::textDim);
        g.setFont (font (10.5f, true, 0.12f));
        g.drawText ("TONALIDAD Y AFINACION DEL KICK", a.removeFromTop (16), juce::Justification::centredLeft);
        g.setFont (font (13.0f));
        g.setColour (C::text);
        g.drawText ("Tonalidad del tema: " + key.name() + (key.tonic >= 0 ? "  (confianza " + juce::String (juce::roundToInt (key.confidence * 100)) + " %)" : juce::String()),
                    a.removeFromTop (22), juce::Justification::centredLeft);
        const float kHz = net.groove.fundamentalHz.load();
        g.setFont (font (12.0f, false));
        if (kHz > 20.0f)
        {
            int note; float cents;
            dsp::noteOf (kHz, note, cents);
            juce::String t = "Kick: " + juce::String (kHz, 1) + " Hz = " + dsp::kNoteNames[note] + " (" + (cents >= 0 ? "+" : "") + juce::String (juce::roundToInt (cents)) + " cents)";
            juce::Colour col = C::good;
            if (key.tonic >= 0)
            {
                const int d = dsp::semitonesTo (note, key.tonic);
                const int toFifth = dsp::semitonesTo (note, (key.tonic + 7) % 12);
                if (d == 0 && std::fabs (cents) < 25.0f) t << "  -  afinado en la tonica";
                else if (toFifth == 0 && std::fabs (cents) < 25.0f) t << "  -  en la quinta: funciona";
                else
                {
                    col = C::warn;
                    t << "  -  afinalo " << (d > 0 ? "-" : "+") << juce::String (std::abs (d)) << " semitonos";
                    if (std::fabs (cents) >= 15.0f) t << " y " << (cents > 0 ? "-" : "+") << juce::String (juce::roundToInt (std::fabs (cents))) << " cents";
                    t << " para que caiga en " << dsp::kNoteNames[key.tonic];
                }
            }
            g.setColour (col);
            g.drawText (t, a.removeFromTop (20), juce::Justification::centredLeft);
        }
        else
        {
            g.setColour (C::textDim);
            g.drawText ("Kick: falta una instancia de tipo Kick reproduciendo", a.removeFromTop (20), juce::Justification::centredLeft);
        }
    }
}
} // namespace satelite::ui
