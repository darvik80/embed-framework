# bt is always listed so NimBLE headers resolve when INTERNAL is selected.
# Netbridge builds keep CONFIG_BT_ENABLED=n and never include host/ble_*.h.
if(CONFIG_EMBED_BLE_BACKEND_INTERNAL AND NOT CONFIG_BT_NIMBLE_ENABLED)
    message(FATAL_ERROR
        "EMBED_BLE_BACKEND_INTERNAL requires NimBLE. "
        "Set CONFIG_BT_NIMBLE_ENABLED=y (Bluedroid off), or use "
        "sdkconfig.defaults.ble_internal — see embed-framework-manual BLE backends.")
endif()

idf_component_register(
    SRCS
        "src/ble_service.cpp"
        "src/ble_bridge_service.cpp"
        "src/ble_applet.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_core
        embed_applet
        netbridge_esp32
    PRIV_REQUIRES
        log
        freertos
        bt
        nvs_flash
        esp_wifi
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
