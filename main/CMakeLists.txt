set(MAIN_SRCS "main.cpp")
set(MAIN_REQUIRES
    embed
    embed_core
    embed_mqtt
    embed_extra
    embed_ble
    embed_http_server
    cogitor_iot
    embed_applet
    embed_lua
    esp_driver_gpio
    esp_driver_uart
    esp_timer
    esp_wifi
    log
    freertos
    esp_app_format
    esp_system
)

if(CONFIG_EMBED_HTTP_DEMO)
    list(APPEND MAIN_SRCS "http_demo_service.cpp")
endif()

idf_component_register(
    SRCS ${MAIN_SRCS}
    INCLUDE_DIRS "."
    REQUIRES ${MAIN_REQUIRES}
)

# Ensure libhal.a is linked after libmbedcrypto.a to resolve sha_hal_* symbols
# that mbedtls hardware SHA acceleration requires.
target_link_libraries(${COMPONENT_LIB} INTERFACE idf::hal)
