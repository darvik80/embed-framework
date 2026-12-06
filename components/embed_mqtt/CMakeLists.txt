idf_component_register(
    SRCS
        "src/mqtt_service.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_core
        mqtt
        esp_timer
        log
        freertos
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
