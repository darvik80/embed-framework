set(CMAKE_SUPPRESS_DEVELOPER_WARNINGS ON CACHE INTERNAL "Disable dev warnings")

# ESP-IDF project CMakeLists.txt
# The include() must come before project() for ESP-IDF build system integration
cmake_minimum_required(VERSION 3.16)

# Vendored upstream libraries (not our framework code). Must be set before
# include(project.cmake) so the IDF component scanner finds them.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/third_party")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(embed-framework)
