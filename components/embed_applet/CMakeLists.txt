idf_component_register(
    SRCS
        "src/applet.cpp"
        "src/runtime.cpp"
        "src/storage.cpp"
        "src/builtin.cpp"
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
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
