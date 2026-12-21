file(GLOB app_sources "*.cpp" "*.c")
idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS "." "../include"
    REQUIRES framework-arduinoespressif32 esp_wifi esp_coex bt esp_lcd esp_driver_i2s
)
