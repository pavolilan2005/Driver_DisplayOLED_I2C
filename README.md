# Driver I2C para OLED SSD1306

Driver de bajo nivel para controlar una pantalla OLED SSD1306 de 128 × 64 por I2C en un ESP32 clásico con ESP-IDF 6.1. La aplicación usa un superloop cooperativo; la ISR publica eventos y el procesamiento diferido se realiza mediante `oled_service()`.

## Características

- Control directo del periférico I2C0 del ESP32.
- API pública para inicialización, texto, estado, recuperación y liberación.
- Cola estática de ocho paquetes y transferencias fragmentadas no bloqueantes.
- ISR breve con contadores de éxito, error y overrun.
- Recuperación tras errores de comunicación.

## Hardware

| OLED SSD1306 | ESP32 clásico |
| --- | --- |
| GND | GND |
| VCC | 3V3 (confirma el rango del módulo) |
| SDA | GPIO21 |
| SCL | GPIO22 |

La dirección I2C configurada es `0x3C` y la velocidad del bus es 100 kHz. Verifica que el montaje tenga resistencias pull-up adecuadas.

## Compilar y flashear

Requiere ESP-IDF v6.1 y el entorno configurado (`IDF_PATH`). Desde la raíz del proyecto:

```sh
idf.py set-target esp32
idf.py build
idf.py -p PORT flash monitor
```

Sustituye `PORT` por el puerto serial de la placa. El proyecto está configurado para el ESP32 clásico. El Dev Container usa la imagen fijada a ESP-IDF v6.1; está pensado para compilar y no configura acceso USB para flasheo.

## Documentación y validación

- [Brief técnico](docs/brief.md)
- [Contrato de la API](docs/contrato.md)
- [Flujo de interrupción](docs/diagrama_irq.md)
- [Referencias técnicas](docs/referencias.md)
- [Avisos de terceros](docs/third_party_notices.md)
- [Reporte técnico](docs/reporte/reporte_tecnico.md)
- [Evidencias disponibles](docs/evidencias/)

Las evidencias existentes documentan el funcionamiento nominal y la recuperación tras desconexión. Timeout inducido, saturación de cola, overrun, compilación limpia y regeneración final de Doxygen siguen pendientes de evidencia formal; no se presentan aquí como pruebas realizadas.

Genera la documentación API desde la raíz con:

```sh
doxygen Doxyfile
```

La salida se escribe en `.build/doxygen/` y no forma parte del código fuente.

## Autoría y licencia

Proyecto personal de Pablo Rivera (`PavoRivera`). Esta carpeta no contiene el historial Git previo.

No se ha asignado aún una licencia al proyecto. La procedencia de algunos glifos de la fuente bitmap 5 × 7 está pendiente de confirmar; consulta [avisos de terceros](docs/third_party_notices.md) antes de redistribuir o elegir una licencia.



