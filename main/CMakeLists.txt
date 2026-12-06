idf_component_register(
    SRCS "main.c" "oled_driver.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_hal_i2c esp_hw_support esp_rom esp_timer
)
