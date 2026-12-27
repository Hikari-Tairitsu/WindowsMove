#include "expr.h"

#include <string>
#include <vector>

namespace wm {

namespace {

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

} // namespace wm
