# The plotter's touch screen (components/ui) as a remote: kl::UiBackend on
# the plotter's Moonraker API over WiFi (WebSocket, as Mainsail does), and
# the WiFi station.  Used by tools/jc3248-remote and tools/cyd32-remote;
# their main declares the WebSocket client (idf_component.yml), so the
# plotter firmware does not fetch it.
idf_component_register(SRCS src/remote_backend.cpp src/remote_chime.cpp src/remote_files.cpp
                            src/remote_wifi.cpp
                       INCLUDE_DIRS include
                       REQUIRES ui json esp_wifi esp_netif esp_event
                                nvs_flash esp_timer heap log freertos
                                esp_websocket_client esp_http_client)
