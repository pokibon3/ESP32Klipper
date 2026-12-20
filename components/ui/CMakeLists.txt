# Local touch UI (LVGL)
set(UI_SRCS ${CMAKE_CURRENT_LIST_DIR}/src/plotter_ui.cpp
            ${CMAKE_CURRENT_LIST_DIR}/src/boot_screen.cpp
            ${CMAKE_CURRENT_LIST_DIR}/src/splash_logo.c
            ${CMAKE_CURRENT_LIST_DIR}/src/mini_ui.cpp)

if(ESP_PLATFORM)
    idf_component_register(SRCS ${UI_SRCS}
                           INCLUDE_DIRS include
                           REQUIRES klippy lvgl)
else()
    add_library(ui STATIC ${UI_SRCS})
    target_include_directories(ui PUBLIC include)
    target_link_libraries(ui PUBLIC klippy lvgl)
endif()

# The version on the start-up screen: git describe when configured, and
# configured again when HEAD moves (a commit, a checkout).  Not in ESP-IDF's
# requirements pass (a script: no source properties there)
if(NOT CMAKE_SCRIPT_MODE_FILE)
    execute_process(COMMAND git describe --tags --always --dirty
                    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                    OUTPUT_VARIABLE KL_VERSION
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND git rev-parse --absolute-git-dir
                    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                    OUTPUT_VARIABLE KL_GIT_DIR
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT KL_VERSION)
        set(KL_VERSION "unknown")
    endif()
    if(KL_GIT_DIR AND EXISTS ${KL_GIT_DIR}/logs/HEAD)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     ${KL_GIT_DIR}/HEAD ${KL_GIT_DIR}/logs/HEAD)
    endif()
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/src/boot_screen.cpp
        PROPERTIES COMPILE_DEFINITIONS "KL_VERSION=\"${KL_VERSION}\"")
endif()
