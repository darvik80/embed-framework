idf_component_register(
    SRCS
        "src/applet.cpp"
        "src/runtime.cpp"
        "src/capability_registry.cpp"
        "src/transport_manager.cpp"
        "src/storage.cpp"
        "src/builtin.cpp"
        "src/console.cpp"
        "src/console_service.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_core
        cjson
        spiffs
        freertos
        log
        nvs_flash
        esp_partition
        esp_timer
        esp_driver_uart
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
