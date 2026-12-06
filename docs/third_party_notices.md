\page third_party_notices Avisos de componentes de terceros

# Avisos de componentes de terceros

## Fuente bitmap 5 × 7 — procedencia por confirmar

La tabla `s_font_alnum` de `main/oled_driver.c` contiene varios patrones de
glifo byte por byte iguales a caracteres de la fuente ASCII clásica 5 × 7 de
Adafruit GFX, y otros patrones son diferentes. El historial del proyecto no
identifica su origen. Esta coincidencia es indicio de posible adaptación,
pero no demuestra la procedencia. El equipo debe verificar con quienes
escribieron la tabla y dejar el resultado asentado antes de declarar que la
fuente fue creada desde cero.

La referencia consultada es
[Adafruit GFX `glcdfont.c`](https://github.com/adafruit/Adafruit-GFX-Library/blob/master/glcdfont.c).
Si se confirma que se adaptó esa fuente, debe conservarse el aviso BSD de
Adafruit incluido abajo en distribuciones de fuente y binario, conforme a
las condiciones de la licencia. Si el equipo confirma otra fuente, sustituir
esta nota por su autor, licencia y aviso correspondientes. No borrar este
pendiente sin documentar la verificación.

### Aviso BSD de Adafruit (aplicable si se confirma la adaptación)

```text
Software License Agreement (BSD License)

Copyright (c) 2012 Adafruit Industries. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:
- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

No se conoce otro código de terceros incorporado al driver a la fecha de esta
revisión. Confirmar esa declaración con el historial completo antes de una
redistribución pública.
