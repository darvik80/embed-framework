# Sources / REQUIRES gated by menuconfig Embed Applets. CONFIG_* is available
# once sdkconfig exists; after adding new Kconfig symbols run `idf.py reconfigure`.

set(COGITOR_SRCS
    "src/credentials.cpp"
    "src/credential_store.cpp"
    "src/settings.cpp"
    "src/config_portal_service.cpp"
    "src/topics.cpp"
    "src/telemetry.cpp"
    "src/attributes.cpp"
    "src/rpc_params.cpp"
    "src/rpc_registry.cpp"
    "src/cogitor_iot_service.cpp"
    "src/ntp_service.cpp"
    "src/log_service.cpp"
    "src/device_info_service.cpp"
    "src/applet_rpc.cpp"
)

set(COGITOR_REQUIRES
    embed
    embed_core
    embed_applet
    log
    app_update
    esp_http_client
    esp_http_server
    esp_app_format
    esp_hw_support
    mbedtls
    esp-tls
    cjson
)

# Prefer CONFIG_FOO (set to y); also accept 1 from some generators.
if(CONFIG_EMBED_APPLET_MQTT)
    list(APPEND COGITOR_SRCS "src/mqtt_transport.cpp")
endif()

if(CONFIG_EMBED_APPLET_COAP)
    list(APPEND COGITOR_SRCS "src/coap_transport.cpp")
    list(APPEND COGITOR_REQUIRES embed_coap)
endif()

if(CONFIG_EMBED_APPLET_METRICS)
    list(APPEND COGITOR_SRCS "src/metrics_telemetry_bridge.cpp")
endif()

if(CONFIG_EMBED_APPLET_OTA)
    list(APPEND COGITOR_SRCS "src/ota_service.cpp")
endif()

if(CONFIG_EMBED_APPLET_LUA)
    list(APPEND COGITOR_REQUIRES embed_lua)
endif()

if(CONFIG_EMBED_APPLET_WASM)
    list(APPEND COGITOR_REQUIRES embed_wasm)
endif()

idf_component_register(
    SRCS ${COGITOR_SRCS}
    INCLUDE_DIRS "include"
    EMBED_TXTFILES "certs/cogitor_ca.pem"
    REQUIRES ${COGITOR_REQUIRES}
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)

# Late link when Kconfig was not visible on the first CMake pass of a new symbol.
if(CONFIG_EMBED_APPLET_LUA)
    idf_component_get_property(lua_lib embed_lua COMPONENT_LIB)
    if(lua_lib)
        target_link_libraries(${COMPONENT_LIB} PUBLIC ${lua_lib})
    endif()
endif()
if(CONFIG_EMBED_APPLET_WASM)
    idf_component_get_property(wasm_lib embed_wasm COMPONENT_LIB)
    if(wasm_lib)
        target_link_libraries(${COMPONENT_LIB} PUBLIC ${wasm_lib})
    endif()
endif()
if(CONFIG_EMBED_APPLET_COAP)
    idf_component_get_property(coap_lib embed_coap COMPONENT_LIB)
    if(coap_lib)
        target_link_libraries(${COMPONENT_LIB} PUBLIC ${coap_lib})
    endif()
endif()
