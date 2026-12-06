/**
 * @file oled_driver.c
 * @brief Implementación del driver SSD1306 sobre el periférico I2C0.
 * @author PavoRivera
 * 
 * 
 * @details
 * Esta unidad configura I2C0 directamente mediante las interfaces HAL/LL de
 * ESP-IDF para el ESP32 clásico. Configura GPIO21 como SDA, GPIO22 como SCL,
 * dirección de esclavo 0x3C, reloj de 100 kHz y transferencias de hasta
 * OLED_CHUNK_SIZE bytes de carga por operación hardware.
 *
 * La inicialización del SSD1306, el borrado del panel y la escritura de texto
 * se modelan como pasos asíncronos. Cada transferencia programa START, WRITE
 * y STOP y retorna al superloop. La interrupción propia captura la causa,
 * limpia el estado del periférico, actualiza el contador correspondiente y
 * publica una bandera para procesamiento posterior.
 *
 * @section oled_driver_contextos Contextos de ejecución
 * - **ISR (`oled_i2c_isr`)**: código corto, marcado IRAM, sin logs, esperas,
 *   asignación de memoria ni lógica de dibujo.
 * - **Superloop (`oled_service` y API)**: administra la cola circular, la
 *   máquina de estados y el despacho de transacciones.
 *
 * @section oled_driver_concurrencia Concurrencia y propiedad
 * Las funciones públicas y `oled_service()` pertenecen a un único contexto
 * normal de ejecución y al núcleo desde el que se ejecutó `oled_init()`.
 * La IRQ de I2C es local al núcleo que la asigna. Las lecturas y el consumo de
 * los campos compartidos con la ISR se hacen en secciones breves que enmascaran
 * solo la interrupción asignada al driver; `volatile` por sí solo no se usa
 * como mecanismo de sincronización. La ISR no modifica la cola ni la FSM.
 * Este módulo debe ser el único dueño de I2C0 y de GPIO21/GPIO22 mientras esté
 * inicializado.
 *
 * La aplicación no crea tareas ni invoca explícitamente primitivas de
 * FreeRTOS. El uso interno de ESP-IDF para configurar GPIO, interrupciones y
 * temporización no forma parte de la API de sincronización de la aplicación.
 *
 * @warning El uso de las interfaces HAL/LL y de la matriz de señales acopla
 *          esta implementación al ESP32 clásico y a la versión de ESP-IDF
 *          validada para el proyecto (6.1).
 */

#include "oled_driver.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_intr_alloc.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "hal/i2c_ll.h"
#include "hal/i2c_periph.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc.h"

/** @brief Dirección SSD1306 de 7 bits seleccionada para el módulo. */
#define OLED_I2C_ADDRESS       0x3CU
/** @brief Velocidad nominal del bus I2C0 en hercios. */
#define OLED_I2C_FREQUENCY_HZ  100000U
/** @brief Límite de espera software para una transferencia I2C, en microsegundos. */
#define OLED_I2C_TIMEOUT_US   100000LL
/** @brief Máximo de bytes de datos enviados en una ráfaga. */
#define OLED_CHUNK_SIZE        16U
/** @brief Cantidad de comandos de configuración del SSD1306. */
#define OLED_INIT_LENGTH       (sizeof(s_init_sequence))
/** @brief Máscara circular válida porque la capacidad de cola es potencia de dos. */
#define OLED_QUEUE_MASK        (OLED_QUEUE_CAPACITY - 1U)
/** @brief Causas I2C que finalizan o fallan una transferencia activa. */
#define OLED_IRQ_EVENT_MASK    (I2C_LL_INTR_NACK | I2C_LL_INTR_TIMEOUT | \
                                I2C_LL_INTR_MST_COMPLETE | I2C_LL_INTR_ARBITRATION)

/* La capacidad se usa con aritmética de máscara y debe ser potencia de dos. */
_Static_assert((OLED_QUEUE_CAPACITY & (OLED_QUEUE_CAPACITY - 1U)) == 0U,
               "OLED_QUEUE_CAPACITY must be a power of two");
_Static_assert((OLED_TEXT_ROWS * 2U) == OLED_PAGE_COUNT,
               "Each enlarged text row must occupy two SSD1306 pages");
_Static_assert((OLED_LINE_MAX_CHARS * 12U) <= OLED_WIDTH,
               "Enlarged text row must fit within the OLED width");

/** @brief Tipos de operaciones almacenadas en la cola circular. */
typedef enum {
    OLED_PACKET_CLEAR = 0, /**< Limpia las ocho páginas de GDDRAM. */
    OLED_PACKET_LINE       /**< Dibuja un renglón lógico de fuente ampliada. */
} oled_packet_type_t;

/**
 * @brief Operación de pantalla copiada íntegramente dentro de la cola.
 *
 * @details Para OLED_PACKET_LINE, `row` identifica el renglón lógico de 0 a 3
 * y `pixels` contiene las dos páginas de 128 columnas resultantes del
 * escalado 2x. Para OLED_PACKET_CLEAR solo se utiliza `type`.
 */
typedef struct {
    oled_packet_type_t type;             /**< Operación de borrado o texto. */
    uint8_t row;                         /**< Renglón lógico de texto (0..3). */
    uint8_t pixels[2U][OLED_WIDTH];      /**< Planos superior e inferior del glifo. */
} oled_packet_t;

/**
 * @brief Estado privado del periférico, cola, transacción y renderizador.
 *
 * @note Los campos `volatile` son compartidos con la ISR. El resto pertenece
 *       al contexto del superloop y no debe modificarse desde la interrupción.
 */
typedef struct {
    intr_handle_t interrupt_handle;       /**< Manejador registrado para I2C0. */
    oled_packet_t queue[OLED_QUEUE_CAPACITY]; /**< Almacenamiento estático de operaciones. */
    uint8_t queue_head;                   /**< Próxima posición libre de escritura. */
    uint8_t queue_tail;                   /**< Operación más antigua pendiente. */
    uint8_t queue_count;                  /**< Paquetes pendientes, incluido el activo. */
    bool packet_active;                   /**< Indica que el paquete de queue_tail inició. */
    uint8_t active_page;                  /**< Página física SSD1306 en curso. */
    uint8_t active_phase;                 /**< Fase: página, columna baja/alta o datos. */
    uint8_t active_column;                /**< Columna física del próximo fragmento. */
    size_t init_offset;                   /**< Bytes de inicialización ya confirmados. */
    size_t last_payload_length;           /**< Carga que se contabiliza tras DONE. */
    uint8_t tx_buffer[OLED_CHUNK_SIZE + 1U]; /**< Control SSD1306 seguido de datos. */
    volatile bool transfer_active;        /**< Transacción hardware en vuelo. */
    volatile bool irq_event_pending;      /**< Evento de IRQ pendiente de procesar. */
    volatile uint8_t irq_last_status;     /**< Último evento DONE/error publicado. */
    volatile uint32_t irq_ok_count;       /**< Transacciones completadas con éxito. */
    volatile uint32_t irq_error_count;    /**< Eventos de error observados por el driver. */
    volatile uint32_t irq_event_overrun_count; /**< Causas reconocidas descartadas. */
    int64_t transfer_started_us;          /**< Marca de tiempo para timeout software. */
    uint32_t dropped_packets;             /**< Operaciones rechazadas por cola llena. */
    oled_state_t state;                   /**< Estado público del driver. */
    esp_err_t last_error;                 /**< Último error clasificado. */
} oled_context_t;

/** @brief Eventos resumidos que la ISR publica para el superloop. */
typedef enum {
    OLED_IRQ_EVENT_NONE = 0, /**< No hay evento publicable. */
    OLED_IRQ_EVENT_DONE,     /**< La transacción concluyó correctamente. */
    OLED_IRQ_EVENT_NACK,     /**< El esclavo no confirmó un byte. */
    OLED_IRQ_EVENT_TIMEOUT,  /**< El periférico reportó timeout. */
    OLED_IRQ_EVENT_ARBITRATION /**< Se detectó pérdida de arbitraje. */
} oled_irq_event_t;

/** @brief Registro de I2C0 correspondiente al periférico del ESP32. */
static DRAM_ATTR i2c_dev_t *const s_i2c_hw = I2C_LL_GET_HW(I2C_NUM_0);
/** @brief Máscara de causas que atiende la ISR propia del driver. */
static const uint32_t s_i2c_irq_mask = I2C_LL_INTR_NACK |
                                       I2C_LL_INTR_TIMEOUT |
                                       I2C_LL_INTR_MST_COMPLETE |
                                       I2C_LL_INTR_ARBITRATION |
                                       I2C_LL_INTR_END_DETECT;

/** @brief Contexto único del driver; reside en DRAM para acceso seguro desde ISR. */
static DRAM_ATTR oled_context_t s_oled = {
    .state = OLED_STATE_UNINIT,
    .last_error = ESP_OK,
};

/** @brief Secuencia SSD1306 para panel 128x64 y modo de direccionamiento por página. */
static const uint8_t s_init_sequence[] = {
    0xAE,             /* Display OFF */
    0xD5, 0x80,       /* Clock divide */
    0xA8, 0x3F,       /* Multiplex 1/64 */
    0xD3, 0x00,       /* Display offset */
    0x40,             /* Start line */
    0x8D, 0x14,       /* Charge pump */
    0x20, 0x02,       /* Page addressing: B0 + column low/high */
    0xA1, 0xC8,       /* Segment/COM remap */
    0xDA, 0x12,       /* COM pins for 128x64 */
    0x81, 0x7F,       /* Contrast */
    0xD9, 0xF1,       /* Pre-charge */
    0xDB, 0x40,       /* VCOMH */
    0xA4, 0xA6, 0xAF  /* RAM display, normal, display ON */
};

/**
 * @brief Glifos ASCII 5x7 en formato por columnas, dígitos y luego letras.
 * @details El renderizador duplica cada bit horizontal y verticalmente para
 * formar la fuente 10x14 que se muestra en el panel.
 * @warning La procedencia de la tabla no está registrada. Algunos patrones
 * coinciden con la fuente clásica de Adafruit GFX y otros difieren. Ver
 * docs/third_party_notices.md antes de redistribuir o atribuir autoría.
 */
static const uint8_t s_font_alnum[36][5] = {
    {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E},
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22}, {0x7F,0x41,0x41,0x22,0x1C},
    {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F},
    {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01},
    {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F},
    {0x3E,0x41,0x41,0x41,0x3E}, {0x7F,0x09,0x09,0x09,0x06},
    {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01},
    {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F},
    {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}
};

_Static_assert((OLED_CHUNK_SIZE + 2U) <= I2C_LL_FIFO_LEN,
               "I2C transaction must fit in the ESP32 hardware FIFO");

/**
 * @brief Programa I2C0 como maestro de drenador abierto a 100 kHz.
 *
 * @details Configura orden MSB-first, filtro digital, FIFO y parámetros de
 * reloj a partir del reloj APB. Los pines se conectan a la matriz de señales
 * durante oled_init().
 */
static void oled_configure_i2c_controller(void)
{
    i2c_hal_clk_config_t timing = {0};

    i2c_ll_set_mode(s_i2c_hw, I2C_BUS_MODE_MASTER);
    i2c_ll_enable_pins_open_drain(s_i2c_hw, true);
    i2c_ll_enable_arbitration(s_i2c_hw, false);
    i2c_ll_set_data_mode(s_i2c_hw, I2C_DATA_MODE_MSB_FIRST,
                         I2C_DATA_MODE_MSB_FIRST);
    i2c_ll_txfifo_rst(s_i2c_hw);
    i2c_ll_rxfifo_rst(s_i2c_hw);
    i2c_ll_disable_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_master_set_filter(s_i2c_hw, 7U);

    i2c_ll_master_cal_bus_clk(APB_CLK_FREQ, OLED_I2C_FREQUENCY_HZ, &timing);
    i2c_ll_master_set_bus_timing(s_i2c_hw, &timing);
    i2c_ll_update(s_i2c_hw);
}

/**
 * @brief Reinicia el bloque hardware I2C0 y reaplica la configuración.
 * @note Se usa durante la inicialización y la recuperación de errores; no
 *       inicia por sí sola una transacción.
 */
static void oled_reset_i2c_controller(void)
{
    PERIPH_RCC_ATOMIC() {
        i2c_ll_enable_bus_clock(I2C_NUM_0, true);
        i2c_ll_reset_register(I2C_NUM_0);
    }

    oled_configure_i2c_controller();
}

/**
 * @brief Token para restaurar el estado previo de la IRQ I2C propia.
 *
 * @details Solo se usa desde el mismo núcleo que asignó la interrupción.
 *          Guarda si la fuente estaba habilitada antes de la sección crítica
 *          para restaurar exactamente su estado previo.
 */
typedef struct {
    uint32_t interrupt_mask; /**< Bit de interrupción asignado a I2C0. */
    bool was_enabled;        /**< Estado previo de habilitación. */
} oled_irq_lock_t;

/**
 * @brief Enmascara la IRQ I2C propia durante una lectura compartida.
 * @return Token que debe pasarse posteriormente a oled_irq_unlock().
 * @note Sección crítica de bajo nivel; no usa primitivas explícitas de RTOS.
 */
static oled_irq_lock_t oled_irq_lock(void)
{
    oled_irq_lock_t lock = {0U, false};
    int interrupt_number;

    if (s_oled.interrupt_handle == NULL) {
        return lock;
    }

    interrupt_number = esp_intr_get_intno(s_oled.interrupt_handle);
    if (interrupt_number < 0 || interrupt_number >= 32) {
        return lock;
    }

    lock.interrupt_mask = (uint32_t)1U << (uint32_t)interrupt_number;
    lock.was_enabled = (esp_cpu_intr_get_enabled_mask() & lock.interrupt_mask) != 0U;
    esp_cpu_intr_disable(lock.interrupt_mask);
    return lock;
}

/**
 * @brief Restaura la habilitación previa de la interrupción I2C.
 * @param[in] lock Token producido por oled_irq_lock().
 */
static void oled_irq_unlock(oled_irq_lock_t lock)
{
    if (lock.interrupt_mask != 0U && lock.was_enabled) {
        esp_cpu_intr_enable(lock.interrupt_mask);
    }
}

/**
 * @brief ISR propia de I2C0: reconoce y publica una causa de interrupción.
 *
 * @param[in] arg Argumento de contexto; no se utiliza.
 * @return No devuelve valor.
 *
 * @details Lee el estado del periférico, limpia inmediatamente las causas
 * activas y, si existe una transferencia en vuelo, clasifica una causa.
 * Si ya hay un evento publicado, cuenta la causa reconocida como overrun.
 * DONE y los errores se publican para que oled_service() avance la máquina de
 * estados fuera de la ISR.
 *
 * @note No realiza logs, espera, asignación de memoria, transferencia I2C,
 *       renderizado ni manipulación de la cola.
 */
static void IRAM_ATTR oled_i2c_isr(void *arg)
{
    uint32_t interrupt_status = 0U;
    oled_irq_event_t event = OLED_IRQ_EVENT_NONE;

    (void)arg;
    i2c_ll_get_intr_mask(s_i2c_hw, &interrupt_status);
    if (interrupt_status == 0U) {
        return;
    }
    i2c_ll_clear_intr_mask(s_i2c_hw, interrupt_status);

    if (!s_oled.transfer_active ||
        (interrupt_status & OLED_IRQ_EVENT_MASK) == 0U) {
        return;
    }
    if (s_oled.irq_event_pending) {
        ++s_oled.irq_event_overrun_count;
        return;
    }

    if ((interrupt_status & I2C_LL_INTR_NACK) != 0U) {
        event = OLED_IRQ_EVENT_NACK;
        ++s_oled.irq_error_count;
    } else if ((interrupt_status & I2C_LL_INTR_TIMEOUT) != 0U) {
        event = OLED_IRQ_EVENT_TIMEOUT;
        ++s_oled.irq_error_count;
    } else if ((interrupt_status & I2C_LL_INTR_ARBITRATION) != 0U) {
        event = OLED_IRQ_EVENT_ARBITRATION;
        ++s_oled.irq_error_count;
    } else if ((interrupt_status & I2C_LL_INTR_MST_COMPLETE) != 0U) {
        event = OLED_IRQ_EVENT_DONE;
        ++s_oled.irq_ok_count;
    }

    if (event != OLED_IRQ_EVENT_NONE) {
        s_oled.irq_last_status = (uint8_t)event;
        s_oled.irq_event_pending = true;
    }
}

/**
 * @brief Obtiene el glifo 5x7 de un carácter ASCII.
 *
 * @param[out] dst Búfer de seis columnas; la sexta queda como separación.
 * @param[in] character Carácter a convertir.
 *
 * @details Convierte letras minúsculas a mayúsculas. Los caracteres
 * soportados incluyen letras, dígitos, espacio y puntuación básica; los
 * restantes se representan con el glifo de interrogación.
 */
static void oled_draw_glyph(uint8_t *dst, char character)
{
    unsigned char ch = (unsigned char)character;
    const uint8_t *glyph = NULL;
    static const uint8_t question[5] = {0x02,0x01,0x51,0x09,0x06};
    static const uint8_t punctuation_colon[5] = {0x00,0x36,0x36,0x00,0x00};
    static const uint8_t punctuation_period[5] = {0x00,0x60,0x60,0x00,0x00};
    static const uint8_t punctuation_dash[5] = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t punctuation_slash[5] = {0x20,0x10,0x08,0x04,0x02};
    static const uint8_t punctuation_exclaim[5] = {0x00,0x00,0x5F,0x00,0x00};

    if (ch >= 'a' && ch <= 'z') {
        ch = (unsigned char)(ch - 'a' + 'A');
    }
    if (ch >= '0' && ch <= '9') {
        glyph = s_font_alnum[ch - '0'];
    } else if (ch >= 'A' && ch <= 'Z') {
        glyph = s_font_alnum[10U + ch - 'A'];
    } else if (ch == ':') {
        glyph = punctuation_colon;
    } else if (ch == '.') {
        glyph = punctuation_period;
    } else if (ch == '-') {
        glyph = punctuation_dash;
    } else if (ch == '/') {
        glyph = punctuation_slash;
    } else if (ch == '!') {
        glyph = punctuation_exclaim;
    } else if (ch == '?') {
        glyph = question;
    }

    memset(dst, 0, 6U);
    if (ch == ' ') {
        return;
    }
    if (glyph == NULL) {
        glyph = question;
    }
    memcpy(dst, glyph, 5U);
}

/**
 * @brief Construye y encola una operación de borrado o escritura de texto.
 *
 * @param[in] type Tipo de operación que se agregará al búfer circular.
 * @param[in] row Renglón lógico para OLED_PACKET_LINE; se ignora en CLEAR.
 * @param[in] text Cadena de origen para LINE; se ignora en CLEAR.
 *
 * @return ESP_OK si la operación quedó copiada en la cola.
 * @retval ESP_ERR_INVALID_STATE Si el driver no está listo.
 * @retval ESP_ERR_NO_MEM Si no hay una posición libre en la cola.
 *
 * @note Solo se llama desde el contexto normal de ejecución. La conversión
 *       a píxeles se completa antes de regresar; la transmisión queda a cargo
 *       de oled_service().
 */
static esp_err_t oled_enqueue(oled_packet_type_t type, uint8_t row,
                              const char *text)
{
    oled_packet_t *packet;
    uint8_t index;

    if (s_oled.state != OLED_STATE_READY) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_oled.queue_count >= OLED_QUEUE_CAPACITY) {
        ++s_oled.dropped_packets;
        s_oled.last_error = ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    index = s_oled.queue_head;
    packet = &s_oled.queue[index];
    packet->type = type;
    packet->row = row;
    memset(packet->pixels, 0, sizeof(packet->pixels));

    if (type == OLED_PACKET_LINE) {
        uint8_t character_count = 0U;
        uint8_t column;

        while (character_count < OLED_LINE_MAX_CHARS &&
               text[character_count] != '\0') {
            ++character_count;
        }
        column = (uint8_t)((OLED_WIDTH - (character_count * 12U)) / 2U);

        for (uint8_t character_index = 0U;
             character_index < character_count;
             ++character_index) {
            uint8_t glyph[6];

            oled_draw_glyph(glyph, text[character_index]);
            for (uint8_t glyph_column = 0U; glyph_column < 5U; ++glyph_column) {
                uint16_t scaled_column = 0U;

                for (uint8_t glyph_row = 0U; glyph_row < 7U; ++glyph_row) {
                    if ((glyph[glyph_column] & (uint8_t)(1U << glyph_row)) != 0U) {
                        scaled_column |= (uint16_t)(3U << (glyph_row * 2U));
                    }
                }

                for (uint8_t duplicate = 0U; duplicate < 2U; ++duplicate) {
                    packet->pixels[0U][column] = (uint8_t)(scaled_column & 0xFFU);
                    packet->pixels[1U][column] = (uint8_t)(scaled_column >> 8U);
                    ++column;
                }
            }

            /* Dos columnas vacías entre caracteres para mantener legibilidad. */
            column = (uint8_t)(column + 2U);
        }
    }

    s_oled.queue_head = (uint8_t)((s_oled.queue_head + 1U) & OLED_QUEUE_MASK);
    ++s_oled.queue_count;
    return ESP_OK;
}

/**
 * @brief Detiene el despacho y conserva el error para diagnóstico/recuperación.
 * @param[in] error Código ESP-IDF que describe la causa clasificada.
 * @note La operación que estaba activa permanece en la cola para reintentarse
 *       después de oled_recover_from_error().
 */
static void oled_enter_error(esp_err_t error)
{
    i2c_ll_disable_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    s_oled.state = OLED_STATE_ERROR;
    s_oled.last_error = error;
    s_oled.transfer_active = false;
}

/**
 * @brief Prepara una ráfaga I2C y regresa sin esperar su finalización.
 *
 * @param[in] payload_length Número de bytes de carga SSD1306 en tx_buffer,
 *                           sin incluir el byte de control.
 *
 * @details Agrega dirección I2C, byte de control y carga a la FIFO; programa
 * START, WRITE y STOP; habilita las causas de IRQ y arranca I2C0. El límite
 * de FIFO se comprueba antes de iniciar.
 *
 * @note El resultado se procesa posteriormente en oled_service().
 */
static void oled_start_transfer(size_t payload_length)
{
    const size_t tx_length = payload_length + 1U;
    const size_t fifo_length = tx_length + 1U;
    const uint8_t address_byte = (uint8_t)(OLED_I2C_ADDRESS << 1U);
    const i2c_ll_hw_cmd_t start_command = {
        .op_code = I2C_LL_CMD_RESTART,
    };
    const i2c_ll_hw_cmd_t write_command = {
        .op_code = I2C_LL_CMD_WRITE,
        .ack_en = 1U,
        .ack_exp = 0U,
        .byte_num = (uint8_t)fifo_length,
    };
    const i2c_ll_hw_cmd_t stop_command = {
        .op_code = I2C_LL_CMD_STOP,
    };

    if (fifo_length > I2C_LL_FIFO_LEN) {
        oled_enter_error(ESP_ERR_INVALID_SIZE);
        return;
    }

    s_oled.last_payload_length = payload_length;
    s_oled.irq_event_pending = false;
    s_oled.irq_last_status = OLED_IRQ_EVENT_NONE;
    i2c_ll_disable_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_txfifo_rst(s_i2c_hw);
    i2c_ll_rxfifo_rst(s_i2c_hw);
    i2c_ll_write_txfifo(s_i2c_hw, &address_byte, 1U);
    i2c_ll_write_txfifo(s_i2c_hw, s_oled.tx_buffer, (uint8_t)tx_length);
    i2c_ll_master_write_cmd_reg(s_i2c_hw, start_command, 0);
    i2c_ll_master_write_cmd_reg(s_i2c_hw, write_command, 1);
    i2c_ll_master_write_cmd_reg(s_i2c_hw, stop_command, 2);

    s_oled.transfer_active = true;
    s_oled.transfer_started_us = esp_timer_get_time();
    i2c_ll_enable_intr_mask(s_i2c_hw, s_i2c_irq_mask);
    i2c_ll_update(s_i2c_hw);
    i2c_ll_start_trans(s_i2c_hw);
}

/**
 * @brief Programa la transmisión de un comando SSD1306.
 * @param[in] command Byte de comando del controlador OLED.
 * @note Usa el byte de control I2C 0x00; la operación continúa en segundo plano.
 */
static void oled_send_command(uint8_t command)
{
    s_oled.tx_buffer[0] = 0x00U;
    s_oled.tx_buffer[1] = command;
    oled_start_transfer(1U);
}

/**
 * @brief Avanza el estado lógico tras confirmar la última transferencia.
 *
 * @details Actualiza el desplazamiento de inicialización o las fases de
 * direccionamiento/datos del paquete activo. Al completar una página avanza
 * a la siguiente página que corresponda o libera el paquete de la cola.
 */
static void oled_advance_after_transfer(void)
{
    oled_packet_t *packet;

    if (s_oled.init_offset < OLED_INIT_LENGTH) {
        s_oled.init_offset += s_oled.last_payload_length;
        return;
    }

    if (!s_oled.packet_active || s_oled.queue_count == 0U) {
        return;
    }

    packet = &s_oled.queue[s_oled.queue_tail];
    if (s_oled.active_phase < 3U) {
        ++s_oled.active_phase;
        return;
    }

    s_oled.active_column = (uint8_t)(s_oled.active_column + s_oled.last_payload_length);
    if (s_oled.active_column < OLED_WIDTH) {
        return;
    }

    if (packet->type == OLED_PACKET_CLEAR && s_oled.active_page < (OLED_PAGE_COUNT - 1U)) {
        ++s_oled.active_page;
        s_oled.active_column = 0U;
        s_oled.active_phase = 0U;
        return;
    }

    if (packet->type == OLED_PACKET_LINE &&
        s_oled.active_page < (uint8_t)(packet->row * 2U + 1U)) {
        ++s_oled.active_page;
        s_oled.active_column = 0U;
        s_oled.active_phase = 0U;
        return;
    }

    s_oled.queue_tail = (uint8_t)((s_oled.queue_tail + 1U) & OLED_QUEUE_MASK);
    --s_oled.queue_count;
    s_oled.packet_active = false;
}

/**
 * @brief Selecciona y programa el siguiente paso de inicialización o dibujo.
 *
 * @details Prioriza la secuencia de inicialización del SSD1306. Después
 * procesa la cola: establece página y columnas y envía un fragmento de datos
 * de hasta OLED_CHUNK_SIZE bytes. Si hay una transacción en vuelo o el driver
 * está en error, retorna sin modificar el hardware.
 */
static void oled_dispatch_next(void)
{
    oled_packet_t *packet;
    size_t count;
    size_t remaining;
    uint8_t command;

    if (s_oled.transfer_active || s_oled.state == OLED_STATE_ERROR) {
        return;
    }

    if (s_oled.init_offset < OLED_INIT_LENGTH) {
        remaining = OLED_INIT_LENGTH - s_oled.init_offset;
        count = (remaining > OLED_CHUNK_SIZE) ? OLED_CHUNK_SIZE : remaining;
        s_oled.tx_buffer[0] = 0x00U;
        memcpy(&s_oled.tx_buffer[1], &s_init_sequence[s_oled.init_offset], count);
        oled_start_transfer(count);
        return;
    }

    /* READY significa que la secuencia de inicialización ya terminó. */
    if (s_oled.state == OLED_STATE_UNINIT) {
        s_oled.state = OLED_STATE_READY;
    }
    if (s_oled.state != OLED_STATE_READY) {
        return;
    }

    if (!s_oled.packet_active) {
        if (s_oled.queue_count == 0U) {
            return;
        }
        s_oled.packet_active = true;
        packet = &s_oled.queue[s_oled.queue_tail];
        s_oled.active_page = (packet->type == OLED_PACKET_LINE)
                                 ? (uint8_t)(packet->row * 2U)
                                 : packet->row;
        s_oled.active_column = 0U;
        s_oled.active_phase = 0U;
    } else {
        packet = &s_oled.queue[s_oled.queue_tail];
    }

    if (s_oled.active_phase == 0U) {
        command = (uint8_t)(0xB0U | s_oled.active_page);
        oled_send_command(command);
    } else if (s_oled.active_phase == 1U) {
        oled_send_command((uint8_t)(0x00U | (s_oled.active_column & 0x0FU)));
    } else if (s_oled.active_phase == 2U) {
        oled_send_command((uint8_t)(0x10U | (s_oled.active_column >> 4U)));
    } else {
        remaining = OLED_WIDTH - s_oled.active_column;
        count = (remaining > OLED_CHUNK_SIZE) ? OLED_CHUNK_SIZE : remaining;
        s_oled.tx_buffer[0] = 0x40U;
        if (packet->type == OLED_PACKET_CLEAR) {
            memset(&s_oled.tx_buffer[1], 0, count);
        } else {
            uint8_t plane = (uint8_t)(s_oled.active_page - packet->row * 2U);
            memcpy(&s_oled.tx_buffer[1],
                   &packet->pixels[plane][s_oled.active_column], count);
        }
        oled_start_transfer(count);
    }
}

esp_err_t oled_init(void)
{
    esp_err_t err;
    gpio_config_t gpio_config_data = {
        .pin_bit_mask = (1ULL << GPIO_NUM_21) | (1ULL << GPIO_NUM_22),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    if (s_oled.state != OLED_STATE_UNINIT || s_oled.interrupt_handle != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    err = gpio_config(&gpio_config_data);
    if (err != ESP_OK) {
        s_oled.last_error = err;
        return err;
    }

    (void)gpio_set_level(GPIO_NUM_21, 1);
    (void)gpio_set_level(GPIO_NUM_22, 1);
    esp_rom_gpio_connect_out_signal(GPIO_NUM_21,
                                    i2c_periph_signal[I2C_NUM_0].sda_out_sig,
                                    0, 0);
    esp_rom_gpio_connect_in_signal(GPIO_NUM_21,
                                   i2c_periph_signal[I2C_NUM_0].sda_in_sig,
                                   0);
    esp_rom_gpio_connect_out_signal(GPIO_NUM_22,
                                    i2c_periph_signal[I2C_NUM_0].scl_out_sig,
                                    0, 0);
    esp_rom_gpio_connect_in_signal(GPIO_NUM_22,
                                   i2c_periph_signal[I2C_NUM_0].scl_in_sig,
                                   0);

    oled_reset_i2c_controller();

    err = esp_intr_alloc(i2c_periph_signal[I2C_NUM_0].irq,
                         ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL1,
                         oled_i2c_isr, NULL, &s_oled.interrupt_handle);
    if (err != ESP_OK) {
        i2c_ll_disable_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
        PERIPH_RCC_ATOMIC() {
            i2c_ll_enable_bus_clock(I2C_NUM_0, false);
        }
        (void)gpio_reset_pin(GPIO_NUM_21);
        (void)gpio_reset_pin(GPIO_NUM_22);
        s_oled.last_error = err;
        return err;
    }

    s_oled.queue_head = 0U;
    s_oled.queue_tail = 0U;
    s_oled.queue_count = 0U;
    s_oled.packet_active = false;
    s_oled.init_offset = 0U;
    s_oled.last_error = ESP_OK;
    s_oled.irq_ok_count = 0U;
    s_oled.irq_error_count = 0U;
    s_oled.irq_event_overrun_count = 0U;
    s_oled.dropped_packets = 0U;
    s_oled.irq_event_pending = false;
    s_oled.transfer_active = false;
    /* La configuración del panel se envía desde oled_service(). */
    s_oled.state = OLED_STATE_UNINIT;
    return ESP_OK;
}

esp_err_t oled_deinit(void)
{
    esp_err_t err;

    if (s_oled.interrupt_handle == NULL || s_oled.transfer_active ||
        s_oled.irq_event_pending) {
        return ESP_ERR_INVALID_STATE;
    }

    i2c_ll_disable_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(s_i2c_hw, I2C_LL_INTR_MASK);
    err = esp_intr_free(s_oled.interrupt_handle);
    if (err != ESP_OK) {
        return err;
    }

    s_oled.interrupt_handle = NULL;
    PERIPH_RCC_ATOMIC() {
        i2c_ll_enable_bus_clock(I2C_NUM_0, false);
    }
    (void)gpio_reset_pin(GPIO_NUM_21);
    (void)gpio_reset_pin(GPIO_NUM_22);
    s_oled.queue_count = 0U;
    s_oled.packet_active = false;
    s_oled.state = OLED_STATE_UNINIT;
    s_oled.last_error = ESP_OK;
    return ESP_OK;
}

esp_err_t oled_clear_async(void)
{
    return oled_enqueue(OLED_PACKET_CLEAR, 0U, NULL);
}

esp_err_t oled_print_line(uint8_t row, const char *str)
{
    if (str == NULL || row >= OLED_TEXT_ROWS) {
        return ESP_ERR_INVALID_ARG;
    }
    return oled_enqueue(OLED_PACKET_LINE, row, str);
}

esp_err_t oled_get_status(oled_diag_t *out_diag)
{
    oled_irq_lock_t irq_lock;

    if (out_diag == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    irq_lock = oled_irq_lock();
    out_diag->state = s_oled.state;
    out_diag->irq_ok_count = s_oled.irq_ok_count;
    out_diag->irq_error_count = s_oled.irq_error_count;
    out_diag->irq_event_overrun_count = s_oled.irq_event_overrun_count;
    out_diag->dropped_packets = s_oled.dropped_packets;
    out_diag->queue_load = s_oled.queue_count;
    out_diag->last_error = s_oled.last_error;
    oled_irq_unlock(irq_lock);
    return ESP_OK;
}

esp_err_t oled_recover_from_error(void)
{
    if (s_oled.state != OLED_STATE_ERROR) {
        return ESP_ERR_INVALID_STATE;
    }

    s_oled.irq_event_pending = false;
    s_oled.transfer_active = false;
    s_oled.last_error = ESP_OK;
    /* Reinicia el SSD1306 completo y vuelve a intentar el paquete pendiente. */
    s_oled.init_offset = 0U;
    s_oled.packet_active = false;
    s_oled.active_page = 0U;
    s_oled.active_phase = 0U;
    s_oled.active_column = 0U;
    oled_reset_i2c_controller();
    s_oled.state = OLED_STATE_UNINIT;
    return ESP_OK;
}

void oled_service(void)
{
    bool event_pending;
    bool timeout_detected = false;
    uint8_t event_status = (uint8_t)OLED_IRQ_EVENT_NONE;
    int64_t now_us;
    oled_irq_lock_t irq_lock;

    if (s_oled.interrupt_handle == NULL || s_oled.state == OLED_STATE_ERROR) {
        return;
    }

    now_us = esp_timer_get_time();
    irq_lock = oled_irq_lock();
    event_pending = s_oled.irq_event_pending;
    if (event_pending) {
        event_status = s_oled.irq_last_status;
        s_oled.irq_event_pending = false;
        s_oled.transfer_active = false;
    } else if (s_oled.transfer_active &&
               (now_us - s_oled.transfer_started_us) > OLED_I2C_TIMEOUT_US) {
        uint32_t hardware_status = 0U;

        /* Si ya hay una causa latched, deja que la ISR la publique al restaurar. */
        i2c_ll_get_intr_mask(s_i2c_hw, &hardware_status);
        if ((hardware_status & OLED_IRQ_EVENT_MASK) == 0U) {
            s_oled.transfer_active = false;
            timeout_detected = true;
        }
    }
    oled_irq_unlock(irq_lock);

    if (event_pending) {
        if (event_status != (uint8_t)OLED_IRQ_EVENT_DONE) {
            if (event_status == (uint8_t)OLED_IRQ_EVENT_NACK) {
                oled_enter_error(ESP_ERR_INVALID_RESPONSE);
            } else if (event_status == (uint8_t)OLED_IRQ_EVENT_TIMEOUT) {
                oled_enter_error(ESP_ERR_TIMEOUT);
            } else {
                oled_enter_error(ESP_ERR_INVALID_STATE);
            }
            return;
        }
        oled_advance_after_transfer();
    } else if (timeout_detected) {
        ++s_oled.irq_error_count;
        oled_enter_error(ESP_ERR_TIMEOUT);
        return;
    }

    oled_dispatch_next();
}

