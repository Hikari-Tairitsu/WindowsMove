#include "parse.h"

#include <utility>

namespace wm {

const char* valueKindText(VKind k) {
    switch (k) {
    case VKind::number: return "number";
    case VKind::ident:  return "ident";
    case VKind::path:   return "path";
    case VKind::tuple:  return "tuple";
    case VKind::params: return "params";
    case VKind::expr:   return "expr";
    case VKind::str:    return "string";
    }
    return "?";
}

namespace {

class Parser {
public:
    Parser(const std::vector<Token>& toks, std::vector<Diag>& diags) : toks_(toks), diags_(diags) {}

    std::vector<Stmt> parseFile() {
        std::vector<Stmt> out;
        skipEols();
        while (!is(Tok::end)) {
            size_t before = pos_;
            out.push_back(parseStmt());
            skipEols();
            if (pos_ == before) {
                // 读不动一个记号：说得出来才不算"当没看见"（docs/ERRORS.md §0.5）
                err(1039, cur(), std::string("expected a statement, found '") + tokText(cur().kind) + "'");
                advance();
            }
        }
        return out;
    }

private:
    const Token& cur() const { return toks_[pos_ < toks_.size() ? pos_ : toks_.size() - 1]; }
    const Token& peek(size_t n) const {
        size_t i = pos_ + n;
        return toks_[i < toks_.size() ? i : toks_.size() - 1];
    }
    bool is(Tok k) const { return cur().kind == k; }
    bool accept(Tok k) {
        if (is(k)) { advance(); return true; }
        return false;
    }
    void advance() {
        if (pos_ + 1 < toks_.size()) ++pos_;
    }
    void skipEols() {
        while (is(Tok::eol)) advance();
    }
    bool atStmtEnd() const {
        return is(Tok::eol) || is(Tok::rbrace) || is(Tok::end);
    }

    void err(int code, const Token& t, const std::string& msg) {
        push(diags_, Layer::wm, Level::error, code, t.line, t.col, msg);
    }

    // 跳过直到本行结束（或块的右括号）：报过错之后不连锁
    void recoverToEol() {
        while (!atStmtEnd()) advance();
    }

    std::vector<Modifier> parseModifiers() {
        std::vector<Modifier> out;
        while (is(Tok::langle)) {
            Modifier m;
            m.line = cur().line;
            m.col  = cur().col;
            advance(); // <
            if (!is(Tok::ident)) {
                err(1030, cur(), "expected a modifier name after '<'");
                recoverToAngle();
                break;
            }
            m.name = cur().text;
            advance();
            if (accept(Tok::colon)) {
                m.value = parseValue();
                m.hasValue = true;
            }
            while (accept(Tok::comma)) {
                // <indeVar:(a:…), clock:hero> 这种：逗号后可能又是一个键值
                Modifier extra;
                extra.line = cur().line;
                extra.col  = cur().col;
                if (!is(Tok::ident)) {
                    // 尾逗号、空项都在这一条上（docs/ERRORS.md WM1041）
                    err(1041, cur(), is(Tok::rangle)
                                    ? "trailing ',' in the modifier list"
                                    : "expected a modifier name after ','");
                    break;
                }
                extra.name = cur().text;
                advance();
                if (accept(Tok::colon)) {
                    extra.value = parseValue();
                    extra.hasValue = true;
                }
                out.push_back(std::move(extra));
            }
            if (!accept(Tok::rangle)) {
                err(1031, cur(), "expected '>' to close the modifier list");
                recoverToAngle();
            }
            out.push_back(std::move(m));
        }
        return out;
    }

    void recoverToAngle() {
        while (!is(Tok::rangle) && !is(Tok::end) && !is(Tok::eol)) advance();
        accept(Tok::rangle);
    }

    std::vector<std::string> parsePath() {
        std::vector<std::string> parts;
        // 开头的 `.` 是"这条宾语是残缺的、从这一段的上一层接"（GRAMMAR §2 块内补全）。
        // 补全由读语句的那一层做，解析器只把点吃掉——它不查值域、也不拼前缀
        accept(Tok::dot);
        if (!is(Tok::ident)) {
            err(1032, cur(), "expected a name");
            return parts;
        }
        parts.push_back(cur().text);
        advance();
        while (accept(Tok::dot)) {
            if (!is(Tok::ident)) {
                err(1032, cur(), "expected a name after '.'");
                break;
            }
            parts.push_back(cur().text);
            advance();
        }
        return parts;
    }

    Value parseValue() {
        Value v;
        v.line = cur().line;
        v.col  = cur().col;

        if (is(Tok::op) && cur().text == "-") {
            advance();
            if (is(Tok::number)) {
                Value n = parseValue();
                n.num = -n.num;
                n.text = "-" + n.text;
                return n;
            }
            err(1033, cur(), "expected a number after '-'");
            return v;
        }

        switch (cur().kind) {
        case Tok::number: {
            v.kind  = VKind::number;
            v.num   = cur().value;
            v.unit  = cur().unit;
            v.text  = cur().text;
            advance();
            return v;
        }
        case Tok::expr:
            v.kind = VKind::expr;
            v.text = cur().text;
            advance();
            // $f$n ≡ f(x+n)：紧跟的数值是**自变量平移**，不是结果加常数
            if (is(Tok::number)) {
                v.num  = cur().value;
                v.unit = cur().unit;
                advance();
            }
            return v;
        case Tok::str:
            v.kind = VKind::str;
            v.text = cur().text;
            advance();
            return v;
        case Tok::ident: {
            std::vector<std::string> parts = parsePath();
            v.kind = parts.size() > 1 ? VKind::path : VKind::ident;
            for (size_t i = 0; i < parts.size(); ++i) {
                if (i) v.text.push_back('.');
                v.text += parts[i];
            }
            return v;
        }
        case Tok::lparen:
            return parseParenValue();
        default:
            break;
        }
        err(1033, cur(), std::string("expected a value, found '") + tokText(cur().kind) + "'");
        return v;
    }

    // (…) 两种读法：全是值就是元组，带 key: 就是参数表
    Value parseParenValue() {
        Value v;
        v.line = cur().line;
        v.col  = cur().col;
        v.kind = VKind::tuple;
        advance(); // (
        if (accept(Tok::rparen)) return v;

        for (;;) {
            std::string key;
            if (is(Tok::ident) && peek(1).kind == Tok::colon) {
                key = cur().text;
                advance(); // name
                advance(); // :
                v.kind = VKind::params;
            }
            v.keys.push_back(key);
            v.items.push_back(parseValue());
            if (accept(Tok::comma)) {
                if (is(Tok::rparen)) { err(1041, cur(), "trailing ',' in a value list"); break; }
                continue;
            }
            break;
        }
        if (!accept(Tok::rparen)) {
            err(1034, cur(), "expected ')' to close the value list");
        }
        return v;
    }

    std::vector<Arg> parseArgs() {
        std::vector<Arg> out;
        advance(); // (
        if (accept(Tok::rparen)) return out;
        for (;;) {
            Arg a;
            a.value.line = cur().line;
            a.value.col  = cur().col;
            if (is(Tok::ident) && peek(1).kind == Tok::colon) {
                a.key = cur().text;
                advance();
                advance();
            }
            a.value = parseValue();
            out.push_back(std::move(a));
            if (accept(Tok::comma)) {
                if (is(Tok::rparen)) { err(1041, cur(), "trailing ',' in the argument list"); break; }
                continue;
            }
            break;
        }
        if (!accept(Tok::rparen)) {
            err(1035, cur(), "expected ')' to close the argument list");
        }
        return out;
    }

    // 代词引用：`[名, 访问号 | (访问号, 访问号), 属性:值…][下标, 属性:值…]`
    // 解析器只把三件东西分开装好，一个名字也不认（docs/LINKER.md §5.7）。
    PronounRef parsePronounRef() {
        PronounRef r;
        r.line = cur().line;
        r.col  = cur().col;
        advance(); // [
        if (is(Tok::ident)) {
            r.name = cur().text;
            advance();
        } else {
            err(1033, cur(), "expected a pronoun name after '['");
        }
        while (accept(Tok::comma)) {
            if (is(Tok::ident) && peek(1).kind == Tok::colon) {
                Arg a;
                a.key = cur().text;
                advance(); // 属性名
                advance(); // :
                a.value = parseValue();
                r.params.push_back(std::move(a));
                continue;
            }
            if (is(Tok::lparen)) {
                advance(); // (
                if (!accept(Tok::rparen)) {
                    for (;;) {
                        if (!is(Tok::ident)) {
                            err(1033, cur(), "expected an access number inside '(...)'");
                            break;
                        }
                        r.accesses.push_back(cur().text);
                        advance();
                        if (accept(Tok::comma)) {
                            if (is(Tok::rparen)) { err(1041, cur(), "trailing ',' in the access list"); break; }
                            continue;
                        }
                        break;
                    }
                    if (!accept(Tok::rparen)) {
                        err(1034, cur(), "expected ')' to close the access list");
                    }
                }
                r.many = true;
                continue;
            }
            if (is(Tok::ident)) {
                r.accesses.push_back(cur().text);
                advance();
                continue;
            }
            err(1033, cur(), std::string("expected an access number, found '") + tokText(cur().kind) + "'");
            break;
        }
        if (!accept(Tok::rbrack)) {
            err(1034, cur(), "expected ']' to close the pronoun");
        }

        // 第二对方括号 = 选取（docs/GRAMMAR.md §3.3）
        if (is(Tok::lbrack)) {
            r.hasSelect = true;
            advance(); // [
            if (!accept(Tok::rbrack)) {
                for (;;) {
                    if (is(Tok::number)) {
                        r.indices.push_back(static_cast<long long>(cur().value));
                        advance();
                    } else if (is(Tok::op) && cur().text == "-") {
                        // 负索引：不支持从尾部数（WM2079）。位置就在这里说，不留到编译段
                        err(2079, cur(), "a selection index counts from 0 up: no negative indices");
                        advance();
                        if (is(Tok::number)) advance();
                    } else if (is(Tok::ident) && peek(1).kind == Tok::colon) {
                        Arg a;
                        a.key = cur().text;
                        advance();
                        advance();
                        a.value = parseValue();
                        r.selectParams.push_back(std::move(a));
                    } else {
                        err(1033, cur(), std::string("expected an index, found '") + tokText(cur().kind) + "'");
                        break;
                    }
                    if (accept(Tok::comma)) {
                        if (is(Tok::rbrack)) { err(1041, cur(), "trailing ',' in the selection"); break; }
                        continue;
                    }
                    break;
                }
                if (!accept(Tok::rbrack)) {
                    err(1034, cur(), "expected ']' to close the selection");
                }
            }
        }
        return r;
    }

    std::unique_ptr<Block> parseBlock() {
        auto blk = std::make_unique<Block>();
        advance(); // {
        skipEols();
        while (!is(Tok::rbrace) && !is(Tok::end)) {
            size_t before = pos_;
            blk->body.push_back(parseStmt());
            skipEols();
            if (pos_ == before) {
                err(1039, cur(), std::string("expected a statement, found '") + tokText(cur().kind) + "'");
                advance();
            }
        }
        if (!accept(Tok::rbrace)) {
            err(1036, cur(), "expected '}' to close the block");
        }
        return blk;
    }

    Stmt parseStmt() {
        Stmt s;
        s.line = cur().line;
        s.col  = cur().col;

        if (is(Tok::dir)) {
            s.hasHead = true;
            s.head    = "#" + cur().text;
            advance();
            while (!atStmtEnd()) {
                const size_t before = pos_;
                Arg a;
                a.value = parseValue();
                s.args.push_back(std::move(a));
                if (pos_ == before) {
                    err(1033, cur(), "expected a value after the directive");
                    advance();
                }
            }
            accept(Tok::eol);
            return s;
        }

        s.mods = parseModifiers();

        if (is(Tok::lbrace)) {
            s.block = parseBlock();
        } else if (is(Tok::ident) && peek(1).kind == Tok::dot) {
            // 以路径开头：只可能是赋值 `path =()= …`
            s.hasObject = true;
            s.objectPath = parsePath();
            if (accept(Tok::assign)) {
                if (!accept(Tok::lparen)) {
                    err(1037, cur(), "expected '(' in '=()='");
                    recoverToEol();
                    return s;
                }
                if (!accept(Tok::rparen)) {
                    err(1037, cur(), "expected ')' in '=()='");
                    recoverToEol();
                    return s;
                }
                if (!accept(Tok::assign)) {
                    err(1037, cur(), "expected '=' to close '=()='");
                    recoverToEol();
                    return s;
                }
                s.isAssign = true;
                if (!atStmtEnd()) {
                    s.assignTime = parseValue();
                    s.hasAssignTime = true;
                    while (!atStmtEnd()) {
                        s.assignValues.push_back(parseValue());
                    }
                }
            } else {
                err(1038, cur(), "expected '=()=' after the path");
                recoverToEol();
            }
        } else if (is(Tok::ident)) {
            s.hasHead = true;
            s.head    = cur().text;
            advance();
            if (is(Tok::lparen)) s.args = parseArgs();
            if (is(Tok::lbrace)) s.block = parseBlock();
        } else {
            err(1039, cur(), std::string("expected a statement, found '") + tokText(cur().kind) + "'");
            recoverToEol();
            accept(Tok::eol);
            return s;
        }

        if (accept(Tok::arrow)) {
            if (is(Tok::lbrack)) {
                // 宾语位上是个代词：`=> [group, (a,b)][0]`
                s.objectIsPronoun = true;
                s.objectPronoun   = parsePronounRef();
            } else {
                s.objectPath = parsePath();
            }
            s.hasObject = true;
        }

        // 绑定：`… into [代词名, 访问号]`，宾语之后、全句最末（docs/GRAMMAR.md §3.2）
        if (is(Tok::ident) && cur().text == "into" && peek(1).kind == Tok::lbrack) {
            advance(); // into
            s.hasInto = true;
            s.into    = parsePronounRef();
        }

        if (is(Tok::eol)) {
            advance();
        } else if (!is(Tok::rbrace) && !is(Tok::end)) {
            err(1040, cur(), std::string("unexpected '") + tokText(cur().kind) + "' after the statement");
            recoverToEol();
            accept(Tok::eol);
        }
        return s;
    }

    const std::vector<Token>& toks_;
    std::vector<Diag>& diags_;
    size_t pos_ = 0;
};

} // namespace

std::vector<Stmt> parse(const std::vector<Token>& toks, std::vector<Diag>& diags) {
    Parser p(toks, diags);
    return p.parseFile();
}

} // namespace wm