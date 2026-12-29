// WiFi of the plotter: saved network (NVS), setup access point, scan.
// See wifi_setup.hpp.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "sdkconfig.h"
#if CONFIG_PLOTTER_NETWORK
#include "wifi_setup.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "dhcpserver/dhcpserver.h"
#include "lwip/sockets.h"
#include "nvs.h"

namespace wifi {
namespace {

const char *TAG = "wifi";
const char *NVS_NS = "wifi";
// While the access point is open, retry the saved network this often.
// The tries stay on the channel the network was last joined on (chan_),
// which the access point uses too, so a phone on it is not dropped; only
// a network never joined is looked for on every channel.
const uint64_t AP_RETRY_US = 30 * 1000000ULL;
// Failed tries in a row (while joined before) before the access point
// opens again: ~1 min with a wrong password
const int AP_AFTER_FAILS = 10;
// After joining, keep the access point this long (the setup page shows
// the result), then close it
const uint64_t AP_CLOSE_US = 60 * 1000000ULL;
// A saved network that cannot be joined this long after start-up: the
// setup access point opens (and the board keeps trying the network)
const uint64_t AP_AFTER_US = 20 * 1000000ULL;
const char *AP_IP = "192.168.4.1";

std::mutex lock;
EventGroupHandle_t events;
esp_timer_handle_t retry_timer, close_timer, join_timer, ap_timer;
esp_netif_t *ap_netif;
std::string ssid_, pass_, ip_, ap_name_, ap_pass_;
bool ap_on_ = false, scanning_ = false, scan_done_ = false;
// Access point mode: the board is the network (no other network joined)
bool ap_mode_ = false;
// Away: the saved network was not there at start-up (a scan for it found
// nothing), so until the next start the board works as in access point
// mode without saving it: no tries to join, no setup page instead of
// Mainsail.  boot_scan_: that scan is running.
bool away_ = false, boot_scan_ = false;
// The board is only its own network (lock held)
bool
ap_only()
{
    return ap_mode_ || away_;
}
std::vector<kl::WifiNetwork> nets_;
int fails_ = 0;
// Channel the saved network was last joined on (0: not known), kept in NVS
uint8_t chan_ = 0;
// Keep the access point open after joining (setup page; NVS "keep_ap"):
// phones and remotes can use Mainsail at http://192.168.4.1/ too
bool keep_ap_ = false;

bool
load(std::string *ssid, std::string *pass)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
        return false;
    char s[33] = "", p[65] = "";
    size_t ls = sizeof(s), lp = sizeof(p);
    // An empty name is saved too (the network was forgotten): then not
    // menuconfig's network either
    bool ok = nvs_get_str(h, "ssid", s, &ls) == ESP_OK;
    if (ok && nvs_get_str(h, "pass", p, &lp) != ESP_OK)
        p[0] = 0;
    nvs_close(h);
    if (ok) {
        *ssid = s;
        *pass = p;
    }
    return ok;
}

void
save(const std::string &ssid, const std::string &pass)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_str(h, "ssid", ssid.c_str());
    nvs_set_str(h, "pass", pass.c_str());
    nvs_commit(h);
    nvs_close(h);
}

// Access point settings: the mode, and the password made once per board
// (menuconfig's password instead when set)
void
load_ap()
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return;
    uint8_t mode = 0;
    nvs_get_u8(h, "mode", &mode);
    ap_mode_ = mode == 1;
    nvs_get_u8(h, "chan", &chan_);
#if CONFIG_PLOTTER_AP_KEEP_OPEN
    uint8_t keep = 1;
#else
    uint8_t keep = 0;
#endif
    nvs_get_u8(h, "keep_ap", &keep); // the setup page's choice, when made
    keep_ap_ = keep == 1;
    char p[65] = "";
    size_t lp = sizeof(p);
    if (nvs_get_str(h, "ap_pass", p, &lp) != ESP_OK || strlen(p) < 8) {
        // No 0/O, 1/l/I: read from the screen
        const char *chars = "abcdefghijkmnpqrstuvwxyz23456789";
        for (int i = 0; i < 8; i++)
            p[i] = chars[esp_random() % 32];
        p[8] = 0;
        nvs_set_str(h, "ap_pass", p);
        nvs_commit(h);
    }
    nvs_close(h);
    ap_pass_ = strlen(CONFIG_PLOTTER_AP_PASSWORD) >= 8
                   ? CONFIG_PLOTTER_AP_PASSWORD : p;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char name[33];
    if (strlen(CONFIG_PLOTTER_AP_NAME))
        snprintf(name, sizeof(name), "%s", CONFIG_PLOTTER_AP_NAME);
    else
        snprintf(name, sizeof(name), "ESP32Klipper-%02X%02X", mac[4], mac[5]);
    ap_name_ = name;
}

void
save_mode(bool ap)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_u8(h, "mode", ap ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

void
save_chan(uint8_t c)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_u8(h, "chan", c);
    nvs_commit(h);
    nvs_close(h);
}

// While the access point is open and the network's channel is known, the
// station looks only there: scanning every channel would take the access
// point's phone off the air
void
apply_sta_config()
{
    // Phones on the access point: only then is a scan of every channel
    // in their way (the access point may stay open for good, keep_ap_,
    // and the network may have moved to another channel)
    wifi_sta_list_t l;
    bool clients = esp_wifi_ap_get_sta_list(&l) == ESP_OK && l.num > 0;
    wifi_config_t wc = {};
    std::lock_guard<std::mutex> g(lock);
    strncpy((char *)wc.sta.ssid, ssid_.c_str(), sizeof(wc.sta.ssid));
    strncpy((char *)wc.sta.password, pass_.c_str(), sizeof(wc.sta.password));
    wc.sta.channel = ap_on_ && clients ? chan_ : 0;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
}

void
open_ap()
{
    if (ap_on_)
        return;
    wifi_config_t ac = {};
    strncpy((char *)ac.ap.ssid, ap_name_.c_str(), sizeof(ac.ap.ssid));
    ac.ap.ssid_len = ap_name_.size();
    strncpy((char *)ac.ap.password, ap_pass_.c_str(), sizeof(ac.ap.password));
    ac.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ac.ap.max_connection = 4; // phones, a remote (StickS3)
    {
        std::lock_guard<std::mutex> g(lock);
        ac.ap.channel = chan_ ? chan_ : 1; // where the network will be
    }
    // AP + station: the station scans (network list) and joins
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ac);
    // The phone asks this board for names (captive portal: the setup
    // page opens by itself, see dns_task)
    esp_netif_dns_info_t dns = {};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = esp_ip4addr_aton(AP_IP);
    dhcps_offer_t offer = OFFER_DNS;
    esp_netif_dhcps_stop(ap_netif);
    esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET,
                           ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
    esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_start(ap_netif);
    {
        std::lock_guard<std::mutex> g(lock);
        ap_on_ = true;
    }
    ESP_LOGW(TAG, "access point %s (password %s): http://192.168.4.1/",
             ap_name_.c_str(), ap_pass_.c_str());
}

void
close_ap(void *)
{
    {
        std::lock_guard<std::mutex> g(lock);
        if (!ap_on_ || ip_.empty() || ap_only() || keep_ap_)
            return;
        ap_on_ = false;
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
}

void
retry(void *)
{
    bool go;
    {
        std::lock_guard<std::mutex> g(lock);
        go = !scanning_ && ip_.empty() && !ssid_.empty() && !ap_only();
    }
    if (go) {
        apply_sta_config(); // the channel: the access point may be open now
        esp_wifi_connect();
    }
}

void
on_event(void *, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        retry(nullptr);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        bool ap, scanning;
        int fails;
        {
            std::lock_guard<std::mutex> g(lock);
            ip_.clear();
            if (ap_only())
                return;
            fails = ++fails_;
            ap = ap_on_;
            scanning = scanning_;
        }
        xEventGroupClearBits(events, 1);
        if (scanning)
            return; // SCAN_DONE tries again
        // Network gone or wrong password (e.g. after joining another one
        // from the screen): the setup access point again
        if (!ap && fails >= AP_AFTER_FAILS) {
            open_ap();
            ap = true;
        }
        esp_timer_stop(retry_timer);
        esp_timer_start_once(retry_timer, ap ? AP_RETRY_US : 1000000);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        uint8_t c = ((wifi_event_sta_connected_t *)data)->channel;
        bool changed;
        {
            std::lock_guard<std::mutex> g(lock);
            changed = c != chan_;
            chan_ = c;
        }
        if (changed) {
            save_chan(c);
            ESP_LOGW(TAG, "network on channel %d", c);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *ev = (ip_event_got_ip_t *)data;
        char buf[20];
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ev->ip_info.ip));
        bool ap;
        {
            std::lock_guard<std::mutex> g(lock);
            ip_ = buf;
            fails_ = 0;
            ap = ap_on_;
        }
        xEventGroupSetBits(events, 1);
        static bool ntp_started;
        if (!ntp_started && strlen(CONFIG_PLOTTER_NTP_SERVER)) {
            ntp_started = true; // it asks again by itself (every hour)
            esp_sntp_config_t nc =
                ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_PLOTTER_NTP_SERVER);
            esp_netif_sntp_init(&nc);
        }
        if (ap) {
            esp_timer_stop(close_timer);
            esp_timer_start_once(close_timer, AP_CLOSE_US);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        std::vector<wifi_ap_record_t> rec(n);
        if (n)
            esp_wifi_scan_get_ap_records(&n, rec.data());
        rec.resize(n);
        bool boot, found = false;
        {
            std::lock_guard<std::mutex> g(lock);
            boot = boot_scan_;
            for (const auto &r : rec)
                found |= ssid_ == (const char *)r.ssid;
            if (boot) {
                boot_scan_ = false;
                scanning_ = false;
                away_ = !found;
            }
        }
        if (boot) {
            if (found) {
                retry(nullptr);
            } else {
                ESP_LOGW(TAG, "network not found: access point only until "
                              "the next start");
                open_ap();
                scan_start(); // ready for the setup page
            }
            return;
        }
        std::vector<kl::WifiNetwork> nets;
        for (const auto &r : rec) {
            std::string s((const char *)r.ssid);
            if (s.empty())
                continue; // hidden
            auto it = std::find_if(nets.begin(), nets.end(),
                                   [&](const kl::WifiNetwork &w) {
                                       return w.ssid == s;
                                   });
            if (it != nets.end()) {
                it->rssi = std::max(it->rssi, (int)r.rssi);
                continue;
            }
            kl::WifiNetwork w;
            w.ssid = s;
            w.rssi = r.rssi;
            w.secure = r.authmode != WIFI_AUTH_OPEN;
            nets.push_back(w);
        }
        std::sort(nets.begin(), nets.end(),
                  [](const kl::WifiNetwork &a, const kl::WifiNetwork &b) {
                      return a.rssi > b.rssi;
                  });
        {
            std::lock_guard<std::mutex> g(lock);
            nets_ = std::move(nets);
            scanning_ = false;
            scan_done_ = true;
        }
        retry(nullptr);
    }
}

// Saved network not joined some time after start-up: setup access point
void
ap_after_start(void *)
{
    bool open;
    {
        std::lock_guard<std::mutex> g(lock);
        open = ip_.empty() && !ap_on_;
    }
    if (open) {
        open_ap();
        scan_start(); // ready for the setup page
    }
}

// Setup access point open (not in access point mode): captive portal
bool
captive()
{
    std::lock_guard<std::mutex> g(lock);
    return ap_on_ && !ap_only() && ip_.empty(); // not once joined (keep_ap_)
}

// DNS server for the captive portal: while the setup access point is
// open, every name is this board (type A; other types get no answer).
// The phone's "is there internet" check then reaches http_hook, which
// sends it to the setup page, and the phone opens that page by itself.
void
dns_task(void *)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (s < 0 || bind(s, (sockaddr *)&a, sizeof(a)) != 0) {
        ESP_LOGW(TAG, "DNS server: no socket");
        vTaskDelete(nullptr);
        return;
    }
    static uint8_t buf[512];
    for (;;) {
        sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s, buf, sizeof(buf), 0, (sockaddr *)&from, &fl);
        if (n < 12 || (buf[2] & 0x80) || buf[4] != 0 || buf[5] != 1
            || !captive())
            continue; // an answer, not one question, or not now
        // The question: labels, then type and class
        int p = 12;
        while (p < n && buf[p] && !(buf[p] & 0xC0))
            p += buf[p] + 1;
        if (p + 5 > n || buf[p])
            continue;
        p++;
        bool type_a = buf[p] == 0 && buf[p + 1] == 1 && buf[p + 2] == 0
                      && buf[p + 3] == 1;
        p += 4;
        if (p + 16 > (int)sizeof(buf))
            continue;
        buf[2] = 0x84 | (buf[2] & 0x79); // answer, authoritative, RD kept
        buf[3] = 0x80;                   // recursion available, no error
        buf[6] = 0;
        buf[7] = type_a ? 1 : 0;
        memset(buf + 8, 0, 4); // no other records (EDNS dropped)
        if (type_a) {
            const uint8_t ans[] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 1, // TTL 1 s
                                   0, 4, 192, 168, 4, 1};
            memcpy(buf + p, ans, sizeof(ans));
            p += sizeof(ans);
        }
        sendto(s, buf, p, 0, (sockaddr *)&from, fl);
    }
}

// The request came in on the access point (not the network joined)
bool
from_ap(httpd_req_t *req)
{
    sockaddr_in6 a = {};
    socklen_t al = sizeof(a);
    if (getsockname(httpd_req_to_sockfd(req), (sockaddr *)&a, &al) != 0)
        return false;
    uint32_t ip;
    if (a.sin6_family == AF_INET)
        ip = ((sockaddr_in *)&a)->sin_addr.s_addr;
    else // IPv4 mapped
        memcpy(&ip, &a.sin6_addr.s6_addr[12], 4);
    return ip == esp_ip4addr_aton(AP_IP);
}

void
join_now(void *)
{
    esp_wifi_disconnect();
    apply_sta_config();
    retry(nullptr);
}

/****************************************************************
 * Setup page
 ****************************************************************/

std::string
html_escape(const std::string &s)
{
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        case '\'': o += "&#39;"; break;
        default: o += c;
        }
    }
    return o;
}

std::string
url_decode(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') {
            o += ' ';
        } else if (s[i] == '%' && i + 2 < s.size()) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            o += s[i];
        }
    }
    return o;
}

std::string
form_value(const std::string &body, const char *key)
{
    std::string k = std::string(key) + "=";
    size_t p = 0;
    while (p < body.size()) {
        size_t e = body.find('&', p);
        if (e == std::string::npos)
            e = body.size();
        if (body.compare(p, k.size(), k) == 0)
            return url_decode(body.substr(p + k.size(), e - p - k.size()));
        p = e + 1;
    }
    return "";
}

const char *PAGE_HEAD =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ESP32Klipper WiFi</title><style>"
    "body{font-family:sans-serif;max-width:28em;margin:1em auto;padding:0 1em;"
    "background:#1d2125;color:#e8e8e8}"
    "a,button{color:#fff}label{display:block;margin:.4em 0;padding:.5em;"
    "background:#2b3036;border-radius:6px}"
    "input[type=password],input[type=text]{width:100%;padding:.5em;"
    "box-sizing:border-box;margin:.5em 0}"
    "button{background:#1e88e5;border:0;padding:.7em 1.4em;border-radius:6px;"
    "font-size:1em}small{color:#aaa}"
    "</style></head><body><h2>ESP32Klipper WiFi</h2>";

esp_err_t
send_page(httpd_req_t *req, const std::string &body)
{
    std::string s = PAGE_HEAD + body + "</body></html>";
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s.data(), s.size());
}

esp_err_t
get_page(httpd_req_t *req)
{
    std::vector<kl::WifiNetwork> nets;
    bool have = scan_results(&nets);
    std::string b = "<p>" + html_escape(status()) + "</p>";
    if (!have) {
        // Scanning: look again shortly
        httpd_resp_set_hdr(req, "Refresh", "3");
        b += "<p>Scanning...</p>";
        return send_page(req, b);
    }
    b += "<form method='post' action='/wifi'>";
    for (size_t i = 0; i < nets.size(); i++) {
        const auto &n = nets[i];
        std::string e = html_escape(n.ssid);
        char extra[48];
        snprintf(extra, sizeof(extra), " <small>%d dBm%s</small>", n.rssi,
                 n.secure ? "" : ", open");
        b += "<label><input type='radio' name='ssid' value='" + e + "'"
             + (i == 0 ? " checked" : "") + "> " + e + extra + "</label>";
    }
    b += "<label>Other network: <input type='text' name='other' "
         "maxlength='32' placeholder='SSID'></label>"
         "<input type='password' name='password' maxlength='64' "
         "placeholder='Password (empty: open network)'>"
         "<button type='submit'>Join</button></form>"
         "<p><a href='/wifi?scan=1'>Scan again</a></p>";
    if (!ap_mode()) {
        bool keep;
        {
            std::lock_guard<std::mutex> g(lock);
            keep = keep_ap_;
        }
        b += std::string("<form method='post' action='/wifi'>"
                         "<input type='hidden' name='keep' value='")
             + (keep ? "0" : "1") + "'><p><button type='submit' "
             "style='background:#546e7a'>"
             + (keep ? "Close this access point after joining"
                     : "Keep this access point open")
             + "</button><br><small>"
             + (keep ? "Now: kept open after joining (Mainsail at "
                       "http://192.168.4.1/ on it too)"
                     : "Now: closed a minute after joining")
             + "</small></p></form>";
    }
    if (!ap_mode())
        b += "<form method='post' action='/wifi'>"
             "<input type='hidden' name='mode' value='ap'>"
             "<p><button type='submit' style='background:#00897b'>"
             "Use as access point</button><br><small>The board becomes its "
             "own WiFi network (" + html_escape(ap_name()) + "); Mainsail at "
             "http://192.168.4.1/</small></p></form>";
    return send_page(req, b);
}

void
set_keep_ap(bool on)
{
    bool close;
    {
        std::lock_guard<std::mutex> g(lock);
        keep_ap_ = on;
        close = !on && ap_on_ && !ip_.empty() && !ap_mode_;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "keep_ap", on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "access point %s after joining", on ? "kept open" : "closed");
    if (close) { // joined: close in a minute, as after joining
        esp_timer_stop(close_timer);
        esp_timer_start_once(close_timer, AP_CLOSE_US);
    } else if (on) {
        open_ap();
    }
}

esp_err_t
post_page(httpd_req_t *req)
{
    if (req->content_len > 1024) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too long");
        return ESP_FAIL;
    }
    std::string body(req->content_len, '\0');
    size_t got = 0;
    while (got < body.size()) {
        int r = httpd_req_recv(req, &body[got], body.size() - got);
        if (r <= 0)
            return ESP_FAIL;
        got += r;
    }
    std::string keep = form_value(body, "keep");
    if (keep == "0" || keep == "1") {
        set_keep_ap(keep == "1");
        return send_page(req, keep == "1"
                                  ? "<p>This access point now stays open "
                                    "after joining: Mainsail at "
                                    "http://192.168.4.1/ on it too.</p>"
                                    "<p><a href='/wifi'>Back</a></p>"
                                  : "<p>This access point closes a minute "
                                    "after joining.</p>"
                                    "<p><a href='/wifi'>Back</a></p>");
    }
    if (form_value(body, "mode") == "ap") {
        set_ap_mode(true);
        return send_page(req, "<p>Access point mode: join <b>"
                                  + html_escape(ap_name()) + "</b> (password "
                                  "on the board's screen), then open "
                                  "http://192.168.4.1/</p>");
    }
    std::string ssid = form_value(body, "other");
    if (ssid.empty())
        ssid = form_value(body, "ssid");
    std::string pw = form_value(body, "password");
    if (ssid.empty() || ssid.size() > 32 || pw.size() > 64
        || (!pw.empty() && pw.size() < 8))
        return send_page(req, "<p>Check the network name and the password "
                              "(8 to 64 characters, or empty).</p>"
                              "<p><a href='/wifi'>Back</a></p>");
    join(ssid, pw);
    return send_page(
        req, "<p>Saved. Joining <b>" + html_escape(ssid)
                 + "</b>...</p><p>This access point closes a minute after "
                   "the board has joined (unless kept open). The board's address is then on "
                   "its screen (System tab) and in your router's list "
                   "(host name " CONFIG_PLOTTER_HOSTNAME ").</p>"
                   "<p><a href='/wifi'>Status</a></p>");
}

} // namespace

// The scan at start-up: only for the saved network (probe requests with
// its name, so a hidden network answers too), on every channel
void
boot_scan()
{
    static char name[33];
    {
        std::lock_guard<std::mutex> g(lock);
        snprintf(name, sizeof(name), "%s", ssid_.c_str());
    }
    wifi_scan_config_t sc = {};
    sc.ssid = (uint8_t *)name;
    sc.show_hidden = true;
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    sc.scan_time.active.min = 50;
    sc.scan_time.active.max = 200;
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) {
        // Join as before
        ESP_LOGW(TAG, "start-up scan failed to start");
        {
            std::lock_guard<std::mutex> g(lock);
            boot_scan_ = scanning_ = false;
        }
        retry(nullptr);
    }
}

void
start()
{
    setenv("TZ", CONFIG_PLOTTER_TIMEZONE, 1);
    tzset();
    events = xEventGroupCreate();
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(sta, CONFIG_PLOTTER_HOSTNAME);
    ap_netif = esp_netif_create_default_wifi_ap();
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&ic);
    esp_wifi_set_storage(WIFI_STORAGE_RAM); // our own NVS keys instead
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event,
                               nullptr);
    esp_timer_create_args_t ta = {};
    ta.callback = retry;
    ta.name = "wifi_retry";
    esp_timer_create(&ta, &retry_timer);
    ta.callback = close_ap;
    ta.name = "wifi_ap_close";
    esp_timer_create(&ta, &close_timer);
    ta.callback = join_now;
    ta.name = "wifi_join";
    esp_timer_create(&ta, &join_timer);
    ta.callback = ap_after_start;
    ta.name = "wifi_ap_after";
    esp_timer_create(&ta, &ap_timer);
    xTaskCreate(dns_task, "dns", 3072, nullptr, 2, nullptr);

    if (!load(&ssid_, &pass_)) {
        ssid_ = CONFIG_PLOTTER_WIFI_SSID;
        pass_ = CONFIG_PLOTTER_WIFI_PASSWORD;
    }
    load_ap();
    // Look for the saved network before joining it (boot_scan): no
    // tries to join until that scan is done
    bool look = !ap_mode_ && !ssid_.empty();
    {
        std::lock_guard<std::mutex> g(lock);
        boot_scan_ = scanning_ = look;
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    apply_sta_config();
    // Keep latency low for the WebSocket (no modem sleep)
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_start();
    if (ap_mode_ || ssid_.empty()) {
        // Access point mode, or no network saved: the access point now
        ESP_LOGW(TAG, "%s", ap_mode_ ? "access point mode" : "no network saved");
        open_ap();
        scan_start(); // ready for the setup page
        return;
    }
    if (keep_ap_) {
        ESP_LOGW(TAG, "access point kept open");
        open_ap();
    } else {
        esp_timer_start_once(ap_timer, AP_AFTER_US);
    }
    boot_scan();
}

bool
wait(int wait_ms)
{
    if (!events)
        return false;
    {
        std::lock_guard<std::mutex> g(lock);
        if (ap_only() || ssid_.empty())
            return false; // nothing to join
    }
    return xEventGroupWaitBits(events, 1, pdFALSE, pdTRUE,
                               pdMS_TO_TICKS(wait_ms)) & 1;
}

bool
joining()
{
    std::lock_guard<std::mutex> g(lock);
    return events && !ap_only() && !ssid_.empty() && ip_.empty();
}

void
forget()
{
    if (!events)
        return;
    save("", "");
    save_mode(false);
    {
        std::lock_guard<std::mutex> g(lock);
        ssid_.clear();
        pass_.clear();
        fails_ = 0;
        ap_mode_ = false;
        away_ = false;
        chan_ = 0;
    }
    save_chan(0);
    ESP_LOGW(TAG, "saved network forgotten");
    for (auto t : {retry_timer, close_timer, join_timer, ap_timer})
        esp_timer_stop(t);
    esp_wifi_disconnect();
    apply_sta_config();
    open_ap();
    scan_start();
}

namespace {
// Text in a WIFI: QR code: \ ; , : " escaped
std::string
qr_escape(const std::string &s)
{
    std::string o;
    for (char c : s) {
        if (strchr("\\;,:\"", c))
            o += '\\';
        o += c;
    }
    return o;
}
} // namespace

bool
qr(kl::WifiQr *q)
{
    if (!events)
        return false;
    std::string name, pass, ip, ssid;
    bool ap_on, apm;
    {
        std::lock_guard<std::mutex> g(lock);
        name = ap_name_;
        pass = ap_pass_;
        ip = ip_;
        ssid = ssid_;
        ap_on = ap_on_;
        apm = ap_only();
    }
    // Phones on the access point: past step 1
    int clients = 0;
    wifi_sta_list_t l;
    if (ap_on && esp_wifi_ap_get_sta_list(&l) == ESP_OK)
        clients = l.num;
    std::string join = "WIFI:T:WPA;S:" + qr_escape(name) + ";P:"
                       + qr_escape(pass) + ";;";
    std::string ap_url = std::string("http://") + AP_IP + "/";
    *q = kl::WifiQr();
    if (!ip.empty()) {
        q->title = "Mainsail";
        q->text = "http://" + ip + "/";
        q->lines = {q->text, "WiFi: " + ssid};
    } else if (apm) {
        if (!clients) {
            q->title = "Join WiFi";
            q->text = join;
            q->lines = {name, "Password: " + pass, "Mainsail: " + ap_url};
        } else {
            q->title = "Mainsail";
            q->text = ap_url;
            q->lines = {ap_url, "WiFi: " + name};
        }
    } else if (ap_on) {
        q->setup = true;
        if (!clients) {
            q->title = "1/2 Join WiFi";
            q->text = join;
            q->lines = {"Scan with the phone's camera", name,
                        "Password: " + pass};
        } else {
            q->title = "2/2 Setup page";
            q->text = ap_url + "wifi";
            q->lines = {"Choose your WiFi on the page that opens (or scan "
                        "this code)",
                        q->text};
        }
    } else {
        q->title = "Connecting";
        q->lines = {"WiFi: " + ssid};
    }
    return true;
}

std::string
ap_name()
{
    std::lock_guard<std::mutex> g(lock);
    return ap_name_;
}

std::string
ip()
{
    std::lock_guard<std::mutex> g(lock);
    return ip_;
}

std::string
status()
{
    std::lock_guard<std::mutex> g(lock);
    std::string s;
    if (ap_mode_)
        return "AP " + ap_name_ + " / pass " + ap_pass_
               + "\nMainsail: http://192.168.4.1/";
    if (away_)
        return "AP " + ap_name_ + " / pass " + ap_pass_ + " (" + ssid_
               + " not found)\nMainsail: http://192.168.4.1/";
    if (!ip_.empty())
        s = "Connected: " + ssid_ + " (" + ip_ + ")";
    else if (ssid_.empty())
        s = "No network set";
    else
        s = "Connecting: " + ssid_ + (fails_ ? " (failed, retrying)" : "");
    if (ap_on_)
        s += (ip_.empty() ? "\nSetup AP " : "\nAP ") + ap_name_ + " / pass "
             + ap_pass_;
    return s;
}

std::vector<std::string>
short_status()
{
    std::lock_guard<std::mutex> g(lock);
    if (ap_only() || (ip_.empty() && ap_on_))
        return {ap_name_, "pw " + ap_pass_};
    if (!ip_.empty())
        return {ip_, ssid_};
    if (ssid_.empty())
        return {"No network", ""};
    return {"Connecting", ssid_};
}

void
scan_start()
{
    {
        std::lock_guard<std::mutex> g(lock);
        if (scanning_)
            return;
        scanning_ = true;
        scan_done_ = false;
    }
    // A scan fails while the station is connecting: stop trying first
    esp_timer_stop(retry_timer);
    bool joined = !ip().empty();
    if (!joined)
        esp_wifi_disconnect();
    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) {
        ESP_LOGW(TAG, "scan failed to start");
        std::lock_guard<std::mutex> g(lock);
        scanning_ = false;
        scan_done_ = true;
    }
}

bool
scan_results(std::vector<kl::WifiNetwork> *out)
{
    std::lock_guard<std::mutex> g(lock);
    if (scanning_ || !scan_done_)
        return false;
    *out = nets_;
    return true;
}

void
join(const std::string &ssid, const std::string &password)
{
    save(ssid, password);
    save_mode(false);
    {
        std::lock_guard<std::mutex> g(lock);
        ssid_ = ssid;
        pass_ = password;
        fails_ = 0;
        ap_mode_ = false; // the access point closes once joined
        away_ = false;
        chan_ = 0;        // another network: look on every channel
    }
    save_chan(0);
    ESP_LOGW(TAG, "joining %s", ssid.c_str());
    // Shortly, so that the setup page's answer goes out first (joining
    // may move the radio to another channel)
    esp_timer_stop(retry_timer);
    esp_timer_stop(join_timer);
    esp_timer_start_once(join_timer, 1000000);
}

void
set_ap_mode(bool on)
{
    save_mode(on);
    {
        std::lock_guard<std::mutex> g(lock);
        if (ap_only() == on && ap_mode_ == on)
            return;
        ap_mode_ = on;
        away_ = false; // off: join the saved network now
        fails_ = 0;
    }
    ESP_LOGW(TAG, "%s", on ? "access point mode" : "joining the network");
    esp_timer_stop(retry_timer);
    if (on) {
        esp_wifi_disconnect();
        open_ap();
    } else {
        // The access point stays until joined (close_timer)
        retry(nullptr);
    }
}

bool
ap_mode()
{
    std::lock_guard<std::mutex> g(lock);
    return ap_only();
}

std::string
host()
{
    std::lock_guard<std::mutex> g(lock);
    if (!ip_.empty())
        return ip_;
    return ap_on_ ? "192.168.4.1" : "";
}

bool
http_hook(httpd_req_t *req, esp_err_t *ret)
{
    const char *uri = req->uri;
    // Captive portal: on the setup access point, a request for another
    // host (the phone's internet check, see dns_task) goes to the setup page
    if (captive() && from_ap(req)) {
        char host[64] = "";
        esp_err_t e = httpd_req_get_hdr_value_str(req, "Host", host,
                                                  sizeof(host));
        char *colon = strchr(host, ':');
        if (colon)
            *colon = 0;
        if ((e == ESP_OK && strcmp(host, AP_IP) != 0)
            || e == ESP_ERR_HTTPD_RESULT_TRUNC) {
            httpd_resp_set_status(req, "302 Found");
            httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/wifi");
            *ret = httpd_resp_send(req, nullptr, 0);
            return true;
        }
    }
    bool wifi_page = strncmp(uri, "/wifi", 5) == 0
                     && (uri[5] == 0 || uri[5] == '?');
    if (!wifi_page) {
        // Not joined: the setup page instead of Mainsail
        bool root = strcmp(uri, "/") == 0 || strcmp(uri, "/index.html") == 0;
        if (!(root && req->method == HTTP_GET && ip().empty() && !ap_mode()))
            return false;
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/wifi");
        *ret = httpd_resp_send(req, nullptr, 0);
        return true;
    }
    if (req->method == HTTP_POST) {
        *ret = post_page(req);
        return true;
    }
    if (req->method != HTTP_GET)
        return false;
    if (strstr(uri, "scan=1")) {
        scan_start();
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/wifi");
        *ret = httpd_resp_send(req, nullptr, 0);
        return true;
    }
    *ret = get_page(req);
    return true;
}

} // namespace wifi
#endif // CONFIG_PLOTTER_NETWORK
