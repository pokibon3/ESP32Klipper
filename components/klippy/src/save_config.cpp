// SAVE_CONFIG: klippy/configfile.py ConfigAutoSave.  Modules record
// settings with config_set() / config_remove_section() (PID_CALIBRATE);
// SAVE_CONFIG writes them as the "#*# SAVE_CONFIG" block at the end of
// printer.cfg, comments out the same options in the regular part, keeps
// the old file as printer-YYYYMMDD_HHMMSS.cfg and restarts.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <ctime>

namespace kl {

void
Printer::set_config_store(std::shared_ptr<FileSystem> fs,
                          const std::string &name)
{
    config_fs_ = std::move(fs);
    config_name_ = name;
}

void
Printer::config_set(const std::string &section, const std::string &option,
                    const std::string &value)
{
    // ConfigAutoSave.set()
    AutoSaveSection *sec = nullptr;
    for (auto &s : autosave_)
        if (s.name == section)
            sec = &s;
    if (!sec) {
        autosave_.push_back({section, {}});
        sec = &autosave_.back();
    }
    std::string key = option;
    for (auto &c : key)
        c = (char)tolower((unsigned char)c);
    bool found = false;
    for (auto &kv : sec->options)
        if (kv.first == key) {
            kv.second = value;
            found = true;
        }
    if (!found)
        sec->options.emplace_back(key, value);
    if (!save_pending_.dict)
        save_pending_ = JValue::make_dict();
    JValue *p = save_pending_.dict->find(section);
    if (!p || !p->dict) {
        save_pending_.dict->set(section, JValue::make_dict());
        p = save_pending_.dict->find(section);
    }
    p->dict->set(option, JValue::str(value));
    save_config_pending_ = true;
}

void
Printer::config_remove_section(const std::string &section)
{
    // ConfigAutoSave.remove_section()
    if (!save_pending_.dict)
        save_pending_ = JValue::make_dict();
    for (auto it = autosave_.begin(); it != autosave_.end(); ++it)
        if (it->name == section) {
            autosave_.erase(it);
            save_pending_.dict->set(section, JValue::none());
            save_config_pending_ = true;
            return;
        }
    JValue *p = save_pending_.dict->find(section);
    if (p && p->t != JValue::T::None) {
        auto &items = save_pending_.dict->items;
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->first == section) {
                items.erase(it);
                break;
            }
        save_config_pending_ = true;
    }
}

static bool
read_whole(FileSystem &fs, const std::string &name, std::string *out)
{
    auto f = fs.open(name);
    if (!f)
        return false;
    out->clear();
    char buf[1024];
    size_t n;
    while ((n = f->read(buf, sizeof(buf))) > 0)
        out->append(buf, n);
    // read_config_file(): data.replace('\r\n', '\n')
    std::string r;
    r.reserve(out->size());
    for (size_t i = 0; i < out->size(); i++)
        if (!((*out)[i] == '\r' && i + 1 < out->size()
              && (*out)[i + 1] == '\n'))
            r += (*out)[i];
    out->swap(r);
    return true;
}

bool
Printer::cmd_save_config(std::string *err)
{
    // ConfigAutoSave.cmd_SAVE_CONFIG()
    if (autosave_.empty())
        return true;
    // Create string containing autosave data
    std::string adata = ConfigFile::build_config_string(autosave_);
    std::string autosave_data = "\n";
    {
        std::string h = ConfigFile::autosave_header();
        while (!h.empty() && isspace((unsigned char)h.back()))
            h.pop_back();
        autosave_data += h;
    }
    size_t start = 0;
    while (true) {
        size_t nl = adata.find('\n', start);
        std::string l = "#*# " + adata.substr(start, nl == std::string::npos
                                                          ? std::string::npos
                                                          : nl - start);
        while (!l.empty() && isspace((unsigned char)l.back()))
            l.pop_back();
        autosave_data += "\n" + l;
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    autosave_data += "\n";
    // Read in and validate current config file
    std::string data;
    if (!config_fs_ || !read_whole(*config_fs_, config_name_, &data)) {
        *err = "Unable to read existing config on SAVE_CONFIG";
        return false;
    }
    std::string regular, old_autosave;
    ConfigFile::find_autosave_data(data, &regular, &old_autosave);
    auto has = [this](const std::string &s, const std::string &o) {
        for (const auto &sec : autosave_)
            if (sec.name == s)
                for (const auto &kv : sec.options)
                    if (kv.first == o)
                        return true;
        return false;
    };
    regular = ConfigFile::strip_duplicates(regular, has);
    while (!regular.empty() && isspace((unsigned char)regular.back()))
        regular.pop_back();
    data = regular + autosave_data;
    std::string new_regular, new_autosave;
    ConfigFile::find_autosave_data(data, &new_regular, &new_autosave);
    if (new_autosave.empty()) {
        *err = "Existing config autosave is corrupted."
               " Can't complete SAVE_CONFIG";
        return false;
    }
    {
        // build_fileconfig_with_includes() and
        // _disallow_include_conflicts()
        ConfigFile cf;
        std::shared_ptr<FileSystem> fs = config_fs_;
        if (!cf.load(new_regular, config_name_,
                     [fs](const std::string &path, std::string *out) {
                         return read_whole(*fs, path, out);
                     })) {
            *err = "Unable to parse existing config on SAVE_CONFIG";
            return false;
        }
        for (const auto &sec : autosave_)
            for (const auto &kv : sec.options)
                if (cf.has_option(sec.name, kv.first)) {
                    *err = "SAVE_CONFIG section '" + sec.name + "' option '"
                           + kv.first + "' conflicts with included value";
                    return false;
                }
    }
    // Determine filenames
    char datestr[32];
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(datestr, sizeof(datestr), "-%Y%m%d_%H%M%S", &tmv);
    std::string backup_name = config_name_ + datestr;
    std::string temp_name = config_name_ + "_autosave";
    if (config_name_.size() >= 4
        && config_name_.compare(config_name_.size() - 4, 4, ".cfg") == 0) {
        std::string base = config_name_.substr(0, config_name_.size() - 4);
        backup_name = base + datestr + ".cfg";
        temp_name = base + "_autosave.cfg";
    }
    // The ESP32 has no clock set (no SNTP): the date is 1970 after each
    // start, so the same backup name may come again - number it then
    {
        FileInfo fi;
        std::string b = backup_name;
        for (int n = 2; config_fs_->stat(b, &fi) && n < 1000; n++) {
            std::string suffix = "_" + std::to_string(n);
            size_t dot = backup_name.size() >= 4
                             && backup_name.compare(backup_name.size() - 4,
                                                    4, ".cfg") == 0
                             ? backup_name.size() - 4 : backup_name.size();
            b = backup_name.substr(0, dot) + suffix + backup_name.substr(dot);
        }
        backup_name = b;
    }
    // A write to the ESP32's internal flash stops the klippy task for a
    // moment: let the moves finish first
    if (config_fs_->internal_flash && ready_)
        wait_moves();
    // Create new config file with temporary name and swap with main config
    std::string e;
    auto w = config_fs_->create(temp_name, &e);
    bool ok = w && w->write(data.data(), data.size()) && w->close();
    w.reset();
    ok = ok && config_fs_->rename(config_name_, backup_name, &e)
         && config_fs_->rename(temp_name, config_name_, &e);
    if (!ok) {
        *err = "Unable to write config file during SAVE_CONFIG";
        return false;
    }
    save_config_pending_ = false;
    save_pending_ = JValue::make_dict();
    // Request a restart (gcode.request_restart('restart'))
    if (restart_handler_) {
        reset_mcu();
        restart_handler_();
    }
    return true;
}

} // namespace kl
