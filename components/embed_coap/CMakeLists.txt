idf_component_register(
    SRCS
        "src/coap_client.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_libcoap
        esp_timer
        freertos
        log
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
