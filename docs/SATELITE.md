# SATELITE.BYMATOO · Etapa 2 (mezcla)

Plugin de mezcla de la suite ÓRBITA. Va en **cada canal** (hat, lead, clap...) y/o en **cada grupo**
(drums, kick, bajo, synths/leads, pads/FX, voz) y en el **bus de mezcla general**. Todas las instancias
se ven entre sí: cada una mide su señal, la publica en la **Red** y recibe órdenes de las demás.

## Cómo se comunican las instancias

Ableton carga todos los VST3 dentro del mismo proceso, así que todas las instancias de
`SATELITE_BYMATOO.vst3` comparten una **Red** en memoria (`Source/Satelite/Network.h`):

- 64 lugares fijos, sin memoria nueva en el hilo de audio, todo con valores atómicos.
- Cada instancia publica: nombre (el de la pista de Ableton), color, nivel (canal/bus), tipo,
  grupo, loudness activo, pico, fader, trim y bandas de espectro.
- Cualquier instancia puede dejarle una **orden** a otra (fader, trim). La dueña la aplica en su
  hilo de mensajes como un cambio de parámetro normal, así Ableton lo ve y lo puede automatizar.
- **Historial** compartido: cada cambio automático (balance, gain staging, IA) guarda una foto de
  los parámetros que tocó y se deshace con un clic, en todas las instancias a la vez.

El audio de una pista no viaja a otra por la Red (los hilos de audio de cada pista corren en
paralelo y no hay orden garantizado). Para lo que necesita la señal de otra pista con precisión de
muestra (ducking del bajo con el kick) se usa la entrada de **sidechain de Ableton** o el **groove
aprendido**: la instancia del kick publica en qué parte del beat pega y la del bajo genera la
envolvente sincronizada al transporte de Ableton, sin retraso.

## Nivel, tipo y grupo

| Campo | Opciones | Para qué |
|---|---|---|
| Nivel | Canal · Bus | Un canal suelto o un grupo |
| Tipo | Kick · Drums con kick · Drums · Clap/Snare · Hat/Perc · Bajo · Lead · Synth · Pad · FX · Voz · Mix Bus · Otro | Define los ajustes automáticos y el nivel relativo objetivo |
| Grupo | Ninguno · Drums · Bajo · Synths · Pads/FX · Voz | Solo canales: a qué bus va. El balance compara canales dentro de su grupo y buses entre sí |

El tipo se adivina del nombre de la pista (kick, bass, hat, vox, lead, pad...) y se puede cambiar.

## Cadena de señal (una instancia)

```
Entrada ─► 1 ENTRADA ─► 2 LIMPIEZA ─► 3 EQ ─► 4 DINÁMICA ─► 5 GRAVES ─► 6 COLOR ─► 7 ESTÉREO ─► 8 ESPACIO ─► 9 RIDER ─► FADER ─► Salida
              │                                                                                                   │
              └──── medición de entrada (loudness, pico, espectro) ──► Red ◄── medición de salida ◄────────────────┘
```

| # | Módulo | Contenido |
|---|---|---|
| 1 | Entrada y fader | Gain staging automático (−18 LUFS activos, pico ≤ −6 dBFS), polaridad, fader con medidor, mute, balance automático entre canales y buses, control de volumen de cualquier canal desde cualquier instancia, historial con deshacer |
| 2 | Limpieza | High-pass automático en todo lo que no es kick/bajo, low-pass donde sobran agudos, gate/expansor para colas y ruidos |
| 3 | EQ | 4 bandas con M/S, EQ dinámica, **anti-choque entre buses** (corta solo cuando hay conflicto con otro bus prioritario), supresor de resonancias automático |
| 4 | Dinámica | Compresor adaptado al tipo, multibanda de 3 bandas (por ejemplo, solo el sub del bajo), paralela estilo New York en drums, transient shaper (ataque/sustain), clipper suave en drums |
| 5 | Graves | Ducking bajo vs kick y música vs voz (sidechain o groove aprendido), chequeo y corrección de fase/polaridad kick-bajo, graves en mono, tonalidad del tema y afinación del kick |
| 6 | Color | Saturación por bus (cinta / válvula / transistor) con oversampling, de-esser en voz |
| 7 | Estéreo | Paneo, ancho, M/S, graves en mono por debajo de una frecuencia |
| 8 | Espacio | Envío interno a reverb y delay: delays sincronizados al BPM, pre-delay, EQ en la reverb (sin graves), ducking de las colas, planos de profundidad |
| 9 | Rider y mix bus | Riding automático de volumen (voz y leads parejos), secciones intro/break/drop con ajustes por sección, en el Mix Bus: glue, headroom final con picos cerca de −6 dBFS, antes/después a igual volumen, referencia opcional |
| — | Analizar | Un botón que analiza todas las instancias a la vez y ajusta todo; cada parámetro sigue siendo manual |

## Balance automático

Cada tipo tiene un nivel objetivo relativo al kick (en LU de loudness activo):

| Tipo | Objetivo |
|---|---|
| Kick · Drums con kick | 0 / +0,5 |
| Bajo | −1,5 |
| Voz | −2 |
| Lead | −4 |
| Clap/Snare | −4 |
| Drums (sin kick) | −5 |
| Synth | −6 |
| Otro | −8 |
| Pad | −10 |
| Hat/Perc | −10 |
| FX | −11 |

- Se comparan los **buses y canales sueltos** entre sí, y los **canales de cada grupo** entre ellos.
- El nivel general se conserva (el ancla es la mediana del nivel actual), así el master no salta.
- **Fuerza** (0–100 %) mezcla entre tu balance y el objetivo: el plugin respeta tu mezcla.
- Seguridad: ningún paso mueve un fader más de ±6 dB, y el rango automático es −30..+6 dB.

## Latencia

Todo en fase mínima: **0 muestras** salvo el oversampling de la saturación y el clipper, que
suman una latencia fija y siempre reportada a Ableton (no cambia al prender o apagar módulos).

## Orden de construcción

1. Núcleo: Red entre instancias, entrada y gain staging, fader y medidor, balance automático, historial. *Primer build usable: controlás y balanceás todos los canales desde cualquier instancia.*
2. Limpieza: HPF/LPF automáticos y gate/expansor.
3. EQ: M/S, dinámica, anti-choque entre buses, supresor de resonancias.
4. Dinámica: compresor adaptado, multibanda, paralela NY, transient shaper, clipper de drums.
5. Graves: ducking, fase kick/bajo, mono, tonalidad y afinación del kick.
6. Color: saturación y de-esser.
7. Estéreo.
8. Espacio: reverb y delay internos.
9. Rider, secciones, Mix Bus (glue, headroom, antes/después), referencia y "Analizar" completo.

Cada módulo: compilación en GitHub Actions, tests automáticos (`SateliteTest`), capturas de la
interfaz y **pluginval** en strictness 10, y después commit y push.

## Limitaciones conocidas

- Si Ableton corre los plugins aislados en procesos separados, las instancias no se ven: cada una
  funciona sola. En Ableton Live 12 por defecto comparten proceso.
- Una pista desactivada sigue figurando en la Red hasta que se borra el plugin; se marca como inactiva
  si deja de procesar audio.
