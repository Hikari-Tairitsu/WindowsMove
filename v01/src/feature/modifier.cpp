#include "modifier.h"

#include <string>

#include "timeunit.h"

namespace wm {

bool modifierAffectsCompile(const std::string& name) {
    // 时间基准：`<clock:obj>` 改的是"这一段按哪个对象上的 clock 来解释时刻"。
    // 其余三个（reference / transform / indeVar）的语义在 v0.1 还没落地。
    return isTimeBasisComponent(name);
}

} // namespace wm
