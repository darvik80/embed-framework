idf_component_register(
    SRCS
        "src/bindings.cpp"
        "src/lua_applet.cpp"
        "src/install.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_applet
        embed_lua
        embed_core
        cjson
        esp_http_client
        esp-tls
        mbedtls
        freertos
        log
        spiffs
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
