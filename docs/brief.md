# Brief técnico — Driver OLED SSD1306 por I2C

**Asignatura:** Sistemas Digitales Avanzados  
**Equipo:** 4 · **Catálogo:** E07  
**Autor del repositorio:** Pablo Rivera (`PavoRivera`)  
**Plataforma:** ESP32 clásico · ESP-IDF 6.1  
**Fecha de revisión:** 26 de octubre de 2026

## 1. Propósito y alcance

El proyecto implementa un driver de bajo nivel para un panel OLED SSD1306 de
128 × 64 píxeles. Controla I2C0 directamente mediante interfaces HAL/LL de
ESP-IDF, ofrece una API pública pequeña, presenta texto ampliado en cuatro
renglones y muestra un contador de segundos.

El flujo de la aplicación es `oled_init()` → superloop en `app_main()` →
`oled_service()` en cada iteración. Las operaciones de pantalla se copian a
una cola estática y el periférico transmite fragmentos no bloqueantes. La ISR
solo reconoce y publica eventos; la máquina de estados y la cola se procesan
fuera de la interrupción.

La aplicación no crea tareas ni usa explícitamente servicios de FreeRTOS,
como colas, semáforos, mutex, notificaciones o retardos. ESP-IDF ejecuta
`app_main()` desde su tarea de entrada. El superloop ocupa ese contexto; por
ello, la configuración del proyecto desactiva la vigilancia de la tarea Idle
del núcleo 0 durante esta práctica. El Task Watchdog no se desactiva de forma
global.

## 2. Hardware y conexiones

| Módulo OLED | ESP32 clásico | Parámetro |
|:--|:--|:--|
| GND | GND | Tierra común |
| VCC | 3V3 | Verificar el rango de alimentación del módulo específico |
| SDA | GPIO21 | I2C0, dirección de esclavo de 7 bits `0x3C` |
| SCL | GPIO22 | I2C0 |

El driver configura el bus a 100 kHz, usa salida de drenador abierto y activa
pull-ups internos débiles. La operación I2C requiere pull-ups adecuados; se
debe verificar si el módulo los incorpora y registrar el cableado final en la
foto de evidencia.

## 3. ISR, superloop y concurrencia

- Fuente: interrupción del I2C0 del ESP32 clásico.
- Asignación: `ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL1`; prioridad de
  hardware nivel 1. El núcleo es el que ejecuta `oled_init()`; no se fija una
  afinidad explícita.
- Restricción: ejecutar toda la API pública, incluido `oled_service()`, desde
  un solo contexto normal y el mismo núcleo que asignó la IRQ. El driver no es
  seguro para múltiples productores ni para invocaciones desde ISR.
- Publicación: `s_oled.irq_last_status` y `s_oled.irq_event_pending`.
- Protección: las secciones compartidas enmascaran brevemente la interrupción
  local asignada. `volatile` no se trata como sustituto de sincronización.
- Trabajo ISR: lee y limpia causas, clasifica NACK/timeout/finalización y
  actualiza contadores. No dibuja, registra logs, espera ni modifica la cola.

La inicialización del I2C deshabilita la función de arbitraje. El sistema es
de **maestro único**; no se debe compartir el bus con otro maestro I2C. Se
conserva una rama defensiva para reportar una causa de arbitraje si el
periférico la llegara a presentar.

## 4. Cola, errores y recuperación

La cola circular tiene capacidad estática de ocho paquetes, incluido el que
está activo. El texto se renderiza a píxeles antes de encolarse; después, el
superloop transmite comandos y datos en fragmentos de hasta 16 bytes de carga.

| Diagnóstico | Qué cuenta |
|:--|:--|
| `irq_ok_count` | Transacciones I2C notificadas como completadas |
| `irq_error_count` | NACK, timeout de hardware/software y causa de arbitraje si aparece |
| `irq_event_overrun_count` | Causa reconocida cuando ya existe otro evento pendiente |
| `dropped_packets` | Operaciones rechazadas por cola llena |
| `queue_load` | Paquetes en cola, incluido el activo |
| `last_error` | Último error I2C o `ESP_ERR_NO_MEM` por saturación |

El timeout software se fija en 100 ms; el momento de detección también
depende de la frecuencia con la que el superloop llame al servicio. Un NACK,
timeout o fallo clasificado detiene el despacho y conserva la cola. La
recuperación reinicia I2C0 y la secuencia de inicialización del SSD1306; si se
desconectó un cable, debe reconectarse antes del siguiente reintento.

## 5. API y pantalla

La API está declarada en `main/oled_driver.h`:

```c
esp_err_t oled_init(void);
esp_err_t oled_deinit(void);
esp_err_t oled_clear_async(void);
esp_err_t oled_print_line(uint8_t row, const char *str);
esp_err_t oled_get_status(oled_diag_t *out_diag);
esp_err_t oled_recover_from_error(void);
void oled_service(void);
```

`oled_print_line()` acepta los renglones 0–3, hasta diez caracteres por
renglón. La fuente base es 5 × 7 y se duplica a 10 × 14 píxeles; se admiten
letras, dígitos, espacio y `: . - / ! ?`. Las minúsculas pasan a mayúsculas y
los demás símbolos se convierten en `?`.

## 6. Estado de validación

Los registros compartidos por el equipo muestran funcionamiento nominal,
desconexión de SDA/SCL detectada como `ESP_ERR_INVALID_RESPONSE`, reintentos
y recuperación al volver a conectar. Estos registros llegaron en la
conversación del proyecto y aún se deben guardar en `docs/evidencias/` con la
versión de firmware correspondiente.

No se consideran ejecutadas en esta revisión las pruebas inducidas de timeout,
saturación de cola, ráfagas/overrun, compilación limpia ni la captura final de
la pantalla ampliada. Sus resultados deben añadirse solo después de correrlas.


