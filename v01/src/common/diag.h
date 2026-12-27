#pragma once

// 诊断：一条报错 = 层 + 级别 + 四位编号 + 位置 + 消息。
// 码按类归、细节进消息（docs/ERRORS.md §0）；层决定前缀。
//
//   LNK 链接    PRE 预处理    WM 语法/编译    BIN 文件读写    RUN 运行期

#include <string>
#include <vector>

namespace wm {

enum class Layer { link, pre, wm, bin, run };
enum class Level { note, warn, error };

struct Diag {
    Layer       layer = Layer::wm;
    Level       level = Level::error;
    int         code  = 0;
    int         line  = 0;
    int         col   = 0;
    std::string msg;
};

const char* layerText(Layer l);
const char* levelText(Level v);

// LNK1001 / WM2003 ……
std::string codeText(const Diag& d);

void push(std::vector<Diag>& list, Layer l, Level v, int code, int line, int col, std::string msg);

int errorCount(const std::vector<Diag>& list);

} // namespace wm