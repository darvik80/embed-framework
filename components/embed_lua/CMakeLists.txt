idf_component_register(
    SRCS
        "src/lua_service.cpp"
        "src/lua_applet.cpp"
        "src/lua_bindings.cpp"
        "src/lua_source.cpp"
        "src/lua_source_rpc.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_applet
        embed_extra
        cogitor_iot
        lua
        driver
        freertos
        log
        esp_timer
        cjson
        esp_rom
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
