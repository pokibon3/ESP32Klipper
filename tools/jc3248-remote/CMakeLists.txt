# Pochitron2 Remote for the Guition JC3248W535: the plotter's touch screen
# (components/ui, unchanged) on a separate board, talking to the plotter's
# Moonraker API over WiFi (WebSocket, as Mainsail does).
#
#   idf.py -B ../../build/jc3248_remote set-target esp32s3
#   idf.py -B ../../build/jc3248_remote menuconfig   # Pochitron2 Remote
#   idf.py -B ../../build/jc3248_remote -p /dev/cu.usbmodemXXXX flash
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../components)
set(SDKCONFIG ${CMAKE_BINARY_DIR}/sdkconfig)
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pochitron2_remote)
