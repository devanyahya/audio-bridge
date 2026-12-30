// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The text output of the command line. The program is a window program, so Windows gives it
// no console: this joins the one it was started from, or writes UTF-8 into a file or a pipe
// when the output was redirected.

#pragma once

#include <windows.h>

#include <string_view>

namespace app {

class Console {
public:
    Console();
    ~Console();
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    void print(std::string_view utf8);   // one or more whole lines
    void error(std::string_view utf8);

    // Lines can be written over again: a real console, and tall enough for `lines`.
    bool canRewrite(int lines) const;
    void goUp(int lines);

private:
    struct Output {
        HANDLE handle = nullptr;
        bool screen = false;
    };
    static void write(const Output& output, std::string_view utf8);

    HANDLE screen_ = INVALID_HANDLE_VALUE;
    Output out_;
    Output err_;
};

}  // namespace app
