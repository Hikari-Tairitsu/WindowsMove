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

// 一个挂 window 的对象在运行时长什么样。
// want* 是"谱面现在说它该怎么活"，live* 是"它眼下真的怎么活着"——
// 两边不一致的时候才动手，这就是"状态就是赋值"落到播放器里的样子。
struct Slot {
    std::string object;
    HWND        hwnd  = nullptr;
    bool        own   = false;   // 自己造的
    bool        bound = false;   // 绑在别人身上（解绑/收尾要放回去）
    RECT        orig{};

    bool        wantBind  = false;
    std::string wantTitle;
    bool        wantFuzzy = false;

    std::string liveTitle;
    bool        liveFuzzy = false;
};

// 一个窗口对象此刻该在哪、多大：左上角 = position(比例 × 屏幕) + displayOffset(像素)
void rectOf(const Frame& frame, const std::string& object, int& left, int& top, int& width,
            int& height) {
    const std::string prefix = object + ".";
    const double px = numAt(frame, prefix + "transformer.position.x", 0.0);
    const double py = numAt(frame, prefix + "transformer.position.y", 0.0);
    const double ox = numAt(frame, prefix + "window.displayOffset.x", 0.0);
    const double oy = numAt(frame, prefix + "window.displayOffset.y", 0.0);
    const double w  = numAt(frame, prefix + "window.size.width", 640.0);
    const double h  = numAt(frame, prefix + "window.size.height", 480.0);

    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    left   = static_cast<int>(std::lround(px * screenW + ox));
    top    = static_cast<int>(std::lround(py * screenH + oy));
    width  = static_cast<int>(std::lround(w));
    height = static_cast<int>(std::lround(h));
}

bool readBool(const Frame& frame, const std::string& path, bool def) {
    const Val* v = valAt(frame, path);
    if (!v) return def;
    if (v->kind == ValKind::boo) return v->boo;
    if (v->kind == ValKind::num) return v->num != 0.0;
    return def;
}

// 从取样表里读出这个窗口此刻想怎么活
void readWant(const Frame& frame, Slot& sl) {
    const std::string base = sl.object + ".window.";
    sl.wantBind = readBool(frame, base + "ifBind", false);
    if (const Val* t = valAt(frame, base + "targetTitle")) {
        if (t->kind == ValKind::text) sl.wantTitle = t->text;
    }
    sl.wantFuzzy = readBool(frame, base + "ifFuzzy", false);
}

// `<对象>.window.ifBind` 这种路径拆成对象名和后半截
bool splitPath(const std::string& path, std::string& object, std::string& rest) {
    const size_t dot = path.find('.');
    if (dot == std::string::npos) return false;
    object = path.substr(0, dot);
    rest   = path.substr(dot + 1);
    return true;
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

    auto restore = [](Slot& s) {
        if (s.bound && s.hwnd) {
            SetWindowPos(s.hwnd, nullptr, s.orig.left, s.orig.top, s.orig.right - s.orig.left,
                         s.orig.bottom - s.orig.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (s.own && s.hwnd) DestroyWindow(s.hwnd);
        s.hwnd       = nullptr;
        s.own        = false;
        s.bound      = false;
        s.liveTitle.clear();
        s.liveFuzzy = false;
    };

    // 把"想怎么活"落到真的窗口上：该绑就绑、该解就解，已经一致就什么也不做
    auto applyWant = [&](Slot& sl, const Frame& frame) {
        if (!sl.wantBind) {
            if (sl.hwnd) {
                restore(sl);
                std::fprintf(stderr, "wm01: \"%s\" unbound\n", sl.object.c_str());
            }
            return;
        }
        if (sl.bound && sl.liveTitle == sl.wantTitle && sl.liveFuzzy == sl.wantFuzzy) return;

        void* found = nullptr;
        std::string actual;
        if (!findWindow(sl.wantTitle, !sl.wantFuzzy, &found, actual)) {
            std::fprintf(stderr, "wm01: no window titled \"%s\" — \"%s\" stays asleep\n",
                         sl.wantTitle.c_str(), sl.object.c_str());
            return;
        }
        if (sl.hwnd) restore(sl);
        RECT r{};
        GetWindowRect(reinterpret_cast<HWND>(found), &r);
        sl.hwnd      = reinterpret_cast<HWND>(found);
        sl.bound     = true;
        sl.own       = false;
        sl.orig      = r;
        sl.liveTitle = sl.wantTitle;
        sl.liveFuzzy = sl.wantFuzzy;
        std::fprintf(stderr, "wm01: \"%s\" bound to \"%s\"\n", sl.object.c_str(),
                     actual.c_str());

        // 绑上的这一刻，先把它摆到谱面此刻要的位置，别停在旧地方闪一下
        if (frame.empty()) return;
        int left = 0, top = 0, width = 0, height = 0;
        rectOf(frame, sl.object, left, top, width, height);
        SetWindowPos(reinterpret_cast<HWND>(found), nullptr, left, top, width, height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    };

    // 开场：初值说的就是它现在的活法
    const Frame first = sampleAt(prog, 0.0);
    for (Slot& sl : slots) readWant(first, sl);

    // 命令行给的标题只补"谱面一个字都没写过活法"的对象
    if (!fallbackTitle.empty()) {
        const std::string probe = ".window.";
        for (Slot& sl : slots) {
            bool arranged = false;
            for (const InitEntry& e : prog.inits) {
                if (!e.fromChart) continue;
                if (e.path.compare(0, sl.object.size() + 1, sl.object + ".") != 0) continue;
                if (e.path.find(probe) == std::string::npos) continue;
                arranged = true;
                break;
            }
            for (const Event& ev : prog.events) {
                if (arranged) break;
                if (ev.kind != EventKind::set) continue;
                if (ev.path.find(probe) == std::string::npos) continue;
                if (ev.path.compare(0, sl.object.size() + 1, sl.object + ".") != 0) continue;
                arranged = true;
            }
            if (arranged) continue;
            sl.wantBind  = true;
            sl.wantTitle = fallbackTitle;
            sl.wantFuzzy = true;
        }
    }

    pumpMessages();
    for (Slot& sl : slots) applyWant(sl, first);

    const double end  = durationMs > 0.0 ? durationMs : programDuration(prog);
    const double t0   = nowMs();
    double       t    = 0.0;
    size_t       next = 0;

    for (;;) {
        t = nowMs() - t0;

        // 把到点的事件都吃掉：set 改状态，spawn 造窗口；同刻的都处理完再一次性同步
        std::vector<Slot*> dirty;
        while (next < prog.events.size() && prog.events[next].time <= t) {
            const Event& ev = prog.events[next];
            ++next;
            if (ev.kind == EventKind::spawn) {
                Slot* sl = slotOf(ev.object);
                if (!sl) continue;
                if (sl->hwnd) restore(*sl);
                const Frame at = sampleAt(prog, ev.time);
                int left = 0, top = 0, width = 640, height = 480;
                rectOf(at, sl->object, left, top, width, height);
                HWND own = createOwnWindow(left, top, width, height);
                if (!own) {
                    std::fprintf(stderr,
                                 "wm01: \"%s\" asked for its own window, but one was not made\n",
                                 sl->object.c_str());
                    continue;
                }
                sl->hwnd  = own;
                sl->own   = true;
                sl->bound = false;
                std::fprintf(stderr, "wm01: \"%s\" made its own window\n", sl->object.c_str());
                continue;
            }
            if (ev.kind != EventKind::set) continue;

            std::string object, rest;
            if (!splitPath(ev.path, object, rest)) continue;
            if (rest != "window.ifBind" && rest != "window.targetTitle" &&
                rest != "window.ifFuzzy") {
                continue;       // 别的参数改不改都和"怎么活"无关
            }
            Slot* sl = slotOf(object);
            if (!sl) continue;
            if (rest == "window.ifBind") {
                bool b = false;
                if (ev.value.kind == ValKind::boo) b = ev.value.boo;
                else if (ev.value.kind == ValKind::num) b = ev.value.num != 0.0;
                sl->wantBind = b;
            } else if (rest == "window.ifFuzzy") {
                bool b = false;
                if (ev.value.kind == ValKind::boo) b = ev.value.boo;
                else if (ev.value.kind == ValKind::num) b = ev.value.num != 0.0;
                sl->wantFuzzy = b;
            } else if (ev.value.kind == ValKind::text) {
                sl->wantTitle = ev.value.text;
            }
            if (std::find(dirty.begin(), dirty.end(), sl) == dirty.end()) dirty.push_back(sl);
        }
        if (!dirty.empty()) {
            const Frame at = sampleAt(prog, t);
            for (Slot* sl : dirty) applyWant(*sl, at);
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
