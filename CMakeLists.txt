set(CMAKE_SUPPRESS_DEVELOPER_WARNINGS ON CACHE INTERNAL "Disable dev warnings")

# ESP-IDF project CMakeLists.txt
# The include() must come before project() for ESP-IDF build system integration
cmake_minimum_required(VERSION 3.16)

# Vendored upstream libraries (not our framework code). Must be set before
# include(project.cmake) so the IDF component scanner finds them.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/third_party")

# netbridge_esp32 exposes the external Wi-Fi/BLE bridge over UART/SPI.
# Prefer sibling checkout under embed-dev; otherwise fetch the pinned tag.
set(_NETBRIDGE_SIBLING "${CMAKE_CURRENT_LIST_DIR}/../netbridge")
if(EXISTS "${_NETBRIDGE_SIBLING}/hosts/esp32")
    list(APPEND EXTRA_COMPONENT_DIRS "${_NETBRIDGE_SIBLING}/hosts/esp32")
else()
    include(FetchContent)
    FetchContent_Declare(netbridge
        GIT_REPOSITORY https://github.com/darvik80/netbridge.git
        GIT_TAG v0.3.0
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR hosts/esp32)
    FetchContent_MakeAvailable(netbridge)
    list(APPEND EXTRA_COMPONENT_DIRS "${netbridge_SOURCE_DIR}/hosts/esp32")
endif()

# The BW16 bridge runs as SPI master; netbridge_esp32 must use the same PHY.
set(NETLINK_TRANSPORT "spi" CACHE STRING "netlink physical link: uart or spi")

# Prefer monorepo tools/sdkconfig.logging.defaults; else inline keys in sdkconfig.defaults.
set(_LOG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../tools/sdkconfig.logging.defaults")
if(EXISTS "${_LOG_DEFAULTS}")
    set(SDKCONFIG_DEFAULTS "${_LOG_DEFAULTS}" "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(embed-framework)
