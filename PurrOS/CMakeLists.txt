cmake_minimum_required(VERSION 3.16)

# purrstrap passes the settings files it wants. Fall back to the shared one.
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
endif()

# Third-party components that are vendored whole (each folder says where it comes from: UPSTREAM.md): the fast e-paper driver of the Waveshare board.
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/third_party/esp32-ws154/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(purros)

# mbedcrypto carries the P-256 verify of every signed file the system starts: it was built -Og like the rest, and one verify took about a second (2026-12-18
# boot log: twelve modules and five drivers, one second each). -Os is faster than -Og and smaller; only this library, the rest keeps the project setting.
if(TARGET mbedcrypto)
    target_compile_options(mbedcrypto PRIVATE -Os)
endif()
