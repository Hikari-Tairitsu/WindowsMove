#include "expr.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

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

// 参数个数：给坏写法的报错用
int arityOf(const std::string& name) {
    if (name == "pow" || name == "hypot" || name == "atan2" || name == "min" || name == "max") return 2;
    if (name == "clamp") return 3;
    return 1;
}

class Parser {
public:
    Parser(const std::string& src, const Value& where, const SymTable& sym, std::vector<Diag>& diags)
        : src_(src), where_(where), sym_(sym), diags_(diags) {}

    bool run(ExprNode& out) {
        skip();
        if (atEnd()) {
            fail(1054, "empty expression");
            return false;
        }
        out = parseAdd();
        skip();
        if (!atEnd()) {
            fail(1055, std::string("unexpected '") + peek() + "' in expression");
            return false;
        }
        return errs_ == 0;
    }

private:
    const std::string& src_;
    const Value&       where_;
    const SymTable&    sym_;
    std::vector<Diag>& diags_;
    size_t             pos_ = 0;
    int                errs_ = 0;

    bool atEnd() const { return pos_ >= src_.size(); }
    char peek() const { return src_[pos_]; }

    void skip() {
        while (!atEnd() && (peek() == ' ' || peek() == '\t')) ++pos_;
    }

    void fail(int code, const std::string& msg) {
        push(diags_, Layer::wm, Level::error, code, where_.line, where_.col,
             msg + " (in $" + src_ + "$)");
        ++errs_;
    }

    ExprNode parseAdd() {
        ExprNode lhs = parseMul();
        for (;;) {
            skip();
            if (atEnd()) break;
            const char c = peek();
            if (c != '+' && c != '-') break;
            ++pos_;
            ExprNode rhs = parseMul();
            ExprNode n;
            n.op = (c == '+') ? ExprOp::add : ExprOp::sub;
            n.args.push_back(std::move(lhs));
            n.args.push_back(std::move(rhs));
            lhs = std::move(n);
        }
        return lhs;
    }

    ExprNode parseMul() {
        ExprNode lhs = parseUnary();
        for (;;) {
            skip();
            if (atEnd()) break;
            const char c = peek();
            if (c != '*' && c != '/' && c != '%') break;
            ++pos_;
            ExprNode rhs = parseUnary();
            ExprNode n;
            n.op = (c == '*') ? ExprOp::mul : (c == '/') ? ExprOp::div : ExprOp::mod;
            n.args.push_back(std::move(lhs));
            n.args.push_back(std::move(rhs));
            lhs = std::move(n);
        }
        return lhs;
    }

    ExprNode parseUnary() {
        skip();
        if (!atEnd() && (peek() == '-' || peek() == '+')) {
            const bool neg = peek() == '-';
            ++pos_;
            ExprNode inner = parseUnary();
            if (!neg) return inner;
            ExprNode n;
            n.op = ExprOp::neg;
            n.args.push_back(std::move(inner));
            return n;
        }
        return parsePow();
    }

    // 幂右结合：2^3^2 = 2^(3^2)
    ExprNode parsePow() {
        ExprNode base = parsePrimary();
        skip();
        if (!atEnd() && peek() == '^') {
            ++pos_;
            ExprNode exp = parseUnary();
            ExprNode n;
            n.op = ExprOp::pow;
            n.args.push_back(std::move(base));
            n.args.push_back(std::move(exp));
            return n;
        }
        return base;
    }

    ExprNode parsePrimary() {
        skip();
        ExprNode n;
        if (atEnd()) {
            fail(1056, "expression ends where a value was expected");
            return n;
        }
        const char c = peek();
        if (c == '(') {
            ++pos_;
            n = parseAdd();
            skip();
            if (atEnd() || peek() != ')') {
                fail(1057, "missing ')' in expression");
            } else {
                ++pos_;
            }
            return n;
        }
        if ((c >= '0' && c <= '9') || c == '.') {
            size_t start = pos_;
            while (!atEnd() && ((peek() >= '0' && peek() <= '9') || peek() == '.')) ++pos_;
            n.op  = ExprOp::num;
            n.num = std::stod(src_.substr(start, pos_ - start));
            return n;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
            size_t start = pos_;
            while (!atEnd()) {
                const char d = peek();
                const bool ok = (d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z') ||
                                (d >= '0' && d <= '9') || d == '_';
                if (!ok) break;
                ++pos_;
            }
            const std::string name = src_.substr(start, pos_ - start);
            skip();
            if (!atEnd() && peek() == '(') {
                ++pos_;
                n.op   = ExprOp::call;
                n.name = name;
                if (!sym_.find(name, SymKind::func)) {
                    fail(1050, "unknown function '" + name + "'");
                }
                skip();
                if (!atEnd() && peek() == ')') {
                    ++pos_;
                } else {
                    for (;;) {
                        n.args.push_back(parseAdd());
                        skip();
                        if (atEnd()) {
                            fail(1057, "missing ')' after the arguments of '" + name + "'");
                            break;
                        }
                        if (peek() == ',') { ++pos_; continue; }
                        if (peek() == ')') { ++pos_; break; }
                        fail(1057, "missing ')' after the arguments of '" + name + "'");
                        break;
                    }
                }
                const int want = arityOf(name);
                if (static_cast<int>(n.args.size()) != want) {
                    fail(1058, "'" + name + "' takes " + std::to_string(want) + " argument(s), got " +
                                   std::to_string(n.args.size()));
                }
                return n;
            }
            n.op   = ExprOp::var;
            n.name = name;
            if (name != "t" && name != "u") {
                fail(1051, "unknown variable '" + name + "': only t and u are built in");
            }
            return n;
        }
        fail(1059, std::string("unexpected '") + c + "' in expression");
        ++pos_;
        return n;
    }
};

} // namespace

Expr parseExpr(const Value& v, const SymTable& sym, std::vector<Diag>& diags) {
    Expr e;
    e.text   = v.text;
    e.offset = v.num;     // 词法/解析把 $f$n 的 n 记在 num 上
    Parser p(v.text, v, sym, diags);
    e.ok = p.run(e.root);
    return e;
}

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