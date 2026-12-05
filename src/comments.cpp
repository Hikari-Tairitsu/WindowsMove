#include "comments.h"

namespace wmove {

void CommentScanner::Strip(std::wstring& line) {
    std::wstring out;
    out.reserve(line.size());
    bool   inQuote = false;
    size_t i = 0;
    while (i < line.size()) {
        const wchar_t ch = line[i];
        if (inBlock_) {
            if (ch == L'*' && i + 1 < line.size() && line[i + 1] == L'/') {
                inBlock_ = false;
                i += 2;
            } else {
                ++i;
            }
            continue;
        }
        if (inQuote) {
            out.push_back(ch);
            if (ch == L'"') {
                inQuote = false;
            }
            ++i;
            continue;
        }
        if (ch == L'"') {
            inQuote = true;
            out.push_back(ch);
            ++i;
            continue;
        }
        if (ch == L'/' && i + 1 < line.size()) {
            if (line[i + 1] == L'/') {
                break;   // the rest of the line is a comment
            }
            if (line[i + 1] == L'*') {
                inBlock_ = true;
                i += 2;
                continue;
            }
        }
        out.push_back(ch);
        ++i;
    }
    line = std::move(out);
}

} // namespace wmove