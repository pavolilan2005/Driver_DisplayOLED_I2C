/**
 * @file main.c
 * @brief Aplicación de demostración del driver OLED SSD1306.
 * @author PavoRivera
 * 
 * @details
 * La aplicación muestra una identificación del driver y un contador de
 * segundos en cuatro renglones con fuente ampliada. La lógica se ejecuta en
 * un superloop cooperativo: oled_service() atiende los eventos diferidos de
 * I2C0 y la aplicación encola trabajo cuando el driver está listo y su cola
 * quedó libre.
 *
 * @section main_loop_flujo Flujo de la aplicación
 * 1. Imprime la configuración del hardware en el log.
 * 2. Llama a oled_init() para reservar GPIO21/GPIO22, configurar I2C0 e
 *    instalar la ISR del driver.
 * 3. Llama continuamente a oled_service() mientras consulta el estado.
 * 4. Al entrar en OLED_STATE_READY, encola el borrado y los cuatro renglones.
 * 5. Cuando la cola queda vacía, encola una nueva lectura visual del contador
 *    una vez por segundo.
 * 6. Ante OLED_STATE_ERROR, solicita recuperación periódica del bus.
 *
 * @note La aplicación no crea tareas ni usa explícitamente colas,
 *       semáforos, notificaciones o retardos de FreeRTOS. ESP-IDF ejecuta
 *       app_main() dentro de su tarea de entrada.
 *
 * @warning El superloop continuo mantiene ocupado el contexto de app_main.
 *          La configuración del proyecto deshabilita la comprobación del
 *          watchdog únicamente para la tarea Idle del núcleo 0, conforme a
 *          la arquitectura requerida por esta práctica.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "esp_log.h"
#include "oled_driver.h"

/** @brief Periodo de refresco del contador mostrado, en milisegundos. */
#define DEMO_UPDATE_PERIOD_MS 1000U
/** @brief Intervalo mínimo entre solicitudes de recuperación, en milisegundos. */
#define DEMO_ERROR_RETRY_MS   1000U
/** @brief Intervalo entre reintentos si falla la reserva inicial de recursos. */
#define DEMO_INIT_RETRY_MS    1000U

/** @brief Etiqueta usada por los mensajes de diagnóstico de la aplicación. */
static const char *TAG = "MAIN";

/**
 * @brief Punto de entrada ESP-IDF y superloop de la demostración.
 *
 * @details El contador se deriva del timestamp monotónico del sistema, no de
 * retardos bloqueantes. El nuevo texto se encola únicamente cuando no quedan
 * operaciones pendientes, de modo que la cola no se satura por actualizaciones
 * periódicas más rápidas que la transmisión del panel.
 *
 * @note El servicio del driver debe permanecer dentro de cada iteración del
 *       superloop para procesar finalizaciones, errores y reintentos.
 */
void app_main(void)
{
    esp_err_t err;
    oled_diag_t diag;
    uint32_t start_time_ms = 0U;
    uint32_t last_update_ms = 0U;
    uint32_t last_recovery_ms = 0U;
    uint32_t last_init_attempt_ms = 0U;
    oled_state_t last_logged_state = OLED_STATE_UNINIT;
    bool demo_started = false;
    bool init_attempted = false;
    bool driver_initialized = false;
    char seconds_line[OLED_LINE_MAX_CHARS + 1U];

    ESP_LOGI(TAG, "SSD1306 128x64 / I2C0 / Driver I2C");
    ESP_LOGI(TAG, "SDA GPIO21, SCL GPIO22, direccion 0x3C");

    for (;;) {
        uint32_t now_ms;

        now_ms = esp_log_timestamp();
        if (!driver_initialized) {
            if (!init_attempted ||
                (uint32_t)(now_ms - last_init_attempt_ms) >= DEMO_INIT_RETRY_MS) {
                init_attempted = true;
                last_init_attempt_ms = now_ms;
                err = oled_init();
                if (err == ESP_OK) {
                    driver_initialized = true;
                    last_logged_state = OLED_STATE_UNINIT;
                } else {
                    ESP_LOGE(TAG, "No se pudo reservar GPIO/I2C/IRQ: %s; se reintentará",
                             esp_err_to_name(err));
                }
            }
            if (!driver_initialized) {
                continue;
            }
        }

        oled_service();
        now_ms = esp_log_timestamp();

        if (oled_get_status(&diag) == ESP_OK) {
            if (diag.state != last_logged_state) {
                if (diag.state == OLED_STATE_ERROR) {
                    ESP_LOGE(TAG,
                             "Fallo I2C: error=0x%08" PRIX32 " (%s), I2C ok=%" PRIu32
                             ", I2C error=%" PRIu32 ", IRQ overrun=%" PRIu32
                             ", paquetes perdidos=%" PRIu32,
                             (uint32_t)diag.last_error,
                             esp_err_to_name(diag.last_error),
                             diag.irq_ok_count, diag.irq_error_count,
                             diag.irq_event_overrun_count, diag.dropped_packets);
                } else if (diag.state == OLED_STATE_READY) {
                    ESP_LOGI(TAG,
                             "OLED listo; I2C ok=%" PRIu32 ", IRQ overrun=%" PRIu32
                             ", paquetes perdidos=%" PRIu32,
                             diag.irq_ok_count, diag.irq_event_overrun_count,
                             diag.dropped_packets);
                }
                last_logged_state = diag.state;
            }

            if (diag.state == OLED_STATE_READY && !demo_started) {
                err = oled_clear_async();
                if (err == ESP_OK) {
                    err = oled_print_line(0U, "SDA 2026");
                }
                if (err == ESP_OK) {
                    err = oled_print_line(1U, "DRIVER I2C");
                }
                if (err == ESP_OK) {
                    err = oled_print_line(2U, "SEGUNDOS");
                }
                if (err == ESP_OK) {
                    err = oled_print_line(3U, "0000000");
                }
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "No se pudo preparar la pantalla inicial: %s",
                             esp_err_to_name(err));
                } else {
                    start_time_ms = now_ms;
                    last_update_ms = now_ms;
                    demo_started = true;
                }
            }

            if (diag.state == OLED_STATE_ERROR &&
                (uint32_t)(now_ms - last_recovery_ms) >= DEMO_ERROR_RETRY_MS) {
                /* Reconecte SDA/SCL antes del siguiente reintento automático. */
                last_recovery_ms = now_ms;
                if (oled_recover_from_error() == ESP_OK) {
                    ESP_LOGW(TAG, "Reintentando la operación I2C pendiente");
                }
            } else if (demo_started && diag.state == OLED_STATE_READY && diag.queue_load == 0U &&
                       (uint32_t)(now_ms - last_update_ms) >= DEMO_UPDATE_PERIOD_MS) {
                uint32_t seconds = (uint32_t)(now_ms - start_time_ms) / 1000U;
                (void)snprintf(seconds_line, sizeof(seconds_line),
                               "%07" PRIu32, seconds % 10000000U);
                err = oled_print_line(3U, seconds_line);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "No se encolo el contador: %s", esp_err_to_name(err));
                }
                last_update_ms = now_ms;
            }
        }
    }
}

