// WiFi of the plotter (CoreS3): joins the network saved in NVS (or the one
// of menuconfig); without one, or when it cannot join, it opens its own
// access point with a setup page (http://192.168.4.1/wifi, opens by itself
// on the phone: captive portal) and keeps trying the saved network.  The
// screen shows QR codes for the phone (wifi::qr).  In access point mode the board stays its own
// network.  The access point's password is made once per board (shown on
// the screen and in the log).  The touch screen sets the network through
// the same functions (System tab -> WiFi).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <string>
#include <vector>

#include "esp_http_server.h"
#include "ui/plotter_ui.hpp"

namespace wifi {

// Starts WiFi (does not wait): looks for the saved network (a scan of a
// few seconds) and joins it; without one, or when it is not joined 20 s
// after the start, the setup access point opens.  When the scan does not
// find it (the plotter taken somewhere else), the board is only its own
// access point until the next start, as in access point mode but not
// saved: no tries to join, Mainsail at http://192.168.4.1/ at once.  While that is open the board answers every name (DNS) and sends
// web requests for other hosts to the setup page (captive portal: the
// phone opens it by itself after joining).
void start();
// Waits up to wait_ms for an address on the network; true when joined
bool wait(int wait_ms);
// A saved network is being joined (not joined yet, not access point mode)
bool joining();
// Forget the saved network (and access point mode; menuconfig's network
// is not used either): the setup access point opens
void forget();
// QR code for the screen: the access point to join (WIFI:...), then the
// setup page; Mainsail's address once joined
bool qr(kl::WifiQr *q);
// Address on the network ("" when not joined)
std::string ip();
// Address for Mainsail: ip(), or 192.168.4.1 while the access point is
// open, or ""
std::string host();
// Access point mode: the board is its own network (ESP32Klipper-XXXX,
// WPA2 with a password made once per board), Mainsail at
// http://192.168.4.1/; saved.  join() leaves it.  ap_mode() is also true
// while the saved network was not found at start-up; set_ap_mode(false)
// then joins it now.
void set_ap_mode(bool on);
bool ap_mode();
std::string ap_name();
// One line for the screen and the log
std::string status();
// Two short lines for a small screen: address and network name, or the
// access point's name and password
std::vector<std::string> short_status();
// Scan (asynchronous): results() true once done
void scan_start();
bool scan_results(std::vector<kl::WifiNetwork> *out);
// Save and join a network (empty password: open network)
void join(const std::string &ssid, const std::string &password);
// Setup page: GET/POST /wifi; while not joined, / goes there too.
// Returns true when it handled the request.
bool http_hook(httpd_req_t *req, esp_err_t *ret);

} // namespace wifi
