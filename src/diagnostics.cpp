#include "diagnostics.h"

#include <cstdint>
#include <cstdio>
#include <vector>

#include "platform/file.h"
#include "platform/system.h"

namespace wmove::diag {
namespace {

// The table. One row per cause, ordered by code; `Validate()` is what keeps the
// order and the spelling honest, so this list can be read top to bottom as an
// index of everything the program can complain about.
const std::vector<CodeInfo> kCodes = {
    { L"PRE3001", Level::Error,      L"插件声明过迟" },
    { L"PRE3002", Level::Error,      L"插件名为空" },
    { L"PRE3003", Level::Error,      L"插件名非法" },
    { L"PRE3004", Level::Error,      L"插件版本写法错" },
    { L"PRE3005", Level::Error,      L"插件重复声明" },
    { L"PRE3006", Level::Error,      L"插件未安装" },
    { L"PRE3007", Level::Error,      L"插件版本不满足" },
    { L"PRE3008", Level::Suggestion, L"插件未使用" },

    // WM1xxx -- the shape of a statement: the words, the brackets, the order.
    { L"WM1001", Level::Error, L"谱面为空" },
    { L"WM1002", Level::Error, L"没有动作" },
    { L"WM1003", Level::Error, L"语句不认识" },
    { L"WM1004", Level::Error, L"语句改名了" },
    { L"WM1005", Level::Error, L"参数名不认识" },
    { L"WM1006", Level::Error, L"写法不对" },
    { L"WM1007", Level::Error, L"取值不认识" },
    { L"WM1008", Level::Error, L"括号没闭合" },
    { L"WM1009", Level::Error, L"多余的花括号" },
    { L"WM1010", Level::Error, L"尖括号位置错" },
    { L"WM1011", Level::Error, L"位置不对" },
    { L"WM1012", Level::Error, L"标记冲突" },
    { L"WM1013", Level::Error, L"插件语句展开失败" },

    // WM2xxx -- time: how it is written, whether the span makes sense, the header.
    { L"WM2001", Level::Error, L"时间写法不对" },
    { L"WM2002", Level::Error, L"时间区间反了" },
    { L"WM2003", Level::Error, L"计时器时长 0" },
    { L"WM2004", Level::Error, L"头字段取值不对" },
    { L"WM2005", Level::Error, L"头字段数值越界" },
    { L"WM2006", Level::Error, L"缺 BPM" },

    // WM3xxx -- numbers and the ranges they have to sit in.
    { L"WM3001", Level::Error, L"不是数字" },
    { L"WM3002", Level::Error, L"数字或单位不对" },
    { L"WM3003", Level::Error, L"数值越界" },
    { L"WM3004", Level::Error, L"编号越界" },
    { L"WM3005", Level::Error, L"比值越界" },

    // WM4xxx -- windows: declaring, binding, addressing.
    { L"WM4001", Level::Error, L"窗口没声明" },
    { L"WM4002", Level::Error, L"窗口重复定义" },
    { L"WM4003", Level::Error, L"窗口声明不完整" },
    { L"WM4004", Level::Error, L"绑定参数不对" },
    { L"WM4005", Level::Error, L"窗口标记用错" },
    { L"WM4006", Level::Error, L"窗口初始状态缺失" },

    // WM5xxx -- objects, shapes, templates.
    { L"WM5001", Level::Error, L"对象没声明" },
    { L"WM5002", Level::Error, L"声明不完整" },
    { L"WM5003", Level::Error, L"重复定义" },
    { L"WM5004", Level::Error, L"形状引用不对" },
    { L"WM5005", Level::Error, L"形状参数不对" },
    { L"WM5006", Level::Error, L"模板不对" },
    { L"WM5007", Level::Error, L"图片读不到" },
    { L"WM5008", Level::Error, L"形状继承不对" },

    // WM6xxx -- groups, tangents, the transform pair.
    { L"WM6001", Level::Error, L"组号不对" },
    { L"WM6002", Level::Error, L"组时间区间不对" },
    { L"WM6003", Level::Error, L"组是空的" },
    { L"WM6004", Level::Error, L"组重复调整" },
    { L"WM6005", Level::Error, L"变换块结构不对" },
    { L"WM6006", Level::Error, L"两条轨迹不一致" },
    { L"WM6007", Level::Error, L"切线语句不对" },
    { L"WM6008", Level::Error, L"变换参考不对" },
    { L"WM6009", Level::Error, L"参考窗口不对" },
    { L"WM6010", Level::Error, L"步骤号越界" },
    { L"WM6011", Level::Error, L"编译方式未实现" },
    { L"WM6012", Level::Error, L"插件事件种类过多" },
    { L"WM6013", Level::Error, L"编译方法种类过多" },

    // WM7xxx -- animateParameter, showObject, controlState.
    { L"WM7001", Level::Error, L"参数名不认识" },
    { L"WM7002", Level::Error, L"参数重复" },
    { L"WM7003", Level::Error, L"参数互斥" },
    { L"WM7004", Level::Error, L"对象引用不对" },
    { L"WM7005", Level::Error, L"参数值不合法" },
    { L"WM7006", Level::Error, L"动画重叠" },
    { L"WM7007", Level::Error, L"这个参数改不了" },
    { L"WM7008", Level::Error, L"形状插值不对" },
    { L"WM7009", Level::Error, L"什么都没改" },
    { L"WM7010", Level::Error, L"多元组写法不对" },

    // WM8xxx -- clocks.
    { L"WM8001", Level::Error, L"计时器没声明" },
    { L"WM8002", Level::Error, L"计时器重复定义" },
    { L"WM8003", Level::Error, L"计时器声明不完整" },
    { L"WM8004", Level::Error, L"主计时器不可改" },
    { L"WM8005", Level::Error, L"调整计时器不对" },

    // WM9xxx -- colours, directives, module objects.
    { L"WM9002", Level::Error, L"颜色声明不对" },
    { L"WM9003", Level::Error, L"指令不认识" },
    { L"WM9004", Level::Error, L"模块对象有问题" },
    { L"WM9005", Level::Error, L"颜色引用写法不对" },

    // PLG1xxx -- installation: plugins.txt, loading the DLL, the handshake.
    { L"PLG1001", Level::Error, L"插件文件缺失" },
    { L"PLG1002", Level::Error, L"插件载入失败" },
    { L"PLG1003", Level::Error, L"注册握手被拒" },
    { L"PLG1004", Level::Error, L"安装单名字不符" },
    { L"PLG1005", Level::Error, L"安装单读不了" },
    { L"PLG1006", Level::Error, L"安装单行缺文件名" },

    // PLG2xxx -- what the plugin says about itself: ABI, name, version, entries.
    { L"PLG2001", Level::Error, L"ABI 不符" },
    { L"PLG2002", Level::Error, L"插件没有名字" },
    { L"PLG2003", Level::Error, L"插件没有扩展点" },
    { L"PLG2004", Level::Error, L"插件重复注册" },
    { L"PLG2005", Level::Error, L"插件版本看不懂" },

    // PLG3xxx -- one entry table row that does not hold up.
    { L"PLG3001", Level::Error, L"扩展点没写名字" },
    { L"PLG3002", Level::Error, L"曲线函数缺失" },
    { L"PLG3003", Level::Error, L"烘焙函数缺失" },
    { L"PLG3004", Level::Error, L"曲线放错位置" },
    { L"PLG3005", Level::Error, L"扩展点类型不认识" },
    { L"PLG3006", Level::Error, L"这一版不收" },
    { L"PLG3007", Level::Error, L"扩展点重复提供" },
    { L"PLG3008", Level::Error, L"handler 缺回调" },
    { L"PLG3009", Level::Error, L"handler 多给了 expand" },
    { L"PLG3010", Level::Error, L"handler 没声明事件" },
    { L"PLG3011", Level::Error, L"handler 动词为空" },
    { L"PLG3012", Level::Error, L"handler 字段放错" },
    { L"PLG3013", Level::Error, L"两个 handler 抢一个动词" },
    { L"PLG3014", Level::Error, L"事件参数表不成立" },
    // PLG3015 -- retired with ABI 13. It asked the plugin to state which ways of
    // being carried out it implemented; the field is gone because the compiler
    // never let the answer decide anything it did not already know.
    { L"PLG3016", Level::Error, L"事件参数顺序不对" },
    { L"PLG3017", Level::Error, L"事件参数重名" },
    { L"PLG3018", Level::Error, L"method 没有驱动器" },
    { L"PLG3019", Level::Error, L"method 多给了字段" },
    { L"PLG3020", Level::Error, L"method 用了内核的名字" },
    { L"PLG3021", Level::Error, L"两个插件抢一个方法名" },
    { L"PLG3022", Level::Error, L"扩展点占了内核语句的名字" },
    { L"PLG3023", Level::Error, L"扩展点与另一层共用语句名" },

    // PLG4xxx -- reserved for faults inside a plugin's own expand / render.
    // (Today those come up through the chart layer, quoting the plugin's words.)

    // PLG5xxx -- the plugin manifest baked into a .wmb.
    { L"PLG5001", Level::Error, L"编译文件缺插件" },
    { L"PLG5002", Level::Error, L"编译版本字段坏" },
    { L"PLG5003", Level::Error, L"编译插件版本低" },
    { L"PLG5004", Level::Error, L"插件没有读取入口" },
    { L"PLG5005", Level::Error, L"插件读不懂数据" },
    { L"PLG5006", Level::Error, L"插件没有这个动词" },
    { L"PLG5007", Level::Error, L"一个动词绑了两个码" },

    // BIN1xxx -- reading and writing the file itself.
    { L"BIN1001", Level::Error, L"编译文件写不进" },
    { L"BIN1002", Level::Error, L"写入中途失败" },
    { L"BIN1003", Level::Error, L"编译文件读不了" },
    { L"BIN1004", Level::Error, L"不是编译文件" },
    { L"BIN1005", Level::Error, L"编译文件太新" },

    // BIN2xxx -- one broken section after the header. All of them mean the same
    // thing to the reader: the bytes ran out or the counts disagree, so the file
    // is not what it claims to be. They stay split by section because that is
    // what tells a bug report which writer went wrong.
    { L"BIN2001", Level::Error, L"文件头损坏" },
    { L"BIN2002", Level::Error, L"窗口表损坏" },
    { L"BIN2003", Level::Error, L"轨迹表损坏" },
    { L"BIN2004", Level::Error, L"对象表损坏" },
    { L"BIN2005", Level::Error, L"颜色表损坏" },
    { L"BIN2006", Level::Error, L"形状表损坏" },
    { L"BIN2007", Level::Error, L"形状轨道损坏" },
    { L"BIN2008", Level::Error, L"插件清单损坏" },
    { L"BIN2009", Level::Error, L"插件数据损坏" },

    // BIN2xxx, v15 -- the instruction layer. Same meaning as the rows above, and
    // the same reason for being separate: which part of the writer went wrong.
    { L"BIN2010", Level::Error, L"事件表损坏" },
    { L"BIN2012", Level::Error, L"编译模式不认识" },
    { L"BIN2013", Level::Error, L"事件码空间用尽" },
    { L"BIN2014", Level::Error, L"方法表的号不成立" },

    // RUN1xxx -- starting playback: nothing to drive, or nothing left to drive.
    { L"RUN1001", Level::Error, L"没有可播窗口" },
    { L"RUN1002", Level::Error, L"播放启动失败" },

    // RUN2xxx -- the panel itself.
    { L"RUN2001", Level::Error, L"选择模式进不去" },

    // RUN3xxx -- the event cursor: the table the file carries is what decides who
    // wakes up when, so the ways it can go wrong are its own layer.
    { L"RUN3001", Level::Error, L"事件表没有按时间排好" },
    { L"RUN3002", Level::Error, L"事件的动作没有绑定" },
    { L"RUN3003", Level::Error, L"插件 handler 执行失败" },
    { L"RUN3004", Level::Error, L"事件调用的目标不存在" },
    { L"RUN3005", Level::Error, L"事件游标状态不一致" },
    { L"RUN3006", Level::Error, L"handler 写的值无处可落" },
    { L"RUN3007", Level::Error, L"事件要用的编译方法没有绑定" },
};

std::wstring& EntryReadable() {
    static std::wstring path;
    return path;
}

std::wstring& EntryDisplay() {
    static std::wstring name;
    return name;
}

std::vector<Diagnostic>& PendingList() {
    static std::vector<Diagnostic> list;
    return list;
}

// Full-width: CJK, Hangul, kana, full-width forms, and the emoji blocks. Anything
// here takes two cells.
bool IsWide(char32_t c) {
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) ||
           (c >= 0x3041 && c <= 0x33FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) ||
           (c >= 0xA960 && c <= 0xA97F) || (c >= 0xAC00 && c <= 0xD7A3) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE10 && c <= 0xFE19) ||
           (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) ||
           (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) ||
           (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD);
}

// Ambiguous width: one cell in a Western terminal, two in a Chinese one. A line
// that already contains full-width text is being read in the Chinese layout, so
// the quotes and dashes in it take two cells as well -- which is exactly the case
// where a caret would otherwise drift.
bool IsAmbiguous(char32_t c) {
    return (c >= 0x2010 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205E) ||
           (c >= 0x2160 && c <= 0x217F) || (c >= 0x2190 && c <= 0x21FF) ||
           (c >= 0x2460 && c <= 0x24FF) || (c >= 0x25A0 && c <= 0x27BF);
}

struct TextCursor {
    std::wstring_view text;
    std::size_t       i = 0;
    bool              done = false;

    static std::wstring_view Rest(std::wstring_view s, std::size_t from) {
        return (from < s.size()) ? s.substr(from) : std::wstring_view();
    }

    TextCursor(std::wstring_view s, std::size_t from) : text(Rest(s, from)) {}

    bool Next(char32_t& out) {
        if (i >= text.size()) {
            done = true;
            return false;
        }
        out = static_cast<char32_t>(text[i]);
        ++i;
        if (out >= 0xD800 && out <= 0xDBFF && i < text.size()) {
            const char32_t low = static_cast<char32_t>(text[i]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                out = 0x10000 + ((out - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        return true;
    }
};

bool ContainsWide(std::wstring_view text) {
    TextCursor cursor(text, 0);
    char32_t c = 0;
    while (cursor.Next(c)) {
        if (IsWide(c)) {
            return true;
        }
    }
    return false;
}

// The line `line` of `path`, without its terminator; empty when the file cannot
// be read or the line does not exist. The caret is a courtesy, never a promise.
std::wstring LineOf(const std::wstring& path, std::size_t line) {
    if (path.empty() || line == 0) {
        return std::wstring();
    }
    std::vector<char> bytes;
    std::wstring readError;
    if (!platform::ReadAllBytes(path, bytes, readError)) {
        return std::wstring();
    }
    const std::wstring text = platform::DecodeText(bytes);
    std::size_t current = 1;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find(L'\n', pos);
        std::wstring raw = text.substr(pos, (nl == std::wstring::npos) ? std::wstring::npos
                                                                      : nl - pos);
        if (!raw.empty() && raw.back() == L'\r') {
            raw.pop_back();
        }
        if (current == line) {
            return raw;
        }
        if (nl == std::wstring::npos) {
            break;
        }
        pos = nl + 1;
        ++current;
    }
    return std::wstring();
}

// An empty `file` means the entry chart, whose real path only the preprocessor
// knows. A file that was included is written the way the chart spelled it —
// `lib/core.wmc`, or `<core>` — so it is looked up next to the entry chart, with
// and without the extension, before giving up.
std::wstring ReadableFile(const std::wstring& written) {
    if (written.empty()) {
        return EntryReadable();
    }
    std::vector<std::wstring> names{ written };
    if (written.find(L'.') == std::wstring::npos) {
        names.push_back(written + L".wmc");
    }
    for (const std::wstring& name : names) {
        const std::wstring direct = platform::AbsolutePath(name);
        if (platform::FileExists(direct)) {
            return direct;
        }
        // `#include <core>` is searched on the library path, so the file is in a
        // `lib` directory rather than beside the chart.
        std::vector<std::wstring> dirs;
        const std::wstring& entry = EntryReadable();
        const std::size_t slash = entry.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            const std::wstring dir = entry.substr(0, slash);
            dirs.push_back(dir);
            dirs.push_back(platform::JoinPath(dir, L"lib"));
        }
        const std::wstring exeDir = platform::ExecutableDir();
        if (!exeDir.empty()) {
            dirs.push_back(platform::JoinPath(exeDir, L"lib"));
        }
        for (const std::wstring& dir : dirs) {
            const std::wstring beside = platform::JoinPath(dir, name);
            if (platform::FileExists(beside)) {
                return beside;
            }
        }
    }
    return std::wstring();
}

std::wstring DisplayFile(const std::wstring& written) {
    if (!written.empty()) {
        return written;
    }
    return EntryDisplay().empty() ? std::wstring(L"chart.wmc") : EntryDisplay();
}

} // namespace

const std::vector<CodeInfo>& Codes() { return kCodes; }

const CodeInfo* FindCode(std::wstring_view id) {
    for (const CodeInfo& info : kCodes) {
        if (id == info.id) {
            return &info;
        }
    }
    return nullptr;
}

const wchar_t* LevelName(Level level) {
    switch (level) {
        case Level::Suggestion: return L"建议";
        case Level::Warning:    return L"警告";
        case Level::Error:      return L"错误";
    }
    return L"错误";
}

std::wstring Validate() {
    // The layers are not the same length on purpose: `WM` is a language, `PRE`,
    // `PLG`, `BIN` and `RUN` are stages. What is fixed is the four digits.
    static const wchar_t* const kLayers[] = { L"PRE", L"WM", L"PLG", L"BIN", L"RUN" };
    for (const CodeInfo& info : kCodes) {
        const std::wstring_view id = info.id;
        std::wstring_view digits;
        bool layerKnown = false;
        for (const wchar_t* layer : kLayers) {
            const std::wstring_view prefix(layer);
            if (id.substr(0, prefix.size()) == prefix) {
                digits = id.substr(prefix.size());
                layerKnown = true;
                break;
            }
        }
        if (!layerKnown) {
            return std::wstring(L"没有这一层：") + std::wstring(id);
        }
        // Four digits, the first one a topic segment, so the segment can never
        // be 0 and the number never starts with a zero.
        if (digits.size() != 4) {
            return std::wstring(L"编号要四位数字：") + std::wstring(id);
        }
        for (const wchar_t c : digits) {
            if (c < L'0' || c > L'9') {
                return std::wstring(L"编号里有非数字：") + std::wstring(id);
            }
        }
        if (digits[0] == L'0') {
            return std::wstring(L"段位不能是 0：") + std::wstring(id);
        }
        if (std::wstring_view(info.name).empty()) {
            return std::wstring(L"没有名字：") + std::wstring(id);
        }
        for (const CodeInfo& seen : kCodes) {
            if (&seen != &info && std::wstring_view(seen.id) == id) {
                return std::wstring(L"编号重复了：") + std::wstring(id);
            }
        }
    }
    return std::wstring();
}

void SetEntryFile(const std::wstring& readablePath, const std::wstring& displayName) {
    EntryReadable() = readablePath;
    EntryDisplay() = displayName;
}

std::size_t DisplayWidth(std::wstring_view text) {
    const bool ambiguousWide = ContainsWide(text);
    TextCursor cursor(text, 0);
    std::size_t width = 0;
    char32_t c = 0;
    while (cursor.Next(c)) {
        if (c == L'\t') {
            width += 4;         // close enough for a caret; charts rarely indent with tabs
            continue;
        }
        if (c < 0x20) {
            continue;
        }
        if (IsWide(c)) {
            width += 2;
        } else if (ambiguousWide && IsAmbiguous(c)) {
            width += 2;
        } else {
            ++width;
        }
    }
    return width;
}

std::wstring Render(const Diagnostic& d) {
    Level level = Level::Error;
    if (const CodeInfo* info = FindCode(d.code)) {
        level = info->level;
    }

    const std::wstring source =
        (d.line == 0) ? std::wstring() : LineOf(ReadableFile(d.file), d.line);

    // The column in the header is the one the caret sits under, in cells. When
    // the source line is unavailable the stored character index is all there is.
    std::size_t shownColumn = d.column;
    if (!source.empty() && d.column != 0) {
        const std::size_t from = (d.column - 1 < source.size()) ? d.column - 1 : source.size();
        shownColumn = DisplayWidth(std::wstring_view(source).substr(0, from)) + 1;
    }

    std::wstring out = DisplayFile(d.file);
    if (d.line != 0) {
        out += L"(" + std::to_wstring(d.line);
        if (shownColumn != 0) {
            out += L"," + std::to_wstring(shownColumn);
        }
        out += L")";
    }
    out += L": ";
    out += LevelName(level);
    if (!d.code.empty()) {
        out += L" " + d.code;
    }
    out += L": ";
    if (!d.subject.empty()) {
        out += L"“" + d.subject + L"”: ";
    }
    out += d.message;

    if (!source.empty() && d.column != 0) {
        const std::size_t from = (d.column - 1 < source.size()) ? d.column - 1 : source.size();
        out += L"\n    " + source;
        out += L"\n    ";
        out += std::wstring(DisplayWidth(std::wstring_view(source).substr(0, from)), L' ');
        out += L'^';
    }
    if (!d.hint.empty()) {
        out += L"\n    note: " + d.hint;
    }
    return out;
}

std::wstring Raise(std::wstring_view code, std::size_t line, std::size_t column,
                   std::wstring subject, std::wstring message, std::wstring hint,
                   std::wstring file) {
    Diagnostic d;
    d.code = std::wstring(code);
    d.file = std::move(file);
    d.line = line;
    d.column = column;
    d.subject = std::move(subject);
    d.message = std::move(message);
    d.hint = std::move(hint);
    return Render(d);
}

void Report(Diagnostic d) { PendingList().push_back(std::move(d)); }

void ClearPending() { PendingList().clear(); }

void FlushPending() {
    for (const Diagnostic& d : PendingList()) {
        platform::WriteStdout(Render(d) + L"\n");
    }
    PendingList().clear();
}

std::size_t Pending(Level level) {
    std::size_t n = 0;
    for (const Diagnostic& d : PendingList()) {
        const CodeInfo* info = FindCode(d.code);
        if (info != nullptr && info->level == level) {
            ++n;
        }
    }
    return n;
}

bool IsRendered(const std::wstring& text) {
    for (const CodeInfo& info : kCodes) {
        if (text.find(info.id) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

} // namespace wmove::diag