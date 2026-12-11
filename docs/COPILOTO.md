# COPILOTO · Etapa 3 (opcional)

Chat con Claude dentro de APOGEO (botón **COPILOTO** arriba) y de SATELITE (pestaña **COPILOTO**).
Le pedís cosas en castellano ("más fuerte para club sin perder el kick", "que el bajo protagonice en
el drop", "voz más al frente") y COPILOTO lee el análisis, decide qué parámetros mover, los mueve dentro
de límites de seguridad y te muestra el antes y el después. Todo se deshace con un clic.

**Es opcional.** Sin API key y sin internet los dos plugins funcionan al 100 %: ANALIZAR, los AUTO,
el balance, la referencia y los pedidos en texto de SATELITE corren dentro del plugin. COPILOTO no se
crea hasta que abrís el chat, no lee ningún archivo hasta entonces y no se conecta a nada hasta que
mandás un pedido. Sin key no hay avisos ni errores: solo una línea gris que dice que es opcional.

## Configurar

1. Conseguí una API key en console.anthropic.com (se cobra por uso en tu cuenta de la API).
2. Abrí COPILOTO → **CONFIGURAR** → pegá la key, elegí modelo y profundidad → **GUARDAR**.

| Modelo | Para qué |
|---|---|
| Claude Opus 5.5 (por defecto) | El mejor criterio de mezcla y mastering |
| Claude Sonnet 5.5 | Más rápido y más barato |
| Claude Haiku 5.5 | El más barato, para pedidos simples |

La key se guarda **solo en tu usuario de Windows** (`%APPDATA%\ORBITA\copiloto.json`), nunca en el
proyecto de Ableton ni en los presets. Si existe la variable de entorno `ANTHROPIC_API_KEY`, se usa esa.

## Qué ve y qué toca

| | APOGEO | SATELITE |
|---|---|---|
| Lee | Loudness (integrado, corto plazo, LRA, true peak, PLR), entrada, limitador, BPM, análisis contra el estilo, problemas detectados, referencia cargada | Todas las instancias de la Red: tipo, grupo, loudness activo, salida, pico, fader, mute, espectro por octava, balance de referencia por tipo |
| Toca | Cualquier parámetro de la cadena, salvo monitoreo e inversión de polaridad | Volumen, volumen por sección, EQ, compresor, transientes, ancho/paneo, envíos, saturación, filtros y mute de cualquier canal, con herramientas propias (ver abajo) |
| Deshacer | DESHACER del chat (y también el DESHACER del plugin) | DESHACER del chat deshace el pedido completo, aunque después haya otros cambios |

## SATELITE: plan exacto, intención y verificación

En SATELITE Claude no usa `aplicar_cambios`: tiene herramientas estrictas con rangos (`entender_pedido`, `preguntar`,
`set_volume`, `set_section_volume`, `set_eq_band`, `set_compressor`, `set_transients`, `set_width`, `set_send`,
`set_saturation`, `set_filter`, `set_mute`). Cada llamada identifica el canal por su **ID estable** y su nombre, y lleva
valor nuevo y motivo. Recibe la tabla de canales con sus IDs y los valores actuales de cada parámetro.

Antes de aplicar, el plugin impone las reglas de intención (las mismas que sin IA, ver docs/SATELITE.md):
si el ID y el nombre no coinciden, o el productor nombró otro canal, **pregunta**; en un pedido de presencia nunca baja el
canal pedido; en pedidos de tono compensa el volumen midiendo; solo baja un canal si se pidió. Después aplica
exactamente el plan, mide de nuevo (~4 s), corrige o avisa, y le manda a Claude el resultado en el próximo pedido.
El chat muestra canal, parámetro antes → después y LUFS antes → después.

- **Confirmar antes de aplicar** (CONFIGURAR): muestra el plan y espera APLICAR o CANCELAR.
- **Sin API key**: el mismo chat funciona con las reglas locales del plugin (sin internet).
- La API actual (2026-10-21) no acepta `temperature`: la precisión sale de las herramientas estrictas, de los
  rangos y de las reglas del plugin, no de una temperatura baja.

## Límites de seguridad (APOGEO)

Cada cambio pasa por `validate()` antes de tocar un parámetro:

- Solo parámetros del catálogo (lo que no está permitido se rechaza y se muestra).
- Dentro del rango permitido: EQ ±6 dB por banda, techo nunca por encima de −0,1 dBTP, fader de SATELITE entre −30 y +6 dB.
- Paso máximo por pedido: 6 dB en cualquier parámetro en dB.
- Máximo 40 cambios por pedido; valores inválidos (NaN) rechazados.
- Lo recortado se marca "recortado por seguridad" y Claude recibe el resultado real en el siguiente pedido.

### Mastering limpio (APOGEO)

- **Gain staging primero**: si la entrada no tiene picos cerca de −6 dBTP, APOGEO la ajusta en el mismo paso que los cambios de COPILOTO (y se deshace junto).
- **El volumen va al final**: con el loudness automático prendido, COPILOTO no puede tocar el empuje; cambia el objetivo y APOGEO sube el volumen de a poco.
- **Saturación moderada**: `sat_drive` hasta 6 dB y de a 2 dB por pedido; el prompt pide 0 a 3 dB y nunca para ganar volumen.
- **Control de distorsión**: 4 s de audio después de cada cambio, APOGEO mide y agrega al chat el loudness, el true peak y la reducción del limitador y del clipper (con aviso si hay riesgo). Si el limitador pasa 4 dB o el clipper 2,5 dB, **deshace el cambio solo** y lo avisa; Claude recibe esa medición en el pedido siguiente.

## Cómo funciona por dentro

- `Source/Copiloto/CopilotoCore.h`: configuración, catálogo, armado del pedido, lectura de la respuesta y límites. Sin red.
- `Source/Copiloto/Copiloto.h`: la charla. El pedido HTTP corre en un hilo aparte (nunca en el de audio) y se puede cortar al cerrar el plugin; reintenta solo ante 429/5xx.
- `Source/Copiloto/ChatView.h`: la pantalla del chat.
- `Source/Copiloto/ApvtsCatalog.h`: catálogo desde los parámetros del plugin y fotos para deshacer.
- API: Messages API con la herramienta `aplicar_cambios` (estricta), `tool_choice: auto`, `output_config.effort`
  y `fallbacks: "default"` (si el modelo declina por un falso positivo, la API reintenta con otro modelo).
  El historial se devuelve tal cual (incluidos los bloques de razonamiento) y el catálogo completo se manda
  una vez por charla; en cada pedido van solo los valores que no están en su default.
- `tools/check-offline.sh` verifica que el código de los plugins no use red ni pida claves, que la red esté
  solo en el transporte de COPILOTO y que el chat se cree solo desde la interfaz.

## Tests

`CopilotoTest` (sin red ni API key, con una API simulada): límites, armado del pedido, lectura de respuestas
y errores (401, 529, sin conexión, refusal, respuesta cortada), charla completa con resultado de la herramienta,
deshacer, el caso sin key y una captura del chat. `SateliteTest` corre más de 30 pedidos (reglas locales y respuestas de Claude simuladas, incluidas respuestas equivocadas) y verifica en cada uno el canal, que nada baje sin pedirlo y que ningún proceso automático pise el cambio; también pistas duplicadas, reordenadas y guardar/reabrir. `UISnapshot` además prueba COPILOTO sobre el catálogo real
de APOGEO (pide +12 dB de EQ y techo 0 dBTP, y verifica que queden en +6 dB y −0,1 dBTP, y que deshacer restaure).

## Limitaciones

- Necesita internet y una API key propia; cada pedido tiene costo según el modelo.
- Claude decide con las mediciones del plugin, no escucha el audio.
- Una charla larga se reinicia sola (unos 20 pedidos); los cambios ya hechos quedan.
