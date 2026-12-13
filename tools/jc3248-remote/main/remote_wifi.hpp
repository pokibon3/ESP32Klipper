// WiFi station for the remote: joins the plotter's access point (or any
// network chosen on the screen, saved in NVS) and keeps trying.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <string>
#include <vector>

#include "ui/plotter_ui.hpp"

namespace rwifi {

// After nvs_flash_init() and esp_event_loop_create_default()
void start();

bool connected();
std::string ssid();
std::string ip();
std::string gateway(); // the plotter on its own access point
int rssi();
// Two lines for the WiFi page
std::string status();

void scan_start();
bool scan_results(std::vector<kl::WifiNetwork> *out);
// Save and join
void join(const std::string &ssid, const std::string &password);
// Back to the build-time network
void forget();

} // namespace rwifi
