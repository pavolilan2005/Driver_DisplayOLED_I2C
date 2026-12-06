# Evidencias de validación

Guardar aquí evidencia creada por el equipo. Cada archivo debe tener fecha,
versión/commit del firmware y descripción. No se debe convertir una prueba
pendiente en resultado por el solo hecho de que el código la contemple.

## Archivos anexados

- `build-<fecha>.txt`: salida de `idf.py build` y versión exacta de ESP-IDF.
- `nominal-<fecha>.txt`: log serial con inicialización, `OLED_STATE_READY` y
  contador en marcha.
- `desconexion-reconexion-<fecha>.txt`: log sin cortes donde se identifique la
  desconexión, el error esperado y la recuperación al reconectar.
- `timeout-<fecha>.txt`: resultado de una falla que provoque el timeout
  software de 100 ms, distinguible de NACK.
- `cola-<fecha>.txt`: resultado al solicitar más de ocho paquetes sin drenar
  servicio; verificar retorno `ESP_ERR_NO_MEM` y `dropped_packets`.
- `overrun-<fecha>.txt`: prueba de ráfaga que permita evaluar
  `irq_event_overrun_count`.
- `montaje-final.jpg`: foto legible de las conexiones y pantalla final.

