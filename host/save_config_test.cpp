// SAVE_CONFIG (configfile.py ConfigAutoSave) on a copy of a printer.cfg,
// for comparing with Klipper's (tools/klipper_ref/save_config.py, run by
// tools/klipper_ref/compare_save_config.py).
//
//   save_config_test <printer.cfg> <out.cfg> [section:option=value | -section]...
//
// Prints the loaded autosave settings and save_config_pending_items the
// way save_config.py does, runs SAVE_CONFIG and copies the file written.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "chelper_api.h"
#include "klippy/printer.hpp"
#include "klippy_lite/platform.hpp"

namespace kl {
uint64_t now_us() { return (uint64_t)(get_monotonic() * 1e6); }
int64_t heap_free_bytes() { return -1; }
int64_t heap_min_free_bytes() { return -1; }
void heap_monitor_start() {}
int64_t heap_monitor_stop() { return -1; }
std::string task_report() { return ""; }
} // namespace kl

// Python json.dumps() of a string
static std::string
jstr(const std::string &s)
{
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\')
            o += '\\', o += (char)c;
        else if (c == '\n')
            o += "\\n";
        else if (c == '\t')
            o += "\\t";
        else if (c < 0x20) {
            char b[8];
            snprintf(b, sizeof(b), "\\u%04x", c);
            o += b;
        } else
            o += (char)c;
    }
    return o + "\"";
}

// json.dumps(..., sort_keys=True) of a dict of str / None / dict
static std::string
jdump(const kl::JValue &v)
{
    if (v.t == kl::JValue::T::None)
        return "null";
    if (v.t == kl::JValue::T::Str)
        return jstr(v.s);
    std::vector<std::pair<std::string, const kl::JValue *>> items;
    if (v.dict)
        for (const auto &kv : v.dict->items)
            items.emplace_back(kv.first, &kv.second);
    std::sort(items.begin(), items.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    std::string o = "{";
    for (size_t i = 0; i < items.size(); i++)
        o += (i ? ", " : "") + jstr(items[i].first) + ": "
             + jdump(*items[i].second);
    return o + "}";
}

static std::string
read_file(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int
main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s printer.cfg out.cfg [ops...]\n", argv[0]);
        return 2;
    }
    std::string dir = "build/host/save_config_test.d";
    system(("rm -r -f '" + dir + "' && mkdir -p '" + dir + "'").c_str());
    std::string text = read_file(argv[1]);
    {
        std::ofstream o(dir + "/printer.cfg", std::ios::binary);
        o << text;
    }
    // Files for [include]: the directory <printer.cfg>.d as "inc"
    system(("cp -R '" + std::string(argv[1]) + ".d' '" + dir
            + "/inc' 2>/dev/null").c_str());
    // loaded autosave (save_config.py prints the configparser items)
    kl::ConfigFile cf;
    kl::PosixFileSystem dirfs(dir);
    cf.load(text, "printer.cfg", &dirfs);
    std::string la = "[";
    for (size_t i = 0; i < cf.autosave().size(); i++) {
        const auto &s = cf.autosave()[i];
        la += (i ? ", " : "") + std::string("[") + jstr(s.name) + ", [";
        for (size_t k = 0; k < s.options.size(); k++)
            la += (k ? ", " : "") + std::string("[") + jstr(s.options[k].first)
                  + ", " + jstr(s.options[k].second) + "]";
        la += "]]";
    }
    printf("loaded autosave: %s]\n", la.c_str());

    kl::Printer p;
    std::string err;
    p.set_config_store(std::make_shared<kl::PosixFileSystem>(dir));
    if (!p.load_config(text, &err)) {
        printf("config error: %s\n", err.c_str());
        return 1;
    }
    for (int i = 3; i < argc; i++) {
        std::string op = argv[i];
        if (op[0] == '-') {
            p.config_remove_section(op.substr(1));
            continue;
        }
        size_t eq = op.find('=');
        std::string key = op.substr(0, eq), value = op.substr(eq + 1);
        size_t c = key.rfind(':');
        std::string v;
        for (size_t k = 0; k < value.size(); k++) {
            if (value[k] == '\\' && k + 1 < value.size()
                && value[k + 1] == 'n') {
                v += '\n';
                k++;
            } else
                v += value[k];
        }
        p.config_set(key.substr(0, c), key.substr(c + 1), v);
    }
    kl::JValue st = p.get_status("configfile");
    const kl::JValue *pend = st.dict->find("save_config_pending_items");
    printf("pending: %s\n", jdump(*pend).c_str());
    if (!p.run_script("SAVE_CONFIG", &err)) {
        printf("!! %s\n", err.c_str());
        return 1;
    }
    int others = 0;
    std::vector<size_t> lens;
    for (const auto &fi : kl::PosixFileSystem(dir).list())
        if (fi.first != "printer.cfg" && fi.first.compare(0, 4, "inc/") != 0)
            lens.push_back(fi.first.size()), others++;
    std::sort(lens.begin(), lens.end());
    std::string ls;
    for (size_t i = 0; i < lens.size(); i++)
        ls += (i ? ", " : "") + std::to_string(lens[i]);
    printf("files: [%s]\n", ls.c_str());
    std::ofstream o(argv[2], std::ios::binary);
    o << read_file(dir + "/printer.cfg");
    return 0;
}
