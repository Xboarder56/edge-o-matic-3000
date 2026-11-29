cmake_minimum_required(VERSION 3.16.0)

# Test builds (CI, tools/dev_version.py) set EOM_VERSION. Give ESP-IDF the same version so the app
# descriptor in the image (boot log "App version", the SD-card update list) matches the firmware's
# own version instead of `git describe`. Without EOM_VERSION, ESP-IDF uses `git describe` as before.
if(DEFINED ENV{EOM_VERSION})
    set(PROJECT_VER "$ENV{EOM_VERSION}")
    # esp_app_desc_t.version holds 31 characters; never let one be cut short silently.
    string(LENGTH "${PROJECT_VER}" project_ver_length)
    if(project_ver_length GREATER 31)
        message(FATAL_ERROR "EOM_VERSION '${PROJECT_VER}' is ${project_ver_length} characters; "
                            "the app descriptor holds 31.")
    endif()
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(edge-o-matic-3000)
