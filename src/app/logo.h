// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The ASIO Compatible logo, Steinberg's artwork. It is only made smaller or larger, with
// its proportions kept, never changed.

#pragma once

#include <windows.h>

namespace app {

class Logo {
public:
    Logo() = default;
    ~Logo() { clear(); }
    Logo(const Logo&) = delete;
    Logo& operator=(const Logo&) = delete;

    // Reads it from the exe, `width` pixels wide. The thread needs COM.
    bool load(int width);
    int width() const { return width_; }
    int height() const { return height_; }
    void draw(HDC to, int x, int y) const;

private:
    void clear();

    HBITMAP bitmap_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};

}  // namespace app
