# ORBITA.BYMATOO

Suite de **mezcla y mastering con asistente de IA** para Windows (VST3, pensada para Ableton Live 12).

| Plugin | Etapa | Estado |
|---|---|---|
| **APOGEO.BYMATOO** | Mastering (un canal con la mezcla exportada, o el Master) | **v1.0: los 10 módulos listos** |
| **SATELITE.BYMATOO** | Mezcla por canal y por bus, instancias comunicadas | En desarrollo: ver [`docs/SATELITE.md`](docs/SATELITE.md) |
| **COPILOTO** | Chat de IA **opcional** dentro de los dos plugins (Claude con tu API key) | **Listo**: ver [`docs/COPILOTO.md`](docs/COPILOTO.md) |

Los dos plugins funcionan al 100 % **sin IA, sin API key y sin internet**: el análisis, los ajustes automáticos y el balance corren dentro del plugin.

Arquitectura completa, cadena de señal y orden de construcción: [`docs/ARQUITECTURA.md`](docs/ARQUITECTURA.md).

![UI](docs/ui.png)

## Descargar

- **Releases** (github.com/MatiasBerreta/orbita.bymatoo/releases) → `ORBITA.BYMATOO-Windows-VST3.zip`
- o **Actions** → último build verde → artefacto `ORBITA.BYMATOO-Windows-VST3`

Instalación y uso: ver [`INSTALAR.txt`](INSTALAR.txt).

## APOGEO: mastering en un solo canal

Flujo: exportás la mezcla terminada, la ponés en **un canal de audio** de un proyecto nuevo y cargás
APOGEO al final de ese canal (o en el Master). Elegís el estilo, tocás **ANALIZAR Y MASTERIZAR**,
reproducís el tema (ideal: el drop) y en 20 s el plugin configura toda la cadena. Después podés
ajustar cada módulo a mano, comparar con el bypass igualado o con una referencia, o **DESHACER**.

| # | Módulo | Qué hace |
|---|---|---|
| 1 | Medición | LUFS momentáneo, corto plazo, integrado y LRA (BS.1770-4 / EBU R128), true peak ×4, PLR, espectro, goniómetro, correlación, avisos |
| 2 | Entrada | Ganancia (con auto gain a −18 LUFS), quitar DC, filtro subsónico 12/24/48 dB/oct, polaridad por canal, balance |
| 3 | Loudness final | Empuje → clipper suave/duro → limitador con lookahead sobremuestreado ×4 → etapa de true peak; auto loudness que no aplasta el kick |
| 4 | EQ y supresor | 6 bandas (shelves y campanas) en Stereo, Mid o Side; bandas dinámicas; fase mínima o lineal; supresor de resonancias tipo STFT |
| 5 | Dinámica | Multibanda 3–5 bandas con crossover de fase lineal (abajo y arriba), glue con anti-bombeo, transient shaper, de-esser, mezcla paralela |
| 6 | Saturación | Cinta, válvula o transistor sobremuestreada ×4, cantidad por banda, exciter de aire, sub-armónicos, mezcla |
| 7 | Estéreo | Ancho por banda, graves mono, corrección automática de correlación |
| 8 | Análisis | Espectro de los drops vs curva del estilo, secciones drop/break, problemas detectados y **Analizar y masterizar** |
| 9 | Referencia | Cargar un tema comercial, A/B igualado en loudness, igualar tono, ancho, densidad y loudness |
| 10 | Salida | Orden de la cadena, delta por módulo, bypass igualado, mono/mid/side/L/R, solo de banda, simulador de sistemas, códec simulado, dither 16/24 bit con noise shaping, deshacer/rehacer |

Estilos: Psytrance Progresivo, Psytrance Full-On, Techno, House, Pop y Hip-Hop/Trap
(cada uno con curva tonal, objetivo de loudness y carácter de saturación propios).

Principios: nada de allocations ni locks en el hilo de audio, latencia reportada a Ableton
(cambia solo al activar fase lineal o la multibanda), sobremuestreo donde hay no linealidades,
prender y apagar sin clicks, y los ajustes automáticos son suaves para respetar la mezcla.

Cada build corre `Tests/MeterTest.cpp`: señales EBU 3341/3342 a 44,1, 48 y 96 kHz, más pruebas de
cada módulo (ganancias de EQ medidas = curva calculada, reconstrucción exacta de los crossovers,
ratios de compresión, armónicos por carácter de saturación, transparencia estéreo, detección de
secciones, nivel de dither, etc.). `Tests/UISnapshot.cpp` pasa un tema sintético por el plugin
entero, corre el análisis automático y la referencia, y guarda capturas de cada pestaña.

Limitaciones honestas: el códec es una **simulación** (filtros), no el codificador real; el BPM lo
da Ableton; la fase lineal y la multibanda agregan latencia (Ableton la compensa); el automático
no cambia el arreglo ni los sonidos: corrige balance, dinámica, imagen y loudness.

## Compilar

GitHub Actions compila en `windows-latest` con MSVC, runtime estático (no requiere
redistribuibles), corre los tests de medición, genera capturas de la interfaz y valida el
plugin con **pluginval** en strictness 10.

Local (Windows, VS 2022 + CMake):

```
cmake -B build -A x64
cmake --build build --config Release
```

Con tests: agregá `-DORB_BUILD_TESTS=ON` y corré `build/Release/MeterTest.exe`.

Para publicar una versión: `git tag v1.0.0-apogeo && git push --tags`.

Hecho con [JUCE](https://juce.com) 8 (licencia AGPLv3 / comercial de JUCE).
