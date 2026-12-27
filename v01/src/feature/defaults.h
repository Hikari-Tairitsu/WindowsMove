#pragma once

// 每个对象的初值表：组件参数长什么样、默认值是多少、谱面按什么顺序把元组拆开。
//
// 这是功能，不是解析器的一部分（docs/FEATURES.md）。解析器把对象交过来、
// 把拿回去的条目按顺序塞进缓冲区；至于 position 是三个分量、size 是高度在前、
// ifShow 默认露——它一概不知道。

#include "buffer.h"
#include "object.h"

namespace wm {

// 顺序就是写进缓冲区的顺序（稳定、可对比 dump）
std::vector<InitEntry> initialValues(const ObjectDef& obj);

} // namespace wm
