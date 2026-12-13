idf_component_register(
    SRCS main.cpp remote_backend.cpp remote_wifi.cpp
    REQUIRES ui jc3248_board lvgl json esp_wifi esp_netif esp_event
             nvs_flash esp_timer heap log freertos)
