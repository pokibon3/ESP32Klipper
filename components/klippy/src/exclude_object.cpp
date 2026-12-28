// Skipping the moves of cancelled objects: extras/exclude_object.py
//
// The slicer names each object (EXCLUDE_OBJECT_DEFINE) and marks its moves
// (EXCLUDE_OBJECT_START / _END).  From the first EXCLUDE_OBJECT NAME=... to
// the next file, every G-code move goes through move_with_transform() here:
// moves inside an excluded object are dropped, and the offsets are kept so
// that the next object starts from where the toolhead really is.
//
// Upstream keeps the extruder offsets per extruder; there is one here.
// [tuning_tower] is not ported, so it is never active.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cctype>

#include "mcu_link/json_lite.hpp"
#include "mcu_link/psram_first.hpp"

namespace kl {

static std::string
upper(std::string s)
{
    for (auto &c : s)
        c = (char)toupper((unsigned char)c);
    return s;
}

static JValue
from_json(const JsonValue &j)
{
    switch (j.type) {
    case JsonValue::Type::Bool: return JValue::boolean(j.b);
    case JsonValue::Type::Int: return JValue::integer(j.i);
    case JsonValue::Type::Double: return JValue::number(j.d);
    case JsonValue::Type::String: return JValue::str(j.s);
    case JsonValue::Type::Array: {
        JList l;
        l.reserve(j.arr.size());
        for (const auto &e : j.arr)
            l.push_back(from_json(e));
        return JValue::make_list(std::move(l));
    }
    case JsonValue::Type::Object: {
        JValue d = JValue::make_dict();
        for (const auto &kv : j.obj)
            d.dict->set(kv.first, from_json(kv.second));
        return d;
    }
    default: return JValue::none();
    }
}

// Python's json.dumps() (", " and ": ").  Text that is not ASCII stays as
// it is, where json.dumps() writes \uXXXX.
static void
dumps(std::string &out, const JValue &v)
{
    auto str = [&out](const std::string &s) {
        out += '"';
        for (char c : s) {
            if (c == '"' || c == '\\')
                out += '\\';
            if ((unsigned char)c < 0x20)
                out += fmt("\\u%04x", c);
            else
                out += c;
        }
        out += '"';
    };
    switch (v.t) {
    case JValue::T::Str: str(v.s); break;
    case JValue::T::Bool: out += v.b ? "true" : "false"; break;
    case JValue::T::Int:
    case JValue::T::Float: out += v.to_str(); break;
    case JValue::T::List:
        out += '[';
        for (size_t i = 0; i < v.list->size(); i++) {
            out += i ? ", " : "";
            dumps(out, (*v.list)[i]);
        }
        out += ']';
        break;
    case JValue::T::Dict:
        out += '{';
        for (size_t i = 0; i < v.dict->items.size(); i++) {
            out += i ? ", " : "";
            str(v.dict->items[i].first);
            out += ": ";
            dumps(out, v.dict->items[i].second);
        }
        out += '}';
        break;
    default: out += "null"; break;
    }
}

/****************************************************************
 * The move transform (gcode_move.set_move_transform())
 ****************************************************************/

bool
Printer::ExcludeObject::is_excluded(const std::string &name) const
{
    return std::find(excluded.begin(), excluded.end(), name)
           != excluded.end();
}

bool
Printer::move_with_transform(const double newpos[4], double speed,
                             std::string *err)
{
    if (!exclude_ || !exclude_->transform)
        return toolhead_->move(newpos, speed, err);
    // ExcludeObject.move()
    ExcludeObject &x = *exclude_;
    double *offset = x.offset;
    if (x.has_current && x.initial_extrusion_moves == 0
        && x.is_excluded(x.current)) {
        // _move_into_excluded_region(), _ignore_move()
        x.in_excluded_region = true;
        for (int i = 0; i < 3; i++)
            offset[i] = newpos[i] - x.last_extruded[i];
        offset[3] = offset[3] + newpos[3] - x.last[3];
        for (int i = 0; i < 4; i++)
            x.last[i] = x.last_excluded[i] = newpos[i];
        x.max_e_excluded = std::max(x.max_e_excluded, newpos[3]);
        return true;
    }
    if (x.in_excluded_region) {
        // _move_from_excluded_region()
        x.in_excluded_region = false;
        // This adjustment value is used to compensate for any retraction
        // differences between the last object printed and excluded one.
        x.extruder_adj = x.max_e_excluded - x.last_excluded[3]
                         - (x.max_e_extruded - x.last_extruded[3]);
    }
    // _normal_move()
    if (x.initial_extrusion_moves > 0 && x.last[3] != newpos[3])
        // Since the transform is not loaded until there is a request to
        // exclude an object, the transform needs to track a few extrusions
        // to get the state of the extruder
        x.initial_extrusion_moves--;
    for (int i = 0; i < 4; i++)
        x.last[i] = x.last_extruded[i] = newpos[i];
    x.max_e_extruded = std::max(x.max_e_extruded, newpos[3]);
    // These next few conditionals handle the moves immediately after
    // leaving an excluded object.  The toolhead is at the end of the last
    // printed object and the gcode is at the end of the last excluded
    // object.
    //
    // Ideally, there will be Z and E moves right away to adjust any offsets
    // before moving away from the last position.  Any remaining corrections
    // will be made on the first XY move.
    if ((offset[0] != 0. || offset[1] != 0.)
        && (newpos[0] != x.last_excluded[0]
            || newpos[1] != x.last_excluded[1])) {
        offset[0] = offset[1] = offset[2] = 0.;
        offset[3] += x.extruder_adj;
        x.extruder_adj = 0.;
    }
    if (offset[2] != 0. && newpos[2] != x.last_excluded[2])
        offset[2] = 0.;
    if (x.extruder_adj != 0. && newpos[3] != x.last_excluded[3]) {
        offset[3] += x.extruder_adj;
        x.extruder_adj = 0.;
    }
    double tx_pos[4];
    for (int i = 0; i < 4; i++)
        tx_pos[i] = newpos[i] - offset[i];
    return toolhead_->move(tx_pos, speed, err);
}

void
Printer::reset_last_position()
{
    // gcode_move.py reset_last_position(), position_with_transform()
    if (!is_ready())
        return;
    const double *pos = toolhead_->commanded_pos();
    for (int i = 0; i < 4; i++)
        gm_.last_position[i] = pos[i];
    if (exclude_ && exclude_->transform)
        // ExcludeObject.get_position()
        for (int i = 0; i < 4; i++)
            gm_.last_position[i] = exclude_->last[i] = pos[i]
                                                       + exclude_->offset[i];
}

void
Printer::exclude_object_reset_file()
{
    // _reset_file()
    if (!exclude_)
        return;
    bool was_active = exclude_->transform;
    exclude_ = std::make_unique<ExcludeObject>();
    if (was_active)
        reset_last_position();
}

/****************************************************************
 * Commands
 ****************************************************************/

void
Printer::exclude_object_add(JValue definition)
{
    // _add_object_definition(): a new list each time (not changed later),
    // which the status and Moonraker can keep
    JList l = *exclude_->objects.list;
    const std::string name = definition.dict->find("name")->s;
    auto it = std::upper_bound(l.begin(), l.end(), name,
                               [](const std::string &n, const JValue &o) {
                                   return n < o.dict->find("name")->s;
                               });
    l.insert(it, std::move(definition));
    exclude_->objects = JValue::make_list(std::move(l));
}

void
Printer::exclude_object_exclude(const std::string &name)
{
    // _exclude_object(), _register_transform()
    ExcludeObject &x = *exclude_;
    if (!x.transform) {
        x.transform = true;
        const double *pos = toolhead_->commanded_pos();
        for (int i = 0; i < 4; i++) {
            x.offset[i] = 0.;
            x.last[i] = x.last_extruded[i] = x.last_excluded[i] = pos[i];
        }
        x.max_e_extruded = x.max_e_excluded = x.extruder_adj = 0.;
        x.initial_extrusion_moves = 5;
    }
    gcode_.respond_info("Excluding object " + name);
    if (!x.is_excluded(name))
        x.excluded.insert(std::upper_bound(x.excluded.begin(),
                                           x.excluded.end(), name), name);
}

bool
Printer::load_exclude_object(std::set<std::string> *handled, std::string *err)
{
    (void)err;
    if (!config_.has_section("exclude_object"))
        return true;
    handled->insert("exclude_object");
    exclude_ = std::make_unique<ExcludeObject>();
    using G = GCodeCommand;
    // Python: a parameter with an empty value is false
    auto text = [](G &g, const char *name) {
        const std::string *v = g.find(name);
        return v ? *v : std::string();
    };
    gcode_.register_command("EXCLUDE_OBJECT_START", [this](G &g,
                                                           std::string *e) {
        std::string name;
        if (!g.get("NAME", &name, e))
            return false;
        name = upper(name);
        bool known = false;
        for (const auto &o : *exclude_->objects.list)
            known = known || o.dict->find("name")->s == name;
        if (!known) {
            PsramFirst psram;
            JValue d = JValue::make_dict();
            d.dict->set("name", JValue::str(name));
            exclude_object_add(std::move(d));
        }
        exclude_->current = name;
        exclude_->has_current = true;
        return true;
    }, "Marks the beginning the current object as labeled");
    gcode_.register_command("EXCLUDE_OBJECT_END", [this](G &g,
                                                         std::string *) {
        ExcludeObject &x = *exclude_;
        if (!x.has_current && x.transform) {
            gcode_.respond_info("EXCLUDE_OBJECT_END called, but no object is"
                                " currently active");
            return true;
        }
        if (const std::string *n = g.find("NAME")) {
            std::string name = upper(*n);
            if (!x.has_current || name != x.current)
                gcode_.respond_info(
                    "EXCLUDE_OBJECT_END NAME=" + name + " does not match the"
                    " current object NAME="
                    + (x.has_current ? x.current : std::string("None")));
        }
        x.has_current = false;
        x.current.clear();
        return true;
    }, "Marks the end the current object");
    gcode_.register_command("EXCLUDE_OBJECT", [this, text](G &g,
                                                           std::string *e) {
        ExcludeObject &x = *exclude_;
        std::string name = upper(text(g, "NAME"));
        if (!text(g, "RESET").empty()) {
            if (name.empty()) {
                x.excluded.clear();
            } else {
                // _unexclude_object()
                gcode_.respond_info("Unexcluding object " + name);
                auto it = std::find(x.excluded.begin(), x.excluded.end(),
                                    name);
                if (it != x.excluded.end())
                    x.excluded.erase(it);
            }
        } else if (!name.empty()) {
            if (!x.is_excluded(name))
                exclude_object_exclude(name);
        } else if (!text(g, "CURRENT").empty()) {
            if (!x.has_current || x.current.empty()) {
                *e = "There is no current object to cancel";
                return false;
            }
            exclude_object_exclude(x.current);
        } else {
            std::string list;
            for (const auto &n : x.excluded)
                list += (list.empty() ? "" : " ") + n;
            gcode_.respond_info("Excluded objects: " + list);
        }
        return true;
    }, "Cancel moves inside a specified objects");
    gcode_.register_command("EXCLUDE_OBJECT_DEFINE", [this, text](
                                                         G &g,
                                                         std::string *e) {
        std::string name = upper(text(g, "NAME"));
        if (!text(g, "RESET").empty()) {
            exclude_object_reset_file();
            return true;
        }
        if (name.empty()) {
            // _list_objects()
            std::string list;
            if (g.has("JSON")) {
                dumps(list, exclude_->objects);
            } else {
                for (const auto &o : *exclude_->objects.list)
                    list += (list.empty() ? "" : " ")
                            + o.dict->find("name")->s;
            }
            gcode_.respond_info("Known objects: " + list);
            return true;
        }
        // Outlines have many points
        PsramFirst psram;
        JValue obj = JValue::make_dict();
        obj.dict->set("name", JValue::str(name));
        for (const auto &kv : g.ordered_params())
            if (kv.first != "NAME" && kv.first != "CENTER"
                && kv.first != "POLYGON")
                obj.dict->set(kv.first, JValue::str(kv.second));
        for (const char *key : {"CENTER", "POLYGON"}) {
            const std::string *v = g.find(key);
            if (!v)
                continue;
            bool center = key[0] == 'C';
            std::string js = center ? "[" + *v + "]" : *v, jerr;
            JsonValue j;
            if (!json_parse(js.data(), js.size(), &j, &jerr)) {
                // Upstream shuts down here ("Internal error on command")
                *e = std::string("Unable to parse ") + key + " of object "
                     + name;
                return false;
            }
            obj.dict->set(center ? "center" : "polygon", from_json(j));
        }
        exclude_object_add(std::move(obj));
        return true;
    }, "Provides a summary of an object");
    return true;
}

} // namespace kl
