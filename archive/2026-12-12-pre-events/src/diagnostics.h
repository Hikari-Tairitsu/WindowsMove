#pragma once

// Error codes and the shape of a diagnostic, modelled on how MSVC reports C++
// errors -- with one deliberate difference: the prefix names the *layer* that
// found the problem, not the tool that happened to compile it.
//
//   PRE  preprocessing   #include / #module / #define / #plugin declaration
//   WM   chart language  lexing, statements, units, groups, objects
//   PLG  plugin host     ABI, entry tables, a plugin's own bake failures
//   BIN  compiled file   .wmb read and write
//   RUN  playback        windows that vanished, binds that were refused
//
// The number is four digits: the first is a topic segment inside the layer, the
// other three are a serial. `WM4211` is "chart language, window segment, 211".
//
// A code stands for one *cause* and one fix, never for one call site: a hundred
// statements that can each say "this window was never declared" share one code
// and differ only in the subject they quote. That is what keeps the table short
// enough to read and stable enough to search for.
//
// Severity is three levels, and each code belongs to exactly one of them:
//
//   错误  the chart cannot be built; --check fails
//   警告  it builds, but the result is almost certainly not what was meant
//   建议  it builds and is right; the wording could simply be better
//
// Only 错误 affects the exit code.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace wmove::diag {

enum class Level { Suggestion, Warning, Error };

// 建议 / 警告 / 错误.
const wchar_t* LevelName(Level level);

// One row of the code table. The table is the single source of truth: the
// documentation's index is generated from it, so a code that exists in one place
// exists in both.
struct CodeInfo {
    const wchar_t* id;      // L"PRE3006"
    Level          level;
    const wchar_t* name;    // L"插件未安装" -- 4 to 8 characters, no punctuation
};

const std::vector<CodeInfo>& Codes();
const CodeInfo* FindCode(std::wstring_view id);

// Empty when the table is sane; otherwise the first problem found. Used by the
// self test so a typo in an id cannot reach a release.
std::wstring Validate();

struct Diagnostic {
    std::wstring code;         // "PRE3006"
    std::wstring file;         // as written; empty = the entry chart
    std::size_t  line = 0;     // 1-based; 0 = "somewhere in the file"
    std::size_t  column = 0;   // 1-based character index; 0 = unknown
    std::wstring subject;      // the text at fault, printed inside 中文引号
    std::wstring message;      // one sentence, lowercase-free, no trailing stop
    std::wstring hint;         // one note line: what to do about it
};

// Where the entry chart lives. A diagnostic whose `file` is empty is in the entry
// chart, and only this knows where that is -- the preprocessor flattens includes,
// so line numbers alone cannot say which file to open.
void SetEntryFile(const std::wstring& readablePath, const std::wstring& displayName);

// The block the front end hands back in `error`:
//
//   pair.wmc(12,31): 错误 PRE3006: “easings(1.0)”: 没有安装（程序里找不到这个名字）
//       #plugin easings(1.0)
//                       ^
//       note: 把 DLL 放进 plugins\ 并在 plugins.txt 登记，或者删掉这条声明
//
// The source line and the caret are dropped when the file cannot be read: a
// missing hint is better than a wrong one. No trailing newline.
std::wstring Render(const Diagnostic& d);

// Render() with the code looked up first, so callers cannot invent a code that
// is not in the table.
std::wstring Raise(std::wstring_view code, std::size_t line, std::size_t column,
                   std::wstring subject, std::wstring message, std::wstring hint,
                   std::wstring file = std::wstring());

// Diagnostics that do not stop the build (warnings, suggestions) are collected
// and printed after a chart loads, so a suggestion never looks like a failure.
void Report(Diagnostic d);
void ClearPending();
void FlushPending();
std::size_t Pending(Level level);

// True when `text` already is a rendered diagnostic, so a caller must not add a
// "[FAIL] " prefix in front of a block that starts with a file name.
bool IsRendered(const std::wstring& text);

// Width of `text` as a terminal shows it: a full-width character occupies two
// cells. The caret under a line that contains Chinese depends on this.
std::size_t DisplayWidth(std::wstring_view text);

} // namespace wmove::diag