idf_component_register(
    SRCS
        "src/wasm_applet.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_applet
        wasm3
        cjson
        freertos
        log
        spiffs
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
