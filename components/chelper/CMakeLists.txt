# Klipper chelper (host-side C motion code), built unmodified from
# third_party/klipper plus a small port layer.  Works both as an ESP-IDF
# component and as a plain CMake library for the host (macOS/Linux) build.
#
# The Klipper sources are GPLv3; see third_party/klipper/COPYING.

set(KLIPPER_CHELPER_DIR
    ${CMAKE_CURRENT_LIST_DIR}/../../third_party/klipper/klippy/chelper)

set(CHELPER_SRCS
    ${KLIPPER_CHELPER_DIR}/trapq.c
    ${KLIPPER_CHELPER_DIR}/itersolve.c
    ${KLIPPER_CHELPER_DIR}/stepcompress.c
    ${KLIPPER_CHELPER_DIR}/steppersync.c
    ${KLIPPER_CHELPER_DIR}/msgblock.c
    ${KLIPPER_CHELPER_DIR}/kin_corexy.c
    ${KLIPPER_CHELPER_DIR}/kin_corexz.c
    ${KLIPPER_CHELPER_DIR}/kin_cartesian.c
    ${KLIPPER_CHELPER_DIR}/kin_shaper.c
    ${KLIPPER_CHELPER_DIR}/kin_extruder.c
    ${CMAKE_CURRENT_LIST_DIR}/port/pyhelper_port.c
    ${CMAKE_CURRENT_LIST_DIR}/port/stepgen_prof.c
)

# The Klipper sources are compiled as-is; silence warnings we do not own.
set(CHELPER_COPTS -O2 -ffp-contract=off -Wno-unused-variable
    -Wno-unused-function -Wno-attributes -Wno-format)

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${CHELPER_SRCS}
        INCLUDE_DIRS port
        PRIV_INCLUDE_DIRS ${KLIPPER_CHELPER_DIR}
        PRIV_REQUIRES pthread esp_timer)
    target_compile_options(${COMPONENT_LIB} PRIVATE ${CHELPER_COPTS})
    # Time each stepper's step generation (port/stepgen_prof.c) without
    # changing steppersync.c
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=itersolve_generate_steps"
        "-Wl,--wrap=stepcompress_flush")
else()
    add_library(chelper STATIC ${CHELPER_SRCS})
    target_include_directories(chelper PUBLIC port
                               PRIVATE ${KLIPPER_CHELPER_DIR})
    target_compile_options(chelper PRIVATE ${CHELPER_COPTS}
                           -Wno-unknown-attributes -Wno-gnu-statement-expression)
    # Time each stepper's step generation (port/stepgen_prof.c): the
    # calls in steppersync.c are renamed at compile time (the host linker
    # has no --wrap)
    set_source_files_properties(${KLIPPER_CHELPER_DIR}/steppersync.c
        PROPERTIES COMPILE_DEFINITIONS
        "itersolve_generate_steps=__wrap_itersolve_generate_steps;stepcompress_flush=__wrap_stepcompress_flush")
    target_compile_definitions(chelper PRIVATE STEPGEN_PROF_RENAMED=1)
    find_package(Threads REQUIRED)
    target_link_libraries(chelper PUBLIC Threads::Threads m)
endif()
