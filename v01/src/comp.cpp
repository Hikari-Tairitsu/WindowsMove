#include "comp.h"

namespace wm {
namespace {

Field leaf(const char* n) {
    Field f;
    f.name = n;
    return f;
}

Field node(const char* n, std::vector<Field> kids) {
    Field f;
    f.name = n;
    f.fields = std::move(kids);
    return f;
}

std::vector<ComponentSchema> build() {
    std::vector<ComponentSchema> out;

    // basicInfo：对象之所以是对象。一定有、摘不掉，也不许挂
    {
        ComponentSchema c;
        c.name = "basicInfo";
        c.mandatory = true;
        c.attachable = false;
        Field name = leaf("name");
        name.isConst = true;
        Field id = leaf("id");
        id.isConst = true;
        c.members = { name, id, leaf("parent"), leaf("children") };
        out.push_back(std::move(c));
    }

    // transformer：位置，比例单位（COMPONENTS.md §1）
    {
        ComponentSchema c;
        c.name = "transformer";
        c.params  = { node("position", { leaf("x"), leaf("y"), leaf("z") }) };
        c.members = { node("position", { leaf("x"), leaf("y"), leaf("z") }) };
        out.push_back(std::move(c));
    }

    // window：自己占一块屏，尺寸是像素（COMPONENTS.md §2）；displayOffset 是左上角相对 position 的像素偏移
    {
        ComponentSchema c;
        c.name = "window";
        c.params = { node("size", { leaf("height"), leaf("width") }), leaf("ifShow"),
                     node("displayOffset", { leaf("x"), leaf("y"), leaf("z") }),
                     leaf("ifBind"), leaf("targetTitle"), leaf("ifFuzzy") };
        c.members = { node("size", { leaf("height"), leaf("width") }), leaf("ifShow"),
                      node("displayOffset", { leaf("x"), leaf("y"), leaf("z") }),
                      leaf("ifBind"), leaf("targetTitle"), leaf("ifFuzzy") };
        out.push_back(std::move(c));
    }

    // clock：一条自己的时间轴；没有挂载配置（COMPONENTS.md §3）
    {
        ComponentSchema c;
        c.name = "clock";
        c.members = { leaf("origin"), leaf("unit"), leaf("timer"), leaf("bpm") };
        out.push_back(std::move(c));
    }

    return out;
}

} // namespace

const std::vector<ComponentSchema>& allComponents() {
    static const std::vector<ComponentSchema> table = build();
    return table;
}

const ComponentSchema* findComponent(std::string_view name) {
    for (const ComponentSchema& c : allComponents()) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

const Field* findField(const std::vector<Field>& list, std::string_view name) {
    for (const Field& f : list) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

} // namespace wm