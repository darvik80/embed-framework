set(MAIN_REQUIRES
    embed
    embed_core
    embed_extra
    cogitor_iot
    embed_applet
    esp_driver_gpio
    esp_timer
    log
    freertos
    esp_app_format
    esp_system
)

if(CONFIG_EMBED_APPLET_LUA)
    list(APPEND MAIN_REQUIRES embed_lua)
endif()
if(CONFIG_EMBED_APPLET_WASM)
    list(APPEND MAIN_REQUIRES embed_wasm)
endif()

idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES ${MAIN_REQUIRES}
)

# Ensure libhal.a is linked after libmbedcrypto.a to resolve sha_hal_* symbols
# that mbedtls hardware SHA acceleration requires.
target_link_libraries(${COMPONENT_LIB} INTERFACE idf::hal)
