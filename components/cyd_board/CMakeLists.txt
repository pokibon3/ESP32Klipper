# CYD (ESP32-2432S028R, ESP32-2432S032C) board support: ILI9341 or ST7789
# display, XPT2046 or GT911 touch, the speaker, the microSD card and the
# LVGL task.  ESP32 only (the pins do not exist on other chips).
if(IDF_TARGET STREQUAL "esp32")
    set(CYD_SRCS src/cyd_display.cpp src/cyd_sound.cpp src/cyd_sd.cpp)
else()
    set(CYD_SRCS)
endif()
idf_component_register(SRCS ${CYD_SRCS}
                       INCLUDE_DIRS include
                       REQUIRES lvgl esp_lcd esp_driver_spi esp_driver_gpio
                                esp_driver_i2c esp_driver_dac esp_driver_sdspi
                                fatfs sdmmc esp_timer
                                freertos)
