// Port of klippy/configfile.py (see configfile.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/configfile.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace kl {

static const char AUTOSAVE_HEADER[] =
    "\n#*# <---------------------- SAVE_CONFIG ---------------------->\n"
    "#*# DO NOT EDIT THIS BLOCK OR BELOW. The contents are auto-generated.\n"
    "#*#\n";

static std::string
strip(const std::string &s)
{
    size_t b = 0, e = s.size();
    while (b < e && isspace((unsigned char)s[b]))
        b++;
    while (e > b && isspace((unsigned char)s[e - 1]))
        e--;
    return s.substr(b, e - b);
}

static std::string
lower(std::string s)
{
    for (auto &c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

// configparser inline comments: '#' or ';' preceded by whitespace
static std::string
strip_inline_comment(const std::string &line)
{
    for (size_t i = 1; i < line.size(); i++)
        if ((line[i] == '#' || line[i] == ';')
            && isspace((unsigned char)line[i - 1]))
            return line.substr(0, i);
    return line;
}

static std::string
dirname_of(const std::string &path)
{
    size_t p = path.rfind('/');
    return p == std::string::npos ? "" : path.substr(0, p + 1);
}

// os.path.abspath() of a relative path: without "." and ".."
static std::string
normal_path(const std::string &path)
{
    std::vector<std::string> parts;
    std::istringstream in(path);
    std::string p;
    while (std::getline(in, p, '/')) {
        if (p.empty() || p == ".")
            continue;
        if (p == ".." && !parts.empty() && parts.back() != "..")
            parts.pop_back();
        else
            parts.push_back(p);
    }
    std::string out;
    for (const auto &x : parts)
        out += (out.empty() ? "" : "/") + x;
    return out;
}

/****************************************************************
 * [include] (glob.glob())
 ****************************************************************/

static bool
has_magic(const std::string &s)
{
    return s.find_first_of("*?[") != std::string::npos;
}

// fnmatch(): * ? [abc] [a-z] [!abc]
static bool
name_match(const char *p, const char *s)
{
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (*p == '*')
                p++;
            for (;; s++) {
                if (name_match(p, s))
                    return true;
                if (!*s)
                    return false;
            }
        }
        if (!*s)
            return false;
        if (*p == '[') {
            const char *q = p + 1;
            bool invert = *q == '!', found = false;
            if (invert)
                q++;
            const char *first = q;
            for (; *q && (*q != ']' || q == first); q++) {
                if (q[1] == '-' && q[2] && q[2] != ']') {
                    found = found || (*s >= q[0] && *s <= q[2]);
                    q += 2;
                } else {
                    found = found || *s == *q;
                }
            }
            if (*q) {
                if (found == invert)
                    return false;
                p = q;
                continue;
            }
            // No "]": a plain "["
        }
        if (*p != '?' && *p != *s)
            return false;
    }
    return !*s;
}

// The files that match 'pattern' from its part after 'dir' on
static void
glob_files(FileSystem &fs, const std::string &dir, const std::string &pattern,
           std::vector<std::string> *out)
{
    size_t slash = pattern.find('/');
    std::string part = pattern.substr(0, slash);
    std::string rest = slash == std::string::npos ? ""
                                                  : pattern.substr(slash + 1);
    std::string base = dir.empty() ? "" : dir + "/";
    if (!has_magic(part)) {
        FileInfo fi;
        if (!rest.empty())
            glob_files(fs, base + part, rest, out);
        else if (fs.stat(base + part, &fi) && !fi.is_dir)
            out->push_back(base + part);
        return;
    }
    for (const auto &fi : fs.list_info(dir, false)) {
        std::string name = fi.name.substr(fi.name.rfind('/') + 1);
        // Hidden files only when asked for
        if ((name[0] == '.' && part[0] != '.')
            || !name_match(part.c_str(), name.c_str()))
            continue;
        if (!rest.empty() && fi.is_dir)
            glob_files(fs, base + name, rest, out);
        else if (rest.empty() && !fi.is_dir)
            out->push_back(base + name);
    }
}

bool
ConfigFile::read_file(FileSystem &fs, const std::string &name,
                      std::string *out)
{
    auto f = fs.open(name);
    if (!f)
        return false;
    out->clear();
    char buf[1024];
    size_t n;
    while ((n = f->read(buf, sizeof(buf))) > 0)
        out->append(buf, n);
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
ConfigFile::include(const std::string &spec, const std::string &filename,
                    FileSystem *fs, std::vector<std::string> *visited)
{
    // _resolve_include()
    std::string path = dirname_of(filename) + spec;
    std::vector<std::string> files;
    if (fs)
        glob_files(*fs, "", path, &files);
    if (files.empty() && !has_magic(path)) {
        // Empty set is OK if wildcard but not for direct file reference
        set_error("Include file '" + path + "' does not exist");
        return false;
    }
    std::sort(files.begin(), files.end());
    for (const auto &f : files) {
        std::string data;
        if (!read_file(*fs, f, &data)) {
            set_error("Unable to open config file " + f);
            return false;
        }
        if (!parse(data, f, fs, visited))
            return false;
    }
    return true;
}

/****************************************************************
 * Parsing
 ****************************************************************/

bool
ConfigFile::parse(const std::string &data, const std::string &filename,
                  FileSystem *fs, std::vector<std::string> *visited)
{
    std::string norm = normal_path(filename);
    if (std::find(visited->begin(), visited->end(), norm)
        != visited->end()) {
        set_error("Recursive include of config file '" + filename + "'");
        return false;
    }
    visited->push_back(norm);
    std::istringstream in(data);
    std::string line, section;
    std::string *cur_value = nullptr;
    size_t cur_indent = 0;
    std::vector<std::string> pending_empty;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::string s = strip(line);
        // Full line comments are dropped (also inside multi-line values)
        if (!s.empty() && (s[0] == '#' || s[0] == ';'))
            continue;
        std::string value = strip(strip_inline_comment(line));
        size_t indent = line.find_first_not_of(" \t");
        if (value.empty()) {
            // Blank lines may be part of a multi-line value
            if (cur_value)
                pending_empty.push_back("");
            continue;
        }
        if (cur_value && indent != std::string::npos && indent > cur_indent) {
            // Continuation of a multi-line value
            for (auto &e : pending_empty)
                *cur_value += "\n";
            pending_empty.clear();
            if (!cur_value->empty())
                *cur_value += "\n";
            *cur_value += value;
            continue;
        }
        pending_empty.clear();
        cur_value = nullptr;
        if (value[0] == '[') {
            size_t close = value.rfind(']');
            if (close == std::string::npos) {
                set_error("Bad section header '" + value + "' in " + filename);
                return false;
            }
            std::string header = strip(value.substr(1, close - 1));
            if (header.compare(0, 8, "include ") == 0) {
                if (!include(strip(header.substr(8)), filename, fs, visited))
                    return false;
                section.clear();
                continue;
            }
            section = header;
            if (!data_.count(section))
                order_.push_back(section);
            data_[section];
            continue;
        }
        if (section.empty()) {
            set_error("Option outside of a section in " + filename + ": "
                      + value);
            return false;
        }
        size_t sep = value.find_first_of(":=");
        if (sep == std::string::npos) {
            set_error("Bad line in section [" + section + "]: " + value);
            return false;
        }
        std::string key = lower(strip(value.substr(0, sep)));
        cur_value = &data_[section][key];
        *cur_value = strip(value.substr(sep + 1));
        cur_indent = indent == std::string::npos ? 0 : indent;
    }
    visited->pop_back();
    return true;
}

const char *
ConfigFile::autosave_header()
{
    return AUTOSAVE_HEADER;
}

static bool
starts_with(const std::string &s, const char *p)
{
    return s.compare(0, strlen(p), p) == 0;
}

void
ConfigFile::find_autosave_data(const std::string &data, std::string *regular,
                               std::string *autosave)
{
    // ConfigAutoSave._find_autosave_data()
    *regular = data;
    autosave->clear();
    std::string adata;
    size_t pos = data.find(AUTOSAVE_HEADER);
    if (pos != std::string::npos) {
        *regular = data.substr(0, pos);
        adata = strip(data.substr(pos + strlen(AUTOSAVE_HEADER)));
    }
    // Check for errors and strip line prefixes
    if (regular->find("\n#*# ") != std::string::npos
        || adata.find(AUTOSAVE_HEADER) != std::string::npos) {
        // "Can't read autosave from config file - autosave state corrupted"
        *regular = data;
        return;
    }
    std::string out;
    size_t start = 0;
    while (true) {
        size_t nl = adata.find('\n', start);
        std::string line = adata.substr(start, nl == std::string::npos
                                                   ? std::string::npos
                                                   : nl - start);
        if ((!starts_with(line, "#*#")
             || (line.size() >= 4 && !starts_with(line, "#*# ")))
            && !adata.empty()) {
            // "modifications after header"
            *regular = data;
            return;
        }
        out += "\n" + (line.size() > 4 ? line.substr(4) : "");
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    *autosave = out + "\n";
}

std::string
ConfigFile::strip_duplicates(
    const std::string &data,
    const std::function<bool(const std::string &, const std::string &)> &has)
{
    // ConfigAutoSave._strip_duplicates(): comment_r '[#;].*$',
    // value_r '[^A-Za-z0-9_].*$'
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        size_t nl = data.find('\n', start);
        lines.push_back(data.substr(start, nl == std::string::npos
                                               ? std::string::npos
                                               : nl - start));
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    std::string section;
    bool have_section = false, is_dup_field = false;
    for (auto &line : lines) {
        std::string pruned = line.substr(0, line.find_first_of("#;"));
        while (!pruned.empty() && isspace((unsigned char)pruned.back()))
            pruned.pop_back();
        if (pruned.empty())
            continue;
        if (isspace((unsigned char)pruned[0])) {
            if (is_dup_field)
                line = "#" + line;
            continue;
        }
        is_dup_field = false;
        if (pruned[0] == '[') {
            section = strip(pruned.substr(1, pruned.size() - 2));
            have_section = true;
            continue;
        }
        size_t e = 0;
        while (e < pruned.size()
               && (isalnum((unsigned char)pruned[e]) || pruned[e] == '_'))
            e++;
        std::string field = pruned.substr(0, e);
        if (have_section && has(section, lower(field))) {
            is_dup_field = true;
            line = "#" + line;
        }
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); i++)
        out += (i ? "\n" : "") + lines[i];
    return out;
}

std::vector<AutoSaveSection>
ConfigFile::parse_autosave(const std::string &d)
{
    // configparser of Klipper's autosave data (append_fileconfig() drops
    // everything after a '#')
    std::vector<AutoSaveSection> out;
    AutoSaveSection *sec = nullptr;
    std::string *cur = nullptr;
    std::istringstream in(d);
    std::string line;
    while (std::getline(in, line)) {
        size_t h = line.find('#');
        if (h != std::string::npos)
            line = line.substr(0, h);
        line = strip_inline_comment(line);
        std::string s = strip(line);
        if (s.empty())
            continue;
        if (cur && isspace((unsigned char)line[0])) {
            *cur += "\n" + s;
            continue;
        }
        cur = nullptr;
        if (s[0] == '[') {
            std::string name = strip(s.substr(1, s.rfind(']') - 1));
            sec = nullptr;
            for (auto &x : out)
                if (x.name == name)
                    sec = &x;
            if (!sec) {
                out.push_back({name, {}});
                sec = &out.back();
            }
            continue;
        }
        size_t sep = s.find_first_of(":=");
        if (!sec || sep == std::string::npos)
            continue;
        std::string key = lower(strip(s.substr(0, sep)));
        std::string val = strip(s.substr(sep + 1));
        bool found = false;
        for (auto &kv : sec->options)
            if (kv.first == key) {
                kv.second = val;
                cur = &kv.second;
                found = true;
            }
        if (!found) {
            sec->options.emplace_back(key, val);
            cur = &sec->options.back().second;
        }
    }
    return out;
}

std::string
ConfigFile::build_config_string(const std::vector<AutoSaveSection> &sections)
{
    // RawConfigParser.write(): "[section]\nkey = value\n\n", newlines in
    // values as "\n\t"; then strip()
    std::string out;
    for (const auto &sec : sections) {
        out += "[" + sec.name + "]\n";
        for (const auto &kv : sec.options) {
            std::string v;
            for (char c : kv.second) {
                v += c;
                if (c == '\n')
                    v += '\t';
            }
            out += kv.first + " = " + v + "\n";
        }
        out += "\n";
    }
    return strip(out);
}

bool
ConfigFile::has_option(const std::string &section,
                       const std::string &option) const
{
    auto it = data_.find(section);
    return it != data_.end() && it->second.count(lower(option));
}

bool
ConfigFile::load(const std::string &data, const std::string &filename,
                 FileSystem *fs)
{
    // ConfigAutoSave.load_main_config(): the SAVE_CONFIG block adds the
    // options the regular part does not set
    std::string regular, autosave;
    find_autosave_data(data, &regular, &autosave);
    std::vector<std::string> visited;
    if (!parse(regular, filename, fs, &visited))
        return false;
    autosave = strip_duplicates(autosave, [this](const std::string &s,
                                                 const std::string &o) {
        return has_option(s, o);
    });
    autosave_ = parse_autosave(autosave);
    for (const auto &sec : autosave_) {
        if (!data_.count(sec.name))
            order_.push_back(sec.name);
        auto &d = data_[sec.name];
        for (const auto &kv : sec.options) {
            // (no leading empty line, as parse() keeps values)
            std::string v = kv.second;
            if (!v.empty() && v[0] == '\n')
                v.erase(0, 1);
            d[kv.first] = v;
        }
    }
    return true;
}

/****************************************************************
 * Access
 ****************************************************************/

void
ConfigFile::set_error(const std::string &msg)
{
    if (error_.empty())
        error_ = msg;
}

bool
ConfigFile::has_section(const std::string &name) const
{
    return data_.count(name) != 0;
}

ConfigSection
ConfigFile::getsection(const std::string &name)
{
    return ConfigSection(this, name);
}

std::vector<ConfigSection>
ConfigFile::get_prefix_sections(const std::string &prefix)
{
    std::vector<ConfigSection> out;
    for (const auto &s : order_)
        if (s.compare(0, prefix.size(), prefix) == 0)
            out.emplace_back(this, s);
    return out;
}

std::vector<std::string>
ConfigFile::sections() const
{
    return order_;
}

const std::string *
ConfigFile::lookup(const std::string &section, const std::string &option,
                   bool note_valid)
{
    auto s = data_.find(section);
    if (s == data_.end())
        return nullptr;
    std::string key = lower(option);
    auto o = s->second.find(key);
    if (o == s->second.end())
        return nullptr;
    if (note_valid)
        accessed_[section][key] = true;
    return &o->second;
}

const std::map<std::string, std::string> *
ConfigFile::section_data(const std::string &section) const
{
    auto s = data_.find(section);
    return s == data_.end() ? nullptr : &s->second;
}

std::vector<std::string>
ConfigFile::unused_options() const
{
    std::vector<std::string> out;
    for (const auto &sec : order_) {
        auto acc = accessed_.find(sec);
        for (const auto &kv : data_.at(sec)) {
            if (acc != accessed_.end() && acc->second.count(kv.first))
                continue;
            out.push_back("[" + sec + "] " + kv.first);
        }
    }
    return out;
}

/****************************************************************
 * ConfigSection getters
 ****************************************************************/

const std::string *
ConfigSection::raw(const std::string &option, bool note_valid) const
{
    return cf_->lookup(name_, option, note_valid);
}

bool
ConfigSection::has(const std::string &option) const
{
    return raw(option, false) != nullptr;
}

std::string
ConfigSection::get(const std::string &option) const
{
    const std::string *v = raw(option, true);
    if (!v) {
        cf_->set_error("Option '" + option + "' in section '" + name_
                       + "' must be specified");
        return "";
    }
    return *v;
}

std::string
ConfigSection::get(const std::string &option, const std::string &def) const
{
    const std::string *v = raw(option, true);
    return v ? *v : def;
}

static bool
parse_double(const std::string &s, double *out)
{
    if (s.empty())
        return false;
    char *end;
    *out = strtod(s.c_str(), &end);
    return *end == '\0';
}

double
ConfigSection::getfloat(const std::string &option) const
{
    if (!raw(option, false)) {
        cf_->set_error("Option '" + option + "' in section '" + name_
                       + "' must be specified");
        return 0.;
    }
    return getfloat(option, 0.);
}

double
ConfigSection::getfloat(const std::string &option, double def, double minval,
                        double maxval, double above, double below) const
{
    const std::string *v = raw(option, true);
    if (!v)
        return def;
    double d;
    if (!parse_double(*v, &d)) {
        cf_->set_error("Unable to parse option '" + option + "' in section '"
                       + name_ + "'");
        return def;
    }
    char buf[160];
    if (!std::isnan(minval) && d < minval) {
        snprintf(buf, sizeof(buf), "must have minimum of %g", minval);
    } else if (!std::isnan(maxval) && d > maxval) {
        snprintf(buf, sizeof(buf), "must have maximum of %g", maxval);
    } else if (!std::isnan(above) && d <= above) {
        snprintf(buf, sizeof(buf), "must be above %g", above);
    } else if (!std::isnan(below) && d >= below) {
        snprintf(buf, sizeof(buf), "must be below %g", below);
    } else {
        return d;
    }
    cf_->set_error("Option '" + option + "' in section '" + name_ + "' "
                   + buf);
    return def;
}

int64_t
ConfigSection::getint(const std::string &option) const
{
    if (!raw(option, false)) {
        cf_->set_error("Option '" + option + "' in section '" + name_
                       + "' must be specified");
        return 0;
    }
    return getint(option, 0);
}

int64_t
ConfigSection::getint(const std::string &option, int64_t def, int64_t minval,
                      int64_t maxval) const
{
    const std::string *v = raw(option, true);
    if (!v)
        return def;
    char *end;
    long long i = strtoll(v->c_str(), &end, 10);
    if (v->empty() || *end) {
        cf_->set_error("Unable to parse option '" + option + "' in section '"
                       + name_ + "'");
        return def;
    }
    // configfile.py _get_wrapper() (minval, then maxval)
    if (i < minval || i > maxval) {
        cf_->set_error("Option '" + option + "' in section '" + name_
                       + "' must have " + (i < minval ? "minimum" : "maximum")
                       + " of " + std::to_string(i < minval ? minval : maxval));
        return def;
    }
    return i;
}

bool
ConfigSection::getboolean(const std::string &option, bool def) const
{
    const std::string *v = raw(option, true);
    if (!v)
        return def;
    std::string l = lower(*v);
    if (l == "1" || l == "yes" || l == "true" || l == "on")
        return true;
    if (l == "0" || l == "no" || l == "false" || l == "off")
        return false;
    cf_->set_error("Unable to parse option '" + option + "' in section '"
                   + name_ + "'");
    return def;
}

std::string
ConfigSection::getchoice(const std::string &option,
                         const std::vector<std::string> &choices,
                         const std::string &def) const
{
    std::string c = get(option, def);
    if (std::find(choices.begin(), choices.end(), c) == choices.end()) {
        cf_->set_error("Choice '" + c + "' for option '" + option
                       + "' in section '" + name_ + "' is not a valid choice");
        return def;
    }
    return c;
}

std::vector<std::string>
ConfigSection::getlist(const std::string &option,
                       const std::vector<std::string> &def, char sep) const
{
    const std::string *v = raw(option, true);
    if (!v)
        return def;
    std::vector<std::string> out;
    if (strip(*v).empty())
        return out;
    std::string part;
    std::istringstream in(*v);
    while (std::getline(in, part, sep))
        out.push_back(strip(part));
    return out;
}

std::vector<std::string>
ConfigSection::options() const
{
    std::vector<std::string> out;
    if (const auto *d = cf_->section_data(name_))
        for (const auto &kv : *d)
            out.push_back(kv.first);
    return out;
}

std::vector<std::string>
ConfigSection::prefix_options(const std::string &prefix) const
{
    std::vector<std::string> out;
    for (const auto &o : options())
        if (o.compare(0, prefix.size(), prefix) == 0)
            out.push_back(o);
    return out;
}

} // namespace kl
