# Standalone Unity runner for embed framework primitives.
#
# From this directory (with ESP-IDF exported):
#   idf.py set-target esp32s3
#   idf.py build flash monitor
#
# On the serial console Unity prints PASS/FAIL for each TEST_CASE.

cmake_minimum_required(VERSION 3.16)

# Only build the test app + pulled-in dependencies (embed, unity).
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../components"
)

# Prefer monorepo tools/sdkconfig.logging.defaults; else inline in sdkconfig.defaults.
set(_LOG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../../../tools/sdkconfig.logging.defaults")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
if(EXISTS "${_LOG_DEFAULTS}")
    list(INSERT SDKCONFIG_DEFAULTS 0 "${_LOG_DEFAULTS}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(embed_unity)
