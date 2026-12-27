#include "player.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace wm {

double programDuration(const Program& prog) {
    double end = 0.0;
    for (const Track& t : prog.tracks) end = std::max(end, t.end);
    for (const Event& e : prog.events) end = std::max(end, e.time);
    for (const WindowOp& op : prog.wops) end = std::max(end, op.time);
    return end;
}

void playHeadless(const Program& prog, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb) {
    if (stepMs <= 0.0) stepMs = 16.0;
    const double end = durationMs > 0.0 ? durationMs : programDuration(prog);
    for (double t = 0.0; t <= end + 1e-9; t += stepMs) {
        cb(t, sampleAt(prog, t));
    }
}

#if defined(_WIN32)

namespace {

constexpr wchar_t kOwnClass[] = L"wm01OwnWindow";

struct EnumCtx {
    const std::string* needle = nullptr;
    bool               exact  = false;   // true = 标题全等；false = 含这段文字即可
    HWND               found  = nullptr;
    std::string        title;
};

bool isOwnWindow(HWND hwnd) {
    wchar_t cls[64] = {0};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    return std::wcscmp(cls, kOwnClass) == 0;
}

std::string utf8Of(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int len   = static_cast<int>(w.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), len, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return std::string();
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), len, &out[0], bytes, nullptr, nullptr);
    return out;
}

BOOL CALLBACK enumProc(HWND hwnd, LPARAM param) {
    EnumCtx* ctx = reinterpret_cast<EnumCtx*>(param);
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (isOwnWindow(hwnd)) return TRUE;      // 自己造的不算"别人的窗口"
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return TRUE;
    std::wstring wtitle(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, &wtitle[0], len + 1);
    wtitle.resize(static_cast<size_t>(len));

    const std::string utf8 = utf8Of(wtitle);
    const bool hit = ctx->exact ? (utf8 == *ctx->needle)
                                : (utf8.find(*ctx->needle) != std::string::npos);
    if (hit) {
        ctx->found = hwnd;
        ctx->title = utf8;
        return FALSE;
    }
    return TRUE;
}

double nowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

// 自建窗口：无边框、纯黑、不进任务栏。
// 背景色在类里定死，WM_ERASEBKGND 交回去让系统拿刷子铺，这样它是真的黑，
// 而不是"没画"的那种黑。
LRESULT CALLBACK ownProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 0;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ensureOwnClass() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof wc;
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = ownProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));   // IDC_ARROW
    wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
    wc.lpszClassName = kOwnClass;
    if (!RegisterClassExW(&wc)) return false;
    done = true;
    return true;
}

HWND createOwnWindow(int left, int top, int width, int height) {
    if (!ensureOwnClass()) return nullptr;
    if (width  <= 0) width  = 1;
    if (height <= 0) height = 1;
    return CreateWindowExW(WS_EX_TOOLWINDOW, kOwnClass, L"wm01", WS_POPUP | WS_VISIBLE,
                           left, top, width, height, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

void pumpMessages() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// 一个挂 window 的对象在运行时长什么样
struct Slot {
    std::string object;
    HWND        hwnd  = nullptr;
    bool        own   = false;   // 自己造的
    bool        bound = false;   // 绑在别人身上（解绑/收尾要放回去）
    RECT        orig{};
};

// 一个窗口对象此刻该在哪、多大：左上角 = position(比例 × 屏幕) + displayOffset(像素)
void rectOf(const Frame& frame, const std::string& object, int& left, int& top, int& width,
            int& height) {
    const std::string prefix = object + ".";
    double px = 0.0, py = 0.0, ox = 0.0, oy = 0.0, w = 640.0, h = 480.0;
    for (const auto& kv : frame) {
        if (kv.first.size() <= prefix.size()) continue;
        if (kv.first.compare(0, prefix.size(), prefix) != 0) continue;
        const std::string leaf = kv.first.substr(prefix.size());
        if (leaf == "transformer.position.x")      px = kv.second;
        else if (leaf == "transformer.position.y") py = kv.second;
        else if (leaf == "window.size.height")     h  = kv.second;
        else if (leaf == "window.size.width")      w  = kv.second;
        else if (leaf == "window.displayOffset.x") ox = kv.second;
        else if (leaf == "window.displayOffset.y") oy = kv.second;
    }
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    left   = static_cast<int>(std::lround(px * screenW + ox));
    top    = static_cast<int>(std::lround(py * screenH + oy));
    width  = static_cast<int>(std::lround(w));
    height = static_cast<int>(std::lround(h));
}

} // namespace

bool findWindow(const std::string& needle, bool exact, void** hwnd, std::string& title) {
    EnumCtx ctx;
    ctx.needle = &needle;
    ctx.exact  = exact;
    EnumWindows(enumProc, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found) return false;
    *hwnd = ctx.found;
    title = ctx.title;
    return true;
}

bool findWindowByTitle(const std::string& needle, void** hwnd, std::string& title) {
    return findWindow(needle, false, hwnd, title);
}

bool windowRect(void* hwndRaw, int& left, int& top, int& width, int& height) {
    HWND hwnd = reinterpret_cast<HWND>(hwndRaw);
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return false;
    left   = r.left;
    top    = r.top;
    width  = r.right - r.left;
    height = r.bottom - r.top;
    return true;
}

bool playProgram(const Program& prog, const std::string& fallbackTitle, double durationMs,
                 std::string& err) {
    std::vector<Slot> slots;
    for (const ObjectDef& o : prog.objects) {
        if (!World::hasComponent(o, "window")) continue;
        Slot s;
        s.object = o.name;
        slots.push_back(std::move(s));
    }
    if (slots.empty()) {
        err = "the chart has no object with a window component";
        return false;
    }

    auto slotOf = [&slots](const std::string& name) -> Slot* {
        for (Slot& s : slots) {
            if (s.object == name) return &s;
        }
        return nullptr;
    };

    // 谱面的窗口动作按时刻排队；命令行给的标题只补"谱面没安排过"的那些对象
    std::vector<WindowOp> ops = prog.wops;
    if (!fallbackTitle.empty()) {
        for (const Slot& s : slots) {
            bool arranged = false;
            for (const WindowOp& op : prog.wops) {
                if (op.object == s.object) { arranged = true; break; }
            }
            if (arranged) continue;
            WindowOp op;
            op.kind   = WinOpKind::bind;
            op.object = s.object;
            op.title  = fallbackTitle;
            op.fuzzy  = true;
            op.time   = 0.0;
            ops.push_back(std::move(op));
        }
    }
    std::stable_sort(ops.begin(), ops.end(),
                     [](const WindowOp& a, const WindowOp& b) { return a.time < b.time; });

    auto restore = [](Slot& s) {
        if (s.bound && s.hwnd) {
            SetWindowPos(s.hwnd, nullptr, s.orig.left, s.orig.top, s.orig.right - s.orig.left,
                         s.orig.bottom - s.orig.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (s.own && s.hwnd) DestroyWindow(s.hwnd);
        s.hwnd  = nullptr;
        s.own   = false;
        s.bound = false;
    };

    auto applyOp = [&](const WindowOp& op, const Frame& frame) {
        Slot* sl = slotOf(op.object);
        if (!sl) return;
        if (op.kind == WinOpKind::bind) {
            void* found = nullptr;
            std::string actual;
            if (!findWindow(op.title, !op.fuzzy, &found, actual)) {
                std::fprintf(stderr, "wm01: no window titled \"%s\" — \"%s\" stays asleep\n",
                             op.title.c_str(), op.object.c_str());
                return;
            }
            if (sl->hwnd) restore(*sl);
            RECT r{};
            GetWindowRect(reinterpret_cast<HWND>(found), &r);
            sl->hwnd  = reinterpret_cast<HWND>(found);
            sl->bound = true;
            sl->own   = false;
            sl->orig  = r;
            std::fprintf(stderr, "wm01: \"%s\" bound to \"%s\"\n", sl->object.c_str(),
                         actual.c_str());
        } else if (op.kind == WinOpKind::unbind) {
            if (sl->hwnd) {
                restore(*sl);
                std::fprintf(stderr, "wm01: \"%s\" unbound\n", sl->object.c_str());
            }
        } else {
            if (sl->hwnd) restore(*sl);
            int left = 0, top = 0, width = 640, height = 480;
            rectOf(frame, sl->object, left, top, width, height);
            HWND own = createOwnWindow(left, top, width, height);
            if (!own) {
                std::fprintf(stderr, "wm01: \"%s\" asked for its own window, but one was not made\n",
                             sl->object.c_str());
                return;
            }
            sl->hwnd  = own;
            sl->own   = true;
            sl->bound = false;
            std::fprintf(stderr, "wm01: \"%s\" made its own window\n", sl->object.c_str());
        }
    };

    const double end = durationMs > 0.0 ? durationMs : programDuration(prog);
    const double t0  = nowMs();
    double       t   = 0.0;
    size_t       nextOp = 0;

    pumpMessages();
    for (;;) {
        t = nowMs() - t0;

        while (nextOp < ops.size() && ops[nextOp].time <= t) {
            const Frame frame = sampleAt(prog, ops[nextOp].time);
            applyOp(ops[nextOp], frame);
            ++nextOp;
        }

        const Frame frame = sampleAt(prog, t);
        for (Slot& sl : slots) {
            if (!sl.hwnd) continue;
            int left = 0, top = 0, width = 0, height = 0;
            rectOf(frame, sl.object, left, top, width, height);
            SetWindowPos(sl.hwnd, nullptr, left, top, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        pumpMessages();

        if (t > end) break;
        Sleep(1);
    }

    for (Slot& sl : slots) restore(sl);
    return true;
}

#endif

} // namespace wm
