// RemoteBackend: files on the card of this board and file operations on the
// plotter (see remote_backend.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "plotter_remote/remote_backend.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>

#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

const char *TAG = "remote_files";
const size_t CHUNK = 4096;
const int MAX_DEPTH = 3; // card folders listed this deep

bool
is_gcode(const std::string &name)
{
    size_t dot = name.rfind('.');
    if (dot == std::string::npos)
        return false;
    std::string ext = name.substr(dot + 1);
    for (auto &c : ext)
        c = (char)tolower((unsigned char)c);
    return ext == "gcode" || ext == "gco" || ext == "g" || ext == "nc";
}

std::string
base_name(const std::string &path)
{
    size_t s = path.rfind('/');
    return s == std::string::npos ? path : path.substr(s + 1);
}

// Percent-encoding of a URL path (keeps / and the unreserved characters)
std::string
url_path(const std::string &s)
{
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || strchr("-._~/", c)) {
            o += (char)c;
        } else {
            char b[4];
            snprintf(b, sizeof(b), "%%%02X", c);
            o += b;
        }
    }
    return o;
}

} // namespace

void
RemoteBackend::set_local_files(const char *mount, const char *label)
{
    local_mount_ = mount;
    local_label_ = label;
}

// "microSD/a/b.gcode": true, rel "a/b.gcode"
bool
RemoteBackend::local_path(const std::string &path, std::string *rel)
{
    if (local_label_.empty()
        || path.compare(0, local_label_.size() + 1, local_label_ + "/") != 0)
        return false;
    if (rel)
        *rel = path.substr(local_label_.size() + 1);
    return true;
}

void
RemoteBackend::list_local(const std::string &rel, int depth,
                          std::vector<std::pair<std::string, size_t>> *out)
{
    std::string dir = local_mount_ + (rel.empty() ? "" : "/" + rel);
    DIR *d = opendir(dir.c_str());
    if (!d)
        return;
    while (struct dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n.empty() || n[0] == '.')
            continue;
        std::string r = rel.empty() ? n : rel + "/" + n;
        struct stat st;
        if (stat((local_mount_ + "/" + r).c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < MAX_DEPTH && n != "System Volume Information")
                list_local(r, depth + 1, out);
        } else if (is_gcode(n)) {
            out->push_back({local_label_ + "/" + r, (size_t)st.st_size});
        }
    }
    closedir(d);
}

void
RemoteBackend::notice(const std::string &msg)
{
    ESP_LOGI(TAG, "%s", msg.c_str());
    std::lock_guard<std::mutex> g(lock_);
    notice_ = msg;
}

void
RemoteBackend::files_changed()
{
    std::lock_guard<std::mutex> g(lock_);
    files_seq_++;
}

std::string
RemoteBackend::take_notice()
{
    std::lock_guard<std::mutex> g(lock_);
    std::string n;
    n.swap(notice_);
    return n;
}

std::string
RemoteBackend::file_job()
{
    std::lock_guard<std::mutex> g(lock_);
    return job_busy_ ? job_text_ : "";
}

uint32_t
RemoteBackend::files_seq()
{
    std::lock_guard<std::mutex> g(lock_);
    return files_seq_;
}

/****************************************************************
 * Menu actions
 ****************************************************************/

void
RemoteBackend::start_print(const std::string &path)
{
    std::string rel;
    if (!local_path(path, &rel)) {
        run_gcode("SDCARD_PRINT_FILE FILENAME=" + path);
        return;
    }
    kl::PrinterSnapshot s = snapshot();
    if (s.print.state == "printing" || s.print.state == "paused") {
        set_error("The plotter is printing");
        return;
    }
    Job j;
    j.upload = true;
    j.print = true;
    j.path = rel;
    start_job(j);
}

bool
RemoteBackend::can_delete(const std::string &path)
{
    if (local_path(path))
        return true;
    std::lock_guard<std::mutex> g(lock_);
    return connected_;
}

void
RemoteBackend::delete_file(const std::string &path)
{
    std::string rel;
    if (local_path(path, &rel)) {
        std::string full = local_mount_ + "/" + rel;
        if (unlink(full.c_str()) == 0) {
            notice("Deleted " + path);
            files_changed();
        } else {
            set_error("Cannot delete " + path);
        }
        return;
    }
    cJSON *params = cJSON_CreateObject();
    cJSON_AddStringToObject(params, "path", ("gcodes/" + path).c_str());
    if (call("server.files.delete_file", params, K_DELETE) < 0)
        set_error("Not connected to the plotter");
}

std::string
RemoteBackend::copy_label(const std::string &path)
{
    if (local_label_.empty())
        return "";
    return local_path(path) ? "To plotter" : "To " + local_label_;
}

void
RemoteBackend::copy_file(const std::string &path)
{
    Job j;
    std::string rel;
    if (local_path(path, &rel)) {
        j.upload = true;
        j.path = rel;
    } else {
        j.upload = false;
        j.path = path;
    }
    start_job(j);
}

// A file of the same name where the copy (or the upload of a print) goes
std::string
RemoteBackend::replaces(const std::string &path, bool print)
{
    std::string rel;
    bool local = local_path(path, &rel);
    if (print && !local)
        return ""; // printed where it is
    std::string name = base_name(path);
    if (local) {
        std::lock_guard<std::mutex> g(lock_);
        for (const auto &f : files_)
            if (f.first == name)
                return name + " on the plotter";
        return "";
    }
    if (local_label_.empty())
        return "";
    struct stat st;
    if (stat((local_mount_ + "/" + name).c_str(), &st) != 0)
        return "";
    return name + " on " + local_label_;
}

/****************************************************************
 * Uploads and downloads (a task of their own)
 ****************************************************************/

bool
RemoteBackend::start_job(const Job &j)
{
    {
        std::lock_guard<std::mutex> g(lock_);
        if (job_busy_) {
            notice_ = "Busy: " + job_text_;
            return false;
        }
        job_busy_ = true;
        job_ = j;
        job_text_ = (j.upload ? "Sending " : "Copying ") + base_name(j.path);
    }
    if (xTaskCreate(job_entry, "file_job", 6144, this, 3, nullptr) != pdPASS) {
        std::lock_guard<std::mutex> g(lock_);
        job_busy_ = false;
        return false;
    }
    return true;
}

void
RemoteBackend::job_entry(void *arg)
{
    auto *self = (RemoteBackend *)arg;
    Job j;
    {
        std::lock_guard<std::mutex> g(self->lock_);
        j = self->job_;
    }
    std::string err;
    bool ok = j.upload ? self->upload(j, &err) : self->download(j, &err);
    std::string name = base_name(j.path);
    if (ok) {
        if (j.upload && j.print)
            self->notice("Printing " + name);
        else if (j.upload)
            self->notice("Copied " + name + " to the plotter");
        else
            self->notice("Copied " + name + " to " + self->local_label_);
    } else {
        self->set_error(err);
    }
    {
        std::lock_guard<std::mutex> g(self->lock_);
        self->job_busy_ = false;
        self->files_seq_++;
    }
    vTaskDelete(nullptr);
}

void
RemoteBackend::job_progress(const std::string &verb, const std::string &name,
                            size_t done, size_t total)
{
    char pc[16] = "";
    if (total)
        snprintf(pc, sizeof(pc), " %u%%", (unsigned)(done * 100 / total));
    std::lock_guard<std::mutex> g(lock_);
    job_text_ = verb + " " + name + pc;
}

// Card file -> the top of the plotter's files (multipart/form-data, as Mainsail
// uploads); print=true starts the print when it is there
bool
RemoteBackend::upload(const Job &j, std::string *err)
{
    std::string full = local_mount_ + "/" + j.path;
    std::string name = base_name(j.path);
    FILE *f = fopen(full.c_str(), "rb");
    if (!f) {
        *err = "Cannot open " + name;
        return false;
    }
    struct stat st;
    fstat(fileno(f), &st);
    size_t size = st.st_size;

    char bnd[40];
    snprintf(bnd, sizeof(bnd), "----plotterremote%08lx",
             (unsigned long)esp_random());
    auto field = [&](const char *k, const std::string &v) {
        return std::string("--") + bnd
               + "\r\nContent-Disposition: form-data; name=\"" + k
               + "\"\r\n\r\n" + v + "\r\n";
    };
    std::string pre = field("root", "gcodes")
                      + field("print", j.print ? "true" : "false")
                      + "--" + bnd
                      + "\r\nContent-Disposition: form-data; name=\"file\"; "
                        "filename=\"" + name + "\"\r\n"
                        "Content-Type: application/octet-stream\r\n\r\n";
    std::string post = std::string("\r\n--") + bnd + "--\r\n";

    std::string url = "http://" + host() + "/server/files/upload";
    esp_http_client_config_t c = {};
    c.url = url.c_str();
    c.method = HTTP_METHOD_POST;
    c.timeout_ms = 30000;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    std::string ct = std::string("multipart/form-data; boundary=") + bnd;
    esp_http_client_set_header(h, "Content-Type", ct.c_str());
    bool ok = esp_http_client_open(h, pre.size() + size + post.size()) == ESP_OK;
    if (ok)
        ok = esp_http_client_write(h, pre.data(), pre.size()) == (int)pre.size();
    std::unique_ptr<char[]> buf(new char[CHUNK]);
    size_t sent = 0;
    while (ok && sent < size) {
        size_t n = fread(buf.get(), 1, CHUNK, f);
        if (n == 0) {
            ok = false;
            break;
        }
        ok = esp_http_client_write(h, buf.get(), n) == (int)n;
        sent += n;
        job_progress("Sending", name, sent, size);
    }
    fclose(f);
    if (ok)
        ok = esp_http_client_write(h, post.data(), post.size()) == (int)post.size();
    int status = 0;
    if (ok) {
        esp_http_client_fetch_headers(h);
        status = esp_http_client_get_status_code(h);
        int n = esp_http_client_read(h, buf.get(), CHUNK - 1);
        buf[n > 0 ? n : 0] = 0;
        if (status != 201 && status != 200) {
            cJSON *r = cJSON_Parse(buf.get());
            const cJSON *e = cJSON_GetObjectItemCaseSensitive(r, "error");
            const cJSON *m = cJSON_GetObjectItemCaseSensitive(e, "message");
            *err = "Upload failed: "
                   + (cJSON_IsString(m) ? std::string(m->valuestring)
                                        : "HTTP " + std::to_string(status));
            cJSON_Delete(r);
            ok = false;
        }
    } else {
        *err = "Upload failed: no connection to the plotter";
    }
    esp_http_client_cleanup(h);
    ESP_LOGI(TAG, "upload %s: %u bytes, HTTP %d", name.c_str(),
             (unsigned)size, status);
    return ok;
}

// Plotter file -> the top of the card (a file of the same name replaced)
bool
RemoteBackend::download(const Job &j, std::string *err)
{
    std::string name = base_name(j.path);
    std::string url = "http://" + host() + "/server/files/gcodes/"
                      + url_path(j.path);
    std::string full = local_mount_ + "/" + name;
    std::string tmp = local_mount_ + "/.download.part";
    esp_http_client_config_t c = {};
    c.url = url.c_str();
    c.timeout_ms = 30000;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    bool ok = esp_http_client_open(h, 0) == ESP_OK;
    int64_t total = ok ? esp_http_client_fetch_headers(h) : -1;
    int status = ok ? esp_http_client_get_status_code(h) : 0;
    if (!ok || status != 200) {
        *err = ok ? "Copy failed: HTTP " + std::to_string(status)
                  : "Copy failed: no connection to the plotter";
        esp_http_client_cleanup(h);
        return false;
    }
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) {
        *err = "Cannot write to " + local_label_;
        esp_http_client_cleanup(h);
        return false;
    }
    std::unique_ptr<char[]> buf(new char[CHUNK]);
    size_t got = 0;
    for (;;) {
        int n = esp_http_client_read(h, buf.get(), CHUNK);
        if (n < 0) {
            ok = false;
            break;
        }
        if (n == 0)
            break;
        if (fwrite(buf.get(), 1, n, f) != (size_t)n) {
            ok = false;
            break;
        }
        got += n;
        job_progress("Copying", name, got, total > 0 ? (size_t)total : 0);
    }
    ok = fclose(f) == 0 && ok;
    if (ok && total > 0 && got != (size_t)total)
        ok = false;
    esp_http_client_cleanup(h);
    if (ok) {
        unlink(full.c_str());
        ok = rename(tmp.c_str(), full.c_str()) == 0;
    }
    if (!ok) {
        unlink(tmp.c_str());
        *err = "Copy of " + name + " failed";
    }
    ESP_LOGI(TAG, "download %s: %u bytes", name.c_str(), (unsigned)got);
    return ok;
}
