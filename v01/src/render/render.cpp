#include "render.h"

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

void playHeadless(const Program& prog, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb) {
    if (stepMs <= 0.0) stepMs = 16.0;
    const double end = durationMs > 0.0 ? durationMs : programDuration(prog);
    for (double t = 0.0; t <= end + 1e-9; t += stepMs) {
        cb(t, sampleAt(prog, t));
    }
}

void playHeadless(const Sampled& sm, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb) {
    if (stepMs <= 0.0) stepMs = 16.0;
    const double end = durationMs > 0.0 ? durationMs : sm.duration;
    for (double t = 0.0; t <= end + 1e-9; t += stepMs) {
        cb(t, sampleAt(sm, t));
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

    bool        wantShow   = true;  // 谱面说它该不该露面
    bool        liveShow   = true;  // 眼下露不露面
    bool        origShow   = true;  // 绑上那一刻人家本来露不露
    bool        showTouched = false;

    bool        arranged  = false;  // 谱面自己写过这个窗口的活法
    bool        spawned   = false;  // 自建窗口已经造过了

    // 绑不上时别每帧都满屏找一次：同一个目标 250ms 内只试一次
    std::string triedTitle;
    bool        triedFuzzy = false;
    double      triedAt    = -1.0e9;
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
    sl.wantShow  = readBool(frame, base + "ifShow", true);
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

// 从缓冲区来：值现算
RenderInput inputFromProgram(const Program& prog) {
    RenderInput in;
    in.duration = programDuration(prog);

    for (const ObjectDef& o : prog.objects) {
        SampledObject so;
        so.name      = o.name;
        so.hasWindow = World::hasComponent(o, "window");
        in.objects.push_back(std::move(so));
    }
    auto markArranged = [&in](const std::string& path) {
        for (SampledObject& so : in.objects) {
            if (path.compare(0, so.name.size() + 1, so.name + ".") != 0) continue;
            if (path.find(".window.") == std::string::npos) continue;
            so.arranged = true;
        }
    };
    for (const InitEntry& e : prog.inits) {
        if (e.fromChart) markArranged(e.path);
    }
    for (const Event& ev : prog.events) {
        if (ev.kind == EventKind::set) markArranged(ev.path);
        if (ev.kind == EventKind::spawn) in.ownWindows.push_back(OwnWindow{ev.object, ev.time});
    }

    in.at = [&prog](double t) { return sampleAt(prog, t); };
    return in;
}

// 从采样表来：值只能查。对渲染器没有任何区别——它本来就只认值
RenderInput inputFromSampled(const Sampled& sm) {
    RenderInput in;
    in.duration   = sm.duration;
    in.objects    = sm.objects;
    in.ownWindows = sm.ownWindows;
    in.at = [&sm](double t) { return sampleAt(sm, t); };
    return in;
}

bool playProgram(const Program& prog, const std::string& fallbackTitle, double durationMs,
                 std::string& err) {
    return play(inputFromProgram(prog), fallbackTitle, durationMs, err);
}

bool playSampled(const Sampled& sm, const std::string& fallbackTitle, double durationMs,
                 std::string& err) {
    return play(inputFromSampled(sm), fallbackTitle, durationMs, err);
}

bool play(const RenderInput& in, const std::string& fallbackTitle, double durationMs,
          std::string& err) {
    std::vector<Slot> slots;
    for (const SampledObject& o : in.objects) {
        if (!o.hasWindow) continue;
        Slot s;
        s.object   = o.name;
        s.arranged = o.arranged;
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

    // 把人家的窗口还回去（只在真的绑着的时候）
    auto releaseBound = [](Slot& s) {
        if (!s.bound || !s.hwnd) return;
        // 露不露面也要还回去：我们藏起来过的，走之前得让它重新露出来
        if (s.showTouched) {
            ShowWindow(s.hwnd, s.origShow ? SW_SHOWNOACTIVATE : SW_HIDE);
            s.showTouched = false;
        }
        SetWindowPos(s.hwnd, nullptr, s.orig.left, s.orig.top, s.orig.right - s.orig.left,
                     s.orig.bottom - s.orig.top, SWP_NOZORDER | SWP_NOACTIVATE);
        s.bound = false;
        s.liveTitle.clear();
        s.liveFuzzy = false;
        s.liveShow = true;
    };

    // 把这个槽位彻底放掉：还人家的窗口，拆自己造的窗口
    auto dropWindow = [&releaseBound](Slot& s) {
        releaseBound(s);
        if (s.own && s.hwnd) DestroyWindow(s.hwnd);
        s.hwnd  = nullptr;
        s.own   = false;
        s.bound = false;
        s.liveTitle.clear();
        s.liveFuzzy = false;
    };

    // 把"想怎么活"落到真的窗口上：该绑就绑、该解就解，已经一致就什么也不做
    auto applyWant = [&](Slot& sl, const Frame& frame) {
        if (!sl.wantBind) {
            // ifBind 管的是"绑不绑别人的窗口"，与自建窗口无关：
            // 自建窗口只由 spawn 事件负责，这里不能顺手拆掉它
            if (sl.bound) {
                releaseBound(sl);
                std::fprintf(stderr, "wm01: \"%s\" unbound\n", sl.object.c_str());
            }
            return;
        }
        if (sl.bound && sl.liveTitle == sl.wantTitle && sl.liveFuzzy == sl.wantFuzzy) return;

        // 同一个目标刚试过就别再满屏找一遍（找不到时每帧一次太贵）
        const double now = nowMs();
        if (sl.triedTitle == sl.wantTitle && sl.triedFuzzy == sl.wantFuzzy &&
            now - sl.triedAt < 250.0) {
            return;
        }
        sl.triedTitle = sl.wantTitle;
        sl.triedFuzzy = sl.wantFuzzy;
        sl.triedAt    = now;

        void* found = nullptr;
        std::string actual;
        if (!findWindow(sl.wantTitle, !sl.wantFuzzy, &found, actual)) {
            std::fprintf(stderr, "wm01: no window titled \"%s\" — \"%s\" stays asleep\n",
                         sl.wantTitle.c_str(), sl.object.c_str());
            return;
        }
        if (sl.hwnd) dropWindow(sl);
        RECT r{};
        GetWindowRect(reinterpret_cast<HWND>(found), &r);
        sl.hwnd      = reinterpret_cast<HWND>(found);
        sl.bound     = true;
        sl.own       = false;
        sl.orig      = r;
        sl.liveTitle = sl.wantTitle;
        sl.liveFuzzy = sl.wantFuzzy;
        // 人家本来露不露，记下来；之后 ifShow 变了才动
        sl.liveShow    = IsWindowVisible(reinterpret_cast<HWND>(found)) != 0;
        sl.origShow    = sl.liveShow;
        sl.showTouched = false;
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
    const Frame first = in.at(0.0);
    for (Slot& sl : slots) readWant(first, sl);

    // 命令行给的标题只补"谱面一个字都没写过活法"的对象
    if (!fallbackTitle.empty()) {
        for (Slot& sl : slots) {
            if (sl.arranged) continue;
            sl.wantBind  = true;
            sl.wantTitle = fallbackTitle;
            sl.wantFuzzy = true;
        }
    }

    pumpMessages();
    for (Slot& sl : slots) applyWant(sl, first);

    const double end = durationMs > 0.0 ? durationMs : in.duration;
    const double t0  = nowMs();

    for (;;) {
        const double t     = nowMs() - t0;
        const Frame  frame = in.at(t);

        // 自建窗口：到点造一次，之后一直跟着值走
        for (const OwnWindow& ow : in.ownWindows) {
            if (t < ow.start) continue;
            Slot* sl = slotOf(ow.object);
            if (!sl || sl->spawned) continue;
            sl->spawned = true;
            if (sl->hwnd) dropWindow(*sl);
            int left = 0, top = 0, width = 640, height = 480;
            rectOf(frame, sl->object, left, top, width, height);
            HWND own = createOwnWindow(left, top, width, height);
            if (!own) {
                std::fprintf(stderr,
                             "wm01: \"%s\" asked for its own window, but one was not made\n",
                             sl->object.c_str());
                continue;
            }
            sl->hwnd    = own;
            sl->own     = true;
            sl->bound   = false;
            sl->liveShow = true;
            sl->origShow = true;
            sl->showTouched = false;
            std::fprintf(stderr, "wm01: \"%s\" made its own window\n", sl->object.c_str());
        }

        // 每帧读一遍值：状态就是值，值变了就同步
        for (Slot& sl : slots) readWant(frame, sl);
        for (Slot& sl : slots) applyWant(sl, frame);

        for (Slot& sl : slots) {
            if (!sl.hwnd) continue;
            // ifShow 只管露不露面；藏起来的时候位置照样跟着算，重新露面就在该在的地方
            if (sl.liveShow != sl.wantShow) {
                ShowWindow(sl.hwnd, sl.wantShow ? SW_SHOWNOACTIVATE : SW_HIDE);
                sl.liveShow    = sl.wantShow;
                sl.showTouched = true;
            }
            int left = 0, top = 0, width = 0, height = 0;
            rectOf(frame, sl.object, left, top, width, height);
            SetWindowPos(sl.hwnd, nullptr, left, top, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        pumpMessages();

        if (t > end) break;
        Sleep(1);
    }

    for (Slot& sl : slots) dropWindow(sl);
    return true;
}
#endif

} // namespace wm
