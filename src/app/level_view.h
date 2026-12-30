// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A level bar for every input, with its number in dBFS. Scrolls with the mouse wheel, the
// scroll bar and the keyboard.

#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "core/server.h"

namespace app {

class LevelView {
public:
    bool create(HWND parent, int id, HINSTANCE instance);
    HWND window() const { return window_; }

    void setLook(HFONT font, int dpi);
    // The inputs of the open driver, or none and a sentence to show instead.
    void show(const core::DriverInfo& info, std::shared_ptr<core::Levels> levels);
    void showNothing(const std::wstring& words);
    // Looks at the levels. Called about thirty times a second.
    void update();

private:
    struct Row {
        std::wstring name;
        bool supported = true;
        float level = -200;      // dB, what the bar shows
        float peak = -200;       // dB, what the number shows
        ULONGLONG peakSince = 0;
    };

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);
    void paint();
    void drawRow(HDC to, const RECT& area, size_t index) const;
    void setScroll();
    void scrollTo(int row);
    int visibleRows() const;
    int px(int size) const { return MulDiv(size, dpi_, 96); }

    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    int dpi_ = 96;
    int rowHeight_ = 22;
    int first_ = 0;  // the topmost row
    int wheel_ = 0;
    ULONGLONG lastUpdate_ = 0;
    std::vector<Row> rows_;
    std::wstring words_;
    std::shared_ptr<core::Levels> levels_;
};

}  // namespace app
