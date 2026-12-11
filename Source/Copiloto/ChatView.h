#pragma once

// COPILOTO · pantalla del chat (la misma en APOGEO y SATELITE; cada uno pasa sus colores).

#include <juce_gui_basics/juce_gui_basics.h>
#include "Copiloto.h"

namespace orbita::copiloto
{
struct Palette
{
    juce::Colour bg, panel, panelHi, stroke, text, dim, accent, warn, error;
};

//==============================================================================
class Transcript : public juce::Component
{
public:
    Transcript (Engine& e, const Palette& p) : engine (e), pal (p) {}

    juce::StringArray examples;   // pedidos de ejemplo (se muestran con la charla vacía)

    int layout (int width)
    {
        width = juce::jmax (200, width);
        items.clear();
        int y = 8;
        const auto& lines = engine.getLines();
        if (lines.empty())
        {
            juce::AttributedString a;
            a.append (utf ("Pedile cambios en castellano. Ejemplos:\n"), font (14.0f, true), pal.text);
            for (auto& ex : examples) a.append (utf ("\xe2\x80\xa2 ") + ex + "\n", font (13.5f), pal.dim);
            a.append (utf ("\nCOPILOTO lee el an\xc3\xa1lisis y los par\xc3\xa1metros, decide qu\xc3\xa9 cambiar dentro de l\xc3\xadmites de seguridad y te muestra el antes y despu\xc3\xa9s. "
                           "Todo se deshace con un clic. Nunca toca el audio en tiempo real."), font (12.5f), pal.dim);
            y = addItem (a, y, width, false, pal.bg);
        }
        for (auto& l : lines)
        {
            juce::AttributedString a;
            auto col = pal.text;
            juce::String who;
            switch (l.kind)
            {
                case Line::user:      who = "VOS"; break;
                case Line::assistant: who = "COPILOTO"; col = pal.text; break;
                case Line::info:      who = ""; col = pal.dim; break;
                case Line::error:     who = ""; col = pal.error; break;
            }
            if (who.isNotEmpty()) a.append (who + "\n", font (11.5f, true), l.kind == Line::user ? pal.dim : pal.accent);
            a.append (l.text, font (14.0f), col);
            if (! l.changes.empty())
            {
                const juce::String head = l.awaitingApproval ? utf ("\n\nPLAN (esperando tu OK: APLICAR o CANCELAR)\n")
                                        : ! l.applied ? utf ("\n\nPLAN (cancelado)\n")
                                        : l.undone ? utf ("\n\nCAMBIOS (DESHECHOS)\n") : utf ("\n\nCAMBIOS\n");
                a.append (head, font (11.5f, true), l.undone || ! l.applied ? pal.dim : (l.awaitingApproval ? pal.warn : pal.accent));
                for (auto& c : l.changes)
                {
                    const auto c1 = l.undone ? pal.dim : pal.text;
                    a.append ((c.target.isNotEmpty() ? c.target + utf (" \xc2\xb7 ") :juce::String()) + c.name + ":  ", font (13.0f, true), c1);
                    a.append (c.beforeText + utf ("  \xe2\x86\x92  ") + c.afterText, font (13.0f), c1);
                    if (c.limited) a.append (utf ("  (recortado por seguridad)"), font (12.0f), pal.warn);
                    if (c.reason.isNotEmpty()) a.append (utf ("\n     ") + c.reason, font (12.0f), pal.dim);
                    a.append ("\n", font (6.0f), c1);
                }
            }
            for (auto& r : l.rejected)
                a.append ((l.changes.empty() ? "\n\n" : "\n") + utf ("No aplicado: ") + (r.target.isNotEmpty() ? r.target + "/" : juce::String()) + r.id + " (" + r.why + ")",
                          font (12.0f), pal.warn);
            if (! l.details.isEmpty())
            {
                a.append (utf ("\n\nVERIFICACI\xc3\x93N\n"), font (11.5f, true), pal.accent);
                for (auto& d : l.details)
                    a.append (d + "\n", font (12.5f), d.startsWith ("FALLA") || d.startsWith ("No ") || d.startsWith ("Ojo") ? pal.warn : pal.text);
            }
            y = addItem (a, y, width, l.kind == Line::user || l.kind == Line::assistant,
                         l.kind == Line::user ? pal.panelHi : pal.panel);
        }
        if (engine.isBusy())
        {
            juce::AttributedString a;
            a.append (utf ("COPILOTO est\xc3\xa1 pensando..."), font (13.0f), pal.dim);
            y = addItem (a, y, width, false, pal.bg);
        }
        setSize (width, y + 8);
        return y + 8;
    }

    void paint (juce::Graphics& g) override
    {
        for (auto& it : items)
        {
            if (it.boxed)
            {
                g.setColour (it.fill);
                g.fillRoundedRectangle (it.box.toFloat(), 6.0f);
                g.setColour (pal.stroke);
                g.drawRoundedRectangle (it.box.toFloat().reduced (0.5f), 6.0f, 1.0f);
            }
            it.layout.draw (g, it.box.reduced (12, 9).toFloat());
        }
    }

private:
    struct Item { juce::TextLayout layout; juce::Rectangle<int> box; bool boxed; juce::Colour fill; };

    static juce::Font font (float h, bool bold = false)
    {
        return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
    }

    int addItem (juce::AttributedString& a, int y, int width, bool boxed, juce::Colour fill)
    {
        a.setWordWrap (juce::AttributedString::byWord);
        Item it;
        it.layout.createLayout (a, (float) (width - 24 - 16));
        const int h = (int) std::ceil (it.layout.getHeight()) + 18;
        it.box = { 8, y, width - 16, h };
        it.boxed = boxed;
        it.fill = fill;
        items.push_back (std::move (it));
        return y + h + 8;
    }

    Engine& engine;
    Palette pal;
    std::vector<Item> items;
};

//==============================================================================
class ChatView : public juce::Component
{
public:
    ChatView (Engine& e, const Palette& p, const juce::StringArray& examples) : engine (e), pal (p), transcript (e, p)
    {
        transcript.examples = examples;
        view.setViewedComponent (&transcript, false);
        view.setScrollBarsShown (true, false);
        addAndMakeVisible (view);

        input.setMultiLine (false);
        input.setReturnKeyStartsNewLine (false);
        input.setTextToShowWhenEmpty (utf ("Escrib\xc3\xad tu pedido (por ejemplo: m\xc3\xa1s fuerte para club sin perder el kick)"), pal.dim);
        input.onReturnKey = [this] { sendNow(); };
        styleEditor (input);
        addAndMakeVisible (input);

        sendBtn.onClick = [this] { sendNow(); };
        undoBtn.onClick = [this] { engine.undo(); };
        newBtn.onClick = [this] { engine.newChat(); };
        configBtn.onClick = [this] { showConfig (! configOpen); };
        approveBtn.onClick = [this] { engine.decide (true); };
        rejectBtn.onClick = [this] { engine.decide (false); };
        for (auto* b : { &sendBtn, &undoBtn, &newBtn, &configBtn }) addAndMakeVisible (b);
        addChildComponent (approveBtn);
        addChildComponent (rejectBtn);
        confirmBox.setButtonText (utf ("Confirmar antes de aplicar: mostrar el plan y esperar mi OK"));
        confirmBox.setColour (juce::ToggleButton::textColourId, pal.text);
        confirmBox.setColour (juce::ToggleButton::tickColourId, pal.accent);

        // configuración
        keyEd.setPasswordCharacter ((juce::juce_wchar) 0x2022);
        keyEd.setTextToShowWhenEmpty ("sk-ant-...", pal.dim);
        styleEditor (keyEd);
        modelBox.addItem ("Claude Opus 5.5 (el mejor criterio)", 1);
        modelBox.addItem (utf ("Claude Sonnet 5.5 (m\xc3\xa1s r\xc3\xa1pido y barato)"), 2);
        modelBox.addItem (utf ("Claude Haiku 5.5 (el m\xc3\xa1s barato)"), 3);
        effortBox.addItem (utf ("R\xc3\xa1pido"), 1);
        effortBox.addItem ("Normal", 2);
        effortBox.addItem ("Profundo", 3);
        saveBtn.onClick = [this] { saveConfig(); };
        cancelBtn.onClick = [this] { showConfig (false); };
        for (auto* c : std::initializer_list<juce::Component*> { &keyEd, &modelBox, &effortBox, &confirmBox, &saveBtn, &cancelBtn })
            addChildComponent (c);

        engine.onChange = [this] { refresh (true); };
        refresh (false);   // sin key no se abre nada solo: COPILOTO es opcional
    }

    ~ChatView() override { engine.onChange = nullptr; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (pal.bg);
        g.setColour (pal.panel);
        g.fillRoundedRectangle (view.getBounds().toFloat().expanded (2.0f), 6.0f);
        g.setColour (pal.dim);
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        const auto& s = engine.getSettings();
        const juce::String status = s.hasKey() ? utf ("Modelo: ") + modelLabel (s.model) + utf ("  \xc2\xb7  key ") + s.maskedKey()
                                               : utf ("Opcional: sin API key el plugin funciona igual");
        g.drawText (status, statusArea, juce::Justification::centredLeft);

        if (configOpen)
        {
            g.setColour (pal.bg.withAlpha (0.94f));
            g.fillRect (configArea);
            g.setColour (pal.stroke);
            g.drawRoundedRectangle (configArea.toFloat().reduced (1.0f), 6.0f, 1.0f);
            g.setColour (pal.text);
            g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
            g.drawText (utf ("CONFIGURAR COPILOTO"), configArea.withHeight (40).reduced (16, 0), juce::Justification::centredLeft);
            g.setFont (juce::Font (juce::FontOptions (12.5f)));
            g.setColour (pal.dim);
            auto r = configArea.reduced (16, 0);
            g.drawText ("API key de Claude", r.withY (keyEd.getY() - 20).withHeight (18), juce::Justification::centredLeft);
            g.drawText ("Modelo", r.withY (modelBox.getY() - 20).withHeight (18), juce::Justification::centredLeft);
            g.drawText ("Profundidad", r.withY (effortBox.getY() - 20).withHeight (18), juce::Justification::centredLeft);
            g.drawFittedText (utf ("La key se guarda solo en tu usuario de Windows (AppData\\ORBITA\\copiloto.json), nunca en el proyecto de Ableton. "
                                   "La consegu\xc3\xads en console.anthropic.com. Cada pedido se cobra en tu cuenta de la API seg\xc3\xban el modelo."),
                              r.withY (saveBtn.getBottom() + 10).withHeight (48), juce::Justification::topLeft, 3);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (34);
        configBtn.setBounds (top.removeFromRight (120).reduced (2, 3));
        newBtn.setBounds (top.removeFromRight (124).reduced (2, 3));
        undoBtn.setBounds (top.removeFromRight (110).reduced (2, 3));
        statusArea = top.reduced (4, 0);
        auto bottom = r.removeFromBottom (40);
        sendBtn.setBounds (bottom.removeFromRight (110).reduced (2, 4));
        if (engine.hasPendingApproval())
        {
            rejectBtn.setBounds (bottom.removeFromRight (110).reduced (2, 4));
            approveBtn.setBounds (bottom.removeFromRight (110).reduced (2, 4));
        }
        input.setBounds (bottom.reduced (2, 4));
        view.setBounds (r.reduced (2, 6));
        relayout (false);

        configArea = getLocalBounds().withSizeKeepingCentre (juce::jmin (520, getWidth() - 20), 370);
        auto c = configArea.reduced (16, 0);
        c.removeFromTop (64);
        keyEd.setBounds (c.removeFromTop (30));
        c.removeFromTop (28);
        modelBox.setBounds (c.removeFromTop (28));
        c.removeFromTop (28);
        effortBox.setBounds (c.removeFromTop (28).withWidth (200));
        c.removeFromTop (10);
        confirmBox.setBounds (c.removeFromTop (26));
        c.removeFromTop (8);
        auto row = c.removeFromTop (30);
        saveBtn.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (8);
        cancelBtn.setBounds (row.removeFromLeft (120));
    }

    void showConfig (bool open)
    {
        configOpen = open;
        if (open)
        {
            const auto& s = engine.getSettings();
            keyEd.setText (s.apiKey, false);
            modelBox.setSelectedId (s.model == "claude-sonnet-5-5" ? 2 : s.model == "claude-haiku-5-5" ? 3 : 1, juce::dontSendNotification);
            effortBox.setSelectedId (s.effort == "low" ? 1 : s.effort == "high" ? 3 : 2, juce::dontSendNotification);
            confirmBox.setToggleState (s.confirm, juce::dontSendNotification);
        }
        for (auto* c : std::initializer_list<juce::Component*> { &keyEd, &modelBox, &effortBox, &confirmBox, &saveBtn, &cancelBtn })
            c->setVisible (open);
        // los hijos se pintan encima del fondo: con la configuración abierta se esconde la charla
        for (auto* c : std::initializer_list<juce::Component*> { &view, &input, &sendBtn, &undoBtn, &newBtn })
            c->setVisible (! open);
        cancelBtn.setEnabled (engine.getSettings().hasKey());
        repaint();
    }

private:
    static juce::String modelLabel (const juce::String& m)
    {
        if (m == "claude-sonnet-5-5") return "Sonnet 5.5";
        if (m == "claude-haiku-5-5")  return "Haiku 5.5";
        if (m == "claude-opus-5-5")   return "Opus 5.5";
        return m;
    }

    void styleEditor (juce::TextEditor& e)
    {
        e.setFont (juce::Font (juce::FontOptions (14.0f)));
        e.setColour (juce::TextEditor::backgroundColourId, pal.panelHi);
        e.setColour (juce::TextEditor::textColourId, pal.text);
        e.setColour (juce::TextEditor::outlineColourId, pal.stroke);
        e.setColour (juce::TextEditor::focusedOutlineColourId, pal.accent);
        e.setIndents (8, 7);
    }

    void saveConfig()
    {
        Settings s = engine.getSettings();
        s.apiKey = keyEd.getText().trim();
        const int m = modelBox.getSelectedId();
        s.model = m == 2 ? "claude-sonnet-5-5" : m == 3 ? "claude-haiku-5-5" : "claude-opus-5-5";
        const int e = effortBox.getSelectedId();
        s.effort = e == 1 ? "low" : e == 3 ? "high" : "medium";
        s.confirm = confirmBox.getToggleState();
        engine.saveSettings (s);
        showConfig (false);
    }

    void sendNow()
    {
        const auto t = input.getText();
        if (t.trim().isEmpty() || engine.isBusy()) return;
        input.clear();
        engine.send (t);
    }

    void refresh (bool scrollToEnd)
    {
        relayout (scrollToEnd);
        const bool busy = engine.isBusy();
        sendBtn.setEnabled (! busy);
        sendBtn.setButtonText (busy ? "..." : "ENVIAR");
        undoBtn.setEnabled (! busy && engine.canUndo());
        newBtn.setEnabled (! busy);
        const bool pending = engine.hasPendingApproval() && ! configOpen;
        if (pending != approveBtn.isVisible()) { approveBtn.setVisible (pending); rejectBtn.setVisible (pending); resized(); }
        repaint();
    }

    void relayout (bool scrollToEnd)
    {
        const int w = view.getWidth() - view.getScrollBarThickness();
        if (w <= 0) return;
        const int h = transcript.layout (w);
        if (scrollToEnd) view.setViewPosition (0, juce::jmax (0, h - view.getHeight()));
        transcript.repaint();
    }

    Engine& engine;
    Palette pal;
    Transcript transcript;
    juce::Viewport view;
    juce::TextEditor input, keyEd;
    juce::ComboBox modelBox, effortBox;
    juce::TextButton sendBtn { "ENVIAR" }, undoBtn { "DESHACER" }, newBtn { "CHARLA NUEVA" }, configBtn { "CONFIGURAR" },
                     saveBtn { "GUARDAR" }, cancelBtn { "CANCELAR" }, approveBtn { "APLICAR" }, rejectBtn { "CANCELAR" };
    juce::ToggleButton confirmBox;
    juce::Rectangle<int> statusArea, configArea;
    bool configOpen = false;
};
} // namespace orbita::copiloto
