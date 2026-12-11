#include "Components.h"

namespace satelite::ui
{
void SatLnf::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                               juce::Slider::SliderStyle style, juce::Slider& s)
{
    using namespace juce;
    auto r = Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
    const float zero = (float) s.getPositionOfValue (juce::jlimit (s.getMinimum(), s.getMaximum(), 0.0));

    if (style == Slider::LinearVertical)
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
        juce::ColourGradient grad (C::danger, bar.getX(), dbToY (0.0f, bar), C::good, bar.getX(), dbToY (-30.0f, bar), false);
        grad.addColour (0.25, C::warn);
        g.setGradientFill (grad);
        g.fillRect (bar.withTop (dbToY (db, bar)));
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
    sub = juce::String (kLevels[(size_t) juce::jlimit (0, 1, s.level.load())]) + " - " + kTypes[(size_t) t].name;
    if (s.level.load() == kCanal && s.group.load() != kNinguno)
        sub << " - " << kGroups[(size_t) juce::jlimit (0, kNumGroups - 1, s.group.load())];
    if (! fader.isMouseButtonDown())
        fader.setValue (s.faderDb.load(), juce::dontSendNotification);
    muteBtn.setToggleState (s.muted.load(), juce::dontSendNotification);
    repaint();
}

void NetRow::resized()
{
    auto r = getLocalBounds().reduced (8, 6);
    muteBtn.setBounds (r.removeFromRight (30).withSizeKeepingCentre (30, 24));
    r.removeFromRight (72);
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

//==============================================================================
float SpectrumView::xForHz (double hz) const
{
    const double p = std::log (juce::jlimit (20.0, 20000.0, hz) / 20.0) / std::log (1000.0);
    return (float) (p * getWidth());
}

double SpectrumView::hzForX (float x) const { return 20.0 * std::pow (1000.0, x / juce::jmax (1, getWidth())); }

float SpectrumView::yForDb (float db) const
{
    const float p = juce::jlimit (0.0f, 1.0f, (db + 90.0f) / 90.0f);
    return getHeight() * (1.0f - p);
}

float SpectrumView::yForGain (float db) const
{
    const float p = juce::jlimit (-1.0f, 1.0f, db / 24.0f);
    return getHeight() * (0.5f - 0.45f * p);
}

void SpectrumView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (C::bg);
    g.fillRoundedRectangle (r, 6.0f);

    g.setFont (satk::ui::font (9.5f, false));
    for (double f : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        const float x = xForHz (f);
        g.setColour (C::grid);
        g.drawVerticalLine ((int) x, 0.0f, r.getBottom());
        g.setColour (C::textDim.withAlpha (0.7f));
        g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f), (int) x + 3, getHeight() - 14, 30, 12,
                    juce::Justification::left);
    }
    g.setColour (C::grid);
    g.drawHorizontalLine ((int) yForGain (0.0f), 0.0f, r.getRight());

    const auto& a = proc.analyzer;
    const double sr = proc.getSampleRateSafe();
    auto spectrumPath = [&] (bool longTerm)
    {
        juce::Path p;
        bool started = false;
        for (int x = 0; x < getWidth(); x += 2)
        {
            const double f0 = hzForX ((float) x), f1 = hzForX ((float) x + 2.0f);
            if (f1 > sr * 0.49) break;
            const double fc = std::sqrt (f0 * f1);
            const float tilt = 4.5f * (float) std::log2 (fc / 1000.0);
            float db = a.bandDb (f0, juce::jmax (f1, f0 + sr / dsp::Analyzer::kSize), longTerm) + tilt;
            const float y = yForDb (db);
            if (! started) { p.startNewSubPath ((float) x, y); started = true; }
            else p.lineTo ((float) x, y);
        }
        return p;
    };

    if (a.numFrames() > 0)
    {
        auto live = spectrumPath (false);
        juce::Path fill (live);
        fill.lineTo (r.getRight(), r.getBottom());
        fill.lineTo (0.0f, r.getBottom());
        fill.closeSubPath();
        g.setColour (C::accent2.withAlpha (0.16f));
        g.fillPath (fill);
        g.setColour (C::accent2.withAlpha (0.5f));
        g.strokePath (live, juce::PathStrokeType (1.0f));
        g.setColour (C::textDim.withAlpha (0.8f));
        g.strokePath (spectrumPath (true), juce::PathStrokeType (1.2f));
    }

    if (response)
    {
        juce::Path p;
        for (int x = 0; x < getWidth(); x += 2)
        {
            const double m = response (hzForX ((float) x));
            const float y = yForGain ((float) (20.0 * std::log10 (juce::jmax (1.0e-6, m))));
            if (x == 0) p.startNewSubPath ((float) x, y);
            else p.lineTo ((float) x, y);
        }
        g.setColour (C::accent);
        g.strokePath (p, juce::PathStrokeType (2.0f));
    }

    if (overlay) overlay (g, *this);

    g.setColour (C::stroke);
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
}
} // namespace satelite::ui
