# Host side of Klipper: printer.cfg, G-code, kinematics, printer objects.

set(KLIPPY_SRCS
    ${CMAKE_CURRENT_LIST_DIR}/src/configfile.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/gcode.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/printer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/stepper.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/output_pin.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/fan.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/servo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/extruder.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/heaters.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/save_config.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/temperature.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/force_move.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/input_shaper.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/kinematics.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/gcode_move.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/gcode_arcs.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/exclude_object.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/firmware_retraction.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/idle_timeout.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/delayed_gcode.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/display_status.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/respond.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/tmc2209.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/mcu_endstop.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/homing.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/jinja.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/gcode_macro.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/files.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/virtual_sdcard.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/status.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/timers.cpp)

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${KLIPPY_SRCS}
        INCLUDE_DIRS include
        REQUIRES klippy_lite mcu_link chelper
        PRIV_REQUIRES fatfs)
    target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -ffp-contract=off)
else()
    add_library(klippy STATIC ${KLIPPY_SRCS})
    target_include_directories(klippy PUBLIC include)
    target_compile_options(klippy PRIVATE -O2 -ffp-contract=off)
    target_link_libraries(klippy PUBLIC klippy_lite mcu_link)
endif()
