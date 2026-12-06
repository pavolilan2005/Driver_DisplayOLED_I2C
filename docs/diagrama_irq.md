\page driver_irq_flow Interrupción, superloop y recuperación

# Flujo de IRQ, superloop y recuperación

El periférico I2C0 informa el resultado de cada fragmento. La ISR reconoce y
limpia la causa, publica un evento pequeño y regresa. `oled_service()` procesa
el evento después, dentro del superloop de `app_main()`.

![Diagrama de secuencia de IRQ y superloop](assets/driver-irq-flow.svg)

## Secuencia de una transacción

El diagrama SVG superior presenta la ruta completa entre la API, el servicio,
el periférico I2C0, el panel, la ISR y los campos usados para la publicación.
En forma textual, la secuencia es:

1. La API copia un paquete estático.
2. `oled_service()` prepara START/WRITE/STOP y retorna.
3. I2C0 transfiere el fragmento y provoca la IRQ.
4. `oled_i2c_isr()` lee/limpia la causa y publica estado compacto.
5. La siguiente vuelta del superloop consume el evento y agenda el siguiente
   paso.

## Contenido de la ISR

1. `oled_i2c_isr()` consulta el estado del periférico y limpia las causas
   observadas.
2. Ignora una interrupción sin transferencia activa o sin causa reconocida.
3. Si ya existe `s_oled.irq_event_pending`, incrementa
   `s_oled.irq_event_overrun_count`; conserva el primer evento para que el
   superloop pueda procesarlo.
4. En otro caso clasifica `NACK`, timeout, arbitraje defensivo o
   `MST_COMPLETE`, actualiza el contador correspondiente y escribe
   `s_oled.irq_last_status` antes de publicar `irq_event_pending`.
5. No modifica la cola ni la FSM; no llama a logs, no transmite, no espera y
   no dibuja.

La ISR está marcada `IRAM_ATTR` y asignada con `ESP_INTR_FLAG_IRAM` y
`ESP_INTR_FLAG_LEVEL1`. La prioridad 1 es de nivel bajo. La IRQ se asigna en
el núcleo que ejecutó `oled_init()`; la API y `oled_service()` deben correr en
ese mismo núcleo.

## Procesamiento diferido

| Evento | Acción de `oled_service()` |
|:--|:--|
| `DONE` (`MST_COMPLETE`) | Confirma el fragmento, actualiza página/columna/fase y agenda el siguiente paso. |
| `NACK` | Entra a `OLED_STATE_ERROR` con `ESP_ERR_INVALID_RESPONSE`. |
| Timeout del hardware o de software | Entra a `OLED_STATE_ERROR` con `ESP_ERR_TIMEOUT`. |
| Causa de arbitraje defensiva | Entra a `OLED_STATE_ERROR` con `ESP_ERR_INVALID_STATE`; el arbitraje I2C está desactivado en la configuración actual. |
| Sin evento por más de 100 ms | El timeout software se detecta cuando el superloop vuelve a llamar al servicio. |

La ISR no almacena una cola de eventos: usa un solo evento pendiente. Por eso
`irq_event_overrun_count` mide causas descartadas por esa limitación. Es
independiente de `dropped_packets`, que mide solicitudes de pantalla
rechazadas porque la cola de ocho paquetes está llena.

## Estados y reintento

```text
UNINIT --secuencia SSD1306 terminada--> READY
  ^                                      |
  |                                      | NACK / timeout / error
  |                                      v
  +--- oled_recover_from_error() ------ ERROR
```

Al recuperarse se reinicia el periférico y se vuelve a mandar la configuración
del panel. La cola se conserva; al terminar la inicialización se reintenta
desde el principio el paquete que está en su cabeza. `app_main()` solicita
reintentos cada segundo mientras detecte `ERROR`. En caso de desconexión,
reconectar físicamente SDA y SCL antes de observar la recuperación.

## Reglas de concurrencia y límites

- No se usa una primitiva explícita de FreeRTOS para comunicar ISR y superloop.
- Los campos compartidos se protegen en secciones cortas mediante el
  enmascaramiento de la IRQ local asignada; `volatile` solo no basta.
- Un productor de API, un único contexto de aplicación y el núcleo asignador
  de IRQ son parte del contrato.
- I2C0 está configurado para maestro único; no se comparte con otro maestro.
- El tiempo del superloop determina cuándo se procesa un evento o timeout.
- El Task Watchdog sigue configurado; el proyecto deshabilita solo la
  comprobación de Idle0 para permitir el superloop continuo requerido.

