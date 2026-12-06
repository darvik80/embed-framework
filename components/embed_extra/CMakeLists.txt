idf_component_register(
    SRCS
        "src/camera_service.cpp"
        "src/mjpeg_service.cpp"
        "src/led_strip_service.cpp"
        "src/led_applet.cpp"
        "src/garland_applet.cpp"
        "src/garland_effects.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        embed
        embed_core
        embed_applet
        embed_http_server
        cogitor_iot
        esp32-camera
        led_strip
        freertos
        log
        heap
        cjson
        esp_timer
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-exceptions)
