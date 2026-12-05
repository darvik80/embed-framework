idf_component_register(
    SRCS
        "src/bindings.cpp"
        "src/lua_applet.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_applet
        lua54
        embed_core
        cjson
        freertos
        log
        spiffs
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
