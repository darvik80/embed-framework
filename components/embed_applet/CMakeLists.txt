idf_component_register(
    SRCS
        "src/applet.cpp"
        "src/runtime.cpp"
        "src/storage.cpp"
        "src/builtin.cpp"
        "src/script_host.cpp"
        "src/script_install.cpp"
        "src/script_source.cpp"
        "src/script_bridge.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_core
        cjson
        fatfs
        wear_levelling
        freertos
        log
        nvs_flash
        esp_partition
        esp_http_client
        esp-tls
        mbedtls
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
