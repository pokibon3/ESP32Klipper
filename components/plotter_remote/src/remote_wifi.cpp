// WiFi station for the remote (see remote_wifi.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "plotter_remote/remote_wifi.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"

namespace rwifi {

namespace {

const char *TAG = "wifi";

std::mutex lock_;
std::string ssid_, pass_;   // network to join
std::string ip_, gw_;       // while joined
std::string message_;       // last problem
bool scanning_ = false, scan_done_ = false;
std::vector<kl::WifiNetwork> nets_;
esp_timer_handle_t retry_timer_;
esp_netif_t *netif_;

void
load()
{
    ssid_ = CONFIG_REMOTE_WIFI_SSID;
    pass_ = CONFIG_REMOTE_WIFI_PASSWORD;
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READONLY, &h) != ESP_OK)
        return;
    char buf[65];
    size_t n = sizeof(buf);
    if (nvs_get_str(h, "ssid", buf, &n) == ESP_OK && buf[0]) {
        ssid_ = buf;
        n = sizeof(buf);
        pass_ = nvs_get_str(h, "pass", buf, &n) == ESP_OK ? buf : "";
    }
    nvs_close(h);
}

void
save(const std::string &ssid, const std::string &pass)
{
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) != ESP_OK)
        return;
    if (ssid.empty()) {
        nvs_erase_key(h, "ssid");
        nvs_erase_key(h, "pass");
    } else {
        nvs_set_str(h, "ssid", ssid.c_str());
        nvs_set_str(h, "pass", pass.c_str());
    }
    nvs_commit(h);
    nvs_close(h);
}

// Called with lock_ held
void
connect_locked()
{
    wifi_config_t wc = {};
    strncpy((char *)wc.sta.ssid, ssid_.c_str(), sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, pass_.c_str(),
            sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode =
        pass_.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (!ssid_.empty())
        esp_wifi_connect();
}

void
retry(void *)
{
    std::lock_guard<std::mutex> g(lock_);
    if (!scanning_ && ip_.empty())
        connect_locked();
}

void
on_event(void *, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        std::lock_guard<std::mutex> g(lock_);
        connect_locked();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto *d = (wifi_event_sta_disconnected_t *)data;
        std::lock_guard<std::mutex> g(lock_);
        bool was = !ip_.empty();
        ip_.clear();
        gw_.clear();
        if (d->reason == WIFI_REASON_AUTH_FAIL
            || d->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT
            || d->reason == WIFI_REASON_HANDSHAKE_TIMEOUT)
            message_ = "Wrong password?";
        else if (d->reason == WIFI_REASON_NO_AP_FOUND)
            message_ = "Network not found";
        else
            message_ = "Disconnected";
        if (was)
            ESP_LOGI(TAG, "disconnected (reason %d)", d->reason);
        if (!scanning_) {
            esp_timer_stop(retry_timer_);
            esp_timer_start_once(retry_timer_, 2000 * 1000);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *e = (ip_event_got_ip_t *)data;
        char a[16], b[16];
        snprintf(a, sizeof(a), IPSTR, IP2STR(&e->ip_info.ip));
        snprintf(b, sizeof(b), IPSTR, IP2STR(&e->ip_info.gw));
        std::lock_guard<std::mutex> g(lock_);
        ip_ = a;
        gw_ = b;
        message_.clear();
        ESP_LOGI(TAG, "joined %s (%s, gateway %s)", ssid_.c_str(), a, b);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        std::vector<wifi_ap_record_t> recs(n);
        if (n)
            esp_wifi_scan_get_ap_records(&n, recs.data());
        std::lock_guard<std::mutex> g(lock_);
        nets_.clear();
        for (uint16_t i = 0; i < n; i++) {
            std::string s((const char *)recs[i].ssid);
            if (s.empty())
                continue;
            bool seen = false;
            for (auto &x : nets_)
                seen = seen || x.ssid == s;
            if (!seen)
                nets_.push_back({s, recs[i].rssi,
                                 recs[i].authmode != WIFI_AUTH_OPEN});
        }
        std::sort(nets_.begin(), nets_.end(),
                  [](const kl::WifiNetwork &a, const kl::WifiNetwork &b) {
                      return a.rssi > b.rssi;
                  });
        scanning_ = false;
        scan_done_ = true;
        if (ip_.empty())
            connect_locked();
    }
}

} // namespace

void
start()
{
    load();
    esp_netif_init();
    netif_ = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif_, "pochitron2-remote");
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event,
                               nullptr);
    esp_timer_create_args_t ta = {};
    ta.callback = retry;
    ta.name = "wifi_retry";
    esp_timer_create(&ta, &retry_timer_);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();
    // Quick answers on the WebSocket (no modem sleep)
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_LOGI(TAG, "joining %s", ssid_.c_str());
}

bool
connected()
{
    std::lock_guard<std::mutex> g(lock_);
    return !ip_.empty();
}

std::string
ssid()
{
    std::lock_guard<std::mutex> g(lock_);
    return ssid_;
}

std::string
ip()
{
    std::lock_guard<std::mutex> g(lock_);
    return ip_;
}

std::string
gateway()
{
    std::lock_guard<std::mutex> g(lock_);
    return gw_;
}

int
rssi()
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK)
        return 0;
    return ap.rssi;
}

std::string
status()
{
    std::lock_guard<std::mutex> g(lock_);
    if (ssid_.empty())
        return "No network\nChoose one below";
    if (!ip_.empty()) {
        char buf[48];
        wifi_ap_record_t ap;
        int r = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
        snprintf(buf, sizeof(buf), "%s, %d dBm", ip_.c_str(), r);
        return "Joined " + ssid_ + "\n" + buf;
    }
    return "Joining " + ssid_ + "..."
           + (message_.empty() ? "" : "\n" + message_);
}

void
scan_start()
{
    std::lock_guard<std::mutex> g(lock_);
    if (scanning_)
        return;
    scanning_ = true;
    scan_done_ = false;
    esp_timer_stop(retry_timer_);
    // A scan fails while the station is still trying to join
    if (ip_.empty())
        esp_wifi_disconnect();
    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) {
        scanning_ = false;
        scan_done_ = true;
        nets_.clear();
        if (ip_.empty())
            esp_timer_start_once(retry_timer_, 500 * 1000);
    }
}

bool
scan_results(std::vector<kl::WifiNetwork> *out)
{
    std::lock_guard<std::mutex> g(lock_);
    if (!scan_done_)
        return false;
    *out = nets_;
    return true;
}

void
join(const std::string &ssid, const std::string &password)
{
    save(ssid, password);
    std::lock_guard<std::mutex> g(lock_);
    ssid_ = ssid;
    pass_ = password;
    message_.clear();
    ESP_LOGI(TAG, "joining %s", ssid_.c_str());
    esp_timer_stop(retry_timer_);
    if (!ip_.empty()) {
        // The disconnect event joins the new network
        esp_wifi_disconnect();
    } else {
        esp_wifi_disconnect();
        esp_timer_start_once(retry_timer_, 300 * 1000);
    }
}

void
forget()
{
    save("", "");
    std::lock_guard<std::mutex> g(lock_);
    ssid_ = CONFIG_REMOTE_WIFI_SSID;
    pass_ = CONFIG_REMOTE_WIFI_PASSWORD;
    message_.clear();
    esp_timer_stop(retry_timer_);
    esp_wifi_disconnect();
    if (ip_.empty())
        esp_timer_start_once(retry_timer_, 300 * 1000);
}

} // namespace rwifi
