set(embed_core_requires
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
    netbridge_esp32
)

if(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
    set(embed_core_bridge_src "src/wifi_bridge_service.cpp")
endif()

idf_component_register(
    SRCS
        "src/wifi_service.cpp"
        "src/metrics_service.cpp"
        "src/nvs_store.cpp"
        "src/device_settings.cpp"
        "src/firmware_slot.cpp"
        "src/button_service.cpp"
        ${embed_core_bridge_src}
    INCLUDE_DIRS
        "include"
    REQUIRES
        ${embed_core_requires}
    PRIV_REQUIRES
        spiffs
        mbedtls
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
