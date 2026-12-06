idf_component_register(
    SRCS
        "src/wifi_service.cpp"
        "src/metrics_service.cpp"
        "src/nvs_store.cpp"
        "src/device_settings.cpp"
        "src/firmware_slot.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        esp_wifi
        esp_netif
        esp_event
        nvs_flash
        esp_partition
        esp_timer
        esp_system
        log
        freertos
        esp_driver_gpio
        app_update
    PRIV_REQUIRES
        spiffs
        mbedtls
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
