# This file was automatically generated for projects
# without default 'CMakeLists.txt' file.

# CONFIGURE_DEPENDS re-runs the glob on every build, so an added source file is picked up
# without a clean build. ESP-IDF also reads this file in CMake script mode (to collect component
# requirements), where CONFIGURE_DEPENDS is an error, so leave it out there.
if(CMAKE_SCRIPT_MODE_FILE)
    FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)
else()
    FILE(GLOB_RECURSE app_sources CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.*)
endif()

idf_component_register(SRCS ${app_sources})