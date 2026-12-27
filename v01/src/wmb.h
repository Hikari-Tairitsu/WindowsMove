#pragma once

// .wmb：编译产物，给播放器读。v0.1 的格式自己定，不背 v18 的包袱。
//
//   magic "WMB1" | version u32
//   字符串表：count u32, 然后每条 len u32 + UTF-8 字节
//   对象表：  count u32, 每条 { name, id u32, 组件个数 u32, 组件… }
//   初值表：  count u32, 每条 { path, vkind u32, num f64, text }
//              vkind：0 = 数、1 = 布尔（用 num 存 0/1）、2 = 字符串（用 text）
//   轨道表：  count u32, 每条 { path, start f64, end f64, kind u32,
//                              from f64, to f64, exprText, exprOffset f64, objectId u32 }
//              kind：0 = from→to、1 = expr。轨道里只有数——连续变化只能是数
//   事件表：  count u32, 每条 { time f64, kind u32, track u32, path, vkind u32,
//                              num f64, text, object }
//              kind：0 = track（这个参数从这一刻交给第 track 条轨道）
//                    1 = set  （这个参数到这一刻就是某个值；vkind/num/text 就是要写的值）
//                    2 = spawn（这个对象造自己的窗口，object 是它）
//
// 事件表一张表说清所有到点发生的事。绑定窗口不单列：它只是对 window.ifBind /
// window.targetTitle / window.ifFuzzy 的 set 事件。
//
// 表达式在文件里只存**原文 + 平移量**，读的时候重新解析——比序列化语法树省事，
// 也让"人写的那句话"在文件里还在。

#include <string>
#include <vector>

#include "compile.h"
#include "diag.h"
#include "sym.h"

namespace wm {

bool writeWmb(const std::string& path, const Program& prog, std::vector<Diag>& diags);

// sym 用来把表达式原文重新解析成可求值的形状
bool readWmb(const std::string& path, const SymTable& sym, Program& prog, std::vector<Diag>& diags);

} // namespace wm
