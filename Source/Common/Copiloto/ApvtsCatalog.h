#pragma once

// COPILOTO · catálogo armado desde los parámetros del plugin, y aplicar/deshacer con fotos.

#include <juce_audio_processors/juce_audio_processors.h>
#include "CopilotoCore.h"

namespace orbita::copiloto
{
struct CatalogRules
{
    std::function<bool (const juce::String& id)> allow;   // qué parámetros puede tocar la IA
    std::function<void (ParamInfo&)> adjust;              // rangos más chicos o pasos por parámetro
};

inline std::vector<ParamInfo> catalogFromApvts (juce::AudioProcessorValueTreeState& apvts, const CatalogRules& rules,
                                                const juce::String& target = {})
{
    std::vector<ParamInfo> out;
    for (auto* p : apvts.processor.getParameters())
    {
        auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p);
        if (rp == nullptr) continue;
        const auto id = rp->getParameterID();
        if (rules.allow && ! rules.allow (id)) continue;
        ParamInfo info;
        info.target = target;
        info.id = id;
        info.name = rp->getName (60);
        info.unit = rp->getLabel();
        const auto& range = rp->getNormalisableRange();
        info.min = range.start;
        info.max = range.end;
        info.value = rp->convertFrom0to1 (rp->getValue());
        info.defaultValue = rp->convertFrom0to1 (rp->getDefaultValue());
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (rp)) { info.isChoice = true; info.choices = c->choices; }
        else if (dynamic_cast<juce::AudioParameterBool*> (rp) != nullptr) { info.isChoice = true; info.choices = { "apagado", "prendido" }; }
        else if (dynamic_cast<juce::AudioParameterInt*> (rp) != nullptr) info.isChoice = true;
        else if (info.unit.startsWith ("dB")) info.maxStep = 6.0f;
        if (rules.adjust) rules.adjust (info);
        out.push_back (std::move (info));
    }
    return out;
}

// Pone un parámetro en un valor real (notifica al host: Ableton lo ve y lo puede grabar)
inline void setParamValue (juce::AudioProcessorValueTreeState& apvts, const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
    {
        const float v = p->convertTo0to1 (value);
        if (std::fabs (p->getValue() - v) < 1.0e-7f) return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (v);
        p->endChangeGesture();
    }
}

// Fotos de los cambios del copiloto en un solo plugin: aplicar y deshacer
class ParamHistory
{
public:
    bool apply (juce::AudioProcessorValueTreeState& apvts, const std::vector<Applied>& changes)
    {
        std::vector<std::pair<juce::String, float>> before;
        for (auto& c : changes)
        {
            if (apvts.getParameter (c.id) == nullptr) continue;
            before.push_back ({ c.id, apvts.getRawParameterValue (c.id)->load() });
        }
        if (before.empty()) return false;
        for (auto& c : changes) setParamValue (apvts, c.id, c.after);
        stack.push_back (std::move (before));
        if (stack.size() > 30) stack.erase (stack.begin());
        return true;
    }

    bool undo (juce::AudioProcessorValueTreeState& apvts)
    {
        if (stack.empty()) return false;
        auto last = std::move (stack.back());
        stack.pop_back();
        for (auto it = last.rbegin(); it != last.rend(); ++it) setParamValue (apvts, it->first, it->second);
        return true;
    }

    bool canUndo() const { return ! stack.empty(); }

private:
    std::vector<std::vector<std::pair<juce::String, float>>> stack;
};
} // namespace orbita::copiloto
