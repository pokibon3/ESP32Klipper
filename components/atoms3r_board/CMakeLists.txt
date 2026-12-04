# M5Stack AtomS3R board support: 128x128 display (ST7735S or GC9107), the
# LP5562 backlight, the button and the LVGL task.  ESP32-S3 only.
if(IDF_TARGET STREQUAL "esp32s3")
    set(ATOMS3R_SRCS src/atoms3r_display.cpp)
else()
    set(ATOMS3R_SRCS)
endif()
idf_component_register(SRCS ${ATOMS3R_SRCS}
                       INCLUDE_DIRS include
                       REQUIRES lvgl esp_lcd esp_driver_spi esp_driver_gpio
                                esp_driver_i2c esp_timer freertos)
