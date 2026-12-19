// RESPOND and M118 commands for sending messages to the host:
// extras/respond.py (loaded by [respond]).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cctype>

namespace kl {

static const std::vector<std::pair<std::string, std::string>> respond_types = {
    {"echo", "echo:"},
    {"command", "//"},
    {"error", "!!"},
};

static const std::vector<std::pair<std::string, std::string>>
    respond_types_no_space = {
    {"echo_no_space", "echo:"},
};

static const std::string *
lookup(const std::vector<std::pair<std::string, std::string>> &v,
       const std::string &k)
{
    for (const auto &kv : v)
        if (kv.first == k)
            return &kv.second;
    return nullptr;
}

bool
Printer::load_respond(std::set<std::string> *handled, std::string *err)
{
    if (!config_.has_section("respond"))
        return true;
    handled->insert("respond");
    ConfigSection sec = config_.getsection("respond");
    std::string type = sec.getchoice("default_type",
                                     {"echo", "command", "error"}, "echo");
    const std::string *p = lookup(respond_types, type);
    if (!p) {
        *err = "[respond] invalid default_type";
        return false;
    }
    std::string default_prefix = sec.get("default_prefix", *p);
    gcode_.register_command("M118", [this, default_prefix](GCodeCommand &g,
                                                           std::string *) {
        gcode_.respond_raw(default_prefix + " "
                           + g.get_raw_command_parameters());
        return true;
    });
    gcode_.register_command("RESPOND", [this, default_prefix](GCodeCommand &g,
                                                              std::string *e) {
        bool no_space = false;
        std::string prefix = default_prefix;
        if (const std::string *rt = g.find("TYPE")) {
            std::string respond_type = *rt;
            std::transform(respond_type.begin(), respond_type.end(),
                           respond_type.begin(),
                           [](unsigned char c) { return std::tolower(c); });
            if (const std::string *x = lookup(respond_types, respond_type)) {
                prefix = *x;
            } else if (const std::string *y = lookup(respond_types_no_space,
                                                     respond_type)) {
                prefix = *y;
                no_space = true;
            } else {
                *e = "RESPOND TYPE '" + respond_type + "' is invalid. Must be"
                     " one of 'echo', 'command', or 'error'";
                return false;
            }
        }
        if (const std::string *pf = g.find("PREFIX"))
            prefix = *pf;
        const std::string *m = g.find("MSG");
        std::string msg = m ? *m : "";
        gcode_.respond_raw(prefix + (no_space ? "" : " ") + msg);
        return true;
    }, "Echo the message prepended with a prefix");
    return true;
}

} // namespace kl
