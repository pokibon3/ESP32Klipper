# Pochitron2 Remote for the ESP32-2432S032C (3.2 inch CYD, capacitive
# touch): the plotter's touch screen (components/ui, unchanged) on a
# separate board, talking to the plotter's Moonraker API over WiFi
# (components/plotter_remote, as tools/jc3248-remote).
#
#   idf.py -B ../../build/cyd32_remote set-target esp32
#   idf.py -B ../../build/cyd32_remote menuconfig   # Pochitron2 Remote
#   idf.py -B ../../build/cyd32_remote -p /dev/cu.usbserial-XXXX flash
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../components)
set(SDKCONFIG ${CMAKE_BINARY_DIR}/sdkconfig)
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pochitron2_remote_cyd32)
