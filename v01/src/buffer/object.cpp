#include "object.h"

namespace wm {

bool hasComponent(const ObjectDef& obj, std::string_view comp) {
    if (comp == "basicInfo") return true;
    for (const std::string& c : obj.components) {
        if (c == comp) return true;
    }
    return false;
}

const Value* ObjectDef::init(std::string_view comp, std::string_view member) const {
    const std::string full = std::string(comp) + "." + std::string(member);
    for (const InitVal& v : inits) {
        if (v.key == full) return &v.value;
    }
    for (const InitVal& v : inits) {
        if (v.key == member) return &v.value;
    }
    return nullptr;
}

} // namespace wm
