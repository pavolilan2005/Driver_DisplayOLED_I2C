# Referencias técnicas

Fuentes consultadas para las decisiones de implementación y documentación.
La práctica en PDF entregada por el equipo es la autoridad principal para los
criterios académicos; las referencias siguientes justifican el comportamiento
de las APIs y componentes externos.

1. Espressif Systems, *ESP-IDF Programming Guide v6.1 — Interrupt Allocation
   (ESP32)*. Describe asignación de núcleo, prioridad y restricciones de
   interrupciones.
   <https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32/api-reference/system/intr_alloc.html>
2. Espressif Systems, *ESP-IDF Programming Guide v6.1 — I2C*.
   <https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/i2c.html>
3. Espressif Systems, fuente de `esp_cpu.h`, tag `v6.1`. API de habilitación,
   deshabilitación y lectura de máscaras de interrupción de CPU.
   <https://github.com/espressif/esp-idf/blob/v6.1/components/esp_hw_support/include/esp_cpu.h>
4. Doxygen, *Configuration*. `EXTRACT_ALL=YES` afecta la advertencia de
   elementos no documentados; por eso esta configuración usa `NO`.
   <https://www.doxygen.nl/manual/config.html>
5. Solomon Systech, *SSD1306 OLED/PLED Segment/Common Driver with Controller*.
   Página del fabricante/distribuidor con documentación del controlador.
   <https://www.orientdisplay.com/controller-datasheets/solomon/>
6. Adafruit Industries, *Adafruit GFX Library — classic 5×7 ASCII bitmap font*
   y licencia BSD-3-Clause. La tabla del proyecto contiene glifos que
   coinciden con esa fuente; la procedencia exacta no está registrada y debe
   confirmarse por el equipo antes de afirmar autoría.
   <https://github.com/adafruit/Adafruit-GFX-Library/blob/master/glcdfont.c>
   · <https://github.com/adafruit/Adafruit-GFX-Library/blob/master/license.txt>
7. Guía de la práctica *Drivers ESP32 baremetal*, material académico de referencia para esta
   revisión, pp. 6, 10–12, 17–18 y 22–24. Define entregables, rúbrica,
   configuración de Doxygen y restricciones de la arquitectura superloop/ISR.

## Criterio de uso

Las referencias de ESP-IDF respaldan el comportamiento específico de la
versión; las páginas de fabricantes respaldan el controlador/periférico. La
posible procedencia de la fuente se expresa como pendiente, no como una
atribución confirmada. No se incluyen fragmentos extensos de código de terceros
en esta documentación.

