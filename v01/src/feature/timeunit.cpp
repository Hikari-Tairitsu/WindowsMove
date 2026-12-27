#include "timeunit.h"

namespace wm {

ClockSpec clockSpecOf(const ObjectDef& obj) {
    ClockSpec c;
    if (const Value* v = obj.init("clock", "origin")) {
        if (v->kind == VKind::number) c.origin = v->num;
    }
    if (const Value* v = obj.init("clock", "bpm")) {
        if (v->kind == VKind::number && v->num > 0.0) c.bpm = v->num;
    }
    if (const Value* v = obj.init("clock", "unit")) {
        if (v->kind == VKind::ident || v->kind == VKind::str) c.unit = v->text;
    }
    return c;
}

bool unitLength(const std::string& unit, double bpm, double& ms) {
    if (unit.empty() || unit == "ms") { ms = 1.0;        return true; }
    if (unit == "s")                  { ms = 1000.0;     return true; }
    if (unit == "m")                  { ms = 60000.0;    return true; }
    if (unit == "b")                  { ms = 60000.0 / bpm; return true; }
    return false;
}

bool isTimeBasisComponent(const std::string& component) {
    return component == "clock";
}

bool timeBasisOf(const std::string& component, const ObjectDef& obj, ClockSpec& out) {
    if (!isTimeBasisComponent(component)) return false;
    out = clockSpecOf(obj);
    return true;
}

} // namespace wm
