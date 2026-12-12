#include "shapepath.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace wmove {
namespace {

struct Cursor {
    const std::wstring& text;
    size_t              at = 0;

    bool Done() const { return at >= text.size(); }

    void SkipFiller() {
        while (at < text.size()) {
            const wchar_t ch = text[at];
            if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L',') {
                ++at;
            } else {
                break;
            }
        }
    }

    wchar_t Peek() {
        SkipFiller();
        return Done() ? L'\0' : text[at];
    }

    bool Number(double& value) {
        SkipFiller();
        const size_t begin = at;
        if (at < text.size() && (text[at] == L'+' || text[at] == L'-')) {
            ++at;
        }
        bool digits = false;
        while (at < text.size() && iswdigit(text[at])) {
            ++at;
            digits = true;
        }
        if (at < text.size() && text[at] == L'.') {
            ++at;
            while (at < text.size() && iswdigit(text[at])) {
                ++at;
                digits = true;
            }
        }
        if (!digits) {
            at = begin;
            return false;
        }
        if (at < text.size() && (text[at] == L'e' || text[at] == L'E')) {
            const size_t mark = at;
            ++at;
            if (at < text.size() && (text[at] == L'+' || text[at] == L'-')) {
                ++at;
            }
            bool expDigits = false;
            while (at < text.size() && iswdigit(text[at])) {
                ++at;
                expDigits = true;
            }
            if (!expDigits) {
                at = mark;
            }
        }
        value = std::wcstod(text.substr(begin, at - begin).c_str(), nullptr);
        return true;
    }
};

std::wstring At(size_t at) {
    return L"第 " + std::to_wstring(at + 1) + L" 个字符";
}

} // namespace

void AppendPolygon(std::vector<platform::PathOp>& out,
                   const std::vector<platform::PathPoint>& points) {
    if (points.empty()) {
        return;
    }
    platform::PathOp move;
    move.cmd = platform::PathCmd::Move;
    move.p[0] = points.front();
    out.push_back(move);
    for (size_t i = 1; i < points.size(); ++i) {
        platform::PathOp line;
        line.cmd = platform::PathCmd::Line;
        line.p[0] = points[i];
        out.push_back(line);
    }
    platform::PathOp close;
    close.cmd = platform::PathCmd::Close;
    out.push_back(close);
}

void AppendLine(std::vector<platform::PathOp>& out, platform::PathPoint from,
                platform::PathPoint to) {
    platform::PathOp move;
    move.cmd = platform::PathCmd::Move;
    move.p[0] = from;
    out.push_back(move);
    platform::PathOp line;
    line.cmd = platform::PathCmd::Line;
    line.p[0] = to;
    out.push_back(line);
}

bool ParsePathData(const std::wstring& text, std::vector<platform::PathOp>& out,
                   std::wstring& why) {
    out.clear();
    Cursor cur{text};
    if (cur.Peek() == L'\0') {
        why = L"path 里没有内容";
        return false;
    }

    platform::PathPoint here{0.0, 0.0};
    platform::PathPoint first{0.0, 0.0};
    wchar_t lastCmd = 0;
    bool    firstMove = false;
    bool    inFigure = false;

    auto fail = [&](const wchar_t* what, size_t at) {
        why = std::wstring(what) + L"（" + At(at) + L"）";
        return false;
    };

    while (true) {
        const wchar_t peek = cur.Peek();
        if (peek == L'\0') {
            break;
        }
        wchar_t cmd = lastCmd;
        if (iswalpha(peek)) {
            cur.SkipFiller();
            cmd = static_cast<wchar_t>(towupper(peek));
            ++cur.at;
            if (out.empty() && cmd != L'M') {
                return fail(L"path 必须以 M 开头", cur.at - 1);
            }
        } else if (cmd == 0) {
            return fail(L"path 必须以 M 开头", cur.at);
        }

        const bool relative = (peek >= L'a' && peek <= L'z');
        switch (cmd) {
        case L'M':
        case L'L':
        case L'Q':
        case L'C':
        case L'H':
        case L'V': {
            const int count = (cmd == L'Q') ? 4 : (cmd == L'C') ? 6 : (cmd == L'H' || cmd == L'V') ? 1 : 2;
            double v[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
            for (int i = 0; i < count; ++i) {
                if (!cur.Number(v[i])) {
                    return fail(L"这里需要一个数字", cur.at);
                }
            }
            platform::PathPoint to{here.x, here.y};
            if (cmd == L'H') {
                to.x = relative ? here.x + v[0] : v[0];
            } else if (cmd == L'V') {
                to.y = relative ? here.y + v[0] : v[0];
            } else {
                to.x = relative ? here.x + v[0] : v[0];
                to.y = relative ? here.y + v[1] : v[1];
            }
            if (cmd == L'M') {
                platform::PathOp move;
                move.cmd = platform::PathCmd::Move;
                move.p[0] = to;
                out.push_back(move);
                inFigure = true;
                if (!firstMove) {
                    first = to;
                    firstMove = true;
                }
                // Further pairs after an M are implicit line-to, per SVG.
                lastCmd = L'L';
                here = to;
            } else if (cmd == L'L' || cmd == L'H' || cmd == L'V') {
                platform::PathOp line;
                line.cmd = platform::PathCmd::Line;
                line.p[0] = to;
                out.push_back(line);
                here = to;
                lastCmd = L'L';
            } else if (cmd == L'Q') {
                platform::PathOp quad;
                quad.cmd = platform::PathCmd::Quad;
                quad.p[0].x = relative ? here.x + v[0] : v[0];
                quad.p[0].y = relative ? here.y + v[1] : v[1];
                quad.p[1].x = relative ? here.x + v[2] : v[2];
                quad.p[1].y = relative ? here.y + v[3] : v[3];
                out.push_back(quad);
                here = quad.p[1];
                lastCmd = L'Q';
            } else {
                platform::PathOp cubic;
                cubic.cmd = platform::PathCmd::Cubic;
                cubic.p[0].x = relative ? here.x + v[0] : v[0];
                cubic.p[0].y = relative ? here.y + v[1] : v[1];
                cubic.p[1].x = relative ? here.x + v[2] : v[2];
                cubic.p[1].y = relative ? here.y + v[3] : v[3];
                cubic.p[2].x = relative ? here.x + v[4] : v[4];
                cubic.p[2].y = relative ? here.y + v[5] : v[5];
                out.push_back(cubic);
                here = cubic.p[2];
                lastCmd = L'C';
            }
            break;
        }
        case L'Z': {
            if (!inFigure) {
                return fail(L"Z 前面没有可闭合的图形", cur.at);
            }
            platform::PathOp close;
            close.cmd = platform::PathCmd::Close;
            out.push_back(close);
            inFigure = false;
            here = first;
            lastCmd = L'Z';
            break;
        }
        default:
            return fail(L"不认识的 path 指令", cur.at);
        }
    }

    if (out.size() < 2) {
        why = L"path 至少要有一个图形";
        return false;
    }
    return true;
}

bool ParsePointList(const std::wstring& text, std::vector<platform::PathOp>& out,
                    std::wstring& why) {
    out.clear();
    std::vector<double> values;
    Cursor cur{text};
    while (true) {
        cur.SkipFiller();
        if (cur.Done()) {
            break;
        }
        const wchar_t ch = text[cur.at];
        if (ch == L'(' || ch == L')') {
            ++cur.at;
            continue;
        }
        double v = 0.0;
        if (!cur.Number(v)) {
            why = L"点表里有个不是数字的东西（第 " + std::to_wstring(cur.at + 1) + L" 个字符）";
            return false;
        }
        values.push_back(v);
    }
    if (values.size() < 6 || values.size() % 2 != 0) {
        why = L"点表至少要有 3 个点，每个点写成 (x, y)";
        return false;
    }
    std::vector<platform::PathPoint> points;
    points.reserve(values.size() / 2);
    for (size_t i = 0; i + 1 < values.size(); i += 2) {
        platform::PathPoint p;
        p.x = values[i];
        p.y = values[i + 1];
        points.push_back(p);
    }
    AppendPolygon(out, points);
    return true;
}

} // namespace wmove