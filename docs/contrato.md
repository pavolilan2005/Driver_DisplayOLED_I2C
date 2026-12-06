\page driver_api_contract Contrato de la API

# Contrato de la API pública

Este documento define el comportamiento observable de `main/oled_driver.h`.
Las llamadas son cooperativas: las operaciones aceptadas se copian a una
cola estática y el periférico avanza cuando el superloop llama a
`oled_service()`.

## Condiciones de uso

1. Llamar a `oled_init()` desde el contexto normal que ejecutará el superloop.
2. Llamar continuamente a `oled_service()` después de que `oled_init()`
   devuelve `ESP_OK`, incluso mientras el panel sigue en `UNINIT`.
3. Llamar a toda la API desde un único contexto de aplicación y el mismo
   núcleo que asignó la IRQ al ejecutar `oled_init()`.
4. No llamar a la API desde una ISR ni compartir el driver con otro productor.
5. Reservar I2C0, GPIO21 y GPIO22 exclusivamente para este driver durante su
   inicialización.
6. Usar el bus como maestro único. El driver desactiva el arbitraje I2C.

La IRQ se solicita en nivel 1 y con `ESP_INTR_FLAG_IRAM`. El núcleo de
asignación es el que ejecuta `oled_init()`; el driver no fija afinidad.
Los datos compartidos con la ISR se leen/procesan dentro de secciones breves
que enmascaran la interrupción local. `volatile` por sí solo no garantiza
atomicidad ni sincronización.

## Estados públicos

| Estado | Significado |
|:--|:--|
| `OLED_STATE_UNINIT` | Recursos listos, pero la secuencia de configuración del SSD1306 sigue en curso; también es el estado inicial. |
| `OLED_STATE_READY` | Terminó la secuencia del panel; acepta borrado y texto. |
| `OLED_STATE_ERROR` | Se detuvo el despacho y se conserva la cola para recuperación. |

## Diagnóstico

| Campo de `oled_diag_t` | Definición |
|:--|:--|
| `state` | Estado actual de la FSM. |
| `irq_ok_count` | Transacciones que la IRQ notificó como completadas. No prueba que el panel se vea correctamente. |
| `irq_error_count` | NACK, timeout de hardware/software o causa de arbitraje si aparece. El arbitraje multi-maestro está desactivado. |
| `irq_event_overrun_count` | Causas IRQ reconocidas que no se publicaron porque ya había un evento pendiente. |
| `dropped_packets` | Operaciones rechazadas por intentar encolar con los ocho lugares ocupados. |
| `queue_load` | Operaciones en cola, incluida la activa; rango 0–8. |
| `last_error` | Último error de transferencia o `ESP_ERR_NO_MEM` por cola llena. |

`oled_get_status()` devuelve `ESP_OK` cuando copia el snapshot; no equivale a
una lectura de la pantalla ni a confirmar visibilidad de los píxeles.

## Funciones

### `esp_err_t oled_init(void)`

Configura GPIO21/GPIO22, I2C0 a 100 kHz e instala la interrupción. El panel es
SSD1306 128 × 64 con dirección de siete bits `0x3C`.

- `ESP_OK`: recursos configurados; aún se debe ejecutar `oled_service()`.
- `ESP_ERR_INVALID_STATE`: ya hay una inicialización activa.
- Otro error ESP-IDF: falló la configuración GPIO o asignación de IRQ.
- La pantalla pasa de `UNINIT` a `READY` tras completar los comandos del panel.

### `esp_err_t oled_deinit(void)`

Deshabilita las causas I2C, libera la IRQ y el reloj de I2C0, y restablece
GPIO21/GPIO22. Descarta operaciones pendientes.

- `ESP_OK`: recursos liberados.
- `ESP_ERR_INVALID_STATE`: no hay manejador, una transferencia está activa o
  existe un evento IRQ sin procesar.
- Propaga un error de `esp_intr_free()` si no puede liberar la IRQ.
- Ejecutar en el mismo núcleo que asignó la IRQ.

### `esp_err_t oled_clear_async(void)`

Encola el borrado de las ocho páginas del panel. La llamada no espera por I2C.

- `ESP_OK`: operación copiada a la cola.
- `ESP_ERR_INVALID_STATE`: el driver no está en `READY`.
- `ESP_ERR_NO_MEM`: cola llena; incrementa `dropped_packets` y establece
  `last_error` a `ESP_ERR_NO_MEM`.

### `esp_err_t oled_print_line(uint8_t row, const char *str)`

Renderiza y encola un renglón lógico centrado.

- `row`: 0–3; cada renglón ocupa dos páginas, equivalentes a 16 píxeles.
- `str`: cadena NUL-terminada; se leen como máximo diez caracteres y se
  recorta el resto.
- `ESP_OK`: los píxeles quedaron copiados; el llamador puede reutilizar el
  búfer de texto.
- `ESP_ERR_INVALID_ARG`: `str == NULL` o `row >= OLED_TEXT_ROWS`.
- `ESP_ERR_INVALID_STATE`: el driver no está en `READY`.
- `ESP_ERR_NO_MEM`: cola llena; incrementa `dropped_packets`.
- Fuente: glifos 5 × 7 escalados 2× a 10 × 14; separación de dos columnas;
  letras, números, espacio y `: . - / ! ?`. Minúsculas se pasan a mayúsculas;
  caracteres no soportados se muestran como `?`.

### `esp_err_t oled_get_status(oled_diag_t *out_diag)`

Copia estado, contadores, carga de cola y último error.

- `ESP_OK`: snapshot copiado.
- `ESP_ERR_INVALID_ARG`: `out_diag == NULL`.
- Ejecutar desde el contexto de aplicación; no llamar desde una ISR.

### `esp_err_t oled_recover_from_error(void)`

Reinicia I2C0 y el panel después de `OLED_STATE_ERROR`. Conserva la cola y
reanuda desde el inicio la operación que está en su cabeza.

- `ESP_OK`: controlador rearmado; llamar a `oled_service()` hasta volver a
  `READY`.
- `ESP_ERR_INVALID_STATE`: el driver no estaba en `ERROR`.
- Si hubo desconexión, reconectar SDA/SCL antes del reintento físico.

### `void oled_service(void)`

Consume un evento diferido, actualiza la FSM y programa como máximo un nuevo
paso de I2C sin esperar su terminación. Debe llamarse en cada vuelta del
superloop; si no se ejecuta, la cola se detiene y el timeout puede vencer.

## Errores y límites

El límite de transferencia del software es 100 ms, evaluado al volver a
`oled_service()`; no implica una latencia máxima exacta si la aplicación deja
de llamar al servicio. Un NACK produce `ESP_ERR_INVALID_RESPONSE`; un timeout
produce `ESP_ERR_TIMEOUT`. Una causa defensiva de arbitraje se clasifica como
`ESP_ERR_INVALID_STATE`, aunque el modo multi-maestro no está habilitado.

La capacidad de cola es ocho paquetes; no existe back-pressure bloqueante.
El productor debe respetar `queue_load` y revisar el resultado de cada
encolado. La prueba de saturación y el conteo de overrun siguen pendientes
hasta que haya evidencia reproducible.
