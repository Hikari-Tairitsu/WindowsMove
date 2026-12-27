#include "exprval.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace wm {

namespace {

constexpr double kPi = 3.14159265358979323846;
// 两个通用常数算缓动的形状参数：back 的回拉量与 elastic 的周期
constexpr double kBackC1 = 1.70158;
constexpr double kBackC3 = kBackC1 + 1.0;

double clamp01(double u) { return u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u); }

double bounceOut(double u) {
    const double n1 = 7.5625;
    const double d1 = 2.75;
    if (u < 1.0 / d1) return n1 * u * u;
    if (u < 2.0 / d1) {
        u -= 1.5 / d1;
        return n1 * u * u + 0.75;
    }
    if (u < 2.5 / d1) {
        u -= 2.25 / d1;
        return n1 * u * u + 0.9375;
    }
    u -= 2.625 / d1;
    return n1 * u * u + 0.984375;
}

// 缓动族：输入进度、输出 0–1（docs/GRAMMAR.md §8 的表）
double easing(const std::string& fam, char dir, double u) {
    const double c4 = 2.0 * kPi / 3.0;
    const double c5 = 2.0 * kPi / 4.5;

    if (fam == "sine") {
        if (dir == 'i') return 1.0 - std::cos(u * kPi / 2.0);
        if (dir == 'o') return std::sin(u * kPi / 2.0);
        return -(std::cos(kPi * u) - 1.0) / 2.0;
    }
    if (fam == "quad" || fam == "cubic" || fam == "quart") {
        const int p = fam == "quad" ? 2 : (fam == "cubic" ? 3 : 4);
        auto pw = [p](double x) {
            double y = 1.0;
            for (int i = 0; i < p; ++i) y *= x;
            return y;
        };
        if (dir == 'i') return pw(u);
        if (dir == 'o') return 1.0 - pw(1.0 - u);
        return u < 0.5 ? pw(2.0 * u) / 2.0 : 1.0 - pw(-2.0 * u + 2.0) / 2.0;
    }
    if (fam == "expo") {
        if (dir == 'i') return u == 0.0 ? 0.0 : std::pow(2.0, 10.0 * u - 10.0);
        if (dir == 'o') return u == 1.0 ? 1.0 : 1.0 - std::pow(2.0, -10.0 * u);
        if (u == 0.0) return 0.0;
        if (u == 1.0) return 1.0;
        return u < 0.5 ? std::pow(2.0, 20.0 * u - 10.0) / 2.0
                       : (2.0 - std::pow(2.0, -20.0 * u + 10.0)) / 2.0;
    }
    if (fam == "circ") {
        if (dir == 'i') return 1.0 - std::sqrt(1.0 - u * u);
        if (dir == 'o') return std::sqrt(1.0 - (u - 1.0) * (u - 1.0));
        return u < 0.5 ? (1.0 - std::sqrt(1.0 - 4.0 * u * u)) / 2.0
                       : (std::sqrt(1.0 - (-2.0 * u + 2.0) * (-2.0 * u + 2.0)) + 1.0) / 2.0;
    }
    if (fam == "back") {
        if (dir == 'i') return kBackC3 * u * u * u - kBackC1 * u * u;
        if (dir == 'o') return 1.0 + kBackC3 * std::pow(u - 1.0, 3.0) + kBackC1 * std::pow(u - 1.0, 2.0);
        const double c2 = kBackC1 * 1.525;
        return u < 0.5
                   ? (std::pow(2.0 * u, 2.0) * ((c2 + 1.0) * 2.0 * u - c2)) / 2.0
                   : (std::pow(2.0 * u - 2.0, 2.0) * ((c2 + 1.0) * (2.0 * u - 2.0) + c2) + 2.0) / 2.0;
    }
    if (fam == "elastic") {
        if (dir == 'i') {
            if (u == 0.0) return 0.0;
            if (u == 1.0) return 1.0;
            return -std::pow(2.0, 10.0 * u - 10.0) * std::sin((u * 10.0 - 10.75) * c4);
        }
        if (dir == 'o') {
            if (u == 0.0) return 0.0;
            if (u == 1.0) return 1.0;
            return std::pow(2.0, -10.0 * u) * std::sin((u * 10.0 - 0.75) * c4) + 1.0;
        }
        if (u == 0.0) return 0.0;
        if (u == 1.0) return 1.0;
        return u < 0.5
                   ? -(std::pow(2.0, 20.0 * u - 10.0) * std::sin((20.0 * u - 11.125) * c5)) / 2.0
                   : (std::pow(2.0, -20.0 * u + 10.0) * std::sin((20.0 * u - 11.125) * c5)) / 2.0;
    }
    if (fam == "bounce") {
        if (dir == 'i') return 1.0 - bounceOut(1.0 - u);
        if (dir == 'o') return bounceOut(u);
        return u < 0.5 ? (1.0 - bounceOut(1.0 - 2.0 * u)) / 2.0 : (1.0 + bounceOut(2.0 * u - 1.0)) / 2.0;
    }
    return u;
}

// 名称 → 算法。缓动族按 "族名 + in/out/inout" 组成 27 个名字。
bool callFunc(const std::string& name, const std::vector<double>& a, double& out) {
    static const struct { const char* fam; char dir; } kEasings[] = {
        {"sine", 'i'}, {"sine", 'o'}, {"sine", 'x'},
        {"quad", 'i'}, {"quad", 'o'}, {"quad", 'x'},
        {"cubic", 'i'}, {"cubic", 'o'}, {"cubic", 'x'},
        {"quart", 'i'}, {"quart", 'o'}, {"quart", 'x'},
        {"expo", 'i'}, {"expo", 'o'}, {"expo", 'x'},
        {"circ", 'i'}, {"circ", 'o'}, {"circ", 'x'},
        {"back", 'i'}, {"back", 'o'}, {"back", 'x'},
        {"elastic", 'i'}, {"elastic", 'o'}, {"elastic", 'x'},
        {"bounce", 'i'}, {"bounce", 'o'}, {"bounce", 'x'},
    };
    static const char* kSuffix[3] = {"in", "out", "inout"};

    if (name == "linear") { out = a[0]; return true; }
    for (const auto& e : kEasings) {
        std::string full = std::string(e.fam) + kSuffix[e.dir == 'i' ? 0 : (e.dir == 'o' ? 1 : 2)];
        if (name == full) { out = easing(e.fam, e.dir, a[0]); return true; }
    }

    if (name == "sin")   { out = std::sin(a[0]);   return true; }
    if (name == "cos")   { out = std::cos(a[0]);   return true; }
    if (name == "tan")   { out = std::tan(a[0]);   return true; }
    if (name == "asin")  { out = std::asin(a[0]);  return true; }
    if (name == "acos")  { out = std::acos(a[0]);  return true; }
    if (name == "atan")  { out = std::atan(a[0]);  return true; }
    if (name == "sinh")  { out = std::sinh(a[0]);  return true; }
    if (name == "cosh")  { out = std::cosh(a[0]);  return true; }
    if (name == "tanh")  { out = std::tanh(a[0]);  return true; }
    if (name == "sqrt")  { out = std::sqrt(a[0]);  return true; }
    if (name == "cbrt")  { out = std::cbrt(a[0]);  return true; }
    if (name == "abs")   { out = std::fabs(a[0]);  return true; }
    if (name == "sign")  { out = (a[0] > 0.0) - (a[0] < 0.0); return true; }
    if (name == "floor") { out = std::floor(a[0]); return true; }
    if (name == "ceil")  { out = std::ceil(a[0]);  return true; }
    if (name == "round") { out = std::round(a[0]); return true; }
    if (name == "trunc") { out = std::trunc(a[0]); return true; }
    if (name == "exp")   { out = std::exp(a[0]);   return true; }
    if (name == "log")   { out = std::log(a[0]);   return true; }
    if (name == "log2")  { out = std::log2(a[0]);  return true; }
    if (name == "log10") { out = std::log10(a[0]); return true; }
    if (name == "pow")   { out = std::pow(a[0], a[1]); return true; }
    if (name == "hypot") { out = std::hypot(a[0], a[1]); return true; }
    if (name == "atan2") { out = std::atan2(a[0], a[1]); return true; }
    if (name == "min")   { out = a[0] < a[1] ? a[0] : a[1]; return true; }
    if (name == "max")   { out = a[0] > a[1] ? a[0] : a[1]; return true; }
    if (name == "clamp") {
        out = a[0] < a[1] ? a[1] : (a[0] > a[2] ? a[2] : a[0]);
        return true;
    }
    return false;
}
} // namespace

namespace {

double evalNode(const ExprNode& n, double t, double u) {
    switch (n.op) {
    case ExprOp::num: return n.num;
    case ExprOp::var: return n.name == "t" ? t : u;
    case ExprOp::neg: return -evalNode(n.args[0], t, u);
    case ExprOp::add: return evalNode(n.args[0], t, u) + evalNode(n.args[1], t, u);
    case ExprOp::sub: return evalNode(n.args[0], t, u) - evalNode(n.args[1], t, u);
    case ExprOp::mul: return evalNode(n.args[0], t, u) * evalNode(n.args[1], t, u);
    case ExprOp::div: return evalNode(n.args[0], t, u) / evalNode(n.args[1], t, u);
    case ExprOp::mod: return std::fmod(evalNode(n.args[0], t, u), evalNode(n.args[1], t, u));
    case ExprOp::pow: return std::pow(evalNode(n.args[0], t, u), evalNode(n.args[1], t, u));
    case ExprOp::call: {
        std::vector<double> a;
        a.reserve(n.args.size());
        for (const ExprNode& c : n.args) a.push_back(evalNode(c, t, u));
        double out = 0.0;
        if (!callFunc(n.name, a, out)) out = std::nan("");
        return out;
    }
    }
    return 0.0;
}

} // namespace

double evalExpr(const Expr& e, double t, double u) {
    const double tt = t + e.offset;
    const double uu = clamp01(u + e.offset);
    return evalNode(e.root, tt, uu);
}

namespace {

void printNode(const ExprNode& n, std::string& out) {
    switch (n.op) {
    case ExprOp::num: {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%g", n.num);
        out += buf;
        break;
    }
    case ExprOp::var: out += n.name; break;
    case ExprOp::neg: out += "-"; printNode(n.args[0], out); break;
    case ExprOp::call: {
        out += n.name;
        out += "(";
        for (size_t i = 0; i < n.args.size(); ++i) {
            if (i) out += ", ";
            printNode(n.args[i], out);
        }
        out += ")";
        break;
    }
    case ExprOp::add: case ExprOp::sub: case ExprOp::mul:
    case ExprOp::div: case ExprOp::mod: case ExprOp::pow: {
        static const char* kSym[] = { "", "", "", "", "", "", "+", "-", "*", "/", "%", "^" };
        (void)kSym;
        const char* op = "+";
        switch (n.op) {
        case ExprOp::sub: op = "-"; break;
        case ExprOp::mul: op = "*"; break;
        case ExprOp::div: op = "/"; break;
        case ExprOp::mod: op = "%"; break;
        case ExprOp::pow: op = "^"; break;
        default: break;
        }
        out += "(";
        printNode(n.args[0], out);
        out += " ";
        out += op;
        out += " ";
        printNode(n.args[1], out);
        out += ")";
        break;
    }
    }
}

} // namespace

std::string exprText(const ExprNode& n) {
    std::string out;
    printNode(n, out);
    return out;
}

} // namespace wm
