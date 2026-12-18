# Guition JC3248W535 board support: AXS15231B QSPI display and touch, the
# microSD card and the LVGL task.  ESP32-S3 only.  (The speaker is in
# ESP32KlipperRemocon, components/jc3248_sound.)
if(IDF_TARGET STREQUAL "esp32s3")
    set(JC3248_SRCS src/jc3248_display.cpp)
else()
    set(JC3248_SRCS)
endif()
idf_component_register(SRCS ${JC3248_SRCS}
                       INCLUDE_DIRS include
                       REQUIRES lvgl esp_driver_spi esp_driver_gpio
                                esp_driver_i2c esp_driver_sdspi fatfs sdmmc
                                esp_timer freertos esp_psram)
