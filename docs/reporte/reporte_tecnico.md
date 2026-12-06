# Reporte técnico — Driver OLED SSD1306 mediante I2C

**Materia:** Sistemas Digitales Avanzados  
**Práctica:** Drivers con interrupciones para ESP32  
**Equipo:** 4  
**Periférico:** Display OLED SSD1306 128×64 mediante I2C  
**Plataforma:** ESP32 clásico  
**ESP-IDF:** v6.1  
**Fecha:** 26 de octubre de 2026  
**Commit de referencia:** `49805de`

---

# 1. Introducción

El objetivo de esta práctica fue diseñar, implementar, documentar y validar un driver propio para un periférico conectado al ESP32, utilizando una arquitectura basada en funciones, interrupciones y un superloop de aplicación.

Para el proyecto se seleccionó un display OLED basado en el controlador SSD1306, con una resolución de 128×64 píxeles y comunicación mediante el bus I2C.

La selección del OLED permite trabajar con un periférico externo real y, al mismo tiempo, demostrar los conceptos fundamentales solicitados en la práctica: configuración del bus, transmisión de datos, atención mediante interrupciones, manejo de errores, procesamiento diferido y diseño de una API reutilizable.

La práctica establece explícitamente que la aplicación debe utilizar un superloop en `app_main()` y que no deben utilizarse servicios RTOS explícitos para resolver la lógica de la aplicación. También exige que la ISR sea breve y que el procesamiento posterior al evento se realice desde el bucle principal.

Por este motivo, la arquitectura desarrollada separa las responsabilidades entre la aplicación principal y el driver del OLED.

---

# 2. Objetivos

## 2.1 Objetivo general

Desarrollar un driver funcional para un display OLED SSD1306 de 128×64 píxeles conectado al ESP32 mediante I2C, incorporando atención de eventos mediante interrupciones y procesamiento diferido desde el superloop de la aplicación.

## 2.2 Objetivos específicos

- Configurar el periférico I2C del ESP32.
- Establecer comunicación con el controlador SSD1306.
- Implementar una API propia para controlar el display.
- Separar la lógica de aplicación de la implementación interna del driver.
- Utilizar una interrupción asociada a la comunicación I2C.
- Mantener la rutina de interrupción lo más corta posible.
- Comunicar los eventos de la ISR al superloop mediante estado compartido.
- Procesar los eventos fuera del contexto de interrupción.
- Implementar una estrategia de recuperación ante errores de comunicación.
- Contabilizar eventos exitosos, errores y pérdida/saturación de eventos.
- Documentar el código mediante comentarios Doxygen.
- Registrar evidencia reproducible mediante logs seriales.
- Versionar el proyecto mediante Git.
- Documentar el montaje físico y las conexiones utilizadas.

---

# 3. Requisitos de la práctica considerados

La guía de la práctica establece tres capas conceptuales para el desarrollo del driver:

1. **Acceso al periférico:** comunicación con registros, comandos o bus.
2. **API:** funciones que proporcionan la semántica del dispositivo.
3. **ISR:** reacción mínima y señalización del evento.

Para el caso del I2C maestro, el mínimo funcional establecido es realizar operaciones de escritura/lectura con finalización mediante ISR o evento y hacer visible el error de comunicación, particularmente el NACK.

También se establece que no basta con realizar polling continuamente: debe existir una interrupción real asociada al periférico y el procesamiento debe trasladarse al bucle principal.

---

# 4. Hardware utilizado

El sistema está compuesto por:

- ESP32 clásico.
- Display OLED SSD1306 de 128×64 píxeles.
- Protoboard.
- Cables de conexión.
- Alimentación de 3.3 V.
- Bus I2C.

La conexión utilizada es:

| Señal | ESP32 | OLED |
|---|---|---|
| GND | GND | GND |
| VCC | 3V3 | VCC |
| SDA | GPIO21 | SDA |
| SCL | GPIO22 | SCL |

El display utiliza la dirección I2C de siete bits `0x3C`.

El diagrama de conexión elaborado para el proyecto muestra físicamente la conexión entre el ESP32 y el módulo OLED, incluyendo las líneas de alimentación y las señales SDA/SCL.

---

# 5. Configuración del sistema

La evidencia de ejecución permite identificar las características del firmware utilizado durante la validación.

El sistema fue ejecutado con:

- **ESP-IDF:** v6.1
- **Proyecto:** `Driver_I2C`
- **Commit:** `49805de`
- **Microcontrolador:** ESP32
- **Revisión del chip:** v3.1
- **Frecuencia de CPU observada:** 160 MHz
- **Flash reportada por la imagen:** 2 MB
- **Bus utilizado:** I2C0
- **SDA:** GPIO21
- **SCL:** GPIO22
- **Dirección OLED:** `0x3C`

El monitor serial confirma explícitamente la versión de ESP-IDF, la revisión del chip y el commit utilizado para la aplicación.

---

# 6. Arquitectura del software

La aplicación se diseñó utilizando una arquitectura de superloop.

La estructura conceptual es:

```text
                    ┌─────────────────────┐
                    │      app_main()     │
                    │                     │
                    │    Inicialización   │
                    │         │           │
                    │         ▼           │
                    │   oled_init()       │
                    │         │           │
                    │         ▼           │
                    │    SUPERLOOP        │
                    │         │           │
                    │         ▼           │
                    │   oled_service()    │
                    └─────────┬───────────┘
                              │
                              │ procesamiento
                              │ diferido
                              ▼
                    ┌─────────────────────┐
                    │   oled_driver.c     │
                    │                     │
                    │ API                 │
                    │ FSM                 │
                    │ I2C                 │
                    │ Cola                │
                    │ Estado compartido   │
                    │ ISR                 │
                    └─────────┬───────────┘
                              │
                              ▼
                         I2C ESP32
                              │
                              ▼
                         SSD1306
```

La responsabilidad de `main.c` es coordinar la aplicación.

El driver encapsula la implementación del OLED y del I2C, mientras que `oled_service()` funciona como punto de procesamiento diferido.

Esta organización permite mantener la ISR separada de las operaciones de mayor duración.

---

# 7. Superloop y ausencia de servicios RTOS explícitos

Uno de los requisitos fundamentales de la práctica fue utilizar una lógica basada en funciones y un superloop en `app_main()` sin utilizar explícitamente tareas, colas, semáforos, mutexes, notificaciones ni retardos de FreeRTOS.

Por lo tanto, la aplicación no crea tareas propias ni utiliza primitivas RTOS para coordinar la comunicación.

El flujo principal se basa conceptualmente en:

```c
void app_main(void)
{
    oled_init();

    for (;;)
    {
        oled_service();
    }
}
```

El superloop permite que los eventos capturados por la interrupción sean procesados posteriormente.

Es importante distinguir entre:

- **Uso explícito de servicios RTOS por el código del equipo:** no utilizado.
- **Funcionamiento interno de ESP-IDF:** forma parte de la implementación interna del framework y no constituye la arquitectura de aplicación desarrollada para esta práctica.

---

# 8. Inicialización del OLED

La inicialización comienza configurando el periférico I2C y los recursos necesarios para establecer comunicación con el SSD1306.

Posteriormente se envía la secuencia de comandos necesaria para configurar el controlador del display.

Entre los parámetros configurados se encuentran:

- Resolución 128×64.
- Dirección I2C `0x3C`.
- Modo de direccionamiento.
- Multiplexado.
- Orientación de segmentos.
- Orientación de páginas.
- Contraste.
- Charge pump.
- Configuración de pines COM.
- Encendido del display.

La función de inicialización no se considera equivalente a que el OLED ya esté completamente operativo. El sistema debe completar la secuencia de comunicación antes de declarar el estado de listo.

Esto permite que la aplicación distinga entre:

```text
UNINIT
   ↓
INIT
   ↓
READY
```

y que un error durante la inicialización pueda ser detectado y manejado.

---

# 9. Máquina de estados

El funcionamiento del driver se organiza mediante estados internos.

De forma conceptual, se consideran estados como:

```text
UNINIT
   │
   ▼
INIT
   │
   ├──── error ────► ERROR
   │
   ▼
READY
   │
   ▼
BUSY
   │
   ├──── error ────► ERROR
   │
   ▼
READY
```

La máquina de estados permite determinar qué operación se encuentra activa y qué debe hacer `oled_service()` cuando recibe una notificación procedente de la interrupción.

Esto evita que la ISR tenga que ejecutar la lógica completa de la operación.

---

# 10. Estrategia de interrupciones

La interrupción es una parte central de la práctica.

El objetivo no es simplemente "tener una ISR", sino demostrar correctamente la separación entre:

1. Evento generado por el periférico.
2. Reacción mínima dentro de la ISR.
3. Publicación del evento.
4. Procesamiento posterior en el superloop.

La arquitectura implementada utiliza una ISR asociada al periférico I2C.

El flujo conceptual es:

```text
        Transferencia I2C
               │
               ▼
        Hardware I2C
               │
               │ IRQ
               ▼
        ┌───────────────┐
        │      ISR      │
        ├───────────────┤
        │ Identifica    │
        │ la causa      │
        │               │
        │ Captura       │
        │ estado        │
        │               │
        │ Publica       │
        │ evento        │
        └───────┬───────┘
                │
                │ evento pendiente
                ▼
        ┌───────────────┐
        │  superloop    │
        │               │
        │ oled_service  │
        └───────┬───────┘
                │
                ▼
        Procesamiento
        diferido
```

La guía exige que la ISR sea corta, que la causa sea limpiada cuando corresponda y que el procesamiento se realice posteriormente mediante banderas, contadores o un buffer propio.

---

# 11. Estado compartido entre ISR y superloop

La ISR y el superloop necesitan compartir información.

Entre los elementos utilizados se encuentran indicadores y contadores para representar:

- Evento de interrupción pendiente.
- Último estado de la interrupción.
- Número de operaciones exitosas.
- Número de errores.
- Eventos de interrupción que llegaron mientras otro evento permanecía pendiente.
- Operaciones descartadas por saturación.

Las variables compartidas se manejan cuidadosamente porque `volatile` por sí solo no garantiza atomicidad ni sincronización completa.

Por ello, el acceso a determinadas variables compartidas debe mantenerse dentro de secciones críticas mínimas cuando sea necesario.

Este enfoque es consistente con la recomendación de la práctica de proteger el estado compartido entre ISR y superloop y no considerar `volatile` como un mecanismo completo de sincronización.

---

# 12. Contador de overrun de eventos

Se incorporó un contador destinado a identificar situaciones en las que una nueva interrupción ocurre mientras todavía existe un evento pendiente de procesar.

Conceptualmente:

```text
IRQ 1
 │
 ▼
evento pendiente = 1

IRQ 2 antes de oled_service()
 │
 ▼
evento ya pendiente
 │
 ▼
irq_event_overrun_count++
```

El objetivo de este contador no es representar errores I2C, sino identificar una posible sobrecarga del mecanismo de señalización.

Por ello:

- `irq_event_overrun_count` representa eventos de interrupción que llegaron antes de consumir el evento anterior.
- `irq_error_count` representa errores asociados con la comunicación.
- `dropped_packets` representa operaciones rechazadas debido a una cola llena.

Estos contadores representan situaciones diferentes y no deben interpretarse como equivalentes.

---

# 13. Cola de operaciones

Para evitar que una operación de pantalla tenga que completarse completamente antes de aceptar otra solicitud, se implementó una cola estática de operaciones.

La capacidad documentada es de ocho operaciones.

El comportamiento esperado es:

```text
Solicitud
   │
   ▼
¿Hay espacio?
   │
 ┌─┴──────────┐
 │            │
Sí           No
 │            │
 ▼            ▼
Encolar     Rechazar
             │
             ▼
      ESP_ERR_NO_MEM
             │
             ▼
     dropped_packets++
```

La cola permite separar al productor de solicitudes del mecanismo de transmisión I2C.

Esto es particularmente importante en una arquitectura cooperativa, porque el superloop procesa las operaciones una por una.

---

# 14. Comunicación con el SSD1306

El controlador SSD1306 utiliza comandos y datos enviados mediante I2C.

Las operaciones principales pueden dividirse conceptualmente en:

### Comandos

Utilizados para configurar el controlador:

```text
Display OFF
Clock
Multiplex
Offset
Start Line
Charge Pump
Memory Mode
Segment Remap
COM Scan
COM Pins
Contrast
Precharge
VCOMH
Normal Display
Display ON
```

### Datos

Utilizados para transferir el contenido visual correspondiente al framebuffer o a las operaciones de texto.

La transferencia se realiza por fragmentos para evitar mantener una única operación demasiado grande dentro de la lógica de servicio.

---

# 15. Manejo de texto

Para permitir una demostración funcional del OLED, se incorporó una representación de caracteres mediante una fuente bitmap.

El texto es convertido a datos gráficos antes de ser transmitido al display.

El objetivo de esta capa no es implementar una biblioteca gráfica completa, sino proporcionar una operación suficiente para demostrar que:

1. La aplicación puede solicitar texto.
2. El driver procesa la solicitud.
3. Los datos se transforman a información gráfica.
4. El contenido se envía mediante I2C.
5. El OLED muestra la información.

Esto permite utilizar el display como salida visible durante la demostración.

---

# 16. API pública

La API del driver se diseñó para ocultar los detalles internos del periférico.

Entre las operaciones documentadas se encuentran:

| Función | Responsabilidad |
|---|---|
| `oled_init()` | Inicializa el hardware y el driver |
| `oled_deinit()` | Libera los recursos utilizados |
| `oled_clear_async()` | Solicita el borrado del display |
| `oled_print_line()` | Solicita la escritura de una línea |
| `oled_get_status()` | Obtiene estado y contadores |
| `oled_recover_from_error()` | Ejecuta recuperación después de un error |
| `oled_service()` | Procesa eventos diferidos |

El diseño sigue la recomendación de la práctica de disponer de una API clara y reutilizable, con funciones de inicialización, operaciones del dispositivo y códigos de error.

---

# 17. Manejo de errores

Uno de los aspectos más importantes del driver es que un error de comunicación no se interpreta simplemente como "el OLED dejó de funcionar".

Se diferencian diferentes situaciones.

## 17.1 Error de respuesta I2C

Durante las pruebas se observó:

```text
ESP_ERR_INVALID_RESPONSE
```

Este error fue generado cuando se interrumpió físicamente la comunicación con el OLED.

El driver registra el error y conserva información suficiente para realizar posteriormente un reintento.

## 17.2 Timeout

El diseño contempla un timeout de software de 100 ms.

Sin embargo, el timeout inducido específicamente todavía debe validarse mediante una prueba independiente.

Por lo tanto:

**Estado actual: pendiente de evidencia reproducible.**

## 17.3 Saturación de cola

Cuando la cola alcanza su capacidad máxima, la operación adicional debe devolver:

```text
ESP_ERR_NO_MEM
```

y aumentar:

```text
dropped_packets
```

La funcionalidad está contemplada por el diseño, pero la prueba específica de saturación todavía debe capturarse.

## 17.4 Overrun de eventos

Cuando una nueva interrupción ocurre mientras existe un evento pendiente, se incrementa:

```text
irq_event_overrun_count
```

La prueba de carga correspondiente todavía debe ejecutarse y documentarse.

---

# 18. Estrategia de recuperación

Después de un error de comunicación, el driver no descarta inmediatamente toda la información pendiente.

La estrategia consiste conceptualmente en:

```text
ERROR
  │
  ▼
Detectar operación pendiente
  │
  ▼
Reiniciar/reconfigurar I2C
  │
  ▼
Reinicializar SSD1306
  │
  ▼
Reintentar operación
  │
  ▼
READY
```

Esta estrategia fue comprobada parcialmente mediante la prueba de desconexión y reconexión del OLED.

---

# 19. Prueba de arranque y comunicación nominal

El registro `build_261026.txt` contiene una ejecución real del firmware correspondiente al commit `49805de`.

Durante el arranque se identifica:

```text
Project name:     Driver_I2C
App version:      49805de
ESP-IDF:          v6.1
Chip rev:         v3.1
```

Posteriormente la aplicación identifica el dispositivo:

```text
SSD1306 128x64 / I2C0 / Equipo 4
SDA GPIO21, SCL GPIO22, direccion 0x3C
```

Durante el inicio se presenta inicialmente un error:

```text
ESP_ERR_INVALID_RESPONSE
```

con:

```text
I2C ok=0
I2C error=1
IRQ overrun=0
paquetes perdidos=0
```

Posteriormente el driver reintenta la operación y alcanza:

```text
OLED listo; I2C ok=2, IRQ overrun=0, paquetes perdidos=0
```

Estos resultados están registrados directamente en el log serial.

---

# 20. Prueba de desconexión y reconexión

Se realizó una prueba específica para comprobar el comportamiento del sistema ante una interrupción física de la comunicación I2C.

Inicialmente el OLED se encontraba operativo:

```text
OLED listo; I2C ok=2, IRQ overrun=0, paquetes perdidos=0
```

Posteriormente se produjo una falla de comunicación.

El driver reportó:

```text
ESP_ERR_INVALID_RESPONSE
```

y el contador de errores aumentó progresivamente.

El sistema indicó explícitamente:

```text
Reintentando la operación I2C pendiente
```

La secuencia registrada fue:

```text
I2C ok=200, I2C error=2
I2C ok=200, I2C error=3
I2C ok=200, I2C error=4
I2C ok=200, I2C error=5
```

Finalmente, después de la reconexión, el sistema volvió a indicar:

```text
OLED listo; I2C ok=202, IRQ overrun=0, paquetes perdidos=0
```

La evidencia demuestra tres aspectos importantes:

1. El fallo físico fue detectado.
2. El error fue registrado.
3. El sistema realizó reintentos y posteriormente recuperó la comunicación.

El log completo conserva esta secuencia sin cortes.

---

# 21. Evidencia física

Se elaboró un diagrama del montaje utilizado durante la integración del sistema.

El montaje contiene:

```text
ESP32
 │
 ├── 3V3 ──────────► VCC OLED
 │
 ├── GND ──────────► GND OLED
 │
 ├── GPIO21 ───────► SDA OLED
 │
 └── GPIO22 ───────► SCL OLED
```

La imagen `diagramaCircuito.png` documenta visualmente la conexión del ESP32 con el módulo OLED sobre protoboard.

La dirección `0x3C` y la configuración de los pines también están confirmadas por el log de ejecución.

---

# 22. Documentación mediante Doxygen

El código fue preparado para utilizar comentarios compatibles con Doxygen.

La documentación contempla:

- Descripción de archivos.
- Descripción de funciones.
- Parámetros.
- Valores de retorno.
- Estados.
- Contexto de ejecución.
- Restricciones de la API.
- Comunicación entre ISR y superloop.
- Variables compartidas.
- Manejo de errores.

Esto es necesario porque la práctica establece explícitamente la documentación del driver mediante Doxygen como parte de la entrega.

La documentación generada debe mantenerse sincronizada con la versión del código entregada.

---

# 23. Control de versiones mediante Git

El proyecto se comenzó a versionar mediante Git desde las primeras etapas de desarrollo.

Esto permite:

- Recuperar versiones anteriores.
- Identificar cambios.
- Comparar implementaciones.
- Mantener evidencia de evolución.
- Relacionar logs con versiones específicas del firmware.
- Recuperar una implementación anterior en caso de introducir cambios no deseados.

La guía de la práctica establece que todo el trabajo debe desarrollarse y entregarse en un repositorio de GitHub desde el inicio, incluyendo código, documentación, diagramas, pruebas y evidencias. También solicita que los cambios de los integrantes sean identificables mediante el historial de Git.

El firmware utilizado en la evidencia principal corresponde al commit:

```text
49805de
```

Por lo tanto, los resultados pueden asociarse con una versión concreta del código.

---

# 24. Organización de las evidencias

La carpeta de evidencias se utiliza para conservar registros obtenidos directamente durante las pruebas.

Actualmente se dispone de:

```text
evidencias/
├── build_261026.txt
├── desconexion_261026.txt
└── montaje-final.jpg / diagramaCircuito.png
```

Cada evidencia debe incluir, cuando sea posible:

- Fecha.
- Versión o commit.
- Hardware.
- Procedimiento.
- Resultado esperado.
- Resultado observado.
- Contadores antes de la prueba.
- Contadores después de la prueba.
- Responsable.

La práctica establece que la entrega debe incluir pruebas y evidencias versionadas dentro del repositorio.

---

# 25. Matriz de validación

| Prueba | Resultado esperado | Estado |
|---|---|---|
| Arranque normal | Inicialización del OLED y estado listo | Realizada |
| Comunicación I2C | Transferencias exitosas | Realizada |
| Desconexión del OLED | Detección del error | Realizada |
| Reconexión del OLED | Recuperación mediante reintento | Realizada |
| Conteo de errores | Incremento ante fallos | Realizada |
| Timeout de 100 ms | Generación de timeout distinguible | Pendiente |
| Saturación de cola | `ESP_ERR_NO_MEM` y `dropped_packets` | Pendiente |
| Ráfaga de IRQ | Medición de `irq_event_overrun_count` | Pendiente |
| Build reproducible | Registro explícito de `idf.py build` | Pendiente de captura formal |
| Doxygen | Generación final desde el entorno de entrega | Pendiente de verificación final |

La separación entre resultados comprobados y pruebas pendientes es intencional. La documentación de la práctica exige que las pruebas se respalden con evidencia real y no únicamente con la existencia de código que contemple determinado caso.

---

# 26. Limitaciones actuales

Durante el desarrollo se identificaron varias limitaciones que deben considerarse antes de la entrega final.

## 26.1 Timeout

Aunque el driver contempla un timeout de 100 ms, todavía falta generar una condición controlada que permita demostrarlo experimentalmente.

## 26.2 Saturación

La cola está diseñada para manejar un número limitado de operaciones, pero falta realizar una prueba específica de saturación.

## 26.3 Overrun

El contador de overrun está implementado para identificar eventos que llegan antes de procesar el evento anterior, pero todavía falta medirlo bajo una carga controlada.

## 26.4 Evidencia de compilación

El log disponible demuestra que el firmware arrancó y proporciona información de compilación, pero debe conservarse además una salida directa de:

```bash
idf.py build
```

para presentar una evidencia formal del proceso de compilación.

## 26.5 Doxygen

La documentación fuente está preparada, pero la generación final debe ejecutarse desde el entorno que se utilizará para la entrega y conservarse como evidencia reproducible.

## 26.6 Hardware

La fotografía/diagrama debe corresponder al montaje final utilizado durante la demostración y mostrar claramente las conexiones del OLED.

---

# 27. Problemas encontrados durante el desarrollo

Durante el proceso se identificaron varios puntos que requirieron corrección o revisión.

### 27.1 Uso inicial de FreeRTOS explícito

Una versión inicial del código utilizaba funciones de FreeRTOS directamente, incluyendo retardos mediante `vTaskDelay()`.

Esto no correspondía con el enfoque solicitado por la práctica.

La aplicación fue reorganizada para utilizar el superloop de `app_main()` y `oled_service()`.

### 27.2 Inclusión directa del archivo `.c`

Una versión anterior utilizaba:

```c
#include "oled_driver.c"
```

desde `main.c`.

Esta práctica no es adecuada porque el archivo `.c` debe ser compilado por el sistema de construcción y enlazado como parte del componente.

La aplicación debe incluir únicamente:

```c
#include "oled_driver.h"
```

mientras que `oled_driver.c` se registra como fuente del componente.

### 27.3 Separación de responsabilidades

También fue necesario separar claramente:

```text
main.c
    │
    ▼
API pública
    │
    ▼
oled_driver.c
    │
    ├── I2C
    ├── SSD1306
    ├── ISR
    ├── estado
    └── servicio
```

Esto facilita la explicación del proyecto durante la demostración.

### 27.4 Manejo de errores

La prueba de desconexión permitió comprobar que el manejo de errores no podía limitarse a imprimir un mensaje.

El sistema necesitaba:

- detectar el error;
- registrar el contador;
- conservar la operación pendiente;
- reintentar;
- recuperar el estado del OLED.

La prueba de desconexión permitió comprobar este comportamiento.

---

# 28. Cumplimiento con la arquitectura solicitada

La arquitectura implementada se alinea con los puntos principales solicitados por la práctica:

| Requisito | Implementación |
|---|---|
| API propia | Sí |
| Superloop | Sí |
| ISR/callback | Sí |
| ISR corta | Sí |
| Procesamiento diferido | Sí |
| Estado compartido | Sí |
| Contadores | Sí |
| Manejo de errores | Sí |
| Recuperación | Sí |
| Doxygen | Preparado |
| Evidencia serial | Sí |
| Git/GitHub | Sí |
| Pruebas de hardware | Sí |
| Servicios RTOS explícitos | No |

La rúbrica asigna especial importancia a la API, las interrupciones, la organización funcional, la correcta operación en hardware y la calidad del código.

En particular, para obtener una valoración alta en el apartado de interrupciones no basta con tener una ISR; se requiere una ISR corta, procesamiento diferido y, para el nivel superior, manejo y medición de pérdida de eventos y pruebas de carga.

---

# 29. Resultados obtenidos

A partir de las evidencias actualmente disponibles, se puede afirmar que:

1. El firmware fue ejecutado correctamente en un ESP32 clásico.
2. La aplicación fue ejecutada utilizando ESP-IDF v6.1.
3. El firmware utilizado puede identificarse mediante el commit `49805de`.
4. El sistema identificó correctamente el OLED SSD1306.
5. El OLED se configuró mediante I2C0.
6. Las líneas SDA y SCL utilizadas fueron GPIO21 y GPIO22.
7. La dirección del dispositivo fue `0x3C`.
8. Se observaron transferencias I2C exitosas.
9. Se detectó experimentalmente un fallo de comunicación.
10. El fallo fue identificado como `ESP_ERR_INVALID_RESPONSE`.
11. El contador de errores I2C se incrementó durante la falla.
12. El sistema realizó múltiples intentos de recuperación.
13. Después de la reconexión se recuperó la comunicación.
14. El contador de operaciones exitosas volvió a incrementarse.
15. No se observaron eventos de overrun en las pruebas registradas.
16. No se observaron paquetes perdidos en las pruebas registradas.

El log final de la prueba de desconexión muestra:

```text
OLED listo; I2C ok=202, IRQ overrun=0, paquetes perdidos=0
```

lo que proporciona una evidencia concreta de recuperación posterior al fallo.

---

# 30. Trabajo pendiente

Antes de considerar terminada la validación del proyecto se recomienda completar:

1. Ejecutar la prueba de timeout de 100 ms.
2. Registrar el resultado en un archivo independiente.
3. Ejecutar la prueba de saturación de la cola.
4. Verificar `ESP_ERR_NO_MEM`.
5. Verificar el incremento de `dropped_packets`.
6. Ejecutar una prueba de ráfaga para generar carga sobre el mecanismo de eventos.
7. Registrar `irq_event_overrun_count`.
8. Ejecutar `idf.py build` y guardar la salida completa.
9. Generar Doxygen desde el entorno final.
10. Guardar el resultado de generación de documentación.
11. Actualizar la fotografía del montaje si la fotografía disponible no corresponde al montaje final.
12. Verificar que todos los logs indiquen el commit utilizado.
13. Verificar que el README enlace correctamente a todas las evidencias.
14. Confirmar que los documentos entregados correspondan al mismo commit final.

---

# 31. Conclusiones

El desarrollo permitió implementar y probar un driver para un display OLED SSD1306 utilizando comunicación I2C en un ESP32.

La principal característica del diseño es la separación entre la atención de la interrupción y el procesamiento de la aplicación. La ISR realiza únicamente la reacción necesaria ante el evento, mientras que el superloop ejecuta posteriormente el procesamiento mediante `oled_service()`.

La integración con el hardware fue comprobada mediante registros seriales reales. La prueba más significativa fue la desconexión física de la comunicación I2C, ya que permitió observar el comportamiento del sistema frente a una condición de error real.

Durante esta prueba se produjo `ESP_ERR_INVALID_RESPONSE`, el contador de errores aumentó y el driver realizó múltiples reintentos. Después de restaurar la conexión, el OLED volvió a quedar operativo y el contador de operaciones exitosas continuó incrementándose.

Esto demuestra que el proyecto no se limita a una comunicación nominal, sino que incorpora mecanismos de detección y recuperación ante fallas.

También se estableció una estructura de documentación y versionado que permite relacionar el comportamiento observado con una versión concreta del firmware. La evidencia principal corresponde al commit `49805de`, ejecutado con ESP-IDF v6.1.

Sin embargo, todavía no debe considerarse completa la validación del proyecto hasta ejecutar las pruebas específicas de timeout, saturación de cola y overrun de eventos, además de conservar formalmente la salida de compilación y la generación final de Doxygen.

En consecuencia, el estado actual del proyecto puede considerarse **funcional en comunicación nominal y recuperación ante desconexión**, con una base de arquitectura y documentación preparada para completar las pruebas de casos límite requeridas por la práctica.

---

# 32. Referencias

- Guía de práctica **Drivers con interrupciones para ESP32**, Sistemas Digitales Avanzados, 19 de octubre de 2026.
- Documentación de ESP-IDF utilizada durante el desarrollo.
- Documentación del controlador SSD1306.
- Registros seriales obtenidos durante las pruebas del equipo.
- Repositorio Git del proyecto y commit `49805de`.

La práctica establece que el repositorio debe contener código, documentación, diagramas, pruebas y evidencias, además de conservar un historial de cambios identificable mediante Git.