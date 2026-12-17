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
    "src/device_info_service.cpp"
    "src/applet_rpc.cpp"
    "src/device_rpc.cpp"
    "src/iot_applet.cpp"
)

set(COGITOR_REQUIRES
    embed
    embed_core
    embed_mqtt
    embed_applet
    embed_http_server
    embed_http_client
    # Public headers include coap_transport.hpp → embed_coap (even if applet off).
    embed_coap
    log
    app_update
    esp_app_format
    esp_hw_support
    mbedtls
    esp-tls
    cjson
)

if(CONFIG_EMBED_APPLET_MQTT)
    list(APPEND COGITOR_SRCS "src/mqtt_transport.cpp")
endif()

if(CONFIG_EMBED_APPLET_COAP)
    list(APPEND COGITOR_SRCS "src/coap_transport.cpp")
endif()

if(CONFIG_COGITOR_IOT_NTP)
    list(APPEND COGITOR_SRCS "src/ntp_service.cpp")
endif()

if(CONFIG_COGITOR_IOT_LOGS)
    list(APPEND COGITOR_SRCS "src/log_service.cpp")
endif()

if(CONFIG_COGITOR_IOT_METRICS)
    list(APPEND COGITOR_SRCS "src/metrics_telemetry_bridge.cpp")
endif()

if(CONFIG_COGITOR_IOT_OTA)
    list(APPEND COGITOR_SRCS "src/ota_service.cpp")
endif()

idf_component_register(
    SRCS ${COGITOR_SRCS}
    INCLUDE_DIRS "include"
    EMBED_TXTFILES "certs/cogitor_ca.pem"
    REQUIRES ${COGITOR_REQUIRES}
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)

if(CONFIG_EMBED_APPLET_COAP)
    idf_component_get_property(coap_lib embed_coap COMPONENT_LIB)
    if(coap_lib)
        target_link_libraries(${COMPONENT_LIB} PUBLIC ${coap_lib})
    endif()
endif()
