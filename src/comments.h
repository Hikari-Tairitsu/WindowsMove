#pragma once

// Comments and directives, one place, because the preprocessor and the statement
// parser must agree on both:
//
//   // to the end of the line        a comment
//   /* across lines */               a comment
//   #word args                      a directive, never a comment
//
// `#` used to start a comment in this language. It does not any more: everything
// that is a convention or a preprocessing step is written with `#` (#module,
// #include, #define, #plugin, #using), and comments are C/C++ style only. A line
// whose first word starts with `#` and that no directive claims is an error, not
// a comment, so a typo cannot silently delete a statement. Text inside "..." is
// left alone in both cases: a label may contain `#` or `//`.

#include <string>

namespace wmove {

class CommentScanner {
public:
    // Cuts the comments out of one line. Block state carries over between calls,
    // so a `/* ... */` that spans lines works; a block left open at the end of a
    // file is reported by InBlock().
    void Strip(std::wstring& line);

    bool InBlock() const { return inBlock_; }

private:
    bool inBlock_ = false;
};

} // namespace wmove