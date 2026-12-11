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
Entrada ─► 1 ENTRADA ─► 2 LIMPIEZA ─► 3 EQ ─► de-esser ─► 4 DINÁMICA ─► 6 saturación ─► 7 ESTÉREO ─► 5 GRAVES ─► 9 RIDER ─► 8 ESPACIO ─► 9 SALIDA/A-B ─► FADER ─► Salida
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
| 6 | Color | De-esser dinámico en voz (antes del compresor, detección relativa: no depende del volumen), saturación cinta / válvula / transistor con antialiasing por antiderivada (sin sobremuestreo), tono y compensación de nivel |
| 7 | Estéreo | Paneo (ley de balance), ancho M/S 0–200 %, correlación de entrada y salida, reparto automático de pistas hermanas (por ejemplo, percusiones a −40 / +40); va antes de GRAVES, así el mono de graves corrige lo que abra el ancho |
| 8 | Espacio | Reverb interna (FDN de 8 líneas) y delay sincronizado al BPM (1/32 a 1/2, puntillo y tresillo, ping-pong), pre-delay libre o sincronizado, EQ del retorno sin graves, ducking de colas, planos de profundidad (voz adelante, synths al medio, pads y FX al fondo; kick y bajo secos) |
| 9 | Mezcla | Rider de volumen (voz y leads), secciones (con kick = drop, sin kick = intro/break) con volumen y espacio propios, salida con headroom del Mix Bus a −6 dBFS, A/B contra el original con loudness igualado, referencia por sidechain (diferencia de tono por octava e “igualar tono” suave), **pedidos en texto** para subir, bajar o mutear cualquier canal |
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

## Pedidos en texto (asistente de mezcla)

En la pestaña RED (y en la pestaña COPILOTO, con o sin IA) se piden cambios en castellano. Cada pedido se
convierte en un **plan exacto**: canal (ID + nombre), parámetro, valor actual → valor nuevo y motivo.
Se aplica exactamente ese plan, se mide de nuevo y se informa.

| Pedido | Qué hace |
|---|---|
| "bajá 2 dB el hat" / "bajá un poco el hat" | fader del hat −2 dB ("un poquito" 1, "bastante" 3, "mucho" 5) |
| "subí el lead 3 dB en el drop" | volumen del lead solo en el drop (prende Secciones) |
| "más brillo al lead" / "lead más oscuro" | shelf de agudos ±; el volumen percibido queda igual |
| "bajo más gordo" | shelf de graves +; volumen compensado |
| "que el kick pegue más" | más ataque en los transientes |
| "voz al frente en el drop" / "que el bajo protagonice" | el canal sube (nunca baja) y se le hace lugar bajando 1,5 dB a los que chocan en su rango |
| "pads más abiertos" / "abrí la voz" | ancho estéreo |
| "más reverb a la voz" / "más delay al lead" | envíos internos |
| "comprimí un poco más el bajo" / "más calidez al pad" | compresor / saturación (volumen compensado) |
| "muteá el pad" / "desmuteá el pad" | mute |

Reglas que el plugin impone siempre (también sobre lo que proponga la IA):

- **Canal correcto.** Cada instancia tiene un **ID estable** (6 caracteres, abajo a la derecha: "ID 3F2A1C") que se
  guarda en el proyecto. Al duplicar una pista la copia recibe un ID nuevo; al reabrir o reordenar, cada una conserva el suyo.
  Si el pedido es ambiguo (dos pistas "Lead", un "pad" con varios pads, un canal que no existe) **pregunta** en vez de adivinar;
  contestás con el nombre y el ID ("Lead (ID 3F2A1C)").
- **Presencia** ("más presente", "que se escuche más", "al frente", "que protagonice"): el canal queda igual o más fuerte.
- **Tono** (brillo, cuerpo, pegada, ancho, compresión, saturación): se mide el volumen antes y después y se compensa con el fader.
- **Bajar** un canal solo si lo pediste. Si algo pica, baja la salida del bus de mezcla (y te avisa), nunca lo pedido.
- **Verificación:** después de ~4 s de audio se mide de nuevo: que cambió el canal correcto, en la dirección pedida,
  y que ningún otro cambió. El resultado muestra canal, parámetro antes → después y LUFS antes → después.
  Si no se cumple corrige (hasta 2 veces) o avisa; si no estaba sonando, dice "sin verificar".
- **Deshacer** deshace el pedido completo (compensaciones incluidas).
- **Log:** cada pedido queda en `%APPDATA%\ORBITA\satelite-asistente.jsonl` (texto, respuesta cruda de la IA, plan, cambios y mediciones).

Funciona sin IA, sin internet y sin API key (`Source/Satelite/Agent.h`, reglas locales).

## Picos del master a -6 dBFS (regla principal)

- **Instancia Main:** poné un SATELITE en el master de Ableton, al final de la cadena, y elegí el tipo **Main (master)** (si la pista se llama "Main" se elige solo). No procesa: deja pasar el audio intacto y solo mide.
- **Qué mide:** el pico del master en TODO el tema, por posición (tramos de 0,1 s). Lo que suena en el momento no cambia el resultado: si ahora suena el break, el pico sigue siendo el del drop. Se guarda con el proyecto.
- **Cuándo ajusta:** solo después de **Analizar**, de un **pedido al asistente** o del botón **PICOS A -6**. Nunca corre solo ni en bucle.
- **Cómo ajusta:** calcula cuánto le falta o sobra al pico del master para llegar a -6 dBFS y mueve **exactamente esa cantidad** el fader de salida de las instancias que suman directo al master. Ningún canal se lleva a -6: todos se mueven lo mismo, el balance queda idéntico y no se toca nada más (ni EQ, ni compresión, ni envíos; nunca un limitador ni un clipper).
  - Si hay un SATELITE de tipo Mix Bus, se mueve solo ese, porque todo pasa por él. Si hay buses de grupo, se mueven los buses y no los canales de adentro. Así el compresor de un bus no recibe otro nivel.
- **Pedidos al asistente:** primero se aplica lo pedido y después se reajusta todo junto. Lo pedido queda igual respecto de los demás canales.
- **Confirmación:** en el chat de la instancia que lo pidió aparece el pico antes → después, cuántos dB se movieron y el fader de cada canal.
  - Después vuelve a medir. Si el master no quedó en -6 ± 0,5 dB, lo avisa y corrige (como mucho 2 veces).
  - Si la mezcla cambió y todavía no se volvió a escuchar todo el tema, el pico se estima con lo que ya se escuchó (dice "estimado"). La verificación definitiva es cuando se vuelve a escuchar el tema completo.
- **En todas las instancias** se ve "Master: pico X dBFS · faltan/sobran Y dB".

## Origen de cada cambio

Cada cambio de parámetro lleva su origen: **vos** (perilla, automatización de Ableton), **la IA**, **el motor
automático** (Analizar, balance, AUTO de cada módulo, gain staging), **Ableton al cargar** el proyecto o **deshacer**.

- Lo que cambió la IA queda **bloqueado** para todos los procesos automáticos hasta que lo cambies a mano,
  la IA lo vuelva a cambiar o aprietes Analizar. Se guarda con el proyecto.
- Cargar o duplicar no dispara nada: el gain staging automático arranca solo cuando lo prendés vos, corrige una vez
  y queda fijado (también después de reabrir). El nombre de la pista que manda Ableton al cargar no pisa el tipo,
  nivel ni grupo que elegiste a mano.
- Mediciones: en temas con kick, el loudness activo de cada canal se mide **solo en el drop** (nunca se mezcla
  el break de un canal con el drop de otro). La verificación del asistente compara la ganancia del canal
  (salida − entrada), que no depende de qué parte del tema esté sonando.

## Latencia

**0 muestras** en toda la cadena: los filtros son de fase mínima, el clipper y la saturación usan
antialiasing por antiderivada (ADAA) en lugar de sobremuestreo. La reverb y el delay reportan una
cola de 12 s a Ableton (para congelar y exportar).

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
- Las secciones se detectan por el kick (un tema sin kick en la Red no cambia de sección).
- La referencia y el ducking “Sidechain de Ableton” usan la misma entrada de sidechain.
