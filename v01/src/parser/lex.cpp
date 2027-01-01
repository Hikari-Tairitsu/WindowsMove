#include "lex.h"

#include <cstdlib>

namespace wm {
namespace {

bool isAlpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }

// 时间单位的后缀只有这四个（docs/COMPONENTS.md §3）；没后缀就是毫秒。
bool knownUnit(const std::string& u) {
    return u == "ms" || u == "s" || u == "m" || u == "b";
}

class Lexer {
public:
    Lexer(const std::string& src, std::vector<Diag>& diags) : src_(src), diags_(diags) {}

    std::vector<Token> run() {
        std::vector<Token> out;
        for (;;) {
            Token t = next();
            bool done = (t.kind == Tok::end);
            out.push_back(std::move(t));
            if (done) break;
        }
        return out;
    }

private:
    char cur() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }
    char ahead(size_t n) const { return (pos_ + n) < src_.size() ? src_[pos_ + n] : '\0'; }
    bool atEnd() const { return pos_ >= src_.size(); }

    void bump() {
        if (pos_ < src_.size()) {
            if (src_[pos_] == '\n') { ++line_; col_ = 1; } else { ++col_; }
            ++pos_;
        }
    }

    Token make(Tok k, int line, int col) const {
        Token t;
        t.kind = k;
        t.line = line;
        t.col  = col;
        return t;
    }

    void skipSpace() {
        for (;;) {
            char c = cur();
            if (c == ' ' || c == '\t' || c == '\r') { bump(); continue; }
            if (c == '/' && ahead(1) == '/') {
                while (!atEnd() && cur() != '\n') bump();
                continue;
            }
            if (c == '/' && ahead(1) == '*') {
                int sl = line_, sc = col_;
                bump(); bump();
                while (!atEnd() && !(cur() == '*' && ahead(1) == '/')) bump();
                if (atEnd()) {
                    push(diags_, Layer::wm, Level::error, 1001, sl, sc, "unterminated block comment");
                } else {
                    bump(); bump();
                }
                continue;
            }
            return;
        }
    }

    Token number() {
        int sl = line_, sc = col_;
        std::string num;
        while (isDigit(cur())) { num.push_back(cur()); bump(); }
        if (cur() == '.' && isDigit(ahead(1))) {
            num.push_back('.');
            bump();
            while (isDigit(cur())) { num.push_back(cur()); bump(); }
        }
        std::string unit;
        while (isAlpha(cur())) { unit.push_back(cur()); bump(); }

        Token t = make(Tok::number, sl, sc);
        t.text  = num + unit;
        t.unit  = unit;
        char* stop = nullptr;
        t.value = std::strtod(num.c_str(), &stop);
        if (unit.empty() || !knownUnit(unit)) {
            if (!unit.empty()) {
                push(diags_, Layer::wm, Level::error, 1002, sl, sc,
                     "unknown time unit suffix '" + unit + "' (ms / s / m / b)");
            }
        }
        return t;
    }

    Token expr() {
        int sl = line_, sc = col_;
        bump(); // 吃掉开头的 $
        std::string raw;
        while (!atEnd() && cur() != '$') { raw.push_back(cur()); bump(); }
        if (atEnd()) {
            push(diags_, Layer::wm, Level::error, 1003, sl, sc, "unterminated expression: missing closing $");
        } else {
            bump(); // 收尾的 $
        }
        Token t = make(Tok::expr, sl, sc);
        t.text = raw;
        if (raw.empty()) {
            push(diags_, Layer::wm, Level::error, 1004, sl, sc, "empty expression: `$` directly followed by `$`");
        }
        return t;
    }

    Token stringLit() {
        int sl = line_, sc = col_;
        bump(); // 开头的引号
        std::string s;
        while (!atEnd() && cur() != '"') {
            if (cur() == '\n') break;
            if (cur() == '\\' && ahead(1) == '"') { bump(); }
            s.push_back(cur());
            bump();
        }
        if (cur() != '"') {
            push(diags_, Layer::wm, Level::error, 1005, sl, sc, "unterminated string literal");
        } else {
            bump();
        }
        Token t = make(Tok::str, sl, sc);
        t.text = s;
        return t;
    }

    Token identifier() {
        int sl = line_, sc = col_;
        std::string s;
        while (isAlnum(cur())) { s.push_back(cur()); bump(); }
        Token t = make(Tok::ident, sl, sc);
        t.text = s;
        return t;
    }

    Token next() {
        skipSpace();
        if (atEnd()) return make(Tok::end, line_, col_);

        char c = cur();
        int sl = line_, sc = col_;

        if (c == '\n') { bump(); return make(Tok::eol, sl, sc); }
        if (isDigit(c)) return number();
        if (isAlpha(c)) return identifier();
        if (c == '"') return stringLit();
        if (c == '$') return expr();

        if (c == '#') {
            bump();
            if (!isAlpha(cur())) {
                push(diags_, Layer::wm, Level::error, 1006, sl, sc, "expected a directive name right after '#'");
                return make(Tok::op, sl, sc);
            }
            Token name = identifier();
            name.kind = Tok::dir;
            return name;
        }

        bump();
        switch (c) {
        case '{': return make(Tok::lbrace, sl, sc);
        case '}': return make(Tok::rbrace, sl, sc);
        case '(': return make(Tok::lparen, sl, sc);
        case ')': return make(Tok::rparen, sl, sc);
        case '[': return make(Tok::lbrack, sl, sc);
        case ']': return make(Tok::rbrack, sl, sc);
        case '<': return make(Tok::langle, sl, sc);
        case '>': return make(Tok::rangle, sl, sc);
        case ':':
            // `::` 只在限定名里出现（`模::名`）。单独一个 `:` 仍是键值分隔。
            if (cur() == ':') { bump(); return make(Tok::coloncolon, sl, sc); }
            return make(Tok::colon, sl, sc);
        case ',': return make(Tok::comma, sl, sc);
        case '.': return make(Tok::dot, sl, sc);
        case '=':
            if (cur() == '>') { bump(); return make(Tok::arrow, sl, sc); }
            return make(Tok::assign, sl, sc);
        case '+': case '-': case '*': case '/': case '^': {
            Token t = make(Tok::op, sl, sc);
            t.text = std::string(1, c);
            return t;
        }
        default:
            break;
        }
        push(diags_, Layer::wm, Level::error, 1007, sl, sc,
             std::string("unexpected character '") + c + "'");
        return make(Tok::op, sl, sc);
    }

    const std::string& src_;
    std::vector<Diag>& diags_;
    size_t pos_  = 0;
    int    line_ = 1;
    int    col_  = 1;
};

} // namespace

const char* tokText(Tok k) {
    switch (k) {
    case Tok::end:    return "eof";
    case Tok::eol:    return "eol";
    case Tok::ident:  return "ident";
    case Tok::number: return "number";
    case Tok::expr:   return "expr";
    case Tok::dir:    return "directive";
    case Tok::str:    return "string";
    case Tok::lbrace: return "{";
    case Tok::rbrace: return "}";
    case Tok::lparen: return "(";
    case Tok::rparen: return ")";
    case Tok::lbrack: return "[";
    case Tok::rbrack: return "]";
    case Tok::langle: return "<";
    case Tok::rangle: return ">";
    case Tok::colon:  return ":";
    case Tok::coloncolon: return "::";
    case Tok::comma:  return ",";
    case Tok::dot:    return ".";
    case Tok::assign: return "=";
    case Tok::arrow:  return "=>";
    case Tok::op:     return "op";
    }
    return "?";
}

std::vector<Token> lex(const std::string& src, std::vector<Diag>& diags) {
    Lexer lexer(src, diags);
    return lexer.run();
}

} // namespace wm