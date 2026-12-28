# ESP32-S3-LCD2.8 board support (the ESP32_LCD base board with a 2.8 inch
# MSP2807 module): ILI9341 display, XPT2046 touch, the module's SD card slot
# and the LVGL task.  ESP32-S3 only.
if(IDF_TARGET STREQUAL "esp32s3")
    set(LCD28_SRCS src/lcd28_display.cpp src/lcd28_sd.cpp)
else()
    set(LCD28_SRCS)
endif()
idf_component_register(SRCS ${LCD28_SRCS}
                       INCLUDE_DIRS include
                       REQUIRES lvgl esp_lcd esp_driver_spi esp_driver_gpio
                                esp_driver_sdspi fatfs sdmmc esp_timer
                                freertos)
