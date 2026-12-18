// UiBackend on the plotter's Moonraker API (see remote_backend.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "plotter_remote/remote_backend.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "plotter_remote/remote_wifi.hpp"

namespace {

const char *TAG = "remote";

std::string
str_of(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

bool
num_of(const cJSON *o, const char *key, double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v))
        return false;
    *out = v->valuedouble;
    return true;
}

// [x, y, z, ...] into out[3]
void
vec_of(const cJSON *o, const char *key, double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsArray(v))
        return;
    for (int i = 0; i < 3; i++) {
        const cJSON *e = cJSON_GetArrayItem(v, i);
        if (cJSON_IsNumber(e))
            out[i] = e->valuedouble;
    }
}

// Message being assembled from WebSocket frames
std::string rx_buf;

void
ws_event(void *arg, esp_event_base_t, int32_t id, void *data)
{
    auto *self = (RemoteBackend *)arg;
    auto *d = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        self->on_open();
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
        self->on_close();
        break;
    case WEBSOCKET_EVENT_DATA:
        if (d->op_code != 0x1 && d->op_code != 0x0)
            break;
        // A frame larger than the client's buffer comes in parts
        if (d->payload_offset == 0)
            rx_buf.clear();
        rx_buf.append(d->data_ptr, d->data_len);
        if (d->payload_offset + d->data_len >= d->payload_len && d->fin) {
            self->on_text(rx_buf.data(), (int)rx_buf.size());
            rx_buf.clear();
            rx_buf.shrink_to_fit();
        }
        break;
    default:
        break;
    }
}

} // namespace

void
RemoteBackend::start()
{
    set_offline("Joining " + rwifi::ssid() + "...");
    xTaskCreatePinnedToCore(task_entry, "remote", 6144, this, 3, nullptr, 1);
}

void
RemoteBackend::task_entry(void *arg)
{
    ((RemoteBackend *)arg)->task();
}

std::string
RemoteBackend::host()
{
    std::string h = CONFIG_REMOTE_HOST;
    return h.empty() ? rwifi::gateway() : h;
}

void
RemoteBackend::task()
{
    std::string shown;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        std::string msg;
        if (!rwifi::connected()) {
            msg = "Joining " + rwifi::ssid() + "...";
        } else {
            std::string h = host();
            char url[96];
            snprintf(url, sizeof(url), "ws://%s:%d/websocket", h.c_str(),
                     CONFIG_REMOTE_PORT);
            if (!client_ || url_ != url) {
                if (client_) {
                    esp_websocket_client_stop(
                        (esp_websocket_client_handle_t)client_);
                    esp_websocket_client_destroy(
                        (esp_websocket_client_handle_t)client_);
                    client_ = nullptr;
                }
                url_ = url;
                ESP_LOGI(TAG, "connecting to %s", url);
                esp_websocket_client_config_t c = {};
                c.uri = url_.c_str();
                c.buffer_size = 4096;
                c.task_stack = 8192;
                c.reconnect_timeout_ms = 2000;
                c.network_timeout_ms = 5000;
                // A dead link (plotter off, out of range) is seen in seconds
                c.ping_interval_sec = 5;
                c.pingpong_timeout_sec = 12;
                auto cl = esp_websocket_client_init(&c);
                esp_websocket_register_events(cl, WEBSOCKET_EVENT_ANY,
                                              ws_event, this);
                esp_websocket_client_start(cl);
                client_ = cl;
            }
            msg = "Connecting to the plotter (" + h + ")...";
        }
        bool online;
        {
            std::lock_guard<std::mutex> g(lock_);
            online = connected_;
        }
        if (!online && msg != shown) {
            set_offline(msg);
            shown = msg;
        } else if (online) {
            shown.clear();
        }
    }
}

int
RemoteBackend::call(const char *method, cJSON *params, Kind kind)
{
    int id;
    {
        std::lock_guard<std::mutex> g(lock_);
        if (!connected_ || !client_) {
            cJSON_Delete(params);
            return -1;
        }
        id = next_id_++;
        pending_[id].kind = kind;
        if (kind == K_GCODE)
            gcode_running_++;
    }
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "jsonrpc", "2.0");
    cJSON_AddStringToObject(req, "method", method);
    if (params)
        cJSON_AddItemToObject(req, "params", params);
    cJSON_AddNumberToObject(req, "id", id);
    char *s = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    // Not under lock_: the client task takes it in on_text
    int n = esp_websocket_client_send_text(
        (esp_websocket_client_handle_t)client_, s, strlen(s),
        pdMS_TO_TICKS(2000));
    cJSON_free(s);
    if (n < 0) {
        std::lock_guard<std::mutex> g(lock_);
        pending_.erase(id);
        if (kind == K_GCODE && gcode_running_ > 0)
            gcode_running_--;
        return -1;
    }
    return id;
}

void
RemoteBackend::on_open()
{
    ESP_LOGI(TAG, "connected");
    {
        std::lock_guard<std::mutex> g(lock_);
        connected_ = true;
        pending_.clear();
        gcode_running_ = 0;
    }
    // Object names first (macros, the pen pin), then the subscription
    call("printer.objects.list", nullptr, K_LIST);
}

void
RemoteBackend::on_close()
{
    std::lock_guard<std::mutex> g(lock_);
    if (connected_)
        ESP_LOGI(TAG, "disconnected");
    connected_ = false;
    for (auto &kv : pending_)
        kv.second.done = true; // callers waiting give up
    pending_.clear();
    gcode_running_ = 0;
    cv_.notify_all();
    snap_.ready = false;
    snap_.busy = false;
    snap_.queued = 0;
    snap_.state_message = "Connecting to the plotter...";
    snap_.seq++;
}

void
RemoteBackend::subscribe(const std::vector<std::string> &objects)
{
    cJSON *objs = cJSON_CreateObject();
    auto fields = [&](const char *name, std::vector<const char *> f) {
        cJSON *a = cJSON_CreateArray();
        for (const char *x : f)
            cJSON_AddItemToArray(a, cJSON_CreateString(x));
        cJSON_AddItemToObject(objs, name, a);
    };
    fields("webhooks", {"state", "state_message"});
    fields("print_stats", {"filename", "state", "message", "total_duration",
                           "print_duration"});
    fields("virtual_sdcard", {"progress", "is_active"});
    fields("motion_report", {"live_position", "live_velocity"});
    fields("gcode_move", {"gcode_position", "speed_factor"});
    fields("toolhead", {"homed_axes", "axis_minimum", "axis_maximum"});
    for (const auto &o : objects)
        fields(o.c_str(), {"value"});
    cJSON *params = cJSON_CreateObject();
    cJSON_AddItemToObject(params, "objects", objs);
    call("printer.objects.subscribe", params, K_SUBSCRIBE);
}

void
RemoteBackend::apply_status(const cJSON *st)
{
    if (!cJSON_IsObject(st))
        return;
    std::lock_guard<std::mutex> g(lock_);
    kl::PrinterSnapshot &s = snap_;
    const cJSON *o;
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "webhooks"))) {
        if (cJSON_GetObjectItemCaseSensitive(o, "state"))
            s.ready = str_of(o, "state") == "ready";
        if (cJSON_GetObjectItemCaseSensitive(o, "state_message"))
            s.state_message = str_of(o, "state_message");
    }
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "print_stats"))) {
        if (cJSON_GetObjectItemCaseSensitive(o, "filename"))
            s.print.filename = str_of(o, "filename");
        if (cJSON_GetObjectItemCaseSensitive(o, "state"))
            s.print.state = str_of(o, "state");
        if (cJSON_GetObjectItemCaseSensitive(o, "message"))
            s.print.message = str_of(o, "message");
        num_of(o, "total_duration", &s.print.total_duration);
        num_of(o, "print_duration", &s.print.print_duration);
    }
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "virtual_sdcard"))) {
        num_of(o, "progress", &s.progress);
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "is_active");
        if (cJSON_IsBool(a))
            s.sd_active = cJSON_IsTrue(a);
    }
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "motion_report"))) {
        vec_of(o, "live_position", s.live_pos);
        num_of(o, "live_velocity", &s.live_velocity);
    }
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "gcode_move"))) {
        vec_of(o, "gcode_position", s.gcode_pos);
        double f;
        if (num_of(o, "speed_factor", &f))
            s.speed_factor = f * 100.;
    }
    if ((o = cJSON_GetObjectItemCaseSensitive(st, "toolhead"))) {
        if (cJSON_GetObjectItemCaseSensitive(o, "homed_axes"))
            s.homed_axes = str_of(o, "homed_axes");
        vec_of(o, "axis_minimum", s.axis_min);
        vec_of(o, "axis_maximum", s.axis_max);
    }
    if (!pen_object_.empty()
        && (o = cJSON_GetObjectItemCaseSensitive(st, pen_object_.c_str())))
        num_of(o, "value", &s.pen_value);
    s.seq++;
}

void
RemoteBackend::set_error(const std::string &msg)
{
    std::lock_guard<std::mutex> g(lock_);
    // The same error comes twice: as a "!! " response and as the answer
    // to the G-code call
    static int64_t last_us;
    int64_t now = esp_timer_get_time();
    if (msg == snap_.last_error && now - last_us < 3000000)
        return;
    last_us = now;
    snap_.last_error = msg;
    snap_.error_seq++;
    snap_.seq++;
}

void
RemoteBackend::set_offline(const std::string &msg)
{
    std::lock_guard<std::mutex> g(lock_);
    snap_.ready = false;
    snap_.state_message = msg;
    snap_.seq++;
}

void
RemoteBackend::on_text(const char *data, int len)
{
    cJSON *m = cJSON_ParseWithLength(data, len);
    if (!m)
        return;
    std::string method = str_of(m, "method");
    const cJSON *params = cJSON_GetObjectItemCaseSensitive(m, "params");
    if (method == "notify_status_update") {
        apply_status(cJSON_GetArrayItem(params, 0));
    } else if (method == "notify_gcode_response") {
        const cJSON *l = cJSON_GetArrayItem(params, 0);
        if (cJSON_IsString(l) && strncmp(l->valuestring, "!! ", 3) == 0)
            set_error(l->valuestring + 3);
    } else if (method.empty()) {
        const cJSON *idv = cJSON_GetObjectItemCaseSensitive(m, "id");
        int id = cJSON_IsNumber(idv) ? idv->valueint : -1;
        cJSON *result = cJSON_GetObjectItemCaseSensitive(m, "result");
        const cJSON *err = cJSON_GetObjectItemCaseSensitive(m, "error");
        Kind kind = K_NONE;
        {
            std::lock_guard<std::mutex> g(lock_);
            auto it = pending_.find(id);
            if (it != pending_.end()) {
                kind = it->second.kind;
                if (kind == K_FILES) {
                    // The waiting caller takes the result
                    it->second.result =
                        result ? cJSON_DetachItemViaPointer(m, result)
                               : nullptr;
                    it->second.done = true;
                    cv_.notify_all();
                } else {
                    pending_.erase(it);
                }
                if (kind == K_GCODE) {
                    if (gcode_running_ > 0)
                        gcode_running_--;
                    snap_.busy = gcode_running_ > 0;
                    snap_.queued = gcode_running_ > 1 ? gcode_running_ - 1 : 0;
                    snap_.seq++;
                }
            }
        }
        if (err && kind != K_FILES) {
            std::string msg = str_of(err, "message");
            ESP_LOGW(TAG, "error: %s", msg.c_str());
            if ((kind == K_GCODE || kind == K_DELETE) && !msg.empty())
                set_error(msg);
        } else if (kind == K_DELETE) {
            const cJSON *item = cJSON_GetObjectItemCaseSensitive(result, "item");
            notice("Deleted " + str_of(item, "path"));
            files_changed();
        } else if (kind == K_LIST) {
            const cJSON *objs = cJSON_GetObjectItemCaseSensitive(result,
                                                                 "objects");
            std::vector<std::string> macros;
            std::string pen;
            const cJSON *o;
            cJSON_ArrayForEach(o, objs) {
                if (!cJSON_IsString(o))
                    continue;
                std::string n = o->valuestring;
                if (n.compare(0, 12, "gcode_macro ") == 0)
                    macros.push_back(n.substr(12));
                else if (pen.empty() && (n.compare(0, 11, "output_pin ") == 0
                                         || n.compare(0, 9, "pwm_tool ") == 0))
                    pen = n;
            }
            {
                std::lock_guard<std::mutex> g(lock_);
                macros_ = macros;
                pen_object_ = pen;
                snap_.pen_pin = pen.substr(pen.find(' ') + 1);
                if (pen.empty())
                    snap_.pen_pin.clear();
            }
            ESP_LOGI(TAG, "%u macros, pen %s", (unsigned)macros.size(),
                     pen.empty() ? "(none)" : pen.c_str());
            std::vector<std::string> extra;
            if (!pen.empty())
                extra.push_back(pen);
            subscribe(extra);
        } else if (kind == K_SUBSCRIBE) {
            apply_status(cJSON_GetObjectItemCaseSensitive(result, "status"));
        }
    }
    cJSON_Delete(m);
}

kl::PrinterSnapshot
RemoteBackend::snapshot()
{
    std::lock_guard<std::mutex> g(lock_);
    return snap_;
}

std::vector<std::pair<std::string, size_t>>
RemoteBackend::list_files()
{
    auto out = plotter_files();
    if (!local_label_.empty())
        list_local("", 0, &out);
    return out;
}

std::vector<std::pair<std::string, size_t>>
RemoteBackend::plotter_files()
{
    cJSON *params = cJSON_CreateObject();
    cJSON_AddStringToObject(params, "root", "gcodes");
    int id = call("server.files.list", params, K_FILES);
    std::unique_lock<std::mutex> g(lock_);
    if (id < 0)
        return files_;
    // The screen waits a moment for the list (the last one otherwise)
    cv_.wait_for(g, std::chrono::seconds(3), [&] {
        auto it = pending_.find(id);
        return it == pending_.end() || it->second.done;
    });
    auto it = pending_.find(id);
    if (it == pending_.end())
        return files_;
    cJSON *r = it->second.result;
    pending_.erase(it);
    if (r) {
        files_.clear();
        const cJSON *f;
        cJSON_ArrayForEach(f, r) {
            std::string p = str_of(f, "path");
            double size = 0.;
            num_of(f, "size", &size);
            if (!p.empty())
                files_.push_back({p, (size_t)size});
        }
        cJSON_Delete(r);
    }
    return files_;
}

void
RemoteBackend::run_gcode(const std::string &script)
{
    cJSON *params = cJSON_CreateObject();
    cJSON_AddStringToObject(params, "script", script.c_str());
    if (call("printer.gcode.script", params, K_GCODE) < 0) {
        set_error("Not connected to the plotter");
        return;
    }
    std::lock_guard<std::mutex> g(lock_);
    snap_.busy = true;
    snap_.queued = gcode_running_ > 1 ? gcode_running_ - 1 : 0;
    snap_.seq++;
}

std::vector<std::string>
RemoteBackend::list_macros()
{
    std::lock_guard<std::mutex> g(lock_);
    return macros_;
}

void
RemoteBackend::emergency_stop()
{
    if (call("printer.emergency_stop", nullptr, K_NONE) < 0)
        set_error("Not connected to the plotter");
}

void
RemoteBackend::restart()
{
    // The plotter resets its MCU and restarts; the WebSocket comes back
    if (call("printer.firmware_restart", nullptr, K_NONE) < 0)
        set_error("Not connected to the plotter");
}

std::vector<std::string>
RemoteBackend::system_info()
{
    std::vector<std::string> l;
    char buf[96];
    l.push_back(std::string("Pochitron2 Remote (") + board_ + ")");
    bool online;
    {
        std::lock_guard<std::mutex> g(lock_);
        online = connected_;
    }
    std::string h = host();
    snprintf(buf, sizeof(buf), "Plotter: %s (%s)",
             h.empty() ? "-" : h.c_str(), online ? "connected" : "offline");
    l.push_back(buf);
    if (rwifi::connected())
        snprintf(buf, sizeof(buf), "WiFi: %s, %s, %d dBm",
                 rwifi::ssid().c_str(), rwifi::ip().c_str(), rwifi::rssi());
    else
        snprintf(buf, sizeof(buf), "WiFi: joining %s", rwifi::ssid().c_str());
    l.push_back(buf);
    snprintf(buf, sizeof(buf), "RAM free %u KB (lowest %u KB)",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)
                        / 1024));
    l.push_back(buf);
    long t = (long)(esp_timer_get_time() / 1000000);
    snprintf(buf, sizeof(buf), "Up %ld:%02ld:%02ld", t / 3600, t / 60 % 60,
             t % 60);
    l.push_back(buf);
    return l;
}

std::string
RemoteBackend::wifi_status()
{
    return rwifi::status();
}

void
RemoteBackend::wifi_scan_start()
{
    rwifi::scan_start();
}

bool
RemoteBackend::wifi_scan_results(std::vector<kl::WifiNetwork> *out)
{
    return rwifi::scan_results(out);
}

void
RemoteBackend::wifi_connect(const std::string &ssid,
                            const std::string &password)
{
    rwifi::join(ssid, password);
}

void
RemoteBackend::wifi_forget()
{
    rwifi::forget();
}
