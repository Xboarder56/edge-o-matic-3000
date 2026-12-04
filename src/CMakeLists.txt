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

# The web UI page (doc/WebUI.md), built by bin/pio/web_ui.py before every build; also listed in
# platformio.ini (board_build.embed_files), which PlatformIO needs as well.
idf_component_register(SRCS ${app_sources}
                       EMBED_FILES ${CMAKE_SOURCE_DIR}/web/ui/build/index.html.gz)