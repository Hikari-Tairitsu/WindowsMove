#pragma once

// .wmb：编译产物，给播放器读。v0.1 的格式自己定，不背 v18 的包袱。
//
//   magic "WMB1" | version u32
//   字符串表：count u32, 然后每条 len u32 + UTF-8 字节
//   对象表：  count u32, 每条 { name, id u32, 有没有 window u32 }
//   初值表：  count u32, 每条 { path, value f64 }
//   轨道表：  count u32, 每条 { path, start f64, end f64, kind u32,
//                              from f64, to f64, exprText, exprOffset f64 }
//   事件表：  count u32, 每条 { time f64, track u32 }
//   窗口动作表：count u32, 每条 { time f64, op u32, object, title, fuzzy u32 }
//              op：0 = bind（绑到已有窗口）、1 = unbind（解绑并放回原处）、2 = spawn（自建窗口）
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