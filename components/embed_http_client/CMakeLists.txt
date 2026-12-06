idf_component_register(
    SRCS
        "src/http_client.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        esp_http_client
        esp-tls
    PRIV_REQUIRES
        log
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
