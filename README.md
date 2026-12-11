# ORBITA.BYMATOO

Suite de **mezcla y mastering con asistente de IA** para Windows (VST3, pensada para Ableton Live 12).

| Plugin | Etapa | Estado |
|---|---|---|
| **APOGEO.BYMATOO** | Mastering (va en el Master) | Módulos 1 y 2 de 10 listos: medición y etapa de entrada |
| **SATELITE.BYMATOO** | Mezcla por canal y por bus, instancias comunicadas | Pendiente (Etapa 2) |
| **COPILOTO** | Chat de IA dentro de los dos plugins (Claude con tu API key) | Pendiente (Etapa 3) |

Arquitectura completa, cadena de señal y orden de construcción: [`docs/ARQUITECTURA.md`](docs/ARQUITECTURA.md).

![UI](docs/ui.png)

## Descargar

- **Releases** (github.com/MatiasBerreta/orbita.bymatoo/releases) → `ORBITA.BYMATOO-Windows-VST3.zip`
- o **Actions** → último build verde → artefacto `ORBITA.BYMATOO-Windows-VST3`

Instalación y uso: ver [`INSTALAR.txt`](INSTALAR.txt).

## APOGEO · módulo 1: medición

| Medida | Cómo se calcula |
|---|---|
| LUFS momentáneo / corto plazo / integrado | ITU-R BS.1770-4: ponderación K, ventanas de 400 ms y 3 s, gating absoluto (−70 LUFS) y relativo (−10 LU) |
| LRA | EBU Tech 3342: percentiles 10–95 de los valores de corto plazo, gate relativo −20 LU |
| True peak | Sobremuestreo ×4 polifásico (sinc con ventana de Kaiser), BS.1770 anexo 2 |
| PLR | True peak máximo − integrado |
| Espectro | FFT de 4096 puntos, en vivo + promedio de ~10 s, inclinación 4,5 dB/oct |
| Estéreo | Goniómetro M/S y correlación de fase (promedio de 300 ms) |
| Avisos | Techo de true peak, clipping, fase negativa, DC offset, distancia al objetivo, PLR bajo |

La medición corre en el hilo de audio con memoria fija (histogramas de 0,1 LU, sin allocations).
Cada compilación la verifica contra las señales de prueba de EBU Tech 3341/3342 (`Tests/MeterTest.cpp`)
a 44,1, 48 y 96 kHz.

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

Para publicar una versión: `git tag v0.1.0 && git push --tags`.

Hecho con [JUCE](https://juce.com) 8 (licencia AGPLv3 / comercial de JUCE).
