#include "PluginEditor.h"

using namespace orbita::ui;

namespace
{
juce::String utf (const char* s) { return juce::String::fromUTF8 (s); }

juce::String fmt (float v, int decimals = 1, float silenceBelow = -99.0f)
{
    if (v <= silenceBelow) return utf ("\xe2\x80\x94");   // —
    return (v > 0.0f ? "+" : "") + juce::String (v, decimals);
}

constexpr float kTilt = 4.5f;   // dB/oct, para que una mezcla equilibrada se vea plana
constexpr float kSpecTop = 0.0f, kSpecBottom = -90.0f;

const juce::Rectangle<int> kReadout { 16, 76, 300, 628 };
const juce::Rectangle<int> kSpecPanel { 328, 76, 568, 396 };
const juce::Rectangle<int> kGonioPanel { 908, 76, 276, 396 };
const juce::Rectangle<int> kHistPanel { 328, 484, 856, 220 };
const juce::Rectangle<int> kInputPanel { 16, 716, 1168, 128 };
} // namespace

namespace apogeo
{
//==============================================================================
float SpectrumView::xForFreq (float f) const
{
    return (float) getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
}

float SpectrumView::yForDb (float db) const
{
    const float t = (kSpecTop - juce::jlimit (kSpecBottom, kSpecTop, db)) / (kSpecTop - kSpecBottom);
    return t * (float) getHeight();
}

float SpectrumView::freqForX (float x) const
{
    return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, x / (float) juce::jmax (1, getWidth())));
}

// escala de la EQ: ±15 dB sobre toda la altura, 0 dB en el centro
float SpectrumView::yForEq (float gdb) const
{
    const float h = (float) getHeight() - 14.0f;
    return h * 0.5f - juce::jlimit (-15.0f, 15.0f, gdb) / 15.0f * (h * 0.5f - 10.0f);
}

float SpectrumView::eqForY (float y) const
{
    const float h = (float) getHeight() - 14.0f;
    return juce::jlimit (-12.0f, 12.0f, (h * 0.5f - y) / (h * 0.5f - 10.0f) * 15.0f);
}

void SpectrumView::drawEq (juce::Graphics& g)
{
    const float w = (float) getWidth();
    g.setColour (Colours::warn.withAlpha (0.25f));
    g.drawHorizontalLine ((int) yForEq (0.0f), 0.0f, w);

    juce::Path p;
    for (int i = 0; i < kSpecPoints; ++i)
    {
        const float fc = std::sqrt (freqs[(size_t) i] * freqs[(size_t) i + 1]);
        const float x = xForFreq (fc), y = yForEq (eqCurve[(size_t) i]);
        if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
    }
    g.setColour (Colours::warn);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    for (int i = 0; i < (int) nodes.size(); ++i)
    {
        const auto& n = nodes[(size_t) i];
        const float x = xForFreq (n.freq), y = yForEq (n.on ? n.gain : 0.0f);
        const float r = i == selectedNode ? 7.0f : 5.0f;
        g.setColour (n.on ? Colours::warn : Colours::textDim.withAlpha (0.6f));
        g.fillEllipse (x - r, y - r, 2.0f * r, 2.0f * r);
        if (i == selectedNode)
        {
            g.setColour (Colours::text);
            g.drawEllipse (x - r - 2.0f, y - r - 2.0f, 2.0f * r + 4.0f, 2.0f * r + 4.0f, 1.2f);
        }
        g.setColour (Colours::bg);
        g.setFont (font (9.0f));
        g.drawText (juce::String (i + 1), juce::Rectangle<float> (x - r, y - r, 2.0f * r, 2.0f * r), juce::Justification::centred);
    }
    g.setColour (Colours::warn);
    g.setFont (font (10.0f, true, 0.08f));
    g.drawText ("EQ", juce::Rectangle<float> (36.0f, 0.0f, 40.0f, 14.0f), juce::Justification::left);
}

void SpectrumView::mouseDown (const juce::MouseEvent& e)
{
    dragging = -1;
    float best = 14.0f;
    for (int i = 0; i < (int) nodes.size(); ++i)
    {
        const auto& n = nodes[(size_t) i];
        const float d = e.position.getDistanceFrom ({ xForFreq (n.freq), yForEq (n.on ? n.gain : 0.0f) });
        if (d < best) { best = d; dragging = i; }
    }
    if (dragging >= 0)
    {
        selectedNode = dragging;
        if (onSelect) onSelect (dragging);
        if (onDragStart) onDragStart (dragging);
        repaint();
    }
}

void SpectrumView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging >= 0 && onDrag)
        onDrag (dragging, juce::jlimit (20.0f, 20000.0f, freqForX (e.position.x)), eqForY (e.position.y));
}

void SpectrumView::mouseUp (const juce::MouseEvent&)
{
    if (dragging >= 0 && onDragEnd) onDragEnd (dragging);
    dragging = -1;
}

void SpectrumView::paint (juce::Graphics& g)
{
    const float w = (float) getWidth(), h = (float) getHeight();

    g.setFont (font (10.0f, false));
    for (float f : { 30.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f })
    {
        const float x = xForFreq (f);
        g.setColour (Colours::grid);
        g.drawVerticalLine ((int) x, 0.0f, h - 14.0f);
        g.setColour (Colours::textDim);
        const juce::String label = f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k" : juce::String ((int) f);
        g.drawText (label, juce::Rectangle<float> (juce::jmin (x - 20.0f, w - 40.0f), h - 13.0f, 40.0f, 12.0f),
                    x > w - 20.0f ? juce::Justification::right : juce::Justification::centred);
    }
    for (float db = kSpecTop; db >= kSpecBottom + 1.0f; db -= 12.0f)
    {
        const float y = yForDb (db);
        g.setColour (Colours::grid);
        g.drawHorizontalLine ((int) y, 0.0f, w);
        g.setColour (Colours::textDim);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (2.0f, y + 1.0f, 30.0f, 12.0f), juce::Justification::left);
    }

    if (! hasData)
    {
        g.setColour (Colours::textDim);
        g.setFont (font (13.0f, false));
        g.drawText (utf ("Esperando se\xc3\xb1" "al\xe2\x80\xa6"), getLocalBounds(), juce::Justification::centred);
        drawEq (g);
        return;
    }

    auto makePath = [&] (const std::array<float, kSpecPoints>& d, bool closed)
    {
        juce::Path p;
        for (int i = 0; i < kSpecPoints; ++i)
        {
            const float fc = std::sqrt (freqs[(size_t) i] * freqs[(size_t) i + 1]);
            const float x = xForFreq (fc), y = yForDb (d[(size_t) i]);
            if (i == 0) p.startNewSubPath (closed ? 0.0f : x, closed ? h : y);
            if (i == 0 && closed) p.lineTo (0.0f, y);
            p.lineTo (x, y);
        }
        if (closed) { p.lineTo (w, h); p.closeSubPath(); }
        return p;
    };

    g.setGradientFill (juce::ColourGradient (Colours::accent2.withAlpha (0.35f), 0.0f, 0.0f,
                                             Colours::accent2.withAlpha (0.02f), 0.0f, h, false));
    g.fillPath (makePath (average, true));
    g.setColour (Colours::accent2);
    g.strokePath (makePath (average, false), juce::PathStrokeType (1.6f));

    g.setColour (Colours::accent.withAlpha (0.9f));
    g.strokePath (makePath (live, false), juce::PathStrokeType (1.2f));

    g.setFont (font (10.0f, true, 0.08f));
    auto legend = getLocalBounds().toFloat().removeFromTop (14.0f);
    g.setColour (Colours::textDim);
    g.drawText (utf ("inclinaci\xc3\xb3n 4,5 dB/oct"), legend, juce::Justification::right);
    legend.removeFromRight (130.0f);
    g.setColour (Colours::accent2);
    g.drawText ("PROMEDIO", legend.removeFromRight (70.0f), juce::Justification::right);
    g.setColour (Colours::accent);
    g.drawText ("EN VIVO", legend.removeFromRight (60.0f), juce::Justification::right);
    drawEq (g);
}

//==============================================================================
void Goniometer::paint (juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    auto barArea = area.removeFromBottom (40.0f);
    const float size = juce::jmin (area.getWidth(), area.getHeight());
    auto sq = area.withSizeKeepingCentre (size, size);
    const float cx = sq.getCentreX(), cy = sq.getCentreY(), rad = size * 0.5f;

    g.setColour (Colours::grid);
    g.drawEllipse (sq.reduced (1.0f), 1.0f);
    g.drawLine (cx, sq.getY(), cx, sq.getBottom());
    g.drawLine (sq.getX(), cy, sq.getRight(), cy);
    const float d = rad * 0.7071f;
    g.drawLine (cx - d, cy - d, cx + d, cy + d, 0.8f);
    g.drawLine (cx + d, cy - d, cx - d, cy + d, 0.8f);

    g.setColour (Colours::textDim);
    g.setFont (font (10.0f));
    g.drawText ("M", juce::Rectangle<float> (cx - 10.0f, sq.getY() + 2.0f, 20.0f, 12.0f), juce::Justification::centred);
    g.drawText ("L", juce::Rectangle<float> (cx - d - 14.0f, cy - d - 14.0f, 12.0f, 12.0f), juce::Justification::centred);
    g.drawText ("R", juce::Rectangle<float> (cx + d + 2.0f, cy - d - 14.0f, 12.0f, 12.0f), juce::Justification::centred);
    g.drawText ("S", juce::Rectangle<float> (sq.getRight() - 14.0f, cy - 14.0f, 12.0f, 12.0f), juce::Justification::centred);

    constexpr int kPoints = 1536;
    float peak = 0.0f;
    for (int k = 0; k < kPoints; ++k)
    {
        const int i = (data.write - 1 - k + kScopeRing) & (kScopeRing - 1);
        peak = juce::jmax (peak, std::fabs (data.l[(size_t) i]), std::fabs (data.r[(size_t) i]));
    }
    const float wanted = juce::jlimit (1.0f, 30.0f, 0.75f / juce::jmax (peak, 1.0e-4f));
    autoGain += 0.15f * (wanted - autoGain);

    g.setColour (Colours::accent.withAlpha (0.55f));
    for (int k = 0; k < kPoints; ++k)
    {
        const int i = (data.write - 1 - k + kScopeRing) & (kScopeRing - 1);
        const float l = data.l[(size_t) i], r = data.r[(size_t) i];
        const float s = (r - l) * 0.7071f * autoGain, m = (l + r) * 0.7071f * autoGain;
        const float x = cx + juce::jlimit (-1.0f, 1.0f, s) * rad;
        const float y = cy - juce::jlimit (-1.0f, 1.0f, m) * rad;
        g.fillRect (x, y, 1.5f, 1.5f);
    }

    // correlación
    auto bar = barArea.reduced (4.0f, 0.0f).withTrimmedTop (18.0f).withHeight (8.0f);
    g.setColour (Colours::textDim);
    g.setFont (font (10.0f, true, 0.1f));
    g.drawText (utf ("CORRELACI\xc3\x93N"), barArea.withHeight (16.0f), juce::Justification::centredLeft);
    const juce::Colour cc = correlation < 0.0f ? Colours::danger : (correlation < 0.3f ? Colours::warn : Colours::good);
    g.setColour (cc);
    g.drawText ((correlation >= 0.0f ? "+" : "") + juce::String (correlation, 2), barArea.withHeight (16.0f), juce::Justification::centredRight);

    g.setColour (Colours::panelHi);
    g.fillRoundedRectangle (bar, 4.0f);
    g.setGradientFill (juce::ColourGradient::horizontal (Colours::danger.withAlpha (0.6f), bar.getX(), Colours::good.withAlpha (0.6f), bar.getRight()));
    g.fillRoundedRectangle (bar.withTrimmedLeft (bar.getWidth() * 0.5f), 4.0f);
    const float mx = bar.getX() + (juce::jlimit (-1.0f, 1.0f, correlation) * 0.5f + 0.5f) * bar.getWidth();
    g.setColour (Colours::text);
    g.fillRoundedRectangle (mx - 2.0f, bar.getY() - 3.0f, 4.0f, bar.getHeight() + 6.0f, 2.0f);
    g.setColour (Colours::textDim);
    g.setFont (font (9.0f, false));
    g.drawText ("-1", bar.translated (0.0f, 10.0f), juce::Justification::left);
    g.drawText ("0", bar.translated (0.0f, 10.0f), juce::Justification::centred);
    g.drawText ("+1", bar.translated (0.0f, 10.0f), juce::Justification::right);
}

//==============================================================================
void LoudnessHistory::clear()
{
    shortTerm.fill (-100.0f);
    momentary.fill (-100.0f);
    write = 0;
}

void LoudnessHistory::push (float st, float m)
{
    shortTerm[(size_t) write] = st;
    momentary[(size_t) write] = m;
    write = (write + 1) % kHistory;
}

void LoudnessHistory::paint (juce::Graphics& g)
{
    const float w = (float) getWidth(), h = (float) getHeight() - 14.0f;
    constexpr float top = 0.0f, bottom = -36.0f;
    auto yFor = [&] (float l) { return (top - juce::jlimit (bottom, top, l)) / (top - bottom) * h; };

    g.setFont (font (10.0f, false));
    for (float l = top; l >= bottom; l -= 6.0f)
    {
        g.setColour (Colours::grid);
        g.drawHorizontalLine ((int) yFor (l), 28.0f, w);
        g.setColour (Colours::textDim);
        g.drawText (juce::String ((int) l), juce::Rectangle<float> (0.0f, juce::jmax (0.0f, yFor (l) - 6.0f), 26.0f, 12.0f), juce::Justification::right);
    }
    g.drawText ("-60 s", juce::Rectangle<float> (28.0f, h + 2.0f, 60.0f, 12.0f), juce::Justification::left);
    g.drawText ("ahora", juce::Rectangle<float> (w - 60.0f, h + 2.0f, 60.0f, 12.0f), juce::Justification::right);

    const float x0 = 30.0f, dx = (w - x0) / (float) (kHistory - 1);
    auto makePath = [&] (const std::array<float, kHistory>& d)
    {
        juce::Path p;
        bool drawing = false;
        for (int k = 0; k < kHistory; ++k)
        {
            const float v = d[(size_t) ((write + k) % kHistory)];
            const float x = x0 + dx * (float) k;
            if (v <= -70.0f) { drawing = false; continue; }
            if (! drawing) { p.startNewSubPath (x, yFor (v)); drawing = true; }
            else p.lineTo (x, yFor (v));
        }
        return p;
    };

    g.setColour (Colours::textDim.withAlpha (0.5f));
    g.strokePath (makePath (momentary), juce::PathStrokeType (1.0f));
    g.setColour (Colours::accent);
    g.strokePath (makePath (shortTerm), juce::PathStrokeType (2.0f));

    const float ty = yFor (target);
    juce::Path line, dash;
    line.startNewSubPath (x0, ty);
    line.lineTo (w, ty);
    const float pattern[] { 6.0f, 4.0f };
    juce::PathStrokeType (1.2f).createDashedStroke (dash, line, pattern, 2);
    g.setColour (Colours::accent2);
    g.fillPath (dash);
    g.setFont (font (10.0f, true, 0.06f));
    g.drawText ("OBJETIVO " + juce::String (target, 1) + " LUFS", juce::Rectangle<float> (x0 + 6.0f, ty - 15.0f, 200.0f, 12.0f), juce::Justification::left);

    g.setColour (Colours::accent);
    g.drawText ("CORTO PLAZO", juce::Rectangle<float> (w - 200.0f, 0.0f, 200.0f, 12.0f), juce::Justification::right);
    g.setColour (Colours::textDim);
    g.drawText (utf ("MOMENT\xc3\x81NEO"), juce::Rectangle<float> (w - 300.0f, 0.0f, 96.0f, 12.0f), juce::Justification::right);
}
} // namespace apogeo

//==============================================================================
ApogeoEditor::ApogeoEditor (ApogeoProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lnf);

    for (int i = 0; i < (int) apogeo::kTargets.size(); ++i)
        targetBox.addItem (apogeo::kTargets[(size_t) i].name, i + 1);
    addAndMakeVisible (targetBox);
    targetAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "target", targetBox);

    resetButton.setTooltip ("Reinicia el integrado, el LRA, los picos y el promedio del espectro");
    resetButton.onClick = [this]
    {
        proc.requestMeterReset();
        history.clear();
        avgPower.fill (0.0);
        avgCount = 0;
        peakHold = { -100.0f, -100.0f };
        spectrum.hasData = false;
    };
    addAndMakeVisible (resetButton);

    // historial: cada gesto (soltar el mouse) es un paso de deshacer
    undoButton.onClick = [this] { proc.undoManager.undo(); };
    redoButton.onClick = [this] { proc.undoManager.redo(); };
    undoButton.setTooltip (utf ("Deshace el \xc3\xbaltimo cambio del plugin"));
    redoButton.setTooltip ("Rehace lo deshecho");
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);

    // ventana de Hann y frecuencias de los puntos del espectro
    for (int i = 0; i < apogeo::kFftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) apogeo::kFftSize);
    for (int i = 0; i <= apogeo::kSpecPoints; ++i)
        spectrum.freqs[(size_t) i] = 20.0f * std::pow (1000.0f, (float) i / (float) apogeo::kSpecPoints);
    spectrum.live.fill (-120.0f);
    spectrum.average.fill (-120.0f);

    history.clear();
    peakBar = { -100.0f, -100.0f };
    peakHold = { -100.0f, -100.0f };
    popL.resize (4096);
    popR.resize (4096);

    addAndMakeVisible (spectrum);
    addAndMakeVisible (gonio);
    addAndMakeVisible (history);

    // módulos de la cadena (pestañas); la primera es el análisis automático
    moduleViews[0] = std::make_unique<apogeo::views::AnalysisView> (proc);
    moduleViews[1] = std::make_unique<apogeo::views::InputView> (proc);
    moduleViews[2] = std::make_unique<apogeo::views::EqView> (proc);
    moduleViews[3] = std::make_unique<apogeo::views::SuppressorView> (proc);
    moduleViews[4] = std::make_unique<apogeo::views::DynamicsView> (proc);
    moduleViews[5] = std::make_unique<apogeo::views::SaturationView> (proc);
    moduleViews[6] = std::make_unique<apogeo::views::StereoView> (proc);
    moduleViews[7] = std::make_unique<apogeo::views::LoudnessView> (proc);
    moduleViews[8] = std::make_unique<apogeo::views::ReferenceView> (proc);
    moduleViews[9] = std::make_unique<apogeo::views::OutputView> (proc);
    const char* tabNames[] { "AN\xc3\x81LISIS", "ENTRADA", "EQ", "SUPRESOR", "DIN\xc3\x81MICA", "SATURACI\xc3\x93N", "EST\xc3\x89REO", "LOUDNESS", "REFERENCIA", "SALIDA" };

    // EQ: puntos arrastrables sobre el espectro, sincronizados con la pestaña EQ
    auto* eqView = static_cast<apogeo::views::EqView*> (moduleViews[2].get());
    eqView->onSelect = [this] (int b) { spectrum.selectedNode = b; spectrum.repaint(); };
    spectrum.onSelect = [this, eqView] (int b) { eqView->select (b); showModule (2); };
    auto bandParam = [this] (int b, const char* n) { return proc.apvts.getParameter (ApogeoProcessor::bandParam (b, n)); };
    spectrum.onDragStart = [bandParam] (int b)
    {
        for (auto* n : { "freq", "gain" })
            if (auto* p = bandParam (b, n)) p->beginChangeGesture();
        if (auto* on = bandParam (b, "on"); on != nullptr && on->getValue() < 0.5f)
            on->setValueNotifyingHost (1.0f);
    };
    spectrum.onDrag = [bandParam] (int b, float f, float gdb)
    {
        if (auto* p = bandParam (b, "freq")) p->setValueNotifyingHost (p->convertTo0to1 (f));
        if (auto* p = bandParam (b, "gain")) p->setValueNotifyingHost (p->convertTo0to1 (gdb));
    };
    spectrum.onDragEnd = [bandParam] (int b)
    {
        for (auto* n : { "freq", "gain" })
            if (auto* p = bandParam (b, n)) p->endChangeGesture();
    };
    for (int i = 0; i < kNumModules; ++i)
    {
        addChildComponent (*moduleViews[(size_t) i]);
        auto& t = moduleTabs[(size_t) i];
        t.setButtonText (utf (tabNames[i]));
        t.setClickingTogglesState (true);
        t.setRadioGroupId (4201);
        t.onClick = [this, i] { if (moduleTabs[(size_t) i].getToggleState()) showModule (i); };
        addAndMakeVisible (t);
    }
    showModule (currentModule);

    copilotoButton.setClickingTogglesState (true);
    copilotoButton.setTooltip (utf ("Chat con Claude: ped\xc3\xad cambios en castellano y COPILOTO ajusta los par\xc3\xa1metros (con deshacer)"));
    copilotoButton.onClick = [this] { showCopiloto (copilotoButton.getToggleState()); };
    addAndMakeVisible (copilotoButton);

    setSize (1200, 860);
    startTimerHz (30);
}

ApogeoEditor::~ApogeoEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void ApogeoEditor::resized()
{
    readoutArea = kReadout;
    targetBox.setBounds (850, 18, 250, 28);
    resetButton.setBounds (1114, 18, 70, 28);
    undoButton.setBounds (600, 18, 84, 28);
    redoButton.setBounds (688, 18, 80, 28);
    copilotoButton.setBounds (430, 18, 150, 28);
    if (chat != nullptr)
        chat->setBounds (kSpecPanel.getX(), kSpecPanel.getY(), kGonioPanel.getRight() - kSpecPanel.getX(), kHistPanel.getBottom() - kSpecPanel.getY());
    for (int i = 0; i < kNumModules; ++i)
    {
        moduleTabs[(size_t) i].setBounds (kInputPanel.getX() + 14 + i * (1140 / kNumModules), kInputPanel.getY() + 8, 1140 / kNumModules - 8, 24);
        moduleViews[(size_t) i]->setBounds (kInputPanel.getX(), kInputPanel.getY() + 36, kInputPanel.getWidth(), 92);
    }
    spectrum.setBounds (kSpecPanel.reduced (14).withTrimmedTop (22));
    gonio.setBounds (kGonioPanel.reduced (14).withTrimmedTop (22));
    history.setBounds (kHistPanel.reduced (14).withTrimmedTop (22));
}

void ApogeoEditor::timerCallback()
{
    if (! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        proc.undoManager.beginNewTransaction();
    undoButton.setEnabled (proc.undoManager.canUndo());
    redoButton.setEnabled (proc.undoManager.canRedo());
    int fresh = 0;
    for (int n; (n = proc.popScope (popL.data(), popR.data(), (int) popL.size())) > 0;)
    {
        for (int i = 0; i < n; ++i)
        {
            scope.l[(size_t) scope.write] = popL[(size_t) i];
            scope.r[(size_t) scope.write] = popR[(size_t) i];
            scope.write = (scope.write + 1) & (apogeo::kScopeRing - 1);
        }
        fresh += n;
    }

    if (fresh > 0)
        updateSpectrum();

    gonio.correlation = proc.correlation.value.load();

    for (int ch = 0; ch < 2; ++ch)
    {
        const float db = orbita::gainToDb (proc.blockPeak[(size_t) ch].exchange (0.0f));
        peakBar[(size_t) ch] = juce::jmax (db, peakBar[(size_t) ch] - 1.2f);
        if (db >= peakHold[(size_t) ch]) { peakHold[(size_t) ch] = db; holdTicks[(size_t) ch] = 45; }
        else if (--holdTicks[(size_t) ch] <= 0) peakHold[(size_t) ch] = juce::jmax (peakBar[(size_t) ch], peakHold[(size_t) ch] - 0.6f);
    }

    history.target = proc.getTargetLufs();

    // curva de EQ (incluye el estado actual de las bandas dinámicas)
    {
        std::array<orbita::BandSettings, orbita::EqEngine::kBands> bands;
        proc.readBands (bands);
        const bool eqActive = proc.apvts.getRawParameterValue ("eq_on")->load() > 0.5f;
        const double sr = proc.currentSampleRate.load();
        for (int b = 0; b < orbita::EqEngine::kBands; ++b)
        {
            if (bands[(size_t) b].dynamic) bands[(size_t) b].gainDb = proc.eq.getDynamicGain (b);
            if (! eqActive) bands[(size_t) b].on = false;
        }
        for (int i = 0; i < apogeo::kSpecPoints; ++i)
        {
            const double fc = std::sqrt ((double) spectrum.freqs[(size_t) i] * spectrum.freqs[(size_t) i + 1]);
            double sum = 0.0;
            for (const auto& b : bands) sum += orbita::bandMagnitudeDb (b, fc, sr);
            spectrum.eqCurve[(size_t) i] = (float) sum;
        }
        proc.readBands (bands);
        for (int b = 0; b < orbita::EqEngine::kBands; ++b)
            spectrum.nodes[(size_t) b] = { bands[(size_t) b].freq, bands[(size_t) b].gainDb, bands[(size_t) b].on && eqActive };
    }
    if (++tick % 3 == 0 && fresh > 0)
        history.push (proc.loudness.shortTerm.load(), proc.loudness.momentary.load());

    repaint (readoutArea);
    moduleViews[(size_t) currentModule]->tick();
    spectrum.repaint();
    gonio.repaint();
    history.repaint();
}

void ApogeoEditor::updateSpectrum()
{
    using namespace apogeo;
    const int N = kFftSize;
    for (int k = 0; k < N; ++k)
    {
        const int i = (scope.write - N + k + kScopeRing) & (kScopeRing - 1);
        fftData[(size_t) k] = 0.5f * (scope.l[(size_t) i] + scope.r[(size_t) i]) * window[(size_t) k];
    }
    std::fill (fftData.begin() + N, fftData.end(), 0.0f);
    fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

    const float norm = 4.0f / (float) N;   // seno a 0 dBFS -> 0 dB (Hann, ganancia coherente 0,5)
    const double sr = proc.currentSampleRate.load();
    const double binHz = sr / N;
    auto powerAt = [&] (int b) { const float m = fftData[(size_t) juce::jlimit (0, N / 2, b)] * norm; return (double) m * m; };

    ++avgCount;
    const double alpha = juce::jmax (1.0 / avgCount, 1.0 / 300.0);   // ~10 s de memoria

    for (int i = 0; i < kSpecPoints; ++i)
    {
        const double f0 = spectrum.freqs[(size_t) i], f1 = spectrum.freqs[(size_t) i + 1];
        const double fc = std::sqrt (f0 * f1);
        const int b0 = (int) std::ceil (f0 / binHz), b1 = (int) std::floor (f1 / binHz);

        double pw = 0.0;
        if (b1 >= b0)
            for (int b = b0; b <= b1; ++b) pw = juce::jmax (pw, powerAt (b));
        else
        {
            const double pos = fc / binHz;
            const int lo = (int) std::floor (pos);
            const double frac = pos - lo;
            pw = powerAt (lo) * (1.0 - frac) + powerAt (lo + 1) * frac;
        }

        const float tilt = kTilt * (float) std::log2 (fc / 1000.0);
        const float db = (float) (10.0 * std::log10 (pw + 1.0e-20)) + tilt;
        auto& lv = spectrum.live[(size_t) i];
        lv = db > lv ? db : lv + 0.35f * (db - lv);

        avgPower[(size_t) i] += alpha * (pw - avgPower[(size_t) i]);
        spectrum.average[(size_t) i] = (float) (10.0 * std::log10 (avgPower[(size_t) i] + 1.0e-20)) + tilt;
    }
    spectrum.hasData = true;
}

//==============================================================================
void ApogeoEditor::paint (juce::Graphics& g)
{
    g.fillAll (Colours::bg);

    // logo: órbita con el punto en el apogeo
    {
        auto r = juce::Rectangle<float> (20.0f, 18.0f, 40.0f, 28.0f);
        g.setColour (Colours::accent.withAlpha (0.5f));
        g.drawEllipse (r, 1.6f);
        g.setColour (Colours::accent);
        g.fillEllipse (r.getRight() - 5.0f, r.getCentreY() - 4.0f, 8.0f, 8.0f);
        g.setColour (Colours::text);
        g.fillEllipse (r.getX() + 9.0f, r.getCentreY() - 3.0f, 6.0f, 6.0f);
    }
    g.setColour (Colours::text);
    g.setFont (font (28.0f, true, 0.12f));
    g.drawText ("APOGEO", juce::Rectangle<int> (72, 12, 170, 32), juce::Justification::centredLeft);
    g.setColour (Colours::accent);
    g.setFont (font (13.0f, true, 0.1f));
    g.drawText (".BYMATOO", juce::Rectangle<int> (236, 22, 100, 18), juce::Justification::centredLeft);
    g.setColour (Colours::textDim);
    g.setFont (font (10.0f, true, 0.14f));
    g.drawText (utf ("\xc3\x93RBITA \xc2\xb7 SUITE DE MASTERING"),
                juce::Rectangle<int> (73, 44, 420, 14), juce::Justification::centredLeft);
    g.drawText ("OBJETIVO", juce::Rectangle<int> (760, 18, 82, 28), juce::Justification::centredRight);

    panel (g, kSpecPanel.toFloat(), "ESPECTRO");
    panel (g, kGonioPanel.toFloat(), utf ("EST\xc3\x89REO"));
    panel (g, kHistPanel.toFloat(), "LOUDNESS EN EL TIEMPO");
    panel (g, kInputPanel.toFloat());

    if (g.clipRegionIntersects (readoutArea))
        paintReadouts (g, readoutArea.toFloat());
}

void ApogeoEditor::paintReadouts (juce::Graphics& g, juce::Rectangle<float> area)
{
    panel (g, area, "LOUDNESS");
    auto r = area.reduced (16.0f).withTrimmedTop (22.0f);

    const auto& L = proc.loudness;
    const float integ = L.integrated.load(), target = proc.getTargetLufs();
    const float tp = proc.truePeak.truePeakDb(), sp = proc.truePeak.samplePeakDb();
    const float ceiling = proc.getCeilingDb();
    const float mom = L.momentary.load();
    const bool valid = integ > -70.0f;

    // integrado
    g.setColour (Colours::textDim);
    g.setFont (font (10.0f, true, 0.12f));
    g.drawText ("INTEGRADO", r.removeFromTop (14.0f), juce::Justification::centredLeft);

    auto big = r.removeFromTop (60.0f);
    const float delta = integ - target;
    const juce::Colour ic = ! valid ? Colours::textDim
                          : (std::fabs (delta) <= 1.0f ? Colours::good : (std::fabs (delta) <= 3.0f ? Colours::warn : Colours::text));
    g.setColour (ic);
    g.setFont (font (54.0f, true));
    g.drawText (valid ? juce::String (integ, 1) : utf ("\xe2\x80\x94"), big.removeFromLeft (190.0f), juce::Justification::centredLeft);
    g.setColour (Colours::textDim);
    g.setFont (font (14.0f));
    g.drawText ("LUFS", big, juce::Justification::centredLeft);

    g.setFont (font (11.0f, false));
    g.drawText (utf ("Objetivo ") + juce::String (target, 1) + " LUFS"
                    + (valid ? utf ("  \xc2\xb7  \xce\x94 ") + fmt (delta) + " LU" : juce::String()),
                r.removeFromTop (16.0f), juce::Justification::centredLeft);
    r.removeFromTop (12.0f);

    // filas
    auto row = [&] (const juce::String& label, const juce::String& value, juce::Colour c = Colours::text)
    {
        auto line = r.removeFromTop (25.0f);
        g.setColour (Colours::stroke);
        g.drawHorizontalLine ((int) line.getBottom(), line.getX(), line.getRight());
        g.setColour (Colours::textDim);
        g.setFont (font (10.5f, true, 0.08f));
        g.drawText (label, line, juce::Justification::centredLeft);
        g.setColour (c);
        g.setFont (font (14.0f));
        g.drawText (value, line, juce::Justification::centredRight);
    };

    const float plr = valid ? tp - integ : -100.0f;
    row (utf ("MOMENT\xc3\x81NEO"), fmt (mom) + " LUFS");
    row ("CORTO PLAZO", fmt (L.shortTerm.load()) + " LUFS");
    row ("RANGO (LRA)", valid ? juce::String (L.lra.load(), 1) + " LU" : utf ("\xe2\x80\x94"));
    row (utf ("M\xc3\x81X. MOMENT\xc3\x81NEO"), fmt (L.maxMomentary.load()) + " LUFS");
    row (utf ("M\xc3\x81X. CORTO PLAZO"), fmt (L.maxShortTerm.load()) + " LUFS");
    row ("TRUE PEAK", fmt (tp) + " dBTP", tp > ceiling ? Colours::danger : Colours::text);
    row ("SAMPLE PEAK", fmt (sp) + " dBFS", sp >= -0.01f ? Colours::danger : Colours::text);
    row ("PLR (PICO / LOUDNESS)", valid ? juce::String (plr, 1) + " dB" : utf ("\xe2\x80\x94"),
         valid && plr < 6.0f ? Colours::warn : Colours::text);
    const double bpm = proc.hostBpm.load();
    row ("BPM (ABLETON)", bpm > 0.0 ? juce::String (bpm, 1) : utf ("\xe2\x80\x94"));

    // barras L/R
    r.removeFromTop (12.0f);
    for (int ch = 0; ch < 2; ++ch)
    {
        auto line = r.removeFromTop (16.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (10.0f));
        g.drawText (ch == 0 ? "L" : "R", line.removeFromLeft (14.0f), juce::Justification::centredLeft);
        auto bar = line.reduced (0.0f, 4.0f);
        g.setColour (Colours::panelHi);
        g.fillRoundedRectangle (bar, 3.0f);
        auto xFor = [&] (float db) { return bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f); };
        const float x = xFor (peakBar[(size_t) ch]);
        g.setGradientFill (juce::ColourGradient::horizontal (Colours::accent.withAlpha (0.7f), bar.getX(), Colours::accent, xFor (-6.0f)));
        g.fillRoundedRectangle (bar.withRight (juce::jmin (x, xFor (-1.0f))), 3.0f);
        if (x > xFor (-1.0f))
        {
            g.setColour (Colours::danger);
            g.fillRect (bar.withLeft (xFor (-1.0f)).withRight (x));
        }
        g.setColour (peakHold[(size_t) ch] > -1.0f ? Colours::danger : Colours::text);
        g.fillRect (xFor (peakHold[(size_t) ch]) - 1.0f, bar.getY() - 2.0f, 2.0f, bar.getHeight() + 4.0f);
        r.removeFromTop (2.0f);
    }
    {
        auto scale = r.removeFromTop (12.0f).withTrimmedLeft (14.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (9.0f, false));
        for (int db : { -48, -36, -24, -12, -6, 0 })
        {
            const float x = scale.getX() + scale.getWidth() * (float) (db + 48) / 48.0f;
            g.drawText (juce::String (db), juce::Rectangle<float> (x - 12.0f, scale.getY(), 24.0f, 12.0f), juce::Justification::centred);
        }
    }

    // avisos
    r.removeFromTop (14.0f);
    g.setColour (Colours::textDim);
    g.setFont (font (10.0f, true, 0.12f));
    g.drawText ("AVISOS", r.removeFromTop (16.0f), juce::Justification::centredLeft);

    struct Warn { juce::String text; juce::Colour colour; };
    std::vector<Warn> warns;
    const float corr = proc.correlation.value.load();
    const float dc = juce::jmax (std::fabs (proc.dcOffset[0].load()), std::fabs (proc.dcOffset[1].load()));

    // avisos finales de salida
    if (proc.isMonitoring())
        warns.push_back ({ utf ("Escuchando: ") + proc.monitoringDescription() + utf (". Apagalo antes de exportar"), Colours::danger });
    if (proc.apvts.getRawParameterValue ("mon_codec")->load() > 0.5f && proc.codecPeak.truePeakDb() > 0.0f)
        warns.push_back ({ utf ("En el c\xc3\xb3" "dec simulado pasa 0 dBTP: baj\xc3\xa1 el techo a -1 o menos"), Colours::warn });

    if (mom <= -70.0f && ! valid)
        warns.push_back ({ utf ("Esperando se\xc3\xb1" "al\xe2\x80\xa6"), Colours::textDim });
    if (tp > ceiling)
        warns.push_back ({ "True peak por encima del techo (" + juce::String (ceiling, 1) + " dBTP)", Colours::danger });
    if (sp >= -0.01f)
        warns.push_back ({ "Clipping: hay picos en 0 dBFS", Colours::danger });
    if (mom > -70.0f && corr < 0.0f)
        warns.push_back ({ utf ("Fase negativa: se pierde en mono"), Colours::danger });
    else if (mom > -70.0f && corr < 0.3f)
        warns.push_back ({ utf ("Est\xc3\xa9reo muy abierto: revis\xc3\xa1 el mono"), Colours::warn });
    if (dc > 0.002f)
        warns.push_back ({ "DC offset (" + juce::String (juce::roundToInt (orbita::gainToDb (dc))) + " dBFS)", Colours::warn });
    if (valid && delta < -3.0f)
        warns.push_back ({ "Por debajo del objetivo (" + fmt (delta) + " LU)", Colours::warn });
    else if (valid && delta > 1.0f)
        warns.push_back ({ "Por encima del objetivo (" + fmt (delta) + " LU)", Colours::warn });
    if (valid && plr < 6.0f)
        warns.push_back ({ "PLR bajo: el master puede estar aplastado", Colours::warn });
    if (const float gr = proc.grRecentDb.load(); gr > ApogeoProcessor::kLimiterMaxDb)
        warns.push_back ({ utf ("Riesgo de distorsi\xc3\xb3n: limitador -") + juce::String (gr, 1) + " dB", Colours::danger });
    else if (gr > ApogeoProcessor::kLimiterSoftDb)
        warns.push_back ({ "Limitador trabajando fuerte (-" + juce::String (gr, 1) + " dB)", Colours::warn });
    if (const float cg = proc.clipRecentDb.load(); cg > ApogeoProcessor::kClipMaxDb)
        warns.push_back ({ utf ("Riesgo de distorsi\xc3\xb3n: clipper -") + juce::String (cg, 1) + " dB", Colours::danger });
    else if (cg > ApogeoProcessor::kClipSoftDb)
        warns.push_back ({ "Clipper trabajando fuerte (-" + juce::String (cg, 1) + " dB)", Colours::warn });
    if (proc.loudAutoState.load() == 4)
        warns.push_back ({ "Auto loudness frenado: no llega al objetivo sin distorsionar", Colours::warn });
    if (warns.empty())
        warns.push_back ({ "Sin problemas detectados", Colours::good });

    for (const auto& w : warns)
    {
        if (r.getHeight() < 18.0f) break;
        auto line = r.removeFromTop (19.0f);
        g.setColour (w.colour);
        g.fillEllipse (line.getX(), line.getCentreY() - 3.0f, 6.0f, 6.0f);
        g.setFont (font (11.5f, false));
        g.drawText (w.text, line.withTrimmedLeft (14.0f), juce::Justification::centredLeft, true);
    }
}

void ApogeoEditor::showModule (int index)
{
    currentModule = juce::jlimit (0, kNumModules - 1, index);
    for (int i = 0; i < kNumModules; ++i)
    {
        moduleViews[(size_t) i]->setVisible (i == currentModule);
        moduleTabs[(size_t) i].setToggleState (i == currentModule, juce::dontSendNotification);
    }
}

void ApogeoEditor::showCopiloto (bool open)
{
    if (open && chat == nullptr)
    {
        using namespace orbita::ui;
        const orbita::copiloto::Palette pal { Colours::bg, Colours::panel, Colours::panelHi, Colours::stroke, Colours::text,
                                              Colours::textDim, Colours::accent, Colours::warn, Colours::danger };
        juce::StringArray examples;
        examples.add (utf ("m\xc3\xa1s fuerte para club sin perder el kick"));
        examples.add (utf ("que suene m\xc3\xa1s abierto arriba, sin que lastime"));
        examples.add (utf ("los graves est\xc3\xa1n embarrados, limpialos"));
        examples.add (utf ("dejalo listo para Spotify"));
        examples.add (utf ("\xc2\xbfpor qu\xc3\xa9 el PLR me da tan bajo?"));
        chat = std::make_unique<orbita::copiloto::ChatView> (proc.getCopiloto(), pal, examples);
        addChildComponent (*chat);
        resized();
    }
    if (chat != nullptr) chat->setVisible (open);
    spectrum.setVisible (! open);
    gonio.setVisible (! open);
    history.setVisible (! open);
    copilotoButton.setToggleState (open, juce::dontSendNotification);
    repaint();
}
