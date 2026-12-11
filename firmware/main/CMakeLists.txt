idf_component_register(
    SRCS "main.cpp" "flex_sensors.cpp" "wireless.cpp" "wifi_stream.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_timer esp_adc bt nvs_flash esp_wifi esp_event esp_netif lwip mbedtls esp_hw_support
)
set_target_properties(${COMPONENT_LIB} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
# ESP-IDF adds its own default -std flag after CMake's CXX_STANDARD flag.
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17)
