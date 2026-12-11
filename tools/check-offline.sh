#!/usr/bin/env bash
# Regla de ÓRBITA: APOGEO y SATELITE funcionan al 100 % sin IA, sin API key y sin internet,
# y no muestran ventanas emergentes por su cuenta. La IA (COPILOTO) es opcional y vive aparte, en Source/Copiloto.
# Este chequeo falla si el código de los plugins usa red, pide una clave o abre avisos modales.
set -u
cd "$(dirname "$0")/.."

dirs="Source/Apogeo Source/Satelite Source/Common"
fail=0

check () {   # $1 = descripción, $2 = patrón (regex extendida)
    local hits
    hits=$(grep -rnE --include='*.h' --include='*.cpp' "$2" $dirs 2>/dev/null)
    if [ -n "$hits" ]; then
        echo "FALLA: $1"
        echo "$hits" | sed 's/^/    /'
        fail=1
    else
        echo "ok    $1"
    fi
}

check "sin red (URL, sockets, descargas)"        'juce::URL|\bURL *\(|WebInputStream|StreamingSocket|DatagramSocket|InterprocessConnection|createInputStream *\(.*URL|https?://'
check "sin navegador embebido"                   'WebBrowserComponent|WebView'
check "sin API key"                              '[Aa][Pp][Ii][_ ]?[Kk][Ee][Yy]|x-api-key|ANTHROPIC|OPENAI'
check "sin avisos emergentes"                    'AlertWindow|NativeMessageBox|showMessageBox|showOkCancelBox|showYesNoBox'

for f in CMakeLists.txt cmake/Satelite.cmake; do
    for d in JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_DISPLAY_SPLASH_SCREEN=0; do
        if grep -q "$d" "$f"; then echo "ok    $f: $d"; else echo "FALLA: $f sin $d"; fail=1; fi
    done
done

# COPILOTO (opcional) vive en Source/Copiloto, fuera de los plugins: la red solo puede estar en su
# transporte (Copiloto.h), y los plugins crean el chat recién cuando el usuario abre COPILOTO.
net=$(grep -rlE 'juce::URL|WebInputStream|https?://' Source/Copiloto 2>/dev/null | grep -v '^Source/Copiloto/Copiloto.h$')
if [ -n "$net" ]; then echo "FALLA: red fuera del transporte de COPILOTO:"; echo "$net" | sed 's/^/    /'; fail=1
else echo "ok    COPILOTO: la red solo en su transporte (Source/Copiloto/Copiloto.h)"; fi
early=$(grep -rnE 'getCopiloto *\(\)' $dirs 2>/dev/null | grep -v '::getCopiloto' | grep -v 'Engine& getCopiloto' | grep -vE 'PluginEditor\.cpp|Ui/Pages\.h')
if [ -n "$early" ]; then echo "FALLA: COPILOTO se crea fuera de la interfaz (debe ser al abrir el chat):"; echo "$early" | sed 's/^/    /'; fail=1
else echo "ok    COPILOTO: se crea solo al abrir el chat"; fi

[ $fail -eq 0 ] && echo "TODO OK: los plugins no dependen de IA, red ni API key" || echo "Hay dependencias prohibidas"
exit $fail
