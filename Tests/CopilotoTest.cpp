// COPILOTO (Etapa 3): límites de seguridad, armado del pedido a la API, lectura de respuestas,
// charla completa con una API simulada (sin red ni API key), deshacer, y captura del chat.
#include <juce_gui_basics/juce_gui_basics.h>
#include "../Source/Common/Copiloto/ChatView.h"

using namespace orbita::copiloto;

static int failures = 0;
static void check (const char* what, bool ok)
{
    std::printf ("[%s] %s\n", ok ? " OK " : "FAIL", what);
    if (! ok) ++failures;
}

static std::vector<ParamInfo> testCatalog (float gain = 0.0f)
{
    std::vector<ParamInfo> c;
    ParamInfo g; g.id = "eq_gain"; g.name = "EQ ganancia"; g.unit = "dB"; g.min = -6.0f; g.max = 6.0f; g.value = gain; g.maxStep = 6.0f; g.defaultValue = 0.0f;
    ParamInfo m; m.id = "sat_mode"; m.name = "Modo"; m.isChoice = true; m.min = 0.0f; m.max = 2.0f; m.value = 0.0f; m.choices = { "cinta", "valvula", "transistor" }; m.defaultValue = 0.0f;
    ParamInfo t; t.id = "ceiling"; t.name = "Techo"; t.unit = "dBTP"; t.min = -3.0f; t.max = -0.1f; t.value = -1.0f; t.maxStep = 6.0f; t.defaultValue = -1.0f;
    ParamInfo f; f.target = "Bajo"; f.id = "fader"; f.name = "Fader"; f.unit = "dB"; f.min = -30.0f; f.max = 6.0f; f.value = -4.0f; f.maxStep = 6.0f; f.defaultValue = 0.0f;
    c.push_back (g); c.push_back (m); c.push_back (t); c.push_back (f);
    return c;
}

static juce::String toolReply (const juce::String& id, const juce::String& changesJson, const juce::String& stop = "tool_use")
{
    return R"({"id":"msg_1","type":"message","role":"assistant","model":"claude-opus-5-5","content":[)"
           R"({"type":"thinking","thinking":"","signature":"abc"},)"
           R"({"type":"text","text":"Dale, lo ajusto."},)"
           R"({"type":"tool_use","id":")" + id + R"(","name":"aplicar_cambios","input":{"explicacion":"Subo brillo y protejo el techo.","cambios":)" + changesJson + R"(}}],)"
           R"("stop_reason":")" + stop + R"(","usage":{"input_tokens":10,"output_tokens":10}})";
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;

    // ===== Límites de seguridad =====
    {
        std::printf ("\n=== Limites de seguridad ===\n");
        const auto cat = testCatalog (2.0f);
        std::vector<Change> ch {
            { "", "eq_gain", 15.0f, "mas brillo" },     // rango +-6 -> 6
            { "", "sat_mode", 1.6f, "" },               // opción: se redondea a 2
            { "", "ceiling", 0.0f, "" },                // techo: nunca por encima de -0.1
            { "", "inventado", 1.0f, "" },              // no está en el catálogo
            { "bajo", "fader", -20.0f, "" },            // paso máximo 6 dB: -4 -> -10 (instancia sin mayúsculas)
            { "", "fader", 0.0f, "" },                  // sin instancia y el id existe una sola vez: vale
            { "", "eq_gain", 5.0f, "otra vez" },        // repetido: vale el último
        };
        const auto v = validate (ch, cat);
        auto find = [&v] (const char* id) -> const Applied* { for (auto& a : v.applied) if (a.id == id) return &a; return nullptr; };
        const auto* g = find ("eq_gain");
        check ("EQ: queda en el rango (+6 max) y vale el ultimo pedido (5 dB)", g != nullptr && std::abs (g->after - 5.0f) < 1e-4f && g->reason == "otra vez");
        const auto* m = find ("sat_mode");
        check ("opcion redondeada a entero (2)", m != nullptr && m->after == 2.0f && m->afterText == "transistor");
        const auto* t = find ("ceiling");
        check ("techo recortado a -0.1 dBTP", t != nullptr && std::abs (t->after + 0.1f) < 1e-4f && t->limited);
        const auto* f = find ("fader");
        check ("fader: paso maximo 6 dB respetado", f != nullptr && std::abs (f->after - 0.0f) < 1e-4f);
        bool rejectedUnknown = false;
        for (auto& r : v.rejected) if (r.id == "inventado") rejectedUnknown = true;
        check ("parametro inexistente rechazado", rejectedUnknown);
        check ("antes/despues con unidades", g != nullptr && g->beforeText == "2.00 dB" && g->afterText == "5.00 dB");

        std::vector<Change> many;
        for (int i = 0; i < 60; ++i) many.push_back ({ "", "eq_gain", (float) (i % 5), "" });
        const auto vm = validate (many, cat);
        check ("maximo 40 cambios por pedido", vm.rejected.size() >= 20);
        const auto nan = validate ({ { "", "eq_gain", std::numeric_limits<float>::quiet_NaN(), "" } }, cat);
        check ("valor NaN rechazado", nan.applied.empty() && nan.rejected.size() == 1);
    }

    // ===== Pedido a la API =====
    {
        std::printf ("\n=== Pedido ===\n");
        Settings s; s.apiKey = "sk-ant-test"; s.model = "claude-opus-5-5"; s.effort = "medium";
        juce::Array<juce::var> msgs;
        msgs.add (message ("user", { textBlock ("hola") }));
        const auto body = juce::JSON::parse (buildRequestBody (s, systemPrompt ("Test"), msgs));
        check ("modelo", body["model"].toString() == "claude-opus-5-5");
        check ("herramienta estricta aplicar_cambios", body["tools"][0]["name"].toString() == "aplicar_cambios" && (bool) body["tools"][0]["strict"]);
        check ("esquema sin propiedades extra", ! (bool) body["tools"][0]["input_schema"]["additionalProperties"]);
        check ("tool_choice auto (no forzado)", body["tool_choice"]["type"].toString() == "auto");
        check ("effort en output_config", body["output_config"]["effort"].toString() == "medium");
        check ("fallbacks por defecto", body["fallbacks"].toString() == "default");
        check ("sin thinking explicito (Opus 5.5 lo maneja solo)", ! body.getDynamicObject()->hasProperty ("thinking"));
        check ("max_tokens 16000", (int) body["max_tokens"] == 16000);
        check ("system en castellano", body["system"].toString().contains ("COPILOTO"));
        check ("key enmascarada", s.maskedKey() == "sk-ant-...test" || s.maskedKey() == "****");
    }

    // ===== Respuestas =====
    {
        std::printf ("\n=== Respuestas ===\n");
        auto r = parseReply (200, toolReply ("toolu_1", R"([{"instancia":"","parametro":"eq_gain","valor":2.5,"motivo":"brillo"},{"instancia":"Bajo","parametro":"fader","valor":"-6","motivo":"lugar al kick"}])"));
        check ("respuesta con herramienta leida", r.ok && r.toolUseId == "toolu_1" && r.changes.size() == 2);
        check ("valor numerico y valor en texto", r.changes.size() == 2 && std::abs (r.changes[0].value - 2.5f) < 1e-4f && std::abs (r.changes[1].value + 6.0f) < 1e-4f);
        check ("explicacion y texto", r.explanation.startsWith ("Subo") && r.text == "Dale, lo ajusto.");
        check ("contenido guardado tal cual (con thinking)", r.assistantContent.size() == 3);

        const auto e401 = parseReply (401, R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})");
        check ("401: key invalida", ! e401.ok && e401.error.contains ("API key"));
        const auto e0 = parseReply (0, {});
        check ("sin conexion", ! e0.ok && e0.error.isNotEmpty());
        const auto e529 = parseReply (529, R"({"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}})");
        check ("529: saturada", ! e529.ok && e529.error.contains ("saturada"));
        const auto ref = parseReply (200, R"({"content":[],"stop_reason":"refusal","stop_details":{"type":"refusal"}})");
        check ("refusal: no aplica nada", ! ref.ok && ref.changes.empty());
        const auto cut = parseReply (200, toolReply ("toolu_2", R"([{"instancia":"","parametro":"eq_gain","valor":1,"motivo":""}])", "max_tokens"));
        check ("cortada por max_tokens con herramienta: no aplica nada", ! cut.ok && cut.changes.empty());
        const auto bad = parseReply (200, "esto no es json");
        check ("respuesta ilegible", ! bad.ok);
    }

    // ===== Charla completa con API simulada =====
    std::vector<juce::String> bodies;
    int applies = 0, undos = 0;
    float gainNow = 0.0f;
    juce::String lastLabel;
    Host host;
    host.role = "Plugin de prueba.";
    host.context = [] { return juce::String ("Integrado -9.0 LUFS"); };
    host.catalog = [&gainNow] { return testCatalog (gainNow); };
    host.apply = [&] (const std::vector<Applied>& ch, const juce::String& label)
    {
        ++applies; lastLabel = label;
        for (auto& c : ch) if (c.id == "eq_gain") gainNow = c.after;
        return true;
    };
    host.undo = [&] { ++undos; gainNow = 0.0f; return true; };

    int step = 0;
    Transport mock = [&] (const Settings&, const juce::String& body, juce::String& resp, Connection&)
    {
        bodies.push_back (body);
        ++step;
        if (step == 1) { resp = toolReply ("toolu_A", R"([{"instancia":"","parametro":"eq_gain","valor":9,"motivo":"mas brillo"},{"instancia":"","parametro":"nada","valor":1,"motivo":""}])"); return 200; }
        if (step == 2) { resp = R"({"content":[{"type":"text","text":"Sin internet."}],"stop_reason":"end_turn"})"; return 0; }
        resp = R"({"content":[{"type":"text","text":"Quedo en +6 dB, el maximo seguro."}],"stop_reason":"end_turn"})";
        return 200;
    };

    {
        std::printf ("\n=== Charla (API simulada) ===\n");
        Engine e (host, mock);
        Settings s; s.apiKey = "sk-ant-test";
        e.setSettingsForTest (s);

        e.send (juce::String::fromUTF8 ("m\xc3\xa1s brillo"));
        check ("termina el pedido", e.waitIdle (5000));
        check ("se aplico una vez", applies == 1);
        check ("EQ recortada a +6 (pidio +9)", std::abs (gainNow - 6.0f) < 1e-4f);
        const auto first = juce::JSON::parse (bodies[0]);
        const auto firstText = first["messages"][0]["content"][0]["text"].toString();
        check ("primer pedido: contexto, definiciones y pedido", firstText.contains ("Integrado -9.0 LUFS") && firstText.contains ("Definiciones")
                                                                 && firstText.contains (juce::String::fromUTF8 ("Pedido: m\xc3\xa1s brillo")));
        check ("valores en default no se mandan", ! firstText.contains ("sat_mode=") && firstText.contains ("fader=-4.00"));
        const auto& lines = e.getLines();
        check ("charla: pedido + respuesta con cambios", lines.size() == 2 && lines[1].changes.size() == 1 && lines[1].changes[0].limited);
        check ("cambio rechazado visible", lines.size() == 2 && lines[1].rejected.size() == 1);
        check ("etiqueta para deshacer", lastLabel.startsWith ("COPILOTO: "));

        e.send ("y ahora?");   // sin conexión
        e.waitIdle (5000);
        check ("sin conexion: aviso y nada aplicado", e.getLines().back().kind == Line::error && applies == 1);

        e.send ("y ahora?");
        e.waitIdle (5000);
        const auto third = juce::JSON::parse (bodies[2]);
        const auto* m3 = third["messages"].getArray();
        check ("historial: usuario, asistente, usuario", m3 != nullptr && m3->size() == 3 && (*m3)[1]["role"].toString() == "assistant");
        check ("el asistente se devuelve tal cual (thinking incluido)", m3 != nullptr && (*m3)[1]["content"].size() == 3);
        const auto& c3 = (*m3)[2]["content"];
        check ("resultado de la herramienta primero, con el mismo id", c3[0]["type"].toString() == "tool_result" && c3[0]["tool_use_id"].toString() == "toolu_A"
                                                                     && c3[0]["content"].toString().contains ("recortado"));
        check ("definiciones no se repiten", ! c3[1]["text"].toString().contains ("Definiciones"));
        check ("respuesta de texto sin cambios", e.getLines().back().kind == Line::assistant && e.getLines().back().changes.empty());

        check ("se puede deshacer", e.canUndo());
        check ("deshacer", e.undo() && undos == 1 && gainNow == 0.0f);
        check ("no se deshace dos veces", ! e.canUndo());

        // captura del chat
        const Palette pal { juce::Colour (0xff0a0c10), juce::Colour (0xff11151b), juce::Colour (0xff181d25), juce::Colour (0xff232a35),
                            juce::Colour (0xffe9edf2), juce::Colour (0xff7d8795), juce::Colour (0xff3ee6cf), juce::Colour (0xffffb547), juce::Colour (0xffff5468) };
        ChatView view (e, pal, { "ejemplo 1", "ejemplo 2" });
        view.setSize (856, 628);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        auto img = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
        juce::File out = juce::File::getCurrentWorkingDirectory().getChildFile ("ui_copiloto_chat.png");
        out.deleteFile();
        {
            juce::FileOutputStream os (out);
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        check ("captura del chat", out.existsAsFile());
        e.onChange = nullptr;
    }

    // ===== Sin API key: opcional, sin red, sin errores =====
    {
        std::printf ("\n=== Sin API key ===\n");
        const int before = step;
        Engine e (host, mock);
        e.setSettingsForTest (Settings {});
        e.send ("hola");
        check ("sin key no se conecta a nada", step == before && ! e.isBusy());
        check ("sin key: aviso informativo, no error", e.getLines().size() == 1 && e.getLines()[0].kind == Line::info);
        check ("sin key no hay nada para deshacer", ! e.canUndo() && ! e.undo());
    }

    std::printf ("\n%s (%d fallas)\n", failures == 0 ? "TODO OK" : "HAY FALLAS", failures);
    return failures == 0 ? 0 : 1;
}
