/**
 * @file oled_driver.h
 * @brief API pública del driver no bloqueante para OLED SSD1306 por I2C.
 * @author PavoRivera
 *
 * @details
 * El módulo controla un panel SSD1306 de 128 x 64 píxeles conectado a I2C0.
 * La aplicación encola operaciones mediante esta interfaz y llama a
 * oled_service() desde un superloop cooperativo. Una ISR propia publica el
 * resultado de cada transacción; el servicio procesa el evento y programa el
 * siguiente fragmento sin esperar a que termine la transferencia.
 *
 * @section oled_api_contract Contrato de uso
 * - Llamar a todas las funciones públicas desde un único contexto normal,
 *   normalmente el superloop de app_main().
 * - Llamar a oled_service() continuamente después de oled_init().
 * - No llamar a la API desde una ISR.
 * - El driver reserva I2C0, GPIO21 (SDA) y GPIO22 (SCL) mientras está activo.
 * - La API no crea tareas ni llama explícitamente a primitivas de FreeRTOS.
 * - Llamar a oled_init(), oled_service() y al resto de la API desde el mismo
 *   contexto y núcleo; el manejador I2C se asigna en el núcleo que ejecuta
 *   oled_init(). La interfaz no es segura para varios productores.
 * - La comunicación ISR-superloop protege las lecturas compartidas mediante
 *   una sección breve que enmascara la interrupción propia del driver.
 *
 * @see oled_service(), oled_init(), oled_diag_t
 */
#ifndef OLED_DRIVER_H
#define OLED_DRIVER_H

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup oled_driver_api API pública del driver OLED
 * @brief Interfaz no bloqueante para el panel SSD1306 conectado a I2C0.
 *
 * @details Las operaciones se copian a una cola estática y avanzan cuando
 *          app_main() ejecuta oled_service(). La ISR solo publica eventos de
 *          hardware; no llama a funciones de esta API.
 * @{
 */

/** @brief Ancho físico del panel, expresado en píxeles. */
#define OLED_WIDTH             128U
/** @brief Alto físico del panel, expresado en píxeles. */
#define OLED_HEIGHT            64U
/** @brief Número de páginas SSD1306; cada página contiene ocho filas. */
#define OLED_PAGE_COUNT        8U
/** @brief Número máximo de operaciones en la cola circular. */
#define OLED_QUEUE_CAPACITY    8U
/** @brief Renglones lógicos disponibles con la fuente ampliada 2x. */
#define OLED_TEXT_ROWS         4U
/** @brief Máximo de caracteres procesados por renglón de texto. */
#define OLED_LINE_MAX_CHARS    10U

/** @brief Estados públicos de la máquina de estados del driver. */
typedef enum {
    OLED_STATE_UNINIT = 0, /**< Recursos no inicializados o panel aún configurándose. */
    OLED_STATE_READY  = 1, /**< Panel configurado; se aceptan operaciones. */
    OLED_STATE_ERROR  = 2  /**< Error de transferencia; el despacho está detenido. */
} oled_state_t;

/**
 * @brief Snapshot de estado y contadores de diagnóstico.
 *
 * @details Los contadores se actualizan durante la ejecución del driver.
 * queue_load incluye el paquete activo y los que esperan en la cola.
 * irq_event_overrun_count cuenta causas de IRQ reconocidas que no se pudieron
 * publicar porque ya había otro evento pendiente. dropped_packets cuenta
 * operaciones rechazadas por saturación de la cola de aplicación.
 * irq_error_count contabiliza NACK y timeout de hardware o software. La
 * detección de arbitraje multi-maestro está deshabilitada en esta versión.
 * last_error conserva el último error I2C o de saturación de cola; un
 * resultado ESP_OK de
 * oled_get_status() solo significa que se copió el snapshot correctamente.
 */
typedef struct {
    oled_state_t state;           /**< Estado actual de inicialización/operación. */
    uint32_t irq_ok_count;        /**< Transacciones completadas notificadas por I2C0. */
    uint32_t irq_error_count;     /**< NACK y timeout de hardware o software. */
    uint32_t irq_event_overrun_count; /**< Causas IRQ descartadas por evento pendiente. */
    uint32_t dropped_packets;     /**< Operaciones rechazadas por falta de espacio en cola. */
    uint8_t queue_load;           /**< Paquetes pendientes, incluido el que está activo. */
    esp_err_t last_error;         /**< Último error clasificado por el driver. */
} oled_diag_t;

/**
 * @brief Configura GPIO21/GPIO22, I2C0 e instala la ISR del driver.
 *
 * @details La dirección del panel es 0x3C y la frecuencia configurada es
 * 100 kHz. Esta función prepara los recursos del controlador; la secuencia
 * de comandos del SSD1306 se transmite posteriormente desde oled_service().
 *
 * @return ESP_OK si GPIO, I2C0 e ISR quedaron preparados.
 * @retval ESP_ERR_INVALID_STATE Si ya existe una inicialización activa.
 * @retval Otro código ESP-IDF Si falla la configuración GPIO o la asignación
 *         del manejador de interrupción.
 *
 * @note Después de ESP_OK, llama continuamente a oled_service() y consulta
 *       oled_get_status() hasta observar OLED_STATE_READY.
 * @note La IRQ se registra con prioridad nivel 1 y en el núcleo desde el que
 *       se llama a esta función. El driver no fija afinidad de núcleo.
 */
esp_err_t oled_init(void);

/**
 * @brief Libera la IRQ, I2C0 y los pines reservados por el driver.
 *
 * @return ESP_OK si se liberaron los recursos.
 * @retval ESP_ERR_INVALID_STATE Si el driver no está inicializado, hay una
 *         transferencia en vuelo o existe un evento de IRQ sin procesar.
 * @retval Otro código ESP-IDF Si falla la liberación del manejador de IRQ.
 *
 * @note Las operaciones pendientes se descartan. Puede llamarse desde el
 *       estado OLED_STATE_ERROR si no hay transferencia/evento activo.
 */
esp_err_t oled_deinit(void);

/**
 * @brief Encola el borrado de las ocho páginas de la pantalla.
 *
 * @details La llamada solo registra una operación. oled_service() transmite
 * los ceros por fragmentos y retorna inmediatamente en cada paso.
 *
 * @return ESP_OK si el borrado se encoló.
 * @retval ESP_ERR_INVALID_STATE Si el driver no está en OLED_STATE_READY.
 * @retval ESP_ERR_NO_MEM Si la cola está llena; aumenta dropped_packets.
 */
esp_err_t oled_clear_async(void);

/**
 * @brief Convierte y encola un renglón de texto centrado con fuente ampliada.
 *
 * @param[in] row Renglón lógico de 0 a OLED_TEXT_ROWS - 1. Cada renglón ocupa
 *                dos páginas SSD1306 (16 píxeles de alto).
 * @param[in] str Cadena terminada en NUL. Se leen como máximo
 *                OLED_LINE_MAX_CHARS caracteres; el resto se recorta.
 *
 * @return ESP_OK si los píxeles se copiaron a la cola.
 * @retval ESP_ERR_INVALID_ARG Si str es NULL o row está fuera del intervalo 0..3.
 * @retval ESP_ERR_INVALID_STATE Si el driver no está listo.
 * @retval ESP_ERR_NO_MEM Si la cola está llena; aumenta dropped_packets.
 *
 * @note La fuente 5x7 se duplica en ambos ejes para formar glifos de 10x14;
 *       se dejan dos columnas de separación y cada renglón se centra. Se
 *       admiten letras, dígitos, espacio y : . - / ! ?. Las minúsculas se
 *       convierten a mayúsculas y los símbolos no soportados se reemplazan
 *       por '?'. El texto se convierte a píxeles durante la llamada, por lo
 *       que el llamador puede reutilizar str al regresar la función.
 */
esp_err_t oled_print_line(uint8_t row, const char *str);

/**
 * @brief Copia el estado y los contadores actuales del driver.
 *
 * @param[out] out_diag Estructura destino; no puede ser NULL.
 * @return ESP_OK si se copió el snapshot.
 * @retval ESP_ERR_INVALID_ARG Si out_diag es NULL.
 * @note Llamar desde el mismo contexto de superloop que usa el resto de la
 *       API. Esta función no realiza una transacción I2C ni confirma que los
 *       píxeles sean visibles en el panel.
 * @note Los campos compartidos con la ISR se copian con la IRQ propia del
 *       driver temporalmente enmascarada; la sección protegida es breve.
 */
esp_err_t oled_get_status(oled_diag_t *out_diag);

/**
 * @brief Reinicia I2C0 y vuelve a iniciar la configuración del SSD1306.
 *
 * @details Conserva la cola y vuelve a intentar desde el principio la
 * operación que estaba en la cabeza después de reinicializar el panel.
 *
 * @return ESP_OK si el controlador quedó rearmado.
 * @retval ESP_ERR_INVALID_STATE Si el estado actual no es OLED_STATE_ERROR.
 *
 * @note Si el error fue causado por un cable desconectado, reconéctalo antes
 *       de llamar a esta función. El estado pasa primero a UNINIT y vuelve a
 *       READY cuando oled_service() completa la inicialización del panel.
 * @note El bus está configurado para un único maestro; no debe compartirse
 *       con otro maestro I2C.
 */
esp_err_t oled_recover_from_error(void);

/**
 * @brief Atiende eventos pendientes y programa el siguiente paso del driver.
 *
 * @details Procesa la bandera publicada por la ISR, actualiza la máquina de
 * estados de inicialización/cola y programa como máximo una nueva transacción.
 * No espera a que la transacción termine.
 *
 * @note Llamar continuamente desde el superloop de app_main(). Nunca llamar
 *       desde una ISR. Si se deja de llamar, la cola no avanza y puede
 *       expirar el timeout de una transacción.
 */
void oled_service(void);

/** @} */

#ifdef __cplusplus
}
#endif
#endif /* OLED_DRIVER_H */
