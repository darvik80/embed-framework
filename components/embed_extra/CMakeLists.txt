# LED/garland always. Camera/MJPEG sources when CONFIG_EMBED_CAMERA (default y).
# esp32-camera stays in REQUIRES — public camera_service.hpp needs esp_camera.h
# (also pulled by alicloud_oss). Field builds: set EMBED_CAMERA=n to drop .cpp.
set(EMBED_EXTRA_SRCS
    "src/led_strip_service.cpp"
    "src/led_applet.cpp"
    "src/garland_service.cpp"
    "src/garland_effects.cpp"
)
if(CONFIG_EMBED_CAMERA)
    list(APPEND EMBED_EXTRA_SRCS
        "src/camera_service.cpp"
        "src/mjpeg_service.cpp"
    )
endif()

idf_component_register(
    SRCS ${EMBED_EXTRA_SRCS}
    INCLUDE_DIRS "include"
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
