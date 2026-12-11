# ÓRBITA.BYMATOO · Arquitectura

Suite de mezcla y mastering con asistente de IA, para Ableton Live 12 (VST3, Windows).

## Nombres

| Pieza | Nombre | Idea |
|---|---|---|
| Suite | **ÓRBITA** | Todo gira alrededor de tu tema. |
| Plugin de mastering (Etapa 1) | **APOGEO.BYMATOO** | El apogeo es el punto más alto de una órbita: el master en su punto máximo de volumen y prolijidad. |
| Plugin de mezcla por bus (Etapa 2) | **SATELITE.BYMATOO** | Una instancia por grupo; los satélites se comunican entre sí y con el master. |
| Asistente de IA (Etapa 3) | **COPILOTO** | Opcional. Chat dentro de los dos plugins. Decide parámetros, nunca toca el audio en tiempo real. |

## Principios

1. **El hilo de audio nunca espera**: sin memoria nueva, sin archivos, sin locks. Todo lo pesado (análisis, referencia, IA) corre en hilos aparte y le pasa resultados al audio por valores atómicos o colas sin bloqueo.
2. **Latencia estable**: la cadena reporta una sola latencia a Ableton. Prender o apagar módulos no la cambia (la saturación y el estéreo corren siempre, el dry va retrasado igual); solo cambia al pasar la EQ a fase lineal o al activar la multibanda, que son decisiones de setup, no de automatización.
3. **Seguridad**: cada parámetro que toque el modo automático o la IA pasa por límites (por ejemplo, ninguna banda de EQ automática mueve más de ±6 dB, el limitador nunca baja de techo −0,1 dBTP). El volumen nunca se gana distorsionando: el limitador no pasa 3-4 dB de reducción ni el clipper 1,5-2,5 dB; si no se llega al objetivo limpio, APOGEO se queda más bajo y lo avisa. Con el plugin recién puesto todo arranca transparente (sin limitador, clipper ni saturación).
4. **Respetar el tema**: el modo automático corrige problemas y acerca a la curva objetivo con moderación; no cambia la producción.
5. **La IA es opcional**: APOGEO y SATELITE funcionan al 100 % sin IA, sin API key y sin internet: ANALIZAR, los AUTO de cada módulo, el balance y los pedidos en texto de SATELITE corren dentro del plugin. Sin clave ni conexión no aparece ningún aviso ni error; COPILOTO solo se activa si el usuario lo configura. El chequeo `tools/check-offline.sh` (workflow *Plugins sin IA ni internet*) falla si el código de los plugins usa red, pide una clave o abre ventanas emergentes. COPILOTO vive aparte, en `Source/Copiloto`: su único código de red es el transporte HTTPS, y el chat se crea recién cuando el usuario lo abre (el chequeo también lo verifica).

## APOGEO · cadena de señal

```
Entrada ─► 1 ENTRADA ─► 2 EQ ─► 3 DINÁMICA ─► 4 SATURACIÓN ─► 5 ESTÉREO ─► 6 LOUDNESS ─► 7 SALIDA
              │                                                                              │
              └──────────── medición de entrada            medición de salida ◄──────────────┘
                                         │                         │
                                         ▼                         ▼
                              Motor de análisis (hilo aparte): espectro promedio, problemas,
                              BPM, secciones, referencia ─► "Analizar y masterizar"
```

| # | Módulo | Contenido |
|---|---|---|
| 1 | Entrada | Gain staging automático, remoción de DC, high-pass subsónico, polaridad, balance L/R |
| 2 | EQ | Correctiva automática, tonal hacia curva objetivo, fase lineal o mínima, M/S, EQ dinámica, supresor de resonancias, shelves de aire y graves |
| 3 | Dinámica | Multibanda 3–5 bandas (crossovers de fase lineal, Stereo o M/S), glue, paralela, upward, restauración de transientes, transient shaper, anti-bombeo, de-esser |
| 4 | Saturación | Cinta / válvula / transistor, exciter por banda, realce de subarmónicos, mezcla, oversampling |
| 5 | Estéreo | Ancho por banda, graves en mono (~120 Hz), M/S, corrección de fase y correlación |
| 6 | Loudness | Clipper suave/duro con oversampling, limitador multietapa con lookahead y true peak, techo −1 dBTP, objetivos de LUFS por plataforma, aviso de kick aplastado |
| 7 | Salida | Dither con noise shaping (16/24 bits), avisos finales |
| — | Monitoreo | Bypass a igual volumen, delta por módulo, solo por banda, Mid/Side/Mono, simulador de reproducción, vista previa de codec |
| — | Referencia | Cargar temas, igualar tono/ancho/dinámica/loudness, comparar a igual volumen |
| — | General | "Analizar y masterizar", presets por estilo, encender/apagar y reordenar módulos, historial con deshacer |

### Medición (módulo 1, base de todo)

- **Loudness ITU-R BS.1770-4 / EBU R128**: ponderación K, momentáneo (400 ms), corto plazo (3 s), integrado con gating absoluto (−70 LUFS) y relativo (−10 LU), LRA (EBU Tech 3342). Memoria constante (histogramas de 0,1 LU), apto para tiempo real.
- **True peak**: sobremuestreo ×4 polifásico (BS.1770 anexo 2).
- **Sample peak, PLR, crest factor, correlación de fase, goniómetro, espectro en tiempo real y promedio.**
- Verificado en cada compilación con señales de prueba de EBU Tech 3341/3342 (`Tests/MeterTest.cpp`).

## Orden de construcción

Cada módulo se compila, se prueba (tests automáticos en GitHub Actions + pluginval strictness 10) y se sube con su commit.

**Etapa 1 · APOGEO**
1. Medición: LUFS M/S/I, LRA, true peak, PLR, correlación, espectro, goniómetro. *Build usable como medidor.*
2. Etapa de entrada.
3. Loudness final: clipper + limitador true peak + objetivos de LUFS. *Primer build que ya masteriza.*
4. EQ (fase mínima/lineal, M/S, dinámica, shelves, supresor de resonancias).
5. Dinámica (multibanda, glue, paralela, upward, transientes, de-esser, anti-bombeo).
6. Saturación y armónicos.
7. Imagen estéreo.
8. Análisis de problemas, BPM y secciones + "Analizar y masterizar" + presets por estilo.
9. Referencia.
10. Monitoreo (delta, solos, M/S/Mono, simulador) + dither + historial con deshacer + reordenar cadena.

**Etapa 2 · SATELITE** (instancias comunicadas por memoria compartida local entre plugins del mismo Ableton).

SATELITE funciona en dos modos:
- **Bus**: una instancia por grupo (drums, kick, bajo, synths/leads, pads/FX, voz, bus de mezcla general).
- **Canal**: una instancia en cada canal individual (hat, lead, clap...), con fader y medidor de nivel propios, gain staging por canal y balance automático entre todos los canales y buses.

COPILOTO puede subir o bajar el volumen de cualquier canal o bus ("bajá un poco el hat", "subí el lead en el drop"), siempre dentro de límites y con deshacer.

**Etapa 3 · COPILOTO** (lista, opcional): API de Claude con tu API key, en un hilo aparte; decide cambios de parámetros con límites, explica el antes y después, y se deshace con un clic. Detalle en [`COPILOTO.md`](COPILOTO.md).

## Limitaciones conocidas (honestas)

- **Vista previa de codec**: codificar MP3/AAC real dentro del plugin necesita encoders con licencia. Es una **simulación** (corte de agudos y side de agudos reducido, como el joint stereo), no el codec real; sirve para ver si el master clipea después de codificar.
- **BPM y secciones**: el BPM se toma de Ableton; las secciones (intro/break/drop) se detectan por energía y graves, y pueden equivocarse en arreglos atípicos.
- **Fase lineal y multibanda** suman latencia (~85 ms cada una a 48 kHz; base ~47 ms). Para tocar en vivo conviene fase mínima y multibanda apagada.
